// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- Unroll.cpp - sea-unroll: bounded unrolling by context ----*- C++ -*-===//
//
// sea-unroll{bound=k} (docs/design/Unroll.md, "Unrolling by context", "The
// cut"): the loops of a program, the components of the weak topological
// order of its CFG (sea/Analysis/Wto.h), unrolled to k executions of each
// head per context. Every block copy has a context: the iteration indices
// of its enclosing components, outermost first. Copies are made on demand
// from the entry copy (entry, []), keyed by (block, context); only
// reachable pairs exist. The copy of u in context c sends the edge u -> v
// to the copy of v in the context the edge rule gives (Wto::edge):
//   1. drop the last |exits| indices of c;
//   2. on a feedback edge, increment the last index (that of the component
//      v heads); if it reaches k, the edge goes to the cut instead;
//   3. append one 0 per entered component.
// A value used in a copy is the value of the copy of its defining block D
// in the context c truncated to D's depth: in loop-closed form (sea-lcssa)
// every component containing D contains the use, so D's components are a
// prefix of the use's, and that copy dominates the use's copy. Exit
// arguments (made by sea-lcssa) receive each copy's value on its exit
// edge, so no SSA repair is needed afterwards.
//
// The cut: one block per head copy that would exist at index k (head,
// context with last index k), with the head's argument types, ending in
// sea.unreachable (not an assume of false, which the canonicalizer reports
// as fold.assume-false) that carries kUnrollCutAttr {head id, context} for
// the cut check (Unroll.md step 5). Reaching it means the bound was too
// small for that execution: the program is checked under the assumption
// that no cut is reached.
//
// Names (Unroll.md, "Names"): a copied site op keeps its site and gets the
// copy's context (`ctx [...]`), a copied sea.assert gets it in
// kAssertCtxAttr (its copies share its location), a copied block keeps its
// sea.block_ids and gets the context on its terminator (kBlockCtxAttr). A
// component is named by its head's first id: a program with a loop and no ids
// gets position ids ("<n>", as tagBlockIds under --reach) first. Copies of
// iteration i have the same site, block and context names for every bound above
// i.
//
// It runs at the seaimp level, before sea-lower-seaimp: get / set and the
// region ops are copied like other ops (each copy of a seaimp site op gets
// the context), and Mem2Reg builds the joins of the variables on the
// loop-free result.
//
// Contract.
//   Accepts: a program whose reachable CFG is reducible (an irreducible
//     one is refused, unroll.irreducible, naming a block of the cycle), in
//     loop-closed form (unroll.not-lcssa: run sea-lcssa first), with no
//     site context yet in a loop (unroll.site-context; a site with a
//     context outside every loop or in an unreachable block, such as a
//     summarized sea.loop's iteration at [*], is never copied and keeps
//     it, or goes with its block), block ids on all
//     blocks or
//     none, distinct on heads (unroll.block-ids), no sea.loop
//     (unroll.loop-op: sea-inline-loops first), and bound >= 1
//     (unroll.bound; there is no default).
//   Produces: a loop-free program (checked: sea-unroll.postcondition) of
//     the copies, in the order they were made (deterministic: a FIFO from
//     the entry copy, successors in order, ops cloned in order), and the
//     cut blocks; blocks not reachable from the entry are gone. A program
//     without a loop is unchanged.
//   Reports: kUnrollStatsAttr (bound, copies, cuts, loops) on the program
//     when it had a loop; the lower.unroll log event.
//
//===----------------------------------------------------------------------===//

#include "sea/Transforms/Unroll.h"

#include "PassUtils.h"
#include "sea/Analysis/Wto.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Support/Diag.h"
#include "sea/Support/Log.h"
#include "sea/Transforms/Lcssa.h"
#include "sea/Transforms/Passes.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/Pass/Pass.h"
#include "llvm/ADT/DenseMap.h"

#include <deque>
#include <memory>

using namespace mlir;

