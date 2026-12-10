// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- StampBlockIds.h - sea-stamp-block-ids: name blocks and loops -*- C++
//-*-//
//
// Position ids (sea.block_ids) on the blocks of a program that has none,
// sea.loop bodies included, so loops have names (their head's id) before
// any pass that keys on them: sea-summarize-loops{generate=}, the loops
// file, sea-unroll (lib/Transforms/StampBlockIds.cpp).
//
//===----------------------------------------------------------------------===//

#ifndef SEA_TRANSFORMS_STAMPBLOCKIDS_H
#define SEA_TRANSFORMS_STAMPBLOCKIDS_H

#include "sea/Dialect/Sea/SeaOps.h"

#include "mlir/Pass/Pass.h"

namespace sea {

/// Stamps ["<n>"] on the terminator of every CFG block of `program` (its
/// region and every sea.loop body, nested ones included), n counting in
/// pre-order: a block, then the bodies of the sea.loop that ends it, then
/// the next block. A program some block of which carries ids is left as it
/// is. Returns the number of blocks stamped.
uint64_t stampBlockIds(ProgramOp program);

/// The pass.
std::unique_ptr<mlir::Pass> createStampBlockIdsPass();

} // namespace sea

#endif // SEA_TRANSFORMS_STAMPBLOCKIDS_H
