// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- IsolateAllocas.h - private stack objects -> own memories -*- C++ -*-===//
//
// sea-isolate-allocas (docs/design/PromoteAllocas.md, section 6;
// lib/Transforms/IsolateAllocas.cpp): a `sea.alloca` whose pointer passes
// the escape check of sea-promote-allocas (`sea::PrivateObjects`, without
// its slot conditions) moves out of the memory it lives in into a memory
// of its own: a `seaimp` region variable, its loads and stores the region
// ops on it; `sea-lower-seaimp` then builds the new memory's chain. An
// object that fails the check stays with a counted reason.
//
//===----------------------------------------------------------------------===//

#ifndef SEA_TRANSFORMS_ISOLATEALLOCAS_H
#define SEA_TRANSFORMS_ISOLATEALLOCAS_H

#include "sea/Dialect/Sea/SeaOps.h"

#include "mlir/Pass/Pass.h"

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace sea {

struct IsolateOptions {
  /// Isolate objects accessed at offsets that are not constants (their
  /// accesses may leave the object; docs/design/PromoteAllocas.md, 6.3).
  /// Off: such an object stays, reason `symbolic-offset`.
  bool symbolicOffsets = false;
};

/// One isolated object (for tests: where its new memory starts).
struct IsolatedObject {
  uint64_t allocaSite = 0;
  /// the region variable's site (its sea.mem.nondet after lowering), none
  /// for a constant start (`init`) or an object without accesses
  std::optional<uint64_t> varSite;
  /// the site of the memory root the object's cells came from (a
  /// sea.mem.nondet), if any
  std::optional<uint64_t> rootSite;
  /// some access at a non-constant offset
  bool symbolic = false;
};

struct IsolateCounts {
  uint64_t objects = 0, isolated = 0, kept = 0, memories = 0, symbolic = 0;
  /// kept objects by reason
  std::map<std::string, uint64_t> keptBy;
  /// every object's verdict, by alloca site (empty: isolated)
  std::map<uint64_t, std::string> verdict;
  std::vector<IsolatedObject> isolatedObjects;
};

/// Isolates the private objects of `program` (the result holds seaimp ops:
/// run sea-lower-seaimp next). Warns `isolate.kept-<surprise>` per kept
/// object that has a reason other than an array reason, or
/// `isolate.kept-symbolic-offset` (the option isolates it), else logs it
/// (isolate.kept-array, isArrayKeepReason); with `report`, prints the
/// `isolate:` / `isolate.kept:` lines on stderr. Fails only on a postcondition
/// violation (sea-isolate-allocas.postcondition).
mlir::FailureOr<IsolateCounts> isolateAllocas(ProgramOp program,
                                              const IsolateOptions &opts,
                                              bool report = false);

/// The pass.
std::unique_ptr<mlir::Pass> createIsolateAllocasPass();

} // namespace sea

#endif // SEA_TRANSFORMS_ISOLATEALLOCAS_H
