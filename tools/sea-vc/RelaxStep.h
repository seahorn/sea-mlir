// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- RelaxStep.h - --ack-relax as a step of a run -------------*- C++ -*-===//
//
// RelaxStep (docs/design/Ackermann.md, "Lazy constraints"): the constraints of
// the lowering are candidates, and the query is solved in rounds that add
// those a model breaks. The step follows the parts of a round's query through
// the rewrites after the lowering, solves the rounds, and prints the
// `vc.ack-relax*` lines. The loop over an abstract solve is
// expr::runAckRelax.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_RELAXSTEP_H
#define SEA_VC_TOOL_RELAXSTEP_H

#include "AckPlan.h"
#include "sea/Expr/AckRelax.hh"
#include "sea/Expr/Ackermann.hh"
#include "sea/Expr/Smt/Smt2Dialect.hh"
#include "sea/Expr/Smt/Solver.hh"
#include "sea/Expr/Smt/SolverFactory.h"
#include "sea/Support/Diag.h"
#include "sea/Support/Stats.h"
#include "sea/Support/Timer.h"
#include "sea/Support/WriteFile.h"

#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/Twine.h"
#include "llvm/Support/FormatVariadic.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace sea::vcrun {

class RelaxStep {
public:
  /// \p planned: AckPlan::relax.
  RelaxStep(const Checked<AckOptions> &options, Reason planned)
      : options(options), planned(planned) {
    std::string error; // a given selector has none: a rule
    if (auto s = options->relaxSelector(error))
      selector = *s;
  }

  /// Makes \p lowering record its constraints, the candidates. \p lowering
  /// outlives the step's use.
  void apply(expr::Ackermannizer &lowering, Lowered lowered) {
    if (ran(planned, lowered)) {
      lowering.recordConstraints(true);
      ack = &lowering;
    } else if (asked(planned) && !options->relaxSmt2.empty()) {
      diag::warn("vc.ack-relax-off",
                 "--ack-relax-smt2: no file written (the query is not "
                 "Ackermann-lowered)");
    }
  }

  /// The parts a round's query is made of, from the lowered query: the body,
  /// each candidate's conjunct and, once named, the definitions of the sums
  /// (all of them: the names are made once, on the whole query). Nothing
  /// here and in rename() when the step does not run.
  void start(const expr::Expr &lowered) {
    if (!ack)
      return;
    rounds = expr::AckRelaxQuery::of(*ack, lowered);
    whole = lowered;
  }

  /// Follows a rewrite of the whole query, to \p rewritten; \p image: its map
  /// of nodes. False: the rewrite is not of the form AckRelaxQuery::rename
  /// needs (a bug).
  bool rename(llvm::function_ref<expr::Expr(const expr::Expr &)> image,
              const expr::Expr &rewritten) {
    if (!ack)
      return true;
    const expr::Expr before = std::exchange(whole, rewritten);
    return rounds.rename(image, before, rewritten);
  }

  /// With every candidate kept, a round's query is \p query (one node); true
  /// when the step does not run.
  bool allCandidatesMake(const expr::Expr &query) const {
    return !ack ||
           rounds.build(std::vector<bool>(rounds.facts.size(), true)) == query;
  }

  /// `vc.ack-relax`: whether it runs, over how many candidates.
  void report(stats::Report &r, Lowered lowered) const {
    if (!asked(planned))
      return;
    const bool runs = ran(planned, lowered);
    r.line("vc.ack-relax")
        .value(runs ? selector.str() : text(settled(planned, lowered)).str())
        .choice();
    if (runs)
      r.line("vc.ack-relax-candidates").value(rounds.facts.size());
  }

  struct Solved {
    solver::SolverResult result = solver::SolverResult::UNKNOWN;
    /// the time of the solve that decided
    std::optional<double> decidingSec;
    /// --timeout of the whole loop expired
    bool timedOut = false;
  };

