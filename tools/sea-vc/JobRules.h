// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- JobRules.h - rules of the jobs and program checks --------*- C++ -*-===//
//
// The conditions on the jobs that ask something else than the program's
// asserts, or ask it in parts: --recover-asserts, --summarize-loops, --check-*,
// --split-asserts (OptionRules.h).
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_JOBRULES_H
#define SEA_VC_TOOL_JOBRULES_H

#include "AssertSelector.h"
#include "GivenOptions.h"
#include "sea/Expr/Smt/LogicGuard.h"

#include "llvm/ADT/StringRef.h"

namespace sea::vcrun {

/// The options of the --check-inb job that are given.
inline std::vector<const llvm::cl::Option *>
checkInbOptions(const GivenOptions &g) {
  std::vector<const llvm::cl::Option *> options;
  for (const llvm::cl::Option *o :
       std::initializer_list<const llvm::cl::Option *>{
           &g.checks.inbDir, &g.checks.inbKeep, &g.checks.inbStatic,
           &g.checks.inbMaxTime, &g.checks.inbRangeFold})
    if (given(*o))
      options.push_back(o);
  return options;
}

/// The errors of \p job (a parts job) with an option that writes one output,
/// which every part would write.
inline RuleErrors sharedOutputs(const GivenOptions &g, llvm::StringRef job) {
  RuleErrors errors;
  if (g.partsJob() != job)
    return errors;
  auto shared = [&](const llvm::cl::Option &option, bool on) {
    if (on)
      errors.push_back(
          ("--" + job + ": --" + option.ArgStr +
           " writes one output that every part would share; run it on a "
           "part instead (the job directory: --check-inb-dir / "
           "--split-asserts-dir, the manifest's argv)")
              .str());
  };
  shared(g.smt2.smt2, g.smt2.smt2);
  // a profile may turn a file off by `false` or `0`; --rewrite-log has a rule
  // of its own, rewrite-log-one-query
  for (const llvm::cl::opt<std::string> *file :
       {&g.lower.printLowered, &g.seamReport.trail, &g.ack.dumpPairs,
        &g.ack.relaxSmt2, &g.split.smt2, &g.encode.modelTrailOut,
        &g.solve.arenaLog, &g.slow.arenaLog}) {
    const std::string name = llvm::StringRef(*file).lower();
    shared(*file, !name.empty() && name != "false" && name != "0");
  }
  return errors;
}

inline constexpr OptionRule jobRules[] = {
    {"recover-asserts-markers",
     [](const GivenOptions &g) {
       return refuse(g.checks.recoverAssertsMarkers && !g.checks.recoverAsserts,
                     "--recover-asserts-markers needs --recover-asserts");
     },
     "vc.recover-asserts-config"},
    {"recover-asserts-needs-lower",
     [](const GivenOptions &g) {
       return refuse(g.checks.recoverAsserts && !g.lower.lower,
                     "--recover-asserts needs --lower (the recovered program "
                     "has one assert per site, not the BMC form)");
     }},
    {"recover-asserts-job",
     [](const GivenOptions &g) {
       return refuse(g.checks.recoverAsserts &&
                         (g.checks.inb || g.checks.align || g.checks.ptrIndex ||
                          g.checks.shadowStart),
                     "--recover-asserts is not with --check-inb, "
                     "--check-align, --check-ptr-index or "
                     "--check-shadow-start: the job drops the program's "
                     "asserts");
     },
     "vc.recover-asserts-job"},
    {"summarize-loops-needs-lower",
     [](const GivenOptions &g) {
       return refuse(g.unroll.summarizeLoops && !g.lower.lower,
                     "--summarize-loops needs --lower (the summarized "
                     "program is lowered like any other)");
     },
     "vc.summarize-loops-config"},
    // jobs whose sat or part answers mean something else, or that rerun
    // the original: not yet with summaries
    {"summarize-loops-job",
     [](const GivenOptions &g) {
       RuleErrors errors;
       const std::pair<bool, const char *> jobs[] = {
           {g.replay.original, "--replay-original"},
           {g.checks.inb, "--check-inb"},
           {g.checks.splitAsserts, "--split-asserts"},
           {g.reach.on(), "--reach"}};
       for (auto [on, name] : jobs)
         if (g.unroll.summarizeLoops && on)
           errors.push_back(std::string("--summarize-loops is not with ") +
                            name +
                            " (a counterexample of the summarized program "
                            "reads fresh values the original does not have)");
       return errors;
     },
     "vc.summarize-loops-job"},
    // an unsat under --seam rests on A-INB, discharged by --check-inb,
    // which has no job for a summarized program yet
    // (docs/design/PureLoops.md, "Summaries: first slice")
    {"summarize-loops-seam",
     [](const GivenOptions &g) {
       return refuse(g.unroll.summarizeLoops && g.seam.seam,
                     "--summarize-loops with --seam: an unsat would rest "
                     "on A-INB, and --check-inb, its discharge, does not "
                     "run on a summarized program yet");
     },
     "summarize.seam"},
    {"check-inb-options-need-check-inb",
     [](const GivenOptions &g) {
       RuleErrors errors;
       // --split-asserts refuses them itself, split-asserts-job
       if (!g.checks.inb && !g.checks.splitAsserts)
         for (const llvm::cl::Option *o : checkInbOptions(g))
           errors.push_back(("--" + o->ArgStr + " needs --check-inb").str());
       return errors;
     }},
    // --split-asserts refuses --check-inb itself, split-asserts-job
    {"check-inb-config",
     [](const GivenOptions &g) {
       return refuse(
           g.checks.inb && !g.checks.splitAsserts &&
               (!g.lower.lower || !g.seam.seam || g.ack.lower != AckMode::Off),
           "--check-inb runs with --lower --seam "
           "--ackermannize=off (the premises of each check's "
           "part are justified by the checks before it; the "
           "Ackermann lowering uses A-INB itself)");
     },
     "vc.check-inb-config"},
    // --ptr-companion=check replaces the property of the query (every
    // split pointer load's guard, not the program's assertions): in a
    // part it would drop the part's bounds check
    {"check-inb-jobs",
     [](const GivenOptions &g) {
       return refuse(g.checks.inb &&
                         (g.checks.align || g.checks.ptrIndex ||
                          g.checks.shadowStart || g.reach.on() ||
                          g.lower.rangeFold == RangeFoldMode::Check ||
                          g.memory.ptrCompanion == CompanionMode::Check),
                     "--check-inb is a job of its own: not with "
                     "--check-align, --check-ptr-index, "
                     "--check-shadow-start, --reach, --range-fold=check "
                     "or --ptr-companion=check");
     },
     "vc.check-jobs"},
    // a part would print its query or its list and give no answer
    {"check-inb-terms",
     [](const GivenOptions &g) {
       return refuse(g.checks.inb && g.smt2.terms,
                     "--check-inb: not with --terms (run it on a part: "
                     "--check-inb-dir, the manifest's argv)");
     }},
    {"check-inb-split-candidates",
     [](const GivenOptions &g) {
       return refuse(g.checks.inb && g.split.candidates,
                     "--check-inb: not with --split-candidates (run it on a "
                     "part: --check-inb-dir, the manifest's argv)");
     }},
    // the parts keep the memory they read as arrays or, with --ro-arrays=uf
    // (the job's default), functions
    {"check-inb-z3-logic",
     [](const GivenOptions &g) {
       std::string why;
       const std::string &logic = g.solve.z3Logic;
       std::optional<solver::LogicTheories> theories;
       if (g.checks.inb && !logic.empty() &&
           g.solve.backend == solver::Backend::Z3 && !given(g.ack.roArrays))
         theories = solver::parseLogic(logic, why);
       return refuse(
           theories && !theories->uf && !theories->arrays,
           "--check-inb: --z3-logic=" + logic +
               " admits neither arrays nor uninterpreted functions, and a part "
               "that reads memory keeps it as one of them (--check-inb needs "
               "--ackermannize=off; --ro-arrays=uf states read-only arrays as "
               "functions): every such part would fail. Use a logic with A or "
               "UF (QF_ABV, QF_UFBV, QF_AUFBV, ALL)");
     },
     "check-inb.z3-logic"},
    {"split-asserts-only-config",
     [](const GivenOptions &g) {
       return refuse(given(g.checks.splitAssertsOnly) && !g.checks.splitAsserts,
                     "--split-asserts-only needs --split-asserts (it selects "
                     "one of its parts)");
     },
     "vc.split-asserts-config"},
    {"split-asserts-options",
     [](const GivenOptions &g) {
       return eachNeeds(g.checks.splitAsserts, "--split-asserts",
                        {used(g.checks.splitAssertsDir),
                         used(g.checks.splitAssertsLog),
                         used(g.checks.splitAssertsMaxTime)});
     },
     "vc.split-asserts-config"},
    {"split-asserts-only-syntax",
     [](const GivenOptions &g) {
       checkinb::AssertSelector selector;
       std::string why;
       const bool bad =
           g.checks.splitAsserts && given(g.checks.splitAssertsOnly) &&
           !checkinb::parseAssertSelector(g.checks.splitAssertsOnly, selector,
                                          why);
       return refuse(bad, "--split-asserts-only='" + g.checks.splitAssertsOnly +
                              "': " + why);
     },
     "vc.split-asserts-only-syntax"},
    {"split-asserts-needs-lower",
     [](const GivenOptions &g) {
       return refuse(g.checks.splitAsserts && !g.lower.lower,
                     "--split-asserts needs --lower (each part is "
                     "lowered, then checked as its own query)");
     },
     "vc.split-asserts-config"},
    {"split-asserts-job",
     [](const GivenOptions &g) {
       RuleErrors errors;
       auto with = [&](bool on, const llvm::Twine &name) {
         if (g.checks.splitAsserts && on)
           errors.push_back(("--split-asserts is not with " + name +
                             ": a job of its own, whose property is not the "
                             "program's asserts, a check the parts do not "
                             "compose, or an option of the --check-inb job "
                             "(docs/design/RecoverAsserts.md)")
                                .str());
       };
       with(g.checks.inb, "--check-inb");
       with(g.checks.align, "--check-align");
       with(g.checks.ptrIndex, "--check-ptr-index");
       with(g.checks.shadowStart, "--check-shadow-start");
       with(g.reach.on(), "--reach");
       with(g.lower.rangeFold == RangeFoldMode::Check, "--range-fold=check");
       with(g.memory.ptrCompanion == CompanionMode::Check,
            "--ptr-companion=check");
       with(g.unroll.checkCuts, "--unroll-check-cuts");
       with(g.replay.original, "--replay-original");
       // the check-inb job's own options, which the split does not read; with
       // --check-inb itself, its error is enough
       if (!g.checks.inb)
         for (const llvm::cl::Option *o : checkInbOptions(g))
           with(true, "--" + o->ArgStr);
       return errors;
     },
     "vc.split-asserts-job"},
    // as check-inb-terms and check-inb-split-candidates
    {"split-asserts-terms",
     [](const GivenOptions &g) {
       return refuse(g.checks.splitAsserts && g.smt2.terms,
                     "--split-asserts: not with --terms (run it on a part: "
                     "--split-asserts-dir, the manifest's argv)");
     }},
    {"split-asserts-split-candidates",
     [](const GivenOptions &g) {
       return refuse(g.checks.splitAsserts && g.split.candidates,
                     "--split-asserts: not with --split-candidates (run it on "
                     "a part: --split-asserts-dir, the manifest's argv)");
     }},
    // an output of the whole run: every part would write it
    {"check-inb-shared-output",
     [](const GivenOptions &g) { return sharedOutputs(g, "check-inb"); },
     "check-inb.unsupported"},
    {"split-asserts-shared-output",
     [](const GivenOptions &g) { return sharedOutputs(g, "split-asserts"); },
     "split-asserts.unsupported"},
    // each part numbers its values and blocks itself (and uniques NameLoc names
    // among its own values), so a value or block name may select different
    // values in two parts. A position or a site means the same in every part
    {"parts-split-name",
     [](const GivenOptions &g) {
       RuleErrors errors;
       for (const auto *sels : {&g.split.values, &g.split.leaves})
         for (const std::string &sel : *sels)
           if (!g.partsJob().empty() &&
               (llvm::StringRef(sel).starts_with("%") ||
                llvm::StringRef(sel).starts_with("^")))
             errors.push_back(
                 "split selector '" + sel + "': under --" + g.partsJob().str() +
                 " each part numbers its values and blocks itself, so a "
                 "name may select different values in two parts; select "
                 "by @<file>:<line>[:<col>] or nd.<site>, which mean the "
                 "same in every part (docs/design/Split.md, \"Finding "
                 "targets\")");
       return errors;
     },
     "vc.split-job-name"},
    {"abstract-in-lower",
     [](const GivenOptions &g) {
       return refuse(!g.checks.abstractIn.empty() && g.lower.lower,
                     "--abstract-in: for a --split-asserts part, a lowered "
                     "program (not with --lower)");
     },
     "vc.abstract-in"},
    // the classification it serves is --seam's with its premises
    {"abstract-in-seam",
     [](const GivenOptions &g) {
       return refuse(!g.checks.abstractIn.empty() &&
                         (!g.seam.seam || !g.seam.premises),
                     "--abstract-in: only with --seam and its premises on (the "
                     "replay failure it classifies is theirs)");
     },
     "vc.abstract-in"},
    {"range-fold-check-job",
     [](const GivenOptions &g) {
       return refuse(
           g.lower.rangeFold == RangeFoldMode::Check &&
               (g.checks.align || g.checks.ptrIndex || g.checks.shadowStart),
           "--range-fold=check is a job of its own (each check "
           "job drops the program's asserts): run one at a time");
     },
     "vc.check-jobs"},
    {"check-jobs",
     [](const GivenOptions &g) {
       return refuse(int(g.checks.align) + int(g.checks.ptrIndex) +
                             int(g.checks.shadowStart) >
                         1,
                     "--check-align, --check-ptr-index and "
                     "--check-shadow-start are separate jobs (each drops the "
                     "program's asserts): run one at a time");
     },
     "vc.check-jobs"},
    // without the lowering the answer would be that of the program's asserts
    {"check-jobs-need-lower",
     [](const GivenOptions &g) {
       return eachNeeds(g.lower.lower,
                        "--lower (the job instruments the program in the "
                        "lowering)",
                        {used(g.checks.align), used(g.checks.ptrIndex)});
     }},
    {"check-shadow-start-needs-lower",
     [](const GivenOptions &g) {
       return refuse(
           g.checks.shadowStart && !g.lower.lower,
           "--check-shadow-start needs --lower (the job instruments the "
           "program in the lowering)");
     }},
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_JOBRULES_H
