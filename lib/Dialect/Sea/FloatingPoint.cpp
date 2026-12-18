// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- FloatingPoint.cpp - float types and the FP environment ---*- C++ -*-===//

#include "sea/Dialect/Sea/FloatingPoint.h"

#include "sea/Dialect/Sea/SeaTypes.h"

#include "mlir/IR/BuiltinAttributes.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/BuiltinTypes.h"
#include "llvm/ADT/SmallString.h"

using namespace mlir;

namespace sea {

bool isSeaFloat(Type t) {
  return isa<Float64Type, Float32Type, Float16Type, BFloat16Type>(t);
}

bool containsSeaFloat(Type t) {
  if (auto s = dyn_cast<StructType>(t))
    return llvm::any_of(s.getFields(), containsSeaFloat);
  return isSeaFloat(t);
}

bool hasFloatValue(Operation *op) {
  if (llvm::any_of(op->getOperandTypes(), containsSeaFloat) ||
      llvm::any_of(op->getResultTypes(), containsSeaFloat))
    return true;
  for (Region &r : op->getRegions())
    for (Block &b : r)
      if (llvm::any_of(b.getArgumentTypes(), containsSeaFloat))
        return true;
  return false;
}

std::string FpEnv::text() const {
  return "nan=" + nan + " denormal=" + denormal + " fp_to_int=" + fpToInt;
}

namespace {
/// A key of the environment, its one supported value, and the open item
/// (FloatingPoint.md, section 11) of the values refused today.
struct FpEnvKey {
  llvm::StringLiteral key, supported, openItem;
};
constexpr FpEnvKey kFpEnvKeys[] = {
    {"nan", "canonical", "O3 fp-nan-propagate"},
    {"denormal", "ieee", "O4 fp-no-subnormal / O5 fp-ftz-daz"},
    {"fp_to_int", "saturate", "O6 fp-to-int-in-range"},
};
} // namespace

LogicalResult verifyFpEnvAttr(Operation *op, Attribute a) {
  if (!isa<ModuleOp>(op))
    return op->emitError() << "'" << kFpEnvAttrName
                           << "' belongs on a module (fp.env-key)";
  auto dict = dyn_cast<DictionaryAttr>(a);
  if (!dict)
    return op->emitError() << "'" << kFpEnvAttrName
                           << "' must be a dictionary of nan, denormal and "
                              "fp_to_int (fp.env-key)";
  for (NamedAttribute e : dict) {
    StringRef k = e.getName().getValue();
    const FpEnvKey *known = llvm::find_if(
        kFpEnvKeys, [&](const FpEnvKey &x) { return x.key == k; });
    if (known == std::end(kFpEnvKeys))
      return op->emitError()
             << "unknown key '" << k
             << "' in sea.fp_env (the keys are nan, denormal, fp_to_int) "
                "(fp.env-key)";
    auto s = dyn_cast<StringAttr>(e.getValue());
    if (!s || s.getValue() != known->supported)
      return op->emitError()
             << "sea.fp_env " << k << " = " << e.getValue()
             << " is not supported: only \"" << known->supported
             << "\" (open item " << known->openItem
             << ", docs/design/FloatingPoint.md) (fp.env-unsupported)";
  }
  for (const FpEnvKey &x : kFpEnvKeys)
    if (!dict.get(x.key))
      return op->emitError() << "sea.fp_env has no key '" << x.key
                             << "' (all three of nan, denormal, fp_to_int "
                                "are required) (fp.env-missing)";
  return success();
}

std::optional<FpEnv> fpEnvOf(Operation *op) {
  auto module = dyn_cast<ModuleOp>(op);
  if (!module)
    module = op->getParentOfType<ModuleOp>();
  if (!module)
    return std::nullopt;
  auto dict = module->getAttrOfType<DictionaryAttr>(kFpEnvAttrName);
  if (!dict)
    return std::nullopt;
  auto get = [&](StringRef k) -> std::string {
    if (auto s = dict.getAs<StringAttr>(k))
      return s.getValue().str();
    return "";
  };
  return FpEnv{get("nan"), get("denormal"), get("fp_to_int")};
}

void copyFpEnv(Operation *from, ModuleOp to) {
  auto module = dyn_cast<ModuleOp>(from);
  if (!module)
    module = from->getParentOfType<ModuleOp>();
  if (!module)
    return;
  if (Attribute env = module->getAttr(kFpEnvAttrName))
    to->setAttr(kFpEnvAttrName, env);
}

LogicalResult verifyFpEnvPresent(Operation *op) {
  auto module = op->getParentOfType<ModuleOp>();
  if (module && module->hasAttr(kFpEnvAttrName))
    return success();
  return op->emitOpError()
         << "needs the FP environment: its value can depend on it, and the "
            "enclosing module has no '"
         << kFpEnvAttrName
         << "' (docs/design/FloatingPoint.md, section 6) (fp.env-missing)";
}

bool dependsOnFpEnv(Operation *op) { return op->hasTrait<FpEnvDependent>(); }

std::string floatValueText(Type t, const llvm::APInt &bits) {
  auto ft = cast<FloatType>(t);
  llvm::APFloat f(ft.getFloatSemantics(), bits);
  std::string sign = f.isNegative() ? "-" : "";
  if (f.isNaN())
    return sign + (f.isSignaling() ? "snan" : "nan");
  if (f.isInfinity())
    return sign + "inf";
  if (f.isZero())
    return sign + "0";
  llvm::SmallString<32> s;
  // the format's natural precision (reads back as the same value)
  f.toString(s, /*FormatPrecision=*/0, /*FormatMaxPadding=*/3);
  return s.str().str();
}

} // namespace sea
