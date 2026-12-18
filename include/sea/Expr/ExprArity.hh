// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

/// The argument counts the solver backends (z3 ExprToZ, Yices, Bitwuzla)
/// accept for the Boolean, comparison, numeric, bit-vector and array
/// operators, and the n-ary forms the z3 unmarshallers build.
///
/// - Associative operators (AND, OR, XOR, PLUS, MULT, BAND, BOR, BXOR,
///   BADD, BMUL, BCONCAT) take one or more arguments. One argument is the
///   argument itself; more are folded by their SMT-LIB meaning (all are
///   associative, so any bracketing gives the same value; Boolean XOR is
///   the parity of its arguments). The sort rules (nary) still ask for two
///   or more: the backends accept one, as z3 and SMT-LIB solvers read
///   (and x), and the type checker does not.
/// - MINUS takes two or more: SMT-LIB's left-assoc `-` (one argument would
///   be negation, which is UN_MINUS in Expr: refused).
/// - Every other operator of those families has a fixed arity (the sort
///   rule's); another count is refused with expr.arity, never read as its
///   first arguments. In particular EQ / IFF (SMT-LIB chainable), IMPL
///   (right-assoc), NEQ (pairwise distinct) and BSUB are binary in Expr.
#pragma once

#include "sea/Expr/Expr.hh"

#include <optional>
#include <string>

