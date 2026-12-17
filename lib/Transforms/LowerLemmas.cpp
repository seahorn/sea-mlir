// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- LowerLemmas.cpp - sea.lemma / sea.apply -> obligations + checks ----===//
//
// sea-lower-lemmas (docs/design/Lemmas.md, "Lowering"). For a module with
// lemmas, in every sea.program P:
//   1. each `sea.apply @L(t)` -> L's requires on t, `sea.assert` of it
//      (named `apply.L.k.requires`), L's ensures on t, `sea.assume` of it
//      (named `apply.L.k.ensures`), k the application's index among the
//      applications of L in its scope (P's own, or one lemma's body), in
//      walk order from 0: each application's names are its own;
//   2. for each lemma L (module order) an obligation branch: one nondet per
//      argument (`lemma.L.arg<i>`), `sea.assume` of requires (named
//      `lemma.L.requires`), a copy of the body with its applications
//      lowered as in 1, and at each sea.lemma.end the ensures, `sea.assert`
//      of it (named `lemma.L.ensures`) and `sea.halt`. Every assert of the
//      branch is named `lemma.L.<label>` (a guide's own name, `assert<i>`
//      for an unnamed one, `apply.K.k.requires`, `ensures`) and carries
//      kLemmaAttr (and kLemmaEngineAttr when L has an engine,
//      kLemmaZ3ParamsAttr when L has z3_params);
//   3. a new entry block: per lemma an i1 `sea.nondet "lemma.L"` and a
//      cond_br to its branch, the last else-edge to the old entry. Fresh
//      sites follow P's largest one.
// P gets kLemmasAttr, the lemmas' names. Then the lemmas are erased.
//
// Mode assume-implication (LemmaLowering::AssumeImplication, option
// `mode=assume-implication`; sea-vc's choice for --check-inb, --check-align
// and --check-ptr-index): each `sea.apply @L(t)` -> `sea.assume` of
// `!requires(t) | ensures(t)` (named `apply.L.k.implication`, k as in 1),
// no obligation branch, no new entry. A valid lemma makes the assume true on
// every execution: a job's answer rests on the obligations, which the program's
// own run checks (kLemmasAttr names them, no assert of theirs is left:
// sea-vc reports assume.lemma-obligations). Not `assert requires; assume
// ensures`: those jobs drop the program's asserts, which would leave the
// ensures assumed unconditionally (docs/design/Lemmas.md, "Jobs that drop
// the program's asserts").
//
// Meaning. P safe iff P with its applications is safe and every obligation
// holds, given an acyclic apply graph (the sea.apply verifier): the
// assume-guarantee rule of docs/design/Lemmas.md, "Semantics". The
// branches are separate executions of the one program.
//
// Contract.
//   Accepts: a verified module.
//   Produces: no sea.lemma in the module, no sea.apply / sea.lemma.end in
//     a program (checked: sea-lower-lemmas.postcondition). A module
//     without lemmas is unchanged.
//   Reports: the log event lower.lemmas (lemmas=<n> applies=<k>
//     mode=<mode>).
//
//===----------------------------------------------------------------------===//

#include "PassUtils.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Support/Diag.h"
#include "sea/Support/Log.h"
#include "sea/Transforms/Lemmas.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/IR/SymbolTable.h"
#include "llvm/ADT/StringMap.h"

using namespace mlir;

namespace sea {

static log::Tag logLowerLemmas("lower.lemmas", 2,
                               "sea-lower-lemmas: lemmas lowered");

namespace {

/// `name` at the file position of `at` (a NameLoc's own position).
Location named(StringRef name, Location at) {
  Location child = at;
  if (auto n = dyn_cast<NameLoc>(at))
    child = n.getChildLoc();
  return NameLoc::get(StringAttr::get(at.getContext(), name), child);
}

/// The ops of a requires / ensures region on `args`, at the builder; its
/// value. Copies are located callsite(<op> at <at>), as inlined macros.
Value inlineFormula(OpBuilder &b, Region &r, ValueRange args, Location at) {
  Block &blk = r.front();
  IRMapping map;
  map.map(blk.getArguments(), args);
  for (Operation &op : blk.without_terminator()) {
    Operation *c = b.clone(op, map);
    c->setLoc(CallSiteLoc::get(op.getLoc(), at));
  }
  return map.lookupOrDefault(cast<YieldOp>(blk.getTerminator()).getValue());
}

struct Lowering {
  SymbolTable &symbols;
  uint64_t applies = 0;

