// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- FuzzTrace.h - the executor side of fuzz guidance ---------*- C++ -*-===//
//
// DESIGN SKETCH (docs/design/FuzzGuidance.md): declarations only. Nothing
// here is implemented or used yet. The sketch lives outside include/ so the
// developer package does not install it; step 1 of the refactor plan moves
// it to include/sea/Interp/ with its implementation. Only the trivial
// inline recorders of FuzzTrace have bodies, because their bodies are the
// event semantics.
//
// An executor runs one trial of a program on the inputs the strategy gives
// it and records what the guidance needs in a flat per-trial buffer:
//
//   FuzzMap      the ids of the program's blocks, edges, gates (sea.assume,
//                sea.unreachable), comparisons and input sites, computed
//                from the program, so an executor that reads the same
//                program gets the same ids;
//   FuzzTrace    the per-trial buffer: edges taken, assumes passed,
//                comparison buckets, branch distances, the path hash;
//   FuzzInputs   where the executor reads the trial's input values;
//   FuzzExecutor the interface an executor implements; the interpreter is
//                one executor, an external compiled executor another.
//
// No API stability promise (docs/guide/extending.md: pin a commit).
//
//===----------------------------------------------------------------------===//

#ifndef SEA_INTERP_FUZZTRACE_H
#define SEA_INTERP_FUZZTRACE_H

#include "sea/Interp/Fuzz.h"
#include "sea/Interp/Interpreter.h"

#include "llvm/ADT/APInt.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/StringRef.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace sea {

//===----------------------------------------------------------------------===//
// The program map
//===----------------------------------------------------------------------===//

/// The ids of one program, computed from its IR alone (FuzzMap::of): the
/// same program text gives the same map in every process. Ids are
/// positions in lists built in a fixed order; nothing is stamped on the
/// program, and existing sea.block_ids attributes are not read.
struct FuzzMap {
  /// A CFG block: a block of the program body or of a sea.loop body
  /// region, nested ones included. Ids: the order of sea-stamp-block-ids
  /// (cfgBlocks in lib/Transforms/StampBlockIds.cpp): a block, then the
  /// blocks of the sea.loop that ends it (recursively), then the next
  /// block of its region. That is the block order of the program after
  /// sea-inline-loops, and for a program without sea.loop the position in
  /// the program body (the ids of today's coverage files and serve
  /// responses).
  struct Block {
    mlir::Block *block = nullptr;
    /// The sea.loop whose body region holds it; null for a body block.
    mlir::Operation *loop = nullptr;
  };

  /// A control transfer between blocks. Id 0 is the entry of the run
  /// (from = -1, to = 0); then, per block in id order, the transfers of
  /// its terminator in successor order, each (from, to) pair once:
  /// sea.br and sea.cond_br to their successors, sea.loop to its head,
  /// sea.loop.next to its loop's head, sea.loop.exit to the exit block it
  /// names.
  struct Edge {
    int64_t from = -1;
    unsigned to = 0;
  };

  /// An op that can block a run: sea.assume or sea.unreachable, in
  /// blockingOpsOf order (the ids of --fuzz-sites, --fuzz-serve and the
  /// coverage file).
  struct Gate {
    mlir::Operation *op = nullptr;
    bool assume = false;
    /// An axiom instance of sea-lower-lemmas: a false condition ends the
    /// run as RunStatus::LemmaViolated, not AssumeBlocked.
    bool axiom = false;
    /// isAssumeBeforeAssertFalse.
    bool beforeAssertFalse = false;
    /// The comparison the condition is, through sea.xor with true
    /// (negated: an odd number of them); none for other conditions and
    /// for sea.unreachable.
    std::optional<unsigned> cmp;
    bool negated = false;
  };

  /// A sea.icmp or sea.addr.cmp of the program, in the program's walk
  /// order (the ids of FuzzReport::cmps), those of regions that are no CFG
  /// blocks included (sea.box.all / sea.box.set bodies, sea.loop inv and
  /// post regions): listed, never evaluated by a trial.
  struct Cmp {
    mlir::Operation *op = nullptr;
    ICmpPredicate pred = ICmpPredicate::eq;
    /// The operands' width in bits.
    unsigned width = 0;
    /// Assume: the condition of a gate (the executor records its flip
    /// distance, FuzzTrace::distance); Branch: of a sea.cond_br; Value.
    CmpRole role = CmpRole::Value;
  };

