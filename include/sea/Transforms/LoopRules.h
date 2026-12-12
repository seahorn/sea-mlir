// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- LoopRules.h - the loop write rules on one loop -----------*- C++ -*-===//
//
// The loop write rules of docs/design/LoopWriteRules.md that
// sea-summarize-loops applies to the loops a client names (section 4.1,
// `footprint`; section 4.2, `effect` of one loop; section 4.3,
// `distinct`; section 4.3, `pair` of one loop): checks, declarations of the
// rule functions, and the asserts in the loop body, before the loop is
// summarized; for effect also the sea.box.set at each exit of the
// summarized loop; for pair the pair program (lib/Transforms/LoopRules.cpp).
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
#include <vector>

namespace sea {

/// The names of the rule asserts (NameLocs around the update's location).
inline constexpr llvm::StringLiteral kLoopWithinName = "sea.loop.within";
inline constexpr llvm::StringLiteral kLoopDistinctName = "sea.loop.distinct";
inline constexpr llvm::StringLiteral kLoopValueName = "sea.loop.value";
inline constexpr llvm::StringLiteral kLoopTileName = "sea.loop.tile";
inline constexpr llvm::StringLiteral kLoopCountName = "sea.loop.count";
inline constexpr llvm::StringLiteral kLoopRankName = "sea.loop.rank";
inline constexpr llvm::StringLiteral kLoopOnceName = "sea.loop.once";
inline constexpr llvm::StringLiteral kPairDisjointName = "sea.pair.disjoint";

/// The rules a client asked for on one loop.
struct LoopRuleRequest {
  bool footprint = false;
  bool distinct = false;
  /// effect of one loop; implies footprint (its within asserts are the
  /// effect's first obligation)
  bool effect = false;
  /// pair of the same loop (section 4.3): the rank obligation in the loop,
  /// and the pair program @<program>.pair.<head>
  bool pair = false;
  /// pair with instrument-only: the write-once claim sea.loop.once, a
  /// shadow memory carried in the loop's state (set by the summarizer)
  bool writeOnce = false;
  /// pair: a loop before this one (on a path from the entry that does not
  /// leave through this loop's exits) that the pair program's prefix
  /// cannot summarize (set by the summarizer:
  /// summarize.pair-prefix-loop)
  mlir::Operation *pairPrefixLoop = nullptr;
  bool any() const { return footprint || distinct || effect || pair; }
};

/// One update of the written memory, as the pair program copies it: the
/// op, its destination pointer and its length (a value of the body, or a
/// constant when `length` is null).
struct LoopPairUpdate {
  mlir::Operation *op = nullptr;
  mlir::Value ptr;
  mlir::Value length;
  uint64_t constantLength = 0;
};

/// What the summarizer needs to build the pair program of a same-loop pair
/// (docs/design/LoopWriteRules.md, section 4.3).
struct LoopPairPlan {
  std::string programName, rankName;
  /// the updates of the written memory, in order, all in one block that
  /// dominates every sea.loop.next and reaches no sea.loop.exit
  llvm::SmallVector<LoopPairUpdate> updates;
};

/// What buildPairProgram made, for the manifest.
struct PairProgramInfo {
  /// the original program's sites in the loop body, and their copies in A
  /// and B (aligned)
  std::vector<uint64_t> bodySites, aSites, bSites;
  /// the fresh sites of the state of A and of B (one per state component)
  std::vector<uint64_t> aFresh, bFresh;
  /// the disjointness asserts (kept as asserts; every other assert of the
  /// pair program becomes an assume)
  llvm::SmallVector<mlir::Operation *> disjoint;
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
  /// pair: what the summarizer needs for the pair program
  std::optional<LoopPairPlan> pair;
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
///     (utils/derive-loop-effect.py); `out.effect` for the summarizer;
///   pair (same loop, section 4.3): a declaration
///     `@<program>.loop.<head>.rank` ((integer state, integer inputs) ->
///     i64), called at the top of the head block, and at each
///     sea.loop.next (state s'):
///       assert rank ult rank(s', x)                 (sea.loop.rank)
///     `out.pair` for the summarizer's pair program; with `writeOnce`
///     (instrument-only) also the write-once claim: a shadow memory W
///     (the written memory's type, cells 0) appended to the loop's state,
///     and before each update, pointer p, length L:
///       assert box.all (t) = (0) to (L) { load W[ptr.add(p, t)] == 0 }
///                                                   (sea.loop.once)
///       W := sea.memset W[p], 1, L
///     Refusals of pair: summarize.write-not-state (as distinct),
///     summarize.pair-cfg (the updates are not in one block that dominates
///     every sea.loop.next and reaches no sea.loop.exit),
///     summarize.pair-prefix-loop (`req.pairPrefixLoop`),
///     summarize.rule-name-clash (the rank function or the pair program).
mlir::LogicalResult applyLoopRules(mlir::ModuleOp module, ProgramOp program,
                                   LoopOp loop, llvm::StringRef head,
                                   const LoopRuleRequest &req,
                                   const MemoryRoles &roles,
                                   LoopRuleOutcome &out);

/// The pair program of `loop` (a loop of `program` that applyLoopRules
/// instrumented with pair, before it is summarized), inserted after
/// `program` in `module` (docs/design/LoopWriteRules.md, section 4.3): a
/// copy of `program` in which `loop` is replaced by
///   A: fresh state (sites "sea.pair.a.state"), assume Inv(s_a, x); a
///      copy of the body (sites renumbered); G := sea.mem.const 0 shadow
///      at the top of the updates' block, and after each update, pointer
///      p, length L: G := sea.memset G[p], 1, L; sea.loop.next -> B,
///      sea.loop.exit -> sea.unreachable;
///   B: fresh state ("sea.pair.b.state"), assume Inv(s_b, x), assume
///      rank(s_a, x) ult rank(s_b, x); a copy of the body (sites
///      renumbered), before each update, pointer q, length L:
///        assert box.all (t) = (0) to (L) { load G[ptr.add(q, t)] == 0 }
///                                                   (sea.pair.disjoint)
///      sea.loop.next and sea.loop.exit -> sea.halt;
/// and the blocks only the loop's exits reach erased. The other loops and
/// the asserts are left to the caller (summarized; turned into assumes).
mlir::FailureOr<ProgramOp> buildPairProgram(mlir::ModuleOp module,
                                            ProgramOp program, LoopOp loop,
                                            const LoopPairPlan &plan,
                                            PairProgramInfo &info);

} // namespace sea

#endif // SEA_TRANSFORMS_LOOPRULES_H
