// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- FuzzTrace.h - what one fuzz trial did --------------------*- C++ -*-===//
//
// The trace of the fuzz guidance library (docs/design/FuzzGuidance.md,
// section 4): a flat per-trial buffer that an executor writes while it
// runs, through the inline recorders below, and the guidance
// (FuzzGuidance.h) reads after the run; and FuzzTrialEnd, how the trial
// ended. The interpreter records into one when RunOptions::fuzzTrace is
// set (sea-run --fuzz, --fuzz-serve).
//
// No API stability promise (docs/guide/extending.md: pin a commit).
//
//===----------------------------------------------------------------------===//

#ifndef SEA_INTERP_FUZZTRACE_H
#define SEA_INTERP_FUZZTRACE_H

#include "sea/Interp/Fuzz.h"
#include "sea/Interp/FuzzMap.h"

#include "llvm/ADT/APInt.h"
#include "llvm/ADT/ArrayRef.h"

#include <cassert>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// The recorders check their ids only in builds with SEA_EXPENSIVE_CHECKS
// (sea-mlir's Debug builds; include/sea/Support/ExpensiveChecks.h), not
// with assert alone: a Release build against an LLVM with assertions keeps
// assert on, and the check per event cost about 5% of the fuzzer's speed on
// small programs.
#if defined(SEA_EXPENSIVE_CHECKS) && SEA_EXPENSIVE_CHECKS
#define SEA_FUZZ_TRACE_CHECK(cond) assert(cond)
#else
#define SEA_FUZZ_TRACE_CHECK(cond) ((void)0)
#endif

namespace sea {

/// One step of the path hash: the hash of the blocks entered, in order,
/// whatever ended the run (FuzzReport::paths). Start value kFuzzPathStart.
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

/// fuzzCmpBucket on operands of `width` bits, 1 <= width <= 64: the low
/// `width` bits of `a` and `b` are read.
inline unsigned fuzzCmpBucket64(ICmpPredicate p, uint64_t a, uint64_t b,
                                unsigned width) {
  uint64_t mask = ~uint64_t(0) >> (64 - width);
  a &= mask;
  b &= mask;
  bool sgn = p == ICmpPredicate::slt || p == ICmpPredicate::sle ||
             p == ICmpPredicate::sgt || p == ICmpPredicate::sge;
  unsigned sh = 64 - width;
  // exact in 128 bits
  __int128 x = sgn ? __int128(int64_t(a << sh) >> sh) : __int128(a);
  __int128 y = sgn ? __int128(int64_t(b << sh) >> sh) : __int128(b);
  __int128 d = x - y;
  __int128 m = d < 0 ? -d : d;
  bool neg = d < 0;
  if (m == 0)
    return 3;
  if (m == 1)
    return neg ? 2 : 4;
  if (m <= 16)
    return neg ? 1 : 5;
  return neg ? 0 : 6;
}

/// How far one operand must move for the outcome of `p` on (a, b) to
/// change, `holds` being that outcome: the branch distance of the
/// predicate that does not hold (`p` if !holds, else its inverse), as
/// FuzzGateStats::bestDistance defines it, at most 2^64 - 1. The branch
/// distance of a gate that blocked is the flip distance of its
/// comparison's last evaluation, whatever the gate's negation.
uint64_t fuzzFlipDistance(ICmpPredicate p, const llvm::APInt &a,
                          const llvm::APInt &b, bool holds);

/// fuzzFlipDistance on operands of `width` bits, 1 <= width <= 64: the
/// low `width` bits of `a` and `b` are read.
inline uint64_t fuzzFlipDistance64(ICmpPredicate p, uint64_t a, uint64_t b,
                                   unsigned width, bool holds) {
  uint64_t mask = ~uint64_t(0) >> (64 - width);
  a &= mask;
  b &= mask;
  if (p == ICmpPredicate::eq || p == ICmpPredicate::ne) {
    // the predicate that does not hold is ne (distance 1) or eq (|a - b|
    // modulo 2^w, the short way round)
    if (holds == (p == ICmpPredicate::eq))
      return 1;
    uint64_t x = (a - b) & mask, y = (b - a) & mask;
    return x < y ? x : y;
  }
  bool sgn = p == ICmpPredicate::slt || p == ICmpPredicate::sle ||
             p == ICmpPredicate::sgt || p == ICmpPredicate::sge;
  unsigned sh = 64 - width;
  __int128 x = sgn ? __int128(int64_t(a << sh) >> sh) : __int128(a);
  __int128 y = sgn ? __int128(int64_t(b << sh) >> sh) : __int128(b);
  __int128 d = x - y, r;
  switch (p) {
  case ICmpPredicate::slt:
  case ICmpPredicate::ult:
    r = holds ? -d : d + 1; // to fail: a up to b; to hold: a down to b - 1
    break;
  case ICmpPredicate::sle:
  case ICmpPredicate::ule:
    r = holds ? 1 - d : d;
    break;
  case ICmpPredicate::sgt:
  case ICmpPredicate::ugt:
    r = holds ? d : 1 - d;
    break;
  default: // sge, uge
    r = holds ? d + 1 : -d;
    break;
  }
  // r > 0 for the predicate that does not hold; clamp as APInt's
  // getLimitedValue does
  if (r < 0)
    return 0;
  return r > __int128(~uint64_t(0)) ? ~uint64_t(0) : uint64_t(r);
}

/// What one trial did, as the guidance reads it. The executor writes it
/// through the recorders below while it runs; the guidance reads it after
/// the run.
///
/// A trace is made for one program map and one setting of comparison
/// coverage, and keeps them: its buffers are sized once, by the
/// constructor, and never resize, reallocate or move (the trace is neither
/// copied nor moved). Each recorder is a test and at most a few stores;
/// reset() and the guidance cost the number of entries the trial touched,
/// not the size of the program.
///
/// Events (docs/design/FuzzGuidance.md, "Order and meaning"): enter(0)
/// first, then enter(edge) before the first op of each block entered;
/// passAssume after a sea.assume held; compare once per evaluation of a
/// comparison of a CFG block (not those of bodies run as nested ops:
/// sea.call, sea.apply, box bodies) and distance after the result of one
/// whose role is Assume. A failed assume is no event: it ends the run
/// (FuzzTrialEnd). An op the step limit stopped records nothing.
///
/// The contract:
/// - every id is one of map(): an edge, a gate, a comparison of the map,
///   and a bucket below kCmpBuckets;
/// - an id out of range is undefined behaviour: the recorders check it
///   only in builds with expensive checks (SEA_EXPENSIVE_CHECKS, sea-mlir's
///   Debug builds), so that they stay a test and a store;
/// - FuzzGuidance::absorb checks the shape of a trace before it reads it
///   (its map and setting, the entry edge, the gates passed and the one
///   that blocked, the comparisons with a flip distance) and refuses a
///   trace that breaks it (fuzz.trace-invalid);
/// - what a well-formed trace claims (that the run took these edges,
///   passed these assumes, saw these buckets) is checked by the replays of
///   an external executor's trials in the interpreter (fuzzWith, step 4 of
///   the design's plan), not here.
class FuzzTrace {
public:
  /// A trace for `map`, which must outlive it; `cmps`: comparison coverage
  /// is on (FuzzOptions::cmpCoverage), else compare() and distance()
  /// record nothing. The trace starts reset.
  FuzzTrace(const FuzzMap &map, bool cmps);
  FuzzTrace(const FuzzTrace &) = delete;
  FuzzTrace &operator=(const FuzzTrace &) = delete;

