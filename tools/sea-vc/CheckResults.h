// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- CheckResults.h - what the self-checks of runs found ------*- C++ -*-===//
//
// --seam-check, --narrow-check and --eq-audit check the encoding of one run.
// A run returns what they found with its outcome (RunMode.h, RunOutcome), and
// the driver sums the results that count for the verdict, the messages and
// the exit status:
//
//   result                                run that ends  run that is retried
//   invalid (a rewriting or a narrowing
//     that is wrong)                      counts         counts
//   fill expansion not proved             counts         dropped
//   premise-false firing                  counts         dropped
//   narrowed index not proven             counts         dropped
//   report of --seam-check and
//     --narrow-check                      printed        printed iff invalid
//   report of --eq-audit                  printed        dropped
//
// A run that ends gives the answer (of the program or of a part of a split),
// so whatever its checks left open is open in the answer; the parts add up. A
// run that is retried answers nothing: the next run encodes the program anew
// and makes the same checks of its own encoding, so what was open in the old
// one says nothing about the answer. An invalid result is a counterexample to
// a rule or to a narrowing, a bug of the tool in whichever run it shows.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_CHECKRESULTS_H
#define SEA_VC_TOOL_CHECKRESULTS_H

#include "llvm/ADT/StringRef.h"
#include "llvm/ADT/Twine.h"

#include <cstdint>
#include <string>

namespace sea::vcrun {

struct CheckResults {
  /// Rule firings and narrowed indices with a counterexample.
  uint64_t invalid = 0;
  /// Fill expansions within the check cap that were not proved
  /// (seam-check-failed): a failure, but without a counterexample.
  uint64_t fillUnproved = 0;
  /// Rule firings whose premise is false on every execution.
  uint64_t premiseFalse = 0;
  /// --narrow-check: narrowed indices unknown or unexpressible.
  uint64_t narrowUnproven = 0;
  /// The lines of --seam-check and --narrow-check; of --eq-audit.
  std::string report, audit;

  /// Exit status 5: the encoding is not to be trusted.
  bool failed() const { return invalid || fillUnproved || premiseFalse; }
  /// No sat or unsat may be given: exit status 5 or 7.
  bool forbidVerdict() const { return failed() || narrowUnproven; }

  /// Adds the results of a run that ended.
  void add(const CheckResults &run) {
    invalid += run.invalid;
    fillUnproved += run.fillUnproved;
    premiseFalse += run.premiseFalse;
    narrowUnproven += run.narrowUnproven;
    report += run.report;
    audit += run.audit;
  }

  /// Adds what counts of a run that is retried because of \p why. Its report
  /// is the evidence of an invalid result; the lines around it say that it is
  /// not the answer's.
  void addRetried(const CheckResults &run, llvm::StringRef why) {
    if (!run.invalid)
      return;
    invalid += run.invalid;
    report += ("check-retried-run: begin (" + why + ")\n").str();
    report += run.report;
    report += "check-retried-run: end\n";
  }
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_CHECKRESULTS_H