  /// An input site (inputSitesOf order).
  struct Site {
    InputSite site;
    /// The context of an unrolled copy (`ctx [3, 0]` on the op), else
    /// empty.
    std::vector<int64_t> staticCtx;
    /// The site is in a CFG cycle of a reducible program or in a sea.loop
    /// body: its context is the run's iteration indices
    /// (docs/design/FuzzGuidance.md, "Contexts"), which the executor
    /// tracks.
    bool dynamicCtx = false;
  };

  std::vector<Block> blocks;
  std::vector<Edge> edges;
  std::vector<Gate> gates;
  std::vector<Cmp> cmps;
  std::vector<Site> sites;

  /// The map of `program`. CFG blocks: the program body and sea.loop body
  /// regions; the other regions a program may hold (sea.box.all and
  /// sea.box.set bodies, sea.loop inv and post regions) are single blocks
  /// that end in sea.yield, never entered as blocks, and are skipped.
  /// Postcondition, checked: every successor of a listed block's
  /// terminator and every block of a region a listed op holds is listed or
  /// skipped. A failure is a bug of the map (an op it does not know yet),
  /// error kind fuzz-map.postcondition, not an input error: every program
  /// the fuzzer runs today has a map.
  static mlir::FailureOr<FuzzMap> of(ProgramOp program, std::string &error);

  /// Lookups (flat indices in the implementation; none: not in the map).
  std::optional<unsigned> blockId(mlir::Block *block) const;
  std::optional<unsigned> edgeId(int64_t from, unsigned to) const;
  std::optional<unsigned> gateId(mlir::Operation *op) const;
  std::optional<unsigned> cmpId(mlir::Operation *op) const;
};

//===----------------------------------------------------------------------===//
// The per-trial buffer
//===----------------------------------------------------------------------===//

/// One step of the path hash: the hash of the blocks entered, in order,
/// whatever ended the run (FuzzReport::paths). Start value
/// kFuzzPathStart.
constexpr uint64_t kFuzzPathStart = 0xcbf29ce484222325ULL;
inline uint64_t fuzzPathStep(uint64_t hash, unsigned toBlock) {
  hash = (hash ^ (uint64_t(toBlock) + 1)) * 0x100000001b3ULL;
  return hash ^ (hash >> 29);
}

/// The distance bucket (kCmpBucketNames) of operands `a`, `b` of a
/// comparison with predicate `p`: d = a - b exact, signed for a signed
/// predicate. The executor calls it per evaluation (FuzzTrace::compare).
unsigned fuzzCmpBucket(ICmpPredicate p, const llvm::APInt &a,
                       const llvm::APInt &b);
/// The same on operands of at most 64 bits, zero-extended in `a`, `b`.
unsigned fuzzCmpBucket64(ICmpPredicate p, uint64_t a, uint64_t b,
                         unsigned width);

/// How far one operand must move for the outcome of `p` on (a, b) to
/// change, `holds` being that outcome (FuzzGateStats::bestDistance, at
/// most 2^64 - 1): the branch distance of the predicate that does not
/// hold. The branch distance of a blocking gate is the flip distance of
/// its comparison's last evaluation, whatever the gate's negation.
uint64_t fuzzFlipDistance(ICmpPredicate p, const llvm::APInt &a,
                          const llvm::APInt &b, bool holds);
uint64_t fuzzFlipDistance64(ICmpPredicate p, uint64_t a, uint64_t b,
                            unsigned width, bool holds);

/// What one trial did, as the guidance reads it. The executor writes it
/// through the recorders below while it runs; the guidance reads it after
/// the run. The arrays are sized once by allocate() and never reallocate,
/// so a compiled executor may embed their addresses. Each recorder is a
/// test and at most a few stores; reset() and the guidance cost the number
/// of entries the trial touched, not the size of the program.
class FuzzTrace {
public:
  /// Sizes the arrays for `map`; `cmps`: comparison coverage is on
  /// (FuzzOptions::cmpCoverage). Leaves the trace reset.
  void allocate(const FuzzMap &map, bool cmps);
  /// Clears what the last trial touched.
  void reset();

