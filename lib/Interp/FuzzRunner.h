// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- FuzzRunner.h - the library-private path of the fuzzer ----*- C++ -*-===//
//
// Library-private (not installed; docs/design/FuzzGuidance.md, sections 8
// and 11): the interpreter as a fuzz executor, and (test-only) the
// strategies run on an executor without replays. sea::fuzz (sea-run --fuzz)
// runs the strategies on the interpreter this way: its trials are interpreter
// runs, so nothing is replayed and the report keeps each trial's full
// RunResult. No public interface marks a trial as a reference run; an
// external executor reaches the strategies only through fuzzWith
// (FuzzExecutor.h), which replays.
//
//===----------------------------------------------------------------------===//

#ifndef SEA_LIB_INTERP_FUZZRUNNER_H
#define SEA_LIB_INTERP_FUZZRUNNER_H

#include "sea/Interp/FuzzExecutor.h"

namespace sea {

/// The interpreter as a fuzz executor: the trials of sea::fuzz and the
/// replays of fuzzWith. It runs every program the interpreter runs, so
/// prepare() refuses nothing but another program than its own.
class FuzzInterpreter final : public FuzzExecutor {
public:
  /// `deferMemoryErrors`: RunOptions::deferMemoryErrors in every run (an
  /// interpreter-only option, FuzzSemantics has none).
  FuzzInterpreter(ProgramOp program, bool deferMemoryErrors);

  llvm::StringRef name() const override { return "interpreter"; }
  mlir::LogicalResult prepare(ProgramOp program, const FuzzMap &map,
                              const FuzzSemantics &semantics,
                              std::string &error) override;
  FuzzTrialEnd run(FuzzInputs &inputs, FuzzTrace &trace) override;

  /// One run on `source`, recorded into `trace` (reset first): the full
  /// result.
  RunResult runOn(NondetSource &source, FuzzTrace &trace) {
    trace.reset();
    runOptions.fuzzTrace = &trace;
    return interpret(program, source, runOptions);
  }

  /// The end of run `r` as an executor reports it: the blocking gate's id
  /// looked up in `map` (fuzz-map.postcondition if it lacks it).
  static FuzzTrialEnd endOf(const RunResult &r, const FuzzMap &map);

  /// The options of every run (prepare() sets the semantics; sea::fuzz
  /// adds its reach-target monitor, onOp).
  RunOptions runOptions;

private:
  ProgramOp program;
};

#ifdef SEA_FUZZ_UNREPLAYED
/// The strategies of fuzzWith on `executor`, with no replay: its trials are
/// taken as they are, and the report's ledger is empty. For the ceiling
/// measurement of the strategy (a null executor), never for a finding.
/// Refuses what fuzzWith refuses. Test-only: defined when Fuzz.cpp is
/// compiled with SEA_FUZZ_UNREPLAYED, which only sea-fuzz-executor-test
/// does (unittests/FuzzExecutor); no symbol of the library runs an
/// executor's trials without replays.
mlir::FailureOr<FuzzReport>
fuzzUnreplayed(ProgramOp program, FuzzExecutor &executor,
               llvm::ArrayRef<CorpusEntryText> seeds,
               const FuzzOptions &options, std::string &error);
#endif

} // namespace sea

#endif // SEA_LIB_INTERP_FUZZRUNNER_H
