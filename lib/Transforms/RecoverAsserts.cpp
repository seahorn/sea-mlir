// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- RecoverAsserts.cpp - SeaHorn's one error block -> one assert per site =//
//
// The inverse of sea-merge-asserts on SeaHorn's output (design:
// docs/design/RecoverAsserts.md). SeaHorn exports a C program as its error
// slice: every sassert's failure is a branch towards one error block
// `sea.assert 0; sea.halt`, and a branch whose other side cannot reach the
// error any more is pruned to `sea.assume !X; sea.br` towards it. This pass
// puts one sea.assert at each place a path enters the failing region, so
// sea-split-asserts can make one query per site and sea-merge-asserts
// gives back a one-assert program.
//
// The failing region F is decided on ops. A blocking op can end an
// execution without a failure: sea.assume, sea.unreachable, sea.halt, a
// premise assert, and the ops sea-vc's lowering turns into an assume
// (isBlocking); an assert cannot (it fails, or the execution goes on). If
// the error block E holds a blocking op before its `assert 0` (an assume:
// the output of sea-sink-assumes), E is split right after the last one and
// only the tail is E. F is the least set with E in it and every block that
// holds no blocking op and whose successors are all in F. Every execution
// that enters a block of F fails, in the IR and in the lowered program: on
// every path from it to E's `assert 0` it can only fail an assert or go
// on. A site is an edge from a block B reachable from the entry, outside
// F, into F:
//   edge    B ends in `cond_br c, ^t, ^f`, one target in F
//             -> `assert c'; br <the other target>` (c' = c if ^f is in F,
//                else not c): an execution fails here iff it took the edge.
//   assume  B ends in `br` (or a cond_br with both targets) into F and its
//           last check or blocking op is `assume a` (no assert, no
//           blocking op after it)
//             -> `assert not a` in its place, the block ends in
//                sea.unreachable: the execution failed iff it went on.
//   residual  any other edge into F (B's last check or blocking op is an
//           assert or a lowered assume): stays an edge into F; E stays,
//           reported.
// Each rewrite is exact per execution: an execution fails a recovered
// assert iff it enters F in the input, and fails there; so the result
// fails iff the input does. Blocks no path from the entry reaches any more
// (F, unless a residual edge keeps it, and blocks dead in the input) are
// erased, with the asserts in them (an assert in F only fails executions
// that fail anyway).
//
// Markers (mode B, option markers, default false): every assert of a
// reachable block outside F is a marker (the sassert sites of an export
// that keeps them; no producer emits these today, SeaHorn's exporter drops
// them; the option stays to be judged by use). Each
// site whose condition (up to `xor 1` negations) is the condition of a
// marker that dominates it is matched: its assert becomes an assume (the
// marker already checked the condition on every path to it: exact).
// Unmatched sites stay asserts (warning recover-asserts.unmatched-site),
// markers no site matched stay (warning recover-asserts.unmatched-marker).
// Without the option the other asserts are left alone, with no warning.
//
// Conjuncts (option split-conjuncts, default true; =false keeps one assert
// per site): a recovered condition that is a conjunction (`and`, `select
// c, x, 0`, a negated `or` / `select c, 1, x`, through `xor 1` negations)
// becomes one assert per conjunct, each at the location of its conjunct's
// definition when that has a source position: the sasserts -O3 merged
// into one branch into the error (`or.cond`). Only recovered conditions
// are split, never another branch. Exact: `assert a; assert b` fails iff
// `assert a & b` does, on every execution.
//
// Contract.
//   Accepts: a program whose asserts are (1) one `sea.assert` of constant 0
//     right before the only sea.halt (print ops aside), the error block E,
//     and (2) any number of other asserts (markers with the option). A program
//     with no assert is left alone; so is one with asserts but no constant-0
//     assert (warning recover-asserts.no-error-block: nothing to recover). A
//     constant-0 assert not right before the halt, a second one, or several
//     halts next to the error block is error recover-asserts.form; a sea.loop
//     is error recover-asserts.loop-op (sea-inline-loops first).
//   Produces: no edge into F but the residual ones; E (and its halt) only
//     if one is left; no op without side effects that the rewrite left
//     dead (eraseOrphans); every recovered assert carries `sea.recovered =
//     "edge" | "assume"` (and, when made of a split condition,
//     `sea.recovered_conjunct = array<i64: i, n>`, conjunct i of n) and a
//     location with a source position when the
//     input had one. Counts on the program: `sea.recover_asserts = {edge,
//     assume, residual, conjuncts (asserts made of split conditions),
//     trivial (sites whose every conjunct is constant 1: no assert, the
//     site cannot fail), markers, matched}`. Checked.
//
//===----------------------------------------------------------------------===//