  /// The run took edge `edge` (FuzzMap::edgeId; the first call of a
  /// trial is the entry edge 0). Called before the first op of the target
  /// block executes.
  void enter(unsigned edge) {
    pathHash = fuzzPathStep(pathHash, edgeTo[edge]);
    if (!edgeSeen[edge]) {
      edgeSeen[edge] = 1;
      edgeOrder[edgesTouched++] = edge;
    }
  }
  /// The sea.assume `gate` held (an axiom instance included). Not called
  /// for a false one: that ends the run (FuzzTrialEnd).
  void passAssume(unsigned gate) {
    if (!gateSeen[gate]) {
      gateSeen[gate] = 1;
      gateOrder[gatesTouched++] = gate;
    }
  }
  /// Comparison `cmp` is evaluated with its operands in bucket `bucket`
  /// (fuzzCmpBucket). Called once per evaluation, before its result is
  /// defined; nothing when comparison coverage is off.
  void compare(unsigned cmp, unsigned bucket) {
    if (!cmpsOn)
      return;
    unsigned slot = cmp * kCmpBuckets + bucket;
    if (cmpCount[slot]++ == 0)
      cmpOrder[cmpsTouched++] = slot;
  }
  /// The flip distance (fuzzFlipDistance) of an evaluation of comparison
  /// `cmp` whose role is Assume, called after its result is defined; the
  /// last call of a trial wins. Nothing when comparison coverage is off.
  void distance(unsigned cmp, uint64_t flip) {
    if (!cmpsOn)
      return;
    flipDistance[cmp] = flip;
    if (!flipSeen[cmp]) {
      flipSeen[cmp] = 1;
      flipOrder[flipsTouched++] = cmp;
    }
  }

  // The buffer. Per edge, gate and comparison of the map; the *Order
  // arrays list what the trial touched first, in the order touched, so
  // the first entries of a block and the first passes of an assume keep
  // their order (FuzzServer reports them in that order).
  std::vector<uint32_t> edgeTo; // FuzzMap::Edge::to, copied by allocate
  std::vector<uint8_t> edgeSeen;
  std::vector<uint32_t> edgeOrder;
  uint32_t edgesTouched = 0;
  std::vector<uint8_t> gateSeen;
  std::vector<uint32_t> gateOrder;
  uint32_t gatesTouched = 0;
  bool cmpsOn = false;
  /// kCmpBuckets slots per comparison: the evaluations in the trial.
  std::vector<uint64_t> cmpCount;
  std::vector<uint32_t> cmpOrder;
  uint32_t cmpsTouched = 0;
  std::vector<uint64_t> flipDistance;
  std::vector<uint8_t> flipSeen;
  std::vector<uint32_t> flipOrder;
  uint32_t flipsTouched = 0;
  uint64_t pathHash = kFuzzPathStart;
};

/// How a trial ended.
struct FuzzTrialEnd {
  /// Halted, AssertFailed, AssumeBlocked, StepLimit, Error; LemmaViolated
  /// only from an executor that implements axiom instances
  /// (FuzzMap::Gate::axiom), sea.apply or trigger axioms (an ensures that
  /// is 0; a requires that is 0 is AssertFailed at the applying op).
  /// MemoryError never (deferred memory errors are interpreter-only).
  RunStatus status = RunStatus::Error;
  /// The op the run stopped at: the failing assert, the blocking gate's
  /// op, the op of the step limit, the op of an error. Required for Error
  /// (errors are grouped by it and the first of each group is replayed).
  mlir::Operation *at = nullptr;
  /// AssumeBlocked: the gate id.
  std::optional<unsigned> gate;
  /// Steps by the interpreter's rule (docs/design/FuzzGuidance.md,
  /// "Steps"), exact: a step limit stops the run at the same op, with
  /// steps = maxSteps + 1.
  uint64_t steps = 0;
  /// Error: why.
  std::string message;
  // No field marks a trial as a reference run: fuzzWith replays the trials
  // of every executor it is given (docs/design/FuzzGuidance.md,
  // "Replays"). Only the library-private path of sea::fuzz knows its
  // trials are interpreter runs.
};