  /// Solves \p query in rounds (a fresh solver each, or one), then, if they
  /// give no answer, as a whole. \p timeout: --timeout in seconds, of the whole
  /// loop (0: none), on \p clock; \p makeSolver: with the limits of the
  /// verdict and that timeout in ms (0: the run's). \p solver has \p query,
  /// and becomes the solver of the answer. None: an error, reported.
  std::optional<Solved> solve(
      const expr::Expr &query, solver::Backend backend, unsigned timeout,
      const Stopwatch &clock,
      llvm::function_ref<std::unique_ptr<solver::Solver>(unsigned)> makeSolver,
      std::unique_ptr<solver::Solver> &solver) {
    Solved r;
    Stopwatch relaxClock;
    std::unique_ptr<solver::Solver> last;
    bool addFailed = false;
    // --timeout bounds the whole loop: each solve gets what is left
    unsigned solvesDone = 0;
    auto leftMs = [&]() -> unsigned {
      const double left = timeout * 1000.0 - clock.seconds() * 1000;
      return left < 1 ? 1 : unsigned(left);
    };
    // an unknown round that ran to its own deadline (z3 can stop just
    // before the loop's budget is gone) is a timeout
    bool roundTimedOut = false;
    auto expired = [&]() {
      if (roundTimedOut)
        return true;
      if (options->relaxTestExpire && solvesDone >= options->relaxTestExpire)
        return true;
      return timeout && clock.seconds() >= timeout;
    };
    // incremental: the candidates asserted into `last` so far; z3's counts
    // before this check (rlimit: of the context, over every check;
    // conflicts: of z3's incremental solver, over its checks)
    std::vector<bool> asserted;
    unsigned incChecks = 0;
    uint64_t incRlimit = 0, incConflicts = 0;
    // the effort of the check `s` just ran (fresh: the solver's own;
    // incremental: this check's share of z3's running counts)
    auto effort = [&](solver::Solver &s, expr::AckRelaxRound &rd) {
      rd.conflicts = s.conflicts();
      rd.rlimit = s.rlimit_count();
      if (!incremental || backend != solver::Backend::Z3)
        return;
      // z3's combined solver: the first check runs the logic's tactic
      // (its statistics are that check's); a check after more
      // assertions runs z3's incremental solver, whose statistics
      // accumulate over its checks: `conflicts` of the SMT core, or `sat
      // conflicts` of the incremental SAT solver (z3's
      // combined_solver.cpp, smt_strategic_solver.cpp)
      if (rd.rlimit) {
        uint64_t now = *rd.rlimit;
        rd.rlimit = now >= incRlimit ? now - incRlimit : now;
        incRlimit = now;
      }
      if (incChecks++ == 0) {
        rd.engine = "tactic";
        return;
      }
      // any `sat ` statistic: z3 drops a zero count, so `sat conflicts`
      // is missing on a check without conflicts
      rd.engine = s.statistic("conflicts")         ? "smt"
                  : s.has_statistic_prefix("sat ") ? "sat"
                                                   : "incremental";
      if (rd.conflicts) {
        uint64_t now = *rd.conflicts;
        rd.conflicts = now >= incConflicts ? now - incConflicts : now;
        incConflicts = now;
      }
    };
    outcome = expr::runAckRelax(
        rounds.facts.size(), selector, options->relaxRounds,
        [&](const std::vector<bool> &keep, std::vector<size_t> &broken) {
          expr::AckRelaxRound rd;
          ++solvesDone;
          const double roundEnd =
              clock.seconds() + (timeout ? leftMs() / 1000.0 : 0);
          if (!incremental || !last) {
            auto s = makeSolver(timeout ? leftMs() : 0);
            if (!s || !s->add(rounds.build(keep))) {
              addFailed = true;
              return rd; // unknown: ends the loop
            }
            last = std::move(s);
            asserted = keep;
          } else {
            // the candidates that joined K since the last check
            for (size_t i = 0; i < keep.size(); ++i)
              if (keep[i] && !asserted[i]) {
                if (!last->add(rounds.facts[i])) {
                  addFailed = true;
                  return rd;
                }
                asserted[i] = true;
              }
          }
          Stopwatch w;
          rd.result = last->check();
          rd.seconds = w.seconds();
          // an error the backend reported (diag::error): the run stops
          if (rd.result == solver::SolverResult::ERROR) {
            addFailed = true;
            rd.result = solver::SolverResult::UNKNOWN;
            return rd;
          }
          if (timeout && rd.result == solver::SolverResult::UNKNOWN &&
              clock.seconds() >= roundEnd - 0.05)
            roundTimedOut = true;
          effort(*last, rd);
          if (rd.result == solver::SolverResult::SAT) {
            auto m = last->get_model();
            broken = expr::ackRelaxBroken(*ack, ack->constraints(), keep, *m,
                                          rd.unevaluated);
          }
          return rd;
        },
        expired);
    if (addFailed)
      return std::nullopt;
    using Stop = expr::AckRelaxOutcome::Stop;
    // after the last round: the whole query, on the solver that has it
    // (incremental: the rounds' solver, given the candidates left)
    if (outcome->stop == Stop::Timeout) {
      // the budget is gone: unknown, no further solve; the solver is
      // the last solve's (--ack-relax-smt2 writes its query; the stats
      // below are still printed)
      r.timedOut = true;
      if (last)
        solver = std::move(last);
      if (!outcome->rounds.empty())
        r.decidingSec = outcome->rounds.back().seconds;
    } else if (outcome->stop != Stop::Rounds) {
      solver = std::move(last);
      r.result = outcome->rounds.back().result;
      r.decidingSec = outcome->rounds.back().seconds;
    } else {
      diag::warn("vc.ack-relax-fallback",
                 llvm::Twine(outcome->rounds.size()) +
                     " relaxed round(s) (--ack-relax-rounds) without "
                     "an answer: solving the whole query");
      if (incremental && last) {
        for (size_t i = 0; i < asserted.size(); ++i)
          if (!asserted[i] && !last->add(rounds.facts[i]))
            return std::nullopt;
        solver = std::move(last);
      }
      last.reset();
      if (!incremental && timeout) {
        // the whole query, with what is left of the budget
        solver = makeSolver(leftMs());
        if (!solver || !solver->add(query))
          return std::nullopt;
      }
      fallback.emplace();
      fallback->kept = rounds.facts.size();
      Stopwatch w;
      r.result = solver->check();
      fallback->seconds = w.seconds();
      r.decidingSec = fallback->seconds;
      fallback->result = r.result;
      effort(*solver, *fallback);
    }
    seconds = relaxClock.seconds();
    return r;
  }

