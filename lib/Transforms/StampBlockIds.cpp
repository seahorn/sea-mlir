// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- StampBlockIds.cpp - position ids on a program's blocks -------------===//
//
// sea-stamp-block-ids (docs/design/PureLoops.md, "Summaries in two
// stages", "Loop names"): every CFG block of a program without
// sea.block_ids (the program's region and the body of every sea.loop,
// nested ones included; not the summary regions or box bodies, which are
// no CFG blocks) gets ["<n>"] on its terminator, n counting from 0 in
// pre-order: a block, then the body blocks of the sea.loop that ends it,
// then the next block of its region. A loop is named by its head's id.
//
// The order is the block order of the program after sea-inline-loops
// (which moves a body's blocks right after the loop's block, in order,
// and keeps them otherwise), so the ids are the position ids sea-unroll
// and the loops file give the inlined program when it has none: stamping
// first changes no loop name they report. A program without sea.loop gets
// the ids tagBlockIds (sea-vc --reach) gives.
//
// Stability: an id is a position. Edits inside blocks keep every id;
// adding, removing or moving a block renumbers the blocks after it in the
// order above. Stable names across such edits need ids from the producer
// (the exporter's), which this pass never changes: a program some block of
// which has ids is left as it is (as sea-unroll and tagBlockIds do).
//
// Contract.
//   Accepts: any verified sea.program.
//   Produces: every CFG block with ids, if none had any; unique ids
//     (checked: sea-stamp-block-ids.postcondition).
//   Reports: the log event lower.stamp-block-ids (blocks=<n>); warning
//     stamp.partial-ids for a program with ids on some blocks only (left
//     as it is).
//
//===----------------------------------------------------------------------===//

#include "sea/Transforms/StampBlockIds.h"
#include "PassUtils.h"
#include "sea/Support/Diag.h"
#include "sea/Support/Log.h"

#include "mlir/IR/Builders.h"
#include "llvm/ADT/StringSet.h"

using namespace mlir;

namespace sea {

static log::Tag logStamp("lower.stamp-block-ids", 2,
                         "sea-stamp-block-ids: blocks given position ids");

/// The CFG blocks of `r` in the order above.
static void cfgBlocks(Region &r, SmallVectorImpl<Block *> &out) {
  for (Block &b : r) {
    out.push_back(&b);
    if (!b.empty())
      if (auto loop = dyn_cast<LoopOp>(b.back()))
        cfgBlocks(loop.getBody(), out);
  }
}

uint64_t stampBlockIds(ProgramOp program) {
  SmallVector<Block *> blocks;
  cfgBlocks(program.getBody(), blocks);
  auto has = [](Block *b) { return bool(blockIdsOf(b)); };
  if (llvm::any_of(blocks, has)) {
    if (!llvm::all_of(blocks, has))
      diag::warn("stamp.partial-ids",
                 "sea-stamp-block-ids: program @" + program.getSymName().str() +
                     " has sea.block_ids on some blocks only: left as it is "
                     "(its loops without ids stay unnamed)",
                 program.getLoc());
    return 0;
  }
  Builder b(program.getContext());
  uint64_t n = 0;
  for (Block *blk : blocks)
    if (!blk->empty() && blk->back().hasTrait<OpTrait::IsTerminator>())
      blk->getTerminator()->setAttr(kBlockIdsAttr,
                                    b.getStrArrayAttr({std::to_string(n++)}));
  return n;
}

namespace {
class StampBlockIdsPass
    : public PassWrapper<StampBlockIdsPass, OperationPass<ProgramOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(StampBlockIdsPass)

  StringRef getArgument() const final { return "sea-stamp-block-ids"; }
  StringRef getDescription() const final {
    return "Position ids (sea.block_ids) on every block of a program that "
           "has none, sea.loop bodies included: names for its loops";
  }
  void runOnOperation() override {
    uint64_t n = stampBlockIds(getOperation());
    llvm::StringSet<> ids;
    SmallVector<Block *> blocks;
    cfgBlocks(getOperation().getBody(), blocks);
    for (Block *blk : blocks)
      if (ArrayAttr a = blockIdsOf(blk))
        for (Attribute id : a)
          if (auto s = dyn_cast<StringAttr>(id);
              s && n && !ids.insert(s.getValue()).second) {
            (void)postconditionFailed("sea-stamp-block-ids",
                                      "a block id is given twice",
                                      blk->getParentOp());
            return signalPassFailure();
          }
    if (n)
      SEA_LOG(logStamp, log::Flow).kv("blocks", n);
  }
};
} // namespace

std::unique_ptr<Pass> createStampBlockIdsPass() {
  return std::make_unique<StampBlockIdsPass>();
}

} // namespace sea