//===----------------------------------------------------------------------===//
// Inputs
//===----------------------------------------------------------------------===//

/// The input values of one trial, made by the strategy. The executor asks
/// for each value when the run reads it, in execution order; a key has one
/// value per trial (the first answer; asking again returns it). A key the
/// trial has no value for gets a fresh one from the strategy's random
/// stream at that moment, so the order of first reads is part of what
/// makes a seeded run reproducible. The values read are the trial's input:
/// written one per line, a corpus file that sea-run --input-file replays.
/// The bounded math ops (`ulp`) and the origins of the values are the
/// interpreter wrapper's business (library-internal); an external
/// executor refuses programs with bounded math ops.
class FuzzInputs {
public:
  FuzzInputs(const FuzzInputs &) = delete;
  FuzzInputs &operator=(const FuzzInputs &) = delete;
  ~FuzzInputs();

  /// The value of value site `site` (sea.nondet, sea.struct.nondet: the
  /// bits) in context `ctx`, of `width` bits. Fails (the run ends with
  /// status Error at the site op) on a seed value that does not fit, or in
  /// a replay on a key the executor did not read.
  mlir::FailureOr<llvm::APInt> value(uint64_t site, SiteCtx ctx, unsigned width,
                                     std::string &error);
  /// The value of a cell of the memory made at memory site `site` in
  /// context `ctx`: `object` empty and `addr` the address for a placed
  /// memory; the object's name (ObjectInfo::name, as the interpreter names
  /// it) and the offset for an abstract one.
  mlir::FailureOr<llvm::APInt> cell(uint64_t site, SiteCtx ctx,
                                    llvm::StringRef object,
                                    const llvm::APInt &addr, unsigned cellWidth,
                                    std::string &error);
  /// The value of the sea.uf function `fn` (ufNameOf) at `args`: one row
  /// per function and argument tuple.
  mlir::FailureOr<llvm::APInt> fnValue(llvm::StringRef fn,
                                       llvm::ArrayRef<llvm::APInt> args,
                                       unsigned width, std::string &error);

private:
  FuzzInputs();
  class Impl;
  std::unique_ptr<Impl> impl;
  friend class FuzzStrategyRunner;
};

//===----------------------------------------------------------------------===//
// Executors
//===----------------------------------------------------------------------===//

/// The run semantics options every trial uses (FuzzOptions). An executor
/// that does not implement a setting refuses it in prepare(). Deferred
/// memory errors are not here: fuzzWith refuses them with any executor but
/// the interpreter.
struct FuzzSemantics {
  uint64_t maxSteps = 1'000'000;
  bool addr0IsNull = true;
  bool memhavocNullNoop = true;
};

/// Runs trials of one program. The contract (docs/design/FuzzGuidance.md,
/// "The executor contract"): on every program prepare() accepts, a run
/// computes what sea-run computes on the same inputs (sea semantics, total
/// ops, bit-vector results), counts steps by the interpreter's rule, reads
/// its inputs from FuzzInputs in execution order, records the events of
/// FuzzTrace, and uses no randomness of its own. fuzzWith replays
/// trials of every executor in the interpreter; a disagreement is an error
/// of the executor (fuzz.executor-mismatch), never a finding.
class FuzzExecutor {
public:
  virtual ~FuzzExecutor();
  /// A short name for the report (`executor=`).
  virtual llvm::StringRef name() const = 0;
  /// Readies the executor for `program` (the program it runs: the one the
  /// driver wrote out and the replays read), whose ids are `map`. Fails
  /// (with `error`) on a program or setting it does not implement: an op
  /// outside its fragment, sites with dynamic contexts it does not track,
  /// memory sites, bounded math ops, sea.apply or trigger axioms (unless
  /// it implements their exact rule), a semantics option.
  virtual mlir::LogicalResult prepare(ProgramOp program, const FuzzMap &map,
                                      const FuzzSemantics &semantics,
                                      std::string &error) = 0;
  /// Runs one trial. `trace` is reset; the executor only records into it.
  virtual FuzzTrialEnd run(FuzzInputs &inputs, FuzzTrace &trace) = 0;
};

} // namespace sea

#endif // SEA_INTERP_FUZZTRACE_H
