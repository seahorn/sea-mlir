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

/// The bound and the cuts sea-unroll recorded on `program`
/// (kUnrollStatsAttr; the attribute survives a print / parse, so a
/// dumped unrolled program has it too); none for a program sea-unroll did
/// not change. An answer on a program with cuts rests on the named
/// assumption unroll-bound (docs/agents/rules.md).
struct UnrollBoundOf {
  uint64_t bound = 0, cuts = 0;
};
inline std::optional<UnrollBoundOf> unrollBoundOf(ProgramOp program) {
  auto d = program->getAttrOfType<mlir::DictionaryAttr>(kUnrollStatsAttr);
  if (!d)
    return std::nullopt;
  UnrollBoundOf u;
  if (auto b = d.getAs<mlir::IntegerAttr>("bound"))
    u.bound = b.getInt();
  if (auto c = d.getAs<mlir::IntegerAttr>("cuts"))
    u.cuts = c.getInt();
  return u;
}

/// A cut of an unrolled program, as sea-unroll recorded it (kUnrollCutAttr).
struct UnrollCut {
  std::string head;
  llvm::SmallVector<int64_t, 4> ctx;
};

/// The prefix of the location name of a cut's assert in the cut query:
/// `unroll.cut.<n>`, n its index in makeCutQuery's list.
inline constexpr llvm::StringLiteral kUnrollCutLocPrefix = "unroll.cut.";

/// The cut query of an unrolled program (Unroll.md, "The cut"; step 5):
/// "some cut is reachable, the program's assertion assumed". Every
/// sea.assert becomes a sea.assume of its condition, and every cut block's
/// sea.unreachable (kUnrollCutAttr) becomes `sea.assert false; sea.halt`,
/// the assert located at loc("unroll.cut.<n>"(<the cut's location>)), n
/// the cut's index in the returned list (program order). The halts stay:
/// a run that ends there reaches no cut. The lowering's sea-merge-asserts
/// makes BMC form of it, so a replay that fails names the cut by its
/// assert's location (RunResult::assertLoc), whatever later passes do to
/// the blocks (whose names, ids and context, do not survive them). The
/// cuts are read here, before any lowering. Fails (unroll.cut-query) on a
/// cut without its attribute's head and ctx.
mlir::FailureOr<llvm::SmallVector<UnrollCut>> makeCutQuery(ProgramOp program);

/// In a cut query (makeCutQuery), cut \p index assumed not reached
/// again: its `sea.assert false; sea.halt` becomes a sea.unreachable, as
/// in the unrolled program (the cut check's later rounds, Unroll.md "The
/// cut": every reached cut reported). Fails (unroll.cut-query) when no
/// assert names that cut.
mlir::LogicalResult blockCut(ProgramOp query, unsigned index);

/// The cut a location names (kUnrollCutLocPrefix), as an index.
std::optional<unsigned> cutIndexOf(llvm::StringRef locName);

std::unique_ptr<mlir::Pass> createUnrollCutQueryPass();

} // namespace sea

#endif // SEA_TRANSFORMS_UNROLL_H
