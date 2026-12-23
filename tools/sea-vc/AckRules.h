// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- AckRules.h - rules of the Ackermann lowering -------------*- C++ -*-===//
//
// The conditions on the options of the Ackermann lowering and of the narrowing
// of its comparisons (OptionRules.h).
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_ACKRULES_H
#define SEA_VC_TOOL_ACKRULES_H

#include "GivenOptions.h"

#include "llvm/ADT/STLExtras.h"

namespace sea::vcrun {

inline constexpr OptionRule ackRules[] = {
    {"narrow-check-needs-offsets",
     [](const GivenOptions &g) {
       return needs(g.narrow.check, g.narrow.offsets);
     }},
    // --seam-check checks the narrowed indices too
    {"narrow-check-rlimit",
     [](const GivenOptions &g) {
       return eachNeeds(
           g.narrow.check || (g.narrow.offsets && g.seamCheck.checkOn()),
           "--narrow-check (or --narrow-offsets with --seam-check)",
           {used(g.narrow.checkRlimit)});
     }},
    {"decider-limits",
     [](const GivenOptions &g) {
       return eachNeeds(
           g.ack.decider, "--ack-decider",
           {used(g.ack.deciderLeaves), used(g.ack.deciderLeafPairs)});
     }},
    // lowersQuery (AckLowering.h) on what the command line decides. The parts
    // of a job have a rule of their own, sharedOutputs
    {"dump-pairs-lowering",
     [](const GivenOptions &g) {
       const bool never = g.ack.lower == AckMode::Off ||
                          (g.ack.lower == AckMode::Auto &&
                           g.solve.backend == solver::Backend::Bitwuzla);
       return eachNeeds(!never || !g.partsJob().empty(),
                        "the Ackermann lowering, which does not run with "
                        "--ackermannize=off, nor by default with "
                        "--solver=bitwuzla",
                        {used(g.ack.dumpPairs)});
     }},
    {"own-needs-seam",
     [](const GivenOptions &g) {
       return needs(g.ack.own, g.seam.seam,
                    "it rests on A-INB and A-OWN of the accesses SeaM records");
     }},
    {"arm-needs-seam",
     [](const GivenOptions &g) {
       return needs(g.ack.arm, g.seam.seam,
                    "its maps are those of the accesses SeaM records");
     }},
    {"cells-plan-needs-seam",
     [](const GivenOptions &g) {
       return needs(g.ack.cellsPlan, g.seam.seam,
                    "its objects are those of the accesses SeaM records");
     }},
    {"relax-selector",
     [](const GivenOptions &g) {
       std::string error;
       return refuse(g.ack.relaxGiven() && !g.ack.relaxSelector(error), error);
     }},
    {"relax-solves",
     [](const GivenOptions &g) {
       return refuse(
           g.ack.relaxGiven() &&
               (g.smt2.queryOut() || g.smt2.vcgenOnly || g.reach.on()),
           "--ack-relax solves the query in rounds: not with --smt2, "
           "--terms, --vcgen-only or --reach (--ack-relax-smt2 writes the last "
           "round's query)");
     }},
    // a context in one-shot mode takes no assertion after a check
    {"relax-incremental-one-shot",
     [](const GivenOptions &g) {
       return refuse(g.ack.relaxGiven() &&
                         g.ack.relaxMode == AckRelaxMode::Incremental &&
                         g.solve.backend == solver::Backend::Yices &&
                         llvm::is_contained(g.solve.yicesConfig,
                                            std::string("mode=one-shot")),
                     "--ack-relax-mode=incremental asserts after a check: not "
                     "with --yices-config mode=one-shot");
     }},
    {"relax-parameters",
     [](const GivenOptions &g) {
       return refuse(!g.ack.relaxGiven() &&
                         (given(g.ack.relaxRounds) ||
                          !g.ack.relaxSmt2.empty() || given(g.ack.relaxMode)),
                     "--ack-relax-rounds, --ack-relax-mode and "
                     "--ack-relax-smt2 need --ack-relax");
     }},
    {"relax-test-expire-needs-relax",
     [](const GivenOptions &g) {
       return eachNeeds(g.ack.relaxGiven(), "--ack-relax",
                        {used(g.ack.relaxTestExpire)});
     }},
    {"narrow-needs-seam",
     [](const GivenOptions &g) {
       return needs(g.narrow.offsets, g.seam.seam,
                    "it rests on A-INB of the accesses SeaM records");
     }},
    {"narrow-seam-words",
     [](const GivenOptions &g) {
       return refuse(g.narrow.offsets && g.seam.words != WordsMode::Off,
                     "--narrow-offsets does not support --seam-words (the "
                     "words boundary records no read addresses)");
     }},
    {"relax-split",
     [](const GivenOptions &g) {
       return refuse(g.ack.relaxGiven() &&
                         (g.split.parts() || g.split.candidates),
                     "--ack-relax: not with --split, --split-leaves, "
                     "--split-auto or --split-candidates");
     }},
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_ACKRULES_H