namespace expr {
namespace op {
namespace arity {

/// How an operator's argument count is constrained at the solver boundary.
struct Rule {
  enum Kind { Assoc, LeftAssoc, Fixed } kind;
  unsigned n; ///< Fixed: the arity; Assoc / LeftAssoc: the minimum
};

/// The rule of \p e's operator; none for operators outside the families
/// above (terminals, binders, applications, extract, ...).
inline std::optional<Rule> ruleOf(const Expr &e) {
  if (isOpX<AND>(e) || isOpX<OR>(e) || isOpX<XOR>(e) || isOpX<PLUS>(e) ||
      isOpX<MULT>(e) || isOpX<BAND>(e) || isOpX<BOR>(e) || isOpX<BXOR>(e) ||
      isOpX<BADD>(e) || isOpX<BMUL>(e) || isOpX<BCONCAT>(e))
    return Rule{Rule::Assoc, 1};
  if (isOpX<MINUS>(e))
    return Rule{Rule::LeftAssoc, 2};
  if (isOpX<NEG>(e) || isOpX<UN_MINUS>(e) || isOpX<ABS>(e) || isOpX<BNOT>(e) ||
      isOpX<BNEG>(e) || isOpX<BREDAND>(e) || isOpX<BREDOR>(e) ||
      isOpX<ARRAY_DEFAULT>(e))
    return Rule{Rule::Fixed, 1};
  if (isOpX<ITE>(e) || isOpX<STORE>(e))
    return Rule{Rule::Fixed, 3};
  if (isOpX<IMPL>(e) || isOpX<IFF>(e) || isOpX<EQ>(e) || isOpX<NEQ>(e) ||
      isOpX<LEQ>(e) || isOpX<GEQ>(e) || isOpX<LT>(e) || isOpX<GT>(e) ||
      isOpX<DIV>(e) || isOpX<IDIV>(e) || isOpX<MOD>(e) || isOpX<REM>(e) ||
      isOpX<SELECT>(e) || isOpX<CONST_ARRAY>(e) || isOpX<BSUB>(e) ||
      isOpX<BUDIV>(e) || isOpX<BSDIV>(e) || isOpX<BUREM>(e) ||
      isOpX<BSREM>(e) || isOpX<BSMOD>(e) || isOpX<BULT>(e) || isOpX<BSLT>(e) ||
      isOpX<BULE>(e) || isOpX<BSLE>(e) || isOpX<BUGT>(e) || isOpX<BSGT>(e) ||
      isOpX<BUGE>(e) || isOpX<BSGE>(e) || isOpX<BNAND>(e) || isOpX<BNOR>(e) ||
      isOpX<BXNOR>(e) || isOpX<BSHL>(e) || isOpX<BLSHR>(e) || isOpX<BASHR>(e) ||
      isOpX<BSEXT>(e) || isOpX<BZEXT>(e) || isOpX<SADD_NO_OVERFLOW>(e) ||
      isOpX<UADD_NO_OVERFLOW>(e) || isOpX<SADD_NO_UNDERFLOW>(e) ||
      isOpX<SSUB_NO_OVERFLOW>(e) || isOpX<SSUB_NO_UNDERFLOW>(e) ||
      isOpX<USUB_NO_UNDERFLOW>(e) || isOpX<SMUL_NO_OVERFLOW>(e) ||
      isOpX<UMUL_NO_OVERFLOW>(e) || isOpX<SMUL_NO_UNDERFLOW>(e))
    return Rule{Rule::Fixed, 2};
  return std::nullopt;
}

/// Why a backend refuses \p e's argument count, or none. The backends
/// report it as expr.arity.
inline std::optional<std::string> error(const Expr &e) {
  auto r = ruleOf(e);
  if (!r)
    return std::nullopt;
  unsigned a = e->arity();
  bool ok = r->kind == Rule::Fixed ? a == r->n : a >= r->n;
  if (ok)
    return std::nullopt;
  std::string want = r->kind == Rule::Fixed
                         ? "exactly " + std::to_string(r->n)
                         : "at least " + std::to_string(r->n);
  return std::to_string(a) + " argument(s), the solver boundary takes " + want +
         " for this operator";
}

/// True when \p e is an associative operator with one argument: the
/// backends encode it as that argument.
inline bool isUnitAssoc(const Expr &e) {
  auto r = ruleOf(e);
  return r && r->kind == Rule::Assoc && e->arity() == 1;
}

/// SMT-LIB's chainable reading of `(op a0 ... ak)`, k >= 1: the conjunction
/// of the adjacent pairs `(op ai ai+1)`; two arguments give one binary node.
/// Fewer than two arguments are kept as given (refused downstream).
template <typename Op, typename It>
Expr mkChain(It b, It e) {
  if (std::distance(b, e) <= 2)
    return mknary<Op>(b, e);
  ExprVector pairs;
  for (It i = b, j = std::next(b); j != e; ++i, ++j)
    pairs.push_back(mk<Op>(*i, *j));
  return mknary<AND>(pairs.begin(), pairs.end());
}

/// SMT-LIB's right-assoc reading: `(op a0 a1 a2)` = `(op a0 (op a1 a2))`.
/// Fewer than two arguments are kept as given (refused downstream).
template <typename Op, typename It>
Expr mkRightFold(It b, It e) {
  if (std::distance(b, e) <= 2)
    return mknary<Op>(b, e);
  It last = std::prev(e);
  Expr r = *last;
  while (last != b) {
    --last;
    r = mk<Op>(*last, r);
  }
  return r;
}

/// SMT-LIB's pairwise reading of `(distinct a0 ... ak)`: the conjunction of
/// `ai != aj` for i < j; two arguments give one NEQ, one argument the empty
/// conjunction, true (z3 simplifies `(distinct x)` to true). z3 has no
/// distinct of no arguments (the NEQ node of that arity is refused
/// downstream).
template <typename It>
Expr mkDistinct(It b, It e) {
  if (b != e && std::next(b) == e)
    return mk<TRUE>((*b)->efac());
  if (std::distance(b, e) <= 2)
    return mknary<NEQ>(b, e);
  ExprVector pairs;
  for (It i = b; i != e; ++i)
    for (It j = std::next(i); j != e; ++j)
      pairs.push_back(mk<NEQ>(*i, *j));
  return mknary<AND>(pairs.begin(), pairs.end());
}

} // namespace arity
} // namespace op
} // namespace expr
