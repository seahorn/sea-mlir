// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- CheckResultsTest.cpp - the self-checks of sea-vc's runs ------------===//
//
// tools/sea-vc/CheckResults.h:
//  merge     over every kind of result: all of a run that ends counts, of a
//            retried run only an invalid one, with its report marked; the
//            parts of a split add up
// Prints `failures: N`.
//
//===----------------------------------------------------------------------===//

#include "RunMode.h"

#include "llvm/Support/raw_ostream.h"

#include <string>

using namespace sea::vcrun;

static unsigned failures = 0;

static void expect(bool ok, const llvm::Twine &what) {
  if (!ok) {
    llvm::errs() << "FAIL: " << what << "\n";
    ++failures;
  }
}

static void section(const char *name, unsigned before) {
  llvm::outs() << name << ": " << (failures == before ? "ok" : "FAIL") << "\n";
}

/// A run's results with the kinds of \p set: 1 invalid, 2 a fill, 4
/// premise-false, 8 narrowing not proven; the counts tell the kinds apart.
static CheckResults results(unsigned set, const std::string &name) {
  CheckResults r;
  r.invalid = set & 1 ? 1 : 0;
  r.fillUnproved = set & 2 ? 10 : 0;
  r.premiseFalse = set & 4 ? 100 : 0;
  r.narrowUnproven = set & 8 ? 1000 : 0;
  r.report = "report " + name + "\n";
  r.audit = "audit " + name + "\n";
  return r;
}

static uint64_t counts(const CheckResults &r) {
  return r.invalid + r.fillUnproved + r.premiseFalse + r.narrowUnproven;
}

static void testMerge() {
  const unsigned before = failures;
  // the exit status 5 and the verdict, stated from the kinds
  for (unsigned set = 0; set < 16; ++set) {
    const CheckResults r = results(set, "r");
    expect(r.failed() == ((set & 7) != 0), "status 5: " + llvm::Twine(set));
    expect(r.forbidVerdict() == (set != 0), "a verdict: " + llvm::Twine(set));
  }
  for (unsigned retried = 0; retried < 16; ++retried)
    for (unsigned answering = 0; answering < 16; ++answering) {
      const std::string at = "retried=" + std::to_string(retried) +
                             " answering=" + std::to_string(answering);
      const CheckResults old = results(retried, "old");
      const CheckResults last = results(answering, "last");
      CheckResults total;
      total.addRetried(old, "a reason");
      total.add(last);
      const bool invalid = retried & 1;
      expect(counts(total) == counts(last) + (invalid ? 1 : 0),
             "what counts: " + at);
      expect(total.audit == last.audit, "the audit: " + at);
      expect(total.report ==
                 (invalid ? "check-retried-run: begin (a reason)\nreport old\n"
                            "check-retried-run: end\n"
                          : "") +
                     last.report,
             "the report: " + at);
      // no verdict that the answering run or an invalid result forbids
      expect(total.forbidVerdict() == (answering != 0 || invalid),
             "the verdict: " + at);

      // the same two runs as the parts of a split: nothing is lost
      CheckResults parts;
      parts.add(old);
      parts.add(last);
      expect(counts(parts) == counts(old) + counts(last),
             "the parts add up: " + at);
      expect(parts.report == "report old\nreport last\n" &&
                 parts.audit == "audit old\naudit last\n",
             "the parts' reports: " + at);
    }
  // a run returns its results with its outcome, whatever that is
  RunOutcome outcome = RunOutcome::retry(RetryReason::SatUnderPtrInt);
  expect(!outcome.checks.forbidVerdict(), "a new outcome has results");
  outcome.checks = results(1, "r");
  const RunOutcome copy = outcome;
  expect(copy.checks.invalid == 1 && copy.retryReason(), "the outcome's");
  section("merge", before);
}

int main() {
  testMerge();
  llvm::outs() << "failures: " << failures << "\n";
  return failures != 0;
}
