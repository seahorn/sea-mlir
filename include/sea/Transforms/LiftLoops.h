// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- LiftLoops.h - sea-lift-loops: CFG loop -> sea.loop -------*- C++ -*-===//
//
// The inverse of sea-inline-loops (docs/design/PureLoops.md, section 2,
// "Lifting CFG loops"; lib/Transforms/LiftLoops.cpp): the loops of a
// program in sea form after sea-lower-seaimp and sea-lcssa, the components
// of its weak topological order, become structured `sea.loop` ops.
//
//===----------------------------------------------------------------------===//

#ifndef SEA_TRANSFORMS_LIFTLOOPS_H
#define SEA_TRANSFORMS_LIFTLOOPS_H

#include "sea/Dialect/Sea/SeaOps.h"

#include "mlir/Pass/Pass.h"

#include <map>
#include <string>

namespace sea {

struct LiftCounts {
  /// CFG loops (WTO components, nested ones included) made sea.loop ops
  uint64_t lifted = 0;
  /// loops that stay CFG loops, by the reason of the refusal: the suffix
  /// of the warning kind `lift.<reason>` (one warning per loop)
  std::map<std::string, uint64_t> refused;
  /// trivial block arguments dropped before lifting (each incoming value
  /// one common value or the argument itself)
  uint64_t trivialArgs = 0;
};

/// Lifts the loops of `program` (its region's CFG) to sea.loop ops,
/// outermost first; a loop whose nest has a loop that cannot be lifted
/// stays a CFG loop with its whole nest (a warning per loop). Fails (with
/// an error) only on a postcondition violation
/// (sea-lift-loops.postcondition).
mlir::FailureOr<LiftCounts> liftLoops(ProgramOp program);

/// The pass.
std::unique_ptr<mlir::Pass> createLiftLoopsPass();

} // namespace sea

#endif // SEA_TRANSFORMS_LIFTLOOPS_H