namespace sea {

static log::Tag logUnroll("lower.unroll", 1,
                          "sea-unroll: bound, block copies, cuts, loops");

namespace {

struct Copy {
  Block *orig;
  SmallVector<int64_t, 4> idx;
  ArrayAttr ctx; // null for the empty context
  Block *block;
  IRMapping map;
};

class Unroller {
public:
  Unroller(ProgramOp program, unsigned bound, const UnrollHeadBounds &at)
      : program(program), region(program.getBody()), bound(bound), at(at),
        builder(program.getContext()) {}

  FailureOr<UnrollCounts> run();

private:
  ArrayAttr ctxAttr(ArrayRef<int64_t> idx) {
    if (idx.empty())
      return {};
    SmallVector<Attribute> es;
    for (int64_t i : idx)
      es.push_back(builder.getI64IntegerAttr(i));
    return builder.getArrayAttr(es);
  }
  std::string blockName(Block *b) {
    if (ArrayAttr ids = blockIdsOf(b); ids && !ids.empty())
      if (auto s = dyn_cast<StringAttr>(ids[0]))
        return s.str();
    std::string s;
    llvm::raw_string_ostream os(s);
    b->printAsOperand(os);
    return s;
  }
  Copy *getCopy(Block *orig, ArrayRef<int64_t> idx);
  Block *getCut(Block *head, ArrayRef<int64_t> idx);
  FailureOr<Value> valueIn(Copy &copy, Value w);
  LogicalResult process(Copy &copy);
  LogicalResult checkInput();
  LogicalResult checkHeads(const llvm::StringMap<Block *> &heads);

  /// the bound of the loop headed by `head`
  unsigned boundOf(Block *head) {
    auto it = headBounds.find(head);
    return it == headBounds.end() ? bound : it->second;
  }

