// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- NarrowStep.h - --narrow-offsets as a step of a run -------*- C++ -*-===//
//
// NarrowStep (docs/design/Ackermann.md, "Narrowed offsets"): the read indices
// that may be narrowed, given to every Ackermannizer of the run; the counters
// of the choice; the `vc.narrow*` lines and the A-INB sites of the ledger.
// Each run (a retry, a part of a split) makes its own, so the counters start
// from zero there.
//
// The Ackermannizer narrows, and counts what it narrowed
// (Ackermannizer::Stats). The proof of the narrowed indices, --narrow-check,
// is in NarrowCheck.h.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_NARROWSTEP_H
#define SEA_VC_TOOL_NARROWSTEP_H

#include "AckPlan.h"
#include "ReadObjects.h"
#include "sea/Expr/Ackermann.hh"
#include "sea/Support/Assume.h"
#include "sea/Support/Stats.h"

#include <cstdint>
#include <vector>

namespace sea::vcrun {

class NarrowStep {
public:
  /// An index that may be narrowed, for the check: the read addresses it had
  /// and the object they are in.
  struct Site {
    expr::Expr key, base;
    unsigned k;
    std::vector<expr::Expr> addrs;
  };

  /// \p planned: AckPlan::narrow.
  explicit NarrowStep(Reason planned) : planned(planned) {}
  // the Ackermannizers hold a pointer to the table
  NarrowStep(const NarrowStep &) = delete;
  NarrowStep &operator=(const NarrowStep &) = delete;

  /// Chooses the indices whose every select is an own read of a program load
  /// (Rules::noteOwnReads) into one object of known size; nothing with the
  /// step off.
  void build(ReadObjects &objects) {
    if (!on(planned))
      return;
    for (const ReadObjects::Read *read : objects.inOrder()) {
      ++count.indices;
      if (read->many) {
        ++count.many;
        continue;
      }
      if (read->shadow) {
        ++count.shadow;
        continue;
      }
      if (read->shared) {
        ++count.shared;
        continue;
      }
      if (read->notOwn) {
        ++count.notOwn;
        continue;
      }
      const ReadObjects::Object &object = objects.of(*read);
      if (object.state == ReadObjects::Object::State::NoObject) {
        ++count.noObject;
        continue;
      }
      if (object.state == ReadObjects::Object::State::Size) {
        ++count.size;
        continue;
      }
      ++(object.aligned ? count.baseAligned : count.baseUnaligned);
      table.byIndex.emplace(read->key.get(),
                            expr::NarrowTable::Entry{object.base, object.k});
      chosen.push_back({read->key, object.base, object.k, read->addrs});
    }
  }

  /// Makes \p ack narrow the chosen reads. The step outlives \p ack.
  void apply(expr::Ackermannizer &ack) const {
    if (on(planned))
      ack.setNarrow(&table);
  }

  /// `vc.narrow`: whether it ran, and why not; then what it narrowed.
  void report(stats::Report &r, Lowered lowered) const {
    if (!asked(planned))
      return;
    r.line("vc.narrow").value(text(settled(planned, lowered))).choice();
    if (!ran(planned, lowered))
      return;
    r.line("vc.narrow-indices").value(count.indices);
    r.line("vc.narrow-eligible").value(chosen.size());
    r.line("vc.narrow-base-aligned").value(count.baseAligned);
    r.line("vc.narrow-base-unaligned").value(count.baseUnaligned);
    r.line("vc.narrow-skip-not-own").value(count.notOwn);
    r.line("vc.narrow-skip-shared-boundary").value(count.shared);
    r.line("vc.narrow-skip-no-object").value(count.noObject);
    r.line("vc.narrow-skip-shadow").value(count.shadow);
    r.line("vc.narrow-skip-size").value(count.size);
    r.line("vc.narrow-skip-many").value(count.many);
    r.line("vc.narrow-skip-shape").value(lowered->narrowShape);
    r.line("vc.narrow-reads").value(lowered->narrowReads);
    r.line("vc.narrow-objects").value(lowered->narrowObjects);
    r.line("vc.narrow-k-max").value(lowered->narrowKMax);
    r.line("vc.narrow-pairs").value(lowered->narrowPairs);
    r.line("vc.narrow-pair-bits").value(lowered->narrowPairBits);
    r.line("vc.narrow-mixed").value(lowered->narrowMixed);
  }

  /// Every narrowed read rests on the A-INB of its access; the k-bit pairs
  /// compare two of them.
  void assumes(assume::Ledger &ledger, Lowered lowered) const {
    if (!ran(planned, lowered))
      return;
    ledger.site(assume::Name::AInb, "narrow-reads", lowered->narrowReads);
    ledger.site(assume::Name::AInb, "narrow-pairs", lowered->narrowPairs);
  }

  /// The chosen indices, in a deterministic order.
  const std::vector<Site> &sites() const { return chosen; }

private:
  /// The read indices of the query: all of them, those not chosen by the
  /// first reason that applies, and the chosen ones by the placed base of
  /// their object (a multiple of 2^k: bvadd(base, zext(low_k)) is
  /// carry-free).
  struct Counters {
    uint64_t indices = 0;
    uint64_t many = 0, shadow = 0, shared = 0, notOwn = 0, noObject = 0,
             size = 0;
    uint64_t baseAligned = 0, baseUnaligned = 0;
  };

  const Reason planned;
  expr::NarrowTable table;
  std::vector<Site> chosen;
  Counters count;
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_NARROWSTEP_H
