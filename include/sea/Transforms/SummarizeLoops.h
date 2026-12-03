// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- SummarizeLoops.h - sea-summarize-loops: loop -> summary --*- C++ -*-===//
//
// A sea.loop with a summary (`inv`, `post j`) replaced by the summary and
// its obligations (docs/design/PureLoops.md, "Formal semantics and
// summaries"; lib/Transforms/SummarizeLoops.cpp).
//
//===----------------------------------------------------------------------===//

#ifndef SEA_TRANSFORMS_SUMMARIZELOOPS_H
#define SEA_TRANSFORMS_SUMMARIZELOOPS_H

#include "sea/Dialect/Sea/SeaOps.h"

#include "mlir/Pass/Pass.h"

namespace sea {

/// The number of loops sea-summarize-loops replaced, on the program (i64,
/// added up over runs; it survives a print / parse, so a dumped summarized
/// program keeps it): sea-vc reports a sat of such a program, or of one
/// with a site at a context with `*`, as unconfirmed, not a run of the
/// original (docs/design/PureLoops.md, D6).
inline constexpr llvm::StringLiteral kSummarizedAttr = "sea.summarized";

/// On the cut query sea-vc --unroll-check-cuts makes of a summarized
/// program (unit): a sat of it is a reached cut, reported as such, not an
/// unconfirmed counterexample.
inline constexpr llvm::StringLiteral kSummaryCutQueryAttr =
    "sea.summary_cut_query";

/// What sea-summarize-loops did to a program.
struct SummarizeCounts {
  /// loops replaced by their summary
  uint64_t summarized = 0;
  /// loops with a summary that stay (a named refusal, warning
  /// summarize.<why>)
  uint64_t refused = 0;
};

/// Replaces every sea.loop of `program` that carries a summary by the
/// summary and its obligations; refuses (a warning per loop, the loop
/// kept with its summary) what the first slice does not handle. Failure
/// only on a postcondition violation (sea-summarize-loops.postcondition).
mlir::FailureOr<SummarizeCounts> summarizeLoops(ProgramOp program);

/// The pass.
std::unique_ptr<mlir::Pass> createSummarizeLoopsPass();

} // namespace sea

#endif // SEA_TRANSFORMS_SUMMARIZELOOPS_H