  /// The attributes of an assert of L's branch (none outside one).
  void tag(Operation *a, LemmaOp owner) {
    if (!owner)
      return;
    a->setAttr(kLemmaAttr, owner.getSymNameAttr());
    if (StringAttr e = owner.getEngineAttr())
      a->setAttr(kLemmaEngineAttr, e);
    if (std::optional<ArrayAttr> ps = owner.getZ3Params())
      a->setAttr(kLemmaZ3ParamsAttr, *ps);
  }

  /// `apply @L(t)` -> assert requires(t); assume ensures(t). `prefix`:
  /// the label prefix of the branch it is in (empty: the program's own);
  /// `index`: the application's among those of L in that scope.
  void lowerApply(ApplyOp a, StringRef prefix, LemmaOp owner, unsigned index) {
    auto l = symbols.lookup<LemmaOp>(a.getLemma());
    OpBuilder b(a);
    Location at = a.getLoc();
    std::string base =
        (prefix + "apply." + a.getLemma() + "." + Twine(index)).str();
    Value r = inlineFormula(b, l.getPre(), a.getArgs(), at);
    tag(AssertOp::create(b, named(base + ".requires", at), r), owner);
    Value e = inlineFormula(b, l.getPost(), a.getArgs(), at);
    AssumeOp::create(b, named(base + ".ensures", at), e);
    a.erase();
  }

  /// The applications of one scope, in walk order: each numbered among
  /// those of its lemma.
  void lowerApplies(ArrayRef<ApplyOp> scope, StringRef prefix, LemmaOp owner) {
    llvm::StringMap<unsigned> next;
    for (ApplyOp a : scope)
      lowerApply(a, prefix, owner, next[a.getLemma()]++);
  }

  /// assume-implication: `apply @L(t)` -> assume (!requires(t) |
  /// ensures(t)), named `apply.L.<index>.implication`, in a program block
  /// (no lemma body is copied in this mode). `index`: the application's
  /// among those of L in the program, as lowerApplies numbers them.
  void lowerApplyAsImplication(ApplyOp a, unsigned index) {
    auto l = symbols.lookup<LemmaOp>(a.getLemma());
    OpBuilder b(a);
    Location at = a.getLoc();
    Value r = inlineFormula(b, l.getPre(), a.getArgs(), at);
    Value e = inlineFormula(b, l.getPost(), a.getArgs(), at);
    Type i1 = b.getI1Type();
    Value one = ConstOp::create(b, at, i1, IntegerAttr::get(i1, 1));
    Value nr = XorOp::create(b, at, r, one);
    Value imp = OrOp::create(b, at, nr, e);
    AssumeOp::create(
        b,
        named(("apply." + a.getLemma() + "." + Twine(index) + ".implication")
                  .str(),
              at),
        imp);
    a.erase();
  }

  /// assume-implication: every application of P lowered, P named the
  /// lemmas (none of whose obligations is left).
  void lowerProgramAsImplication(ProgramOp p, ArrayRef<LemmaOp> lemmas) {
    SmallVector<ApplyOp> work;
    p.walk([&](ApplyOp a) { work.push_back(a); });
    applies += work.size();
    llvm::StringMap<unsigned> next;
    for (ApplyOp a : work)
      lowerApplyAsImplication(a, next[a.getLemma()]++);
    SmallVector<Attribute> names;
    for (LemmaOp l : lemmas)
      names.push_back(l.getSymNameAttr());
    p->setAttr(kLemmasAttr, ArrayAttr::get(p.getContext(), names));
  }

