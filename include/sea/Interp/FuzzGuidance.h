// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- FuzzGuidance.h - fuzz guidance and strategies ------------*- C++ -*-===//
//
// DESIGN SKETCH (docs/design/FuzzGuidance.md): declarations only, not
// implemented or used yet.
//
// FuzzGuidance reads one trial's FuzzTrace (FuzzTrace.h) after the run,
// keeps the coverage across trials, and returns what the trial reached
// first, its frontier and the branch distance at the gate that blocked
// it; it holds the corpus keep rule (FuzzKeep) and the cost of the MCMC
// chain. fuzzWith runs the strategies of sea-run --fuzz (the corpus loop
// and the MCMC chain) against any FuzzExecutor; sea-run --fuzz becomes
// fuzzWith with the interpreter's executor.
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

/// What one trial reached first and where it stopped (FuzzGuidance::absorb).
struct FuzzTrialFeedback {
  /// Block, edge and gate ids no earlier trial reached, in the order this
  /// trial first reached them (a block: by its first incoming edge).
  std::vector<unsigned> newBlocks, newEdges, newAssumes;
  /// Comparison buckets no earlier trial covered.
  unsigned newCmpBuckets = 0;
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
};

/// The guidance settings (a part of FuzzOptions).
struct FuzzGuidanceOptions {
  bool cmpCoverage = false;
  unsigned keep = kKeepBlocks;
};

/// The coverage of all trials so far, the keep rule and the MCMC cost.
/// Not thread-safe; one per fuzzing loop. Deterministic: it draws no
/// random numbers.
class FuzzGuidance {
public:
  FuzzGuidance(const FuzzMap &map, FuzzGuidanceOptions options);
  ~FuzzGuidance();

  /// Reads `trace` and `end` of one trial, updates the totals and returns
  /// what the trial reached first. Costs the entries the trial touched.
  FuzzTrialFeedback absorb(const FuzzTrace &trace, const FuzzTrialEnd &end);

  /// The trial of `feedback` joined the corpus (or was kept and dropped
  /// for a full corpus): the frontier rule compares later trials with it.
  void kept(const FuzzTrialFeedback &feedback);

  /// The bit-length term of the cost: 0 for a trial no gate blocked,
  /// kMcmcUnknownDistance for a gate without a distance, else the bit
  /// length of the distance.
  static int64_t distanceTerm(const FuzzTrialFeedback &feedback);
  /// kMcmcLevelWeight * (deepest - frontier) + distanceTerm, against the
  /// deepest frontier so far.
  int64_t mcmcCost(const FuzzTrialFeedback &feedback) const;

  /// The coverage fields of `report` (blocks, edges, assumes, paths,
  /// gates, cmps, frontier), as sea-run --fuzz prints them today.
  void fillReport(FuzzReport &report) const;

private:
  class Impl;
  std::unique_ptr<Impl> impl;
};

/// The interpreter as an executor: the reference. Its trials are the
/// interpreter's runs (FuzzTrialEnd::reference set), so fuzzWith replays
/// none of them.
class InterpreterExecutor : public FuzzExecutor {
public:
  InterpreterExecutor();
  ~InterpreterExecutor() override;
  llvm::StringRef name() const override { return "interpreter"; }
  mlir::LogicalResult prepare(ProgramOp program, const FuzzMap &map,
                              const FuzzSemantics &semantics,
                              std::string &error) override;
  FuzzTrialEnd run(FuzzInputs &inputs, FuzzTrace &trace) override;

private:
  class Impl;
  std::unique_ptr<Impl> impl;
};

/// sea-run --fuzz on `executor`: the seeds, then the corpus loop or the
/// MCMC chain (FuzzOptions::strategy), with the strategy's one seeded
/// random stream. With an executor other than InterpreterExecutor, every
/// trial that fails (assert-failed, memory-error, lemma-violated), the
/// first trial of each error group and every kept trial is run again in
/// the interpreter on the inputs it read; the report's failures come from
/// those runs. A replay that disagrees with the executor (status, gate,
/// or for a kept trial the trace) stops the fuzzer with error
/// fuzz.executor-mismatch, naming the trial and both answers, and writes
/// the input to FuzzOptions::outDir. Refuses (with `error`) options the
/// executor cannot serve: reach targets with an executor other than the
/// interpreter, and what its prepare() refuses.
mlir::FailureOr<FuzzReport> fuzzWith(ProgramOp program, FuzzExecutor &executor,
                                     llvm::ArrayRef<CorpusEntryText> seeds,
                                     const FuzzOptions &options,
                                     std::string &error);

} // namespace sea

#endif // SEA_INTERP_FUZZGUIDANCE_H