#include "PassUtils.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Support/Diag.h"
#include "sea/Transforms/Passes.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/Dominance.h"
#include "mlir/IR/Matchers.h"
#include "mlir/Pass/Pass.h"

#include "llvm/ADT/SetVector.h"

using namespace mlir;

namespace sea {
namespace {

bool isCheck(Operation *op) {
  return isa<AssumeOp, AssertOp, UnreachableOp, HaltOp, LoopOp>(op);
}

/// Is `v` a constant (folded from constants by pure ops)?
bool isConstantValue(Value v) { return foldConstant(v).has_value(); }

/// Can `op` end an execution without a failure, in the IR or in sea-vc's
/// lowering? In the IR: an assume, an unreachable, a halt (an assert
/// cannot: it fails, or the execution goes on), and a premise assert
/// (kPremiseAttr: its failure is not the property's). In the lowering,
/// the ops a pass turns into a sea.assume (docs/design/RecoverAsserts.md,
/// "Exactness"): an allocation of non-constant size (sea-place-static,
/// symbolic-size=assume, the default), a memset / memmove of non-constant
/// length (sea-expand-memset, mode=assume, without --seam), a sea.box.all
/// (sea-lower-box-all: an assume over its fresh index), and an op with a
/// no-wrap flag (sea-wrap-flags, mode=assume; not in sea-vc's lowering,
/// counted so a later run of it keeps the recovery exact). The seaimp
/// forms of the allocations and memory operations count when any
/// integer operand is not a constant. Over-approximating is exact: a block
/// with a blocking op is only kept out of F.
bool isBlocking(Operation *op) {
  if (isa<AssumeOp, UnreachableOp, HaltOp, LoopOp, BoxAllOp>(op))
    return true;
  if (isa<AssertOp>(op) && op->hasAttr(kPremiseAttr))
    return true;
  if (isa<AllocaOp, MallocOp>(op))
    return !isConstantValue(op->getOperand(0));
  if (auto ms = dyn_cast<MemSetOp>(op))
    return !isConstantValue(ms.getLen());
  if (auto mv = dyn_cast<MemMoveOp>(op))
    return !isConstantValue(mv.getLen());
  if (isa<AddOp, SubOp, MulOp, ShlOp, AbsOp>(op) &&
      (op->hasAttr("nsw") || op->hasAttr("nuw")))
    return true;
  StringRef name = op->getName().getStringRef();
  if (name == "seaimp.alloca" || name == "seaimp.malloc" ||
      name == "seaimp.memset" || name == "seaimp.memmove")
    return llvm::any_of(op->getOperands(), [](Value v) {
      return isa<IntegerType>(v.getType()) && !isConstantValue(v);
    });
  return false;
}

bool hasSourcePosition(Location loc) {
  bool found = false;
  loc->walk([&](Location l) {
    if (auto f = dyn_cast<FileLineColLoc>(l);
        f && !f.getFilename().getValue().ends_with(".mlir"))
      found = true;
    return found ? WalkResult::interrupt() : WalkResult::advance();
  });
  return found;
}

/// `v` without its `xor 1` negations: (base, negated).
std::pair<Value, bool> stripNot(Value v) {
  bool neg = false;
  while (auto x = v.getDefiningOp<XorOp>()) {
    if (matchPattern(x.getRhs(), m_One()))
      v = x.getLhs();
    else if (matchPattern(x.getLhs(), m_One()))
      v = x.getRhs();
    else
      break;
    neg = !neg;
  }
  return {v, neg};
}

/// The conjuncts of `v` (negated if `neg`), as (base, negated) leaves.
void conjuncts(Value v, bool neg,
               SmallVectorImpl<std::pair<Value, bool>> &out) {
  auto [base, n] = stripNot(v);
  neg ^= n;
  Operation *def = base.getDefiningOp();
  Value a, b;
  // and-shaped when not negated, or-shaped when negated (De Morgan)
  if (auto op = dyn_cast_or_null<AndOp>(def); op && !neg) {
    a = op.getLhs(), b = op.getRhs();
  } else if (auto op = dyn_cast_or_null<OrOp>(def); op && neg) {
    a = op.getLhs(), b = op.getRhs();
  } else if (auto s = dyn_cast_or_null<SelectOp>(def);
             s && s.getType().isInteger(1)) {
    // select c, x, 0 = c & x; select c, 1, x = c | x
    if (!neg && matchPattern(s.getFalseValue(), m_Zero()))
      a = s.getCondition(), b = s.getTrueValue();
    else if (neg && matchPattern(s.getTrueValue(), m_One()))
      a = s.getCondition(), b = s.getFalseValue();
  }
  if (!a) {
    out.push_back({base, neg});
    return;
  }
  conjuncts(a, neg, out);
  conjuncts(b, neg, out);
}

/// Erases the ops of `work` that are dead, and then the operands' defining
/// ops this leaves dead, transitively: the ops whose last use the rewrite
/// removed (the condition of a branch it replaced, the select and
/// constants of a split or.cond, a negation it built and did not use).
/// Only ops without side effects (isOpTriviallyDead: a sea.nondet stays).
/// Never an op that was dead in the input: each op it erases had a use
/// the rewrite removed, or was an operand of an op it erases.
void eraseOrphans(SmallVector<Operation *> work) {
  llvm::SmallPtrSet<Operation *, 16> erased;
  while (!work.empty()) {
    Operation *op = work.pop_back_val();
    if (erased.contains(op) || !isOpTriviallyDead(op))
      continue;
    for (Value v : op->getOperands())
      if (Operation *d = v.getDefiningOp())
        work.push_back(d);
    erased.insert(op);
    op->erase();
  }
}

class RecoverAssertsPass
    : public PassWrapper<RecoverAssertsPass, OperationPass<ProgramOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(RecoverAssertsPass)

