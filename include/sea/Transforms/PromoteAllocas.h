// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- PromoteAllocas.h - private stack cells -> seaimp vars ----*- C++ -*-===//
//
// sea-promote-allocas (docs/design/PromoteAllocas.md;
// lib/Transforms/PromoteAllocas.cpp): LLVM's mem2reg / SROA scalar split on
// a program in CFG form. A `sea.alloca` whose pointer passes one syntactic
// escape check (`sea::PrivateObjects::check`, no alias analysis) has every
// load and store of it replaced by `seaimp.get` / `seaimp.set` of one
// integer variable per slot; `sea-lower-seaimp` then makes SSA values. An
// object that fails the check stays in memory with a counted reason.
//
//===----------------------------------------------------------------------===//

#ifndef SEA_TRANSFORMS_PROMOTEALLOCAS_H
#define SEA_TRANSFORMS_PROMOTEALLOCAS_H

#include "sea/Dialect/Sea/SeaOps.h"

#include "mlir/Pass/Pass.h"
#include "llvm/ADT/APInt.h"

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace sea {

/// A slot of an object: the bytes [offset, offset + width / 8).
struct PromoteSlotKey {
  int64_t offset = 0;
  unsigned width = 0; // bits
  bool operator<(const PromoteSlotKey &o) const {
    return offset != o.offset ? offset < o.offset : width < o.width;
  }
  bool operator==(const PromoteSlotKey &o) const {
    return offset == o.offset && width == o.width;
  }
};

/// What the escape check asks beyond "the pointer does not escape".
struct PrivateCheckOptions {
  /// sea-promote-allocas: the accesses are slots (pairwise equal or
  /// disjoint), on a memory of byte cells or aligned words over bytes, and
  /// an object outside the entry block of an irreducible program stays.
  /// Off (sea-isolate-allocas): any integer accesses of the object.
  bool slots = true;
  /// Admit `ptr.add` / `ptr.index` of O with non-constant offsets (their
  /// accesses are not checked in bounds); off: reason `symbolic-offset`.
  /// Only with `slots` off (a slot needs a constant offset).
  bool symbolicOffsets = false;
};

/// The verdict of the escape check on one object.
struct PrivateObject {
  /// Empty: private (promotable); else the reason it stays in memory: the
  /// first by rank, the one the `promote.kept:` line counts (the warning
  /// is `surprise`'s).
  std::string reason;
  /// What failed, for the warning.
  std::string detail;
  /// Where (the use, or the alloca).
  mlir::Operation *at = nullptr;
  /// The first reason that is no array reason (isArrayKeepReason), with
  /// its detail and place, when one applies: the warning even when
  /// `reason`, the counted one, is an array reason (a memset buffer also
  /// read out of bounds). Empty when every reason found is an array one.
  std::string surprise;
  std::string surpriseDetail;
  mlir::Operation *surpriseAt = nullptr;
  /// Private objects: the slots (sorted, pairwise disjoint), the loads and
  /// stores of the object, and the root of the memory they access (null
  /// when there is no access).
  std::vector<PromoteSlotKey> slots;
  std::vector<mlir::Operation *> accesses;
  mlir::Operation *root = nullptr;
  /// some access is at an offset that is not a constant (symbolicOffsets)
  bool symbolic = false;
  explicit operator bool() const { return reason.empty(); }
};

/// The escape check, for every sea.alloca of one program; program-wide
/// facts (int-to-ptr, the memory classes and their chains) are computed
/// once. Reads only. Shared with sea-isolate-allocas (options).
class PrivateObjects {
public:
  explicit PrivateObjects(ProgramOp program);
  ~PrivateObjects();
  PrivateObject check(AllocaOp alloca, const PrivateCheckOptions &opts = {});

private:
  struct Impl;
  std::unique_ptr<Impl> impl;
};

/// The check of one object (builds the program-wide facts of its program).
PrivateObject privateObject(AllocaOp alloca);

/// The reasons, in the order the check reports them (the first that
/// applies wins).
llvm::ArrayRef<llvm::StringLiteral> promoteKeepReasons();

/// Whether `reason` only says the object is used as an array, not as
/// scalar cells (symbolic-offset, range-op, size, box-body): an ordinary
/// outcome, such as the tiles a loop rule claims, reported as the log
/// event promote.kept-array / isolate.kept-array (level 2) and on the
/// count lines, not as a warning. The other reasons (escapes, the memory
/// chain, the program's shape, out-of-bounds, overlapping widths, ...) are
/// warnings: the object or the pipeline is likely not what the user
/// expects. A kept object warns on its first such reason
/// (PrivateObject::surprise) even when the counted reason is an array
/// one (docs/design/PromoteAllocas.md, section 1).
bool isArrayKeepReason(llvm::StringRef reason);

/// One promoted slot (for tests: which variable holds which bytes).
struct PromotedSlot {
  uint64_t allocaSite = 0;
  PromoteSlotKey slot;
  /// the seaimp.var's site
  uint64_t varSite = 0;
  /// the sea.nondet made at the alloca for its initial value (a
  /// sea.mem.nondet root), if any load reads the slot
  std::optional<uint64_t> initSite;
  /// the constant the slot starts with (a sea.mem.const root)
  std::optional<llvm::APInt> splat;
};

struct PromoteCounts {
  uint64_t objects = 0, promoted = 0, kept = 0, slots = 0;
  /// kept objects by reason
  std::map<std::string, uint64_t> keptBy;
  /// every object's verdict, by alloca site (empty: promoted)
  std::map<uint64_t, std::string> verdict;
  std::vector<PromotedSlot> promotedSlots;
};

/// Promotes the private objects of `program` (the result holds seaimp ops:
/// run sea-lower-seaimp next). Warns `promote.kept-<surprise>` per kept
/// object that has a reason other than an array reason, else logs it
/// (promote.kept-array, isArrayKeepReason); with `report`, prints the
/// `promote:` / `promote.kept:` lines on stderr. Fails only on a postcondition
/// violation (sea-promote-allocas.postcondition).
mlir::FailureOr<PromoteCounts> promoteAllocas(ProgramOp program,
                                              bool report = false);

/// The pass.
std::unique_ptr<mlir::Pass> createPromoteAllocasPass();

} // namespace sea

#endif // SEA_TRANSFORMS_PROMOTEALLOCAS_H
