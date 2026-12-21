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

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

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

/// fuzzCmpBucket on operands of `width` bits, 1 <= width <= 64, given
/// zero-extended in `a`, `b`.
inline unsigned fuzzCmpBucket64(ICmpPredicate p, uint64_t a, uint64_t b,
                                unsigned width) {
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

/// fuzzFlipDistance on operands of `width` bits, 1 <= width <= 64, given
/// zero-extended in `a`, `b`.
inline uint64_t fuzzFlipDistance64(ICmpPredicate p, uint64_t a, uint64_t b,
                                   unsigned width, bool holds) {
  if (p == ICmpPredicate::eq || p == ICmpPredicate::ne) {
    // the predicate that does not hold is ne (distance 1) or eq (|a - b|
    // modulo 2^w, the short way round)
    if (holds == (p == ICmpPredicate::eq))
      return 1;
    uint64_t mask = width == 64 ? ~uint64_t(0) : (uint64_t(1) << width) - 1;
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
/// the run. The arrays are sized once by allocate() and never reallocate,
/// so a compiled executor may embed their addresses. Each recorder is a
/// test and at most a few stores; reset() and the guidance cost the number
/// of entries the trial touched, not the size of the program.
///
/// Events (docs/design/FuzzGuidance.md, "Order and meaning"): enter(0)
/// first, then enter(edge) before the first op of each block entered;
/// passAssume after a sea.assume held; compare once per evaluation of a
/// comparison of a CFG block (not those of bodies run as nested ops:
/// sea.call, sea.apply, box bodies) and distance after the result of one
/// whose role is Assume. A failed assume is no event: it ends the run
/// (FuzzTrialEnd). An op the step limit stopped records nothing.
class FuzzTrace {
public:
  /// Sizes the arrays for `map`, which must outlive the trace; `cmps`:
  /// comparison coverage is on (FuzzOptions::cmpCoverage), else compare()
  /// and distance() record nothing. Leaves the trace reset.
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

  /// The map allocate() sized the trace for (its ids).
  const FuzzMap *map = nullptr;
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
