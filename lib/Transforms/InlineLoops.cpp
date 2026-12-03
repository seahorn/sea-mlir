// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- InlineLoops.cpp - sea.loop -> CFG loop -----------------------------===//
//
// sea-inline-loops (docs/design/PureLoops.md, section 3, "Unrolling" (a)):
// every sea.loop becomes a CFG loop of the region that holds it. For a
// sea.loop in block P:
//   - the body's blocks move into P's region, right after P, in their
//     order; the head (the body's entry block) keeps the state arguments,
//     and the input arguments are replaced by the `ins` operands;
//   - the sea.loop becomes `sea.br ^head(iter...)`;
//   - `sea.loop.next %s...` becomes `sea.br ^head(%s...)` (the feedback
//     edge), `sea.loop.exit j (%v...)` becomes `sea.br ^exit_j(%v...)`.
// Each new branch keeps the discardable attributes of the op it replaces
// (sea.block_ids). A summary (`inv`, `post j`) goes with the op: the loop
// means its body, the summary is a claim about it that only
// sea-summarize-loops uses. Loops are inlined outermost first; a nested loop's
// blocks end up in the program's region too. Constants stay where the
// body had them (rematerialized in the body; cse / canonicalize may merge
// them later).
//
// Meaning. The interpreter runs a sea.loop with the context c·[n] in
// iteration n; the CFG loop it becomes is a WTO component whose head is
// the old head (the region's entry block has no predecessors and the body
// has no other cycle: the sea.loop verifier), so the WTO edge rule gives
// the same contexts: entering appends 0, the back edge increments, an exit
// edge drops the index. Sites keep (site, context), and sea-unroll names
// its copies of the inlined loop as the interpreter names the iterations
// of the sea.loop. Values: the body reads only its arguments (the op is
// isolated from above), so replacing the inputs by the operands, which
// dominate P and so the head, keeps SSA form. The result is not in
// loop-closed form: a body block that ends in `loop.exit` is on no cycle,
// so it lies outside the new WTO component, and it may read the head's
// arguments (sea-vc runs sea-lcssa after this pass, before sea-unroll).
// Memory: the state's versions are
// passed by branches as by the loop ops (each consumed once, linear as
// the sea.loop verifier required); a memory input is read in place by the
// body, as in the CFG loop.
//
// Contract.
//   Accepts: any verified sea.program.
//   Produces: no sea.loop, sea.loop.next or sea.loop.exit. Checked
//     (sea-inline-loops.postcondition).
//   Errors: none other.
//   Reports: the log event lower.inline-loops (loops=<n>).
//
//===----------------------------------------------------------------------===//

#include "sea/Transforms/InlineLoops.h"
#include "PassUtils.h"
#include "sea/Support/Diag.h"
#include "sea/Support/Log.h"

#include "mlir/IR/Builders.h"

using namespace mlir;

namespace sea {

static log::Tag logInlineLoops("lower.inline-loops", 2,
                               "sea-inline-loops: sea.loop ops inlined");

static void replaceTerminator(Operation *t, Block *dest, ValueRange args) {
  OpBuilder b(t);
  auto br = BrOp::create(b, t->getLoc(), args, dest);
  br->setDiscardableAttrs(t->getDiscardableAttrDictionary());
  t->erase();
}

static void inlineOne(LoopOp loop) {
  Block *pre = loop->getBlock();
  Region &body = loop.getBody();
  Block *head = &loop.getHead();
  const unsigned nIter = loop.getIterInit().size();
  for (auto [arg, v] : llvm::zip_equal(loop.getInArgs(), loop.getIns()))
    arg.replaceAllUsesWith(v);
  head->eraseArguments(nIter, head->getNumArguments() - nIter);
  SmallVector<Block *> exits(loop.getExits().begin(), loop.getExits().end());
  // the loop's own terminators (a nested loop's are its own business)
  for (Block &b : body) {
    Operation *t = b.getTerminator();
    if (auto next = dyn_cast<LoopNextOp>(t))
      replaceTerminator(t, head, next.getValues());
    else if (auto exit = dyn_cast<LoopExitOp>(t))
      replaceTerminator(t, exits[exit.getExit()], exit.getValues());
  }
  Region *outer = pre->getParent();
  outer->getBlocks().splice(std::next(pre->getIterator()), body.getBlocks());
  replaceTerminator(loop, head, loop.getIterInit());
}

FailureOr<uint64_t> inlineLoops(ProgramOp program) {
  SmallVector<LoopOp> loops;
  program.walk<WalkOrder::PreOrder>([&](LoopOp l) { loops.push_back(l); });
  // outermost first: inlining a loop moves (never erases) the nested ones
  for (LoopOp l : loops)
    inlineOne(l);
  Operation *left = nullptr;
  program.walk([&](Operation *op) {
    if (isa<LoopOp, LoopNextOp, LoopExitOp>(op)) {
      left = op;
      return WalkResult::interrupt();
    }
    return WalkResult::advance();
  });
  if (left)
    return (void)postconditionFailed("sea-inline-loops",
                                     "a sea.loop op is left", left),
           failure();
  return uint64_t(loops.size());
}

namespace {
class InlineLoopsPass
    : public PassWrapper<InlineLoopsPass, OperationPass<ProgramOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(InlineLoopsPass)

  StringRef getArgument() const final { return "sea-inline-loops"; }
  StringRef getDescription() const final {
    return "sea.loop -> a CFG loop of the enclosing region "
           "(docs/design/PureLoops.md)";
  }
  void runOnOperation() override {
    FailureOr<uint64_t> n = inlineLoops(getOperation());
    if (failed(n))
      return signalPassFailure();
    if (*n)
      SEA_LOG(logInlineLoops, log::Flow).kv("loops", *n);
  }
};
/// The first pass of the VC lowering: no pass of it takes a sea.loop.
class RefuseLoopsPass
    : public PassWrapper<RefuseLoopsPass, OperationPass<ProgramOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(RefuseLoopsPass)

  StringRef getArgument() const final { return "sea-refuse-loops"; }
  StringRef getDescription() const final {
    return "Refuse a sea.loop (lower.loop-op): the VC lowering takes its "
           "CFG form only";
  }
  void runOnOperation() override {
    if (Operation *loop = findLoopOp(getOperation())) {
      diag::error("lower.loop-op",
                  "sea.loop in the VC lowering: inline it first "
                  "(sea-inline-loops; sea-vc --lower --unroll=k does; "
                  "docs/design/PureLoops.md)",
                  loop->getLoc());
      signalPassFailure();
    }
  }
};
} // namespace

std::unique_ptr<Pass> createRefuseLoopsPass() {
  return std::make_unique<RefuseLoopsPass>();
}

std::unique_ptr<Pass> createInlineLoopsPass() {
  return std::make_unique<InlineLoopsPass>();
}

} // namespace sea
