// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- InlineLoops.h - sea-inline-loops: sea.loop -> CFG loop ---*- C++ -*-===//
//
// The CFG form of the structured loops (docs/design/PureLoops.md, section
// 3; lib/Transforms/InlineLoops.cpp): the definition of sea.loop for the
// VC, which unrolls the CFG loop with sea-lcssa and sea-unroll.
//
//===----------------------------------------------------------------------===//

#ifndef SEA_TRANSFORMS_INLINELOOPS_H
#define SEA_TRANSFORMS_INLINELOOPS_H

#include "sea/Dialect/Sea/SeaOps.h"

#include "mlir/Pass/Pass.h"

namespace sea {

/// Inlines every sea.loop of `program` (nested ones included) into a CFG
/// loop of the enclosing region. Returns the number of loops inlined, or
/// failure (with an error) on a postcondition violation
/// (sea-inline-loops.postcondition).
mlir::FailureOr<uint64_t> inlineLoops(ProgramOp program);

/// The pass.
std::unique_ptr<mlir::Pass> createInlineLoopsPass();

/// Refuses a program with a sea.loop (error lower.loop-op): the first
/// pass of the VC lowering, whose passes take CFG programs only.
std::unique_ptr<mlir::Pass> createRefuseLoopsPass();

} // namespace sea

#endif // SEA_TRANSFORMS_INLINELOOPS_H
