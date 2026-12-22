// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- RunModeTest.cpp - the retries of sea-vc's runs ---------------------===//
//
// The transition table of tools/sea-vc/RunMode.h over every mode and every
// retry reason: a reason that can occur in a mode has a successor (and only
// then), the successor gives up exactly what the reason names, and every
// chain of retries ends. When a reason can occur is stated here from
// sea-vc.cpp's return sites, not taken from nextMode. Prints `failures: N`.
//
//===----------------------------------------------------------------------===//

#include "RunMode.h"

#include "llvm/Support/raw_ostream.h"

#include <vector>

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

static const RetryReason reasons[] = {RetryReason::OutOfObject,
                                      RetryReason::StridePromise,
                                      RetryReason::SatUnderPtrInt};

static std::vector<RunMode> allModes() {
  std::vector<RunMode> modes;
  for (bool premises : {true, false})
    for (bool stride : {true, false})
      for (CompanionMode c : {CompanionMode::Off, CompanionMode::Exact,
                              CompanionMode::Check, CompanionMode::Assume})
        for (RunKind k : {RunKind::Verdict, RunKind::SplitPick,
                          RunKind::ConsWith, RunKind::ConsWithout}) {
          RunMode m;
          m.premises = premises;
          m.stride = stride;
          m.companion = c;
          m.kind = k;
          modes.push_back(m);
        }
  return modes;
}

/// Whether a run in \p m can ask for \p why: the static out-of-object check
/// is about the premises, the reach probe about the stride rule's pairs, the
/// A-PTRINT count about --ptr-companion=assume; the pick run ends before the
/// solver and a consistency run right after its answer.
static bool canOccur(const RunMode &m, RetryReason why) {
  if (m.kind != RunKind::Verdict)
    return false;
  switch (why) {
  case RetryReason::OutOfObject:
    return m.premises;
  case RetryReason::StridePromise:
    return m.stride;
  case RetryReason::SatUnderPtrInt:
    return m.companion == CompanionMode::Assume;
  }
  return false;
}

static std::string describe(const RunMode &m, RetryReason why) {
  return "premises=" + std::to_string(m.premises) +
         " stride=" + std::to_string(m.stride) +
         " companion=" + std::to_string(int(m.companion)) +
         " kind=" + std::to_string(int(m.kind)) + ": " + text(why).str();
}

static void testTable() {
  unsigned before = failures;
  for (const RunMode &m : allModes())
    for (RetryReason why : reasons) {
      std::optional<RunMode> n = nextMode(m, why);
      const std::string at = describe(m, why);
      expect(n.has_value() == canOccur(m, why), "successor of " + at);
      if (!n)
        continue;
      expect(n->premises == (m.premises && why != RetryReason::OutOfObject),
             "premises after " + at);
      expect(n->stride == (m.stride && why != RetryReason::StridePromise),
             "stride rule after " + at);
      expect(n->companion == (why == RetryReason::SatUnderPtrInt
                                  ? CompanionMode::Exact
                                  : m.companion),
             "companion after " + at);
      expect(n->kind == m.kind, "kind after " + at);
      expect(n->fallbacks.size() == 1 && n->fallbacks.back() == why,
             "the note's reason after " + at);
      expect(!nextMode(*n, why), "the same reason twice from " + at);
    }
  section("table", before);
}

/// Every chain of retries from \p m; the rank falls at each step.
static void walk(const RunMode &m, unsigned depth) {
  if (depth > std::size(reasons)) {
    expect(false, "a chain of retries does not end");
    return;
  }
  for (RetryReason why : reasons)
    if (std::optional<RunMode> n = nextMode(m, why)) {
      expect(n->fallbacksLeft() + 1 == m.fallbacksLeft(),
             "the rank after " + describe(m, why));
      walk(*n, depth + 1);
    }
  // at rank 0 nothing can ask for a retry any more
  if (m.fallbacksLeft() == 0)
    for (RetryReason why : reasons)
      expect(!canOccur(m, why), "a retry at rank 0: " + describe(m, why));
}

static void testTermination() {
  unsigned before = failures;
  for (const RunMode &m : allModes())
    walk(m, 0);
  section("termination", before);
}

/// The note names every fallback, in order; a consistency run has the mode
/// it checks.
static void testChain() {
  unsigned before = failures;
  RunMode m;
  m.stride = true;
  m.companion = CompanionMode::Assume;
  expect(m.note().empty(), "no note before a retry");
  m = *nextMode(m, RetryReason::OutOfObject);
  expect(m.note() == " (fallback: an access leaves its object)", "one note");
  m = *nextMode(m, RetryReason::SatUnderPtrInt);
  expect(m.note() ==
             " (fallback: an access leaves its object; sat under A-PTRINT)",
         "two notes");
  m = *nextMode(m, RetryReason::StridePromise);
  RunMode c = m.as(RunKind::ConsWithout);
  expect(!c.premises && !c.stride && c.companion == CompanionMode::Exact &&
             c.kind == RunKind::ConsWithout,
         "the mode of a consistency run");
  section("chain", before);
}

static void testOutcome() {
  unsigned before = failures;
  expect(RunOutcome(Answer::Sat).status() == Status::Ok, "sat");
  expect(RunOutcome(Answer::Unsat).status() == Status::Ok, "unsat");
  expect(RunOutcome(Answer::None).status() == Status::Ok, "none");
  expect(RunOutcome(Answer::Unknown).status() == Status::Unknown, "unknown");
  expect(RunOutcome(Status::Unknown).is(Answer::Unknown), "status 3");
  expect(!RunOutcome(Status::Ok).is(Answer::Sat), "status 0 is no sat");
  for (int s = 0; s <= 10; ++s)
    expect(int(RunOutcome(statusOf(s)).status()) == s,
           "status " + llvm::Twine(s));
  for (RetryReason why : reasons) {
    RunOutcome o = RunOutcome::retry(why);
    expect(o.retryReason() == why && !o.isConsistencyDue(), "a retry");
    expect(!o.is(Status::Error) && !o.is(Answer::None), "a retry is final");
  }
  expect(RunOutcome::consistencyDue().isConsistencyDue() &&
             !RunOutcome::consistencyDue().retryReason() &&
             !RunOutcome(Status::Error).retryReason(),
         "consistency due");
  section("outcome", before);
}

int main() {
  testTable();
  testTermination();
  testChain();
  testOutcome();
  llvm::outs() << "failures: " << failures << "\n";
  return failures ? 1 : 0;
}
