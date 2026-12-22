// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- AckOptions.h - sea-vc's Ackermann options ----------------*- C++ -*-===//
//
// The options of the Ackermann lowering, from the command line to a run:
//
//  AckOptions  what was given: the cl::opt objects (they register
//              themselves, so --help and --help-page list them), and
//              check(), the conditions on them, run once before any use.
//  ArmGate     what --ack-arm means in one run, with the reason: made once
//              from the options and the RunMode, read by whatever depends on
//              it, printed as `vc.ack-arm`.
//
// Only --ack-arm is here; the other --ack-* options are statics of
// sea-vc.cpp. The step that does the work is in ArmStep.h.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_ACKOPTIONS_H
#define SEA_VC_TOOL_ACKOPTIONS_H

#include "RunMode.h"
#include "sea/Support/HelpPages.h"

#include "llvm/ADT/StringRef.h"
#include "llvm/ADT/Twine.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/ErrorHandling.h"

#include <optional>
#include <string>

namespace sea::vcrun {

/// The condition "\p option needs \p other": the error when it is violated,
/// which names both by their flags. \p why: the note in parentheses.
inline std::optional<std::string> needs(const llvm::cl::opt<bool> &option,
                                        const llvm::cl::opt<bool> &other,
                                        llvm::StringRef why) {
  if (!option || other)
    return std::nullopt;
  return ("--" + option.ArgStr + " needs --" + other.ArgStr + " (" + why + ")")
      .str();
}

struct AckOptions {
  /// the help category (and page) of the options below
  llvm::cl::OptionCategory &category;

  llvm::cl::opt<bool> arm{
      "ack-arm",
      llvm::cl::desc("With --seam: Ackermann ARM separation; default off"),
      llvm::cl::init(false), llvm::cl::cat(category), sea::helpPageOnly};

  /// The first violated condition, as an error message.
  std::optional<std::string> check(const llvm::cl::opt<bool> &seam) const {
    return needs(arm, seam, "its maps are those of the accesses SeaM records");
  }
};

/// Whether --ack-arm runs, which classes of pairs it may drop (ArmApart,
/// Ackermann.hh), and why not all. --seam is no reason here:
/// AckOptions::check refuses --ack-arm without it.
class ArmGate {
public:
  enum class Reason {
    NotAsked,   // no --ack-arm
    SeamWords,  // off: the words path records no access origins
    NoPremises, // the exact class only: the others rest on A-INB
    On,         // every class
  };

  ArmGate(const AckOptions &options, bool seamWords, const RunMode &mode)
      : why(!options.arm     ? Reason::NotAsked
            : seamWords      ? Reason::SeamWords
            : !mode.premises ? Reason::NoPremises
                             : Reason::On) {}

  Reason reason() const { return why; }
  /// --ack-arm is given, whether or not it runs.
  bool asked() const { return why != Reason::NotAsked; }
  /// ARM drops pairs: those of the exact class at least.
  bool on() const { return why == Reason::NoPremises || why == Reason::On; }
  /// It also drops those that rest on A-INB and A-OWN.
  bool premiseClasses() const { return why == Reason::On; }

  /// The value of `vc.ack-arm`; empty when the option is not given.
  llvm::StringRef status() const {
    switch (why) {
    case Reason::NotAsked:
      return "";
    case Reason::SeamWords:
      return "off-seam-words";
    case Reason::NoPremises:
      return "exact-only";
    case Reason::On:
      return "on";
    }
    llvm_unreachable("a reason of ArmGate");
  }

private:
  Reason why;
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_ACKOPTIONS_H