  /// Clears what the last trial touched.
  void reset();

  /// The run took edge `edge` (FuzzMap::edgeId; the first call of a
  /// trial is the entry edge 0). Called before the first op of the target
  /// block executes.
  void enter(unsigned edge) {
    SEA_FUZZ_TRACE_CHECK(edge < edgeSeen_.size() && "an edge id of the map");
    pathHash_ = fuzzPathStep(pathHash_, edgeTo_[edge]);
    if (!edgeSeen_[edge]) {
      edgeSeen_[edge] = 1;
      edgeOrder_[edgesTouched_++] = edge;
    }
  }
  /// The sea.assume `gate` held (an axiom instance included). Not called
  /// for a false one: that ends the run (FuzzTrialEnd).
  void passAssume(unsigned gate) {
    SEA_FUZZ_TRACE_CHECK(gate < gateSeen_.size() && "a gate id of the map");
    if (!gateSeen_[gate]) {
      gateSeen_[gate] = 1;
      gateOrder_[gatesTouched_++] = gate;
    }
  }
  /// Comparison `cmp` is evaluated with its operands in bucket `bucket`
  /// (fuzzCmpBucket). Called once per evaluation, before its result is
  /// defined; nothing when comparison coverage is off.
  void compare(unsigned cmp, unsigned bucket) {
    if (!cmps_)
      return;
    SEA_FUZZ_TRACE_CHECK(cmp < flipSeen_.size() && bucket < kCmpBuckets &&
                         "a comparison id of the map and a bucket");
    unsigned slot = cmp * kCmpBuckets + bucket;
    if (cmpCount_[slot]++ == 0)
      cmpOrder_[cmpsTouched_++] = slot;
  }
  /// The flip distance (fuzzFlipDistance) of an evaluation of comparison
  /// `cmp` whose role is Assume, called after its result is defined; the
  /// last call of a trial wins. Nothing when comparison coverage is off.
  void distance(unsigned cmp, uint64_t flip) {
    if (!cmps_)
      return;
    SEA_FUZZ_TRACE_CHECK(cmp < flipSeen_.size() &&
                         "a comparison id of the map");
    flipDistance_[cmp] = flip;
    if (!flipSeen_[cmp]) {
      flipSeen_[cmp] = 1;
      flipOrder_[flipsTouched_++] = cmp;
    }
  }

