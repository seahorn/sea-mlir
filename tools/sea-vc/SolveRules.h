// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- SolveRules.h - rules of the solver and its limits --------*- C++ -*-===//
//
// The conditions on the options of the solver, the printed query, the memory
// limits and the measurements (OptionRules.h).
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_SOLVERULES_H
#define SEA_VC_TOOL_SOLVERULES_H

#include "GivenOptions.h"
#include "sea/Expr/Arena/ArenaCompare.hh"
#include "sea/Expr/Arena/DagScheduler.hh"
#include "sea/Expr/Smt/LogicGuard.h"
#include "sea/Support/Log.h"

#include "llvm/ADT/STLExtras.h"

namespace sea::vcrun {

/// An error \p what + the entry for each of \p entries that is not key=value.
inline RuleErrors wantKeyValue(llvm::ArrayRef<std::string> entries,
                               llvm::StringRef what) {
  RuleErrors errors;
  for (const std::string &kv : entries) {
    auto [k, v] = llvm::StringRef(kv).split('=');
    if (k.empty() || v.empty())
      errors.push_back((what + " wants key=value, got '" + kv + "'").str());
  }
  return errors;
}

inline constexpr OptionRule solveRules[] = {
    // files written as they are: their lines are no records, or (the log, a
    // stream of its own) land inside one. The other files refuse `-` in every
    // format, or are names made from a prefix
    {"output-file-stdout-jsonl",
     [](const GivenOptions &g) {
       RuleErrors errors;
       if (g.output.format != out::Format::Jsonl)
         return errors;
       auto refuseStdout = [&](llvm::StringRef name, llvm::StringRef file) {
         if (file == "-")
           errors.push_back(("--" + name +
                             "=- with --format=jsonl: stdout is the jsonl "
                             "output; name a file")
                                .str());
       };
       for (const llvm::cl::opt<std::string> *file :
            {&g.lower.placeOut, &g.unroll.loopsOut, &g.seamReport.trail,
             &g.ack.dumpPairs, &g.ack.relaxSmt2})
         refuseStdout(file->ArgStr, file->getValue());
       refuseStdout("log-file", log::optionFile());
       return errors;
     }},
    {"yices-key-value",
     [](const GivenOptions &g) {
       RuleErrors errors =
           wantKeyValue(g.solve.yicesParams, "--yices-param / --yices-config");
       llvm::append_range(
           errors,
           wantKeyValue(g.solve.yicesConfig, "--yices-param / --yices-config"));
       return errors;
     }},
    {"z3-key-value",
     [](const GivenOptions &g) {
       return wantKeyValue(g.solve.z3Params, "--z3-param");
     }},
    {"z3-aig-max-memory-twice",
     [](const GivenOptions &g) {
       const bool twice =
           llvm::any_of(g.solve.z3Params, [](const std::string &kv) {
             return z3ParamName(kv) == "tactic.qfbv.aig.max_memory";
           });
       return refuse(given(g.solve.z3AigMaxMemory) && twice,
                     "--z3-aig-max-memory and --z3-param="
                     "tactic.qfbv.aig.max_memory set one parameter: give "
                     "one");
     },
     "smt.z3-param"},
    {"smt2-dialect-solver",
     [](const GivenOptions &g) {
       return refuse(given(g.smt2.dialect) && !g.solve.z3Family(),
                     "--smt2-dialect needs --solver=z3 or arena (z3's printer; "
                     "Bitwuzla prints its own query)");
     }},
    {"smt2-dialect-needs-query",
     [](const GivenOptions &g) {
       return eachNeeds(g.smt2.smt2 || !g.split.smt2.empty() ||
                            !g.ack.relaxSmt2.empty(),
                        "--smt2, --split-smt2 or --ack-relax-smt2",
                        {anyValue(g.smt2.dialect)});
     }},
    {"terms-arrays-needs-terms",
     [](const GivenOptions &g) {
       return eachNeeds(g.smt2.terms, "--terms", {used(g.smt2.termsArrays)});
     }},
    {"vcgen-only-query",
     [](const GivenOptions &g) {
       return refuse(g.smt2.vcgenOnly && g.smt2.queryOut(),
                     "--vcgen-only runs no solver; --smt2 / --terms print the "
                     "solver's query: use one");
     }},
    {"smt2-terms",
     [](const GivenOptions &g) {
       return refuse(g.smt2.smt2 && g.smt2.terms,
                     "--smt2 and --terms both print the query: use one");
     }},
    {"z3-logic-solver",
     [](const GivenOptions &g) {
       return refuse(!g.solve.z3Logic.empty() &&
                         g.solve.backend != solver::Backend::Z3,
                     "--z3-logic needs --solver=z3");
     }},
    // the names the logic guard has a table for (LogicGuard.h): any other
    // is refused, since the guard could not check the query against it
    {"z3-logic-name",
     [](const GivenOptions &g) {
       std::string why;
       const bool unknown = !g.solve.z3Logic.empty() &&
                            g.solve.backend == solver::Backend::Z3 &&
                            !solver::parseLogic(g.solve.z3Logic, why);
       return refuse(unknown, "--z3-logic: unknown logic '" + g.solve.z3Logic +
                                  "': " + why);
     }},
    {"arena-options-solver",
     [](const GivenOptions &g) {
       return refuse(g.solve.backend != solver::Backend::Arena &&
                         (given(g.solve.arenaEffort) ||
                          given(g.solve.arenaDropDefs) ||
                          !g.solve.arenaLog.empty()),
                     "--arena-effort, --arena-drop-defs and --arena-log need "
                     "--solver=arena");
     }},
    {"arena-effort-value",
     [](const GivenOptions &g) {
       return refuse(
           g.solve.arenaEffort != "full" && g.solve.arenaEffort != "fast",
           "--arena-effort: full or fast, not '" + g.solve.arenaEffort + "'");
     }},
    {"mem-limit-plant",
     [](const GivenOptions &g) {
       return refuse(g.memLimit.plant && !g.memLimit.limit,
                     "--mem-limit-plant needs --mem-limit");
     }},
    {"mem-limit-plant-phase",
     [](const GivenOptions &g) {
       return refuse(!g.memLimit.plantPhase.empty() && !g.memLimit.limit,
                     "--mem-limit-plant-phase needs --mem-limit");
     }},
    {"mem-limit-plant-kind",
     [](const GivenOptions &g) {
       return eachNeeds(
           g.memLimit.plant || !g.memLimit.plantPhase.empty(),
           "--mem-limit-plant or --mem-limit-plant-phase",
           {used(g.memLimit.plantLlvm), used(g.memLimit.plantFault),
            used(g.memLimit.plantFaultLeft), used(g.memLimit.plantYices),
            used(g.memLimit.plantCrash)});
     }},
    {"mem-limit-plant-replay",
     [](const GivenOptions &g) {
       return eachNeeds(g.memLimit.limit, "--mem-limit",
                        {used(g.memLimit.plantReplay)});
     }},
    // the report is entered again through the fault handler only when it
    // runs outside it (Yices's callback): inside it SIGSEGV is blocked
    // (--mem-limit-plant-fault), and with address space left the fault is a
    // crash
    {"mem-limit-plant-hit-fault",
     [](const GivenOptions &g) {
       return refuse(g.memLimit.plantHitFault &&
                         (!g.memLimit.limit || !g.memLimit.plantYices),
                     "--mem-limit-plant-hit-fault needs --mem-limit and "
                     "--mem-limit-plant-yices");
     }},
    // --mem-trace-interval, --mem-top, --mem-watch-step and --progress-interval
    // are not refused without --mem-trace, a budget or --progress: SEA_LOG
    // turns their logs on too, and the rules do not read it
    {"mem-trace-interval-value",
     [](const GivenOptions &g) {
       return refuse(g.watch.traceInterval < 0,
                     "--mem-trace-interval: a number of seconds >= 0");
     }},
    {"mem-watch-step-value",
     [](const GivenOptions &g) {
       return refuse(g.watch.step == 0, "--mem-watch-step: a number > 0");
     }},
    {"ite-stats-split",
     [](const GivenOptions &g) {
       return refuse(
           g.slow.iteStats && g.split.parts(),
           "--ite-stats reports one encoding: not with --split, "
           "--split-leaves or --split-auto (each part is an encoding)");
     }},
    {"ite-stats-max",
     [](const GivenOptions &g) {
       return refuse(!g.slow.iteStats && given(g.slow.iteStatsMax),
                     "--ite-stats-max needs --ite-stats");
     }},
    {"arena-policy-value",
     [](const GivenOptions &g) {
       expr::arena::rw::Policy policy;
       return refuse(!expr::arena::rw::parsePolicy(g.slow.arenaPolicy, policy),
                     "--x-arena-policy: unknown policy '" + g.slow.arenaPolicy +
                         "'");
     }},
    {"arena-ties-value",
     [](const GivenOptions &g) {
       expr::arena::rw::SchedTuning tuning;
       return refuse(!expr::arena::rw::parseTies(g.slow.arenaTies, tuning.ties),
                     "--x-arena-ties: unknown order '" + g.slow.arenaTies +
                         "'");
     }},
    {"arena-defer-value",
     [](const GivenOptions &g) {
       return refuse(g.slow.arenaDefer > expr::arena::rw::Rewriter::kMaxDefer,
                     "--x-arena-defer: 0, 1 or 2");
     }},
    {"arena-dumps-value",
     [](const GivenOptions &g) {
       expr::arena::LogFiles files;
       return refuse(!expr::arena::parseLogDumps(g.slow.arenaDumps, files),
                     "--x-arena-dumps: a list of terms and smt2, not '" +
                         g.slow.arenaDumps + "'");
     }},
    {"arena-log-input-ref-terms",
     [](const GivenOptions &g) {
       expr::arena::LogFiles files;
       return refuse(
           g.slow.arenaLogInputRef &&
               expr::arena::parseLogDumps(g.slow.arenaDumps, files) &&
               !files.terms,
           "--x-arena-log-input-ref needs --x-arena-dumps with terms");
     }},
    {"arena-dumps-log",
     [](const GivenOptions &g) {
       return refuse((given(g.slow.arenaDumps) || g.slow.arenaLogInputRef) &&
                         g.slow.arenaLog.empty(),
                     "--x-arena-dumps and --x-arena-log-input-ref need "
                     "--x-arena-log");
     }},
    {"arena-log-compare",
     [](const GivenOptions &g) {
       return refuse(!g.slow.arenaLog.empty() && !g.slow.arenaCompare,
                     "--x-arena-log needs --x-arena-compare");
     }},
    {"arena-policy-compare",
     [](const GivenOptions &g) {
       return refuse(given(g.slow.arenaPolicy) && !g.slow.arenaCompare,
                     "--x-arena-policy needs --x-arena-compare");
     }},
    {"arena-ties-dag",
     [](const GivenOptions &g) {
       return eachNeeds(!g.slow.arenaCompare || g.slow.arenaPolicy == "dag",
                        "--x-arena-policy=dag", {anyValue(g.slow.arenaTies)});
     }},
    {"arena-tuning-compare",
     [](const GivenOptions &g) {
       return refuse((given(g.slow.arenaNoRevisit) ||
                      given(g.slow.arenaNoFanoutRevisit) ||
                      given(g.slow.arenaNoLookahead) ||
                      given(g.slow.arenaNoGroupFixpoint) ||
                      given(g.slow.arenaDefer) || given(g.slow.arenaTies)) &&
                         !g.slow.arenaCompare,
                     "--x-arena-no-revisit, --x-arena-no-fanout-revisit, "
                     "--x-arena-no-lookahead, --x-arena-no-group-fixpoint, "
                     "--x-arena-defer and --x-arena-ties need "
                     "--x-arena-compare");
     }},
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_SOLVERULES_H
