// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- FpOps.cpp - the sea.fp ops: verifiers and assembly -------*- C++ -*-===//
//
// docs/design/FloatingPoint.md, 5.2. Semantics: FpSemantics.cpp; folders:
// SeaOps.cpp (foldByEval).
//
//===----------------------------------------------------------------------===//

#include "sea/Dialect/Sea/FpOps.h"
#include "sea/Dialect/Sea/SeaOps.h"

#include "mlir/IR/Builders.h"

using namespace mlir;

namespace sea {

namespace {
struct ClassName {
  llvm::StringLiteral name;
  uint32_t bits;
};
} // namespace

/// The unions, in the printer's order (finite before its parts), then the
/// single classes in bit order.
static constexpr ClassName kUnions[] = {
    {"nan", kFpSNan | kFpQNan},
    {"inf", kFpNInf | kFpPInf},
    {"finite", kFpNNormal | kFpNSubnormal | kFpNZero | kFpPZero |
                   kFpPSubnormal | kFpPNormal},
    {"normal", kFpNNormal | kFpPNormal},
    {"subnormal", kFpNSubnormal | kFpPSubnormal},
    {"zero", kFpNZero | kFpPZero},
};
static constexpr ClassName kSingles[] = {
    {"snan", kFpSNan},
    {"qnan", kFpQNan},
    {"ninf", kFpNInf},
    {"nnormal", kFpNNormal},
    {"nsubnormal", kFpNSubnormal},
    {"nzero", kFpNZero},
    {"pzero", kFpPZero},
    {"psubnormal", kFpPSubnormal},
    {"pnormal", kFpPNormal},
    {"pinf", kFpPInf},
};

ParseResult parseFpClassMask(OpAsmParser &parser, IntegerAttr &mask) {
  uint32_t m = 0;
  auto one = [&]() -> ParseResult {
    SMLoc loc = parser.getCurrentLocation();
    StringRef name;
    if (parser.parseKeyword(&name))
      return failure();
    for (const ClassName &c : kUnions)
      if (c.name == name) {
        m |= c.bits;
        return success();
      }
    for (const ClassName &c : kSingles)
      if (c.name == name) {
        m |= c.bits;
        return success();
      }
    return parser.emitError(loc) << "unknown floating-point class '" << name
                                 << "' (snan, qnan, ninf, nnormal, "
                                    "nsubnormal, nzero, pzero, psubnormal, "
                                    "pnormal, pinf, nan, inf, normal, "
                                    "subnormal, zero, finite)";
  };
  if (parser.parseCommaSeparatedList(OpAsmParser::Delimiter::Square, one))
    return failure();
  mask = parser.getBuilder().getI32IntegerAttr(m);
  return success();
}

void printFpClassMask(OpAsmPrinter &printer, Operation *, IntegerAttr mask) {
  uint32_t m = static_cast<uint32_t>(mask.getValue().getZExtValue());
  SmallVector<StringRef> names;
  for (const ClassName &c : kUnions)
    if ((m & c.bits) == c.bits) {
      names.push_back(c.name);
      m &= ~c.bits;
    }
  for (const ClassName &c : kSingles)
    if (m & c.bits)
      names.push_back(c.name);
  printer << "[";
  llvm::interleaveComma(names, printer);
  printer << "]";
}

LogicalResult FpClassOp::verify() {
  uint32_t m = static_cast<uint32_t>(getMask());
  if (m == 0)
    return emitOpError("needs at least one class (an empty mask is always 0)");
  if (m & ~kFpAllClasses)
    return emitOpError("mask has bits above the 10 classes of llvm.is.fpclass");
  return success();
}

LogicalResult FpExpOp::verify() {
  // correct rounding is implemented to nearest even only (FloatingPoint.md,
  // D24)
  if (getRoundingmode() != FpRoundingMode::to_nearest_even)
    return emitOpError("rounding mode ")
           << stringifyFpRoundingMode(getRoundingmode())
           << " is not supported: sea.fp.exp is correctly rounded to nearest "
              "even only (docs/design/FloatingPoint.md, D24) "
              "(fp.exp-rounding-mode)";
  return success();
}

/// log / rsqrt: correctly rounded to nearest even only (FpMath.md, M6)
static LogicalResult verifyNearestOnly(Operation *op, FpRoundingMode mode,
                                       StringRef name) {
  if (mode == FpRoundingMode::to_nearest_even)
    return success();
  return op->emitOpError("rounding mode ")
         << stringifyFpRoundingMode(mode) << " is not supported: sea.fp."
         << name
         << " is correctly rounded to nearest even only "
            "(docs/design/FpMath.md, M6) (fp."
         << name << "-rounding-mode)";
}

LogicalResult FpLogOp::verify() {
  return verifyNearestOnly(*this, getRoundingmode(), "log");
}

LogicalResult FpRsqrtOp::verify() {
  return verifyNearestOnly(*this, getRoundingmode(), "rsqrt");
}

LogicalResult FpConvertOp::verify() {
  if (getInput().getType() == getType())
    return emitOpError("converts ")
           << getType() << " to itself (a conversion is between two formats)";
  return success();
}

bool encodesFpTerms(Operation *op) {
  return isa<FpAddOp, FpSubOp, FpMulOp, FpDivOp, FpFmaOp, FpSqrtOp,
             FpReciprocalOp, FpConvertOp, FpFromSIOp, FpFromUIOp, FpToSIOp,
             FpToUIOp>(op);
}

bool isSaturatingFpToInt(Operation *op) {
  if (auto o = dyn_cast<FpToSIOp>(op))
    return o.getSaturating();
  if (auto o = dyn_cast<FpToUIOp>(op))
    return o.getSaturating();
  return false;
}

} // namespace sea
