// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- CellsPlanStep.h - --ack-cells-plan as a step of a run ----*- C++ -*-===//
//
// CellsPlanStep (docs/design/Ackermann.md, "Cell representatives: the plan"):
// what reading objects through their cells would change in the lowering of
// this run, the `vc.cells-plan*` lines and the log events vc.cells-plan. The
// plan is expr::planCells; the step makes its input. The query is not
// changed.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_CELLSPLANSTEP_H
#define SEA_VC_TOOL_CELLSPLANSTEP_H

#include "AckPlan.h"
#include "ArmStep.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Expr/AckCellsPlan.hh"
#include "sea/Expr/Ackermann.hh"
#include "sea/Expr/ExprMlir.hh"
#include "sea/Support/Log.h"
#include "sea/Support/Stats.h"

#include "llvm/ADT/STLFunctionalExtras.h"

#include <cassert>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace sea::vcrun {

/// One event per (array, object) of the plan.
inline log::Tag logCellsPlan(
    "vc.cells-plan", 2,
    "--ack-cells-plan: per group of objects: reads by source, unknown "
    "reads, cells, arms, keep, both costs and both modes");

class CellsPlanStep {
public:
  /// \p planned: AckPlan::cells.
  explicit CellsPlanStep(Reason planned) : planned(planned) {}

  /// Makes the plan from a lowering of \p query that records its constrained
  /// pairs and the selects of each read, and is discarded. \p configure: as
  /// the run's own lowering is; \p query: the input of that one; the objects
  /// of the reads: from ARM over their addresses in \p reads (\p maps).
  /// Nothing with the step off.
  void build(const expr::Expr &query,
             llvm::function_ref<void(expr::Ackermannizer &)> configure,
             const expr::AccessOrigins &reads, ReadArmMaps &maps) {
    if (!on(planned))
      return;
    expr::Ackermannizer dry;
    configure(dry);
    dry.recordPairs(true);
    dry.keepImages(true);
    (void)dry.lower(query);
    std::vector<expr::CellsObjectInfo> objs(maps.bases.size());
    for (const expr::ObjectBase &o : maps.bases.objects())
      if (o.order < objs.size())
        objs[o.order] = expr::CellsObjectInfo{
            maps.rules.erase(o.term),
            o.size.getActiveBits() <= 63 ? o.size.getZExtValue() : UINT64_MAX,
            o.size.getActiveBits() <= 63, o.align, o.name};
    uint64_t inbGapReads = 0;
    // the join of the ARM maps of the access addresses of every select
    // merged into the read (ReadArmMaps); none if one has no usable record
    auto readMap = [&](size_t a,
                       size_t k) -> std::optional<expr::AddrRangeMap> {
      const auto &rd = dry.arrays()[a].reads[k];
      std::optional<expr::AddrRangeMap> m;
      for (const expr::Expr &sel : rd.selects) {
        auto it = reads.byIndex.find(sel->arg(1));
        if (it == reads.byIndex.end())
          return std::nullopt;
        std::optional<expr::ArmTable::Entry> e = maps.of(it->second);
        if (!e)
          return std::nullopt;
        // a provenance no A-INB condition names (Rules::armInbGap): the
        // rewriter refuses decisions on it; the read is unknown
        if (e->gap) {
          ++inbGapReads;
          return expr::AddrRangeMap::top();
        }
        m = m ? m->join(e->map) : e->map;
      }
      return m;
    };
    // the cells of an array: its memory value is the name of its
    // constant (the havoc's variant of the register of a sea value); an
    // aligned word memory has its cells at offsets 0 mod k (the pass that
    // chose the layout proved it), any other memory at every unit
    auto cellUnits = [&](size_t a) -> unsigned {
      expr::Expr n =
          expr::op::bind::fname(expr::op::bind::fname(dry.arrays()[a].array));
      for (unsigned i = 0; i < 8 && (expr::isOpX<expr::VARIANT>(n) ||
                                     expr::isOpX<expr::TAG>(n));
           ++i)
        n = n->right();
      if (!expr::isOpX<expr::MLIR_VALUE>(n))
        return 1;
      auto m = mlir::dyn_cast<sea::MemType>(
          expr::getTerm<sea::ValueRef>(n).value.getType());
      return m && m.getLayout() == sea::MemLayout::aligned ? m.getCellUnits()
                                                           : 1;
    };
    plan = expr::planCells(dry, readMap, objs, cellUnits);
    plan->readsInbGap = inbGapReads;
    for (const expr::CellsPlan::Group &g : plan->groups) {
      std::string names, sizes;
      for (unsigned b : g.objects) {
        names += (names.empty() ? "" : "+") + objs[b].name;
        sizes += (sizes.empty() ? "" : "+") + std::to_string(objs[b].size);
      }
      SEA_LOG(logCellsPlan, sea::log::Object)
          .msg("group")
          .kv("array",
              *expr::op::bind::fname(dry.arrays()[g.array].array->first()))
          .kv("obj", names)
          .kv("size", sizes)
          .kv("reads", g.reads)
          .kv("arm-interval", g.readsInterval)
          .kv("full-object", g.readsFull)
          .kv("unknown", g.unknown)
          .kv("indices", g.indices)
          .kv("cells", g.cells)
          .kv("cells-bound", g.cellsBound ? 1 : 0)
          .kv("arms", g.arms)
          .kv("keep", g.keep)
          .kv("other", g.other)
          .kv("cost", g.cost)
          .kv("keep-bits", g.keepBits)
          .kv("cost-bits", g.costBits)
          .kv("mode-count", g.convCount ? "cells" : "address")
          .kv("mode-bits", g.convBits ? "cells" : "address");
    }
  }

  /// `vc.cells-plan`: whether it ran, and why not; then its counters.
  void report(stats::Report &r, Lowered lowered) const {
    if (!asked(planned))
      return;
    r.line("vc.cells-plan").value(text(settled(planned, lowered))).choice();
    if (!ran(planned, lowered))
      return;
    assert(plan && "--ack-cells-plan runs without build()");
    plan->report(r, "vc.cells-plan-");
  }

private:
  const Reason planned;
  std::optional<expr::CellsPlan> plan;
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_CELLSPLANSTEP_H
