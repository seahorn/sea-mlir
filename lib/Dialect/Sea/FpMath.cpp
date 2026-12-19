// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- FpMath.cpp - reference values of the sea.fp math ops -----*- C++ -*-===//
//
// docs/design/FpMath.md, 6.1. sqrt and rsqrt are computed exactly with
// APInt: the finite input is M * 2^E (M the integer significand), the root
// is an integer square root of a scaled integer with enough bits, and its
// remainder decides the sticky bit; roundExact rounds that once to the
// format. No host floating point and no library. utils/check-semantics.py
// checks them against z3 (sqrt) and against a decimal reference (rsqrt).
//
//===----------------------------------------------------------------------===//

#include "sea/Dialect/Sea/FpMath.h"
#include "sea/Dialect/Sea/FpOps.h"

// LLVM libc's correctly rounded log / logf, header-only (third_party/
// llvm-libc, utils/vendor-llvm-libc.py; FpMath.md, M8)
#include "shared/math/log.h"
#include "shared/math/logf.h"

#include "llvm/ADT/bit.h"

#include <algorithm>
#include <cassert>

using llvm::APFloat;
using llvm::APInt;
using llvm::RoundingMode;

namespace sea {

namespace {

/// The fields of a binary format: p bits of precision (with the implicit
/// bit), the smallest and largest exponent of a normal value, the width.
struct Fmt {
  unsigned p, width;
  int emin, emax;
  explicit Fmt(const llvm::fltSemantics &sem)
      : p(APFloat::semanticsPrecision(sem)),
        width(APFloat::semanticsSizeInBits(sem)),
        emin(APFloat::semanticsMinExponent(sem)),
        emax(APFloat::semanticsMaxExponent(sem)) {}
  unsigned frac() const { return p - 1; }
  APInt expAllOnes() const {
    return APInt::getBitsSet(width, frac(), width - 1);
  }
  APInt sign() const { return APInt::getOneBitSet(width, width - 1); }
  APInt inf(bool neg) const {
    APInt b = expAllOnes();
    return neg ? b | sign() : b;
  }
  APInt maxFinite(bool neg) const {
    APInt b = expAllOnes() - 1;
    return neg ? b | sign() : b;
  }
  APInt zero(bool neg) const { return neg ? sign() : APInt::getZero(width); }
};

/// A finite nonzero float as M * 2^E with M a positive integer.
struct Finite {
  APInt m;
  int64_t e;
};

Finite decode(const Fmt &f, const APInt &bits) {
  uint64_t ex = bits.extractBitsAsZExtValue(f.width - 1 - f.frac(), f.frac());
  APInt m = bits.extractBits(f.frac(), 0).zext(f.p);
  if (ex == 0)
    return {m, int64_t(f.emin) - f.frac()};
  m.setBit(f.frac());
  return {m, int64_t(ex) - f.emax - f.frac()};
}

/// floor(sqrt(a)) and whether a is a perfect square (Newton's iteration
/// from above: x' = (x + a / x) / 2 decreases to floor(sqrt(a))).
std::pair<APInt, bool> isqrt(const APInt &a) {
  unsigned w = a.getBitWidth() + 2;
  APInt a2 = a.zext(w);
  if (a2.isZero())
    return {a2, true};
  APInt x = APInt::getOneBitSet(w, (a2.getActiveBits() + 1) / 2 + 1);
  while (true) {
    APInt y = (x + a2.udiv(x)).lshr(1);
    if (y.uge(x))
      break;
    x = y;
  }
  return {x, x * x == a2};
}

} // namespace

APInt roundExact(const llvm::fltSemantics &sem, bool negative, const APInt &q,
                 int64_t scale, bool sticky, RoundingMode rm, bool *inexact) {
  Fmt f(sem);
  unsigned nb = q.getActiveBits();
  assert(nb >= f.p + 2 && "roundExact needs p + 2 significant bits");
  // the exponent of q's leading bit, and the quantum of the result
  int64_t lead = int64_t(nb) - 1 + scale;
  int64_t quantum = std::max<int64_t>(lead, f.emin) - f.frac();
  int64_t shift = quantum - scale; // >= 2
  assert(shift >= 2);
  unsigned w = std::max<unsigned>(q.getBitWidth(), unsigned(shift) + 2);
  APInt v = q.zext(w);
  APInt n = v.lshr(unsigned(shift));
  APInt rest = v - n.shl(unsigned(shift));
  APInt half = APInt::getOneBitSet(w, unsigned(shift) - 1);
  bool round = rest.uge(half);
  bool below = (rest & (half - 1)) != 0 || sticky;
  if (inexact)
    *inexact = round || below;
  bool up = false;
  switch (rm) {
  case RoundingMode::NearestTiesToEven:
    up = round && (below || n[0]);
    break;
  case RoundingMode::NearestTiesToAway:
    up = round;
    break;
  case RoundingMode::TowardPositive:
    up = !negative && (round || below);
    break;
  case RoundingMode::TowardNegative:
    up = negative && (round || below);
    break;
  case RoundingMode::TowardZero:
    break;
  case RoundingMode::Dynamic:
  case RoundingMode::Invalid:
    llvm_unreachable("roundExact takes a static rounding mode");
  }
  if (up)
    n += 1;
  if (n.getActiveBits() > f.p) { // carried into the next binade
    n = n.lshr(1);
    ++quantum;
  }
  n = n.zextOrTrunc(f.width);
  if (n[f.frac()]) { // normal
    int64_t ex = quantum + f.frac();
    if (ex > f.emax) {
      bool toInf = rm == RoundingMode::NearestTiesToEven ||
                   rm == RoundingMode::NearestTiesToAway ||
                   (rm == RoundingMode::TowardPositive && !negative) ||
                   (rm == RoundingMode::TowardNegative && negative);
      if (inexact)
        *inexact = true;
      return toInf ? f.inf(negative) : f.maxFinite(negative);
    }
    n.clearBit(f.frac());
    n |= APInt(f.width, uint64_t(ex + f.emax)).shl(f.frac());
  }
  return negative ? n | f.sign() : n;
}

APInt fpSqrtBits(const llvm::fltSemantics &sem, const APInt &x, RoundingMode rm,
                 bool *inexact) {
  APFloat a(sem, x);
  if (inexact)
    *inexact = false;
  if (a.isNaN() || (a.isNegative() && !a.isZero()))
    return canonicalNaNBits(sem);
  if (a.isZero() || a.isInfinity())
    return x;
  Fmt f(sem);
  Finite v = decode(f, x);
  APInt m = v.m;
  int64_t e = v.e;
  if (e & 1) { // an even exponent: sqrt(M * 2^E) = sqrt(M) * 2^(E/2)
    m = m.zext(m.getBitWidth() + 1).shl(1);
    --e;
  }
  // r = floor(sqrt(M * 2^(2k))) = floor(sqrt(M) * 2^k), at least p + 3 bits
  unsigned k = f.p + 3;
  unsigned w = m.getBitWidth() + 2 * k + 2;
  auto [r, exact] = isqrt(m.zext(w).shl(2 * k));
  return roundExact(sem, false, r, e / 2 - int64_t(k), !exact, rm, inexact);
}

APInt fpRsqrtBits(const llvm::fltSemantics &sem, const APInt &x,
                  RoundingMode rm, bool *inexact) {
  APFloat a(sem, x);
  Fmt f(sem);
  if (inexact)
    *inexact = false;
  if (a.isNaN() || (a.isNegative() && !a.isZero()))
    return canonicalNaNBits(sem);
  if (a.isZero())
    return f.inf(a.isNegative());
  if (a.isInfinity())
    return f.zero(false);
  Finite v = decode(f, x);
  APInt m = v.m;
  int64_t e = v.e;
  if (e & 1) {
    m = m.zext(m.getBitWidth() + 1).shl(1);
    --e;
  }
  // 1 / sqrt(M * 2^E) = 2^(-E/2) / sqrt(M); r = floor(2^t / sqrt(M)) =
  // floor(sqrt(floor(2^(2t) / M))), exact iff M divides 2^(2t) and the
  // quotient is a perfect square; sqrt(M) < 2^((p + 2) / 2), so r has at
  // least t - p / 2 - 1 >= p + 2 bits
  unsigned t = 2 * f.p + 6;
  unsigned w = 2 * t + 2;
  APInt num = APInt::getOneBitSet(w, 2 * t);
  APInt den = m.zext(w);
  APInt quo, rem;
  APInt::udivrem(num, den, quo, rem);
  auto [r, exact] = isqrt(quo);
  return roundExact(sem, false, r, -e / 2 - int64_t(t), !exact || rem != 0, rm,
                    inexact);
}

std::optional<uint64_t> fpSteps(const llvm::fltSemantics &sem, const APInt &y,
                                const APInt &c) {
  if (APFloat(sem, y).isNaN() || APFloat(sem, c).isNaN())
    return std::nullopt;
  unsigned w = y.getBitWidth();
  if (y[w - 1] != c[w - 1])
    return std::nullopt;
  uint64_t a = y.getLoBits(w - 1).getZExtValue();
  uint64_t b = c.getLoBits(w - 1).getZExtValue();
  return a > b ? a - b : b - a;
}

std::optional<APInt> fpLogBits(const llvm::fltSemantics &sem, const APInt &x) {
  APFloat::Semantics k = APFloat::SemanticsToEnum(sem);
  APInt r;
  if (k == APFloat::S_IEEEsingle) {
    float y = LIBC_NAMESPACE::shared::logf(
        llvm::bit_cast<float>(uint32_t(x.getZExtValue())));
    r = APInt(32, llvm::bit_cast<uint32_t>(y));
  } else if (k == APFloat::S_IEEEdouble) {
    double y = LIBC_NAMESPACE::shared::log(
        llvm::bit_cast<double>(uint64_t(x.getZExtValue())));
    r = APInt(64, llvm::bit_cast<uint64_t>(y));
  } else if (k == APFloat::S_IEEEhalf || k == APFloat::S_BFloat) {
    // the input is exact in binary64; its correctly rounded log rounded
    // once more (utils/check-semantics.py --exhaustive-fp checks every
    // f16 and bf16 input against a high-precision reference)
    APFloat d(sem, x);
    bool losesInfo = false;
    d.convert(APFloat::IEEEdouble(), APFloat::rmNearestTiesToEven, &losesInfo);
    double y = LIBC_NAMESPACE::shared::log(d.convertToDouble());
    APFloat out(y);
    out.convert(sem, APFloat::rmNearestTiesToEven, &losesInfo);
    r = out.bitcastToAPInt();
  } else {
    return std::nullopt;
  }
  if (APFloat(sem, r).isNaN())
    return canonicalNaNBits(sem);
  return r;
}

} // namespace sea