  ProgramOp program;
  Region &region;
  unsigned bound;
  const UnrollHeadBounds &at;
  llvm::DenseMap<Block *, unsigned> headBounds;
  OpBuilder builder;
  std::unique_ptr<Wto> wto;
  std::vector<std::unique_ptr<Copy>> copies;
  llvm::DenseMap<std::pair<Block *, Attribute>, Copy *> byKey;
  llvm::DenseMap<std::pair<Block *, Attribute>, Block *> cuts;
  std::deque<Copy *> work;
  UnrollCounts n;
};

Copy *Unroller::getCopy(Block *orig, ArrayRef<int64_t> idx) {
  ArrayAttr ctx = ctxAttr(idx);
  auto [it, inserted] = byKey.try_emplace({orig, ctx}, nullptr);
  if (!inserted)
    return it->second;
  auto c = std::make_unique<Copy>();
  c->orig = orig;
  c->idx.assign(idx.begin(), idx.end());
  c->ctx = ctx;
  c->block = new Block();
  region.push_back(c->block);
  for (BlockArgument a : orig->getArguments())
    c->map.map(a, c->block->addArgument(a.getType(), a.getLoc()));
  it->second = c.get();
  work.push_back(c.get());
  copies.push_back(std::move(c));
  ++n.copies;
  return it->second;
}

Block *Unroller::getCut(Block *head, ArrayRef<int64_t> idx) {
  ArrayAttr ctx = ctxAttr(idx);
  auto [it, inserted] = cuts.try_emplace({head, ctx}, nullptr);
  if (!inserted)
    return it->second;
  Block *cut = new Block();
  region.push_back(cut);
  for (BlockArgument a : head->getArguments())
    cut->addArgument(a.getType(), a.getLoc());
  OpBuilder::InsertionGuard g(builder);
  builder.setInsertionPointToEnd(cut);
  Location loc = head->empty() ? program.getLoc() : head->front().getLoc();
  auto u = UnreachableOp::create(builder, loc);
  NamedAttribute fields[] = {
      builder.getNamedAttr("head", builder.getStringAttr(blockName(head))),
      builder.getNamedAttr("ctx", ctx)};
  u->setAttr(kUnrollCutAttr, builder.getDictionaryAttr(fields));
  it->second = cut;
  ++n.cuts;
  return cut;
}

FailureOr<Value> Unroller::valueIn(Copy &copy, Value w) {
  if (Value m = copy.map.lookupOrNull(w))
    return m;
  Block *def = w.getParentBlock();
  if (def->getParent() != &region || !wto->contains(def))
    return postconditionFailed("sea-unroll",
                               "an operand defined outside the program's "
                               "reachable blocks",
                               program);
  unsigned d = wto->depth(def);
  if (d > copy.idx.size())
    return postconditionFailed(
        "sea-unroll", "a use outside a component that defines its value",
        program);
  auto it = byKey.find({def, ctxAttr(ArrayRef(copy.idx).take_front(d))});
  Value m = it == byKey.end() ? Value() : it->second->map.lookupOrNull(w);
  if (!m)
    return postconditionFailed("sea-unroll",
                               "the copy of a definition is not made before "
                               "its use",
                               program);
  copy.map.map(w, m);
  return m;
}

LogicalResult Unroller::process(Copy &copy) {
  builder.setInsertionPointToEnd(copy.block);
  for (Operation &op : *copy.orig) {
    // the values the op (and the ops of its regions) use from outside it
    bool ok = true;
    op.walk([&](Operation *inner) {
      for (Value x : inner->getOperands()) {
        if (x.getParentRegion() != &region)
          continue; // defined in a region of op
        if (failed(valueIn(copy, x)))
          ok = false;
      }
    });
    if (!ok)
      return failure();
    Operation *c = builder.clone(op, copy.map);
    extendSiteContexts(c, copy.ctx);
  }
  Operation *term = copy.block->getTerminator();
  if (copy.ctx)
    term->setAttr(kBlockCtxAttr, copy.ctx);
  for (unsigned i = 0, e = term->getNumSuccessors(); i < e; ++i) {
    Block *u = copy.orig, *v = copy.orig->getTerminator()->getSuccessor(i);
    WtoEdge edge = wto->edge(u, v);
    SmallVector<int64_t, 4> idx(copy.idx);
    idx.resize(idx.size() - edge.exits.size());
    if (edge.feedback) {
      if (++idx.back() >= int64_t(boundOf(v))) {
        term->setSuccessor(getCut(v, idx), i);
        continue;
      }
    }
    for (size_t k = 0; k < edge.entries.size(); ++k)
      idx.push_back(0);
    term->setSuccessor(getCopy(v, idx)->block, i);
  }
  return success();
}

LogicalResult Unroller::checkInput() {
  if (auto e = wto->irreducibleEdge()) {
    diag::error(
        "unroll.irreducible",
        "sea-unroll: the CFG is irreducible (block " + blockName(e->second) +
            " is entered from " + blockName(e->first) +
            ", not through the head of its loop); only reducible "
            "CFGs are unrolled",
        e->second->empty() ? program.getLoc() : e->second->front().getLoc());
    return failure();
  }
  // a site with a context outside every component, or in an unreachable
  // block (dropped), is never copied (its copy has the empty context):
  // accepted (the summarized iteration of a
  // sea.loop, at [*]: sea-summarize-loops); inside a component its
  // context would be extended again
  Operation *ctxSite = nullptr;
  program.walk([&](NondetSiteOpInterface s) {
    if (!s.getCtxAttr())
      return WalkResult::advance();
    Operation *top = region.findAncestorOpInRegion(*s);
    Block *b = top ? top->getBlock() : nullptr;
    if (b && (!wto->contains(b) || wto->depth(b) == 0))
      return WalkResult::advance();
    ctxSite = s;
    return WalkResult::interrupt();
  });
  if (ctxSite) {
    diag::error("unroll.site-context",
                "sea-unroll: a site in a loop already has a context "
                "(unrolled twice?)",
                ctxSite->getLoc());
    return failure();
  }
  std::string bad = checkLcssa(program);
  if (!bad.empty()) {
    diag::error("unroll.not-lcssa",
                "sea-unroll: the program is not in loop-closed form (" + bad +
                    "); run sea-lcssa first",
                program.getLoc());
    return failure();
  }
  // block ids: all or none; none: positions (the head ids name the cuts)
  bool any =
      llvm::any_of(region, [](Block &b) { return bool(blockIdsOf(&b)); });
  if (any) {
    Operation *first = nullptr;
    if (countBlocksWithoutIds(program, &first)) {
      diag::error("unroll.block-ids",
                  "sea-unroll: some blocks have sea.block_ids and some not",
                  first ? first->getLoc() : program.getLoc());
      return failure();
    }
  } else {
    for (auto [i, b] : llvm::enumerate(region))
      b.getTerminator()->setAttr(kBlockIdsAttr,
                                 builder.getStrArrayAttr({std::to_string(i)}));
  }
  llvm::StringMap<Block *> heads;
  for (unsigned c = 0; c < wto->numComponents(); ++c) {
    Block *h = wto->head(c);
    auto [it, inserted] = heads.try_emplace(blockName(h), h);
    if (!inserted) {
      diag::error("unroll.block-ids",
                  "sea-unroll: two loop heads share the id " + blockName(h),
                  h->empty() ? program.getLoc() : h->front().getLoc());
      return failure();
    }
  }
  if (failed(checkHeads(heads)))
    return failure();
  for (const auto &[id, k] : at)
    headBounds[heads.lookup(id)] = k;
  return success();
}

LogicalResult Unroller::checkHeads(const llvm::StringMap<Block *> &heads) {
  for (const auto &[id, k] : at) {
    if (heads.contains(id))
      continue;
    std::vector<std::string> ids;
    for (const auto &h : heads)
      ids.push_back(h.getKey().str());
    llvm::sort(ids);
    std::string known;
    for (const std::string &h : ids)
      known += (known.empty() ? "" : ", ") + h;
    diag::error("unroll.unknown-head",
                "sea-unroll: no loop of the program has the head id '" + id +
                    "' (a per-loop bound); the loop heads are: " +
                    (known.empty() ? std::string("none") : known),
                program.getLoc());
    return failure();
  }
  return success();
}

FailureOr<UnrollCounts> Unroller::run() {
  n.bound = bound;
  // a sea.loop is unrolled only through its CFG form (sea-vc inlines it
  // first; docs/design/PureLoops.md)
  if (Operation *loop = findLoopOp(program)) {
    diag::error("unroll.loop-op",
                "sea.loop: inline it first (sea-inline-loops; "
                "docs/design/PureLoops.md)",
                loop->getLoc());
    return failure();
  }
  if (bound == 0) {
    diag::error("unroll.bound",
                "sea-unroll: bound must be at least 1 (head executions per "
                "loop and context); there is no default",
                program.getLoc());
    return failure();
  }
  for (const auto &[id, k] : at)
    if (k == 0) {
      diag::error("unroll.bound",
                  "sea-unroll: the bound of the loop headed by '" + id +
                      "' must be at least 1",
                  program.getLoc());
      return failure();
    }
  wto = std::make_unique<Wto>(region);
  n.loops = wto->numComponents();
  if (!n.loops) {
    // a per-loop bound names a head: none here
    if (failed(checkHeads({})))
      return failure();
    return n;
  }
  n.at = at;
  if (failed(checkInput()))
    return failure();

  SmallVector<Block *> origs;
  for (Block &b : region)
    origs.push_back(&b);
  Block *entry = &region.front();
  SmallVector<int64_t, 4> entryIdx(wto->depth(entry), 0);
  getCopy(entry, entryIdx);
  while (!work.empty()) {
    Copy *c = work.front();
    work.pop_front();
    if (failed(process(*c)))
      return failure();
  }
  for (Block *b : origs)
    b->dropAllReferences();
  for (Block *b : origs) {
    b->dropAllDefinedValueUses();
    b->erase();
  }
  if (Wto(region).numComponents())
    return postconditionFailed("sea-unroll", "a loop is left", program);
  return n;
}

class UnrollPass : public PassWrapper<UnrollPass, OperationPass<ProgramOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(UnrollPass)