  /// The map the trace was made for, and whether it records comparisons.
  const FuzzMap &map() const { return *map_; }
  bool cmps() const { return cmps_; }

  /// What the trial touched, each in the order first touched: the edges
  /// taken, the assumes passed, the comparison buckets (slots cmp *
  /// kCmpBuckets + bucket) and the comparisons with a flip distance.
  llvm::ArrayRef<uint32_t> edgesTaken() const {
    return llvm::ArrayRef(edgeOrder_).take_front(edgesTouched_);
  }
  llvm::ArrayRef<uint32_t> assumesPassed() const {
    return llvm::ArrayRef(gateOrder_).take_front(gatesTouched_);
  }
  llvm::ArrayRef<uint32_t> bucketsHit() const {
    return llvm::ArrayRef(cmpOrder_).take_front(cmpsTouched_);
  }
  llvm::ArrayRef<uint32_t> flipsRecorded() const {
    return llvm::ArrayRef(flipOrder_).take_front(flipsTouched_);
  }
  /// The evaluations of the trial in bucket slot `slot` (0 when
  /// comparison coverage is off).
  uint64_t bucketCount(unsigned slot) const {
    return cmps_ ? cmpCount_[slot] : 0;
  }
  /// The flip distance of the last evaluation of comparison `cmp` in the
  /// trial; none when it recorded none (or comparison coverage is off).
  std::optional<uint64_t> flip(unsigned cmp) const {
    if (!cmps_ || !flipSeen_[cmp])
      return std::nullopt;
    return flipDistance_[cmp];
  }
  /// The hash of the blocks entered, in order (kFuzzPathStart if none).
  uint64_t pathHash() const { return pathHash_; }

private:
  const FuzzMap *map_;
  bool cmps_;
  // Per edge, gate and comparison of the map; the *Order_ arrays list what
  // the trial touched first, in the order touched.
  std::vector<uint32_t> edgeTo_; // FuzzMap::Edge::to
  std::vector<uint8_t> edgeSeen_;
  std::vector<uint32_t> edgeOrder_;
  uint32_t edgesTouched_ = 0;
  std::vector<uint8_t> gateSeen_;
  std::vector<uint32_t> gateOrder_;
  uint32_t gatesTouched_ = 0;
  /// kCmpBuckets slots per comparison: the evaluations in the trial.
  std::vector<uint64_t> cmpCount_;
  std::vector<uint32_t> cmpOrder_;
  uint32_t cmpsTouched_ = 0;
  std::vector<uint64_t> flipDistance_;
  std::vector<uint8_t> flipSeen_;
  std::vector<uint32_t> flipOrder_;
  uint32_t flipsTouched_ = 0;
  uint64_t pathHash_ = kFuzzPathStart;
};

/// How a trial ended.
struct FuzzTrialEnd {
  /// Halted, AssertFailed, AssumeBlocked, StepLimit, Error; LemmaViolated
  /// only from an executor that implements axiom instances
  /// (FuzzMap::Gate::axiom), sea.apply or trigger axioms (an ensures that
  /// is 0; a requires that is 0 is AssertFailed at the applying op).
  /// MemoryError only from the interpreter (deferred memory errors).
  RunStatus status = RunStatus::Error;
  /// The op the run stopped at: the failing assert, the blocking gate's
  /// op, the op of the step limit, the op of an error. Required for Error
  /// (errors are grouped by it).
  mlir::Operation *at = nullptr;
  /// AssumeBlocked: the gate id (FuzzMap::gates) of `at`.
  std::optional<unsigned> gate;
  /// Steps by the interpreter's rule (docs/design/FuzzGuidance.md,
  /// "Steps"), exact: a step limit stops the run at the same op, with
  /// steps = maxSteps + 1.
  uint64_t steps = 0;
  /// Error: why.
  std::string message;
  // No field marks a trial as a reference run (docs/design/
  // FuzzGuidance.md, "Replays").
};

} // namespace sea

#endif // SEA_INTERP_FUZZTRACE_H