  /// L's obligation as a branch of `region`; its first block.
  Block *addObligation(Region &region, LemmaOp l, uint64_t &nextSite) {
    std::string prefix = ("lemma." + l.getSymName() + ".").str();
    Location loc = l.getLoc();
    Block *ob = new Block();
    region.push_back(ob);
    OpBuilder b = OpBuilder::atBlockEnd(ob);
    SmallVector<Value> args;
    for (auto [i, t] : llvm::enumerate(l.getArgumentTypes())) {
      std::string name = prefix + "arg" + std::to_string(i);
      args.push_back(NondetOp::create(b, named(name, loc), t,
                                      b.getStringAttr(name),
                                      b.getI64IntegerAttr(nextSite++),
                                      /*ctx=*/ArrayAttr()));
    }
    Value pre = inlineFormula(b, l.getPre(), args, loc);
    AssumeOp::create(b, named(prefix + "requires", loc), pre);
    // the body, its entry arguments the nondets
    Region &body = l.getBody();
    IRMapping map;
    map.map(body.front().getArguments(), args);
    auto firstNew = std::prev(region.end());
    body.cloneInto(&region, region.end(), map);
    BrOp::create(b, loc, ValueRange(), map.lookup(&body.front()));
    SmallVector<Block *> copied;
    for (auto it = std::next(firstNew); it != region.end(); ++it)
      copied.push_back(&*it);
    // the guides first (their index counts guides only), then the
    // applications, then the ends
    unsigned guide = 0;
    SmallVector<ApplyOp> applies;
    SmallVector<LemmaEndOp> ends;
    for (Block *blk : copied)
      for (Operation &op : *blk) {
        if (auto a = dyn_cast<AssertOp>(op)) {
          std::string label;
          if (auto n = dyn_cast<NameLoc>(a.getLoc()))
            label = n.getName().str();
          else
            label = "assert" + std::to_string(guide);
          ++guide;
          a->setLoc(named(prefix + label, a.getLoc()));
          tag(a, l);
        } else if (auto ap = dyn_cast<ApplyOp>(op)) {
          applies.push_back(ap);
        } else if (auto e = dyn_cast<LemmaEndOp>(op)) {
          ends.push_back(e);
        }
      }
    lowerApplies(applies, prefix, l);
    for (LemmaEndOp e : ends) {
      OpBuilder eb(e);
      Value post = inlineFormula(eb, l.getPost(), args, e.getLoc());
      tag(AssertOp::create(eb, named(prefix + "ensures", e.getLoc()), post), l);
      HaltOp::create(eb, e.getLoc());
      e.erase();
    }
    return ob;
  }

