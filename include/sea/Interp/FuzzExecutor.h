// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- FuzzExecutor.h - executors and fuzzWith ------------------*- C++ -*-===//
//
// The executor interface of the fuzz guidance library and its entry point,
// fuzzWith (docs/design/FuzzGuidance.md, sections 6 and 8).
//
// An executor runs one trial of a program on the inputs the strategy gives
// it (FuzzInputs) and records what the guidance needs in a FuzzTrace; the
// interpreter is one executor, an external compiled executor another.
// fuzzWith runs the strategies of sea-run --fuzz (the corpus loop and the
// MCMC chain) against any FuzzExecutor, replaying its trials in the
// interpreter. It is the supported entry point for an external executor.
// sea-run --fuzz (sea::fuzz) runs the same strategies on the interpreter
// through a library-private path.
//
// No API stability promise (docs/guide/extending.md: pin a commit).
//
//===----------------------------------------------------------------------===//

#ifndef SEA_INTERP_FUZZEXECUTOR_H
#define SEA_INTERP_FUZZEXECUTOR_H

#include "sea/Interp/Fuzz.h"
#include "sea/Interp/FuzzGuidance.h"
#include "sea/Interp/FuzzInputs.h"
#include "sea/Interp/FuzzMap.h"
#include "sea/Interp/FuzzTrace.h"

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/StringRef.h"

#include <cstdint>
#include <string>

namespace sea {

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
/// FuzzTrace, gives the op of an Error end (FuzzTrialEnd::at), and uses no
/// randomness of its own. fuzzWith replays trials of every executor in the
/// interpreter; a disagreement is an error of the executor
/// (fuzz.executor-mismatch), never a finding. The executor decides which
/// inputs are tried and, for the trials not replayed, which of them count
/// as failing: a wrong executor can hide a finding but cannot make one (a
/// failing run it reports with another status and no first hit is not
/// replayed; the report's status counts are the executor's).
class FuzzExecutor {
public:
  virtual ~FuzzExecutor();
  /// A short name for the report (`fuzz.executor: name=`).
  virtual llvm::StringRef name() const = 0;
  /// Readies the executor for `program` (the program it runs: the one the
  /// driver wrote out and the replays read), whose ids are `map`; `map`
  /// stays valid until fuzzWith returns (the executor may keep a pointer
  /// to it for its runs). Fails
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

/// sea-run --fuzz on `executor`: the seeds, then the corpus loop or the
/// MCMC chain (FuzzOptions::strategy), with the strategy's one seeded
/// random stream. The replay rules of docs/design/FuzzGuidance.md
/// ("Replays") apply to every executor, with no switch: every trial with a
/// first hit or kept, the first failing trial and the first error of each
/// op, run again in the interpreter on exactly the values the executor
/// read (no fresh value); the keys and values read, the end (status, op,
/// gate, steps) and the trace must agree, else the fuzzer stops with error
/// `fuzz.executor-mismatch: <trial, both answers, the first difference>`
/// (with FuzzOptions::outDir, after writing the input to
/// `mismatch-<trial>.txt` there). A trace that breaks its shape stops it
/// with `fuzz.trace-invalid: <what>`, an Error end without its op too.
///
/// Refuses (`fuzz.executor-refused: <why>`), before any trial, a program
/// with seaimp ops (as sea-run does, findSeaImpOp), deferMemoryErrors and
/// reach targets (interpreter-only: sea::fuzz), and what the executor's
/// prepare() refuses; then the errors of sea::fuzz (options, seeds, output
/// files). The report's executor field names the executor and counts the
/// replays; its ledger (assumptions) counts the replayed runs only.
mlir::FailureOr<FuzzReport> fuzzWith(ProgramOp program, FuzzExecutor &executor,
                                     llvm::ArrayRef<CorpusEntryText> seeds,
                                     const FuzzOptions &options,
                                     std::string &error);

} // namespace sea

#endif // SEA_INTERP_FUZZEXECUTOR_H
