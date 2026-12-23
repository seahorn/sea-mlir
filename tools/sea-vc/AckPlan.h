// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- AckPlan.h - what the Ackermann options mean in one run ---*- C++ -*-===//
//
// AckPlan says of each feature of the Ackermann lowering whether it runs in
// one run of sea-vc, and why not: a Reason, made once from the options and
// the RunMode. A retry has another mode, so another plan.
//
// Whether the query is lowered at all is known only after the plan is made:
// --ackermannize=auto decides it by the query. The run has one value for it
// (Lowered), and settled() gives the final reason of a feature.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_ACKPLAN_H
#define SEA_VC_TOOL_ACKPLAN_H

#include "OptionRules.h"
#include "RunMode.h"
#include "sea/Expr/Ackermann.hh"

#include "llvm/ADT/StringRef.h"
#include "llvm/Support/ErrorHandling.h"

namespace sea::vcrun {

/// Whether a feature runs, and why not (or not all of it).
enum class Reason {
  NotAsked,    ///< its option is not given
  SeamWords,   ///< off: the words boundary records no read addresses
  NoPremises,  ///< off: the run does not assume A-INB
  StrideRetry, ///< off: the run before broke a GEP promise the rule relied on
  NoLowering,  ///< off: the query is not Ackermann-lowered
  ExactOnly,   ///< on, without what rests on the premises
  On,
};

/// The feature's option is given, whether or not it runs.
inline bool asked(Reason r) { return r != Reason::NotAsked; }
inline bool on(Reason r) { return r == Reason::ExactOnly || r == Reason::On; }

/// The value of a feature's status line (`vc.ack-own`, ...); empty when it
/// has none, for its option is not given.
inline llvm::StringRef text(Reason r) {
  switch (r) {
  case Reason::NotAsked:
    return "";
  case Reason::SeamWords:
    return "off-seam-words";
  case Reason::NoPremises:
    return "off-no-premises";
  case Reason::StrideRetry:
    return "fallback";
  case Reason::NoLowering:
    return "off-no-ackermann";
  case Reason::ExactOnly:
    return "exact-only";
  case Reason::On:
    return "on";
  }
  llvm_unreachable("a reason");
}

/// The counters of the run's Ackermann lowering; null: the query was not
/// lowered.
using Lowered = const expr::Ackermannizer::Stats *;

/// The reason of a feature planned as \p planned, once the lowering is
/// decided.
inline Reason settled(Reason planned, Lowered lowered) {
  return on(planned) && !lowered ? Reason::NoLowering : planned;
}
/// Whether it ran: the question of every report and every assumption.
inline bool ran(Reason planned, Lowered lowered) {
  return on(settled(planned, lowered));
}

/// No reason for --seam: optionRules refuse the options that need it. The
/// stride rule is on by default, also without --seam, where no read has a
/// recorded address and it finds nothing.
struct AckPlan {
  Reason stride; ///< --ack-stride
  Reason own;    ///< --ack-own
  Reason arm;    ///< --ack-arm
  Reason cells;  ///< --ack-cells-plan
  Reason narrow; ///< --narrow-offsets
  Reason relax;  ///< --ack-relax

  AckPlan(const OptionCheck &options, const RunMode &mode)
      : AckPlan(options.ack(), options.narrow(), options.seamWords(), mode) {}

  /// The rewriter marks the reads that are own reads of program loads, with
  /// their loads' execution conditions. By what is asked, not by what runs:
  /// it has no effect on the query, but on the counts of nodes and cache hits.
  bool tracksOwnReads() const {
    return asked(stride) || asked(own) || asked(arm) || asked(cells) ||
           asked(narrow);
  }
  /// The boundary records the address each read had before it.
  bool recordsAddresses() const {
    return on(stride) || on(own) || on(arm) || on(cells) || on(narrow);
  }
  /// Pairs may be dropped on A-INB and A-OWN: a model may break them
  /// (AckermannModel::ownBroken).
  bool dropsOnOwnership() const { return on(own) || arm == Reason::On; }

private:
  AckPlan(const Checked<AckOptions> &ack, const Checked<NarrowOptions> &narrow,
          bool seamWords, const RunMode &mode)
      : stride(!ack->stride   ? Reason::NotAsked
               : seamWords    ? Reason::SeamWords
               : !mode.stride ? Reason::StrideRetry
                              : Reason::On),
        own(addressed(ack->own, seamWords, mode)),
        arm(!ack->arm        ? Reason::NotAsked
            : seamWords      ? Reason::SeamWords
            : !mode.premises ? Reason::ExactOnly
                             : Reason::On),
        cells(addressed(ack->cellsPlan, seamWords, mode)),
        narrow(premised(narrow->offsets, mode)),
        relax(ack->relaxGiven() ? Reason::On : Reason::NotAsked) {}

  /// The reason of a feature that rests on A-INB as a whole.
  static Reason premised(bool given, const RunMode &mode) {
    return !given           ? Reason::NotAsked
           : !mode.premises ? Reason::NoPremises
                            : Reason::On;
  }
  /// The same, of one that also needs the addresses of the reads.
  static Reason addressed(bool given, bool seamWords, const RunMode &mode) {
    return given && seamWords ? Reason::SeamWords : premised(given, mode);
  }
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_ACKPLAN_H
