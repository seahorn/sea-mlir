// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- ArenaSolver.hh - the arena rewriter in front of z3 -------*- C++ -*-===//
//
// Backend::Arena (SolverFactory.h): a Solver that keeps the assertions and,
// at each check, rewrites their conjunction with the arena BV slice (the
// pipeline of `sea-terms --rewrite=dag`: docs/design/Arena.md) and solves
// the output with a fresh z3 solver under a bit-blasting tactic (the one of
// utils/sea-qfbv: docs/design/QfbvDriver.md, "The z3 tactic"). An
// experiment backend: docs/design/QfbvDriver.md, "The arena backend".
//
//   query outside the Boolean / bit-vector layer (an array, an
//     uninterpreted function, an Int)  -> diag::error
//     <prefix>arena-unsupported naming the foreign operators and sorts; the
//     check answers ERROR (the caller stops). Never solved another way:
//     sea-vc reduces the query to bit-vectors for this backend
//   models  -> a model of the asserted query. drop-def off: the rewrite is
//     an equivalence over all atoms, so an atom the output lost takes any
//     value (z3's model completion). drop-def on: the dropped definitions
//     are evaluated in reverse drop order under z3's model, and their atoms
//     take those values
//   push / pop / several checks / check_with_assumptions  -> each check
//     rewrites and solves its whole assertion set from scratch (no
//     incremental state); unsat_core is not supported
//     (diag::error <prefix>arena-unsat-core)
//   limits  -> rlimit: z3's, for the solve only; timeout: the rewrite's time
//     is taken from it (the rewrite is not interrupted: a rewrite that
//     takes the whole timeout answers unknown, reason "timeout", without a
//     solve)
//
//===----------------------------------------------------------------------===//

#ifndef SEA_EXPR_SMT_ARENASOLVER_HH
#define SEA_EXPR_SMT_ARENASOLVER_HH

#include "sea/Expr/Smt/Solver.hh"
#include "sea/Expr/Smt/SolverFactory.h"

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/StringRef.h"

#include <memory>
#include <string>
#include <vector>

namespace sea::solver {

/// Sets \p config's z3 tactic, z3BlastNative and z3NeedsDivRemOps for the z3
/// solve of \p roots under the tactic \p name: aig is (then bit-blast aig sat),
/// bitblast (then bit-blast sat), postblast z3's qfbv stage after the
/// bit-blast (solve-eqs, aig, sat; no preamble). These three get the query by
/// the operators z3's bit-blaster has a circuit for (z3BlastNative): no
/// simplify comes first, and it refuses the SMT-LIB divisions. default is
/// z3's own tactic (z3Tactic empty), any other name a tactic expression, as
/// given: both with the SMT-LIB operators
void setQfbvTactic(SolverConfig &config, llvm::StringRef name,
                   llvm::ArrayRef<expr::Expr> roots);

/// Whether \p roots' cones have a bvudiv, bvsdiv, bvurem, bvsrem or bvsmod
bool hasBvDivRem(llvm::ArrayRef<expr::Expr> roots);

class arena_solver_impl : public Solver {
public:
  arena_solver_impl(expr::ExprFactory &efac, const Limits &limits,
                    const SolverConfig &config);
  ~arena_solver_impl() override;

  SolverKind get_kind() const override { return SolverKind::ARENA; }
  bool add(expr::Expr e) override;
  SolverResult check() override;
  SolverResult check_with_assumptions(const expr_const_it_range &lits) override;
  void unsat_core(expr::ExprVector &out) override;
  void push() override;
  void pop() override;
  model_ref get_model() override;
  void reset() override;
  /// the asserted query (before the rewrite), as plain z3 would print it
  void to_smt_lib(llvm::raw_ostream &o,
                  Smt2Dialect dialect = Smt2Dialect::Native,
                  bool warn = true) override;
  std::string reason_unknown() override;
  /// z3's counts of the last check's solver (the solve only)
  std::optional<uint64_t> rlimit_count() override;
  std::optional<uint64_t> conflicts() override;
  std::optional<uint64_t> statistic(const std::string &key) override;
  bool has_statistic_prefix(const std::string &prefix) override;

  /// limits of later checks (setLimits)
  void setLimits(const Limits &limits) { m_limits = limits; }

private:
  SolverResult solve(const std::vector<expr::Expr> &roots);

  expr::ExprFactory &m_efac;
  Limits m_limits;
  SolverConfig m_config;
  std::vector<expr::Expr> m_asserts;
  std::vector<size_t> m_frames;
  /// the last check's z3 solver (its model and statistics)
  std::shared_ptr<Solver> m_inner;
  /// drop-def: (atom, term) in drop order, of the last check
  std::vector<std::pair<expr::Expr, expr::Expr>> m_dropped;
  std::string m_reason;
  SolverResult m_last = SolverResult::UNKNOWN;
};

} // namespace sea::solver

#endif // SEA_EXPR_SMT_ARENASOLVER_HH
