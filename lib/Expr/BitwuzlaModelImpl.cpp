// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#ifdef WITH_BITWUZLA

#include "sea/Expr/Smt/BitwuzlaModelImpl.hh"
#include "sea/Expr/Smt/MarshalBitwuzla.hh"
#include "sea/Support/Diag.h"

#include "sea/Expr/ExprOpBv.hh"
#include "sea/Expr/ExprOpFp.hh"

#include "llvm/ADT/SmallVector.h"
#include "llvm/Support/ErrorHandling.h"
#include "llvm/Support/raw_ostream.h"

namespace sea {
namespace solver {

bitwuzla_model_impl::bitwuzla_model_impl(bitwuzla_solver_impl &solver,
                                         expr::ExprFactory &efac)
    : d_solver(solver), d_efac(efac) {}

expr::Expr bitwuzla_model_impl::complete(expr::Expr root) {
  using namespace expr;
  // post order over the DAG; a subterm whose fresh bits were all asserted
  // is its own image
  std::vector<std::pair<Expr, bool>> stack{{root, false}};
  while (!stack.empty()) {
    auto [n, expanded] = stack.back();
    if (d_completed.count(n)) {
      stack.pop_back();
      continue;
    }
    if (d_solver.fp_bits_asserted(n, d_fpMemo) ||
        (isOpX<FP_TO_BITS>(n) && d_solver.fp_bits_node_asserted(n))) {
      stack.pop_back();
      d_completed.emplace(n, n);
      continue;
    }
    if (!expanded) {
      stack.back().second = true;
      for (const ENode *a : llvm::make_range(n->args_begin(), n->args_end()))
        if (!d_completed.count(Expr(const_cast<ENode *>(a))))
          stack.push_back({Expr(const_cast<ENode *>(a)), false});
      continue;
    }
    stack.pop_back();
    llvm::SmallVector<Expr> kids;
    bool changed = false;
    for (const ENode *a : llvm::make_range(n->args_begin(), n->args_end())) {
      kids.push_back(d_completed.at(Expr(const_cast<ENode *>(a))));
      changed = changed || kids.back().get() != a;
    }
    if (!isOpX<FP_TO_BITS>(n)) {
      d_completed.emplace(
          n, changed ? d_efac.mkNary(n->op(), kids.begin(), kids.end()) : n);
      continue;
    }
    // an FP_TO_BITS without its constraint: its operand (now free of such
    // nodes) has a value in the model; its bits complete the fresh ones
    bitwuzla::Term r = marshal_bitwuzla::encode_term(
        kids[0], d_solver.term_mgr(), d_solver.get_cache());
    bitwuzla::Term v = d_solver.bitwuzla().get_value(r);
    auto [sign, exp, sig] =
        v.value<std::tuple<std::string, std::string, std::string>>(2);
    std::string bits = sign + exp + sig;
    d_completed.emplace(
        n, op::bv::bvnum(mpz_class(bits, 2), unsigned(bits.size()), d_efac));
  }
  return d_completed.at(root);
}

expr::Expr bitwuzla_model_impl::eval(expr::Expr exp, bool complete) {
  try {
    expr::Expr e = d_solver.inline_defs(exp);
    // a term with FP bits whose side constraint the check did not see
    // (bz_fp_bits: a term no formula of this solver contained): the model is
    // extended by bits that satisfy that constraint (complete()), as z3
    // completes its model; those bits occur in no checked formula, so the
    // extension is a model of everything the check saw
    if (!d_solver.fp_bits_asserted(e, d_fpMemo))
      e = this->complete(e);
    return marshal_bitwuzla::eval(e, d_efac, d_solver.term_mgr(),
                                  d_solver.get_cache(), complete,
                                  d_solver.bitwuzla());
  } catch (const std::exception &ex) {
    // the Model interface has no error return
    diag::error("bitwuzla.eval", ex.what());
    llvm::report_fatal_error("bitwuzla_model_impl::eval failed");
  }
}

void bitwuzla_model_impl::print(llvm::raw_ostream &o) const {
  // Bitwuzla has no model printer in its API: one define-fun per constant
  // of the asserted formulas, and per array constant the solver inlined.
  // Built before printing: a failure (no model) prints nothing.
  try {
    bitwuzla_solver_impl &s = d_solver;
    std::string out;
    llvm::raw_string_ostream os(out);
    auto define = [&](const std::string &name, const bitwuzla::Term &t) {
      bitwuzla::Term v = s.bitwuzla().get_value(t);
      os << "(define-fun " << name << " () " << v.sort().str() << " "
         << v.str(10) << ")\n";
    };
    for (auto &kv : s.array_defs())
      define(marshal_bitwuzla::name_of(kv.first),
             marshal_bitwuzla::encode_term(kv.second, s.term_mgr(),
                                           s.get_cache()));
    for (expr::Expr e : s.live_consts()) {
      auto it = s.get_cache().find(e);
      if (it == s.get_cache().end() || !it->second.is_const() ||
          !it->second.symbol() || it->second.sort().is_fun())
        continue;
      define(it->second.symbol()->get(), it->second);
    }
    o << os.str();
  } catch (const std::exception &ex) {
    diag::error("bitwuzla.model-print", ex.what());
  }
}

} // namespace solver
} // namespace sea
#endif
