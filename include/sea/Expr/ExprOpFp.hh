// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#pragma once

#include "sea/Expr/ExprApi.hh"
#include "sea/Expr/ExprCore.hh"
#include "sea/Expr/ExprOpBool.hh"
#include "sea/Expr/ExprOpBv.hh"
#include "sea/Expr/ExprOpCore.hh"
#include "sea/Expr/TypeChecker.hh"
#include "sea/Expr/TypeCheckerUtils.hh"

#include <cstdint>

/** Floating-point terms (docs/design/FloatingPoint.md, 7.3)

  The VC keeps every float value as the bit-vector of its IEEE encoding; FP
  terms exist only inside the encoding of one sea.fp op: FP_FROM_BITS of the
  operands' bits, the operation, and the result's bits under the
  environment, `ite(FP_IS_NAN r, <canonical NaN>, FP_TO_BITS r)`.

  Sorts: `FP_TY(e, p)` (two UINT terminals, SMT-LIB's `(_ FloatingPoint e
  p)`: e exponent bits, p bits of precision with the implicit bit, so the
  encoding has e + p bits), and `FP_RM_TY`, the sort of the five rounding
  modes FP_RNE, FP_RNA, FP_RTP, FP_RTN, FP_RTZ (nullary).

  Operators and their sort rules (rm: FP_RM_TY; x, y, z: one FP_TY(e, p)):
    FP_FROM_BITS(b : bv(e + p), FP_TY(e, p))   FP_TY(e, p)  (`(_ to_fp e p) b`)
    FP_TO_BITS(x)                               bv(e + p)   (z3's
        fp.to_ieee_bv: its bits of a NaN are unspecified, so the VC reads
        it only under `not FP_IS_NAN`)
    FP_ADD / FP_SUB / FP_MUL / FP_DIV(rm, x, y) FP_TY(e, p)
    FP_FMA(rm, x, y, z)                         FP_TY(e, p)  (x * y + z,
        rounded once)
    FP_LEQ / FP_GEQ(x, y)                       Bool  (fp.leq / fp.geq)
    FP_IS_NAN(x)                                Bool
    FP_CONVERT(rm, x, FP_TY(e2, p2))            FP_TY(e2, p2)  (`(_ to_fp
        e2 p2) rm x`)
    FP_FROM_SBV / FP_FROM_UBV(rm, b : bv(n), FP_TY(e, p))  FP_TY(e, p)
        (`(_ to_fp e p)` / `(_ to_fp_unsigned e p)` of an integer)
    FP_TO_SBV / FP_TO_UBV(rm, x, bv(n))         bv(n)  (`(_ fp.to_sbv n)`
        / `fp.to_ubv`: unspecified out of range, so the VC applies them to
        an in-range value only)
    FP_RTI(rm, x)                               FP_TY(e, p)
        (fp.roundToIntegral)
    FP_SQRT(rm, x)                              FP_TY(e, p)  (fp.sqrt)

  The z3 backend (ExprToZ.def) and the Bitwuzla backend (MarshalBitwuzla.cpp:
  FP_TO_BITS as fresh bits with a side constraint, bz_fp_bits; formats
  Float16 / 32 / 64 / 128 only, so no bf16) marshal these nodes. sea-vc
  refuses them before encoding for Yices, the arena rewriter and --terms,
  and bf16 ones for Bitwuzla (vc.fp-solver). The rewriter of --seam /
  --simplify (SeaMRewriteConfig) keeps them opaque: it has no rule for an
  FP node (an operator without rules is final), it rewrites the
  bit-vector kids of one (FP_FROM_BITS's operand), and its rules and
  analyses take a term with an FP node on top as an atom of its sort
  (unit test: sea-bv-rules-test, fp and random-fp).

  The encodings of the sea.fp ops over bits are the functions of namespace
  op::fp below, shared by the VC (SeaOpSem) and tools/sea-expr-eval (so
  utils/check-semantics.py --sea-expr-eval checks the VC's encoding).
  sea.fp.cmp and sea.fp.class are bit-vector logic on the fields (no FP
  node, D22).

  This file is included from the middle of Expr.hh.
*/
namespace expr {
namespace op {

enum class FpOpKind {
  FP_TY,
  FP_RM_TY,
  FP_RNE,
  FP_RNA,
  FP_RTP,
  FP_RTN,
  FP_RTZ,
  FP_FROM_BITS,
  FP_TO_BITS,
  FP_ADD,
  FP_SUB,
  FP_MUL,
  FP_DIV,
  FP_FMA,
  FP_LEQ,
  FP_GEQ,
  FP_IS_NAN,
  FP_CONVERT,
  FP_FROM_SBV,
  FP_FROM_UBV,
  FP_TO_SBV,
  FP_TO_UBV,
  FP_RTI,
  FP_SQRT,
};

namespace typeCheck {
namespace fpType {

struct FpSort : public TypeCheckBase {
  Expr inferType(Expr exp, TypeChecker &tc) override {
    if (exp->arity() != 2 || !isOpX<UINT>(exp->arg(0)) ||
        !isOpX<UINT>(exp->arg(1)))
      return tc.fail(exp, "FP_TY takes two unsigned terminals (e, p)");
    if (getTerm<unsigned>(exp->arg(0)) < 2 ||
        getTerm<unsigned>(exp->arg(1)) < 2)
      return tc.fail(exp, "FP_TY needs e >= 2 and p >= 2");
    return mk<TYPE_TY>(exp->efac());
  }
};

/// FP_RM_TY: the rounding-mode sort (nullary)
struct RmSort : public TypeCheckBase {
  Expr inferType(Expr exp, TypeChecker &tc) override {
    if (exp->arity() != 0)
      return tc.fail(exp, "FP_RM_TY takes no argument");
    return mk<TYPE_TY>(exp->efac());
  }
};

/// FP_RNE .. FP_RTZ: nullary, of sort FP_RM_TY
struct Rm : public TypeCheckBase {
  Expr inferType(Expr exp, TypeChecker &tc) override;
};

/// FP_FROM_BITS(bv(e + p), FP_TY(e, p))
struct FromBits : public TypeCheckBase {
  Expr inferType(Expr exp, TypeChecker &tc) override;
};

/// FP_TO_BITS(x) : bv(e + p)
struct ToBits : public TypeCheckBase {
  Expr inferType(Expr exp, TypeChecker &tc) override;
};

/// FP_ADD / FP_SUB / FP_MUL / FP_DIV (rm, x, y), FP_FMA (rm, x, y, z), FP_RTI
/// / FP_SQRT (rm, x):
/// the operands' FP sort
struct Arith : public TypeCheckBase {
  Expr inferType(Expr exp, TypeChecker &tc) override;
};

/// FP_LEQ / FP_GEQ (x, y), FP_IS_NAN (x): Bool
struct Pred : public TypeCheckBase {
  Expr inferType(Expr exp, TypeChecker &tc) override;
};

/// FP_CONVERT(rm, x, FP_TY), FP_FROM_SBV / FP_FROM_UBV (rm, bv, FP_TY): the
/// sort argument
struct ToSort : public TypeCheckBase {
  Expr inferType(Expr exp, TypeChecker &tc) override;
};

/// FP_TO_SBV / FP_TO_UBV (rm, x, bv(n)): bv(n)
struct ToInt : public TypeCheckBase {
  Expr inferType(Expr exp, TypeChecker &tc) override;
};

} // namespace fpType
} // namespace typeCheck

NOP_BASE(FpOp)
NOP(FP_TY, "FP", PREFIX, FpOp, typeCheck::fpType::FpSort)
NOP(FP_RM_TY, "RM", PREFIX, FpOp, typeCheck::fpType::RmSort)
NOP(FP_RNE, "RNE", PREFIX, FpOp, typeCheck::fpType::Rm)
NOP(FP_RNA, "RNA", PREFIX, FpOp, typeCheck::fpType::Rm)
NOP(FP_RTP, "RTP", PREFIX, FpOp, typeCheck::fpType::Rm)
NOP(FP_RTN, "RTN", PREFIX, FpOp, typeCheck::fpType::Rm)
NOP(FP_RTZ, "RTZ", PREFIX, FpOp, typeCheck::fpType::Rm)
NOP(FP_FROM_BITS, "fp.from_bits", PREFIX, FpOp, typeCheck::fpType::FromBits)
NOP(FP_TO_BITS, "fp.to_ieee_bv", PREFIX, FpOp, typeCheck::fpType::ToBits)
NOP(FP_ADD, "fp.add", PREFIX, FpOp, typeCheck::fpType::Arith)
NOP(FP_SUB, "fp.sub", PREFIX, FpOp, typeCheck::fpType::Arith)
NOP(FP_MUL, "fp.mul", PREFIX, FpOp, typeCheck::fpType::Arith)
NOP(FP_DIV, "fp.div", PREFIX, FpOp, typeCheck::fpType::Arith)
NOP(FP_FMA, "fp.fma", PREFIX, FpOp, typeCheck::fpType::Arith)
NOP(FP_LEQ, "fp.leq", PREFIX, FpOp, typeCheck::fpType::Pred)
NOP(FP_GEQ, "fp.geq", PREFIX, FpOp, typeCheck::fpType::Pred)
NOP(FP_IS_NAN, "fp.isNaN", PREFIX, FpOp, typeCheck::fpType::Pred)
NOP(FP_CONVERT, "fp.convert", PREFIX, FpOp, typeCheck::fpType::ToSort)
NOP(FP_FROM_SBV, "fp.from_sbv", PREFIX, FpOp, typeCheck::fpType::ToSort)
NOP(FP_FROM_UBV, "fp.from_ubv", PREFIX, FpOp, typeCheck::fpType::ToSort)
NOP(FP_TO_SBV, "fp.to_sbv", PREFIX, FpOp, typeCheck::fpType::ToInt)
NOP(FP_TO_UBV, "fp.to_ubv", PREFIX, FpOp, typeCheck::fpType::ToInt)
NOP(FP_RTI, "fp.roundToIntegral", PREFIX, FpOp, typeCheck::fpType::Arith)
NOP(FP_SQRT, "fp.sqrt", PREFIX, FpOp, typeCheck::fpType::Arith)

namespace fp {

/// True for every node of the FP family (sorts, rounding modes, operators):
/// what the refusals of non-z3 backends and rewriters look for.
inline bool isFpNode(const Expr &e) {
  return e->op().getFamilyId() == OpFamilyId::FpOp;
}

/// True if a node of \p e (a DAG walk, each node once) is an FP node.
bool hasFpNode(const Expr &e);

/// A binary format: e exponent bits, p bits of precision (with the
/// implicit bit); the encoding has e + p bits.
struct Format {
  unsigned e, p;
  unsigned width() const { return e + p; }
};

inline Expr sort(Format f, ExprFactory &efac) {
  return mk<FP_TY>(mkTerm<unsigned>(f.e, efac), mkTerm<unsigned>(f.p, efac));
}
inline bool isSort(const Expr &s) { return isOpX<FP_TY>(s); }
inline Format formatOf(const Expr &fpSort) {
  assert(isSort(fpSort));
  return {getTerm<unsigned>(fpSort->arg(0)), getTerm<unsigned>(fpSort->arg(1))};
}

/// The five rounding modes (SMT-LIB's names); callers map their own enum.
enum class Rm { RNE, RNA, RTP, RTN, RTZ };
inline Expr rm(Rm m, ExprFactory &efac) {
  switch (m) {
  case Rm::RNE:
    return mk<FP_RNE>(efac);
  case Rm::RNA:
    return mk<FP_RNA>(efac);
  case Rm::RTP:
    return mk<FP_RTP>(efac);
  case Rm::RTN:
    return mk<FP_RTN>(efac);
  case Rm::RTZ:
    return mk<FP_RTZ>(efac);
  }
  return Expr();
}

/// The FP value of bits \p b (bv(e + p)).
inline Expr fromBits(const Expr &b, Format f) {
  return mk<FP_FROM_BITS>(b, sort(f, b->efac()));
}

/// The environment's NaN (`nan = canonical`): sign 0, exponent all ones,
/// quiet bit 1, payload 0 (f64 0x7FF8000000000000, f32 0x7FC00000, f16
/// 0x7E00, bf16 0x7FC0).
inline mpz_class canonicalNaN(Format f) {
  mpz_class exp = (mpz_class(1UL) << f.e) - 1;
  return (exp << (f.p - 1)) | (mpz_class(1UL) << (f.p - 2));
}

/// The bits of FP term \p r under the environment: `ite(FP_IS_NAN r,
/// <canonical NaN>, FP_TO_BITS r)` (exact: FP_TO_BITS is read for a
/// non-NaN r only).
inline Expr resultBits(const Expr &r, Format f) {
  ExprFactory &efac = r->efac();
  return boolop::lite(mk<FP_IS_NAN>(r),
                      bv::bvnum(canonicalNaN(f), f.width(), efac),
                      mk<FP_TO_BITS>(r));
}

/// The arithmetic ops over bits: `Op(rm, from_bits a, from_bits b)`, its
/// result bits under the environment. Op: FP_ADD, FP_SUB, FP_MUL, FP_DIV.
template <typename Op>
Expr binary(Rm m, const Expr &a, const Expr &b, Format f) {
  Expr r = mk<Op>(rm(m, a->efac()), fromBits(a, f), fromBits(b, f));
  return resultBits(r, f);
}

/// sea.fp.fma over bits
inline Expr fma(Rm m, const Expr &a, const Expr &b, const Expr &c, Format f) {
  ExprVector args{rm(m, a->efac()), fromBits(a, f), fromBits(b, f),
                  fromBits(c, f)};
  Expr r = mknary<FP_FMA>(args);
  return resultBits(r, f);
}

/// sea.fp.sqrt over bits (FpMath.md, 7.1)
inline Expr sqrt(Rm m, const Expr &a, Format f) {
  Expr r = mk<FP_SQRT>(rm(m, a->efac()), fromBits(a, f));
  return resultBits(r, f);
}

/// sea.fp.reciprocal over bits: FP_DIV(rm, 1.0, a) (FpMath.md, 7.1)
inline Expr reciprocal(Rm m, const Expr &a, Format f) {
  ExprFactory &efac = a->efac();
  // 1.0: exponent = bias, trailing significand 0
  mpz_class one = mpz_class((1UL << (f.e - 1)) - 1) << (f.p - 1);
  Expr r = mk<FP_DIV>(rm(m, efac), fromBits(bv::bvnum(one, f.width(), efac), f),
                      fromBits(a, f));
  return resultBits(r, f);
}

/// sea.fp.convert over bits: format \p from to \p to
inline Expr convert(Rm m, const Expr &a, Format from, Format to) {
  ExprFactory &efac = a->efac();
  Expr r = mk<FP_CONVERT>(rm(m, efac), fromBits(a, from), sort(to, efac));
  return resultBits(r, to);
}

/// sea.fp.from_si / from_ui over bits (never a NaN; the ite stays, the
/// solver drops it)
inline Expr fromInt(bool isSigned, Rm m, const Expr &a, Format f) {
  ExprFactory &efac = a->efac();
  Expr r = isSigned ? mk<FP_FROM_SBV>(rm(m, efac), a, sort(f, efac))
                    : mk<FP_FROM_UBV>(rm(m, efac), a, sort(f, efac));
  return resultBits(r, f);
}

/// The bits of +-2^k in format \p f under RNE: exact for k at most the
/// largest exponent, else the infinity of the sign (2^(bias + 1) is above
/// the largest finite value by one ulp, more than half of one).
inline mpz_class powerOfTwoBits(bool negative, unsigned k, Format f) {
  unsigned bias = (1u << (f.e - 1)) - 1;
  mpz_class exp = k > bias ? (mpz_class(1UL) << f.e) - 1 : mpz_class(k + bias);
  mpz_class bits = exp << (f.p - 1);
  if (negative)
    bits = bits | (mpz_class(1UL) << (f.e + f.p - 1));
  return bits;
}

/// sea.fp.to_si / to_ui over bits, to width \p w (FloatingPoint.md, 7.3;
/// `fp_to_int = saturate`): with t = FP_RTI(rm, x),
///   signed:   ite(isNaN x, 0, ite(t >= 2^(w-1), MAX, ite(t <= -2^(w-1),
///             MIN, to_sbv(RTZ, t))))
///   unsigned: ite(isNaN x, 0, ite(t >= 2^w, UMAX, ite(t <= +0, 0,
///             to_ubv(RTZ, t))))
/// the bounds powers of two in the source format (exact, or an infinity).
/// The low test is fp.leq: with fp.lt, t = -inf against a bound that
/// rounded to -inf would reach to_sbv(-inf), unspecified. Checked with z3
/// against a real-valued statement of APFloat's saturating
/// convertToInteger for f16 and bf16 at widths 1, 8, 16, 32, 64, both
/// signednesses and every mode; utils/check-semantics.py checks it against
/// sea-run.
inline Expr toInt(bool isSigned, Rm m, const Expr &a, Format f, unsigned w) {
  ExprFactory &efac = a->efac();
  Expr x = fromBits(a, f);
  Expr t = mk<FP_RTI>(rm(m, efac), x);
  auto num = [&](const mpz_class &v) { return bv::bvnum(v, w, efac); };
  auto fpConst = [&](const mpz_class &bits) {
    return fromBits(bv::bvnum(bits, f.width(), efac), f);
  };
  Expr bvs = bv::bvsort(w, efac);
  Expr rtz = mk<FP_RTZ>(efac);
  Expr hi, lo, top, bot, conv;
  if (isSigned) {
    hi = fpConst(powerOfTwoBits(false, w - 1, f));
    lo = fpConst(powerOfTwoBits(true, w - 1, f));
    top = num((mpz_class(1UL) << (w - 1)) - 1);
    bot = num(mpz_class(1UL) << (w - 1));
    conv = mk<FP_TO_SBV>(rtz, t, bvs);
  } else {
    hi = fpConst(powerOfTwoBits(false, w, f));
    lo = fpConst(mpz_class(0UL));
    top = num((mpz_class(1UL) << w) - 1);
    bot = num(mpz_class(0UL));
    conv = mk<FP_TO_UBV>(rtz, t, bvs);
  }
  return boolop::lite(mk<FP_IS_NAN>(x), num(mpz_class(0UL)),
                      boolop::lite(mk<FP_GEQ>(t, hi), top,
                                   boolop::lite(mk<FP_LEQ>(t, lo), bot, conv)));
}

/// The fields of float bits \p a (bv(e + p)) as bit-vector terms.
struct Fields {
  Expr sign, exp, frac;
  Fields(const Expr &a, Format f)
      : sign(bv::extract(f.width() - 1, f.width() - 1, a)),
        exp(bv::extract(f.width() - 2, f.p - 1, a)),
        frac(bv::extract(f.p - 2, 0, a)) {}
};

/// bits \p a are a NaN: exponent all ones, trailing significand non-zero
inline Expr isNanBits(const Expr &a, Format f) {
  ExprFactory &efac = a->efac();
  Fields fl(a, f);
  Expr ones = bv::bvnum((mpz_class(1UL) << f.e) - 1, f.e, efac);
  return boolop::land(
      mk<EQ>(fl.exp, ones),
      mk<NEG>(mk<EQ>(fl.frac, bv::bvnum(mpz_class(0UL), f.p - 1, efac))));
}

/// The outcomes of a compare (FloatingPoint.md, 5.2): bit 0 less, 1 equal,
/// 2 greater, 3 unordered.
enum : unsigned { kCmpLess = 1, kCmpEqual = 2, kCmpGreater = 4, kCmpUnord = 8 };

/// sea.fp.cmp over bits (7.3, D22): the disjunction of the outcomes in
/// \p outcomes. With n = e + p, m = the low n - 1 bits zero-extended to n,
/// key(x) = ite(sign, -m, m): U = nan(a) or nan(b), E = not U and key(a) =
/// key(b), L = not U and key(a) <s key(b), G = not U and key(b) <s key(a).
/// Proved with z3 for f32, f16 and bf16 (U = fp.isNaN a or fp.isNaN b, E =
/// fp.eq, L = fp.lt on all bit patterns).
inline Expr cmpBits(unsigned outcomes, const Expr &a, const Expr &b, Format f) {
  ExprFactory &efac = a->efac();
  unsigned n = f.width();
  auto key = [&](const Expr &x) {
    Expr m = bv::zext(bv::extract(n - 2, 0, x), n);
    Expr s = bv::extract(n - 1, n - 1, x);
    return boolop::lite(mk<EQ>(s, bv::bvnum(mpz_class(1UL), 1, efac)),
                        mk<BNEG>(m), m);
  };
  Expr u = boolop::lor(isNanBits(a, f), isNanBits(b, f));
  Expr ord = mk<NEG>(u);
  Expr ka = key(a), kb = key(b);
  ExprVector parts;
  if (outcomes & kCmpLess)
    parts.push_back(boolop::land(ord, mk<BSLT>(ka, kb)));
  if (outcomes & kCmpEqual)
    parts.push_back(boolop::land(ord, mk<EQ>(ka, kb)));
  if (outcomes & kCmpGreater)
    parts.push_back(boolop::land(ord, mk<BSLT>(kb, ka)));
  if (outcomes & kCmpUnord)
    parts.push_back(u);
  return boolop::lor(parts, efac);
}

/// sea.fp.maximum / minimum / maximumnum / minimumnum over bits
/// (FloatingPoint.md, D23; no FP node, every solver): IEEE 754-2019's
/// maximum / minimum (a NaN operand gives the canonical NaN) and
/// maximumNumber / minimumNumber (\p number: a NaN operand loses, two NaNs
/// give the canonical NaN), with -0 below +0. Two non-NaN operands are
/// ordered by their totalOrder key, the bits as unsigned with the sign bit
/// flipped for a positive value and every bit flipped for a negative one
/// (so -0 < +0, and the order of the values otherwise); the result is an
/// operand's bits (equal keys: equal bits). z3 proves each equal to its
/// definition over fp.lt / fp.isZero / fp.isNegative / fp.isNaN for every
/// format (utils/check-semantics.py --exhaustive-fp); z3's fp.max / fp.min
/// leave the result for +0 and -0 open and are not used.
inline Expr minMaxBits(bool isMax, bool number, const Expr &a, const Expr &b,
                       Format f) {
  ExprFactory &efac = a->efac();
  unsigned n = f.width();
  Expr signBit = bv::bvnum(mpz_class(1UL) << (n - 1), n, efac);
  auto key = [&](const Expr &x) {
    Expr neg = mk<EQ>(bv::extract(n - 1, n - 1, x),
                      bv::bvnum(mpz_class(1UL), 1, efac));
    return boolop::lite(neg, mk<BNOT>(x), mk<BXOR>(x, signBit));
  };
  // a < b in the order
  Expr lt = mk<BULT>(key(a), key(b));
  Expr ordered = isMax ? boolop::lite(lt, b, a) : boolop::lite(lt, a, b);
  Expr nanA = isNanBits(a, f), nanB = isNanBits(b, f);
  Expr canon = bv::bvnum(canonicalNaN(f), n, efac);
  if (!number)
    return boolop::lite(boolop::lor(nanA, nanB), canon, ordered);
  return boolop::lite(nanA, boolop::lite(nanB, canon, b),
                      boolop::lite(nanB, a, ordered));
}

/// The class bits of sea.fp.class (those of llvm.is.fpclass): bit 0 snan,
/// 1 qnan, 2 ninf, 3 nnormal, 4 nsubnormal, 5 nzero, 6 pzero, 7
/// psubnormal, 8 pnormal, 9 pinf.
/// sea.fp.class over bits: the disjunction of the classes in \p mask, each
/// a test of the fields (the quiet bit is the top bit of the trailing
/// significand).
inline Expr classBits(uint32_t mask, const Expr &a, Format f) {
  ExprFactory &efac = a->efac();
  Fields fl(a, f);
  auto eq = [&](const Expr &x, const mpz_class &v, unsigned w) {
    return mk<EQ>(x, bv::bvnum(v, w, efac));
  };
  mpz_class onesE = (mpz_class(1UL) << f.e) - 1;
  Expr expOnes = eq(fl.exp, onesE, f.e);
  Expr expZero = eq(fl.exp, 0, f.e);
  Expr fracZero = eq(fl.frac, 0, f.p - 1);
  Expr neg = eq(fl.sign, 1, 1);
  Expr pos = mk<NEG>(neg);
  Expr quiet = eq(bv::extract(f.p - 2, f.p - 2, a), 1, 1);
  Expr nan = boolop::land(expOnes, mk<NEG>(fracZero));
  Expr inf = boolop::land(expOnes, fracZero);
  Expr normal = boolop::land(mk<NEG>(expZero), mk<NEG>(expOnes));
  Expr sub = boolop::land(expZero, mk<NEG>(fracZero));
  Expr zero = boolop::land(expZero, fracZero);
  const Expr cls[10] = {
      boolop::land(nan, mk<NEG>(quiet)), // snan
      boolop::land(expOnes, quiet),      // qnan (quiet: frac != 0)
      boolop::land(neg, inf),
      boolop::land(neg, normal),
      boolop::land(neg, sub),
      boolop::land(neg, zero),
      boolop::land(pos, zero),
      boolop::land(pos, sub),
      boolop::land(pos, normal),
      boolop::land(pos, inf),
  };
  ExprVector parts;
  for (unsigned i = 0; i < 10; ++i)
    if (mask >> i & 1)
      parts.push_back(cls[i]);
  return boolop::lor(parts, efac);
}

} // namespace fp
} // namespace op
} // namespace expr
