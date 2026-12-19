// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- FpOps.h - helpers of the sea.fp ops ----------------------*- C++ -*-===//
//
// The class mask of sea.fp.class (the bits of llvm.is.fpclass) and its
// assembly form, and the canonical NaN of each format
// (docs/design/FloatingPoint.md, 5.2 and 6).
//
//===----------------------------------------------------------------------===//

#ifndef SEA_DIALECT_SEA_FPOPS_H
#define SEA_DIALECT_SEA_FPOPS_H

#include "mlir/IR/BuiltinAttributes.h"
#include "mlir/IR/OpImplementation.h"
#include "llvm/ADT/APFloat.h"
#include "llvm/ADT/APInt.h"

#include <cstdint>
#include <optional>
#include <string>

namespace sea {

/// The class bits of sea.fp.class, those of `llvm.is.fpclass` (LangRef):
/// bit 0 snan .. bit 9 pinf.
enum FpClassBit : uint32_t {
  kFpSNan = 1u << 0,
  kFpQNan = 1u << 1,
  kFpNInf = 1u << 2,
  kFpNNormal = 1u << 3,
  kFpNSubnormal = 1u << 4,
  kFpNZero = 1u << 5,
  kFpPZero = 1u << 6,
  kFpPSubnormal = 1u << 7,
  kFpPNormal = 1u << 8,
  kFpPInf = 1u << 9,
  kFpAllClasses = (1u << 10) - 1,
};

/// The class bit of the value \p x (exactly one bit).
uint32_t fpClassOf(const llvm::APFloat &x);

/// The environment's NaN pattern of a format (`nan = canonical`: sign 0,
/// quiet bit 1, payload 0): f64 0x7FF8000000000000, f32 0x7FC00000, f16
/// 0x7E00, bf16 0x7FC0.
llvm::APInt canonicalNaNBits(const llvm::fltSemantics &sem);

/// True if \p op is a sea.fp.to_si / to_ui with the unit attribute
/// `saturating` (a source that saturates by definition, llvm.fptosi.sat):
/// its saturated values are no over-definition (5.2, D10).
bool isSaturatingFpToInt(mlir::Operation *op);

/// True if the VC encodes \p op with FP terms (FloatingPoint.md, 7.3): the
/// arithmetic ops (sqrt / reciprocal without ulp) and the conversions.
/// sea.fp.cmp, sea.fp.class and sea.bitcast are bit-vector logic: no FP
/// term, every backend.
bool encodesFpTerms(mlir::Operation *op);

/// True for the math ops that take a declared error bound `{ulp = n}`:
/// sea.fp.exp / log / sqrt / rsqrt / reciprocal (docs/design/FpMath.md).
bool isFpMathOp(mlir::Operation *op);

/// True for the math ops that have no exact VC encoding, which sea-vc
/// --fp-math=uf makes uninterpreted functions (FpMath.md, M11): exp, log
/// and rsqrt always, sqrt and reciprocal with `ulp`.
bool isFpMathUf(mlir::Operation *op);

/// The declared bound n of a math op, none without `ulp` (or for another op).
std::optional<uint64_t> fpUlpOf(mlir::Operation *op);

/// The VC name of the function a math op computes (FpMath.md, M12):
/// `fn.sea.fp.<op>.<type>` without `ulp`, `fn.sea.fp.<op>.<type>.<mode>.ulp<n>`
/// with one (mode: rne, rtn, rtp, rtz, rna). One function per name across
/// the module (5.2).
std::string fpMathFnName(mlir::Operation *op);

/// True if \p x (bits of the op's type) is a special input of math op
/// \p op (FpMath.md, 2.3 and 5.1 rule 1): NaN, +-inf, +-0, and a negative
/// value for log / sqrt / rsqrt. A bounded op's value there is the
/// reference.
bool isFpMathSpecialInput(mlir::Operation *op, const llvm::APInt &x);

/// A value \p y of math op \p op at argument \p x checked against its
/// declared bound (FpMath.md, 5.1): `ref` the correctly rounded value,
/// `steps` the distance in the encoding when both are non-NaN with one
/// sign, `within` whether \p y is an allowed value (for an op without
/// `ulp`: y == ref).
struct FpBoundCheck {
  llvm::APInt ref;
  std::optional<uint64_t> steps;
  bool within = false;
};
FpBoundCheck checkFpBound(mlir::Operation *op, const llvm::APInt &x,
                          const llvm::APInt &y);

/// A value of math op \p op at argument \p x that its declaration allows,
/// chosen by \p pick (a random draw, FpMath.md 6.2): the reference's
/// magnitude moved by k encodings, k = pick mod (2n + 1) - n for `ulp n`,
/// clamped at +-0 and +-inf, the sign kept; the reference if checkFpBound
/// rejects the result, for an op without `ulp` and on a special input.
llvm::APInt fpMathDrawWithin(mlir::Operation *op, const llvm::APInt &x,
                             uint64_t pick);

/// The class list of sea.fp.class: `[nan, inf]`, names of the single
/// classes and the unions (nan, inf, normal, subnormal, zero, finite).
/// The printer writes each union whose classes are all in the mask (finite
/// before normal / subnormal / zero), then the remaining single classes,
/// in bit order.
mlir::ParseResult parseFpClassMask(mlir::OpAsmParser &parser,
                                   mlir::IntegerAttr &mask);
void printFpClassMask(mlir::OpAsmPrinter &printer, mlir::Operation *op,
                      mlir::IntegerAttr mask);

} // namespace sea

#endif // SEA_DIALECT_SEA_FPOPS_H