  UnrollPass() = default;
  UnrollPass(const UnrollPass &other) : PassWrapper(other) {
    given = other.given;
  }
  UnrollPass(unsigned k, UnrollHeadBounds a) : given(std::move(a)) {
    bound = k;
  }

  StringRef getArgument() const final { return "sea-unroll"; }
  StringRef getDescription() const final {
    return "Unroll the loops (WTO components) to `bound` head executions "
           "per context; input in loop-closed form (sea-lcssa)";
  }

  Option<unsigned> bound{*this, "bound",
                         llvm::cl::desc("head executions per loop and "
                                        "context (required, >= 1)"),
                         llvm::cl::init(0)};
  ListOption<std::string> atOpt{
      *this, "at",
      llvm::cl::desc("per-loop bounds, `<head id>=<k>` each (the head id "
                     "the cuts report); other loops use `bound`")};

  void runOnOperation() override {
    ProgramOp program = getOperation();
    UnrollHeadBounds at = given;
    for (const std::string &t : atOpt)
      if (failed(parseUnrollAt(t, "sea-unroll{at}", at)))
        return signalPassFailure();
    FailureOr<UnrollCounts> r = Unroller(program, bound, at).run();
    if (failed(r))
      return signalPassFailure();
    if (!r->loops)
      return markAllAnalysesPreserved();
    MLIRContext *ctx = &getContext();
    auto i64 = IntegerType::get(ctx, 64);
    SmallVector<NamedAttribute> stats;
    auto stat = [&](StringRef key, uint64_t v) {
      stats.push_back(
          NamedAttribute(StringAttr::get(ctx, key), IntegerAttr::get(i64, v)));
    };
    stat("bound", r->bound);
    stat("copies", r->copies);
    stat("cuts", r->cuts);
    stat("loops", r->loops);
    if (!r->at.empty()) {
      SmallVector<NamedAttribute> heads;
      for (const auto &[id, k] : r->at)
        heads.push_back(
            NamedAttribute(StringAttr::get(ctx, id), IntegerAttr::get(i64, k)));
      stats.push_back(NamedAttribute(StringAttr::get(ctx, "at"),
                                     DictionaryAttr::get(ctx, heads)));
    }
    program->setAttr(kUnrollStatsAttr, DictionaryAttr::get(ctx, stats));
    SEA_LOG(logUnroll, log::Flow)
        .kv("bound", r->bound)
        .kv("copies", r->copies)
        .kv("cuts", r->cuts)
        .kv("loops", r->loops)
        .kv("at", r->at.empty() ? std::string("none") : unrollAtText(r->at));
  }

private:
  /// the per-loop bounds given by the constructor (sea-vc)
  UnrollHeadBounds given;
};

class UnrollCutQueryPass
    : public PassWrapper<UnrollCutQueryPass, OperationPass<ProgramOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(UnrollCutQueryPass)

