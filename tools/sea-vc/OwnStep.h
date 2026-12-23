// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- OwnStep.h - --ack-own as a step of a run -----------------*- C++ -*-===//
//
// OwnStep (docs/design/Ackermann.md, "The ownership drop"): the read indices
// in one known object, given to every Ackermannizer of the run, and the
// `vc.ack-own*` lines.
//
// The Ackermannizer drops the pairs of two objects and counts them
// (Ackermannizer::Stats, vc.ackermann-own-*). As for ARM (ArmStep.h), an
// unsat rests on no assumption of this step; a sat's model is checked
// against the dropped pairs (AckermannModel::ownBroken).
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_OWNSTEP_H
#define SEA_VC_TOOL_OWNSTEP_H

#include "AckPlan.h"
#include "ReadObjects.h"
#include "sea/Expr/Ackermann.hh"
#include "sea/Support/Stats.h"

#include <cstdint>

namespace sea::vcrun {

class OwnStep {
public:
  /// \p planned: AckPlan::own.
  explicit OwnStep(Reason planned) : planned(planned) {}
  // the Ackermannizers hold a pointer to the table
  OwnStep(const OwnStep &) = delete;
  OwnStep &operator=(const OwnStep &) = delete;

  /// Fills the table with the indices whose every address is in one known
  /// object of size N > 0, also those of selects the boundary made (a memory
  /// operation's reads, store-map expansion, wide expansion: not own, or
  /// shared); not shadow reads, nor indices with more than kMaxAddrs
  /// addresses. Nothing with the step off.
  void build(ReadObjects &objects) {
    if (!on(planned))
      return;
    for (const ReadObjects::Read *read : objects.inOrder()) {
      if (read->many || read->shadow)
        continue;
      const ReadObjects::Object &object = objects.of(*read);
      if (object.state != ReadObjects::Object::State::Known)
        continue;
      table.byIndex.emplace(read->key.get(),
                            expr::NarrowTable::Entry{object.base, object.k});
      boundaryIndices += read->shared || read->notOwn;
    }
  }

  /// Makes \p ack drop the pairs of two objects. The step outlives \p ack.
  void apply(expr::Ackermannizer &ack) const {
    if (on(planned))
      ack.setOwn(&table);
  }

  /// `vc.ack-own`: whether it ran, and why not; then the read indices in one
  /// known object, and of them those of selects the boundary made (they rest
  /// on the A-INB of the memory operation or expansion that made them).
  void report(stats::Report &r, Lowered lowered) const {
    if (!asked(planned))
      return;
    r.line("vc.ack-own").value(text(settled(planned, lowered))).choice();
    if (!ran(planned, lowered))
      return;
    r.line("vc.ack-own-indices").value(table.byIndex.size());
    r.line("vc.ack-own-boundary-indices").value(boundaryIndices);
  }

private:
  const Reason planned;
  expr::NarrowTable table;
  uint64_t boundaryIndices = 0;
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_OWNSTEP_H
