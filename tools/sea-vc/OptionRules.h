// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- OptionRules.h - the rules between sea-vc's options -------*- C++ -*-===//
//
// The conditions of sea-vc.cpp that the command line alone decides: which
// options go together, and the values one option takes. OptionCheck evaluates
// all of them, in the order of ruleGroups; main reports each error and stops
// before it reads the input. What depends on the input program, on a file or on
// the build is checked where it is used, and so is a value that a pass or the
// split checks itself (--unroll=0, --widen-memory=3, --split=@x:abc).
//
// A new rule is a row of its group's table. Its condition says when the rule
// applies: a rule between the options of a feature asks first whether the
// feature is on, so that a missing --reach is one error.
//
// An option that acts only with another one is refused without it (eachNeeds):
// a new such option needs an entry. So do the lists of options that a job's
// processes do not get (partArguments, cutcheck::jobArguments) when they drop
// the other one; sea-option-rules-test checks them against the tables.
//
// What is enforced: the headers that use the Ackermann and narrowing options
// (AckPlan.h, AckLowering.h, RelaxStep.h) take an OptionCheck or a Checked<T>,
// and an OptionCheck gives a Checked<T> only when no rule is violated (else it
// aborts). sea-vc.cpp has the structs themselves, and nothing keeps it from
// reading them directly.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_OPTIONRULES_H
#define SEA_VC_TOOL_OPTIONRULES_H

#include "AckRules.h"
#include "ConfigRules.h"
#include "EncodeRules.h"
#include "GivenOptions.h"
#include "JobRules.h"
#include "LowerRules.h"
#include "ReachRules.h"
#include "SolveRules.h"
#include "SplitRules.h"

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/Twine.h"
#include "llvm/Support/ErrorHandling.h"

#include <string>
#include <vector>

namespace sea::vcrun {

/// In the order of the reports.
inline constexpr llvm::ArrayRef<OptionRule> ruleGroups[] = {
    configRules, solveRules,  lowerRules, reachRules,
    jobRules,    encodeRules, ackRules,   splitRules};

/// Options of which every rule holds.
template <typename Options>
class Checked {
public:
  const Options *operator->() const { return options; }

private:
  friend class OptionCheck;
  explicit Checked(const Options &options) : options(&options) {}
  const Options *options;
};

class OptionCheck {
public:
  struct Violation {
    const OptionRule *rule;
    std::string error;
  };

  explicit OptionCheck(const GivenOptions &given) : given(given) {
    for (llvm::ArrayRef<OptionRule> group : ruleGroups)
      for (const OptionRule &rule : group)
        for (std::string &error : rule.violated(given))
          violated.push_back({&rule, std::move(error)});
  }

  /// The errors of every violated rule, in the order of the tables.
  const std::vector<Violation> &violations() const { return violated; }

  /// The options, for use; a violation that was not reported is a bug.
  Checked<AckOptions> ack() const { return checked(given.ack); }
  Checked<NarrowOptions> narrow() const { return checked(given.narrow); }
  /// --seam-words is not off.
  bool seamWords() const { return given.seam.words != WordsMode::Off; }

private:
  template <typename Options>
  Checked<Options> checked(const Options &options) const {
    if (!violated.empty())
      llvm::report_fatal_error("sea-vc: options used against the rule " +
                               llvm::Twine(violated.front().rule->name));
    return Checked<Options>(options);
  }

  const GivenOptions given;
  std::vector<Violation> violated;
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_OPTIONRULES_H
