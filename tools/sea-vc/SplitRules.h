// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- SplitRules.h - rules of the case splitting ---------------*- C++ -*-===//
//
// The conditions on --split* (sea/VC/Split.h; OptionRules.h).
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_SPLITRULES_H
#define SEA_VC_TOOL_SPLITRULES_H

#include "GivenOptions.h"

namespace sea::vcrun {

inline constexpr OptionRule splitRules[] = {
    {"split-candidates-parts",
     [](const GivenOptions &g) {
       return refuse(g.split.candidates && g.split.parts(),
                     "--split-candidates lists split targets without solving: "
                     "not with --split, --split-leaves or --split-auto");
     }},
    {"split-candidates-query",
     [](const GivenOptions &g) {
       return refuse(g.split.candidates && (g.smt2.queryOut() || g.reach.on() ||
                                            g.memory.lambda()),
                     "--split-candidates: not with --smt2, --terms, --reach or "
                     "--mem=lambda");
     }},
    {"split-candidates-needs-seam",
     [](const GivenOptions &g) {
       return refuse(g.split.candidates && !g.seam.seam,
                     "--split-candidates ranks SeaM's open alias questions: "
                     "needs --seam");
     }},
    {"split-candidates-options",
     [](const GivenOptions &g) {
       return refuse(g.split.candidates && !g.split.parts() &&
                         (given(g.split.maxParts) || given(g.split.check) ||
                          given(g.split.checkRlimit) ||
                          given(g.split.stopOnSat) || !g.split.smt2.empty()),
                     "--split-candidates splits nothing: --split-max-parts, "
                     "--split-check, --split-check-rlimit, --split-stop-on-sat "
                     "and --split-smt2 need --split, --split-leaves or "
                     "--split-auto");
     }},
    // they run after a solve, which --split-candidates never reaches
    {"split-candidates-checks",
     [](const GivenOptions &g) {
       return refuse(g.split.candidates &&
                         (g.seamCheck.checkOn() || g.seamCheck.auditOn()),
                     "--split-candidates solves nothing: not with --seam-check "
                     "or --eq-audit");
     }},
    {"split-candidates-max",
     [](const GivenOptions &g) {
       return refuse(!g.split.candidates && given(g.split.candidatesMax),
                     "--split-candidates-max needs --split-candidates");
     }},
    {"split-options-need-split",
     [](const GivenOptions &g) {
       return refuse(
           !g.split.parts() && !g.split.candidates &&
               (given(g.split.maxParts) || given(g.split.maxPaths) ||
                given(g.split.check) || given(g.split.checkRlimit) ||
                given(g.split.stopOnSat) || !g.split.smt2.empty()),
           "--split-max-parts, --split-max-paths, --split-check, "
           "--split-check-rlimit, --split-stop-on-sat and --split-smt2 "
           "need --split, --split-leaves or --split-auto "
           "(--split-max-paths: or --split-candidates)");
     }},
    {"split-query",
     [](const GivenOptions &g) {
       return refuse(
           g.split.parts() &&
               (g.smt2.queryOut() || g.reach.on() || g.memory.lambda()),
           "--split, --split-leaves and --split-auto: not with --smt2 "
           "(use --split-smt2), --reach or --mem=lambda (nor --terms)");
     }},
    {"split-check-rlimit-needs-check",
     [](const GivenOptions &g) {
       return eachNeeds(!g.split.parts() || g.split.check, "--split-check",
                        {used(g.split.checkRlimit)});
     }},
    {"split-plant-needs-split",
     [](const GivenOptions &g) {
       return eachNeeds(g.split.parts(),
                        "--split, --split-leaves or --split-auto",
                        {used(g.split.plant)});
     }},
    {"split-plant-value",
     [](const GivenOptions &g) {
       return refuse(g.split.parts() && !g.split.plant.empty() &&
                         g.split.plant != "drop-case" &&
                         g.split.plant != "wrong-value",
                     "--x-split-plant: drop-case or wrong-value");
     }},
    {"split-auto-needs-seam",
     [](const GivenOptions &g) {
       return refuse(
           g.split.pick && !g.seam.seam,
           "--split-auto ranks SeaM's open alias questions: needs --seam");
     }},
    {"split-max-parts-value",
     [](const GivenOptions &g) {
       return refuse(g.split.parts() && !g.split.maxParts,
                     "--split-max-parts must be at least 1");
     }},
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_SPLITRULES_H
