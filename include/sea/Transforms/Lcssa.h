// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- Lcssa.h - sea-lcssa: loop-closed SSA over the WTO --------*- C++ -*-===//
//
// Loop-closed SSA for the unroller (docs/design/Unroll.md, "Before
// unrolling: loop-closed SSA"; lib/Transforms/Lcssa.cpp): for every
// component of the weak topological order (sea/Analysis/Wto.h), every value
// defined in it and used outside it reaches its outside uses through block
// arguments of the component's exit blocks.
//
//===----------------------------------------------------------------------===//

#ifndef SEA_TRANSFORMS_LCSSA_H
#define SEA_TRANSFORMS_LCSSA_H

#include "sea/Dialect/Sea/SeaOps.h"

#include "mlir/Pass/Pass.h"

#include <string>

namespace sea {

struct LcssaCounts {
  /// values that had uses outside a component that defines them
  uint64_t values = 0;
  /// exit-block arguments made
  uint64_t exitArgs = 0;
  /// join arguments kept (non-trivial merges of exit arguments)
  uint64_t joinArgs = 0;
  /// uses rewritten
  uint64_t uses = 0;
};

/// Puts `program` into loop-closed SSA form. Every value (block argument
/// or op result of a block of the program's region) defined in a component
/// C and used in a reachable block outside C is passed on C's exit edges
/// into a block argument of the exit block, and its outside uses read the
/// argument, or a join argument where several exits merge (on-demand SSA
/// reconstruction, Braun et al. 2013). Components are closed innermost
/// first, in WTO order. Uses in unreachable blocks are left alone; an
/// edge from an unreachable block passes the value itself. Fails (with
/// an error) only on a postcondition violation (sea-lcssa.postcondition).
mlir::FailureOr<LcssaCounts> formLcssa(ProgramOp program);

/// The first violation of loop-closed form in `program`, or empty: a use
/// in a reachable block B of a value defined in a block D such that some
/// WTO component contains D and not B. The value of a block argument of an
/// exit block is defined there, outside the component it leaves.
std::string checkLcssa(ProgramOp program);

/// The pass.
std::unique_ptr<mlir::Pass> createLcssaPass();

/// On the sea.program after sea-lcssa: its counters (a dictionary of i64
/// attributes: values, exit-args, join-args, uses), only when it changed
/// the program.
inline constexpr llvm::StringLiteral kLcssaStatsAttr = "sea.lcssa";

} // namespace sea

#endif // SEA_TRANSFORMS_LCSSA_H
