// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- ExprOpFp.cpp - sort rules of the FP operators ----------------------===//
//
// The type-checker rules of include/sea/Expr/ExprOpFp.hh.
//
//===----------------------------------------------------------------------===//

#include "sea/Expr/Expr.hh"
// boost hash templates are only forward-declared by Expr.hh
#include <boost/functional/hash.hpp>

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallVector.h"

namespace expr {
namespace op {
namespace typeCheck {
namespace fpType {

namespace {
/// the sort of \p e when it is an FP sort, else null (the failure reported)
Expr fpOperand(const Expr &exp, const Expr &e, TypeChecker &tc,
               const char *what) {
  Expr s = tc.typeOf(e);
  if (!fp::isSort(s)) {
    tc.fail(exp, std::string(what) + ": an operand is not of an FP sort");
    return Expr();
  }
  return s;
}

bool isRm(const Expr &e, TypeChecker &tc) {
  return isOpX<FP_RM_TY>(tc.typeOf(e));
}
} // namespace

Expr Rm::inferType(Expr exp, TypeChecker &tc) {
  if (exp->arity() != 0)
    return tc.fail(exp, "a rounding mode takes no argument");
  return mk<FP_RM_TY>(exp->efac());
}

Expr FromBits::inferType(Expr exp, TypeChecker &tc) {
  if (exp->arity() != 2 || !fp::isSort(exp->arg(1)))
    return tc.fail(exp, "FP_FROM_BITS takes a bit-vector and an FP sort");
  Expr b = tc.typeOf(exp->arg(0));
  if (!isOpX<BVSORT>(b) || bv::width(b) != fp::formatOf(exp->arg(1)).width())
    return tc.fail(exp, "FP_FROM_BITS: the bit-vector's width is not e + p");
  return exp->arg(1);
}

Expr ToBits::inferType(Expr exp, TypeChecker &tc) {
  if (exp->arity() != 1)
    return tc.fail(exp, "FP_TO_BITS takes one operand");
  Expr s = fpOperand(exp, exp->arg(0), tc, "FP_TO_BITS");
  if (!s)
    return sort::errorTy(exp->efac());
  return bv::bvsort(fp::formatOf(s).width(), exp->efac());
}

Expr Arith::inferType(Expr exp, TypeChecker &tc) {
  // FP_RTI (rm, x); FP_ADD / SUB / MUL (rm, x, y); FP_FMA (rm, x, y, z)
  unsigned want = isOpX<FP_RTI>(exp) || isOpX<FP_SQRT>(exp) ? 2
                  : isOpX<FP_FMA>(exp)                      ? 4
                                                            : 3;
  if (exp->arity() != want)
    return tc.fail(exp, "an FP operator with the wrong number of operands");
  if (!isRm(exp->arg(0), tc))
    return tc.fail(exp, "the first operand is not a rounding mode");
  Expr s = fpOperand(exp, exp->arg(1), tc, "FP arithmetic");
  if (!s)
    return sort::errorTy(exp->efac());
  for (unsigned i = 2; i < want; ++i)
    if (tc.typeOf(exp->arg(i)) != s)
      return tc.fail(exp, "FP arithmetic: operands of different sorts");
  return s;
}

Expr Pred::inferType(Expr exp, TypeChecker &tc) {
  unsigned want = isOpX<FP_IS_NAN>(exp) ? 1 : 2;
  if (exp->arity() != want)
    return tc.fail(exp, "an FP predicate with the wrong number of operands");
  Expr s = fpOperand(exp, exp->arg(0), tc, "FP predicate");
  if (!s)
    return sort::errorTy(exp->efac());
  if (want == 2 && tc.typeOf(exp->arg(1)) != s)
    return tc.fail(exp, "FP predicate: operands of different sorts");
  return sort::boolTy(exp->efac());
}

Expr ToSort::inferType(Expr exp, TypeChecker &tc) {
  if (exp->arity() != 3 || !fp::isSort(exp->arg(2)))
    return tc.fail(exp, "takes a rounding mode, an operand and an FP sort");
  if (!isRm(exp->arg(0), tc))
    return tc.fail(exp, "the first operand is not a rounding mode");
  Expr a = tc.typeOf(exp->arg(1));
  if (isOpX<FP_CONVERT>(exp) ? !fp::isSort(a) : !isOpX<BVSORT>(a))
    return tc.fail(exp, isOpX<FP_CONVERT>(exp)
                            ? "FP_CONVERT: the operand is not of an FP sort"
                            : "FP_FROM_SBV / UBV: the operand is not a "
                              "bit-vector");
  return exp->arg(2);
}

Expr ToInt::inferType(Expr exp, TypeChecker &tc) {
  if (exp->arity() != 3 || !isOpX<BVSORT>(exp->arg(2)))
    return tc.fail(exp, "FP_TO_SBV / UBV take a rounding mode, an FP "
                        "operand and a bit-vector sort");
  if (!isRm(exp->arg(0), tc))
    return tc.fail(exp, "the first operand is not a rounding mode");
  if (!fpOperand(exp, exp->arg(1), tc, "FP_TO_SBV / UBV"))
    return sort::errorTy(exp->efac());
  return exp->arg(2);
}

} // namespace fpType
} // namespace typeCheck

bool fp::hasFpNode(const Expr &root) {
  llvm::DenseSet<const ENode *> seen;
  llvm::SmallVector<const ENode *, 32> todo{root.get()};
  while (!todo.empty()) {
    const ENode *n = todo.pop_back_val();
    if (!seen.insert(n).second)
      continue;
    if (n->op().getFamilyId() == OpFamilyId::FpOp)
      return true;
    for (const ENode *a : llvm::make_range(n->args_begin(), n->args_end()))
      todo.push_back(a);
  }
  return false;
}

} // namespace op
} // namespace expr
