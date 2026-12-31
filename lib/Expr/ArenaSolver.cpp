// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- ArenaSolver.cpp - the arena rewriter in front of z3 ----------------===//

#include "sea/Expr/Smt/ArenaSolver.hh"

#include "sea/Expr/Arena/ArenaCompare.hh"
#include "sea/Expr/Arena/TermsIO.hh"
#include "sea/Expr/Expr.hh"
#include "sea/Expr/ExprVisitor.hh"
#include "sea/Expr/Smt/Z3Error.h"
#include "sea/Support/Diag.h"
#include "sea/Support/Timer.h"
#include <boost/functional/hash.hpp>

#include "llvm/ADT/Twine.h"
#include "llvm/Support/raw_ostream.h"

#include <iterator>
#include <set>
#include <unordered_map>

using namespace expr;

namespace sea::solver {

bool hasBvDivRem(llvm::ArrayRef<Expr> roots) {
  std::set<const ENode *> seen;
  std::vector<Expr> stack(roots.begin(), roots.end());
  while (!stack.empty()) {
    Expr e = stack.back();
    stack.pop_back();
    if (!seen.insert(e.get()).second)
      continue;
    if (isOpX<BUDIV>(e) || isOpX<BSDIV>(e) || isOpX<BUREM>(e) ||
        isOpX<BSREM>(e) || isOpX<BSMOD>(e))
      return true;
    for (auto it = e->args_begin(); it != e->args_end(); ++it)
      stack.push_back(Expr(*it));
  }
  return false;
}

void setQfbvTactic(SolverConfig &config, llvm::StringRef name,
                   llvm::ArrayRef<Expr> roots) {
  config.z3BlastNative =
      name == "aig" || name == "bitblast" || name == "postblast";
  config.z3NeedsDivRemOps = config.z3BlastNative && hasBvDivRem(roots);
  if (name == "default")
    config.z3Tactic.clear();
  else if (name == "aig")
    config.z3Tactic = "(then bit-blast aig sat)";
  else if (name == "bitblast")
    config.z3Tactic = "(then bit-blast sat)";
  else if (name == "postblast")
    // z3's qfbv stage after the bit-blast (smtlogics/qfbv_tactic.cpp), with
    // sat for psat
    config.z3Tactic = "(using-params (then bit-blast (using-params (then "
                      "simplify solve-eqs) :local_ctx true :flat false "
                      ":flat_and_or false) aig sat) :elim_and true "
                      ":push_ite_bv true :blast_distinct true)";
  else
    config.z3Tactic = name.str();
}

namespace {

/// The model of the asserted query: z3's model of the rewritten one, with
/// the atoms of the dropped definitions bound to their values
class ArenaModel : public Model {
  std::shared_ptr<Solver> m_solver; // owns the context of m_inner
  Solver::model_ref m_inner;
  std::unordered_map<Expr, Expr> m_values; // atom -> value

  Expr bound(const Expr &e) const {
    return m_values.empty() ? e : replace(e, m_values);
  }

public:
  ArenaModel(std::shared_ptr<Solver> s, Solver::model_ref inner,
             const std::vector<std::pair<Expr, Expr>> &dropped)
      : m_solver(std::move(s)), m_inner(std::move(inner)) {
    // reverse drop order: a later round's atom occurs in an earlier round's
    // term, never the other way (SolveEqs.hh, dropDefs). Every atom of a
    // term is fixed first, so one value of an atom z3's model lacks
    // (completion) is used everywhere.
    for (auto it = dropped.rbegin(); it != dropped.rend(); ++it) {
      std::vector<Expr> consts;
      filter(
          it->second,
          [](Expr e) {
            return isOpX<FAPP>(e) && e->arity() == 1 &&
                   isOpX<FDECL>(e->first());
          },
          std::back_inserter(consts));
      for (const Expr &c : consts)
        if (!m_values.count(c))
          m_values[c] = m_inner->eval(c, /*complete=*/true);
      m_values[it->first] = m_inner->eval(bound(it->second), true);
    }
  }

