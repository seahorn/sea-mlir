// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- FpSemantics.cpp - concrete semantics of the sea.fp ops ---*- C++ -*-===//
//
// evalFpOp (docs/design/FloatingPoint.md, 7.2): APFloat on the operands'
// bits under the op's rounding mode, then the environment (a NaN result is
// the format's canonical NaN), then the bits. Part of the golden semantics
// of Semantics.h: evalPureOp calls it, and through evalPureOp the
// interpreter and the folders. Checked against z3 and host f32 arithmetic
// by utils/check-semantics.py.
//
//===----------------------------------------------------------------------===//

#include "sea/Dialect/Sea/FpOps.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Dialect/Sea/Semantics.h"

#include "llvm/ADT/TypeSwitch.h"

using namespace mlir;
using llvm::APFloat;
using llvm::APInt;

namespace sea {

APInt canonicalNaNBits(const llvm::fltSemantics &sem) {
  // APFloat's default quiet NaN is sign 0, quiet bit 1, payload 0 for
  // f32 / f16 / bf16 (0x7FC00000, 0x7E00, 0x7FC0; FloatingPoint.md, 6)
  return APFloat::getQNaN(sem).bitcastToAPInt();
}

uint32_t fpClassOf(const APFloat &x) {
  bool neg = x.isNegative();
  if (x.isNaN())
    return x.isSignaling() ? kFpSNan : kFpQNan;
  if (x.isInfinity())
    return neg ? kFpNInf : kFpPInf;
  if (x.isZero())
    return neg ? kFpNZero : kFpPZero;
  if (x.isDenormal())
    return neg ? kFpNSubnormal : kFpPSubnormal;
  return neg ? kFpNNormal : kFpPNormal;
}

static llvm::RoundingMode toAPFloat(FpRoundingMode m) {
  switch (m) {
  case FpRoundingMode::to_nearest_even:
    return APFloat::rmNearestTiesToEven;
  case FpRoundingMode::downward:
    return APFloat::rmTowardNegative;
  case FpRoundingMode::upward:
    return APFloat::rmTowardPositive;
  case FpRoundingMode::toward_zero:
    return APFloat::rmTowardZero;
  case FpRoundingMode::to_nearest_away:
    return APFloat::rmNearestTiesToAway;
  }
  llvm_unreachable("unknown rounding mode");
}

/// The outcomes in a predicate's set (5.2): bit 0 less, 1 equal, 2 greater,
/// 3 unordered.
static unsigned outcomeSet(FCmpPredicate p) {
  enum : unsigned { L = 1, E = 2, G = 4, U = 8 };
  switch (p) {
  case FCmpPredicate::AlwaysFalse:
    return 0;
  case FCmpPredicate::OEQ:
    return E;
  case FCmpPredicate::OGT:
    return G;
  case FCmpPredicate::OGE:
    return G | E;
  case FCmpPredicate::OLT:
    return L;
  case FCmpPredicate::OLE:
    return L | E;
  case FCmpPredicate::ONE:
    return L | G;
  case FCmpPredicate::ORD:
    return L | E | G;
  case FCmpPredicate::UEQ:
    return U | E;
  case FCmpPredicate::UGT:
    return U | G;
  case FCmpPredicate::UGE:
    return U | G | E;
  case FCmpPredicate::ULT:
    return U | L;
  case FCmpPredicate::ULE:
    return U | L | E;
  case FCmpPredicate::UNE:
    return U | L | G;
  case FCmpPredicate::UNO:
    return U;
  case FCmpPredicate::AlwaysTrue:
    return L | E | G | U;
  }
  llvm_unreachable("unknown predicate");
}

static unsigned outcomeBit(APFloat::cmpResult c) {
  switch (c) {
  case APFloat::cmpLessThan:
    return 1;
  case APFloat::cmpEqual:
    return 2;
  case APFloat::cmpGreaterThan:
    return 4;
  case APFloat::cmpUnordered:
    return 8;
  }
  llvm_unreachable("unknown compare result");
}

static const llvm::fltSemantics &semOf(Value v) {
  return cast<FloatType>(v.getType()).getFloatSemantics();
}

/// The environment applied to an arithmetic result (`nan = canonical`).
static FpResult rounded(const APFloat &r, APFloat::opStatus st) {
  if (r.isNaN())
    return {canonicalNaNBits(r.getSemantics()), st, true};
  return {r.bitcastToAPInt(), st, false};
}

std::optional<FpResult> evalFpOp(Operation *op, ArrayRef<APInt> v) {
  auto arg = [&](unsigned i) {
    return APFloat(semOf(op->getOperand(i)), v[i]);
  };
  // r = a op b under the op's mode
  auto binary = [&](auto o, auto fn) {
    APFloat r = arg(0);
    APFloat::opStatus st = fn(r, arg(1), toAPFloat(o.getRoundingmode()));
    return rounded(r, st);
  };
  using RM = llvm::RoundingMode;
  return llvm::TypeSwitch<Operation *, std::optional<FpResult>>(op)
      .Case([&](FpAddOp o) {
        return binary(
            o, [](APFloat &r, const APFloat &b, RM m) { return r.add(b, m); });
      })
      .Case([&](FpSubOp o) {
        return binary(o, [](APFloat &r, const APFloat &b, RM m) {
          return r.subtract(b, m);
        });
      })
      .Case([&](FpMulOp o) {
        return binary(o, [](APFloat &r, const APFloat &b, RM m) {
          return r.multiply(b, m);
        });
      })
      .Case([&](FpFmaOp o) {
        APFloat r = arg(0);
        APFloat::opStatus st =
            r.fusedMultiplyAdd(arg(1), arg(2), toAPFloat(o.getRoundingmode()));
        return rounded(r, st);
      })
      .Case([&](FpCmpOp o) {
        bool holds =
            outcomeSet(o.getPredicate()) & outcomeBit(arg(0).compare(arg(1)));
        return FpResult{APInt(1, holds)};
      })
      .Case([&](FpClassOp o) {
        bool in = fpClassOf(arg(0)) & o.getMask();
        return FpResult{APInt(1, in)};
      })
      .Default([](Operation *) { return std::nullopt; });
}

} // namespace sea