  void lowerProgram(ProgramOp p, ArrayRef<LemmaOp> lemmas) {
    SmallVector<ApplyOp> work;
    p.walk([&](ApplyOp a) { work.push_back(a); });
    applies += work.size();
    lowerApplies(work, "", LemmaOp());
    // fresh sites after the program's largest
    uint64_t nextSite = 0;
    p.walk([&](NondetSiteOpInterface s) {
      if (std::optional<uint64_t> v = s.getSite())
        nextSite = std::max(nextSite, *v + 1);
    });
    SmallVector<Attribute> names;
    for (LemmaOp l : lemmas)
      names.push_back(l.getSymNameAttr());
    p->setAttr(kLemmasAttr, ArrayAttr::get(p.getContext(), names));
    Region &region = p.getBody();
    Block *oldEntry = &region.front();
    SmallVector<Block *> obligations;
    for (LemmaOp l : lemmas)
      obligations.push_back(addObligation(region, l, nextSite));
    // the dispatch: d_0 (the new entry) .. d_{n-1}, each choosing L_i
    MLIRContext *ctx = p.getContext();
    auto i1 = IntegerType::get(ctx, 1);
    Block *next = oldEntry;
    for (size_t i = lemmas.size(); i-- > 0;) {
      Block *d = new Block();
      region.getBlocks().insert(region.begin(), d);
      OpBuilder b = OpBuilder::atBlockEnd(d);
      LemmaOp l = lemmas[i];
      std::string name = ("lemma." + l.getSymName()).str();
      Location loc = named(name, l.getLoc());
      Value pick = NondetOp::create(b, loc, i1, b.getStringAttr(name),
                                    b.getI64IntegerAttr(0), ArrayAttr());
      CondBrOp::create(b, loc, pick, ValueRange(), ValueRange(), obligations[i],
                       next);
      next = d;
    }
    // sites in dispatch order (the chain was built backwards)
    for (Block &d : region) {
      if (&d == oldEntry)
        break;
      cast<NondetOp>(d.front()).setSite(nextSite++);
    }
  }
};

} // namespace

FailureOr<LemmaCounts> lowerLemmas(ModuleOp module, LemmaLowering mode) {
  LemmaCounts counts;
  SmallVector<LemmaOp> lemmas(module.getOps<LemmaOp>());
  if (lemmas.empty())
    return counts;
  counts.lemmas = lemmas.size();
  counts.z3Params = llvm::any_of(
      lemmas, [](LemmaOp l) { return l.getZ3Params().has_value(); });
  SymbolTable symbols(module);
  Lowering low{symbols};
  for (ProgramOp p : module.getOps<ProgramOp>()) {
    if (mode == LemmaLowering::AssumeImplication)
      low.lowerProgramAsImplication(p, lemmas);
    else
      low.lowerProgram(p, lemmas);
  }
  counts.applies = low.applies;
  for (LemmaOp l : lemmas)
    l.erase();
  for (ProgramOp p : module.getOps<ProgramOp>()) {
    Operation *left = nullptr;
    p.walk([&](Operation *op) {
      if (isa<ApplyOp, LemmaEndOp>(op)) {
        left = op;
        return WalkResult::interrupt();
      }
      return WalkResult::advance();
    });
    if (left)
      return (void)postconditionFailed("sea-lower-lemmas",
                                       "a sea.apply or sea.lemma.end is left",
                                       left),
             failure();
  }
  return counts;
}

namespace {
class LowerLemmasPass
    : public PassWrapper<LowerLemmasPass, OperationPass<ModuleOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(LowerLemmasPass)

  LowerLemmasPass() = default;
  LowerLemmasPass(const LowerLemmasPass &other) : PassWrapper(other) {}

  StringRef getArgument() const final { return "sea-lower-lemmas"; }
  StringRef getDescription() const final {
    return "sea.apply -> assert requires / assume ensures; every lemma's "
           "obligation as a branch of every program "
           "(docs/design/Lemmas.md)";
  }
  void runOnOperation() override {
    LemmaLowering m;
    if (mode == "obligations") {
      m = LemmaLowering::Obligations;
    } else if (mode == "assume-implication") {
      m = LemmaLowering::AssumeImplication;
    } else {
      diag::error("lemma.option", "sea-lower-lemmas: mode must be "
                                  "obligations or assume-implication, not '" +
                                      mode + "'");
      return signalPassFailure();
    }
    FailureOr<LemmaCounts> n = lowerLemmas(getOperation(), m);
    if (failed(n))
      return signalPassFailure();
    if (n->lemmas)
      SEA_LOG(logLowerLemmas, log::Flow)
          .kv("lemmas", n->lemmas)
          .kv("applies", n->applies)
          .kv("mode", StringRef(mode));
  }

  Option<std::string> mode{
      *this, "mode",
      llvm::cl::desc("obligations (default): each application assert "
                     "requires / assume ensures, each obligation a branch; "
                     "assume-implication: each application assume "
                     "(requires => ensures), no obligation (the jobs that "
                     "drop the program's asserts)"),
      llvm::cl::init("obligations")};
};
} // namespace

std::unique_ptr<Pass> createLowerLemmasPass() {
  return std::make_unique<LowerLemmasPass>();
}

} // namespace sea
