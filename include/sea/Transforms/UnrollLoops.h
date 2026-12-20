// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- UnrollLoops.h - the loops file: loop structure and bounds -*- C++ -*-=//
//
// The loops file (docs/reference/loops-file.md, a contract for external
// tools; docs/design/Unroll.md, decision 2): the loop structure of each
// program as JSON, with the bound sea-unroll uses for each loop and, after
// a cut check, the cuts it reached. Written by `sea-vc --unroll-loops-out`
// and the pass `sea-dump-loops{out=}`; read by `sea-vc --unroll-bounds`,
// which takes the per-loop bounds from it (any subset of the written form
// that has `programs.<name>.loops[].head` and `bound`).
//
// Loops are named as sea-unroll names them, so a file written before the
// unrolling names the heads its cuts report: a block is named by the
// first entry of its sea.block_ids, or, when the program has none, by its
// position in the region (the ids sea-unroll stamps).
//
//===----------------------------------------------------------------------===//

#ifndef SEA_TRANSFORMS_UNROLLLOOPS_H
#define SEA_TRANSFORMS_UNROLLLOOPS_H

#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Transforms/Unroll.h"

#include "mlir/Pass/Pass.h"
#include "llvm/Support/JSON.h"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace sea {

/// The version of the loops file this build writes and reads.
inline constexpr int64_t kLoopsFileVersion = 1;

/// The loops of \p program (reducible or not: the WTO's components) as the
/// file's program object: `{"bound": <bound or null>, "loops": [...]}`,
/// each loop `{"head", "loc", "depth", "bound", "exits", "children"}`;
/// `bound` of a loop is at[head], else \p bound, else null.
/// A program with sea.loop ops: the loops of its CFG form (sea-inline-loops
/// on a copy); fails (reported) if that inlining fails.
mlir::FailureOr<llvm::json::Object> loopsOf(ProgramOp program,
                                            std::optional<unsigned> bound,
                                            const UnrollHeadBounds &at);

/// The cut check's answer for one program, added to its object: every
/// loop gets `"reached"`, the contexts of its reached cuts (each an
/// array of integers, outermost first; in the order of \p r, sorted by
/// the cut check), and the program `"cut_check": {"status", "complete"}`
/// (complete: unreachable or reached, and no round stopped the check).
/// A loop with cuts reached only with the model's table of an
/// uninterpreted function (` uf=model` on `unroll-bound-reached:`) also
/// gets `"reached_uf_model"`, those contexts (a subset of `"reached"`).
struct ReachedCuts {
  std::string status;
  bool complete = true;
  std::vector<UnrollCut> cuts;
  /// per entry of cuts: reached only with the model's table (uf=model)
  std::vector<bool> ufModel;
};
void addReachedCuts(llvm::json::Object &programObj, const ReachedCuts &r);

/// The whole file: `{"version": 1, "programs": {<name>: <object>}}`.
llvm::json::Value loopsFile(llvm::json::Object programs);

/// Reads the per-loop bounds of a loops file: program name -> head ->
/// bound. A loop whose bound is null or absent has none. Errors
/// (unroll.bounds-file): unreadable or not JSON, another version, not the
/// file's shape (a loop without a head, a bound that is not a positive
/// integer, a head twice in one program).
mlir::LogicalResult
readUnrollBounds(llvm::StringRef path,
                 std::map<std::string, UnrollHeadBounds> &out);

/// The text form of the program's WTO on stderr (the `wto.*` lines,
/// DumpLoopsWto.cpp; `edges`: one line per edge). Fails (reported) only if
/// the WTO differs from CFGLoopInfo on a reducible CFG.
mlir::LogicalResult printWto(ProgramOp program, bool edges);

/// sea-dump-loops{format= out= bound= at= edges=}: writes the loops file of
/// the module (format=json, the default), or prints each program's WTO as
/// text on stderr (format=wto).
std::unique_ptr<mlir::Pass> createDumpLoopsPass();

} // namespace sea

#endif // SEA_TRANSFORMS_UNROLLLOOPS_H
