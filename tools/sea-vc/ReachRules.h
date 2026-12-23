// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- ReachRules.h - rules of the reachability queries ---------*- C++ -*-===//
//
// The conditions on --reach and its options (OptionRules.h). Without --reach
// its options get one error, reach-options-need-reach or
// reach-only-needs-reach, not also those of the rules between them.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_REACHRULES_H
#define SEA_VC_TOOL_REACHRULES_H

#include "AssertSelector.h"
#include "GivenOptions.h"

namespace sea::vcrun {

inline constexpr OptionRule reachRules[] = {
    {"reach-kinds",
     [](const GivenOptions &g) {
       ReachKinds kinds;
       std::string error;
       const bool parsed = g.reach.parseKinds(kinds, error);
       return refuse(!parsed, "--reach: " + error);
     }},
    {"reach-only-needs-reach",
     [](const GivenOptions &g) {
       return refuse(!g.reach.on() && !g.reach.only.empty(),
                     "--reach-only needs --reach");
     }},
    {"reach-options-need-reach",
     [](const GivenOptions &g) {
       return refuse(!g.reach.on() &&
                         (g.reach.rlimit || !g.reach.witness.empty() ||
                          given(g.reach.incremental) ||
                          !g.reach.corpus.empty() || given(g.reach.modelRuns) ||
                          given(g.reach.order) || g.reach.fuzz ||
                          given(g.reach.seed) || !g.reach.programs.empty() ||
                          given(g.reach.query) || g.reach.keepSites ||
                          g.reach.failures || g.reach.foldFacts),
                     "--reach-rlimit, --reach-witness, --reach-incremental, "
                     "--reach-model-runs, --reach-order, --reach-corpus, "
                     "--reach-fuzz, --reach-seed, --reach-programs, "
                     "--reach-query, --reach-keep-sites, --reach-failures and "
                     "--reach-fold-facts need --reach");
     }},
    {"reach-plant-needs-reach",
     [](const GivenOptions &g) {
       return eachNeeds(g.reach.on(), "--reach", {used(g.reach.plant)});
     }},
    {"reach-plant-value",
     [](const GivenOptions &g) {
       return refuse(g.reach.on() && !g.reach.plant.empty() &&
                         g.reach.plant != "skip-assumes" &&
                         g.reach.plant != "block-last" &&
                         g.reach.plant != "mismatch",
                     "--x-reach-plant: skip-assumes, block-last or mismatch");
     }},
    {"reach-fold-facts-needs-lower",
     [](const GivenOptions &g) {
       return refuse(g.reach.on() && g.reach.foldFacts && !g.lower.lower,
                     "--reach-fold-facts needs --lower");
     }},
    {"reach-query-runs",
     [](const GivenOptions &g) {
       return refuse(g.reach.on() && !g.reach.query && g.reach.corpus.empty() &&
                         !g.reach.fuzz,
                     "--reach-query=false decides by runs only: give "
                     "--reach-corpus or --reach-fuzz");
     }},
    {"reach-seed-fuzz",
     [](const GivenOptions &g) {
       return refuse(g.reach.on() && given(g.reach.seed) && !g.reach.fuzz,
                     "--reach-seed is the seed of --reach-fuzz");
     }},
    {"reach-programs-only",
     [](const GivenOptions &g) {
       return refuse(g.reach.on() && !g.reach.programs.empty() &&
                         (!g.reach.corpus.empty() || g.reach.fuzz ||
                          !g.reach.witness.empty() || g.reach.rlimit ||
                          given(g.reach.incremental) || given(g.reach.query)),
                     "--reach-programs writes the R_T programs and exits: not "
                     "with --reach-corpus, --reach-fuzz, --reach-witness, "
                     "--reach-rlimit, --reach-incremental or --reach-query");
     }},
    {"reach-own-queries",
     [](const GivenOptions &g) {
       return refuse(
           g.reach.on() && (g.smt2.queryOut() || g.smt2.vcgenOnly),
           "--reach runs its own queries: not with --smt2, --terms or "
           "--vcgen-only");
     }},
    {"reach-sink-assumes",
     [](const GivenOptions &g) {
       return refuse(g.reach.on() && g.lower.sinkAssumes,
                     "--reach: --sink-assumes moves every assume before the "
                     "assertion, which changes what reaches a target");
     }},
    {"reach-companion",
     [](const GivenOptions &g) {
       return refuse(g.reach.on() &&
                         (g.memory.ptrCompanion == CompanionMode::Assume ||
                          g.memory.ptrCompanion == CompanionMode::Check),
                     "--reach: --ptr-companion=assume|check is not supported "
                     "(use exact or off)");
     }},
    {"reach-rlimit-solver",
     [](const GivenOptions &g) {
       return refuse(g.reach.on() && g.reach.rlimit && !g.solve.z3Family(),
                     "--reach-rlimit is a z3 limit (--solver=z3 or arena)");
     }},
    {"reach-only-syntax",
     [](const GivenOptions &g) {
       RuleErrors errors;
       if (g.reach.on())
         for (const std::string &text : g.reach.only) {
           checkinb::AssertSelector selector;
           std::string why;
           if (!checkinb::parseAssertSelector(text, selector, why,
                                              checkinb::SelectorKeys::Reach))
             errors.push_back("--reach-only='" + text + "': " + why);
         }
       return errors;
     },
     "vc.reach-only-syntax"},
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_REACHRULES_H
