// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#ifdef WITH_BITWUZLA
#pragma once

#include "sea/Expr/Smt/BitwuzlaSolverImpl.hh"
#include "sea/Expr/Smt/Model.hh"

namespace sea {
namespace solver {

/* a view of the solver's current model: no state of its own but a memo */
class bitwuzla_model_impl : public Model {

  bitwuzla_solver_impl &d_solver;
  /// bitwuzla_solver_impl::fp_bits_asserted, per model
  bitwuzla_solver_impl::fp_memo_t d_fpMemo;

  expr::ExprFactory &d_efac;
  /// complete(): node -> its image, per model
  std::unordered_map<expr::Expr, expr::Expr> d_completed;

  /// \p e with every FP_TO_BITS node whose side constraint the check did
  /// not see replaced by the bits of its operand's model value: the
  /// completion of the model by a value of the fresh bits that satisfies
  /// their constraint to_fp(b) = r (bz_fp_bits). Unique unless r is a NaN,
  /// whose bits are then Bitwuzla's NaN (any NaN satisfies it).
  expr::Expr complete(expr::Expr e);

public:
  bitwuzla_model_impl(bitwuzla_solver_impl &solver, expr::ExprFactory &efac);

  ~bitwuzla_model_impl() = default;

  // Bitwuzla always completes: unconstrained constants read as the default
  expr::Expr eval(expr::Expr expr, bool complete) override;

  /// the value of every constant the solver has seen, as SMT-LIB define-funs
  void print(llvm::raw_ostream &o) const override;
};
} // namespace solver
} // namespace sea
#endif
