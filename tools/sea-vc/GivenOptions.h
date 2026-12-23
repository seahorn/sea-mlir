// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- GivenOptions.h - what the option rules read --------------*- C++ -*-===//
//
// The option groups as one value, the questions about several of them that both
// the rules and sea-vc.cpp ask, and the type of a rule. The rules are in the
// <Group>Rules.h headers, their order in OptionRules.h.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_GIVENOPTIONS_H
#define SEA_VC_TOOL_GIVENOPTIONS_H

#include "AckOptions.h"
#include "ChecksOptions.h"
#include "ConfigOptions.h"
#include "EncodeOptions.h"
#include "InputOptions.h"
#include "LowerOptions.h"
#include "MemLimitOptions.h"
#include "MemoryOptions.h"
#include "NarrowOptions.h"
#include "OutputOptions.h"
#include "ReachOptions.h"
#include "ReplayOptions.h"
#include "SeamCheckOptions.h"
#include "SeamOptions.h"
#include "SeamReportOptions.h"
#include "SlowOptions.h"
#include "Smt2Options.h"
#include "SolveOptions.h"
#include "SplitOptions.h"
#include "UfOptions.h"
#include "UnrollOptions.h"
#include "WatchOptions.h"

#include "llvm/ADT/StringRef.h"
#include "llvm/ADT/Twine.h"
#include "llvm/Support/CommandLine.h"

#include <string>
#include <type_traits>
#include <vector>

namespace sea::vcrun {

/// What the rules read: the command line, with its profiles, and not the
/// environment, which neither a replay (ConfigRecord.h) nor a part has.
struct GivenOptions {
  const ConfigOptions &config;
  const SolveOptions &solve;
  const Smt2Options &smt2;
  const MemLimitOptions &memLimit;
  const WatchOptions &watch;
  const SlowOptions &slow;
  const LowerOptions &lower;
  const UnrollOptions &unroll;
  const MemoryOptions &memory;
  const EncodeOptions &encode;
  const ReplayOptions &replay;
  const SeamOptions &seam;
  const SeamCheckOptions &seamCheck;
  const SeamReportOptions &seamReport;
  const AckOptions &ack;
  const NarrowOptions &narrow;
  const ChecksOptions &checks;
  const SplitOptions &split;
  const ReachOptions &reach;
  const InputOptions &input;
  const UfOptions &uf;
  const OutputOptions &output;

  /// Whether a check of the run solves with z3 whatever --solver is.
  bool z3Checks() const {
    return (split.parts() && split.check) || seamCheck.wordsCheck ||
           seamCheck.auditOn();
  }
  /// The VC terms are normalized: --simplify, or --seam unless
  /// --seam-simplify=0.
  bool normalizes() const {
    return seam.seam ? seam.simplify : encode.simplify;
  }
  /// vc.fold-top-eqs-status. The fold is on by default where it applies; an
  /// explicit =true where it does not is an error, =false turns it off. A
  /// written query (--smt2, --split-smt2) is folded too: it is equisatisfiable
  /// with the VC, not equivalent, and the model trail extends its models; the
  /// query comparisons pass =false (docs/design/FoldTopEqs.md, "Default").
  const char *foldTopEqsStatus() const {
    if (encode.foldTopEqs.getNumOccurrences())
      return encode.foldTopEqs ? "on" : "off-flag";
    if (reach.on())
      return "off-reach";
    if (ack.relaxGiven())
      return "off-ack-relax";
    if (!normalizes())
      return "off-no-simplify";
    return "on";
  }
  bool foldsTopEqs() const {
    return llvm::StringRef(foldTopEqsStatus()) == "on";
  }
  /// The job that runs a sea-vc process per part, --check-inb or
  /// --split-asserts, by its name; empty: none. (Both: an error of its own.)
  llvm::StringRef partsJob() const {
    return checks.splitAsserts ? "split-asserts"
           : checks.inb        ? "check-inb"
                               : "";
  }
};

/// The errors of a violated rule: one, or one per value or option at fault.
using RuleErrors = std::vector<std::string>;

struct OptionRule {
  const char *name;
  /// The errors when the rule is violated, else none.
  RuleErrors (*violated)(const GivenOptions &);
  /// The kind of the errors (sea::diag::error); null: errors of the tool
  /// without one.
  const char *kind = nullptr;
};

/// The rule "not \p violated".
inline RuleErrors refuse(bool violated, const llvm::Twine &error) {
  return violated ? RuleErrors{error.str()} : RuleErrors();
}

/// The rule "\p option needs \p other"; the error names both by their flags.
/// \p why: the note in parentheses, if any.
inline RuleErrors needs(const llvm::cl::opt<bool> &option,
                        const llvm::cl::opt<bool> &other,
                        llvm::StringRef why = "") {
  return refuse(option && !other,
                "--" + option.ArgStr + " needs --" + other.ArgStr +
                    (why.empty() ? "" : " (" + why.str() + ")"));
}

/// \p option is on the command line, with whatever value.
inline bool given(const llvm::cl::Option &option) {
  return option.getNumOccurrences() > 0;
}

/// An option that acts only with another one.
struct Dependent {
  const llvm::cl::Option &option;
  /// the command line asks for what the option does
  bool asked;
};

/// \p option is given, at a value that asks for something: not its default for
/// a flag, else not 0 or empty.
template <typename T>
Dependent used(const llvm::cl::opt<T> &option) {
  T off = T();
  if constexpr (std::is_same_v<T, bool>)
    if (option.getDefault().hasValue())
      off = option.getDefault().getValue();
  return {option, given(option) && !(option.getValue() == off)};
}

/// \p option is given; no value of it means off.
inline Dependent anyValue(const llvm::cl::Option &option) {
  return {option, given(option)};
}

/// The rule "each of \p options needs \p other", which holds iff \p on: an
/// error for each that is asked for, since the run would ignore it.
inline RuleErrors eachNeeds(bool on, const llvm::Twine &other,
                            std::initializer_list<Dependent> options) {
  RuleErrors errors;
  if (!on)
    for (const Dependent &d : options)
      if (d.asked)
        errors.push_back(("--" + d.option.ArgStr + " needs " + other).str());
  return errors;
}

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_GIVENOPTIONS_H
