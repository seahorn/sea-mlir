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
#include "sea/Transforms/LoopWrites.h"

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
inline constexpr llvm::StringLiteral kLoopRankInitName = "sea.loop.rank.init";
inline constexpr llvm::StringLiteral kLoopRankStepName = "sea.loop.rank.step";
inline constexpr llvm::StringLiteral kLoopAdjacentName = "sea.loop.adjacent";
inline constexpr llvm::StringLiteral kLoopTripsName = "sea.loop.trips";
/// a shadow written memory: the keys of an effect's tile stay below offset
/// 2^64 (docs/design/LoopWriteRules.md, stage 9)
inline constexpr llvm::StringLiteral kLoopNoWrapName = "sea.loop.nowrap";
/// a masked effect (`effect-mask=`): an update writes only offsets the mask
/// selects; after the loop, the unmasked offsets of the written range hold
/// the gap function in the loop's initial memory
/// (docs/design/LoopWriteRules.md, section 4.2, "Masked tiles")
inline constexpr llvm::StringLiteral kLoopMaskName = "sea.loop.mask";
inline constexpr llvm::StringLiteral kLoopGapName = "sea.loop.gap";

/// The rules a client asked for on one loop.
struct LoopRuleRequest {
  bool footprint = false;
  bool distinct = false;
  /// effect of one loop; implies footprint (its within asserts are the
  /// effect's first obligation)
  bool effect = false;
  /// effect with a mask (`effect-mask=`; implies effect): declarations
  /// `.effect.mask` / `.effect.gap`, the value assert on masked offsets
  /// only, an assert sea.loop.mask after each update, and the gap assert
  /// after the loop (section 4.2, "Masked tiles")
  bool masked = false;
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
  /// the claimed memory (`<rule>=<head>@<k>`): the state index of the
  /// memory the rules are about; every other memory state component is
  /// loop state (docs/design/LoopWriteRules.md, section 3, "The claimed
  /// memory"). None: the one written memory component
  std::optional<unsigned> memory;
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
/// or of a pair of loops (docs/design/LoopWriteRules.md, section 4.3).
struct LoopPairPlan {
  /// rankName: the same loop's rank function; empty for two loops
  std::string programName, rankName;
  /// the updates of the written memory of the loop (L1 for two loops), in
  /// order, all in one block U; U dominates every sea.loop.next (and, for
  /// two loops, every sea.loop.exit) it reaches; for the same loop U
  /// reaches no sea.loop.exit
  llvm::SmallVector<LoopPairUpdate> updates;
  /// two loops (Theorem P2): L2, whose body B copies, and its updates
  LoopOp second;
  llvm::SmallVector<LoopPairUpdate> secondUpdates;
};

/// What buildPairProgram made, for the manifest.
struct PairProgramInfo {
  /// the original program's sites in the loop body, and their copies in A
  /// and B (aligned); for two loops `bodySites` are L1's (aligned with
  /// `aSites`) and `secondBodySites` L2's (aligned with `bSites`)
  std::vector<uint64_t> bodySites, aSites, bSites, secondBodySites;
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
/// For the last loop of an effect over several loops (`multiEnd` set) the
/// box.set's operands are computed before the loops instead:
///     sea.box.set m0[ptr.add(b, lo0)] (t) = 0 to (end - lo0)
///       { value(lo0 + t, x) } inplace
/// with m0 L1's initial memory, lo0 = tile.lo_1(0, x), end =
/// tile.lo_1(T, x) (section 4.2, "Several loops").
/// A masked effect (`maskName` set, one loop only) has the body
/// `select(mask(lo0 + t, x), value(lo0 + t, x), gap(lo0 + t, x))`, and
/// before it, at the exit (buildEffectGap):
///     assert box.all (t) = (0) to (count_j(x, v) - lo0)
///       { mask(e, x) or load m0[ptr.add(b, e)] == gap(e, x) },  e = lo0 + t
/// named sea.loop.gap (section 4.2, "Masked tiles").
struct LoopEffectPlan {
  /// the state index of the written memory
  unsigned memory = 0;
  /// the `ins` index of the base pointer
  unsigned base = 0;
  std::string loName, valueName;
  /// a masked effect: the mask and gap functions' names (empty: unmasked)
  std::string maskName, gapName;
  /// per exit index: the count function's name
  llvm::SmallVector<std::string> countNames;
  /// each sea.loop.exit of the body -> the operand that passes the
  /// written memory (the head's block argument: checked)
  llvm::DenseMap<mlir::Operation *, unsigned> exitOperand;
  /// several loops: the box.set's operands (see above) and value's
  /// integer inputs
  mlir::Value multiM0, multiBase, multiLo0, multiEnd;
  llvm::SmallVector<mlir::Value> multiIns;
};

/// lo0 of `plan` before `loop` (at the builder's insertion point): the
/// call of fp.lo on the integer state operands and integer inputs.
mlir::Value buildEffectLo0(mlir::OpBuilder &b, const LoopEffectPlan &plan,
                           LoopOp loop);

/// count_j(x, v) of `plan` at an exit with index `exit` (one loop), at the
/// builder's insertion point: `ins` the loop's inputs, `exitValues` the
/// values the exit passes on.
mlir::Value buildEffectCount(mlir::OpBuilder &b, mlir::Location loc,
                             const LoopEffectPlan &plan, unsigned exit,
                             mlir::ValueRange ins, mlir::ValueRange exitValues);

/// The box.set of `plan` at an exit with index `exit`, at the builder's
/// insertion point: `m0`, `base` and `ins` are the loop's operands
/// (initial memory, base pointer, inputs), `lo0` from buildEffectLo0,
/// `exitValues` the values the exit passes on (the memory among them is
/// ignored); `count`, when set, count_j(x, v) from buildEffectCount.
mlir::Value buildEffectSet(mlir::OpBuilder &b, mlir::Location loc,
                           const LoopEffectPlan &plan, unsigned exit,
                           mlir::Value m0, mlir::Value base, mlir::Value lo0,
                           mlir::ValueRange ins, mlir::ValueRange exitValues,
                           mlir::Value count = {});

/// The gap assert of a masked `plan` (maskName set) at an exit, at the
/// builder's insertion point, before the box.set: over the written range
/// [lo0, count), every offset the mask does not select holds gap in the
/// loop's initial memory `m0` (the gap condition of sea-bed's
/// masked_tile_effect):
///   assert box.all (t) = (0) to (count - lo0)
///            { mask(e, x) or load m0[ptr.add(base, e)] == gap(e, x) }
/// with e = lo0 + t, named sea.loop.gap.
mlir::Operation *buildEffectGap(mlir::OpBuilder &b, mlir::Location loc,
                                const LoopEffectPlan &plan, mlir::Value m0,
                                mlir::Value base, mlir::Value lo0,
                                mlir::Value count, mlir::ValueRange ins);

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
  /// rule asserts outside the loop body (effect over several loops: the
  /// rank's start before the loop, the common trip count after it), with
  /// their manifest roles
  llvm::SmallVector<std::pair<mlir::Operation *, std::string>> outerAsserts;
};

/// Whether `program` accesses a data memory: a load, store or range
/// operation (memmove: either memory) whose memory is not a shadow memory
/// (MemoryRoles). Such an access assumes A-INB under --seam.
bool hasDataAccess(ProgramOp program);

/// The rests_on entries of a rule obligation program's own --check-inb:
/// `[{program, check: check-inb}]` when `program` accesses a data memory
/// (hasDataAccess), `[]` when it accesses shadow memories only
/// (docs/design/LoopWriteRules.md, section 4.5).
llvm::json::Array loopRulesCheckInb(ProgramOp program);

/// The manifest's `writes` of a loop: {memory, memory_by (`option`: a
/// claimed memory, `writes`: the one written component), other_written
/// (the other memory state components the loop writes, loop state), base
/// (with updates), updates: [{op, at, offset_sources, length_sources}]},
/// the sources the
/// names of LoopWrite::offsetSources / lengthSources (writeSourceNames;
/// [] = a constant). Empty when the loop writes no memory.
llvm::json::Object loopWritesJson(const LoopWrites &w);

/// Warns summarize.write-from-state-memory (once per loop, at its first
/// such update) when an update of `w` has an offset or length read from a
/// memory state component (write_source::WrittenMemory, StateMemory): the
/// rules apply, but the iteration and pair programs start from an
/// arbitrary state, so the obligations may fail on a correct loop
/// (docs/design/LoopWriteRules.md, section 3, "Offsets of any source").
void warnStateMemorySources(ProgramOp program, llvm::StringRef head,
                            const LoopWrites &w);

/// Applies the requested rules to `loop`, a top-level loop of `program`
/// that the summary refusals accept, whose name is `head` (its
/// sea.loop_name or head id; docs/design/PureLoops.md, "Loop names");
/// `prefix` starts the declarations' names (`<program>` below: the
/// program's name unless sea-summarize-loops{side-prefix} gives one; the
/// pair program is named by the program). Refusals are
/// errors (one per rule, docs/design/LoopWriteRules.md, section 4.4,
/// Q7): summarize.rule-memory / write-memories / -memory-kind / -op /
/// -base (loopWrites, with `req.memory` as the claim),
/// summarize.pair-cfg (distinct: the updates are not all in one block),
/// summarize.rule-name-clash (a footprint function's name is in the module
/// already); for effect (section 4.2): summarize.effect-write-op (an
/// update other than a sea.store of an integer or a sea.memset),
/// summarize.effect-exit-memory (an exit that passes no version of the written
/// memory, or a loop that writes none), summarize.effect-exit-writes (an exit
/// that passes a written version, not the head's argument, directly or
/// forwarded through body block arguments: LoopWriteExit::source). On a refusal
/// nothing is changed, `out.rules` records it and the result is failure.
/// Otherwise:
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
///     with `req.masked` also declarations `.effect.mask` ((e: i64, integer
///     inputs) -> i1) and `.effect.gap` ((e: i64, integer inputs) -> i8),
///     after each update's within assert, offset o, length L:
///         assert box.all (t) = (0) to (L) { mask(o + t, x) }
///                                                   (sea.loop.mask)
///     and the value assert's body `not mask(lo + t, x) or ...`; the
///     summarizer adds the gap assert (buildEffectGap) at each exit;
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
///     Refusals of pair: summarize.pair-cfg (the updates are not in one block
///     that dominates every sea.loop.next and reaches no sea.loop.exit),
///     summarize.pair-prefix-loop (`req.pairPrefixLoop`),
///     summarize.rule-name-clash (the rank function or the pair program).
mlir::LogicalResult
applyLoopRules(mlir::ModuleOp module, ProgramOp program, llvm::StringRef prefix,
               LoopOp loop, llvm::StringRef head, const LoopRuleRequest &req,
               const MemoryRoles &roles, LoopRuleOutcome &out);

/// What checkLoopPair found for a pair of loops `<h1>+<h2>`.
struct LoopPairOutcome {
  /// the rule entry for the `rules` of both loops' manifest entries:
  /// {rule: pair, heads: [h1, h2], status, refusal? / pair_program?}
  llvm::json::Object rule;
  /// applied: the manifest's `writes` of L1 and of L2 (loopWritesJson),
  /// for a loop no per-loop rule records them for
  llvm::json::Object writes1, writes2;
  /// applied: what the summarizer needs for the pair program and the
  /// write-once claim
  std::optional<LoopPairPlan> plan;
};

/// The pair rule of two top-level loops `first` (L1, head `h1`) and
/// `second` (L2, head `h2`) of `program`, both accepted by the summary
/// refusals (docs/design/LoopWriteRules.md, section 4.3, Theorem P2).
/// Changes nothing; the refusals are errors, recorded in `out.rule`:
/// those of loopWrites on either loop (claims `claim1`, `claim2`: the
/// claimed memories of L1 and L2); summarize.pair-prefix-loop
/// (`prefixLoop`, a loop before L1 the prefix cannot summarize);
/// summarize.pair-chain
/// (a loop writes no memory, the two written memories differ in type, or
/// L2's initial written memory is not L1's exit memory, through memory
/// updates between the loops: a block argument of an exit block of L1
/// that only L1 reaches, which every sea.loop.exit to that block passes
/// as its version of the written memory); summarize.pair-operands (an
/// input of L2 defined after L1; its initial state may come from L1);
/// summarize.pair-cfg (L1's updates in more than one block U, or a
/// sea.loop.next or sea.loop.exit of L1 that U reaches but does not
/// dominate; with `writeOnce` also: L2's updates in more than one block,
/// a sea.loop.next of L2 that its block reaches but does not dominate, L2
/// not in the block L1's exits reach, or an exit block of L1 that another
/// block reaches); summarize.rule-name-clash (@<program>.pair.<h1>.<h2>).
mlir::LogicalResult
checkLoopPair(mlir::ModuleOp module, ProgramOp program, LoopOp first,
              llvm::StringRef h1, LoopOp second, llvm::StringRef h2,
              mlir::Operation *prefixLoop, bool writeOnce,
              const MemoryRoles &roles, std::optional<unsigned> claim1,
              std::optional<unsigned> claim2, LoopPairOutcome &out);

/// The write-once claim over the loops of `plan` (checkLoopPair applied,
/// with writeOnce; instrument-only), section 4.3: a shadow memory W
/// (cells 0) before L1, carried in L1's state and passed by each of L1's
/// sea.loop.exit (a new last argument of each exit block and of each post
/// region), into L2's state; in each loop, before each update, pointer p,
/// length L:
///   assert box.all (t) = (0) to (L) { load W[ptr.add(p, t)] == 0 }
///                                                   (sea.loop.once)
///   W := sea.memset W[p], 1, L
/// The asserts get role `once` in `out1` (L1's) and `out2` (L2's).
mlir::LogicalResult addPairWriteOnce(LoopOp first, const LoopPairPlan &plan,
                                     LoopRuleOutcome &out1,
                                     LoopRuleOutcome &out2);

/// An effect over two loops `<h1>+<h2>` (docs/design/LoopWriteRules.md,
/// section 4.2, "Several loops", Theorem E-k), as checkLoopEffects found
/// it.
struct LoopEffectsPlan {
  LoopOp first, second;
  std::string h1, h2;
  /// loopWrites of each loop, taken before any rule changed the loops
  std::optional<LoopWrites> w1, w2;
  /// the written memory is a shadow memory (within over the keys,
  /// sea.loop.nowrap at L1's sea.loop.next)
  bool shadow = false;
};

/// What checkLoopEffects found for `<h1>+<h2>`.
struct LoopEffectsOutcome {
  /// the rule entry for the `rules` of both loops' manifest entries:
  /// {rule: effect, heads: [h1, h2], status, refusal? / rests_on?}
  llvm::json::Object rule;
  /// applied: the manifest's `writes` of L1 and of L2 (loopWritesJson),
  /// for a loop no per-loop rule records them for
  llvm::json::Object writes1, writes2;
  std::optional<LoopEffectsPlan> plan;
};

/// The refusals of an effect over the two top-level loops `first` (L1)
/// and `second` (L2) of `program`, both accepted by the summary refusals.
/// Changes nothing; errors, recorded in `out.rule`: those of loopWrites
/// (claims `claim1`, `claim2`); per loop, those of the effect of one loop
/// (summarize.effect-write-op, summarize.effect-exit-memory,
/// summarize.effect-exit-writes); summarize.effect-loops-chain (a loop with
/// more than one exit; L2's initial written memory not the argument of L1's
/// exit block that L1's exit passes its memory in, or that argument with
/// another use, or that block reached by another block; L2's exit block reached
/// by another block); summarize.pair-operands (an input or an initial state
/// value of L2 other than its written memory defined after L1);
/// summarize.effect-loops-base (the bases are not one SSA value);
/// summarize.effect-loops-inputs (the integer inputs of the loops differ);
/// summarize.rule-name-clash (`prefix` as for applyLoopRules).
mlir::LogicalResult
checkLoopEffects(mlir::ModuleOp module, ProgramOp program,
                 llvm::StringRef prefix, LoopOp first, llvm::StringRef h1,
                 LoopOp second, llvm::StringRef h2, const MemoryRoles &roles,
                 std::optional<unsigned> claim1, std::optional<unsigned> claim2,
                 LoopEffectsOutcome &out);

/// The obligations of the effect over the loops of `plan`
/// (checkLoopEffects applied), after the per-loop rules: per loop j,
/// declarations `@<p>.loop.<hj>.tile.lo` / `.tile.len` ((r: i64, integer
/// inputs) -> i64), `.rank` ((integer state, integer inputs) -> i64; an
/// existing generated rank of that loop is shared), `.trips.0` ((integer
/// inputs, integer exit values) -> i64), and `@<p>.loop.<h1>.effect.value`
/// ((e: i64, integer inputs) -> i8), with r = rank(s), lo =
/// tile.lo(r, x), len = tile.len(r, x):
///   before Lj:          assert rank(s0, x) == 0         (sea.loop.rank.init)
///   after each update:  within [lo, lo + len), as footprint
///                                                       (sea.loop.within)
///   at each loop.next:  value over the tile, as one loop (sea.loop.value)
///                       assert rank(s', x) == r + 1 and r + 1 ugt r
///                                                       (sea.loop.rank.step)
///   at L1's loop.next:  assert tile.lo_2(r) == lo + len and lo + len uge lo
///                       and tile.lo_1(r + 1) == tile.lo_2(r) + tile.len_2(r)
///                       and that sum uge tile.lo_2(r)  (sea.loop.adjacent)
///   at the loop.exit:   assert r == trips_j(x, v)       (sea.loop.trips)
///   after L2:           assert trips_2(x, v2) == trips_1(x, v1)
///                                                       (sea.loop.trips)
/// and, when `summarize`, `out2.effect` (multi) for the summarizer: L2's
/// exit memory becomes the box.set over [tile.lo_1(0), tile.lo_1(T)), T =
/// trips_1(x, v1), with tile.lo_1(0) computed before L1 and tile.lo_1(T)
/// before L2. `<p>` is `prefix`, as for applyLoopRules.
mlir::LogicalResult applyLoopEffects(mlir::ModuleOp module, ProgramOp program,
                                     llvm::StringRef prefix,
                                     const LoopEffectsPlan &plan,
                                     bool summarize, LoopRuleOutcome &out1,
                                     LoopRuleOutcome &out2);

/// The pair program of `loop` (a loop of `program` that applyLoopRules
/// instrumented with pair, before it is summarized), or of the pair of
/// loops `loop`, `plan.second` (checkLoopPair), inserted after `program`
/// in `module` (docs/design/LoopWriteRules.md, section 4.3): a copy of
/// `program` in which `loop` is replaced by
///   A: fresh state (sites "sea.pair.a.state"), assume Inv(s_a, x); a
///      copy of the body (sites renumbered); G := sea.mem.const 0 shadow
///      at the top of A, and after each update, pointer p, length L: G :=
///      sea.memset G[p], 1, L; sea.loop.next -> B with G (the last mark
///      when the updates' block dominates it, the unmarked G otherwise);
///      sea.loop.exit -> sea.unreachable for the same loop, -> B with G
///      as sea.loop.next for two loops;
///   B: fresh state ("sea.pair.b.state") of the loop (of L2 for two
///      loops), assume Inv(s_b, x) (L2's Inv on L2's inputs), and for the
///      same loop assume rank(s_a, x) ult rank(s_b, x); a copy of the body
///      (of L2's body; sites renumbered), before each update, pointer q,
///      length L:
///        assert box.all (t) = (0) to (L) { load G[ptr.add(q, t)] == 0 }
///                                                   (sea.pair.disjoint)
///      sea.loop.next and sea.loop.exit -> sea.halt;
/// and the blocks only the loop's exits reach erased (L2 among them).
/// The other loops and the asserts are left to the caller (summarized;
/// turned into assumes).
mlir::FailureOr<ProgramOp> buildPairProgram(mlir::ModuleOp module,
                                            ProgramOp program, LoopOp loop,
                                            const LoopPairPlan &plan,
                                            PairProgramInfo &info);

} // namespace sea

#endif // SEA_TRANSFORMS_LOOPRULES_H
