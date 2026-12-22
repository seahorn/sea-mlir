// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- ArmStep.h - ARM separation as a step of a sea-vc run -----*- C++ -*-===//
//
//  ReadArmMaps  the ARM map of a read index. Two steps ask for it: ArmStep
//               and the cells plan (--ack-cells-plan), which runs without
//               --ack-arm too; one object per run, for its cache.
//  ArmStep      --ack-arm (docs/design/Ackermann.md, "ARM separation"): the
//               table of the reads' maps, given to every Ackermannizer of
//               the run, and the `vc.ack-arm` line.
//
// The pairs ARM drops are found and counted by the Ackermannizer, in its
// loop over the pairs (Ackermannizer::Stats, vc.ackermann-arm-*). An unsat
// rests on no assumption of this step (a dropped constraint only adds
// models), so it states none in the ledger; a sat's model is checked against
// the dropped pairs (AckermannModel::ownBroken).
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_ARMSTEP_H
#define SEA_VC_TOOL_ARMSTEP_H

#include "OptionRules.h"
#include "RunMode.h"
#include "sea/Expr/Ackermann.hh"
#include "sea/Expr/AddrRangeMap.hh"
#include "sea/Expr/BaseRegistry.hh"
#include "sea/Expr/SeaMRules.hh"
#include "sea/Support/Stats.h"

#include <optional>
#include <utility>

namespace sea::vcrun {

class ReadArmMaps {
public:
  ReadArmMaps(const expr::BaseRegistry &bases, const expr::seam::Rules &rules)
      : bases(bases), rules(rules), analysis(bases) {}

  /// The join of the ARM maps of the addresses the selects at an index had
  /// before the boundary, and whether one has a provenance no A-INB
  /// condition names (Rules::armInbGap); none for an index with more than
  /// kMaxAddrs addresses, a shadow read, or no address.
  std::optional<expr::ArmTable::Entry>
  of(const expr::AccessOrigins::Entry &read) {
    if (read.many || read.shadow || read.addrs.empty())
      return std::nullopt;
    std::optional<expr::ArmTable::Entry> r;
    for (const expr::Expr &addr : read.addrs) {
      const expr::AddrRangeMap &m = analysis.alpha(addr);
      if (!r)
        r = expr::ArmTable::Entry{m, false};
      else
        r->map = r->map.join(m);
      r->gap = r->gap || rules.armInbGap(addr, 1);
    }
    return r;
  }

  const expr::BaseRegistry &bases;
  const expr::seam::Rules &rules;

private:
  expr::AddrRangeAnalysis analysis;
};

/// Whether --ack-arm runs, which classes of pairs it may drop (ArmApart,
/// Ackermann.hh), and why not all. --seam is no reason here:
/// optionRules refuse --ack-arm without it.
class ArmGate {
public:
  enum class Reason {
    NotAsked,   // no --ack-arm
    SeamWords,  // off: the words path records no access origins
    NoPremises, // the exact class only: the others rest on A-INB
    On,         // every class
  };

  ArmGate(const Checked<AckOptions> &options, bool seamWords,
          const RunMode &mode)
      : why(!options->arm    ? Reason::NotAsked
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

class ArmStep {
public:
  explicit ArmStep(ArmGate gate) : gate(gate) {}
  // the Ackermannizers hold a pointer to the table
  ArmStep(const ArmStep &) = delete;
  ArmStep &operator=(const ArmStep &) = delete;

  /// Fills the table from the reads of the query; nothing with the gate off.
  void build(const expr::AccessOrigins &reads, ReadArmMaps &maps) {
    if (!gate.on())
      return;
    for (const auto &[index, read] : reads.byIndex)
      if (auto e = maps.of(read))
        table.byIndex.emplace(index, std::move(*e));
    for (const expr::ObjectBase &o : maps.bases.objects())
      table.keyOf.emplace(maps.rules.erase(o.term).get(), o.order);
    table.nonZero = [&bases = maps.bases](unsigned key) {
      return key < bases.size() && !bases.objects()[key].size.isZero();
    };
    table.premises = gate.premiseClasses();
  }

  /// Makes \p ack drop the pairs ARM separates. The step outlives \p ack.
  void apply(expr::Ackermannizer &ack) const {
    if (gate.on())
      ack.setArm(&table);
  }

  /// `vc.ack-arm`: whether ARM ran, and why not. \p ackOn: the query was
  /// lowered, which --ackermannize=auto decides after the gate is made.
  void report(stats::Report &r, bool ackOn) const {
    if (!gate.asked())
      return;
    r.line("vc.ack-arm")
        .value(gate.on() && !ackOn ? "off-no-ackermann" : gate.status());
  }

private:
  const ArmGate gate;
  expr::ArmTable table;
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_ARMSTEP_H
