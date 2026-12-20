// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- FuzzGuidance.h - fuzz guidance and strategies ------------*- C++ -*-===//
//
// DESIGN SKETCH (docs/design/FuzzGuidance.md): declarations only, not
// implemented or used yet; outside include/ until the steps of the
// refactor plan that implement them (FuzzTrace.h says why).
//
// fuzzWith runs the strategies of sea-run --fuzz (the corpus loop and the
// MCMC chain) against any FuzzExecutor, replaying its trials in the
// interpreter. It is the supported entry point for an external executor.
// sea-run --fuzz (sea::fuzz) runs the same strategies on the interpreter
// through a library-private path. FuzzGuidance is the class the strategies use:
// it reads one trial's FuzzTrace after the run, keeps the coverage across
// trials, returns what the trial reached first, its frontier and the
// branch distance at the gate that blocked it, and holds the keep rule
// (FuzzKeep) and the MCMC cost. It is declared here, not documented or
// tested as an entry point of its own.
//
//===----------------------------------------------------------------------===//

#ifndef SEA_INTERP_FUZZGUIDANCE_H
#define SEA_INTERP_FUZZGUIDANCE_H

#include "sea/Interp/Fuzz.h"
#include "sea/Interp/FuzzTrace.h"

#include <cstdint>
#include <memory>
#include <optional>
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
  /// deepest frontier), whatever the keep mask: such a trial is replayed
  /// with an executor other than the interpreter.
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
  FuzzGuidance(const FuzzMap &map, FuzzGuidanceOptions options);
  ~FuzzGuidance();

  /// Reads `trace` and `end` of one trial, updates the totals and returns
  /// what the trial reached first. Costs the entries the trial touched.
  FuzzTrialFeedback absorb(const FuzzTrace &trace, const FuzzTrialEnd &end);

  /// The trial of `feedback` was kept (joined the corpus, or was dropped
  /// for a full corpus): the frontier rule compares later trials with it.
  void kept(const FuzzTrialFeedback &feedback);

  /// kMcmcLevelWeight * (deepest - frontier) + the distance term (0 for a
  /// trial no gate blocked, kMcmcUnknownDistance for a gate without a
  /// distance, else the bit length of the distance), against the deepest
  /// frontier so far.
  int64_t mcmcCost(const FuzzTrialFeedback &feedback) const;

  /// The coverage fields of `report` (blocks, edges, assumes, paths,
  /// gates, cmps, frontier), as sea-run --fuzz prints them today.
  void fillReport(FuzzReport &report) const;

private:
  class Impl;
  std::unique_ptr<Impl> impl;
};

/// sea-run --fuzz on `executor`: the seeds, then the corpus loop or the
/// MCMC chain (FuzzOptions::strategy), with the strategy's one seeded
/// random stream. The replay rules of docs/design/FuzzGuidance.md
/// ("Replays") apply to every executor, with no switch: every
/// trial with a first hit or kept, the first failing trial and the first
/// error of each op, run again in the interpreter on exactly the values
/// the executor read; a disagreement stops the fuzzer with error
/// fuzz.executor-mismatch. Refuses (with `error`), before any trial, a
/// program with seaimp ops (as sea-run does, findSeaImpOp),
/// deferMemoryErrors and reach targets (interpreter-only: sea::fuzz), and
/// what the executor's prepare() refuses. sea::fuzz (Fuzz.h) runs the same
/// strategies on the interpreter through a library-private executor whose
/// trials are interpreter runs and are not replayed; that path is in no
/// installed header.
mlir::FailureOr<FuzzReport> fuzzWith(ProgramOp program, FuzzExecutor &executor,
                                     llvm::ArrayRef<CorpusEntryText> seeds,
                                     const FuzzOptions &options,
                                     std::string &error);

} // namespace sea

#endif // SEA_INTERP_FUZZGUIDANCE_H