  /// After solve(): the outcome first, then each round (broken: the omitted
  /// constraints its model breaks, all added to the next round).
  void reportRounds(stats::Report &r) const {
    if (incremental)
      r.line("vc.ack-relax-mode").value("incremental");
    r.line("vc.ack-relax-stop")
        .value(expr::AckRelaxOutcome::stopName(outcome->stop))
        .brunch(stats::Brunch::Value);
    r.line("vc.ack-relax-rounds")
        .value(outcome->rounds.size())
        .brunch(stats::Brunch::Value);
    r.line("vc.ack-relax-kept")
        .value(outcome->kept())
        .brunch(stats::Brunch::Value);
    uint64_t conflictSum = 0;
    bool haveConflicts = false;
    std::vector<expr::AckRelaxRound> all = outcome->rounds;
    if (fallback)
      all.push_back(*fallback);
    for (size_t i = 0; i < all.size(); ++i) {
      const expr::AckRelaxRound &rd = all[i];
      auto &l = r.line("vc.ack-relax-round");
      if (fallback && i + 1 == all.size())
        l.value("fallback");
      else
        l.value(i + 1);
      l.kv("kept", rd.kept);
      l.kv("result", rd.result == solver::SolverResult::SAT     ? "sat"
                     : rd.result == solver::SolverResult::UNSAT ? "unsat"
                                                                : "unknown");
      l.kv("broken", rd.broken);
      if (rd.unevaluated)
        l.kv("unevaluated", rd.unevaluated);
      if (rd.conflicts) {
        l.kv("conflicts", *rd.conflicts);
        conflictSum += *rd.conflicts;
        haveConflicts = true;
      }
      if (rd.rlimit)
        l.kv("rlimit", *rd.rlimit);
      if (!rd.engine.empty())
        l.kv("engine", rd.engine);
      l.kv("time", llvm::formatv("{0:f3}", rd.seconds).str());
    }
    if (haveConflicts)
      r.line("vc.ack-relax-conflicts")
          .value(conflictSum)
          .brunch(stats::Brunch::Value);
    // fresh: no line (its output stays what it was); solve-time is the
    // time of the rounds in both modes
    if (incremental)
      r.line("vc.ack-relax-time").seconds(seconds).brunch(stats::Brunch::Value);
  }

  /// --ack-relax-smt2: the query of \p solver, the last solve's.
  llvm::LogicalResult writeQuery(solver::Solver &solver,
                                 solver::Smt2Dialect dialect) const {
    if (options->relaxSmt2.empty())
      return llvm::success();
    return writeFileAtomic(
        options->relaxSmt2,
        [&](llvm::raw_ostream &os) {
          solver.to_smt_lib(os, dialect);
          return llvm::success();
        },
        "vc.ack-relax-smt2", "--ack-relax-smt2");
  }

private:
  const Checked<AckOptions> options;
  const Reason planned;
  const bool incremental = options->relaxMode == AckRelaxMode::Incremental;
  expr::AckRelaxSelector selector;
  const expr::Ackermannizer *ack = nullptr; ///< null: the step does not run
  expr::AckRelaxQuery rounds;
  expr::Expr whole; ///< the query \ref rounds is of
  std::optional<expr::AckRelaxOutcome> outcome;
  std::optional<expr::AckRelaxRound> fallback; ///< the solve of the whole query
  double seconds = 0;
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_RELAXSTEP_H
