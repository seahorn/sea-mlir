// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#ifdef WITH_BITWUZLA

#include "sea/Expr/Smt/BitwuzlaSolverImpl.hh"
#include "sea/Expr/ExprVisitor.hh"
#include "sea/Expr/Smt/BitwuzlaModelImpl.hh"
#include "sea/Expr/Smt/ConstArrayDefs.hh"
#include "sea/Expr/Smt/MarshalBitwuzla.hh"
#include "sea/Support/Diag.h"

#include "llvm/Support/ErrorHandling.h"
#include "llvm/Support/raw_ostream.h"

#include <iterator>
#include <sstream>

using namespace expr;

namespace sea {
namespace solver {

void bitwuzla_solver_impl::new_instance() {
  bitwuzla::Options options;
  // -- models for get_model. Unsat assumptions (for unsat_core) only when the
  // -- caller asks (option produce-unsat-assumptions): Bitwuzla turns on unsat
  // -- cores with them, which disables preprocessing passes and makes every
  // -- assertion a SAT assumption (much slower checks)
  options.set(bitwuzla::Option::PRODUCE_MODELS, true);
  for (auto &kv : d_opts)
    options.set(kv.first, kv.second);
  d_unsatCores = options.get(bitwuzla::Option::PRODUCE_UNSAT_ASSUMPTIONS);
  d_bzla = std::make_unique<bitwuzla::Bitwuzla>(d_tm, options);
  // -- a new instance has no assertion
  d_level = 0;
  d_fpLevel.assign(d_fpBits.defs.size(), -1);
  d_fpLost = true;
}

void bitwuzla_solver_impl::assert_fp_bits() {
  // -- without a pop or reset since the last call, only the new ones
  size_t from = d_fpLost ? 0 : d_fpLevel.size();
  d_fpLevel.resize(d_fpBits.defs.size(), -1);
  // -- (an exception below leaves d_fpLost set: the next call scans all)
  d_fpLost = true;
  for (size_t i = from; i < d_fpLevel.size(); ++i)
    if (d_fpLevel[i] < 0) {
      d_bzla->assert_formula(d_fpBits.defs[i].def);
      d_fpLevel[i] = d_level;
    }
  d_fpLost = false;
}

bool bitwuzla_solver_impl::fp_bits_node_asserted(const Expr &n) const {
  auto it = d_fpBits.byNode.find(n);
  return it != d_fpBits.byNode.end() && it->second < d_fpLevel.size() &&
         d_fpLevel[it->second] >= 0;
}

bool bitwuzla_solver_impl::fp_bits_asserted(Expr root, fp_memo_t &memo) const {
  // post order over the DAG: a node's answer once its kids have theirs
  std::vector<std::pair<Expr, bool>> stack{{root, false}};
  while (!stack.empty()) {
    auto [n, expanded] = stack.back();
    if (memo.count(n)) {
      stack.pop_back();
      continue;
    }
    if (!expanded) {
      stack.back().second = true;
      for (const ENode *a : llvm::make_range(n->args_begin(), n->args_end()))
        if (!memo.count(Expr(const_cast<ENode *>(a))))
          stack.push_back({Expr(const_cast<ENode *>(a)), false});
      continue;
    }
    stack.pop_back();
    bool ok = true;
    for (const ENode *a : llvm::make_range(n->args_begin(), n->args_end()))
      ok = ok && memo.at(Expr(const_cast<ENode *>(a)));
    if (ok && isOpX<FP_TO_BITS>(n))
      ok = fp_bits_node_asserted(n);
    memo[n] = ok;
  }
  return memo.at(root);
}

bitwuzla_solver_impl::bitwuzla_solver_impl(ExprFactory &efac, const char *logic,
                                           solver_options opts)
    : Solver(), d_efac(efac), d_opts(std::move(opts)) {
  if (logic != nullptr)
    diag::warn("bitwuzla.logic-ignored",
               std::string("logic '") + logic +
                   "' ignored: Bitwuzla picks its own procedure");
  try {
    new_instance();
  } catch (const std::exception &ex) {
    diag::error("bitwuzla.options", ex.what());
    llvm::report_fatal_error("cannot configure Bitwuzla");
  }
}

bitwuzla_solver_impl::~bitwuzla_solver_impl() = default;

Expr bitwuzla_solver_impl::inline_defs(Expr e) { return d_defs.apply(e); }

bool bitwuzla_solver_impl::add(Expr exp) {
  // -- the definitions the formula adds count only if it is asserted
  ConstArrayDefs defs = d_defs;
  try {
    exp = defs.add(exp);
    d_bzla->assert_formula(
        marshal_bitwuzla::encode_term(exp, d_tm, d_cache, &d_fpBits));
    // -- the side constraints of the formula's FP_TO_BITS (bz_fp_bits)
    assert_fp_bits();
    d_defs = std::move(defs);
    expr::filter(
        exp,
        [](Expr e) {
          return bind::isFdecl(e) || (isOpX<FAPP>(e) && e->arity() == 1 &&
                                      bind::isFdecl(e->left()));
        },
        std::inserter(d_live, d_live.end()));
  } catch (const std::exception &ex) {
    diag::error("bitwuzla.encode",
                std::string("cannot assert the formula: ") + ex.what());
    return false;
  }
  return true;
}

SolverResult bitwuzla_solver_impl::convert(bitwuzla::Result res) {
  switch (res) {
  case bitwuzla::Result::SAT:
    return SolverResult::SAT;
  case bitwuzla::Result::UNSAT:
    return SolverResult::UNSAT;
  default:
    return SolverResult::UNKNOWN;
  }
}

SolverResult bitwuzla_solver_impl::validate(SolverResult res) {
  if (res != SolverResult::SAT || d_defs.joins.empty())
    return res;
  fp_memo_t memo;
  bool exact = d_defs.joinsExclusive([&](Expr g) {
    // -- a guard with fresh FP bits the check did not constrain has no
    // -- value in the model: counted as taken (at worst unknown)
    if (!fp_bits_asserted(g, memo))
      return true;
    return d_bzla->get_value(marshal_bitwuzla::encode_term(g, d_tm, d_cache))
        .is_true();
  });
  if (exact)
    return res;
  diag::warn("bitwuzla.joins",
             "sat, but the model takes two edges into a join whose memory "
             "was inlined: the result is unknown");
  return SolverResult::UNKNOWN;
}

/** Check for satisfiability */
SolverResult bitwuzla_solver_impl::check() {
  d_last_assumptions.clear();
  try {
    assert_fp_bits();
    return validate(convert(d_bzla->check_sat()));
  } catch (const std::exception &ex) {
    diag::error("bitwuzla.check", ex.what());
    return SolverResult::ERROR;
  }
}

SolverResult
bitwuzla_solver_impl::check_with_assumptions(const expr_const_it_range &lits) {
  d_last_assumptions.clear();
  try {
    std::vector<bitwuzla::Term> assumptions;
    for (auto lit : lits) {
      bitwuzla::Term t = marshal_bitwuzla::encode_term(inline_defs(lit), d_tm,
                                                       d_cache, &d_fpBits);
      d_last_assumptions.insert({t, lit});
      assumptions.push_back(t);
    }
    // -- side constraints are asserted, not assumed: each is satisfiable
    // -- whatever the rest (bz_fp_bits), so the core stays the assumptions'
    assert_fp_bits();
    return validate(convert(d_bzla->check_sat(assumptions)));
  } catch (const std::exception &ex) {
    diag::error("bitwuzla.check", ex.what());
    return SolverResult::ERROR;
  }
}

/** Return an unsatisfiable core */
void bitwuzla_solver_impl::unsat_core(ExprVector &out) {
  if (!d_unsatCores) {
    diag::error("bitwuzla.unsat-core",
                "this solver was built without unsat cores: set the Bitwuzla "
                "option produce-unsat-assumptions at construction "
                "(SolverConfig::unsatCores)");
    llvm::report_fatal_error("bitwuzla_solver_impl::unsat_core failed");
  }
  try {
    for (const bitwuzla::Term &t : d_bzla->get_unsat_assumptions()) {
      auto it = d_last_assumptions.find(t);
      if (it == d_last_assumptions.end())
        throw std::runtime_error("term in the unsat core is not an assumption");
      out.push_back(it->second);
    }
  } catch (const std::exception &ex) {
    // like the Yices backend: no core without an unsat check_with_assumptions
    diag::error("bitwuzla.unsat-core", ex.what());
    llvm::report_fatal_error("bitwuzla_solver_impl::unsat_core failed");
  }
}

/** Push a context */
void bitwuzla_solver_impl::push() {
  d_defScopes.push_back(d_defs);
  d_liveScopes.push_back(d_live);
  d_bzla->push(1);
  ++d_level;
}

/** Pop a context */
void bitwuzla_solver_impl::pop() {
  d_bzla->pop(1);
  if (d_level > 0)
    --d_level;
  // -- the side constraints asserted in the popped context are gone; the
  // -- next check asserts them again (their terms stay in the cache)
  for (int &l : d_fpLevel)
    if (l > d_level) {
      l = -1;
      d_fpLost = true;
    }
  if (!d_defScopes.empty()) {
    d_defs = std::move(d_defScopes.back());
    d_defScopes.pop_back();
  }
  if (!d_liveScopes.empty()) {
    d_live = std::move(d_liveScopes.back());
    d_liveScopes.pop_back();
  }
}

/** Clear all assertions */
void bitwuzla_solver_impl::reset() {
  d_last_assumptions.clear();
  d_defs = ConstArrayDefs();
  d_defScopes.clear();
  d_live.clear();
  d_liveScopes.clear();
  // -- the cache stays valid: its terms belong to the term manager
  new_instance();
}

/** Get a model */
bitwuzla_solver_impl::model_ref bitwuzla_solver_impl::get_model() {
  return model_ref(new bitwuzla_model_impl(*this, d_efac));
}

void bitwuzla_solver_impl::to_smt_lib(llvm::raw_ostream &o, Smt2Dialect, bool) {
  std::ostringstream ss;
  d_bzla->print_formula(ss, "smt2");
  // the query as Bitwuzla gets it: such definitions are substituted, not
  // asserted
  if (!d_defs.empty())
    o << "; " << d_defs.defs.size()
      << " array constant(s) defined through a const-array are inlined\n";
  o << ss.str();
}

} // namespace solver
} // namespace sea
#endif
