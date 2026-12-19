// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- InlineCalls.h - sea-inline-calls: sea.call -> its body ---*- C++ -*-===//
//
// The meaning of a macro call for the VC (docs/design/PureFunctions.md,
// section 3; lib/Transforms/InlineCalls.cpp): every sea.call in a program
// becomes a copy of the callee's body.
//
//===----------------------------------------------------------------------===//

#ifndef SEA_TRANSFORMS_INLINECALLS_H
#define SEA_TRANSFORMS_INLINECALLS_H

#include "sea/Dialect/Sea/SeaOps.h"

#include "mlir/IR/BuiltinOps.h"
#include "mlir/Pass/Pass.h"

namespace sea {

/// Inlines every sea.call of every sea.program of `module` (calls in the
/// copies included) but those of `sea.uf` declarations, which stay. Returns the
/// number of calls inlined, or failure (with an error) on a postcondition
/// violation (sea-inline-calls.postcondition). \p keepOverridden: the calls
/// of a definition that replaced a sea.uf declaration (kUfOverriddenAttrName)
/// stay too, so that sea-instantiate-axioms finds them (sea-vc inlines them
/// after the lowering of lemmas; docs/design/UninterpretedFunctions.md,
/// section 9, "Override").
mlir::FailureOr<uint64_t> inlineCalls(mlir::ModuleOp module,
                                      bool keepOverridden = false);

/// The pass (on a module: it reads the callees, siblings of the programs).
std::unique_ptr<mlir::Pass> createInlineCallsPass();

/// The first op of `program` that is a sea.call of a macro (not of a
/// `sea.uf` declaration, an uninterpreted function whose calls stay), or
/// null.
mlir::Operation *findCallOp(ProgramOp program);

/// Refuses a program with a sea.call of a macro (error lower.call-op): a
/// pass of the VC lowering, whose passes take programs without calls but
/// those of `sea.uf` declarations (docs/design/UninterpretedFunctions.md,
/// section 7).
std::unique_ptr<mlir::Pass> createRefuseCallsPass();

} // namespace sea

#endif // SEA_TRANSFORMS_INLINECALLS_H
