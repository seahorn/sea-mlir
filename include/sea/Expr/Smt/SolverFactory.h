// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- SolverFactory.h - one place that makes solvers -----------*- C++ -*-===//
//
// Every solver of the tools (sea-vc's verdict and auxiliary checks,
// sea-expr-eval) is made here: a backend, the limits of its checks and the
// backend's configuration. The caller decides the limits; the factory applies
// them as the backend can, and says when it cannot.
//
//   backend unavailable (not built) or configuration rejected (Yices'
//     logic, config or params; z3's tactic: <kindPrefix>z3-tactic)          ->
//     diag::error, null solver
//   a nonzero limit the backend has no form for -> diag::warn
//     (<kindPrefix>limit-unsupported), the solver runs without it
//   a limit over what the backend takes -> diag::warn
//     (<kindPrefix>limit-clamped), the solver runs with the largest it takes
//
// Limits per backend (0 = none):
//   timeoutMs  z3 `timeout` (solver parameter), Bitwuzla `time-limit-per`,
//              Yices set_timeout (a watcher stops the search)
//   rlimit     z3 `rlimit` only; at most 4294967295 (z3's parameter is a
//              32-bit unsigned, its count 64-bit): clamped
//   memMB      Bitwuzla `memory-limit` only. z3 and Yices have no limit per
//              solver: the tool bounds the process (sea-vc --mem-limit:
//              RLIMIT_AS, z3's global memory_max_size)
//
//===----------------------------------------------------------------------===//

#ifndef SEA_EXPR_SMT_SOLVERFACTORY_H
#define SEA_EXPR_SMT_SOLVERFACTORY_H

#include "sea/Expr/Smt/Solver.hh"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace expr {
class ExprFactory;
}

