// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- MemChain.h - linearity of a Mem-SSA chain ----------------*- C++ -*-===//
//
// The linearity check of sea-erase-mem-ssa (docs/design/SeaImp.md,
// "Erasing memory SSA"), shared with sea-promote-allocas
// (docs/design/PromoteAllocas.md): at every op that reads or consumes a
// version of a memory, that version is the current one (the last one made
// on every path from the entry), and a block has at most one argument of
// the memory. The current version is a forward dataflow over the CFG (per
// block: the memory argument, else the version all reachable predecessors
// leave, else none; roots and updates make a new one). Unreachable blocks
// are not checked.
//
//===----------------------------------------------------------------------===//

#ifndef SEA_TRANSFORMS_MEMCHAIN_H
#define SEA_TRANSFORMS_MEMCHAIN_H

#include "sea/Dialect/Sea/SeaOps.h"

#include "mlir/IR/Region.h"
#include "llvm/ADT/STLFunctionalExtras.h"

#include <optional>
#include <string>

namespace sea {

/// A sea.mem.nondet or sea.mem.const (a memory that starts a chain).
bool isMemRoot(mlir::Operation *op);

/// The memory operand an update (store, memset, memmove, memhavoc,
/// mem.fill, box.set, reset_modified) consumes, or null if `op` is no
/// update.
mlir::Value consumedMemOf(mlir::Operation *op);

/// The first place where a chain is not linear.
struct MemChainViolation {
  /// The op that uses a version that is not the current one; for a block
  /// with two arguments of the memory, the block's first op.
  mlir::Operation *at = nullptr;
  /// What is wrong, without a pass prefix.
  std::string what;
};

/// Checks the chain made of the memory values of `body` (its top level)
/// that `inClass` admits; roots and updates whose result it admits make
/// new versions, uses it admits are checked. With `inClass` admitting every
/// memory value this is sea-erase-mem-ssa's check of a program with one
/// memory. None if the chain is linear.
std::optional<MemChainViolation>
checkMemChainLinear(mlir::Region &body,
                    llvm::function_ref<bool(mlir::Value)> inClass);

} // namespace sea

#endif // SEA_TRANSFORMS_MEMCHAIN_H
