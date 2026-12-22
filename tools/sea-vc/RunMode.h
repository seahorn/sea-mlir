// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- RunMode.h - the runs of sea-vc: mode, outcome, status ----*- C++ -*-===//
//
// One run of sea-vc encodes the program and solves the query in a RunMode:
// the pointer premises, the stride rule and the pointer companion are on or
// off, and the run is for the verdict or for one of its side questions. It
// ends in a RunOutcome: an answer, an error with its exit status, a request
// to run again (RetryReason), or an unsat whose axiom instances are to be
// checked first. nextMode() is the whole table of the retries: the mode that
// follows a request. Every retry gives up one thing a mode relies on
// (RunMode::fallbacksLeft falls by one), so a chain of retries ends.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_RUNMODE_H
#define SEA_VC_TOOL_RUNMODE_H

#include "CheckResults.h"

#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/ADT/Twine.h"
#include "llvm/Support/ErrorHandling.h"

#include <optional>
#include <string>

namespace sea::vcrun {

/// The exit statuses of sea-vc; docs/agents/sea-vc/status.md has every
/// condition of each.
enum class Status : int {
  Ok = 0, // unsat, a confirmed sat, or a job without a verdict that is done
  Error = 1,
  ReplayMismatch = 2,
  Unknown = 3,
  PremiseBroken = 4,
  CheckFailed = 5,
  OriginalMismatch = 6,
  NarrowUnproven = 7,
  Budget = 8,
  UnrollBound = 9,
  Unconfirmed = 10,
};

/// The status of an exit code from code that returns an int (runReach); a
/// code that is no documented status is a bug and aborts.
inline Status statusOf(int code) {
  if (code < int(Status::Ok) || code > int(Status::Unconfirmed))
    llvm::report_fatal_error("sea-vc: " + llvm::Twine(code) +
                             " is not an exit status");
  return Status(code);
}

/// --ptr-companion
enum class CompanionMode { Off, Exact, Check, Assume };

/// Why a run asks to run again in a weaker mode.
enum class RetryReason {
  /// an access leaves its object on every address alternative, under
  /// --seam-out-of-object=fallback: run without the premises
  OutOfObject,
  /// --reach: the model breaks a GEP promise the stride rule relied on: run
  /// without the rule (a counterexample does not: it is an answer,
  /// docs/design/PtrIndex.md section 5)
  StridePromise,
  /// a sat under A-PTRINT: run with the exact companion (the counterexample
  /// may rest on the premise)
  SatUnderPtrInt,
};

/// The reason as the `(fallback: ...)` note of `seam.premises: off` has it.
inline llvm::StringRef text(RetryReason why) {
  switch (why) {
  case RetryReason::OutOfObject:
    return "an access leaves its object";
  case RetryReason::StridePromise:
    return "the model breaks a GEP promise";
  case RetryReason::SatUnderPtrInt:
    return "sat under A-PTRINT";
  }
  llvm_unreachable("a retry reason");
}

/// What a run is for.
enum class RunKind {
  Verdict,     // the query's answer (also a --reach run, a split part)
  SplitPick,   // the split candidates; no solver
  ConsWith,    // the consistency query of the axiom instances
  ConsWithout, // the same without the instances
};

struct RunMode {
  bool premises = true; // A-SEP, A-NULL, A-NOWRAP are assumed
  bool stride = false;  // the Ackermann stride rule
  CompanionMode companion = CompanionMode::Off;
  RunKind kind = RunKind::Verdict;
  /// the retries that led to this mode, in order
  llvm::SmallVector<RetryReason, 3> fallbacks;

  /// The same premises, stride rule and companion for another purpose.
  RunMode as(RunKind k) const {
    RunMode m = *this;
    m.kind = k;
    return m;
  }
  /// The retries this mode can still make: the rank a retry lowers.
  unsigned fallbacksLeft() const {
    if (kind != RunKind::Verdict)
      return 0;
    return unsigned(premises) + unsigned(stride) +
           unsigned(companion == CompanionMode::Assume);
  }
  /// " (fallback: <reason>[; <reason>])", or empty before any retry.
  std::string note() const {
    std::string s;
    for (RetryReason why : fallbacks)
      s += (s.empty() ? " (fallback: " : "; ") + text(why).str();
    return s.empty() ? s : s + ")";
  }
};

/// The mode of the run after one in \p mode asked for a retry; none when the
/// mode does not rely on what the reason gives up: such a request is a bug of
/// the run. Only a verdict run retries: the pick run has no solver, and a
/// consistency run asks about the run whose unsat it checks, in that mode.
inline std::optional<RunMode> nextMode(const RunMode &mode, RetryReason why) {
  if (mode.kind != RunKind::Verdict)
    return std::nullopt;
  RunMode next = mode;
  next.fallbacks.push_back(why);
  switch (why) {
  case RetryReason::OutOfObject:
    if (!mode.premises)
      return std::nullopt;
    next.premises = false;
    return next;
  case RetryReason::StridePromise:
    if (!mode.stride)
      return std::nullopt;
    next.stride = false;
    return next;
  case RetryReason::SatUnderPtrInt:
    if (mode.companion != CompanionMode::Assume)
      return std::nullopt;
    next.companion = CompanionMode::Exact;
    return next;
  }
  llvm_unreachable("a retry reason");
}

/// The answer of a run's query; None: no query was solved, or many (--reach).
enum class Answer { None, Sat, Unsat, Unknown };

/// How a run ended, and what its self-checks found.
class RunOutcome {
public:
  /// Of this run alone; which of them count: CheckResults.h.
  CheckResults checks;

  /// An answer; Sat only once the replay confirms it.
  RunOutcome(Answer a)
      : kind(Kind::Verdict), answer(a),
        exit(a == Answer::Unknown ? Status::Unknown : Status::Ok) {}
  /// A status: Ok and Unknown as the answers None and Unknown, else an error
  /// (or a sat that is no counterexample).
  RunOutcome(Status s)
      : kind(s == Status::Ok || s == Status::Unknown ? Kind::Verdict
                                                     : Kind::Error),
        answer(s == Status::Unknown ? Answer::Unknown : Answer::None), exit(s) {
  }
  static RunOutcome retry(RetryReason why) {
    RunOutcome o(Kind::Retry);
    o.reason = why;
    return o;
  }
  /// An unsat whose query has axiom instances: the consistency query is due
  /// before the verdict (UninterpretedFunctions.md, 9.6).
  static RunOutcome consistencyDue() { return RunOutcome(Kind::Consistency); }

  /// The run asks for a retry: why.
  std::optional<RetryReason> retryReason() const {
    return kind == Kind::Retry ? std::optional(reason) : std::nullopt;
  }
  bool isConsistencyDue() const { return kind == Kind::Consistency; }
  bool is(Answer a) const { return kind == Kind::Verdict && answer == a; }
  bool is(Status s) const { return isFinal() && exit == s; }
  /// The exit status of an answer or an error; the driver settles the other
  /// two first.
  Status status() const {
    if (!isFinal())
      llvm::report_fatal_error("sea-vc: a run that is not final has no status");
    return exit;
  }

private:
  enum class Kind { Verdict, Error, Retry, Consistency };
  explicit RunOutcome(Kind k) : kind(k) {}
  bool isFinal() const { return kind == Kind::Verdict || kind == Kind::Error; }

  Kind kind;
  Answer answer = Answer::None;
  Status exit = Status::Error;
  RetryReason reason = RetryReason::OutOfObject;
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_RUNMODE_H
