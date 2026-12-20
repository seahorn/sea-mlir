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
// Axioms (`axiom`, docs/design/UninterpretedFunctions.md, section 9): no
// obligation branch, not in kLemmasAttr. Each `sea.apply @A(t)` of an
// axiom A (in a program only: the verifier) -> `sea.assert` of requires(t)
// named `apply.A.k.requires` (the call site's obligation, as for a
// theorem; none when requires is the constant true, always so for a
// trigger axiom, and none in mode assume-implication, which drops it as it
// drops a theorem's), then `sea.assume` of `!requires(t) | !when(t) |
// ensures(t)`, the instance of the fact requires & when -> ensures (a
// constant-true requires and an absent guard left out; requires is in it
// because the instance is the axiom's fact at t, whatever the call site
// checks) named `apply.A.k.implication` (k as in 1)
// with kAxiomInstanceAttr = A: a local assume, encoded as any other (9.2;
// the mark is bookkeeping: ledger, consistency query), and the
// interpreter's lemma-violated when false. An axiom whose regions mention no
// uninterpreted function (sea.fp.exp, also through a macro) is refused,
// lemma.axiom-no-uf: a fact about the program's own operations is a lemma
// to prove. An axiom over a function --link-override-uf gave a body
// (sea.uf_overridden) is first made a theorem, proveOverriddenAxioms:
// requires R, ensures !G | E, so its obligation is R & G -> E on the body
// and its applications rest on it (UninterpretedFunctions.md, section 9,
// "Override"); sea-split-lemmas refuses one,
// split-lemmas.axiom-overridden.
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
//     mode=<mode> axioms=<a> instances=<i>).
//
// sea-split-lemmas (docs/design/LemmaJobs.md, section 4): the same pieces,
// one part of the module per run. `which=main`: every program's
// applications of theorems lowered as in 1 (the program branch of the
// lowering, no obligation branch), kLemmasAttr the lemmas the program
// applies directly (none: no attribute), the theorems erased; the axioms
// and their applications kept, for the part's run to instantiate and lower
// as the module's run does (no obligation branch has an instance: an axiom
// is applied in a program only, and the triggers walk the programs before
// the lowering). `which=lemma.<L>`: one program
// `lemma.<L>`, L's obligation branch as 2 builds it (sites from 0, no
// selector), kLemmasAttr L and the lemmas L applies directly, and only the
// macros its ops reach (through calls, and through the requires / when /
// ensures of the lemmas L applies); module attributes kept. `which=list`: the
// module unchanged, the JSON manifest (format sea-split-lemmas) written.
// Exact: the branches of the lowering are separate executions, so the
// lowered program fails an assert iff one of the parts does
// (LemmaJobs.md, section 3); an axiom instance is a local assume of the
// program's branch, so it constrains that branch only.
//
//===----------------------------------------------------------------------===//

#include "PassUtils.h"
#include "sea/Dialect/Sea/FpOps.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Dialect/Sea/Uf.h"
#include "sea/Dialect/SeaImp/SeaImpOps.h"
#include "sea/Support/Diag.h"
#include "sea/Support/Log.h"
#include "sea/Support/WriteFile.h"
#include "sea/Transforms/Lemmas.h"
#include "sea/Transforms/SummarizeLoops.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/IR/SymbolTable.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Support/FormatVariadic.h"
#include "llvm/Support/JSON.h"

using namespace mlir;
namespace json = llvm::json;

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

