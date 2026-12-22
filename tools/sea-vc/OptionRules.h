// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- OptionRules.h - the rules between sea-vc's options -------*- C++ -*-===//
//
// optionRules is the table of the conditions on the options that live in a
// struct (AckOptions.h, NarrowOptions.h), among them and with the rest of the
// command line (GivenOptions); OptionCheck evaluates it.
//
// What is enforced: the headers that use the options (AckPlan.h, AckLowering.h,
// RelaxStep.h) take an OptionCheck or a Checked<T>, and an OptionCheck gives
// a Checked<T> only when no rule is violated (else it aborts). sea-vc.cpp has
// the structs themselves, and nothing keeps it from reading them directly.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_OPTIONRULES_H
#define SEA_VC_TOOL_OPTIONRULES_H

#include "AckOptions.h"
#include "NarrowOptions.h"

#include "llvm/ADT/StringRef.h"
#include "llvm/ADT/Twine.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/ErrorHandling.h"

#include <optional>
#include <string>
#include <vector>

namespace sea::vcrun {

/// A bool without a default: an aggregate with such a member does not compile
/// when its initializer leaves the member out.
class Given {
public:
  Given(bool value) : value(value) {}
  operator bool() const { return value; }

private:
  bool value;
};

/// What the rules read: the structs, and what the rest of the command line
/// says that matters to them.
struct GivenOptions {
  const AckOptions &ack;
  const NarrowOptions &narrow;
  const llvm::cl::opt<bool> &seam;
  Given seamWords;    ///< --seam-words is not off
  Given noSolve;      ///< --smt2, --terms or --vcgen-only
  Given reach;        ///< --reach
  Given yicesOneShot; ///< --solver=yices --yices-config mode=one-shot
  Given split;        ///< a --split* job, or --split-candidates
};

struct OptionRule {
  /// Where in its checks sea-vc reports the rule. It reports the first
  /// violated condition only, and it checks options that are not in this
  /// table between these.
  enum class Place { Seam, AfterZ3Logic, AfterSplit };

  const char *name;
  Place place;
  /// The error when the rule is violated.
  std::optional<std::string> (*violated)(const GivenOptions &);
};

/// The rule "\p option needs \p other"; the error names both by their flags.
/// \p why: the note in parentheses, if any.
inline std::optional<std::string> needs(const llvm::cl::opt<bool> &option,
                                        const llvm::cl::opt<bool> &other,
                                        llvm::StringRef why = "") {
  if (!option || other)
    return std::nullopt;
  std::string error = ("--" + option.ArgStr + " needs --" + other.ArgStr).str();
  if (!why.empty())
    error += (" (" + why + ")").str();
  return error;
}

/// The rule "not \p violated".
inline std::optional<std::string> refuse(bool violated, const char *error) {
  return violated ? std::optional<std::string>(error) : std::nullopt;
}

/// In the order of the reports.
inline constexpr OptionRule optionRules[] = {
    {"narrow-check-needs-offsets", OptionRule::Place::Seam,
     [](const GivenOptions &g) {
       return needs(g.narrow.check, g.narrow.offsets);
     }},
    {"own-needs-seam", OptionRule::Place::Seam,
     [](const GivenOptions &g) {
       return needs(g.ack.own, g.seam,
                    "it rests on A-INB and A-OWN of the accesses SeaM records");
     }},
    {"arm-needs-seam", OptionRule::Place::Seam,
     [](const GivenOptions &g) {
       return needs(g.ack.arm, g.seam,
                    "its maps are those of the accesses SeaM records");
     }},
    {"cells-plan-needs-seam", OptionRule::Place::Seam,
     [](const GivenOptions &g) {
       return needs(g.ack.cellsPlan, g.seam,
                    "its objects are those of the accesses SeaM records");
     }},
    {"relax-selector", OptionRule::Place::Seam,
     [](const GivenOptions &g) -> std::optional<std::string> {
       std::string error;
       if (!g.ack.relaxGiven() || g.ack.relaxSelector(error))
         return std::nullopt;
       return error;
     }},
    {"relax-solves", OptionRule::Place::Seam,
     [](const GivenOptions &g) {
       return refuse(
           g.ack.relaxGiven() && (g.noSolve || g.reach),
           "--ack-relax solves the query in rounds: not with --smt2, "
           "--terms, --vcgen-only or --reach (--ack-relax-smt2 writes the last "
           "round's query)");
     }},
    // a context in one-shot mode takes no assertion after a check
    {"relax-incremental-one-shot", OptionRule::Place::Seam,
     [](const GivenOptions &g) {
       return refuse(g.ack.relaxGiven() &&
                         g.ack.relaxMode == AckRelaxMode::Incremental &&
                         g.yicesOneShot,
                     "--ack-relax-mode=incremental asserts after a check: not "
                     "with --yices-config mode=one-shot");
     }},
    {"relax-parameters", OptionRule::Place::Seam,
     [](const GivenOptions &g) {
       return refuse(!g.ack.relaxGiven() &&
                         (g.ack.relaxRounds.getNumOccurrences() ||
                          !g.ack.relaxSmt2.empty() ||
                          g.ack.relaxMode.getNumOccurrences()),
                     "--ack-relax-rounds, --ack-relax-mode and "
                     "--ack-relax-smt2 need --ack-relax");
     }},
    {"narrow-needs-seam", OptionRule::Place::AfterZ3Logic,
     [](const GivenOptions &g) {
       return needs(g.narrow.offsets, g.seam,
                    "it rests on A-INB of the accesses SeaM records");
     }},
    {"narrow-seam-words", OptionRule::Place::AfterZ3Logic,
     [](const GivenOptions &g) {
       return refuse(g.narrow.offsets && g.seamWords,
                     "--narrow-offsets does not support --seam-words (the "
                     "words boundary records no read addresses)");
     }},
    {"relax-split", OptionRule::Place::AfterSplit,
     [](const GivenOptions &g) {
       return refuse(g.ack.relaxGiven() && g.split,
                     "--ack-relax: not with --split, --split-leaves, "
                     "--split-auto or --split-candidates");
     }},
};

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
    for (const OptionRule &rule : optionRules)
      if (std::optional<std::string> error = rule.violated(given))
        violated.push_back({&rule, std::move(*error)});
  }

  /// Every violated rule, in the order of the table.
  const std::vector<Violation> &violations() const { return violated; }

  /// The error of the first violated rule reported at \p place; null: none.
  const std::string *firstAt(OptionRule::Place place) const {
    for (const Violation &v : violated)
      if (v.rule->place == place)
        return &v.error;
    return nullptr;
  }

  /// The options, for use; a violation that was not reported is a bug.
  Checked<AckOptions> ack() const { return checked(given.ack); }
  Checked<NarrowOptions> narrow() const { return checked(given.narrow); }
  /// --seam-words is not off.
  bool seamWords() const { return given.seamWords; }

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