  StringRef getArgument() const final { return "sea-unroll-cut-query"; }
  StringRef getDescription() const final {
    return "The cut query of an unrolled program: asserts -> assumes, each "
           "cut -> an assert of false (Unroll.md step 5)";
  }

  void runOnOperation() override {
    if (failed(makeCutQuery(getOperation())))
      signalPassFailure();
  }
};

} // namespace

void extendSiteContexts(Operation *root, ArrayAttr prefix) {
  if (!prefix || prefix.empty())
    return;
  // the asserts too (kAssertCtxAttr): the copies of one assert share its
  // location, the context tells them apart (sea-vc --split-asserts)
  root->walk([&](AssertOp a) {
    auto own = a->getAttrOfType<ArrayAttr>(kAssertCtxAttr);
    SmallVector<Attribute> es(prefix.begin(), prefix.end());
    if (own)
      es.append(own.begin(), own.end());
    a->setAttr(kAssertCtxAttr, ArrayAttr::get(a->getContext(), es));
  });
  root->walk([&](NondetSiteOpInterface s) {
    if (!s.getSite())
      return;
    ArrayAttr own = s.getCtxAttr();
    if (!own) {
      s->setAttr("ctx", prefix);
      return;
    }
    SmallVector<Attribute> es(prefix.begin(), prefix.end());
    es.append(own.begin(), own.end());
    s->setAttr("ctx", ArrayAttr::get(s->getContext(), es));
  });
}