  RecoverAssertsPass() = default;
  RecoverAssertsPass(const RecoverAssertsPass &other) : PassWrapper(other) {}

  StringRef getArgument() const final { return "sea-recover-asserts"; }
  StringRef getDescription() const final {
    return "SeaHorn's one error block -> one sea.assert per edge into it "
           "(the inverse of sea-merge-asserts; docs/design/"
           "RecoverAsserts.md)";
  }

  void runOnOperation() override;

  Option<bool> splitConjuncts{
      *this, "split-conjuncts",
      llvm::cl::desc("One assert per conjunct of a recovered condition "
                     "(sasserts -O3 merged into one branch into the "
                     "error); =false: one assert per site"),
      llvm::cl::init(true)};
  Option<bool> useMarkers{
      *this, "markers",
      llvm::cl::desc("Mode B: a recovered site whose condition a dominating "
                     "assert of the input checks becomes an assume, with "
                     "warnings for the unmatched (default false: other "
                     "asserts are left alone)"),
      llvm::cl::init(false)};
};

void RecoverAssertsPass::runOnOperation() {
  ProgramOp program = getOperation();
  if (Operation *loop = findLoopOp(program)) {
    diag::error("recover-asserts.loop-op",
                "sea.loop: inline it first (sea-inline-loops; "
                "docs/design/PureLoops.md)",
                loop->getLoc());
    return signalPassFailure();
  }
  SmallVector<AssertOp> asserts;
  SmallVector<HaltOp> halts;
  program.walk([&](AssertOp a) { asserts.push_back(a); });
  program.walk([&](HaltOp h) { halts.push_back(h); });
  if (asserts.empty())
    return;
  auto refuse = [&](const Twine &why, Location loc) {
    diag::error("recover-asserts.form", "sea-recover-asserts: " + why, loc);
    signalPassFailure();
  };
  // the error marker: the assert of constant 0 right before the only halt
  AssertOp error;
  SmallVector<AssertOp> markers;
  for (AssertOp a : asserts) {
    if (matchPattern(a.getCond(), m_Zero())) {
      Operation *next = nextNonPrintOp(a);
      if (error || !next || !isa<HaltOp>(next))
        return refuse("an assert of constant 0 that is not the error block "
                      "(the only one, right before the halt)",
                      a.getLoc());
      error = a;
    } else {
      markers.push_back(a);
    }
  }
  // asserts but no error block: already one assert per site (an export
  // that keeps the sassert sites and cuts the error paths); nothing to do
  if (!error) {
    diag::warn("recover-asserts.no-error-block",
               "no error block (an assert of constant 0 before the halt): "
               "left as it is",
               program.getLoc());
    return;
  }
  if (halts.size() != 1)
    return refuse("several sea.halt ops (expected SeaHorn's error slice)",
                  halts.back().getLoc());

  Region &body = program.getBody();
  Block *entry = &body.front();
  // the blocks a path from the entry reaches: sites, residual edges and
  // markers are taken from these only (a dead block is erased at the end)
  auto reachable = [&]() {
    llvm::SmallPtrSet<Block *, 16> seen;
    SmallVector<Block *> todo{entry};
    while (!todo.empty()) {
      Block *blk = todo.pop_back_val();
      if (seen.insert(blk).second)
        llvm::append_range(todo, blk->getSuccessors());
    }
    return seen;
  };
  llvm::SmallPtrSet<Block *, 16> reach = reachable();
  // E itself is in F only from its last blocking check on: an assume
  // before the error assert (e.g. sea-sink-assumes' output) decides whether
  // an execution that enters E fails. E is split right after it; the head
  // is an ordinary block, the tail is E.
  Block *errBlock = error->getBlock();
  OpBuilder b(&getContext());
  Operation *lastBlocking = nullptr;
  for (Operation *op = &errBlock->front(); op != error.getOperation();
       op = op->getNextNode())
    if (isBlocking(op))
      lastBlocking = op;
  if (lastBlocking) {
    Block *tail = errBlock->splitBlock(lastBlocking->getNextNode());
    b.setInsertionPointToEnd(errBlock);
    BrOp::create(b, error.getLoc(), ValueRange{}, tail);
    if (reach.contains(errBlock))
      reach.insert(tail);
    errBlock = tail;
  }
  Location errLoc = errBlock->getTerminator()->getLoc();
  // F: least fixpoint from E backwards; a block of F holds no blocking
  // check (E's halt comes after its assert 0, which fails first)
  llvm::SmallPtrSet<Block *, 16> fail{errBlock};
  SmallVector<Block *> work{errBlock};
  while (!work.empty()) {
    Block *blk = work.pop_back_val();
    for (Block *pred : blk->getPredecessors()) {
      if (fail.contains(pred))
        continue;
      if (llvm::any_of(*pred, [](Operation &op) { return isBlocking(&op); }))
        continue;
      if (!llvm::all_of(pred->getSuccessors(),
                        [&](Block *s) { return fail.contains(s); }))
        continue;
      fail.insert(pred);
      work.push_back(pred);
    }
  }
  // markers: the other asserts of reachable blocks outside F (an assert in
  // F is erased with it: every execution that reaches it fails anyway)
  llvm::erase_if(markers, [&](AssertOp m) {
    return !useMarkers || !reach.contains(m->getBlock()) ||
           fail.contains(m->getBlock());
  });
  if (fail.contains(entry)) {
    // every execution fails at once: nothing to recover
    diag::warn("recover-asserts.entry-fails",
               "the entry block is in the failing region: every execution "
               "fails, no site to recover",
               program.getLoc());
    return;
  }

  // the sites, collected on the input
  enum class Kind { Edge, Assume };
  struct Site {
    Kind kind;
    Block *blk;
    AssumeOp assume; // Kind::Assume
    bool failOnTrue; // Kind::Edge: the true target is in F
  };
  SmallVector<Site> sites;
  unsigned residual = 0;
  llvm::SetVector<Block *> preds;
  for (Block &blk : body)
    if (reach.contains(&blk) && !fail.contains(&blk) &&
        llvm::any_of(blk.getSuccessors(),
                     [&](Block *s) { return fail.contains(s); }))
      preds.insert(&blk);
  for (Block *blk : preds) {
    Operation *term = blk->getTerminator();
    if (auto cbr = dyn_cast<CondBrOp>(term)) {
      bool inT = fail.contains(cbr.getTrueDest()),
           inF = fail.contains(cbr.getFalseDest());
      if (inT != inF) {
        sites.push_back({Kind::Edge, blk, {}, inT});
        continue;
      }
    }
    // the block's end fails: its last check or blocking op, if an assume
    // (an op after it the lowering turns into an assume would block an
    // execution the recovered assert fails)
    Operation *last = nullptr;
    for (Operation &op : *blk)
      if (isCheck(&op) || isBlocking(&op))
        last = &op;
    if (auto a = dyn_cast_or_null<AssumeOp>(last)) {
      sites.push_back({Kind::Assume, blk, a, false});
      continue;
    }
    ++residual;
  }

  MLIRContext *ctx = &getContext();
  auto i1 = IntegerType::get(ctx, 1);
  auto notOf = [&](Location loc, Value v) -> Value {
    auto [base, neg] = stripNot(v);
    if (neg)
      return base;
    // without names: `loc` may be v's own (a conjunct's, or the condition's
    // when the site has no position), and the name names v, not its
    // negation (a weak print of the name must not show !v; FactFolds.md K8)
    Location at = withoutNames(loc);
    Value one = ConstOp::create(b, at, i1, IntegerAttr::get(i1, 1));
    return XorOp::create(b, at, i1, v, one);
  };
  auto siteLoc = [&](Location primary, Value cond) -> Location {
    if (hasSourcePosition(primary))
      return primary;
    if (Operation *d = cond.getDefiningOp())
      if (hasSourcePosition(d->getLoc()))
        return d->getLoc();
    return primary;
  };
  // built lazily at the first query, after the rewrite: dominance in the
  // recovered CFG (the dead blocks are still there, unreachable from the
  // entry, so they do not weaken it)
  DominanceInfo dom(program);
  auto matches = [&](AssertOp site) {
    auto key = stripNot(site.getCond());
    for (AssertOp m : markers)
      if (stripNot(m.getCond()) == key &&
          dom.properlyDominates(m.getOperation(), site.getOperation()))
        return m;
    return AssertOp();
  };
  // the ops whose last use the rewrite may remove: the defining ops of the
  // conditions of the erased branches and assumes, and of the negations
  // built for a whole condition that its conjuncts' asserts replace (or
  // that a trivial site drops); erased at the end if dead then
  llvm::SetVector<Operation *> orphanRoots;
  auto mayOrphan = [&](Value v) {
    if (Operation *d = v.getDefiningOp())
      orphanRoots.insert(d);
  };
  unsigned nEdge = 0, nAssume = 0, nConj = 0, nMatched = 0, nTrivial = 0;
  llvm::SmallPtrSet<Operation *, 8> usedMarkers;
  SmallVector<AssertOp> recovered;
  // one assert per conjunct (or one for the whole condition)
  auto emitAsserts = [&](Location loc, Value cond, StringRef kind) {
    SmallVector<std::pair<Value, bool>> leaves;
    if (splitConjuncts) {
      conjuncts(cond, false, leaves);
      // a conjunct that never fails (an arm sccp has not folded yet)
      llvm::erase_if(leaves, [](std::pair<Value, bool> l) {
        return matchPattern(l.first, l.second ? m_Zero() : m_One());
      });
      if (leaves.empty()) {
        ++nTrivial;
        return;
      }
    }
    if (leaves.size() <= 1) {
      leaves.clear();
      leaves.push_back({cond, false});
    } else {
      nConj += leaves.size();
    }
    for (auto [idx, leaf] : llvm::enumerate(leaves)) {
      auto [v, neg] = leaf;
      Location l = loc;
      if (leaves.size() > 1)
        l = siteLoc(v.getDefiningOp() ? v.getDefiningOp()->getLoc() : loc, v);
      if (leaves.size() > 1 && !hasSourcePosition(l))
        l = loc;
      Value c = neg ? notOf(l, v) : v;
      auto a = AssertOp::create(b, l, c);
      a->setAttr("sea.recovered", StringAttr::get(ctx, kind));
      // which conjunct of how many (1-based): the part's name when several
      // conjuncts share the site's location
      if (leaves.size() > 1)
        a->setAttr(
            kRecoveredConjunctAttr,
            b.getDenseI64ArrayAttr({int64_t(idx) + 1, int64_t(leaves.size())}));
      recovered.push_back(a);
    }
  };
  for (Site &s : sites) {
    if (s.kind == Kind::Edge) {
      auto cbr = cast<CondBrOp>(s.blk->getTerminator());
      b.setInsertionPoint(cbr);
      Value c = cbr.getCondition();
      Location loc = siteLoc(cbr.getLoc(), c);
      Value ok = s.failOnTrue ? notOf(loc, c) : c;
      emitAsserts(loc, ok, "edge");
      mayOrphan(c);
      mayOrphan(ok);
      auto br = s.failOnTrue
                    ? BrOp::create(b, cbr.getLoc(), cbr.getFalseDestOperands(),
                                   cbr.getFalseDest())
                    : BrOp::create(b, cbr.getLoc(), cbr.getTrueDestOperands(),
                                   cbr.getTrueDest());
      br->setDiscardableAttrs(cbr->getDiscardableAttrDictionary());
      cbr.erase();
      ++nEdge;
    } else {
      AssumeOp a = s.assume;
      b.setInsertionPoint(a);
      Location loc = siteLoc(a.getLoc(), a.getCond());
      Value ok = notOf(loc, a.getCond());
      emitAsserts(loc, ok, "assume");
      mayOrphan(a.getCond());
      mayOrphan(ok);
      a.erase();
      Operation *term = s.blk->getTerminator();
      b.setInsertionPoint(term);
      UnreachableOp::create(b, term->getLoc());
      term->erase();
      ++nAssume;
    }
  }
  // markers: a site a dominating marker checks already is assumed
  for (AssertOp a : recovered) {
    AssertOp m = markers.empty() ? AssertOp() : matches(a);
    if (!m) {
      if (!markers.empty())
        diag::warn("recover-asserts.unmatched-site",
                   "a recovered site no marker assert checks", a.getLoc());
      continue;
    }
    usedMarkers.insert(m);
    b.setInsertionPoint(a);
    auto as = AssumeOp::create(b, a.getLoc(), a.getCond());
    as->setAttr("sea.recovered", a->getAttr("sea.recovered"));
    a.erase();
    ++nMatched;
  }
  for (AssertOp m : markers)
    if (!usedMarkers.contains(m))
      diag::warn("recover-asserts.unmatched-marker",
                 "a marker assert no recovered site matches", m.getLoc());
  // blocks no path from the entry reaches any more
  llvm::SmallPtrSet<Block *, 16> live;
  work.assign({entry});
  while (!work.empty()) {
    Block *blk = work.pop_back_val();
    if (live.insert(blk).second)
      llvm::append_range(work, blk->getSuccessors());
  }
  const bool errLive = live.contains(errBlock);
  SmallVector<Block *> dead;
  for (Block &blk : body)
    if (!live.contains(&blk))
      dead.push_back(&blk);
  // the values of live blocks that ops of dead ones use (a print of the
  // condition in the error block)
  for (Block *blk : dead)
    for (Operation &op : *blk)
      for (Value v : op.getOperands())
        if (Operation *d = v.getDefiningOp(); d && live.contains(d->getBlock()))
          orphanRoots.insert(d);
  for (Block *blk : dead)
    blk->dropAllDefinedValueUses();
  for (Block *blk : dead)
    for (Operation &op : *blk)
      op.dropAllReferences();
  for (Block *blk : dead)
    blk->erase();
  eraseOrphans(orphanRoots.takeVector());
  if (residual)
    diag::warn("recover-asserts.residual",
               "an edge into the failing region from a block whose last "
               "check or blocking op is not an assume (an assert, or an op "
               "the lowering turns into an assume): kept (reaching it "
               "fails)",
               errLoc);
  program->setAttr(
      "sea.recover_asserts",
      b.getDictionaryAttr(
          {b.getNamedAttr("edge", b.getI64IntegerAttr(nEdge)),
           b.getNamedAttr("assume", b.getI64IntegerAttr(nAssume)),
           b.getNamedAttr("residual", b.getI64IntegerAttr(residual)),
           b.getNamedAttr("conjuncts", b.getI64IntegerAttr(nConj)),
           b.getNamedAttr("trivial", b.getI64IntegerAttr(nTrivial)),
           b.getNamedAttr("markers", b.getI64IntegerAttr(markers.size())),
           b.getNamedAttr("matched", b.getI64IntegerAttr(nMatched))}));
  // postcondition: an edge into F only if residual; E only then
  unsigned intoF = 0;
  for (Block &blk : body)
    if (!fail.contains(&blk))
      for (Block *s : blk.getSuccessors())
        if (fail.contains(s))
          ++intoF;
  if ((residual == 0) != (intoF == 0) || (residual > 0) != errLive) {
    (void)postconditionFailed("sea-recover-asserts",
                              "an edge into the failing region left", program);
    return signalPassFailure();
  }
}

} // namespace

std::unique_ptr<Pass> createRecoverAssertsPass(bool markers) {
  auto p = std::make_unique<RecoverAssertsPass>();
  p->useMarkers = markers;
  return p;
}

} // namespace sea
