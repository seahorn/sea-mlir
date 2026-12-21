// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- FuzzGuidance.h - the coverage of fuzz trials -------------*- C++ -*-===//
//
// The guidance of the fuzz guidance library (docs/design/FuzzGuidance.md,
// section 7): it reads one trial's FuzzTrace after the run, keeps the
// coverage across trials, returns what the trial reached first, its
// frontier and the branch distance at the gate that blocked it, and holds
// the keep rule (FuzzKeep) and the MCMC cost. The strategies of sea-run
// --fuzz and --fuzz-serve use it. It is not documented or tested as an
// entry point of its own (the design's section 1).
//
// No API stability promise (docs/guide/extending.md: pin a commit).
//
//===----------------------------------------------------------------------===//

#ifndef SEA_INTERP_FUZZGUIDANCE_H
#define SEA_INTERP_FUZZGUIDANCE_H

#include "sea/Interp/Fuzz.h"
#include "sea/Interp/FuzzMap.h"
#include "sea/Interp/FuzzTrace.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace sea {

/// What one trial reached first and where it stopped.
struct FuzzTrialFeedback {
  /// Block, edge and gate ids no earlier trial reached, in the order this
  /// trial first reached them (a block: by its first incoming edge).
  std::vector<unsigned> newBlocks, newEdges, newAssumes;
  /// Comparison buckets no earlier trial covered.
  unsigned newCmpBuckets = 0;
  /// The trial passed more assumes than any earlier one.
  bool newDeepest = false;
  /// The path hash was not seen before (and the path cap not reached).
  bool newPath = false;
  /// Distinct sea.assume ops the trial passed (the approach level).
  unsigned frontier = 0;
  /// AssumeBlocked: the gate, and with comparison coverage its branch
  /// distance (none: the gate's condition is not a comparison, or the
  /// comparison was not evaluated in this trial).
  std::optional<unsigned> gate;
  std::optional<uint64_t> distance;
  /// The keep reasons (FuzzKeep bits) the trial has, of those asked for.
  unsigned keep = 0;

  /// A first hit of any kind (block, edge, assume, comparison bucket,
  /// deepest frontier), whatever the keep mask.
  bool anyFirstHit() const {
    return !newBlocks.empty() || !newEdges.empty() || !newAssumes.empty() ||
           newCmpBuckets || newDeepest;
  }
};

/// The guidance settings (a part of FuzzOptions).
struct FuzzGuidanceOptions {
  bool cmpCoverage = false;
  unsigned keep = kKeepBlocks;
};

/// The coverage of all trials so far, the keep rule and the MCMC cost.
/// Not thread-safe; one per fuzzing loop. Draws no random numbers.
class FuzzGuidance {
public:
  /// `map` must outlive the guidance.
  FuzzGuidance(const FuzzMap &map, FuzzGuidanceOptions options);
  ~FuzzGuidance();
  FuzzGuidance(const FuzzGuidance &) = delete;
  FuzzGuidance &operator=(const FuzzGuidance &) = delete;

  /// Reads `trace` and `end` of one trial, updates the totals and returns
  /// what the trial reached first. Costs the entries the trial touched.
  /// The trials are numbered by their absorb (FuzzReport::frontierTrial).
  /// First checks their shape (FuzzTrace.h, "The contract"): the trace is
  /// one of this guidance's map and comparison setting; it entered the
  /// entry edge first (or no block, for an Error end); it passed only
  /// sea.assume gates and has flip distances only of assume conditions;
  /// `end.gate` is set exactly for AssumeBlocked, a gate of the map and no
  /// axiom instance. A trace that breaks it is refused with `error`
  /// `fuzz.trace-invalid: <what>`, and nothing changes: the caller stops
  /// (the trial was not read). The interpreter's traces never break it.
  mlir::FailureOr<FuzzTrialFeedback>
  absorb(const FuzzTrace &trace, const FuzzTrialEnd &end, std::string &error);

  /// The trial of `feedback` was kept (joined the corpus, or was dropped
  /// for a full corpus): the frontier rule compares later trials with it.
  void kept(const FuzzTrialFeedback &feedback);

  /// The distance term of the MCMC cost (kMcmcLevelWeight): 0 for a trial
  /// no gate blocked, kMcmcUnknownDistance for a gate without a distance,
  /// else the bit length of the distance.
  static int64_t mcmcDistance(const FuzzTrialFeedback &feedback);
  /// kMcmcLevelWeight * (deepest - frontier) + distance, against the
  /// deepest frontier so far: the cost of a state with that frontier and
  /// distance term (mcmcDistance).
  int64_t mcmcCost(unsigned frontier, int64_t distance) const;

  /// The coverage fields of `report`, as sea-run --fuzz prints them:
  /// blocks, edges, assumes (hit, totals, the covered ids), paths (count,
  /// cap, hashes), gates (all but the mcmc counts, which the strategy
  /// keeps), blocked, cmps and their totals, the frontier,
  /// blockedBeforeAssertFalse.
  void fillReport(FuzzReport &report) const;
  /// The coverage fields of `progress` (blocks, edges, assumes, paths,
  /// frontier, comparison buckets).
  void fillProgress(FuzzProgress &progress) const;

private:
  class Impl;
  std::unique_ptr<Impl> impl;
};

} // namespace sea

#endif // SEA_INTERP_FUZZGUIDANCE_H
