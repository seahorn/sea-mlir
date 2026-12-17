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
/// arithmetic ops and the conversions. sea.fp.cmp, sea.fp.class and
/// sea.bitcast are bit-vector logic: no FP term, every backend.
bool encodesFpTerms(mlir::Operation *op);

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