/// The cut of a cut block's sea.unreachable (kUnrollCutAttr); fails
/// (unroll.cut-query) without its head and ctx.
static FailureOr<UnrollCut> cutOf(UnreachableOp u) {
  auto d = u->getAttrOfType<DictionaryAttr>(kUnrollCutAttr);
  auto head = d ? d.getAs<StringAttr>("head") : StringAttr();
  auto ctx = d ? d.getAs<ArrayAttr>("ctx") : ArrayAttr();
  if (!head || !ctx) {
    diag::error("unroll.cut-query",
                "a cut without its head and context (sea.unroll_cut)",
                u.getLoc());
    return failure();
  }
  return UnrollCut{head.str(), ctxEntries(ctx)};
}

FailureOr<SmallVector<UnrollCut>> unrollCuts(ProgramOp program) {
  SmallVector<UnrollCut> cuts;
  WalkResult r = program.walk([&](UnreachableOp u) {
    if (!u->hasAttr(kUnrollCutAttr))
      return WalkResult::advance();
    FailureOr<UnrollCut> c = cutOf(u);
    if (failed(c))
      return WalkResult::interrupt();
    cuts.push_back(std::move(*c));
    return WalkResult::advance();
  });
  if (r.wasInterrupted())
    return failure();
  return cuts;
}

FailureOr<SmallVector<UnrollCut>> makeCutQuery(ProgramOp program) {
  SmallVector<UnrollCut> cuts;
  // the cuts become the query's targets: nothing rests on the bound any
  // more (no assume.unroll-bound for the cut query's job)
  program->removeAttr(kUnrollStatsAttr);
  SmallVector<UnreachableOp> sites;
  SmallVector<AssertOp> asserts;
  program.walk([&](Operation *op) {
    if (auto u = dyn_cast<UnreachableOp>(op); u && u->hasAttr(kUnrollCutAttr))
      sites.push_back(u);
    else if (auto a = dyn_cast<AssertOp>(op))
      asserts.push_back(a);
  });
  OpBuilder b(program.getContext());
  // an assert whose condition is built from a sea.box.all (through i1
  // sea.and / sea.or, the shapes sea-lower-box-all accepts): a box.all has
  // no assume polarity (its lowering is exact only asserted), so the assert
  // is dropped, not assumed. Sound for the cut query: it assumes less, so
  // it can only find more reachable cuts.
  auto usesBoxAll = [](Value c) {
    SmallVector<Value> work{c};
    llvm::SmallPtrSet<Operation *, 8> seen;
    while (!work.empty()) {
      Operation *d = work.pop_back_val().getDefiningOp();
      if (!d || !seen.insert(d).second)
        continue;
      if (isa<BoxAllOp>(d))
        return true;
      if (isa<AndOp, OrOp>(d))
        work.append(d->operand_begin(), d->operand_end());
    }
    return false;
  };
  // the program's assertion, assumed
  for (AssertOp a : asserts) {
    if (usesBoxAll(a.getCond())) {
      a.erase();
      continue;
    }
    b.setInsertionPoint(a);
    auto as = AssumeOp::create(b, a.getLoc(), a.getCond());
    for (NamedAttribute attr : a->getDiscardableAttrs())
      as->setAttr(attr.getName(), attr.getValue());
    a.erase();
  }
  auto i1 = b.getI1Type();
  for (UnreachableOp u : sites) {
    FailureOr<UnrollCut> fc = cutOf(u);
    if (failed(fc))
      return failure();
    UnrollCut c = std::move(*fc);
    Location loc = NameLoc::get(
        b.getStringAttr(kUnrollCutLocPrefix + std::to_string(cuts.size())),
        u.getLoc());
    b.setInsertionPoint(u);
    Value f = ConstOp::create(b, u.getLoc(), i1, IntegerAttr::get(i1, 0));
    AssertOp::create(b, loc, f);
    // a block id of its own, as the copies have theirs (kBlockIdsAttr)
    HaltOp::create(b, u.getLoc())
        ->setAttr(
            kBlockIdsAttr,
            b.getStrArrayAttr(
                {(kUnrollCutLocPrefix + std::to_string(cuts.size())).str()}));
    u.erase();
    cuts.push_back(std::move(c));
  }
  return cuts;
}

