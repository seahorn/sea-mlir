// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- Unroll.h - sea-unroll: bounded unrolling by context ------*- C++ -*-===//
//
// Bounded unrolling of the loops of a sea.program (docs/design/Unroll.md,
// "Unrolling by context", "The cut"; lib/Transforms/Unroll.cpp).
//
//===----------------------------------------------------------------------===//

#ifndef SEA_TRANSFORMS_UNROLL_H
#define SEA_TRANSFORMS_UNROLL_H

#include "sea/Dialect/Sea/SeaOps.h"

#include "mlir/Pass/Pass.h"

namespace sea {

struct UnrollCounts {
  /// the bound (head executions per component and context)
  uint64_t bound = 0;
  /// block copies made (the copies of top-level blocks included)
  uint64_t copies = 0;
  /// cut blocks: one per head copy that would exist at index `bound`
  uint64_t cuts = 0;
  /// components of the input
  uint64_t loops = 0;
};

/// Unrolls `program` (reducible, in loop-closed form: sea-lcssa) to
/// `bound` head executions per component and context. A program without
/// a loop is unchanged (loops = 0). Errors: unroll.bound (bound 0),
/// unroll.irreducible (naming a block of the cycle), unroll.not-lcssa,
/// unroll.site-context (a site already has a context),
/// unroll.block-ids (some blocks have ids and some not, or two heads share
/// one).
mlir::FailureOr<UnrollCounts> unrollProgram(ProgramOp program, unsigned bound);

std::unique_ptr<mlir::Pass> createUnrollPass();
std::unique_ptr<mlir::Pass> createUnrollPass(unsigned bound);

/// On the terminator of a block copy with a non-empty context: the
/// context (an ArrayAttr of i64, outermost first). With the block's ids
/// (kBlockIdsAttr) it names the copy.
inline constexpr llvm::StringLiteral kBlockCtxAttr = "sea.block_ctx";
/// On the sea.unreachable of a cut block: a dictionary {head = <the
/// head's id>, ctx = <the context of the head copy that would exist, its
/// last index the bound>}, for the cut check (Unroll.md step 5).
inline constexpr llvm::StringLiteral kUnrollCutAttr = "sea.unroll_cut";
/// On the sea.program after sea-unroll, when it had a loop: a dictionary
/// of i64 attributes bound, copies, cuts, loops.
inline constexpr llvm::StringLiteral kUnrollStatsAttr = "sea.unroll";

} // namespace sea

#endif // SEA_TRANSFORMS_UNROLL_H
