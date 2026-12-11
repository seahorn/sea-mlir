// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- LoopRules.h - the loop write rules footprint, distinct ---*- C++ -*-===//
//
// The loop write rules of docs/design/LoopWriteRules.md that
// sea-summarize-loops applies to the loops a client names (section 4.1,
// `footprint`; section 4.3, `distinct`): checks, declarations of the
// footprint functions, and the asserts in the loop body, before the loop
// is summarized (lib/Transforms/LoopRules.cpp).
//
//===----------------------------------------------------------------------===//

#ifndef SEA_TRANSFORMS_LOOPRULES_H
#define SEA_TRANSFORMS_LOOPRULES_H

#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Dialect/Sea/ShadowMemory.h"

#include "mlir/IR/BuiltinOps.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/Support/JSON.h"

#include <string>

namespace sea {

/// The names of the rule asserts (NameLocs around the update's location).
inline constexpr llvm::StringLiteral kLoopWithinName = "sea.loop.within";
inline constexpr llvm::StringLiteral kLoopDistinctName = "sea.loop.distinct";

/// The rules a client asked for on one loop.
struct LoopRuleRequest {
  bool footprint = false;
  bool distinct = false;
  bool any() const { return footprint || distinct; }
};

/// What applying the rules to one loop made, for the summarizer and the
/// manifest.
struct LoopRuleOutcome {
  /// the asserts the rules added -> their manifest role (`within`,
  /// `distinct`)
  llvm::DenseMap<mlir::Operation *, std::string> assertRoles;
  /// the manifest's `functions` entries of the declarations (fp.lo,
  /// fp.len)
  llvm::json::Array functions;
  /// the manifest's `writes` (memory, base, updates)
  llvm::json::Object writes;
  bool hasWrites = false;
  /// the manifest's `rules`: [{rule, status, refusal?, rests_on?}]
  llvm::json::Array rules;
  /// the declarations added to the module
  uint64_t declared = 0;
};

/// Applies the requested rules to `loop`, a top-level loop of `program`
/// that the summary refusals accept, whose head id is `head`. Refusals are
/// errors (one per rule, docs/design/LoopWriteRules.md, section 4.4,
/// Q7): summarize.write-memories / -memory-kind / -op / -base (loopWrites),
/// summarize.write-not-state (distinct: a write whose offset or length is
/// not a function of the head's arguments, LoopWrite::fromState),
/// summarize.pair-cfg (distinct: the updates are not in one block that
/// dominates every sea.loop.next, or a sea.loop.exit is reachable from it),
/// summarize.rule-name-clash (a footprint function's name is in the module
/// already). On a refusal nothing is changed, `out.rules` records it and
/// the result is failure. Otherwise:
///   footprint: two body-less declarations `@<program>.loop.<head>.fp.lo`
///     and `.fp.len` (integer state components, then integer inputs ->
///     i64) at the end of `module`, called at the top of the head block,
///     and after each update u of the written memory, with offset o and
///     length L (i64 terms of the body):
///       assert L == 0 or ((o - lo) ule len and L ule len - (o - lo))
///     named sea.loop.within (utils/derive-loop-within.py);
///   distinct: a ghost D = sea.mem.const 0 shadow (pointer-indexed, i8
///     cells) at the top of the updates' block, and before each update,
///     pointer p, length L:
///       assert box.all (t) = (0) to (L) { load D[ptr.add(p, t)] == 0 }
///     named sea.loop.distinct, then D := sea.memset D[p], 1, L.
mlir::LogicalResult applyLoopRules(mlir::ModuleOp module, ProgramOp program,
                                   LoopOp loop, llvm::StringRef head,
                                   const LoopRuleRequest &req,
                                   const MemoryRoles &roles,
                                   LoopRuleOutcome &out);

} // namespace sea

#endif // SEA_TRANSFORMS_LOOPRULES_H