LogicalResult blockCut(ProgramOp query, unsigned index) {
  AssertOp found;
  query.walk([&](AssertOp a) {
    if (auto n = dyn_cast<NameLoc>(a.getLoc()))
      if (cutIndexOf(n.getName().getValue()) == index) {
        found = a;
        return WalkResult::interrupt();
      }
    return WalkResult::advance();
  });
  auto halt = found ? dyn_cast_or_null<HaltOp>(found->getNextNode()) : HaltOp();
  if (!halt) {
    diag::error("unroll.cut-query",
                "no assert of cut " + std::to_string(index) +
                    " (followed by its halt) in the cut query",
                query.getLoc());
    return failure();
  }
  OpBuilder b(halt);
  auto u = UnreachableOp::create(b, found.getLoc());
  if (Attribute ids = halt->getAttr(kBlockIdsAttr))
    u->setAttr(kBlockIdsAttr, ids);
  halt.erase();
  found.erase();
  return success();
}

std::optional<unsigned> cutIndexOf(StringRef locName) {
  unsigned n;
  if (!locName.consume_front(kUnrollCutLocPrefix) ||
      locName.getAsInteger(10, n))
    return std::nullopt;
  return n;
}

std::unique_ptr<Pass> createUnrollCutQueryPass() {
  return std::make_unique<UnrollCutQueryPass>();
}

FailureOr<UnrollCounts> unrollProgram(ProgramOp program, unsigned bound,
                                      const UnrollHeadBounds &at) {
  return Unroller(program, bound, at).run();
}

std::string unrollAtText(const UnrollHeadBounds &at) {
  std::string s;
  for (const auto &[id, k] : at)
    s += (s.empty() ? "" : ",") + id + ":" + std::to_string(k);
  return s;
}

bool parseUnrollAt(StringRef text, StringRef what, UnrollHeadBounds &at,
                   std::string &error) {
  auto [head, k] = text.rsplit('=');
  unsigned n = 0;
  if (!text.contains('=') || head.empty() || k.getAsInteger(10, n) || !n) {
    error = (what + ": '" + text + "' is not <head id>=<k> with k >= 1").str();
    return false;
  }
  at[head.str()] = n;
  return true;
}

LogicalResult parseUnrollAt(StringRef text, StringRef what,
                            UnrollHeadBounds &at) {
  std::string error;
  if (parseUnrollAt(text, what, at, error))
    return success();
  diag::error("unroll.bound", error);
  return failure();
}

std::unique_ptr<Pass> createUnrollPass() {
  return std::make_unique<UnrollPass>();
}
std::unique_ptr<Pass> createUnrollPass(unsigned bound, UnrollHeadBounds at) {
  return std::make_unique<UnrollPass>(bound, std::move(at));
}

} // namespace sea