namespace sea::solver {

/// The backends a tool may select (whether this build has them: available).
/// Arena: the arena rewriter in front of z3 (sea/Expr/Smt/ArenaSolver.hh;
/// its limits and z3 settings are z3's, for the solve after the rewrite)
enum class Backend { Z3, Yices, Bitwuzla, Arena };

/// "z3", "yices", "bitwuzla", "arena"
const char *backendName(Backend b);

/// Whether this build links the backend (z3 and arena always; Yices with
/// SEA_ENABLE_YICES, Bitwuzla with BITWUZLA_ROOT)
bool available(Backend b);

/// The limits of every check of one solver (0 = none); see the file comment
/// for what each backend honours
struct Limits {
  unsigned timeoutMs = 0;
  uint64_t rlimit = 0;
  uint64_t memMB = 0;
};

/// The counts of the arena backend's checks (SolverConfig::arenaStats),
/// summed over its checks
struct ArenaStats {
  uint64_t checks = 0;          ///< checks (each rewrites and solves anew)
  uint64_t rewrites = 0;        ///< checks whose query the arena rewrote
  uint64_t rewriteTimeouts = 0; ///< rewrites that took the whole timeout
  double rewriteSeconds = 0;    ///< import, rewrite and export
  double bvCheckSeconds = 0;    ///< the check of the bit-vector layer
  double solveSeconds = 0;      ///< z3: the query given and checked
  /// the rewritten queries' cone nodes at import and at the end
  uint64_t nodesBefore = 0, nodesAfter = 0;
  uint64_t solveEqsFired = 0; ///< solve-eqs eliminations
  uint64_t dropped = 0;       ///< definitions drop-def removed
  std::string tactic;         ///< the last solve's tactic (empty: z3's)
  /// the foreign operators of the last refused check
  std::string nonBvWhy;
};

/// The configuration of one solver beyond its limits. Fields name their
/// backend; another backend does not read them.
struct SolverConfig {
  /// diag kinds: <prefix>solver-unavailable, <prefix>yices-config,
  /// <prefix>yices-param, <prefix>z3-tactic, <prefix>z3-logic,
  /// <prefix>z3-logic-mismatch, <prefix>limit-unsupported,
  /// <prefix>limit-clamped (sea-vc: "vc.")
  std::string kindPrefix = "smt.";
  /// z3: relevancy 0 and one push before anything is asserted (sea-vc
  /// --seam-check's setup: the push makes z3 pick its incremental
  /// configuration; the solver is meant to be dropped, never popped)
  bool z3Relevancy0Push = false;
  /// z3: the default tactic of this solver only (sea-vc --z3-tactic; empty:
  /// z3's own). z3 reads it as a global parameter when it builds the solver:
  /// the factory sets it, makes z3 build the solver, and restores the old
  /// value, so no other solver sees it. Not applied by setLimits.
  std::string z3Tactic;
  /// z3: bit-vector terms are given to z3 by operators its bit-blaster has a
  /// circuit for (ExprToZ::Options::blastNative), for a tactic that starts
  /// with bit-blast (setQfbvTactic)
  bool z3BlastNative = false;
  /// z3: with z3BlastNative, the query has a division or remainder: a z3
  /// that does not know or does not bit-blast its internal operators for
  /// them is a diag::error (<kindPrefix>z3-divrem), null solver
  bool z3NeedsDivRemOps = false;
  /// z3: test hook (sea-vc and sea-terms --z3-plant-divrem): with
  /// z3NeedsDivRemOps, take that error path as if this z3 refused the
  /// operators
  bool z3PlantDivRem = false;
  /// z3: sat.euf=true for this solver only (the same way; SeaHorn sets it
  /// with the `sat` tactic)
  bool z3SatEuf = false;
  /// z3: the solver for this logic (sea-vc --z3-logic; empty: z3's default
  /// solver, which probes the logic at the first check). The logic also
  /// picks the incremental solver z3 uses for a check after more
  /// assertions: QF_BV its incremental SAT solver, other logics its SMT core.
  /// A name the logic guard has no table for is a diag::error
  /// (<kindPrefix>z3-logic), null solver; every term given to the solver is
  /// checked against the logic (<kindPrefix>z3-logic-mismatch: add fails;
  /// sea/Expr/Smt/LogicGuard.h)
  std::string z3Logic;
  /// z3: check every term given to a solver made for z3Logic (on by
  /// default). Off only for a solver that never checks, whose query is
  /// printed (sea-vc --smt2: the query z3 would get, named with its logic)
  bool z3LogicGuard = true;
  /// z3: test hook (sea-vc --z3-plant-error): make an invalid z3 API call
  /// on the new solver's context, as an internal error would
  bool z3PlantError = false;
  /// The caller will ask for unsat cores (Solver::unsat_core after an unsat
  /// check_with_assumptions). Bitwuzla: the option produce-unsat-assumptions,
  /// off otherwise because it slows every check (it turns on Bitwuzla's unsat
  /// cores, which skip preprocessing passes); unsat_core without it is an
  /// error. z3 and Yices give cores without a setting.
  bool unsatCores = false;
  /// n-ary (arity > 2) bit-vector sums and products and n-ary bvand / bvor
  /// / bvxor (sea-vc --solver-nary-sums; off: not tuned). z3: one n-ary
  /// app, the term z3's SMT-LIB parser builds for (bvadd a b c), instead of
  /// a right-nested chain of binary apps (ExprToZ::Options::naryBv). Yices:
  /// a sum by one yices_bvsum instead of a chain of yices_bvadd (the same
  /// term; the others are one call either way). Bitwuzla has binary
  /// operators only and always builds the left-associated chain in argument
  /// order (SMT-LIB's meaning of the n-ary form): not read
  bool naryBv = false;
  /// Arena (Backend::Arena; ArenaSolver.hh). The z3 fields above apply to
  /// its z3 solver, but z3Tactic: the solve's tactic is arenaTactic.
  /// The rewrite's effort: full (solve-eqs to its fixpoint, checked by a
  /// whole-cone size phase) or fast (at most 32 phases, no whole-cone
  /// check), as `sea-terms --rewrite-effort`
  bool arenaFast = false;
  /// drop-def as the rewrite's final phase (definitions x = t whose atom
  /// has no other use removed; a model gets their atoms by evaluating them)
  bool arenaDropDefs = false;
  /// the solve's tactic: postblast, aig, bitblast, default or a z3 tactic
  /// expression
  /// (setQfbvTactic). A query outside the Boolean / bit-vector layer is an
  /// error (<prefix>arena-unsupported; the check answers ERROR), never
  /// solved another way
  std::string arenaTactic = "postblast";
  /// the certificate log of each rewrite: <prefix>.log, .rules.json,
  /// .in.terms, .out.terms (check k > 1 of the run: <prefix>.<k>.*);
  /// empty: none
  std::string arenaLog;
  /// where every arena solver made with this configuration adds its counts
  /// (null: none kept outside the solver)
  std::shared_ptr<ArenaStats> arenaStats;
  /// Yices: the logic of the context (empty: Yices' default)
  std::string yicesLogic;
  /// Yices: context configuration, `key=value` each
  std::vector<std::string> yicesConfig;
  /// Yices: search parameters of every check, `key=value` each
  std::vector<std::string> yicesParams;
};

/// A fresh solver of \p backend with \p limits and \p config; null after a
/// diag::error (backend not built, configuration rejected).
std::unique_ptr<Solver> makeSolver(expr::ExprFactory &efac, Backend backend,
                                   const Limits &limits = Limits(),
                                   const SolverConfig &config = SolverConfig());

/// Applies \p limits to an existing solver (of any backend; its kind says
/// which). z3: one parameter set with the nonzero limits, none if all are
/// zero; Yices: the timeout (the others warn); Bitwuzla: its options are
/// fixed at construction, so any nonzero limit warns.
void setLimits(Solver &s, const Limits &limits,
               const SolverConfig &config = SolverConfig());

} // namespace sea::solver

#endif // SEA_EXPR_SMT_SOLVERFACTORY_H
