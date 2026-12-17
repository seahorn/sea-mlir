// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- FloatingPoint.h - float types and the FP environment -----*- C++ -*-===//
//
// Floating-point values in sea (docs/design/FloatingPoint.md): the builtin
// types f64, f32, f16 and bf16, held as the bits of their IEEE encoding (APInt
// in sea-run, a bit-vector of the format's width in the VC). The FP environment
// is the module attribute `sea.fp_env` (section 6), with one supported value
// per key today: nan = canonical, denormal = ieee, fp_to_int = saturate.
//
//===----------------------------------------------------------------------===//

#ifndef SEA_DIALECT_SEA_FLOATINGPOINT_H
#define SEA_DIALECT_SEA_FLOATINGPOINT_H

#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/OpDefinition.h"
#include "mlir/IR/Types.h"
#include "llvm/ADT/APFloat.h"
#include "llvm/ADT/StringRef.h"

#include <optional>
#include <string>

namespace sea {

/// f64, f32, f16 or bf16: the float types sea values may have (D2).
bool isSeaFloat(mlir::Type t);

/// True if \p t is a float or a struct with a float leaf (nested structs
/// included).
bool containsSeaFloat(mlir::Type t);

/// True if \p op has an operand, result or block argument of one of its
/// regions that is a float or a struct with a float leaf.
bool hasFloatValue(mlir::Operation *op);

/// The module attribute holding the FP environment.
inline constexpr llvm::StringLiteral kFpEnvAttrName = "sea.fp_env";

/// The FP environment of a module (section 6): each key's value. Every
/// verified environment has the supported values only.
struct FpEnv {
  std::string nan, denormal, fpToInt;
  /// `nan=canonical denormal=ieee fp_to_int=saturate` (the `fp.env:` line).
  std::string text() const;
};

/// The environment of \p op's enclosing module (\p op itself if it is a
/// module), or none: no module (a detached op) or no `sea.fp_env`.
std::optional<FpEnv> fpEnvOf(mlir::Operation *op);

/// Copies the `sea.fp_env` of \p from's enclosing module (\p from itself
/// if it is a module), if any, onto module \p to: for the tools that move a
/// program into a module of its own (a job's part, a cut query), whose FP
/// ops need the environment they were written under.
void copyFpEnv(mlir::Operation *from, mlir::ModuleOp to);

/// The verifier of the `sea.fp_env` attribute on \p op: a module, a
/// dictionary of the three keys with string values. Errors: fp.env-key (an
/// unknown key, or the attribute not a dictionary on a module),
/// fp.env-missing (a key missing), fp.env-unsupported (a value other than
/// the supported one, naming its open item).
mlir::LogicalResult verifyFpEnvAttr(mlir::Operation *op, mlir::Attribute a);

/// fp.env-missing on \p op when its enclosing module has no environment:
/// the rule for every op whose value can depend on a key (section 6, the
/// sea.fp family; FpEnvDependent).
mlir::LogicalResult verifyFpEnvPresent(mlir::Operation *op);

/// The trait of the ops whose value can depend on the FP environment (the
/// sea.fp family, FloatingPoint.md S1b on): its verifier requires
/// `sea.fp_env` on the enclosing module, and sea-run prints the `fp.env:`
/// line of a run that executes one.
template <typename ConcreteType>
class FpEnvDependent
    : public mlir::OpTrait::TraitBase<ConcreteType, FpEnvDependent> {
public:
  static mlir::LogicalResult verifyTrait(mlir::Operation *op) {
    return verifyFpEnvPresent(op);
  }
};

/// True if \p op has the FpEnvDependent trait (any op type).
bool dependsOnFpEnv(mlir::Operation *op);

/// The value of float bits \p bits of type \p t as APFloat renders it, for
/// prints: `1.5`, `-0`, `inf`, `-inf`, `nan` (quiet, `-nan` with the sign
/// bit), `snan` / `-snan` (signalling); payloads show in the bits only.
std::string floatValueText(mlir::Type t, const llvm::APInt &bits);

} // namespace sea

#endif // SEA_DIALECT_SEA_FLOATINGPOINT_H
