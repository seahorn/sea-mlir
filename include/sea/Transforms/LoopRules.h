// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- LoopRules.h - the loop write rules on one loop -----------*- C++ -*-===//
//
// The loop write rules of docs/design/LoopWriteRules.md that
// sea-summarize-loops applies to the loops a client names (section 4.1,
// `footprint`; section 4.2, `effect` of one loop; section 4.3,
// `distinct`): checks, declarations of the rule functions, and the
// asserts in the loop body, before the loop is summarized; for effect also
// the sea.box.set at each exit of the summarized loop
// (lib/Transforms/LoopRules.cpp).
//
//===----------------------------------------------------------------------===//

#ifndef SEA_TRANSFORMS_LOOPRULES_H
#define SEA_TRANSFORMS_LOOPRULES_H

#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Dialect/Sea/ShadowMemory.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/BuiltinOps.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Support/JSON.h"

#include <optional>
#include <string>

namespace sea {

/// The names of the rule asserts (NameLocs around the update's location).
inline constexpr llvm::StringLiteral kLoopWithinName = "sea.loop.within";
inline constexpr llvm::StringLiteral kLoopDistinctName = "sea.loop.distinct";
inline constexpr llvm::StringLiteral kLoopValueName = "sea.loop.value";
inline constexpr llvm::StringLiteral kLoopTileName = "sea.loop.tile";
inline constexpr llvm::StringLiteral kLoopCountName = "sea.loop.count";

/// The rules a client asked for on one loop.
struct LoopRuleRequest {
  bool footprint = false;
  bool distinct = false;
  /// effect of one loop; implies footprint (its within asserts are the
  /// effect's first obligation)
  bool effect = false;
  bool any() const { return footprint || distinct || effect; }
};

/// What the summarizer needs to replace the written memory's exit value
/// of an effect loop by the sea.box.set of Lemma E
/// (docs/design/LoopWriteRules.md, section 4.2):
///   lo0 = fp.lo(integer state of s0, integer inputs)   (before the loop)
///   at an exit j with exit integers v (fresh under Post_j):
///     sea.box.set m0[ptr.add(b, lo0)] (t) = 0 to (count_j(x, v) - lo0)
///       { value(lo0 + t, x) } inplace
/// with m0 the loop's initial memory operand and b its base `ins` operand.
struct LoopEffectPlan {
  /// the state index of the written memory
  unsigned memory = 0;
  /// the `ins` index of the base pointer
  unsigned base = 0;
  std::string loName, valueName;
  /// per exit index: the count function's name
  llvm::SmallVector<std::string> countNames;
  /// each sea.loop.exit of the body -> the operand that passes the
  /// written memory (the head's block argument: checked)
  llvm::DenseMap<mlir::Operation *, unsigned> exitOperand;
};

/// lo0 of `plan` before `loop` (at the builder's insertion point): the
/// call of fp.lo on the integer state operands and integer inputs.
mlir::Value buildEffectLo0(mlir::OpBuilder &b, const LoopEffectPlan &plan,
                           LoopOp loop);

/// The box.set of `plan` at an exit with index `exit`, at the builder's
/// insertion point: `m0`, `base` and `ins` are the loop's operands
/// (initial memory, base pointer, inputs), `lo0` from buildEffectLo0,
/// `exitValues` the values the exit passes on (the memory among them is
/// ignored).
mlir::Value buildEffectSet(mlir::OpBuilder &b, mlir::Location loc,
                           const LoopEffectPlan &plan, unsigned exit,
                           mlir::Value m0, mlir::Value base, mlir::Value lo0,
                           mlir::ValueRange ins, mlir::ValueRange exitValues);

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
  /// effect: what the summarizer replaces at the exits
  std::optional<LoopEffectPlan> effect;
};

/// Applies the requested rules to `loop`, a top-level loop of `program`
/// that the summary refusals accept, whose head id is `head`. Refusals are
/// errors (one per rule, docs/design/LoopWriteRules.md, section 4.4,
/// Q7): summarize.write-memories / -memory-kind / -op / -base (loopWrites),
/// summarize.write-not-state (distinct: a write whose offset or length is
/// not a function of the head's arguments, LoopWrite::fromState),
/// summarize.pair-cfg (distinct: the updates are not all in one block),
/// summarize.rule-name-clash (a footprint function's name is in the module
/// already); for effect (section 4.2): summarize.write-not-state (as
/// distinct), summarize.effect-write-op (an update other than a
/// sea.memset of constant length), summarize.effect-other-memory (another
/// memory state component), summarize.effect-exit-memory (an exit that
/// passes no version of the written memory, or a loop that writes none),
/// summarize.effect-exit-writes (an exit that passes a written version,
/// not the head's argument). On a refusal nothing is changed, `out.rules`
/// records it and the result is failure. Otherwise:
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
///     named sea.loop.distinct, then D := sea.memset D[p], 1, L;
///   effect: footprint, declarations `@<program>.loop.<head>.effect.value`
///     ((e: i64, integer inputs) -> i8) and `.effect.count.<j>` per exit j
///     ((integer inputs, integer exit values of j) -> i64), and
///       at each sea.loop.next (memory m', state s'):
///         assert box.all (t) = (0) to (len)
///                  { load m'[ptr.add(b, lo + t)] == value(lo + t, x) }
///                                                   (sea.loop.value)
///         assert lo(s', x) == lo + len and lo + len uge lo
///                                                   (sea.loop.tile)
///       at each sea.loop.exit j (integer values v):
///         assert count_j(x, v) == lo                (sea.loop.count)
///     (utils/derive-loop-effect.py); `out.effect` for the summarizer.
mlir::LogicalResult applyLoopRules(mlir::ModuleOp module, ProgramOp program,
                                   LoopOp loop, llvm::StringRef head,
                                   const LoopRuleRequest &req,
                                   const MemoryRoles &roles,
                                   LoopRuleOutcome &out);

} // namespace sea

#endif // SEA_TRANSFORMS_LOOPRULES_H
