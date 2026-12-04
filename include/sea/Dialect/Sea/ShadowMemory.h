// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- ShadowMemory.h - which memory values are shadow memories -*- C++ -*-===//
//
// A shadow memory is a memory version whose Mem-SSA chain starts at
// `sea.mem.const ... shadow` (docs/design/ShadowMemories.md). Its accesses
// are no program accesses: no memory-safety check in the interpreter, no
// A-INB condition in the VC, no check in sea-check-inb. The passes and the
// verifier that need to know it statically ask MemoryRoles.
//
// The classes are those of sea-widen-memory and sea-lower-tracking: the
// memory values linked by an update (its memory operand and result), by a
// branch (an operand and the block argument it goes to), and by sea.loop
// (an `iter` / `ins` operand and the head argument, a loop.next operand and
// the head argument, a loop.exit operand and the exit block's argument).
// A memmove's source is not linked to its destination. A class's role is
// Shadow when every root in it (sea.mem.const, sea.mem.nondet) is a shadow
// sea.mem.const, Data when none is (or it has no root: an argument), and
// Mixed otherwise: one memory value that is shadow on some runs and data
// on others, which the verifier refuses (shadow.mixed-chain).
//
//===----------------------------------------------------------------------===//

#ifndef SEA_DIALECT_SEA_SHADOWMEMORY_H
#define SEA_DIALECT_SEA_SHADOWMEMORY_H

#include "mlir/IR/Operation.h"
#include "mlir/IR/Value.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringRef.h"

namespace sea {

class MemoryRoles {
public:
  enum class Role { Data, Shadow, Mixed };

  /// The classes of every memory value in \p root (a program).
  explicit MemoryRoles(mlir::Operation *root);

  /// The role of \p mem's class (Data for a value not in \p root).
  Role roleOf(mlir::Value mem) const;
  bool isShadow(mlir::Value mem) const { return roleOf(mem) == Role::Shadow; }
  /// True if some class is Shadow or Mixed.
  bool anyShadow() const { return hasShadow; }

  /// One Mixed class's representative values: a shadow root and a value of
  /// the class that is not one (for the diagnostic).
  struct MixedClass {
    mlir::Value shadowRoot, dataRoot;
  };
  llvm::SmallVector<MixedClass> mixedClasses() const;

  /// A shadow root of \p mem's class (null if its class has none).
  mlir::Value shadowRootOf(mlir::Value mem) const;
  /// Every shadow root of \p mem's class (a join of chains has several).
  llvm::SmallVector<mlir::Value> shadowRootsOf(mlir::Value mem) const;

private:
  mlir::Value find(mlir::Value v) const;
  void unite(mlir::Value a, mlir::Value b);
  mutable llvm::DenseMap<mlir::Value, mlir::Value> parent;
  struct Roots {
    mlir::Value shadow, data;
  };
  llvm::DenseMap<mlir::Value, Roots> roots;   // by class leader
  llvm::SmallVector<mlir::Value> shadowRoots; // program order
  bool hasShadow = false;
};

/// The refusals that keep the shadow contract (docs/design/
/// ShadowMemories.md, section 4), each a sea::diag::error of its kind:
///   shadow.mixed-chain    a memory class with a shadow root and a data root
///   shadow.memmove-mixed  a memmove between a shadow and a data memory
///   shadow.pointer-cell   a pointer- or address-valued load, store or
///                         strong print.mem of a shadow memory
/// Failure if any was reported. Run by sea-verify-shadow (first in the VC
/// lowering, after sea-lower-seaimp) and by the interpreter before a run.
mlir::LogicalResult verifyShadowMemories(mlir::Operation *program);

/// One access that rests on the shadow-room premise: the op, the memory and
/// the address it accesses (a memmove has two, one per side).
struct ShadowRoomAccess {
  mlir::Operation *op;
  mlir::Value mem, addr; // the memory and the address of this side
};

/// The accesses that rest on A-SHADOW-ROOM (`a-shadow-room`), until the
/// pair keys of docs/design/ShadowMemories.md exist. The VC keys a
/// pointer-indexed shadow memory by address after placement, while its
/// contract (and the interpreter) keys it by (object, offset); the two agree
/// when every access of the memory lies in its object, which is the premise.
/// A class of the per-object form (every access a single-cell load or store
/// at a sea.ptr.base: one cell at each object's own base, sea-lower-
/// tracking's form) needs none. Every access (load, store, memset, memmove
/// per side, memhavoc, fill) of every other pointer-indexed shadow class
/// does. sea-check-inb checks each of them (a discharge job); the VC counts
/// them (`assume.a-shadow-room: accesses=<n>`, and as A-INB accesses under
/// --seam).
llvm::SmallVector<ShadowRoomAccess>
shadowRoomAccesses(mlir::Operation *program, const MemoryRoles &roles);

/// On a shadow root (sea.mem.const ... shadow): its class rests on
/// A-SHADOW-ROOM (set by sea-verify-shadow, read by the VC).
inline constexpr llvm::StringLiteral kShadowRoomAttr = "sea.shadow_room";
/// On the sea.program: the number of accesses that rest on it.
inline constexpr llvm::StringLiteral kShadowRoomCountAttr =
    "sea.a_shadow_room.accesses";

} // namespace sea

#endif // SEA_DIALECT_SEA_SHADOWMEMORY_H
