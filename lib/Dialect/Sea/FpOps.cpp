// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- FpOps.cpp - the sea.fp ops: verifiers and assembly -------*- C++ -*-===//
//
// docs/design/FloatingPoint.md, 5.2. Semantics: FpSemantics.cpp; folders:
// SeaOps.cpp (foldByEval).
//
//===----------------------------------------------------------------------===//

#include "sea/Dialect/Sea/FpOps.h"
#include "sea/Dialect/Sea/FpMath.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Dialect/Sea/Semantics.h"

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

bool isFpMathOp(Operation *op) {
  return isa<FpExpOp, FpLogOp, FpSqrtOp, FpRsqrtOp, FpReciprocalOp>(op);
}

bool isFpMathUf(Operation *op) {
  return isa<FpExpOp, FpLogOp, FpRsqrtOp>(op) ||
         (isa<FpSqrtOp, FpReciprocalOp>(op) && fpUlpOf(op));
}

std::optional<uint64_t> fpUlpOf(Operation *op) {
  if (!isFpMathOp(op))
    return std::nullopt;
  if (auto a = op->getAttrOfType<IntegerAttr>("ulp"))
    return a.getValue().getZExtValue();
  return std::nullopt;
}

/// The SMT-LIB short name of a rounding mode, lower case.
static StringRef shortModeName(FpRoundingMode m) {
  switch (m) {
  case FpRoundingMode::to_nearest_even:
    return "rne";
  case FpRoundingMode::downward:
    return "rtn";
  case FpRoundingMode::upward:
    return "rtp";
  case FpRoundingMode::toward_zero:
    return "rtz";
  case FpRoundingMode::to_nearest_away:
    return "rna";
  }
  llvm_unreachable("rounding mode");
}

std::string fpMathFnName(Operation *op) {
  assert(isFpMathOp(op) && "a math op");
  std::string name;
  llvm::raw_string_ostream os(name);
  os << "fn." << op->getName().getStringRef() << "."
     << op->getResult(0).getType();
  if (std::optional<uint64_t> n = fpUlpOf(op)) {
    auto mode = op->getAttrOfType<FpRoundingModeAttr>("roundingmode");
    os << "." << shortModeName(mode.getValue()) << ".ulp" << *n;
  }
  return name;
}

bool isFpMathSpecialInput(Operation *op, const llvm::APInt &x) {
  const llvm::fltSemantics &sem =
      cast<FloatType>(op->getResult(0).getType()).getFloatSemantics();
  llvm::APFloat v(sem, x);
  if (v.isNaN() || v.isInfinity() || v.isZero())
    return true;
  return v.isNegative() && isa<FpLogOp, FpSqrtOp, FpRsqrtOp>(op);
}

FpBoundCheck checkFpBound(Operation *op, const llvm::APInt &x,
                          const llvm::APInt &y) {
  std::optional<FpResult> r = evalFpOp(op, {x});
  assert(r && "a math op has a value");
  FpBoundCheck c{r->bits, std::nullopt, false};
  const llvm::fltSemantics &sem =
      cast<FloatType>(op->getResult(0).getType()).getFloatSemantics();
  c.steps = fpSteps(sem, y, c.ref);
  std::optional<uint64_t> n = fpUlpOf(op);
  if (!n || isFpMathSpecialInput(op, x))
    c.within = y == c.ref;
  else
    c.within = c.steps && *c.steps <= *n;
  return c;
}

APInt fpMathDrawWithin(Operation *op, const APInt &x, uint64_t pick) {
  FpBoundCheck c = checkFpBound(op, x, x);
  std::optional<uint64_t> n = fpUlpOf(op);
  if (!n || isFpMathSpecialInput(op, x))
    return c.ref;
  const llvm::fltSemantics &sem =
      cast<FloatType>(op->getResult(0).getType()).getFloatSemantics();
  // k steps in the encoding: the magnitude moves by k, the sign stays
  // (fpSteps' measure), clamped to [+-0, +-inf]
  int64_t k = int64_t(pick % (2 * *n + 1)) - int64_t(*n);
  unsigned w = c.ref.getBitWidth();
  APInt signBit = APInt::getSignMask(w);
  APInt mag = c.ref & ~signBit;
  APInt infMag = llvm::APFloat::getInf(sem).bitcastToAPInt();
  // |k| < 2^31 (M15); at most the distance to inf, so it fits in w bits
  APInt step(
      w, std::min<uint64_t>(uint64_t(k < 0 ? -k : k), infMag.getZExtValue()));
  APInt m = mag;
  if (k >= 0)
    m = (infMag - mag).ult(step) ? infMag : mag + step;
  else
    m = mag.ult(step) ? APInt::getZero(w) : mag - step;
  APInt y = (c.ref & signBit) | m;
  return checkFpBound(op, x, y).within ? y : c.ref;
}

/// `ulp`: 1 <= n < 2^31 (FpMath.md, M15)
static LogicalResult verifyUlp(Operation *op) {
  auto a = op->getAttrOfType<IntegerAttr>("ulp");
  if (!a)
    return success();
  int64_t n = a.getValue().getSExtValue();
  if (n >= 1 && n < (int64_t(1) << 31))
    return success();
  return op->emitOpError("ulp = ")
         << n
         << " is not a bound: 1 <= n < 2^31 (omit the attribute for the "
            "correctly rounded op; docs/design/FpMath.md, M15) (fp.ulp)";
}

LogicalResult FpSqrtOp::verify() { return verifyUlp(*this); }

LogicalResult FpReciprocalOp::verify() { return verifyUlp(*this); }

LogicalResult FpExpOp::verify() {
  if (failed(verifyUlp(*this)))
    return failure();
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
  if (failed(verifyUlp(*this)))
    return failure();
  return verifyNearestOnly(*this, getRoundingmode(), "log");
}

LogicalResult FpRsqrtOp::verify() {
  if (failed(verifyUlp(*this)))
    return failure();
  return verifyNearestOnly(*this, getRoundingmode(), "rsqrt");
}

LogicalResult FpConvertOp::verify() {
  if (getInput().getType() == getType())
    return emitOpError("converts ")
           << getType() << " to itself (a conversion is between two formats)";
  return success();
}

bool encodesFpTerms(Operation *op) {
  // sqrt / reciprocal with ulp are uninterpreted functions (isFpMathUf),
  // no FP term
  if (isa<FpSqrtOp, FpReciprocalOp>(op))
    return !fpUlpOf(op);
  return isa<FpAddOp, FpSubOp, FpMulOp, FpDivOp, FpFmaOp, FpConvertOp,
             FpFromSIOp, FpFromUIOp, FpToSIOp, FpToUIOp>(op);
}

bool isSaturatingFpToInt(Operation *op) {
  if (auto o = dyn_cast<FpToSIOp>(op))
    return o.getSaturating();
  if (auto o = dyn_cast<FpToUIOp>(op))
    return o.getSaturating();
  return false;
}

} // namespace sea
