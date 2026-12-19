// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- Passes.cpp - pass registration and the VC lowering pipeline -*- C++ -*-//
//
// The VC lowering brings a program into the form sea-vc encodes (see
// sea-vc --agent=verify, INPUT FORM). Order and why:
//  -2. sea-verify-shadow         the shadow-memory refusals (a verifier;
//                                docs/design/ShadowMemories.md), on the
//                                program as written
//  -1. sea-apply-tracking        tracking markers -> `tracked` updates (part
//                                of the meaning, not an optimization)
//  -1'. sea-lower-box-all        sea.box.all in assert polarity -> its
//                                body at one arbitrary index of the box
//                                (docs/design/BoxAll.md): before sccp,
//                                which cannot see into the region, and
//                                before every pass that is not written for
//                                region ops; refusals stop the lowering
//  -1''. sea-merge-witnesses     (sea-vc --merge-witnesses, with the
//                                box lowering in witness form) witness
//                                nondets share one nondet, their
//                                addresses one term
//                                (docs/design/WitnessMerge.md); safety
//                                query only
//   0. sccp                      (upstream) first: values computed from
//                                constants become sea.const (by the op
//                                folders = evalPureOp), so allocation sizes
//                                (placement) and memset / memmove /
//                                memhavoc lengths (expand-memset, the VC's
//                                store chains) are constants, not symbolic
//                                (calloc's n * size: treating it as
//                                symbolic once made a verdict wrong). Ops
//                                with nsw / nuw fold only constants that
//                                keep the promise; nondet sites
//                                stay; the CFG is kept (dead blocks too).
//                                Not canonicalize here: only constants are
//                                wanted before the lowerings
//   0a. sea-normalize-bool       (with sccp's switch, fold; sea-vc
//                                --lower-disable=normalize-bool) the i1
//                                normal forms (FactFolds.md, K8), before
//                                the cse that merges a negated comparison
//                                with an inverse one and every fact fold
//   0'. cse                      (upstream; opt, sea-vc --lower-opt) merges
//                                equal pure values (A-INB accesses: one
//                                per distinct load / store left). Ops with
//                                effects (allocations, nondets, sea.mem.const
//                                = an allocation, memory updates, asserts,
//                                prints) never merge
//   1. sea-scalarize-structs     first real lowering: placement retypes
//                                pointers, not the pointer fields of struct
//                                types
//   2. sea-lower-shadow,         abstract programs only: pair keys
//                                (sea.shadow.key) of the shadow memories
//                                not of the per-object form
//      sea-expand-box-set        the sets of those memories left by the
//                                first run (defer-pointer-shadow), expanded
//                                over their keys: offsets do not wrap
//      sea-lower-tracking,       abstract programs only: modification
//      (sea-drop-fresh-memhavoc first: a no-op memhavoc is not a tracked
//      modification either)
//      sea-lower-fat-pointers    tracking -> shadow memory keyed by object
//                                base; offsets / sizes made explicit, so
//                                sea.ptr.base / dereferenceable can be
//                                placed (both need pointers' objects)
//      sea-place-static          abstract programs only (!sea.ptr anywhere,
//                                struct fields included: sea::isAbstract)
//   3. sea-expand-memset         symbolic lengths (the array encoding has
//                                only store chains); adds blocks, so before 4
//   3'. sea-assume-fold          (with sccp's switch, fold; sea-vc
//                                --lower-disable=assume-fold) uses of an i1
//                                that a dominating assume or assert fixes
//                                (its condition, conjuncts, negations;
//                                `select c, x, false` is a conjunction,
//                                `select c, true, x` a disjunction), or
//                                that every edge into a dominating block
//                                fixes (cond_br %c: 1 on the true edge, 0
//                                on the false one), become constants:
//                                exact (an assert is an
//                                assume for the code it dominates); the
//                                constant branches and dead blocks go at 7
//                                (docs/design/AssumeFold.md). Before 4:
//                                the program's asserts are still in place,
//                                so a later check of a condition an
//                                earlier one fixed becomes constant and 4
//                                drops it (1) or makes it a failure (0);
//                                the fold needs no merged form. After the
//                                lowerings before it (their assumes:
//                                expand-memset's bounds)
//   4. sea-merge-asserts         BMC form: one assert before the halt
//                                (an assert of constant 1 is dropped, one
//                                of constant 0 is a branch to its failure
//                                site)
//   5. sea-split-wide-access     the VC encodes single-cell accesses
//   6. sea-expand-intrinsics     the VC encodes core ops; mul overflow is
//                                kept for a solver that has it natively
//   6'. sea-range-fold           (sea-vc --range-fold; off by default) after
//                                a cse of its own: comparisons the ranges
//                                settle under dominating assume facts, on
//                                the program every lowering made (their
//                                icmps included); canonicalize then folds
//                                the constants and branches left
//                                (docs/design/RangeFold.md)
//   7. sea-canonicalize (upstream canonicalize in a BlockOrderScope), cse
//                                (opt) the values the lowerings
//                                made: folders (evalPureOp), dead pure ops
//                                and unreachable blocks erased, dead block
//                                arguments dropped (region simplification
//                                at its default level, Normal: no merging
//                                of identical blocks); the sea
//                                canonicalizers: assume / assert of a
//                                constant (true: erased; false: the rest
//                                of the block is dead, warnings
//                                fold.assume-false / fold.assert-false),
//                                a sea.br into a single-predecessor block
//                                merges it (not a branch with a source
//                                position), a load of the value a store
//                                just wrote at the same SSA address is
//                                that value (integers); a load of a
//                                sea.mem.const is its value (the load
//                                folder; also in sccp at step 0). Folding may
//                                block every path: then the second
//                                sea-merge-asserts and sea-vc report the
//                                program statically safe. Prints: weak ones
//                                name values and may dangle once a value is
//                                erased or merged (their contract); strong ones
//                                are users with an effect, never erased or
//                                merged. A dead sea.segment goes too (no
//                                pointer refers to its object).
//   7'. sea-prune-edges          (with sccp's switch, fold; sea-vc
//                                --lower-disable=prune-edges; off under
//                                --reach) edges on which no execution
//                                reaches an assert or a halt: constant
//                                block arguments that make the target's
//                                leading assume 0, targets whose paths all
//                                block. A cond_br with one such edge ->
//                                assume of the other side + br; a branch
//                                with none live -> sea.unreachable. Rounds
//                                with assume-fold's rewrite, canonicalize
//                                and cse to a fixpoint. After 7: its
//                                constants and unreachable-only blocks are
//                                7's (docs/design/PruneEdges.md)
//   8. sea-split-critical-edges  BMC form, last: after every pass that
//                                changes the CFG (expand-memset and
//                                merge-asserts add blocks; canonicalize
//                                erases some)
// No separate dead-code pass: canonicalize (runRegionDCE,
// eraseUnreachableBlocks) and cse (trivially dead ops) already erase what
// one would, under the same switch.
// Placement and expand-memset still fold sizes / lengths themselves through
// the folders (foldConstant, PassUtils.h) when run standalone without sccp.
// Each pass states its contract (accepted input, postcondition, errors) at
// the top of its file.
//
// Float values (f64, f32, f16, bf16; docs/design/FloatingPoint.md, 7.1 item 8):
// every pass of this lowering, and the passes sea-vc runs around it, is
// audited for them. Floats are bits; they appear only as operands of moves
// (select, branches, struct leaves, seaimp get / set, prints, calls,
// sea.bitcast) and of the sea.fp ops, never of a memory, pointer or
// integer-arithmetic op (ODS types). The passes that clone or move values
// keep their types; the range analyses see a float as unknown (no
// InferIntRangeInterface, and an integer op's operands are integers); the
// folds read IntegerAttr constants only, and the sea.fp folders are the
// dialect's (FloatingPoint.md, 7.2). The passes outside the lowering that
// are not audited refuse a float value at their start, refuseFloatValues
// (PassUtils.h): sea-promote-allocas, sea-isolate-allocas,
// sea-erase-mem-ssa, sea-instantiate-assumes, sea-test-loop-writes;
// sea-lift-loops leaves a loop carrying a float as CFG (lift.float-value).
// sea.loop takes float state, inputs and results: sea-inline-loops moves
// them as any value, sea-summarize-loops gives them fresh float values
// (FloatingPoint.md, "As implemented (passes)").
//
//===----------------------------------------------------------------------===//