/// The ops of a requires / when / ensures region on `args`, at the builder; its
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
  /// the applications of axioms lowered (instances)
  uint64_t instances = 0;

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
    for (ApplyOp a : scope) {
      unsigned k = next[a.getLemma()]++;
      // an axiom's instance (in a program only, the verifier's rule),
      // after the assert of its requires
      if (symbols.lookup<LemmaOp>(a.getLemma()).isAxiom())
        lowerAxiomApply(a, k, /*checkRequires=*/true);
      else
        lowerApply(a, prefix, owner, k);
    }
  }

  /// `!c | e`, the assume-implication form.
  static Value implication(OpBuilder &b, Location at, Value c, Value e) {
    Type i1 = b.getI1Type();
    Value one = ConstOp::create(b, at, i1, IntegerAttr::get(i1, 1));
    Value nc = XorOp::create(b, at, c, one);
    return OrOp::create(b, at, nc, e);
  }

  /// `apply.L.<index>.<what>` at the application.
  static Location applyName(ApplyOp a, unsigned index, StringRef what) {
    return named(
        ("apply." + a.getLemma() + "." + Twine(index) + "." + what).str(),
        a.getLoc());
  }

  /// assume-implication: `apply @L(t)` -> assume (!requires(t) |
  /// ensures(t)), named `apply.L.<index>.implication`, in a program block
  /// (no lemma body is copied in this mode). `index`: the application's
  /// among those of L in the program, as lowerApplies numbers them. An
  /// axiom's application: its instance alone (lowerAxiomApply).
  void lowerApplyAsImplication(ApplyOp a, unsigned index) {
    auto l = symbols.lookup<LemmaOp>(a.getLemma());
    if (l.isAxiom())
      return lowerAxiomApply(a, index, /*checkRequires=*/false);
    OpBuilder b(a);
    Location at = a.getLoc();
    Value r = inlineFormula(b, l.getPre(), a.getArgs(), at);
    Value e = inlineFormula(b, l.getPost(), a.getArgs(), at);
    AssumeOp::create(b, applyName(a, index, "implication"),
                     implication(b, at, r, e));
    a.erase();
  }

  /// `apply @A(t)` of an axiom A with requires R and guard G (`when`;
  /// true when absent) -> `assert R(t)` named `apply.A.<index>.requires`
  /// when \p checkRequires and R is not the constant true (the call site's
  /// obligation, as a theorem's), then the instance of the fact R & G -> E:
  /// assume of `!R(t) | !G(t) | E(t)` (an absent R or G left out) named
  /// `apply.A.<index>.implication` with kAxiomInstanceAttr, a local assume
  /// (UninterpretedFunctions.md, 9.2): R is in it because the instance is
  /// the axiom's fact at t, not the call site's obligation. assume-
  /// implication drops the assert, as it drops a theorem's: the program's
  /// own run checks it.
  void lowerAxiomApply(ApplyOp a, unsigned index, bool checkRequires) {
    auto l = symbols.lookup<LemmaOp>(a.getLemma());
    OpBuilder b(a);
    Location at = a.getLoc();
    Value r = l.requiresIsTrue()
                  ? Value()
                  : inlineFormula(b, l.getPre(), a.getArgs(), at);
    if (checkRequires && r)
      AssertOp::create(b, applyName(a, index, "requires"), r);
    Value g = l.getGuard().empty()
                  ? Value()
                  : inlineFormula(b, l.getGuard(), a.getArgs(), at);
    Value e = inlineFormula(b, l.getPost(), a.getArgs(), at);
    // the instance of the fact R & G -> E at t (R in it: the assert above
    // is the call site's obligation, a separate check)
    if (g)
      e = implication(b, at, g, e);
    if (r)
      e = implication(b, at, r, e);
    auto as = AssumeOp::create(b, applyName(a, index, "implication"), e);
    as->setAttr(kAxiomInstanceAttr, l.getSymNameAttr());
    // the program lists it (kAxiomsAttr): only such an assume counts
    if (auto p = as->getParentOfType<ProgramOp>()) {
      SmallVector<Attribute> names;
      if (auto old = p->getAttrOfType<ArrayAttr>(kAxiomsAttr))
        names.assign(old.begin(), old.end());
      if (!llvm::is_contained(names, Attribute(l.getSymNameAttr()))) {
        names.push_back(l.getSymNameAttr());
        p->setAttr(kAxiomsAttr, ArrayAttr::get(p.getContext(), names));
      }
    }
    ++instances;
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
    nameLemmas(p, lemmas);
  }

  /// kLemmasAttr on \p p: \p lemmas (the theorems; none: no attribute)
  static void nameLemmas(ProgramOp p, ArrayRef<LemmaOp> lemmas) {
    if (lemmas.empty())
      return;
    SmallVector<Attribute> names;
    for (LemmaOp l : lemmas)
      names.push_back(l.getSymNameAttr());
    p->setAttr(kLemmasAttr, ArrayAttr::get(p.getContext(), names));
  }

  /// L's obligation as a branch of `region`; its first block. The
  /// program lists L in kLemmaObligationsAttr: only its asserts may carry
  /// L's kLemmaAttr (forgedLemmaMark).
  Block *addObligation(Region &region, LemmaOp l, uint64_t &nextSite) {
    if (auto p = dyn_cast<ProgramOp>(region.getParentOp())) {
      SmallVector<Attribute> names;
      if (auto old = p->getAttrOfType<ArrayAttr>(kLemmaObligationsAttr))
        names.assign(old.begin(), old.end());
      if (!llvm::is_contained(names, Attribute(l.getSymNameAttr()))) {
        names.push_back(l.getSymNameAttr());
        p->setAttr(kLemmaObligationsAttr,
                   ArrayAttr::get(p.getContext(), names));
      }
    }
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
    nameLemmas(p, lemmas);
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
      pick.getDefiningOp()->setAttr(kLemmaSelectorAttr, UnitAttr::get(ctx));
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

Operation *forgedLemmaMark(Operation *root) {
  Operation *forged = nullptr;
  root->walk([&](AssertOp a) {
    auto l = a->getAttrOfType<StringAttr>(kLemmaAttr);
    if (!l) {
      // an engine or z3_params of no obligation: the lowering sets them
      // only next to kLemmaAttr (Lowering::tag)
      if (!a->hasAttr(kLemmaEngineAttr) && !a->hasAttr(kLemmaZ3ParamsAttr))
        return WalkResult::advance();
      forged = a;
      return WalkResult::interrupt();
    }
    auto p = a->getParentOfType<ProgramOp>();
    auto listed =
        p ? p->getAttrOfType<ArrayAttr>(kLemmaObligationsAttr) : ArrayAttr();
    if (listed && llvm::is_contained(listed.getValue(), Attribute(l)))
      return WalkResult::advance();
    forged = a;
    return WalkResult::interrupt();
  });
  return forged;
}

/// The axioms of \p module over a function --link-override-uf replaced by
/// a definition (sea::overriddenAxiom), in module order.
static SmallVector<LemmaOp> overriddenAxioms(ModuleOp module) {
  SmallVector<LemmaOp> out;
  for (LemmaOp l : module.getOps<LemmaOp>())
    if (l.isAxiom() && findUfApplication(l, [](const UfApplication &a) {
          return bool(ufOverriddenCallee(a.op));
        }))
      out.push_back(l);
  return out;
}

/// sea-split-lemmas: error split-lemmas.axiom-overridden for an axiom over a
/// function --link-override-uf replaced. The lowering proves such an axiom
/// as a theorem (proveOverriddenAxioms); the split does not yet give it a
/// part, since its manifest and oracle know such a lemma as an axiom.
static LogicalResult refuseOverriddenAxiomsInSplit(ModuleOp module) {
  auto [l, app] = overriddenAxiom(module);
  if (!l)
    return success();
  return diag::error(
             "split-lemmas.axiom-overridden",
             "sea-split-lemmas: run sea-vc on the module instead (or drop "
             "--link-override-uf): axiom @" +
                 l.getSymName().str() + " is about @" + ufApplication(app)->fn +
                 ", whose sea.uf declaration a definition replaced "
                 "(--link-override-uf), so sea-vc proves it as a lemma on "
                 "the body and the split does not "
                 "(docs/design/UninterpretedFunctions.md, section 9, "
                 "\"Override\")",
             l.getLoc()),
         failure();
}

FailureOr<unsigned> proveOverriddenAxioms(ModuleOp module) {
  SmallVector<LemmaOp> axioms = overriddenAxioms(module);
  for (LemmaOp l : axioms) {
    // the obligation would keep an uninterpreted function: no proof of it
    if (Operation *e = firstUfApplication(l)) {
      const std::string what =
          isFpMathUf(e) ? e->getName().getStringRef().str()
                        : "@" + ufNameOf(e) + " (a sea.uf declaration)";
      return diag::error(
                 "link.uf-axiom-mixed",
                 "split axiom @" + l.getSymName().str() +
                     ": put what it says about " + what +
                     " into an axiom of its own. This one is about a "
                     "function marked sea.uf_overridden (a body "
                     "--link-override-uf linked), so sea-vc proves it as a "
                     "lemma on that body, and a proof cannot use an "
                     "uninterpreted function (it appears in the axiom's "
                     "regions or a macro they call, the body included) "
                     "(docs/design/UninterpretedFunctions.md, section 9, "
                     "\"Override\")",
                 e->getLoc()),
             failure();
    }
  }
  for (LemmaOp l : axioms) {
    diag::warn("link.uf-axiom-proved",
               "to assume axiom @" + l.getSymName().str() +
                   " instead, drop --link-override-uf for its function. It "
                   "is about a function marked sea.uf_overridden (a body "
                   "--link-override-uf linked), so sea-vc proves it as a "
                   "lemma on the body (obligation lemma." +
                   l.getSymName().str() +
                   "); its applications rest on that proof and it is not "
                   "an axiom of this run",
               l.getLoc());
    // R & G -> E as the theorem requires R, ensures !G | E: the obligation
    // `assume R; assert !G | E` fails exactly where `assume R & G; assert
    // E` does, and an application `assert R; assume !G | E` assumes the
    // axiom's instance where its assert passes (Lemmas.md, "Axioms")
    if (!l.getGuard().empty()) {
      Block &g = l.getGuard().front();
      Block &post = l.getPost().front();
      auto gy = cast<YieldOp>(g.getTerminator());
      auto py = cast<YieldOp>(post.getTerminator());
      for (auto [ga, pa] :
           llvm::zip_equal(g.getArguments(), post.getArguments()))
        ga.replaceAllUsesWith(pa);
      Value gv = gy.getValue();
      gy.erase();
      post.getOperations().splice(post.begin(), g.getOperations());
      OpBuilder b(py);
      Location at = py.getLoc();
      Type i1 = b.getI1Type();
      Value one = ConstOp::create(b, at, i1, IntegerAttr::get(i1, 1));
      Value ng = XorOp::create(b, at, gv, one);
      py.getValueMutable().set(OrOp::create(b, at, ng, py.getValue()));
      l.getGuard().getBlocks().clear();
    }
    Block *body = new Block();
    l.getBody().push_back(body);
    for (Type t : l.getArgumentTypes())
      body->addArgument(t, l.getLoc());
    OpBuilder b = OpBuilder::atBlockEnd(body);
    LemmaEndOp::create(b, l.getLoc());
    l.setTrigger(false);
    l.setAxiom(false);
  }
  return axioms.size();
}

static LogicalResult refuseAxiomsWithoutUf(ArrayRef<LemmaOp> lemmas) {
  for (LemmaOp l : lemmas)
    if (l.isAxiom() && !firstUfApplication(l))
      return diag::error(
                 "lemma.axiom-no-uf",
                 "axiom @" + l.getSymName().str() +
                     " mentions no uninterpreted function: a sea.uf call, or "
                     "one of the math ops exp, log, rsqrt, or an op with "
                     "`ulp` (in its requires / when / ensures or a macro they "
                     "call). A fact about ordinary ops is a theorem: remove "
                     "`axiom` and give the lemma a body that proves it "
                     "(docs/design/UninterpretedFunctions.md, 9.1)",
                 l.getLoc()),
             failure();
  return success();
}

FailureOr<LemmaCounts> lowerLemmas(ModuleOp module, LemmaLowering mode) {
  LemmaCounts counts;
  SmallVector<LemmaOp> all(module.getOps<LemmaOp>());
  if (all.empty())
    return counts;
  // an axiom over a function with a linked body: a theorem from here on
  FailureOr<unsigned> proved = proveOverriddenAxioms(module);
  if (failed(proved))
    return failure();
  counts.provedAxioms = *proved;
  if (failed(refuseAxiomsWithoutUf(all)))
    return failure();
  // the theorems: an obligation each; the axioms have none
  SmallVector<LemmaOp> lemmas;
  for (LemmaOp l : all)
    if (!l.isAxiom())
      lemmas.push_back(l);
  counts.lemmas = all.size();
  counts.axioms = all.size() - lemmas.size();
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
  counts.instances = low.instances;
  for (LemmaOp l : all)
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
          .kv("mode", StringRef(mode))
          .kv("axioms", n->axioms)
          .kv("instances", n->instances);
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

namespace {

/// The version of the sea-split-lemmas manifest this build writes
/// (docs/design/LemmaJobs.md, "The manifest"); fields are only added.
constexpr int64_t kSplitLemmasManifestVersion = 1;

/// The lemmas `scope` applies directly, in module order: the theorems,
/// or (\p axioms) the axioms.
SmallVector<LemmaOp> appliedIn(Region &scope, ArrayRef<LemmaOp> lemmas,
                               bool axioms = false) {
  llvm::StringSet<> names;
  scope.walk([&](ApplyOp a) { names.insert(a.getLemma()); });
  SmallVector<LemmaOp> out;
  for (LemmaOp l : lemmas)
    if (names.contains(l.getSymName()) && l.isAxiom() == axioms)
      out.push_back(l);
  return out;
}

json::Array axiomNamesJson(ArrayRef<LemmaOp> ls) {
  json::Array a;
  for (LemmaOp l : ls)
    a.push_back(l.getSymName());
  return a;
}

/// The role of L's part, also its program's name.
std::string lemmaRole(LemmaOp l) { return ("lemma." + l.getSymName()).str(); }

ArrayAttr namesAttr(MLIRContext *ctx, ArrayRef<LemmaOp> ls) {
  SmallVector<Attribute> names;
  for (LemmaOp l : ls)
    names.push_back(l.getSymNameAttr());
  return ArrayAttr::get(ctx, names);
}

json::Array rolesJson(ArrayRef<LemmaOp> ls) {
  json::Array a;
  for (LemmaOp l : ls)
    a.push_back(lemmaRole(l));
  return a;
}

/// The manifest of `module` (unchanged): `main` first, then one part per
/// lemma in module order. Axioms have no part: the list `axioms`, role
/// `axiom`, and each program's and main's `axioms`, the axioms applied
/// (docs/design/UninterpretedFunctions.md, 9.6).
json::Value splitManifest(ModuleOp module, ArrayRef<LemmaOp> all) {
  SmallVector<LemmaOp> lemmas, axioms;
  for (LemmaOp l : all)
    (l.isAxiom() ? axioms : lemmas).push_back(l);
  json::Array parts;
  // main: each program's own list, and their union in module order
  json::Array programs;
  llvm::StringSet<> anyApplied;
  for (ProgramOp p : module.getOps<ProgramOp>()) {
    SmallVector<LemmaOp> used = appliedIn(p.getBody(), all);
    SmallVector<LemmaOp> usedAxioms =
        appliedIn(p.getBody(), all, /*axioms=*/true);
    for (LemmaOp l : used)
      anyApplied.insert(l.getSymName());
    for (LemmaOp l : usedAxioms)
      anyApplied.insert(l.getSymName());
    json::Object po{{"name", p.getSymName()}, {"rests_on", rolesJson(used)}};
    if (!axioms.empty())
      po["axioms"] = axiomNamesJson(usedAxioms);
    programs.push_back(std::move(po));
  }
  SmallVector<LemmaOp> mainRests, mainAxioms;
  for (LemmaOp l : all)
    if (anyApplied.contains(l.getSymName()))
      (l.isAxiom() ? mainAxioms : mainRests).push_back(l);
  json::Object mo{{"programs", std::move(programs)},
                  {"rests_on", rolesJson(mainRests)},
                  {"role", "main"}};
  if (!axioms.empty())
    mo["axioms"] = axiomNamesJson(mainAxioms);
  parts.push_back(std::move(mo));
  for (LemmaOp l : lemmas) {
    json::Object o{{"lemma", l.getSymName()},
                   {"program", lemmaRole(l)},
                   {"rests_on", rolesJson(appliedIn(l.getBody(), lemmas))},
                   {"role", lemmaRole(l)}};
    // the lemma's engine (docs/design/LemmaJobs.md, section 5), when the
    // lemma names one
    if (StringAttr e = l.getEngineAttr())
      o["engine"] = e.getValue();
    if (std::optional<ArrayAttr> ps = l.getZ3Params()) {
      json::Array a;
      for (Attribute p : *ps)
        a.push_back(cast<StringAttr>(p).getValue());
      o["z3_params"] = std::move(a);
    }
    parts.push_back(std::move(o));
  }
  json::Object file{{"format", "sea-split-lemmas"},
                    {"lemmas", static_cast<int64_t>(lemmas.size())},
                    {"parts", std::move(parts)},
                    {"version", kSplitLemmasManifestVersion}};
  // the axioms: trusted, no part; check: whether a check over the real
  // function discharges them (none yet: exhaustive / sampled checks are
  // later, UninterpretedFunctions.md, 9.6)
  if (!axioms.empty()) {
    json::Array as;
    for (LemmaOp l : axioms)
      as.push_back(json::Object{
          {"check", "none"}, {"lemma", l.getSymName()}, {"role", "axiom"}});
    file["axioms"] = std::move(as);
  }
  return file;
}

/// The first sea.apply of a theorem, or sea.lemma.end, left in a program,
/// else null. An application of an axiom the module still has is not left
/// (`main` keeps them).
Operation *leftApplication(ModuleOp module) {
  Operation *left = nullptr;
  for (ProgramOp p : module.getOps<ProgramOp>()) {
    p.walk([&](Operation *op) {
      if (auto a = dyn_cast<ApplyOp>(op))
        if (auto l = SymbolTable::lookupNearestSymbolFrom<LemmaOp>(
                a, a.getLemmaAttr());
            l && l.isAxiom())
          return WalkResult::advance();
      if (isa<ApplyOp, LemmaEndOp>(op)) {
        left = op;
        return WalkResult::interrupt();
      }
      return WalkResult::advance();
    });
    if (left)
      break;
  }
  return left;
}

/// which=main: each program's applications of theorems lowered (its branch
/// of the lowering), the theorems erased. The axioms stay, and so do their
/// applications: the run of `main` instantiates the triggers and lowers the
/// applications to instances as the module's run does (LemmaJobs.md,
/// section 4), with the same names, ledger and options.
LogicalResult splitMain(ModuleOp module, ArrayRef<LemmaOp> lemmas) {
  SymbolTable symbols(module);
  Lowering low{symbols};
  for (ProgramOp p : module.getOps<ProgramOp>()) {
    SmallVector<LemmaOp> used = appliedIn(p.getBody(), lemmas);
    SmallVector<ApplyOp> work;
    p.walk([&](ApplyOp a) {
      if (!symbols.lookup<LemmaOp>(a.getLemma()).isAxiom())
        work.push_back(a);
    });
    low.lowerApplies(work, "", LemmaOp());
    if (!used.empty())
      p->setAttr(kLemmasAttr, namesAttr(p.getContext(), used));
  }
  for (LemmaOp l : lemmas)
    if (!l.isAxiom())
      l.erase();
  if (Operation *left = leftApplication(module))
    return postconditionFailed("sea-split-lemmas",
                               "a sea.apply or sea.lemma.end is left", left);
  return success();
}

/// which=lemma.<L>: L's obligation as the one program, with the macros its
/// ops reach.
LogicalResult splitLemma(ModuleOp module, ArrayRef<LemmaOp> lemmas,
                         LemmaOp target) {
  SymbolTable symbols(module);
  SmallVector<LemmaOp> used = appliedIn(target.getBody(), lemmas);
  // the macros reached: from L's regions, the requires / when / ensures of the
  // lemmas L applies (inlined into the branch), and the macros' bodies
  llvm::SetVector<Operation *> keep;
  SmallVector<Region *> work;
  for (Region &r : target->getRegions())
    work.push_back(&r);
  for (LemmaOp k : used) {
    for (Region *r : k.getFormulaRegions())
      work.push_back(r);
  }
  while (!work.empty()) {
    Region *r = work.pop_back_val();
    r->walk([&](Operation *op) {
      for (NamedAttribute na : op->getAttrs()) {
        auto ref = dyn_cast<FlatSymbolRefAttr>(na.getValue());
        if (!ref)
          continue;
        auto f = symbols.lookup<FuncOp>(ref.getValue());
        if (f && keep.insert(f))
          work.push_back(&f.getBody());
      }
    });
  }
  std::string name = lemmaRole(target);
  for (Operation *f : keep)
    if (SymbolTable::getSymbolName(f).getValue() == name)
      return diag::error("split-lemmas.name-clash",
                         Twine("sea-split-lemmas: the part's program '") +
                             name + "' has the name of a macro it calls",
                         f->getLoc()),
             failure();
  // the module: the kept macros, the lemmas until the branch is built
  // (procedures are called from programs only: none is kept)
  for (Operation &op : llvm::make_early_inc_range(*module.getBody()))
    if (isa<ProgramOp, imp::ProcOp>(op) ||
        (isa<FuncOp>(op) && !keep.contains(&op)))
      op.erase();
  SymbolTable left(module);
  Lowering low{left};
  OpBuilder b = OpBuilder::atBlockEnd(module.getBody());
  auto p = ProgramOp::create(b, target.getLoc(), name, StringAttr());
  uint64_t site = 0;
  low.addObligation(p.getBody(), target, site);
  SmallVector<LemmaOp> named{target};
  named.append(used.begin(), used.end());
  p->setAttr(kLemmasAttr, namesAttr(p.getContext(), named));
  for (LemmaOp l : lemmas)
    l.erase();
  if (Operation *op = leftApplication(module))
    return postconditionFailed("sea-split-lemmas",
                               "a sea.apply or sea.lemma.end is left", op);
  return success();
}

class SplitLemmasPass
    : public PassWrapper<SplitLemmasPass, OperationPass<ModuleOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(SplitLemmasPass)

  SplitLemmasPass() = default;
  SplitLemmasPass(const SplitLemmasPass &other) : PassWrapper(other) {}

  StringRef getArgument() const final { return "sea-split-lemmas"; }
  StringRef getDescription() const final {
    return "one part of a module with lemmas: main (the programs, each "
           "application assert requires / assume ensures) or lemma.<L> "
           "(L's obligation as a program); which=list writes the manifest "
           "(docs/design/LemmaJobs.md)";
  }

  void runOnOperation() override {
    ModuleOp module = getOperation();
    auto refuse = [&](StringRef kind, const Twine &msg,
                      std::optional<Location> at = std::nullopt) {
      diag::error(kind, "sea-split-lemmas: " + msg.str(), at);
      signalPassFailure();
    };
    const bool list = which == "list";
    const bool lemmaPart = StringRef(which).starts_with("lemma.");
    if (!list && which != "main" && !lemmaPart)
      return refuse("split-lemmas.option",
                    Twine("which must be list, main or lemma.<name>, not '") +
                        which + "'");
    if (list && manifest.empty())
      return refuse("split-lemmas.option", "which=list needs manifest=<file>");
    if (!list && !manifest.empty())
      return refuse("split-lemmas.option",
                    "manifest= is written by which=list only");
    for (Operation &op : *module.getBody())
      if (!isa<ProgramOp, FuncOp, LemmaOp, imp::ProcOp>(op))
        return refuse("split-lemmas.top-level-op",
                      Twine("a top-level '") + op.getName().getStringRef() +
                          "': a module holds sea.program, sea.func, "
                          "sea.lemma and seaimp.proc",
                      op.getLoc());
    for (ProgramOp p : module.getOps<ProgramOp>())
      if (p->hasAttr(kLemmasAttr))
        return refuse("split-lemmas.lowered",
                      Twine("program '") + p.getSymName() +
                          "' was lowered before (" + kLemmasAttr.str() +
                          "): split the module with its lemmas",
                      p.getLoc());
    SmallVector<LemmaOp> lemmas(module.getOps<LemmaOp>());
    // a theorem over an uninterpreted function: refused as sea-vc does
    // (docs/design/UninterpretedFunctions.md, 9.8): a sea.uf call, and a
    // math op without an exact encoding (isFpMathUf), which sea-vc either
    // abstracts (--fp-math=uf: lemma.uf) or refuses (vc.fp-op-unsupported),
    // so no obligation that has one is proved; an axiom has no obligation
    // (its applications are instances, 9.2)
    for (LemmaOp l : lemmas)
      if (Operation *e = l.isAxiom() ? nullptr : firstUfApplication(l)) {
        return refuse("lemma.uf", lemmaUfMessage(l.getSymName(), e),
                      e->getLoc());
      }
    if (failed(refuseOverriddenAxiomsInSplit(module)) ||
        failed(refuseAxiomsWithoutUf(lemmas)))
      return signalPassFailure();
    LemmaOp target;
    if (lemmaPart) {
      StringRef name = StringRef(which).drop_front(strlen("lemma."));
      for (LemmaOp l : lemmas)
        if (l.getSymName() == name)
          target = l;
      if (!target)
        return refuse("split-lemmas.unknown-lemma",
                      Twine("which=") + which + ": the module has no lemma '" +
                          name + "'");
      if (target.isAxiom())
        return refuse("split-lemmas.axiom",
                      Twine("which=") + which + ": '" + name +
                          "' is an axiom, which has no obligation and so no "
                          "part (the manifest's axioms)");
    }
    // assert names are locations: a part printed as text must keep them
    if (!list && !OpPrintingFlags().shouldPrintDebugInfo() &&
        !bytecodeOutputRequested())
      return refuse("split-lemmas.no-debuginfo",
                    Twine("which=") + which +
                        ": a part's assert names are locations, which the "
                        "printed module keeps only with "
                        "--mlir-print-debuginfo (or --emit-bytecode)");
    if (list) {
      json::Value file = splitManifest(module, lemmas);
      if (failed(writeFileAtomic(
              manifest,
              [&](raw_ostream &os) {
                os << llvm::formatv("{0:2}", file) << "\n";
                return success();
              },
              "split-lemmas.manifest-out", "sea-split-lemmas{manifest}")))
        return signalPassFailure();
      return;
    }
    if (failed(target ? splitLemma(module, lemmas, target)
                      : splitMain(module, lemmas)))
      return signalPassFailure();
  }

  Option<std::string> which{
      *this, "which",
      llvm::cl::desc("list: write the manifest (manifest=), the module "
                     "unchanged; main: the programs, each application "
                     "assert requires / assume ensures, no obligation; "
                     "lemma.<L>: L's obligation as the one program")};
  Option<std::string> manifest{
      *this, "manifest",
      llvm::cl::desc("with which=list: the JSON manifest's path (- is "
                     "stdout)")};
};
} // namespace

std::unique_ptr<Pass> createSplitLemmasPass() {
  return std::make_unique<SplitLemmasPass>();
}

} // namespace sea
