// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- GuardNullMemHavoc.cpp - memhavoc of null is a no-op ------*- C++ -*-===//
//
// An open semantics decision (docs/design/Memory-Step2.md): sea.memhavoc
// whose pointer is null itself does nothing, as the interpreter runs it
// (RunOptions::memhavocNullNoop). Placement makes null address 0, where the
// VC would havoc the cells from address 0 on, which may be the first
// object's (the compact layout starts objects at 1). This pass makes the
// rule explicit in the program, so every VC encoding (store chains,
// lambdas, SeaM's range terms) follows it: a memhavoc whose pointer may be
// null runs only when the pointer is not null,
//     B:      ... ; %z = ptr.cmp eq %p, null ; cond_br %z, ^j(%m), ^h
//     ^h:     %m1 = memhavoc %m[%p], %n ; br ^j(%m1)
//     ^j(%mj): (the rest of B)
// null + k (k != 0) is not null: its memhavoc stays unguarded, as the
// interpreter does not treat it as a no-op either.
//
// Contract.
//   Accepts: abstract programs (pointer-indexed memory), after
//     sea-drop-fresh-memhavoc (a dropped memhavoc needs no guard) and
//     before sea-lower-tracking (a guarded-off memhavoc marks nothing).
//   Produces: every memhavoc of a data memory (not a shadow memory, whose
//     null keys are keys) whose pointer may be null (it is not, through
//     ptr.add / ptr.index bases, select and block arguments, only
//     allocations, globals and function addresses) in a block of its own,
//     entered only when the pointer is not null. The number of guards is
//     added to the program's kMemhavocNullGuardsAttr (which also counts the
//     memhavocs of such pointers sea-drop-fresh-memhavoc dropped); sea-vc
//     reports it.
//     Leaves critical edges (sea-split-critical-edges runs later).
//
//===----------------------------------------------------------------------===//

#include "PassUtils.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Dialect/Sea/ShadowMemory.h"
#include "sea/Transforms/Passes.h"

#include "mlir/IR/Builders.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "mlir/Pass/Pass.h"

using namespace mlir;

namespace sea {
namespace {

class GuardNullMemHavocPass
    : public PassWrapper<GuardNullMemHavocPass, OperationPass<ProgramOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(GuardNullMemHavocPass)

  StringRef getArgument() const final { return "sea-guard-null-memhavoc"; }
  StringRef getDescription() const final {
    return "Run a memhavoc only when its pointer is not null (memhavoc of "
           "null is a no-op, an open semantics decision)";
  }

  void runOnOperation() override;
};

void GuardNullMemHavocPass::runOnOperation() {
  ProgramOp program = getOperation();
  SmallVector<MemHavocOp> havocs;
  // not of a shadow memory: null is a key like any other there
  // (docs/design/ShadowMemories.md), and the interpreter havocs it
  MemoryRoles roles(program.getOperation());
  program.walk([&](MemHavocOp op) {
    if (isa<PtrType>(op.getAddr().getType()) &&
        mayBeNullPointer(op.getAddr()) && !roles.isShadow(op.getMem()))
      havocs.push_back(op);
  });
  Region &body = program.getBody();
  OpBuilder b(&getContext());
  BlockIdNamer ids(program);
  for (MemHavocOp op : havocs) {
    Location loc = op.getLoc();
    Block *blk = op->getBlock();
    Value mem = op.getMem();
    // the rest of the block, after the memhavoc, starts the join
    Block *join = blk->splitBlock(op->getNextNode());
    Value mj = join->addArgument(mem.getType(), loc);
    op.getResult().replaceAllUsesWith(mj);
    Block *havoc = new Block();
    body.getBlocks().insertAfter(Region::iterator(blk), havoc);
    op->moveBefore(havoc, havoc->end());
    b.setInsertionPointToEnd(havoc);
    // block ids (kBlockIdsAttr): blk keeps them, join is a piece of the
    // block, the havoc block is new (role h)
    BlockIdNamer::set(BrOp::create(b, loc, ValueRange{op.getResult()}, join),
                      ids.derive(join, "h"));
    b.setInsertionPointToEnd(blk);
    Value null = PtrNullOp::create(b, loc, op.getAddr().getType());
    Value isNull =
        PtrCmpOp::create(b, loc, ICmpPredicate::eq, op.getAddr(), null);
    auto cbr = CondBrOp::create(b, loc, isNull, ValueRange{mem}, ValueRange{},
                                join, havoc);
    if (ArrayAttr l = ids.splitTail(join))
      cbr->setAttr(kBlockIdsAttr, l);
  }
  // postcondition: each guarded memhavoc is entered only from the false
  // side of a cond_br on `ptr.cmp eq <its pointer>, null`
  for (MemHavocOp op : havocs) {
    Block *pred = op->getBlock()->getSinglePredecessor();
    auto cbr = pred ? dyn_cast<CondBrOp>(pred->getTerminator()) : CondBrOp();
    auto cmp = cbr ? cbr.getCondition().getDefiningOp<PtrCmpOp>() : PtrCmpOp();
    if (!cmp || cbr.getFalseDest() != op->getBlock() ||
        cmp.getLhs() != op.getAddr() ||
        !cmp.getRhs().getDefiningOp<PtrNullOp>()) {
      (void)postconditionFailed("sea-guard-null-memhavoc",
                                "a memhavoc that may be of null is unguarded",
                                op);
      return signalPassFailure();
    }
  }
  // added to the count sea-drop-fresh-memhavoc may have set (its drops of
  // pointers that may be null rest on the same decision)
  if (!havocs.empty()) {
    uint64_t n = havocs.size();
    if (auto prev =
            program->getAttrOfType<IntegerAttr>(kMemhavocNullGuardsAttr))
      n += prev.getInt();
    program->setAttr(kMemhavocNullGuardsAttr,
                     IntegerAttr::get(IntegerType::get(&getContext(), 64), n));
  }
}

} // namespace

std::unique_ptr<Pass> createGuardNullMemHavocPass() {
  return std::make_unique<GuardNullMemHavocPass>();
}

} // namespace sea
