// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#pragma once
// The arena BV slice (Machine.hh, bvSlice) against the current rewriter
// (RewriteBench.hh: a fresh SeaMRewriter with the `--simplify` options) on
// one Expr term, in the caller's process (docs/design/Arena.md, "The BV
// slice"). Used by `sea-rewrite-bench --arena` and `sea-vc
// --x-arena-compare`.
//
// The outputs are compared modulo AC order: a structural hash that sorts the
// arguments of the AC operators and the two sides of `=` (the term order of
// the two rewriters differ by design, see the note). Where they differ,
// each rewriter is run on the other's output: the rules that fire there
// name what the other one did not do.
#include "sea/Expr/Arena/DagScheduler.hh"
#include "sea/Expr/Arena/LinEq.hh"
#include "sea/Expr/Arena/Machine.hh"
#include "sea/Expr/Arena/RootElim.hh"
#include "sea/Expr/Arena/SolveEqs.hh"
#include "sea/Expr/Expr.hh"
#include "sea/Expr/RewriteBench.hh"

#include "llvm/Support/raw_ostream.h"

#include <map>
#include <string>

namespace expr {
namespace arena {

/// The solve-eqs phase of runArena (SolveEqs.hh): the engine's switches,
/// the client's cost and its tags by atom name (the printed name of the
/// atom; a name that is no atom of the query is reported in
/// ArenaRun::solveEqsUnknown and the phase does not run).
struct SolveEqsRun {
  solve::Options options;
  /// the cost oracle prices the projected output (eliminated definitions
  /// dropped, as drop-def would); false: with the definitions
  bool dropDefs = true;
  int64_t nonlinearPenalty = 0;
  std::vector<std::string> keep, must;
  /// QEL: these are must, every other atom keep
  std::vector<std::string> project;
  /// drop-def as the final phase (solve::dropDefs): on when the output
  /// goes to a solver, off when the rewritten file is the output (the
  /// claim stays equivalence)
  bool dropDefsOutput = false;
  /// with dropDefsOutput: export each dropped definition into
  /// ArenaRun::droppedDefs (the model extension of a solver's model of the
  /// output to the input)
  bool recordDropped = false;
  /// the size phase after a phase starts from what the phase made or left
  /// private and the nodes the last size phase left waiting (as root
  /// elimination's, RootElimOptions::incremental); false: every node
  bool incremental = true;
  /// incremental: the whole-cone check of the fixpoint (as
  /// RootElimOptions::sweep)
  bool sweep = true;
};

struct ArenaRun {
  Expr out;
  double importSeconds = 0, rewriteSeconds = 0, exportSeconds = 0;
  rw::RewriteStats stats;
  uint64_t logSteps = 0;
  uint64_t arenaNodes = 0; ///< arena rows at the end (killed ones included)
  uint64_t arenaLive = 0;  ///< live nodes at the end
  uint64_t arenaEdges = 0; ///< edge slots at the end (killed nodes' included)
  rw::ConeCounters before, after; ///< the roots' cones at import and at end
  /// with root elimination (runArena's rootElim): the cone after the first
  /// size phase, its counters, the size phases after its rounds and their
  /// firings
  bool rootElim = false;
  rw::ConeCounters afterSize;
  RootElimStats rootElimStats;
  uint64_t rootElimPhases = 0, rootElimSizeFired = 0;
  /// the rounds stopped at RootElimOptions::rounds with the last round
  /// still substituting (not the fixpoint)
  bool rootElimCapped = false;
  /// incremental: firings of the whole-cone size phases that check the
  /// fixpoint (0: the incremental phases missed nothing)
  uint64_t rootElimSweepFired = 0;
  double rootElimSeconds = 0; ///< in the rounds (the size phases excluded)
  /// with solve-eqs (runArena's solveEqs): its counters, the size phases
  /// after its phases and their firings, the time in its phases
  bool solveEqs = false;
  solve::Stats solveEqsStats;
  uint64_t solveEqsPhases = 0, solveEqsSizeFired = 0;
  /// the phases stopped at solve::Options::rounds with the last one still
  /// committing (not the fixpoint)
  bool solveEqsCapped = false;
  uint64_t solveEqsSweepFired = 0; ///< as rootElimSweepFired
  double solveEqsSeconds = 0;
  std::vector<std::string> solveEqsUnknown; ///< tag names not found
  /// with linear equations (runArena's linEq): its counters, the size
  /// phases after its phases and their firings, the time in its phases
  bool linEq = false;
  LinEqStats linEqStats;
  uint64_t linEqSizeFired = 0;
  double linEqSeconds = 0;
  /// SolveEqsRun::recordDropped: the dropped definitions (atom, term) in
  /// drop order; a later one's atom may occur in an earlier one's term, so
  /// a model extends by evaluating them in reverse order
  std::vector<std::pair<Expr, Expr>> droppedDefs;
  /// reportCost: adderCost of the output's cone and of its projection
  /// without the definitions drop-def would remove (solve::residualCost)
  bool costReported = false;
  uint64_t costAfter = 0;
  solve::Residual residual;
};

/// The size of the Expr DAG an import reads, if the caller knows it: distinct
/// nodes and the sum of their arities (rwbench::OpCounts). runArena reserves
/// the arena's rows for nodes * kRowHeadroom and its edge slots for edges *
/// kEdgeHeadroom (nodes 0: no hint, geometric growth).
struct SizeHint {
  uint64_t nodes = 0, edges = 0;
};
/// Rows and edge slots reserved per Expr node and per argument of the hint:
/// room for the import and for what a rewrite adds, from the table sizes at
/// the end of the largest corpus queries (docs/design/Arena.md, "Table
/// sizes"; a rewrite that needs more grows the tables geometrically).
constexpr double kRowHeadroom = 1.5, kEdgeHeadroom = 2.0;

/// The files of a log prefix. Default: the log, the rule file and the term
/// files, which utils/arena-check.py reads.
struct LogFiles {
  std::string prefix; ///< empty: no log, no files
  /// <prefix>.in.smt2 / .out.smt2: the queries as `sea-vc --smt2` prints
  /// them, for running solvers on them (opt-in; untrusted: the checker does
  /// not read SMT-LIB)
  bool smt2 = false;
  /// <prefix>.in.terms / .out.terms: the input and output in the term
  /// format (docs/design/ArenaFormat.md), the certificate's interface
  bool terms = true;
  /// the log names <prefix>.in.terms and its hash in its header and has no
  /// d step of the input (needs terms)
  bool inputByRef = false;
  LogFiles() = default;
  LogFiles(std::string p) : prefix(std::move(p)) {}
  LogFiles(const char *p) : prefix(p) {}
};

/// Parses a comma-separated list of smt2 and terms into \p f (at least
/// one); false on another word.
bool parseLogDumps(llvm::StringRef list, LogFiles &f);

/// The counters of \p e's cone (imported into a scratch arena).
rw::ConeCounters coneCountersOf(ExprFactory &efac, const Expr &e);

/// Imports \p root, rewrites it with the BV slice, exports it. With a
/// non-empty \p log prefix also writes <prefix>.log (the certificate log),
/// <prefix>.rules.json (the rule file whose hash is in the log header) and
/// the input and output queries (\p root must then be Boolean) as
/// LogFiles says. False if a file cannot be written (with a message on
/// stderr). \p policy picks the scheduler and
/// its rule set (DagScheduler.hh); \p checkGain: Rewriter::setCheckGain; \p
/// tune: the revisit and tie switches; \p hint: the size of \p root's DAG;
/// \p options: the machine options (Machine::setOption, e.g. "congruence");
/// \p rootElim (if given): after the size rules, rounds of root elimination
/// (RootElim.hh), each followed by the size rules again, in one log.
/// \p solveEqs (if given): then phases of solve-eqs (SolveEqs.hh), each
/// followed by the size rules, in the same log. \p reportCost: fill
/// ArenaRun's cost fields. \p linEq (if given): last, a phase of linear
/// equations (LinEq.hh) followed by the size rules.
bool runArena(ExprFactory &efac, const Expr &root, ArenaRun &r,
              const LogFiles &log = {}, rw::Policy policy = rw::Policy::Port,
              bool checkGain = false, const rw::SchedTuning &tune = {},
              SizeHint hint = {}, const std::vector<std::string> &options = {},
              const RootElimOptions *rootElim = nullptr,
              const SolveEqsRun *solveEqs = nullptr, bool reportCost = false,
              const LinEqOptions *linEq = nullptr);
/// The machine options that mirror \p opts (SeaM's cmp.congruence).
std::vector<std::string> machineOptions(const SeaMOptions &opts);

struct Comparison {
  rw::Policy policy = rw::Policy::Port;
  rwbench::Result base;
  Expr baseOut;
  ArenaRun arena;
  /// identical: the same Expr; ac-order: equal modulo the order of AC
  /// arguments, of the sides of `=`, and linear equations up to sign
  /// (decided by equal AC hashes, acHash); order-cascade: not so, but the
  /// arena re-run on each output (to its fixpoint) makes
  /// them so, by the same hash (the difference follows from term order
  /// alone); differ: none of these; log-error: a file of
  /// the log prefix could not be written (nothing compared)
  std::string verdict;
  rwbench::OpCounts arenaAfter;
  rw::ConeCounters baseCone; ///< the current rewriter's output
  /// firings of a fresh arena on the output (a new import), by rule (0: a
  /// normal form also under re-import)
  uint64_t fixpointFired = 0;
  std::map<std::string, uint64_t> fixpointRules;
  /// order-cascade: the arena re-runs that settled the outputs
  unsigned settleRuns = 0;
  /// policy other than port: its output against the port policy's
  /// (identical, ac-order, differ) and the port run's cone
  std::string vsPort;
  rw::ConeCounters portCone;
  /// rules the current rewriter fires on the arena's output, and the arena
  /// on the current rewriter's output (only when the verdict is differ)
  std::map<std::string, uint64_t> baseOnArena, arenaOnBase;
};

/// A structural hash of \p e modulo the order of the arguments of the AC
/// operators and of the sides of `=`, with a linear equation (a side a sum
/// or a numeral) hashed as its form l - r up to sign (numerals by value mod
/// 2^w).
uint64_t acHash(const Expr &e);

/// The arena runs (and re-runs) under \p policy.
Comparison compare(ExprFactory &efac, const BaseRegistry &bases,
                   const Expr &root, const SeaMOptions &opts,
                   const LogFiles &log = {},
                   rw::Policy policy = rw::Policy::Port, bool checkGain = false,
                   const rw::SchedTuning &tune = {});

/// `<prefix><key>: <value>` lines.
void print(llvm::raw_ostream &os, const Comparison &c,
           llvm::StringRef prefix = "arena.");

} // namespace arena
} // namespace expr