  Expr eval(Expr e, bool complete) override {
    return m_inner->eval(bound(e), complete);
  }
  bool defaultCell(Expr arr, Expr idx) override {
    return m_inner->defaultCell(arr, idx);
  }
  void print(llvm::raw_ostream &o) const override {
    m_inner->print(o);
    for (const auto &[x, v] : m_values)
      o << "; arena: " << *x << " = " << *v << "\n";
  }
};

} // namespace

arena_solver_impl::arena_solver_impl(ExprFactory &efac, const Limits &limits,
                                     const SolverConfig &config)
    : m_efac(efac), m_limits(limits), m_config(config) {}

arena_solver_impl::~arena_solver_impl() = default;

bool arena_solver_impl::add(Expr e) {
  m_asserts.push_back(e);
  return true;
}

void arena_solver_impl::push() { m_frames.push_back(m_asserts.size()); }

void arena_solver_impl::pop() {
  if (m_frames.empty()) {
    sea::diag::error(m_config.kindPrefix + "arena-pop",
                     "pop() without a matching push()");
    return;
  }
  m_asserts.resize(m_frames.back());
  m_frames.pop_back();
}

void arena_solver_impl::reset() {
  m_asserts.clear();
  m_frames.clear();
  m_inner.reset();
  m_dropped.clear();
  m_reason.clear();
}

SolverResult arena_solver_impl::check() { return solve(m_asserts); }

SolverResult
arena_solver_impl::check_with_assumptions(const expr_const_it_range &lits) {
  std::vector<Expr> roots = m_asserts;
  roots.insert(roots.end(), lits.begin(), lits.end());
  return solve(roots);
}

void arena_solver_impl::unsat_core(ExprVector &out) {
  out.clear();
  sea::diag::error(m_config.kindPrefix + "arena-unsat-core",
                   "the arena backend gives no unsat core (each check "
                   "solves a rewritten query)");
}

SolverResult arena_solver_impl::solve(const std::vector<Expr> &roots) {
  m_inner.reset();
  m_dropped.clear();
  m_reason.clear();
  ArenaStats local;
  ArenaStats &st = m_config.arenaStats ? *m_config.arenaStats : local;
  ++st.checks;

  // the Boolean / bit-vector layer only (the arena's --bv-only)
  arena::TermsError terr;
  double bvSec = 0;
  {
    llvm::raw_null_ostream null;
    sea::Stopwatch bw;
    const bool pureBv =
        arena::writeExprTerms(null, m_efac, roots, /*pureBv=*/true, terr);
    bvSec = bw.seconds();
    st.bvCheckSeconds += bvSec;
    if (!pureBv) {
      // sea-vc reduces the query to bit-vectors for this backend; a term
      // outside that layer is a bug or a configuration the arena does not
      // take, never solved some other way
      st.nonBvWhy = terr.msg.substr(0, 300);
      sea::diag::error(m_config.kindPrefix + "arena-unsupported",
                       "the arena backend takes the Boolean / bit-vector "
                       "layer only (" +
                           llvm::Twine(terr.kind) +
                           "): " + llvm::Twine(st.nonBvWhy));
      return m_last = SolverResult::ERROR;
    }
  }

  // the rewrite: `sea-terms --rewrite=dag` (its defaults; --rewrite-effort,
  // --solve-eqs-drop-defs=on|off)
  Expr root = roots.empty()       ? mk<TRUE>(m_efac)
              : roots.size() == 1 ? roots.front()
                                  : mknary<AND>(roots.begin(), roots.end());
  constexpr unsigned kFastRounds = 32;
  arena::SolveEqsRun se;
  se.options.rounds = m_config.arenaFast ? kFastRounds : 10000;
  se.sweep = !m_config.arenaFast;
  se.dropDefsOutput = m_config.arenaDropDefs;
  se.recordDropped = m_config.arenaDropDefs;
  arena::LinEqOptions le;
  const std::vector<std::string> machineOpts = {"ite.chain", "cmp",
                                                "extract.ext", "eq.ext"};
  arena::LogFiles logFiles;
  if (!m_config.arenaLog.empty())
    logFiles.prefix = st.checks == 1
                          ? m_config.arenaLog
                          : m_config.arenaLog + "." + std::to_string(st.checks);
  arena::ArenaRun r;
  sea::Stopwatch rw;
  const bool logged = arena::runArena(
      m_efac, root, r, logFiles, arena::rw::Policy::Dag, false, {}, {},
      machineOpts, nullptr, &se, /*reportCost=*/false, &le);
  const double rewriteSec = rw.seconds();
  st.rewriteSeconds += rewriteSec;
  if (!logged) {
    sea::diag::error(m_config.kindPrefix + "arena-log",
                     "cannot write the arena log files of " +
                         llvm::Twine(logFiles.prefix));
    return m_last = SolverResult::ERROR;
  }
  ++st.rewrites;
  st.nodesBefore += r.before.nodes;
  st.nodesAfter += r.after.nodes;
  st.solveEqsFired += r.solveEqsStats.fired;
  st.dropped += r.solveEqsStats.dropped;
  if (r.solveEqsCapped && !m_config.arenaFast)
    sea::diag::warn(m_config.kindPrefix + "arena-round-cap",
                    "solve-eqs stopped at its round bound before its "
                    "fixpoint");
  m_dropped = std::move(r.droppedDefs);

  // the timeout bounds the bit-vector layer check, the rewrite and the
  // solve together; the rewrite is not interrupted
  Limits lim = m_limits;
  if (lim.timeoutMs) {
    const double leftMs = lim.timeoutMs - (rewriteSec + bvSec) * 1000.0;
    if (leftMs < 1) {
      ++st.rewriteTimeouts;
      m_reason = "timeout";
      return m_last = SolverResult::UNKNOWN;
    }
    lim.timeoutMs = unsigned(leftMs);
  }
  SolverConfig zc = m_config;
  setQfbvTactic(zc, m_config.arenaTactic, {r.out});
  st.tactic = m_config.arenaTactic; // the name or expression as given
  if (!zc.z3Tactic.empty()) {
    std::string err;
    if (!z3CheckTactic(zc.z3Tactic, err)) {
      sea::diag::error(m_config.kindPrefix + "z3-tactic",
                       "z3 rejects the arena backend's tactic '" + zc.z3Tactic +
                           "': " + err);
      return m_last = SolverResult::ERROR;
    }
  }
  std::shared_ptr<Solver> z = makeSolver(m_efac, Backend::Z3, lim, zc);
  if (!z)
    return m_last = SolverResult::ERROR;
  sea::Stopwatch w;
  if (!z->add(r.out))
    return m_last = SolverResult::ERROR;
  m_last = z->check();
  st.solveSeconds += w.seconds();
  m_inner = std::move(z);
  return m_last;
}

Solver::model_ref arena_solver_impl::get_model() {
  if (!m_inner)
    return nullptr;
  auto inner = m_inner->get_model();
  if (!inner)
    return nullptr;
  return std::make_shared<ArenaModel>(m_inner, inner, m_dropped);
}

void arena_solver_impl::to_smt_lib(llvm::raw_ostream &o, Smt2Dialect dialect,
                                   bool warn) {
  SolverConfig zc = m_config;
  zc.z3Tactic.clear();
  auto z = makeSolver(m_efac, Backend::Z3, Limits(), zc);
  if (!z)
    return;
  for (const Expr &e : m_asserts)
    if (!z->add(e))
      return;
  z->to_smt_lib(o, dialect, warn);
}

std::string arena_solver_impl::reason_unknown() {
  if (!m_reason.empty())
    return m_reason;
  return m_inner ? m_inner->reason_unknown() : std::string();
}

std::optional<uint64_t> arena_solver_impl::rlimit_count() {
  return m_inner ? m_inner->rlimit_count() : std::nullopt;
}

std::optional<uint64_t> arena_solver_impl::conflicts() {
  return m_inner ? m_inner->conflicts() : std::nullopt;
}

std::optional<uint64_t> arena_solver_impl::statistic(const std::string &key) {
  return m_inner ? m_inner->statistic(key) : std::nullopt;
}

bool arena_solver_impl::has_statistic_prefix(const std::string &prefix) {
  return m_inner && m_inner->has_statistic_prefix(prefix);
}

} // namespace sea::solver
