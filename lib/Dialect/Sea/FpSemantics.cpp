// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- FpSemantics.cpp - concrete semantics of the sea.fp ops ---*- C++ -*-===//
//
// evalFpOp (docs/design/FloatingPoint.md, 7.2): APFloat on the operands'
// bits under the op's rounding mode, then the environment (a NaN result is
// the format's canonical NaN; a float-to-int conversion out of range or of
// a NaN saturates), then the bits. Part of the golden semantics
// of Semantics.h: evalPureOp calls it, and through evalPureOp the
// interpreter and the folders. Checked against z3 and host f32 arithmetic
// by utils/check-semantics.py.
//
//===----------------------------------------------------------------------===//

#include "sea/Dialect/Sea/FpMath.h"
#include "sea/Dialect/Sea/FpOps.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Dialect/Sea/Semantics.h"

#include "llvm/ADT/APSInt.h"
#include "llvm/ADT/TypeSwitch.h"

using namespace mlir;
using llvm::APFloat;
using llvm::APInt;

namespace sea {

APInt canonicalNaNBits(const llvm::fltSemantics &sem) {
  // APFloat's default quiet NaN is sign 0, quiet bit 1, payload 0 for
  // f64 / f32 / f16 / bf16 (0x7FF8000000000000, 0x7FC00000, 0x7E00,
  // 0x7FC0; FloatingPoint.md, 6)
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

unsigned fcmpOutcomeSet(Operation *cmp) {
  return outcomeSet(cast<FpCmpOp>(cmp).getPredicate());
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

/// The result of an op computed outside APFloat (FpMath.cpp): its bits,
/// already canonical if a NaN, and whether it is inexact.
static FpResult exactBits(const llvm::fltSemantics &sem, const APInt &bits,
                          bool inexact) {
  bool nan = APFloat(sem, bits).isNaN();
  return {bits, inexact ? APFloat::opInexact : APFloat::opOK, nan};
}

/// e^x correctly rounded to nearest even (FloatingPoint.md, D24):
/// llvm::exp, LLVM libc's correctly rounded expf / exp (APFloat.cpp), for
/// f32 and f64; f16 and bf16 through f64: the input is exact in f64, and
/// the correctly rounded f64 result is rounded once more to the format.
/// That second rounding could differ from a direct one only if the f64
/// result were a midpoint of the format; utils/check-semantics.py
/// --exhaustive-fp checks every f16 and bf16 input against a
/// high-precision reference. std::nullopt if llvm::exp has no value
/// (another format or mode: the verifier admits neither).
static std::optional<FpResult> expNearestEven(const APFloat &x) {
  const llvm::fltSemantics &sem = x.getSemantics();
  APFloat::Semantics k = APFloat::SemanticsToEnum(sem);
  APFloat::opStatus st = APFloat::opOK;
  if (k == APFloat::S_IEEEsingle || k == APFloat::S_IEEEdouble) {
    std::optional<APFloat> r = llvm::exp(x, APFloat::rmNearestTiesToEven, &st);
    if (!r)
      return std::nullopt;
    return rounded(*r, st);
  }
  APFloat d = x;
  bool losesInfo = false;
  d.convert(APFloat::IEEEdouble(), APFloat::rmNearestTiesToEven, &losesInfo);
  std::optional<APFloat> r = llvm::exp(d, APFloat::rmNearestTiesToEven, &st);
  if (!r)
    return std::nullopt;
  st = static_cast<APFloat::opStatus>(
      st | r->convert(sem, APFloat::rmNearestTiesToEven, &losesInfo));
  return rounded(*r, st);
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
  // R(input as an integer): one rounding, directly to the result's format
  // (integer to bf16 is not computed through f32: 2.6 item 9); never a NaN
  auto fromInt = [&](auto o, bool isSigned) {
    APFloat r(semOf(o.getResult()));
    APFloat::opStatus st =
        r.convertFromAPInt(v[0], isSigned, toAPFloat(o.getRoundingmode()));
    return rounded(r, st);
  };
  // t = roundToIntegral(F(input), rm) as an integer of the result's width;
  // APFloat reports opInvalidOp for a NaN, an infinity and a t out of the
  // range, and writes the saturated value (NaN 0, else the nearest bound:
  // APFloat.cpp, IEEEFloat::convertToInteger), the value of
  // fp_to_int = saturate (5.2, D10)
  auto toInt = [&](auto o, bool isSigned) {
    llvm::APSInt t(o.getType().getIntOrFloatBitWidth(), !isSigned);
    bool isExact = false;
    APFloat::opStatus st =
        arg(0).convertToInteger(t, toAPFloat(o.getRoundingmode()), &isExact);
    FpResult r{APInt(t), st};
    r.saturated = st & APFloat::opInvalidOp;
    return r;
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
      .Case([&](FpDivOp o) {
        return binary(o, [](APFloat &r, const APFloat &b, RM m) {
          return r.divide(b, m);
        });
      })
      // IEEE 754-2019 maximum / minimum (a NaN operand gives a NaN) and
      // maximumNumber / minimumNumber (a NaN operand loses); -0 < +0 in
      // all four (APFloat.h, llvm::maximum & co.); exact
      .Case([&](FpMaximumOp) {
        return rounded(llvm::maximum(arg(0), arg(1)), APFloat::opOK);
      })
      .Case([&](FpMinimumOp) {
        return rounded(llvm::minimum(arg(0), arg(1)), APFloat::opOK);
      })
      .Case([&](FpMaximumNumOp) {
        return rounded(llvm::maximumnum(arg(0), arg(1)), APFloat::opOK);
      })
      .Case([&](FpMinimumNumOp) {
        return rounded(llvm::minimumnum(arg(0), arg(1)), APFloat::opOK);
      })
      .Case([&](FpExpOp) { return expNearestEven(arg(0)); })
      // sqrt / reciprocal (FpMath.md, 6.1): sqrt exactly with integers
      // (FpMath.cpp), the reciprocal as APFloat's 1 / x
      .Case([&](FpSqrtOp o) {
        bool inexact = false;
        APInt bits = fpSqrtBits(semOf(o.getInput()), v[0],
                                toAPFloat(o.getRoundingmode()), &inexact);
        return exactBits(semOf(o.getInput()), bits, inexact);
      })
      // log (LLVM libc) and rsqrt (exactly with integers), to nearest even
      .Case([&](FpLogOp o) -> std::optional<FpResult> {
        std::optional<APInt> bits = fpLogBits(semOf(o.getInput()), v[0]);
        if (!bits)
          return std::nullopt;
        return exactBits(semOf(o.getInput()), *bits, false);
      })
      .Case([&](FpRsqrtOp o) {
        bool inexact = false;
        APInt bits =
            fpRsqrtBits(semOf(o.getInput()), v[0],
                        llvm::RoundingMode::NearestTiesToEven, &inexact);
        return exactBits(semOf(o.getInput()), bits, inexact);
      })
      .Case([&](FpReciprocalOp o) {
        APFloat r(semOf(o.getInput()), 1);
        APFloat::opStatus st = r.divide(arg(0), toAPFloat(o.getRoundingmode()));
        return rounded(r, st);
      })
      .Case([&](FpFmaOp o) {
        APFloat r = arg(0);
        APFloat::opStatus st =
            r.fusedMultiplyAdd(arg(1), arg(2), toAPFloat(o.getRoundingmode()));
        return rounded(r, st);
      })
      // the conversions (S2)
      .Case([&](FpConvertOp o) {
        APFloat r = arg(0);
        bool losesInfo = false;
        APFloat::opStatus st = r.convert(
            semOf(o.getResult()), toAPFloat(o.getRoundingmode()), &losesInfo);
        return rounded(r, st);
      })
      .Case([&](FpFromSIOp o) { return fromInt(o, /*isSigned=*/true); })
      .Case([&](FpFromUIOp o) { return fromInt(o, /*isSigned=*/false); })
      .Case([&](FpToSIOp o) { return toInt(o, /*isSigned=*/true); })
      .Case([&](FpToUIOp o) { return toInt(o, /*isSigned=*/false); })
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
