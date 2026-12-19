// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- FpMath.h - reference values of the sea.fp math ops -------*- C++ -*-===//
//
// The correctly rounded values of the sea.fp math ops that evalFpOp
// computes beyond APFloat (docs/design/FpMath.md, 6.1). Every function
// takes and returns the bits of a float of semantics `sem`; NaN results
// are the format's canonical NaN.
//
//===----------------------------------------------------------------------===//

#ifndef SEA_DIALECT_SEA_FPMATH_H
#define SEA_DIALECT_SEA_FPMATH_H

#include "llvm/ADT/APFloat.h"
#include "llvm/ADT/APInt.h"

#include <cstdint>
#include <optional>

namespace sea {

/// The bits of `sign * (q + s) * 2^scale` rounded once to `sem` under `rm`,
/// where 0 <= s < 1 is a part below q's last bit that is nonzero exactly
/// when `sticky` (s's value matters only as "zero or not" because q has at
/// least p + 2 significant bits, p the format's precision, which the
/// function asserts). Overflow gives an infinity or the largest finite value
/// by the mode, underflow a subnormal or a zero (IEEE 754, 4.3 and 7.4).
/// `inexact` (if given) is set when the result is not the exact value.
llvm::APInt roundExact(const llvm::fltSemantics &sem, bool negative,
                       const llvm::APInt &q, int64_t scale, bool sticky,
                       llvm::RoundingMode rm, bool *inexact = nullptr);

/// sqrt(x) correctly rounded under `rm` (IEEE 754 squareRoot), exactly with
/// integer arithmetic: sqrt(+-0) = +-0, sqrt(+inf) = +inf, a NaN or a
/// negative x (-inf included) gives the canonical NaN.
llvm::APInt fpSqrtBits(const llvm::fltSemantics &sem, const llvm::APInt &x,
                       llvm::RoundingMode rm, bool *inexact = nullptr);

/// 1 / sqrt(x) correctly rounded under `rm` (IEEE 754 rSqrt), one rounding,
/// exactly with integer arithmetic: rsqrt(+-0) = +-inf, rsqrt(+inf) = +0, a
/// NaN or a negative x gives the canonical NaN.
llvm::APInt fpRsqrtBits(const llvm::fltSemantics &sem, const llvm::APInt &x,
                        llvm::RoundingMode rm, bool *inexact = nullptr);

/// The distance in steps of the encoding between \p y and \p c (bits of
/// `sem`): |mag(y) - mag(c)|, mag the bits without the sign, when neither
/// is a NaN and both have one sign (zeros' signs included); none otherwise.
/// An infinity is one step past the largest finite (FpMath.md, 2.1, 5.1).
std::optional<uint64_t> fpSteps(const llvm::fltSemantics &sem,
                                const llvm::APInt &y, const llvm::APInt &c);

/// ln(x) correctly rounded to nearest even (LLVM libc's logf / log,
/// vendored in third_party/llvm-libc; f16 and bf16 through the binary64
/// result, rounded once more): log(+-0) = -inf, log(+inf) = +inf, log(1) =
/// +0, a NaN or a negative x gives the canonical NaN. std::nullopt for a
/// format other than f64 / f32 / f16 / bf16.
std::optional<llvm::APInt> fpLogBits(const llvm::fltSemantics &sem,
                                     const llvm::APInt &x);

} // namespace sea

#endif // SEA_DIALECT_SEA_FPMATH_H