#include "sea/Transforms/Passes.h"
#include "PassUtils.h"
#include "sea/Dialect/Sea/FloatingPoint.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Support/Diag.h"
#include "sea/Transforms/AssumeFold.h"
#include "sea/Transforms/InlineCalls.h"
#include "sea/Transforms/InlineLoops.h"
#include "sea/Transforms/InstantiateAssumes.h"
#include "sea/Transforms/IsolateAllocas.h"
#include "sea/Transforms/Lcssa.h"
#include "sea/Transforms/Lemmas.h"
#include "sea/Transforms/LiftLoops.h"
#include "sea/Transforms/Link.h"
#include "sea/Transforms/LoopWrites.h"
#include "sea/Transforms/PromoteAllocas.h"
#include "sea/Transforms/PruneEdges.h"
#include "sea/Transforms/RangeFold.h"
#include "sea/Transforms/StampBlockIds.h"
#include "sea/Transforms/SummarizeLoops.h"
#include "sea/Transforms/Unroll.h"
#include "sea/Transforms/UnrollLoops.h"

#include "mlir/IR/Matchers.h"
#include "mlir/Pass/PassManager.h"
#include "mlir/Pass/PassRegistry.h"
#include "mlir/Transforms/Passes.h"
#include "llvm/ADT/DenseSet.h"

using namespace mlir;

