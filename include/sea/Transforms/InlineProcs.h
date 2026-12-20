// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- InlineProcs.h - sea-inline-procs: seaimp.call -> its body *- C++ -*-===//
//
// Elaboration of procedures (docs/design/Procedures.md, section 3;
// lib/Transforms/InlineProcs.cpp): every seaimp.call in a program becomes
// a copy of the callee's lowered body, and the procedures are dropped.
//
//===----------------------------------------------------------------------===//

#ifndef SEA_TRANSFORMS_INLINEPROCS_H
#define SEA_TRANSFORMS_INLINEPROCS_H

#include "mlir/IR/BuiltinOps.h"
#include "mlir/Pass/Pass.h"

namespace sea {

/// Inlines every seaimp.call of every sea.program of `module` and erases
/// the seaimp.proc ops. Returns the number of calls inlined (0 for a module
/// without procedures and calls, which is unchanged), or failure with an
/// error (proc.func-addr, sea-lower-seaimp.postcondition,
/// sea-inline-procs.postcondition). sea-vc and sea-run call it right after
/// parsing and --link, before anything else reads the module.
mlir::FailureOr<uint64_t> inlineProcs(mlir::ModuleOp module);

/// The pass (on a module: the callees are siblings of the programs).
std::unique_ptr<mlir::Pass> createInlineProcsPass();

} // namespace sea

#endif // SEA_TRANSFORMS_INLINEPROCS_H
