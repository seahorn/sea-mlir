// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- AckLowering.h - the Ackermann lowering of a sea-vc run ---*- C++ -*-===//
//
// What a run does with its Ackermannizer besides the steps (OwnStep.h,
// ArmStep.h, NarrowStep.h, CellsPlanStep.h, RelaxStep.h): whether it lowers
// the query, the decider and the stride rule, the file of --ack-dump-pairs,
// and the check of a model of the lowered query.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_ACKLOWERING_H
#define SEA_VC_TOOL_ACKLOWERING_H

#include "AckPlan.h"
#include "sea/Expr/Ackermann.hh"
#include "sea/Expr/BaseRegistry.hh"
#include "sea/Expr/DiffDecider.hh"
#include "sea/Expr/Smt/SolverFactory.h"
#include "sea/Interp/Interpreter.h"
#include "sea/Support/Diag.h"
#include "sea/VC/Origins.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/Twine.h"
#include "llvm/Support/raw_ostream.h"

#include <cstdint>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace sea::vcrun {

/// --ackermannize: whether a query is lowered. auto: not for Bitwuzla, whose
/// own array handling (lemmas on demand) beat the eager constraints on every
/// measured query (docs/design/Ackermann.md).
inline bool lowersQuery(const Checked<AckOptions> &options, bool hasStore,
                        solver::Backend backend) {
  return options->lower == AckMode::On ||
         (options->lower == AckMode::Auto && !hasStore &&
          backend != solver::Backend::Bitwuzla);
}

/// --ack-decider*, of an Ackermannizer or a UfAckermann.
template <typename Lowering>
void applyDecider(const Checked<AckOptions> &options, Lowering &lowering) {
  expr::DiffDecider::Options o;
  o.maxLeaves = options->deciderLeaves;
  o.maxLeafPairs = options->deciderLeafPairs;
  lowering.setDecider(options->decider, o);
}

/// --ack-stride: makes \p ack drop the pairs the stride rule separates.
/// \p planned: AckPlan::stride. \p reads outlives \p ack.
inline void applyStride(Reason planned, const expr::AccessOrigins &reads,
                        const expr::BaseRegistry &bases, bool premises,
                        expr::Ackermannizer &ack) {
  if (!on(planned) || reads.byIndex.empty())
    return;
  ack.setAccessOrigins(&reads);
  std::unordered_set<expr::ENode *> size0;
  for (const expr::ObjectBase &o : bases.objects())
    if (o.size.isZero())
      size0.insert(o.term.get());
  ack.setSize0Bases(std::move(size0));
  ack.setAssumePremises(premises);
}

/// What the counters of the lowering say of the stride rule.
inline expr::Ackermannizer::Stats::Stride strideReport(Reason planned) {
  using Stride = expr::Ackermannizer::Stats::Stride;
  return on(planned)                    ? Stride::On
         : planned == Reason::SeamWords ? Stride::SeamWords
         : asked(planned)               ? Stride::Fallback
                                        : Stride::Off;
}

/// The file of --ack-dump-pairs: the lowered reads and the constrained pairs
/// of \p ack. \p origins: of the lowering's input (the reads' selects).
inline void writeAckPairs(llvm::raw_ostream &os, const expr::Ackermannizer &ack,
                          const ExprOrigins &origins) {
  const auto &arrs = ack.arrays();
  for (size_t a = 0; a < arrs.size(); ++a) {
    os << "array " << a << " " << *expr::op::bind::fname(arrs[a].array->first())
       << "\n";
    for (size_t k = 0; k < arrs[a].reads.size(); ++k) {
      // the index, then the loads the read came from (the distinct
      // locations of the selects merged into it; - for none)
      os << "read " << a << " " << k << " " << *arrs[a].reads[k].index
         << " loc=";
      std::vector<std::string> ls;
      for (const expr::Expr &sel : arrs[a].reads[k].selects)
        for (mlir::Location l : origins.of(sel.get())) {
          std::string t = formatLoc(l);
          if (t.empty())
            t = "-";
          if (!llvm::is_contained(ls, t))
            ls.push_back(t);
        }
      if (ls.empty())
        os << "-";
      llvm::interleave(ls, os, ";");
      os << "\n";
    }
  }
  for (const auto &p : ack.constrainedPairs())
    os << "pair " << p.array << " " << p.k << " " << p.l << "\n";
}

/// The error vc.ackermann-inconsistent of \p model: by the pairs at fault,
/// those --ack-own (or --ack-arm's premise classes) dropped, or others.
inline void errorInconsistent(const expr::AckermannModel &model) {
  diag::error(
      "vc.ackermann-inconsistent",
      model.ownBroken()
          ? "the model puts two reads of different objects whose constraint "
            "--ack-own or --ack-arm dropped at one index with different "
            "cells: it breaks A-INB or A-OWN (an access through one object "
            "reaches another object's cells), or a read that does not "
            "execute lands on another object; the answer is not built on it "
            "(run without --ack-own / --ack-arm)"
          : "the model of the lowered query is not a function on an array: a "
            "bug in the Ackermann lowering");
}

/// The check of the model of a counterexample: the line `vc.ackermann-model`
/// and its diagnostics. A model whose only inconsistencies are pairs dropped
/// on ownership is excused when \p confirmed: the replayed run fails the
/// assertion, every value validated, so the sat rests on that run, not on the
/// model's arrays. Whether it is excused.
inline bool checkAckModel(const expr::AckermannModel &model,
                          const AckPlan &plan, bool confirmed,
                          llvm::raw_ostream &os) {
  const uint64_t excused =
      confirmed && model.inconsistent() == model.ownBroken() ? model.ownBroken()
                                                             : 0;
  os << "vc.ackermann-model: defaulted=" << model.defaulted()
     << " inconsistent=" << model.inconsistent();
  if (on(plan.stride))
    os << " stride-broken=" << model.strideBroken();
  if (plan.dropsOnOwnership())
    os << " own-broken=" << model.ownBroken() << " own-excused=" << excused;
  os << "\n";
  if (excused)
    diag::warn("vc.ack-own-collision-excused",
               llvm::Twine(excused) +
                   " read pair(s) whose constraint --ack-own or "
                   "--ack-arm dropped "
                   "are at one index with different cells in the "
                   "model (reads that do not execute, or whose guard "
                   "is false); the replayed run fails the assertion "
                   "and validates, so the counterexample is that run");
  else if (model.inconsistent())
    errorInconsistent(model);
  return excused != 0;
}

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_ACKLOWERING_H