namespace sea {

Operation *findValueOfType(ProgramOp program, function_ref<bool(Type)> bad) {
  Operation *found = nullptr;
  program.walk([&](Operation *op) {
    bool hit = llvm::any_of(op->getResultTypes(), bad);
    for (Region &r : op->getRegions())
      for (Block &b : r)
        hit = hit || llvm::any_of(b.getArgumentTypes(), bad);
    if (!hit)
      return WalkResult::advance();
    found = op;
    return WalkResult::interrupt();
  });
  return found;
}

// Asks the op folders (which evaluate by evalPureOp), operands first; the
// IR is not changed.
static std::optional<APInt> foldConstant(Value v, unsigned depth) {
  Operation *def = v.getDefiningOp();
  if (!def || depth > 64 || def->getNumResults() != 1 ||
      !isa<IntegerType>(v.getType()))
    return std::nullopt;
  SmallVector<Attribute> operands;
  for (Value o : def->getOperands()) {
    std::optional<APInt> c = foldConstant(o, depth + 1);
    operands.push_back(c ? IntegerAttr::get(o.getType(), *c) : Attribute());
  }
  SmallVector<OpFoldResult> folded;
  if (failed(def->fold(operands, folded)) || folded.size() != 1)
    return std::nullopt;
  if (auto a = dyn_cast_if_present<IntegerAttr>(dyn_cast<Attribute>(folded[0])))
    return a.getValue();
  if (auto r = dyn_cast<Value>(folded[0]); r && r != v)
    return foldConstant(r, depth + 1); // select of an arm
  return std::nullopt;
}

/// May `p` be the null pointer? No only if every source (through ptr.add /
/// ptr.index bases, select and block arguments) is an object: an
/// allocation, a global, a function address.
bool mayBeNullPointer(Value p) {
  llvm::DenseSet<Value> seen;
  SmallVector<Value> work{p};
  while (!work.empty()) {
    Value v = work.pop_back_val();
    if (!seen.insert(v).second)
      continue;
    if (auto arg = dyn_cast<BlockArgument>(v)) {
      Block *b = arg.getOwner();
      if (b->hasNoPredecessors())
        return true;
      for (auto it = b->pred_begin(); it != b->pred_end(); ++it) {
        auto br = dyn_cast<BranchOpInterface>((*it)->getTerminator());
        Value in = br ? br.getSuccessorOperands(
                            it.getSuccessorIndex())[arg.getArgNumber()]
                      : Value();
        if (!in)
          return true;
        work.push_back(in);
      }
      continue;
    }
    Operation *def = v.getDefiningOp();
    if (isa<AllocaOp, MallocOp, GlobalOp, FuncAddrOp>(def))
      continue;
    if (auto add = dyn_cast<PtrAddOp>(def)) {
      work.push_back(add.getPtr());
      continue;
    }
    if (auto pi = dyn_cast<PtrIndexOp>(def)) {
      work.push_back(pi.getBase());
      continue;
    }
    if (auto sel = dyn_cast<SelectOp>(def)) {
      work.push_back(sel.getTrueValue());
      work.push_back(sel.getFalseValue());
      continue;
    }
    return true; // null, a loaded or nondet pointer, anything else
  }
  return false;
}

std::optional<APInt> foldConstant(Value v) { return foldConstant(v, 0); }

/// An upper bound of the unsigned value of the integer \p v, at width
/// \p W (wide enough not to wrap the sums below): constants, zero
/// extensions, sums and selects; any other value its type's maximum.
static APInt valueUpperBound(Value v, unsigned W) {
  unsigned n = bitWidthOf(v.getType());
  APInt top = APInt::getLowBitsSet(W, std::min(n, W));
  APInt k;
  if (matchPattern(v, m_ConstantInt(&k)))
    // a constant too wide for W bits has no bound below 2^W (cut to W bits
    // it would look small)
    return k.getActiveBits() > W ? APInt::getAllOnes(W) : k.zextOrTrunc(W);
  Operation *def = v.getDefiningOp();
  APInt r = top;
  if (auto z = dyn_cast_if_present<ZExtOp>(def))
    r = valueUpperBound(z.getOperand(), W);
  else if (auto a = dyn_cast_if_present<AddOp>(def)) {
    bool ov = false;
    r = valueUpperBound(a.getLhs(), W)
            .uadd_ov(valueUpperBound(a.getRhs(), W), ov);
    if (ov)
      r = top;
  } else if (auto sel = dyn_cast_if_present<SelectOp>(def)) {
    APInt t = valueUpperBound(sel.getTrueValue(), W),
          f = valueUpperBound(sel.getFalseValue(), W);
    r = t.ugt(f) ? t : f;
    // min(x, y) as select(x <u y, x, y) (or <=u): at most either
    auto c = sel.getCondition().getDefiningOp<ICmpOp>();
    if (c &&
        (c.getPredicate() == ICmpPredicate::ult ||
         c.getPredicate() == ICmpPredicate::ule) &&
        c.getLhs() == sel.getTrueValue() && c.getRhs() == sel.getFalseValue())
      r = t.ult(f) ? t : f;
  }
  return r.ugt(top) ? top : r;
}

Value offsetIndex(OpBuilder &b, Location loc, Value base, Value off) {
  // a shadow key (sea-lower-shadow): the same base, the offset stepped in
  // its w + 1 bits (docs/design/ShadowMemories.md). The key's semantics is
  // the whole 2w + 1-bit value plus the step; the two agree only while
  // offset + step stays below 2^(w+1) (no carry into the base), which must
  // be provable here: a sea-lower-shadow key's offset is a zero-extended
  // w-bit value, and a step is below 2^w. Otherwise refused
  // (shadow.key-step; the pass that asked fails: keyStepRefused).
  if (auto kt = dyn_cast<KeyType>(base.getType())) {
    auto ow = IntegerType::get(b.getContext(), kt.getWidth() + 1);
    auto k = base.getDefiningOp<ShadowKeyOp>();
    unsigned W = kt.getWidth() + 3;
    bool ok = bool(k);
    if (k) {
      bool ov = false;
      APInt end = valueUpperBound(k.getOffset(), W)
                      .uadd_ov(valueUpperBound(off, W), ov);
      ok = !ov && end.ult(APInt::getOneBitSet(W, kt.getWidth() + 1));
    }
    if (!ok) {
      diag::error("shadow.key-step",
                  "a step through the cells of a shadow key whose offset "
                  "may carry into its base (offset + step not provably below "
                  "2^(w+1)); keys from sea-lower-shadow have bounded "
                  "offsets",
                  loc);
      Operation *prog = b.getInsertionBlock()->getParentOp();
      if (!isa<ProgramOp>(prog))
        if (auto p = prog->getParentOfType<ProgramOp>())
          prog = p;
      prog->setAttr(kKeyStepRefusedAttr, UnitAttr::get(b.getContext()));
      if (!k)
        return base; // well-formed IR; the pass fails
    }
    unsigned n = bitWidthOf(off.getType());
    Value d = off;
    if (n > ow.getWidth())
      d = TruncOp::create(b, loc, ow, off);
    else if (n < ow.getWidth())
      d = ZExtOp::create(b, loc, ow, off);
    Value o = AddOp::create(b, loc, ow, k.getOffset(), d);
    return ShadowKeyOp::create(b, loc, kt, k.getBase(), o);
  }
  if (isa<PtrType>(base.getType()))
    return PtrAddOp::create(b, loc, base.getType(), base, off);
  return AddrAddOp::create(b, loc, base.getType(), base, off);
}

Value offsetIndex(OpBuilder &b, Location loc, Value base, uint64_t i) {
  if (i == 0)
    return base;
  // a shadow key: the step whole (64 bits), not cut to the key's width,
  // so that the step check sees it (a cut step would look small)
  if (isa<KeyType>(base.getType())) {
    auto i64 = IntegerType::get(b.getContext(), 64);
    return offsetIndex(
        b, loc, base,
        ConstOp::create(b, loc, i64, IntegerAttr::get(i64, APInt(64, i))));
  }
  unsigned w = bitWidthOf(base.getType());
  auto iW = IntegerType::get(b.getContext(), w);
  // the offset modulo 2^w: addresses wrap (an access wider than the
  // address space revisits cells; APInt(w, i) asserts on i >= 2^w)
  uint64_t m = w >= 64 ? i : (i & ((uint64_t(1) << w) - 1));
  return offsetIndex(
      b, loc, base,
      ConstOp::create(b, loc, iW, IntegerAttr::get(iW, APInt(w, m))));
}

bool keyRunBounded(Value key, Value count, unsigned a) {
  auto kt = dyn_cast<KeyType>(key.getType());
  auto k = key.getDefiningOp<ShadowKeyOp>();
  if (!kt || !k)
    return false;
  // the last cell's offset, off + 2^a * (min(n, 2^(2w+1-a)) - 1), below
  // 2^(w+1); W bits hold it (off < 2^(w+1), the step < 2^(2w+1), the
  // count < 2^64)
  unsigned w = kt.getWidth(), W = 2 * w + 68;
  APInt n = valueUpperBound(count, W);
  if (n.isZero())
    return true;
  APInt cap = APInt::getOneBitSet(W, 2 * w + 1 - a);
  if (n.ugt(cap))
    n = cap;
  APInt end = valueUpperBound(k.getOffset(), W) + ((n - 1) << a);
  return end.ult(APInt::getOneBitSet(W, w + 1));
}

bool keyStepRefused(Operation *program) {
  if (!program->hasAttr(kKeyStepRefusedAttr))
    return false;
  program->removeAttr(kKeyStepRefusedAttr);
  return true;
}

Value ptrIndexOffsetValue(OpBuilder &b, PtrIndexOp p) {
  Location loc = p.getLoc();
  unsigned n = bitWidthOf(p.getBase().getType());
  auto it = IntegerType::get(b.getContext(), n);
  auto cst = [&](int64_t v) -> Value {
    APInt a(64, uint64_t(v), /*isSigned=*/true);
    return ConstOp::create(b, loc, it,
                           IntegerAttr::get(it, n < 64 ? a.trunc(n) : a));
  };
  Value off;
  for (auto [k, i] : llvm::enumerate(p.getIndices())) {
    Value x = i;
    if (bitWidthOf(i.getType()) < n)
      x = SExtOp::create(b, loc, it, i);
    Value t = MulOp::create(b, loc, x, cst(p.getStrides()[k]));
    off = off ? Value(AddOp::create(b, loc, off, t)) : t;
  }
  // a constant-only node (no index): the constant itself
  if (!off)
    return cst(p.getOffset());
  if (p.getOffset() != 0)
    off = AddOp::create(b, loc, off, cst(p.getOffset()));
  return off;
}

LogicalResult postconditionFailed(StringRef pass, const Twine &what,
                                  Operation *at) {
  diag::error((pass + ".postcondition").str(),
              "internal error: " + pass + " left " + what, at->getLoc());
  return failure();
}

bool isDeclArgType(Type t) { return isa<IntegerType>(t) || isSeaFloat(t); }

LogicalResult refuseFloatValues(Operation *root, StringRef kind,
                                StringRef pass) {
  Operation *at = nullptr;
  Type found;
  root->walk<WalkOrder::PreOrder>([&](Operation *op) {
    auto hit = [&](TypeRange types) {
      for (Type t : types)
        if (containsSeaFloat(t)) {
          found = t;
          return true;
        }
      return false;
    };
    bool h = hit(op->getOperandTypes()) || hit(op->getResultTypes());
    for (Region &r : op->getRegions())
      for (Block &b : r)
        h = h || hit(b.getArgumentTypes());
    if (!h)
      return WalkResult::advance();
    at = op;
    return WalkResult::interrupt();
  });
  if (!at)
    return success();
  std::string t;
  llvm::raw_string_ostream os(t);
  found.print(os);
  diag::error((kind + ".float-value").str(),
              pass + " is not audited for floating point: a value of type " +
                  t + " in '" + at->getName().getStringRef() +
                  "' (docs/design/FloatingPoint.md, 7.1)",
              at->getLoc());
  return failure();
}

namespace {
struct VCLowerOptions : public PassPipelineOptions<VCLowerOptions> {
  Option<bool> fold{*this, "fold",
                    llvm::cl::desc("Run sccp first (sea-vc --lower does); "
                                   "fold=false keeps every op's location, "
                                   "for location-matching oracles"),
                    llvm::cl::init(true)};
  Option<bool> opt{*this, "opt",
                   llvm::cl::desc("cse after sccp, canonicalize + cse after "
                                  "the lowerings (sea-vc --lower-opt); "
                                  "opt=false keeps every op (with fold=false: "
                                  "every op's location)"),
                   llvm::cl::init(true)};
  Option<bool> pruneEdges{
      *this, "prune-edges",
      llvm::cl::desc("sea-prune-edges (sea-vc --lower-disable=prune-edges: "
                     "false)"),
      llvm::cl::init(true)};
  Option<bool> normalizeBool{
      *this, "normalize-bool",
      llvm::cl::desc("sea-normalize-bool (sea-vc "
                     "--lower-disable=normalize-bool: false)"),
      llvm::cl::init(true)};
  Option<bool> reach{*this, "reach",
                     llvm::cl::desc("The lowering of sea-vc --reach: no "
                                    "sea-assume-fold and sea-prune-edges "
                                    "(they can erase checks and blocks) "
                                    "unless reach-fold-facts"),
                     llvm::cl::init(false)};
  Option<bool> reachFoldFacts{
      *this, "reach-fold-facts",
      llvm::cl::desc("With reach=true: run sea-assume-fold and "
                     "sea-prune-edges anyway (sea-vc --reach-fold-facts; the "
                     "reach sites change)"),
      llvm::cl::init(false)};
  Option<bool> ptrIntIdiom{
      *this, "ptr-int-idiom",
      llvm::cl::desc("Run sea-ptr-int-idiom first (pointer selects written "
                     "through integers -> pointer selects; assumes "
                     "ptrint-provenance; off by default)"),
      llvm::cl::init(false)};
};
} // namespace

void registerPasses() {
  registerPass([] { return createPlaceStaticPass(); });
  registerPass([] { return createCanonicalizePass(); });
  registerPass([] { return createScalarizeStructsPass(); });
  registerPass([] { return createExpandMemSetPass(); });
  registerPass([] { return createExpandMemFillPass(); });
  registerPass([] { return createExpandBoxSetPass(); });
  registerPass([] { return createExpandSmallMemMovePass(); });
  registerPass([] { return createSplitCriticalEdgesPass(); });
  registerPass([] { return createSplitAtChecksPass(); });
  registerPass([] { return createSplitCoversPass(); });
  registerPass([] { return createEraseCoversPass(); });
  registerPass([] { return createSplitAssertFailuresPass(); });
  registerPass([] { return createReachTargetPass(); });
  registerPass([] { return createWidenMemoryPass(); });
  registerPass([] { return createApplyTrackingPass(); });
  registerPass([] { return createLowerTrackingPass(); });
  registerPass([] { return createLowerShadowPass(); });
  registerPass([] { return createVerifyShadowPass(); });
  registerPass([] { return createLowerFatPointersPass(); });
  registerPass([] { return createDropFreshMemHavocPass(); });
  registerPass([] { return createGuardNullMemHavocPass(); });
  registerPass([] { return createPtrIntIdiomPass(); });
  registerPass([] { return createSplitWideAccessPass(); });
  registerPass([] { return createMergeAssertsPass(); });
  registerPass([] { return createSplitAssertsPass(); });
  registerPass([] { return createRecoverAssertsPass(); });
  registerPass([] { return createSinkAssumesPass(); });
  registerPass([] { return createRangeFoldPass(); });
  registerPass([] { return createAssumeFoldPass(); });
  registerPass([] { return createNormalizeBoolPass(); });
  registerPass([] { return createPruneEdgesPass(); });
  registerPass([] { return createLowerBoxAllPass(); });
  registerPass([] { return createMergeWitnessesPass(); });
  registerPass([] { return createLowerSeaImpPass(); });
  registerPass([] { return createEraseMemSsaPass(); });
  registerPass([] { return createPromoteAllocasPass(); });
  registerPass([] { return createIsolateAllocasPass(); });
  registerPass([] { return createLowerPtrIndexPass(); });
  registerPass([] { return createCheckAlignPass(); });
  registerPass([] { return createCheckPtrIndexPass(); });
  registerPass([] { return createCheckShadowStartPass(); });
  registerPass([] { return createCheckInbPass(); });
  registerPass([] { return createExpandIntrinsicsPass(); });
  registerPass([] { return createWrapFlagsPass(); });
  registerPass([] { return createPrintStrengthenPass(); });
  registerPass([] { return createPrintWeakenPass(); });
  registerPass([] { return createTestInsertPrintsPass(); });
  registerPass([] { return createInlineCallsPass(); });
  registerPass([] { return createLowerLemmasPass(); });
  registerPass([] { return createSplitLemmasPass(); });
  registerPass([] { return createInstantiateAxiomsPass(); });
  registerPass([] { return createLinkPass(); });
  registerPass([] { return createInlineLoopsPass(); });
  registerPass([] { return createStampBlockIdsPass(); });
  registerPass([] { return createSummarizeLoopsPass(); });
  registerPass([] { return createTestLoopWritesPass(); });
  registerPass([] { return createInstantiateAssumesPass(); });
  registerPass([] { return createLiftLoopsPass(); });
  registerPass([] { return createLcssaPass(); });
  registerPass([] { return createUnrollPass(); });
  registerPass([] { return createUnrollCutQueryPass(); });
  registerPass([] { return createDumpLoopsPass(); });
  PassPipelineRegistration<VCLowerOptions>(
      "sea-vc-lower",
      "The lowering sea-vc --lower runs on a placed program (abstract "
      "programs: run sea-place-static first)",
      [](OpPassManager &pm, const VCLowerOptions &o) {
        if (o.reachFoldFacts && !o.reach)
          llvm::report_fatal_error(
              "sea-vc-lower: reach-fold-facts needs reach=true");
        const bool facts = !o.reach || o.reachFoldFacts;
        unsigned disable = facts ? 0u : unsigned(LowerDisableAssumeFold);
        if (!(o.pruneEdges && facts))
          disable |= LowerDisablePruneEdges;
        if (!o.normalizeBool)
          disable |= LowerDisableNormalizeBool;
        // first: before every pass that reads pointers' objects (sea-vc
        // --ptr-int-idiom runs it before its lowering, as here)
        if (o.ptrIntIdiom)
          pm.nest<ProgramOp>().addPass(createPtrIntIdiomPass());
        buildVCLoweringPipeline(pm, false, false, o.fold, 0, true, false, false,
                                false, 0, o.opt, true, disable);
      });
}

void addPrintRefsPass(OpPassManager &pm, PrintRefs refs) {
  if (refs == PrintRefs::Weak)
    pm.nest<ProgramOp>().addPass(createPrintWeakenPass());
  else if (refs == PrintRefs::Strong)
    pm.nest<ProgramOp>().addPass(createPrintStrengthenPass());
}

void addVCLowerPrefix(OpPassManager &prog, const VCLowerConfig &c) {
  const bool cse = c.opt && !(c.disable & LowerDisableCse);
  // a sea.loop reaches the lowering only inlined (sea-inline-loops)
  prog.addPass(createRefuseLoopsPass());
  // a sea.call reaches the lowering only inlined (sea-inline-calls)
  prog.addPass(createRefuseCallsPass());
  // seaimp variables -> SSA values, before any pass reads the program
  // (a no-op without seaimp ops)
  prog.addPass(createLowerSeaImpPass());
  // the shadow-memory refusals, on the program as written (the interpreter
  // runs the same check)
  prog.addPass(createVerifyShadowPass());
  prog.addPass(createApplyTrackingPass());
  // claims over index boxes, before anything else sees a region op
  prog.addPass(createLowerBoxAllPass(c.boxAllExpand, c.mergeWitnesses));
  // witnesses (the box indices in witness form, values only asserts read)
  // share one nondet per type, their addresses one term
  // (docs/design/WitnessMerge.md): before sccp / cse, which then share the
  // loads too, and before the memory lowerings rewrite the addresses
  if (c.mergeWitnesses)
    prog.addPass(createMergeWitnessesPass());
  if (c.fold && !(c.disable & LowerDisableSccp))
    prog.addPass(createSCCPPass());
  // the i1 normal forms (docs/design/FactFolds.md, K8), before the cse
  // that merges a negated comparison with an inverse one already there and
  // before every fact fold, which reads facts by SSA value
  if (c.fold && !(c.disable & LowerDisableNormalizeBool))
    prog.addPass(createNormalizeBoolPass());
  if (cse)
    prog.addPass(createCSEPass());
  // sea.box.set of a constant count -> stores, after sccp (counts computed
  // from constants), before every pass that walks memory updates; with
  // --mem=lambda the others stay, encoded directly, with --seam those of
  // the mgen term (docs/design/BoxSet.md)
  // the sets of pointer-indexed shadow memories wait for their pair keys
  // (sea-lower-shadow, in addVCLowerMemory)
  prog.addPass(createExpandBoxSetPass(c.keepBoxSet, c.abstract));
  prog.addPass(createScalarizeStructsPass());
}

void addVCLowerMemory(OpPassManager &prog, const VCLowerConfig &c) {
  if (c.abstract) {
    // the shadow-start job: on the pointers of the program as written,
    // before their keys
    if (c.checkShadowStart)
      prog.addPass(createCheckShadowStartPass());
    // the pair keys of shadow memories (docs/design/ShadowMemories.md),
    // first: their ptr.base / ptr.diff go through the fat-pointer lowering
    prog.addPass(createLowerShadowPass());
    // the sets of pointer-indexed shadow memories left for their pair keys:
    // expanded now, stepping the key's offset without wrap (BoxSet.md,
    // "Pair keys")
    prog.addPass(createExpandBoxSetPass(c.keepBoxSet));
    // object metadata, while pointers still know their objects
    prog.addPass(createDropFreshMemHavocPass(c.memhavocNullNoop));
    // memhavoc of null is a no-op (an open semantics decision, as in the
    // interpreter): explicit in the program, for every VC encoding
    if (c.memhavocNullNoop)
      prog.addPass(createGuardNullMemHavocPass());
    prog.addPass(createLowerTrackingPass());
    prog.addPass(createLowerFatPointersPass(c.ptrMetaAddr, c.ptrMetaRoot));
    prog.addPass(createPlaceStaticPass(c.place));
  } else if (!c.place.in.empty() || !c.place.out.empty()) {
    // nothing to place; the file is still read (checked) or written (empty)
    prog.addPass(createPlaceStaticPass(c.place));
  }
  // the A-ALIGN discharge job: every `align` promise asserted while the
  // promises are all still there (widening relies on them, splitting drops
  // them)
  if (c.checkAlign)
    prog.addPass(createCheckAlignPass());
  // the GEP promise job: every promise asserted at the accesses that use it
  if (c.checkPtrIndex)
    prog.addPass(createCheckPtrIndexPass(c.checkPtrIndex == 2));
  // after the metadata lowerings (their shadow / companion memories widen
  // too) and placement (constant addresses prove alignment)
  if (c.widenMemory) {
    auto widen = createWidenMemoryPass();
    if (failed(widen->initializeOptions(
            ("k=" + llvm::Twine(c.widenMemory) +
             (c.widenReport ? " report=true" : "") +
             (c.widenPerClass ? "" : " per-class=false"))
                .str(),
            [](const Twine &) { return failure(); })))
      llvm::report_fatal_error("sea-widen-memory: bad k");
    prog.addPass(std::move(widen));
  }
  // fills as one store per cell: after widening, which packs a widened
  // memory's fill data into words, so the stores have the final cell type;
  // with memory-operation terms (sea-vc --seam) the fills of byte memories
  // stay, one term each (docs/design/MemFill.md)
  prog.addPass(createExpandMemFillPass(!c.expandByteFills));
  // short constant memmoves as explicit copies (exact): after the metadata
  // lowerings (a keyed companion memmove is expanded only with its data
  // memmove) and widening (word layouts are kept); before
  // sea-expand-memset, which leaves constant lengths alone
  if (c.expandMemMove)
    prog.addPass(createExpandSmallMemMovePass(c.expandMemMove, c.ptrCompanion));
  // symbolic memset / memmove lengths: a bounded expansion with an explicit
  // assume (n <= K) for the array encoding; not with memory-operation terms
  // (sea-vc --seam), which are exact for every length
  if (c.expandMemSet)
    prog.addPass(createExpandMemSetPass());
}

void addVCAssumeFold(OpPassManager &prog, const VCLowerConfig &c) {
  // uses of i1 values that dominating assumes and asserts, or the edges
  // into a block, fix: constants, on the program's own asserts (before
  // they are merged); canonicalize folds the branches and erases the dead
  // blocks
  if (c.fold && !(c.disable & LowerDisableAssumeFold))
    prog.addPass(createAssumeFoldPass());
}

void addVCOptimizeChecks(OpPassManager &prog, const VCLowerConfig &c) {
  const bool cse = c.opt && !(c.disable & LowerDisableCse);
  const bool canonicalize = c.opt && !(c.disable & LowerDisableCanonicalize);
  if (c.fold && !(c.disable & LowerDisableSccp))
    prog.addPass(createSCCPPass());
  // the i1 normal forms, at the point of the lowering (addVCLowerPrefix)
  if (c.fold && !(c.disable & LowerDisableNormalizeBool))
    prog.addPass(createNormalizeBoolPass());
  if (cse)
    prog.addPass(createCSEPass());
  addVCAssumeFold(prog, c);
  if (canonicalize)
    prog.addPass(createCanonicalizePass());
  if (cse)
    prog.addPass(createCSEPass());
}

void addVCLowerTail(OpPassManager &prog, const VCLowerConfig &c) {
  const bool cse = c.opt && !(c.disable & LowerDisableCse);
  const bool canonicalize = c.opt && !(c.disable & LowerDisableCanonicalize);
  prog.addPass(createSplitWideAccessPass(c.keepByteWide));
  prog.addPass(createExpandIntrinsicsPass(c.nativeMulOverflow));
  // facts of dominating assumes settle comparisons: on the program every
  // lowering made (their icmps too: expanded intrinsics, fat-pointer
  // bounds), after a cse (one SSA value per computation: a fact on one
  // copy is a fact on all), before canonicalize, which then folds the
  // constants and branches it leaves
  if (c.rangeFold != RangeFoldMode::Off) {
    if (cse)
      prog.addPass(createCSEPass());
    prog.addPass(createRangeFoldPass(c.rangeFold));
    // check: the folds are checked under every nsw / nuw flag of the
    // program (binding semantics, which the VC encoding drops): each flag an
    // assume before its op, so a sat is a wrong fold, not a broken flag
    // (as --check-inb-range-fold=check)
    if (c.rangeFold == RangeFoldMode::Check) {
      prog.addPass(createWrapFlagsPass("assume"));
      // the assumes test the overflow flag of an intrinsic
      prog.addPass(createExpandIntrinsicsPass(c.nativeMulOverflow));
    }
  }
  if (canonicalize)
    prog.addPass(createCanonicalizePass());
  if (cse)
    prog.addPass(createCSEPass());
  // edges on which no execution reaches a check (constant block arguments
  // that falsify the target's assume; targets that only block), to a
  // fixpoint with assume-fold, canonicalize and cse; after the clean-up,
  // which makes the constants and unreachable-only blocks it reads
  if (c.fold && !(c.disable & LowerDisablePruneEdges))
    prog.addPass(createPruneEdgesPass(!(c.disable & LowerDisableAssumeFold),
                                      canonicalize, cse));
  // Constant-branch folding may erase the only assertion and halt. Restore
  // BMC form, including the trivially safe case, after CFG simplification.
  // The first run reported the constant-false asserts.
  prog.addPass(createMergeAssertsPass(/*reportConstFalse=*/false));
  // last: canonicalize changes the CFG (erases blocks)
  prog.addPass(createSplitCriticalEdgesPass());
  // sea.ptr.index stays: the VC encodes it (docs/design/PtrIndex.md).
  // sea-lower-ptr-index provides a standalone arithmetic lowering.
}

void buildVCLoweringPipeline(
    OpPassManager &pm, bool abstract, bool nativeMulOverflow, bool fold,
    unsigned widenMemory, bool expandMemSet, bool widenReport,
    bool keepByteWide, bool checkAlign, unsigned checkPtrIndex, bool opt,
    bool memhavocNullNoop, unsigned disable, const PlaceFiles &place,
    RangeFoldMode rangeFold, unsigned expandMemMove, bool ptrCompanion,
    unsigned boxAllExpand, bool widenPerClass, bool expandByteFills,
    PtrMetaAddr ptrMetaAddr, PtrMetaRoot ptrMetaRoot, BoxSetKeep keepBoxSet,
    bool mergeWitnesses, bool checkShadowStart) {
  VCLowerConfig c;
  c.mergeWitnesses = mergeWitnesses;
  c.checkShadowStart = checkShadowStart;
  c.keepBoxSet = keepBoxSet;
  c.abstract = abstract;
  c.nativeMulOverflow = nativeMulOverflow;
  c.fold = fold;
  c.widenMemory = widenMemory;
  c.expandMemSet = expandMemSet;
  c.widenReport = widenReport;
  c.keepByteWide = keepByteWide;
  c.checkAlign = checkAlign;
  c.checkPtrIndex = checkPtrIndex;
  c.opt = opt;
  c.memhavocNullNoop = memhavocNullNoop;
  c.disable = disable;
  c.place = place;
  c.rangeFold = rangeFold;
  c.expandMemMove = expandMemMove;
  c.ptrCompanion = ptrCompanion;
  c.boxAllExpand = boxAllExpand;
  c.widenPerClass = widenPerClass;
  c.expandByteFills = expandByteFills;
  c.ptrMetaAddr = ptrMetaAddr;
  c.ptrMetaRoot = ptrMetaRoot;
  OpPassManager &prog = pm.nest<ProgramOp>();
  // the stages, in order: prefix, memory lowering, the fold of facts,
  // uniquing (merge), tail
  addVCLowerPrefix(prog, c);
  addVCLowerMemory(prog, c);
  addVCAssumeFold(prog, c);
  // multi-assert: BMC form (one assert before the one halt)
  prog.addPass(createMergeAssertsPass());
  addVCLowerTail(prog, c);
}

} // namespace sea
