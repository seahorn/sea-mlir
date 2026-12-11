// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- LoopWrites.h - what a sea.loop body writes ---------------*- C++ -*-===//
//
// sea::loopWrites (docs/design/LoopWriteRules.md, section 3, "The writes of
// a body"): the memory a sea.loop body writes, every update of its Mem-SSA
// chain, and for each update its base pointer (an `ins` pointer), offset
// and length as terms of the body. The analysis shared by the loop write
// rules (footprint, distinct, effect, pair); it changes nothing
// (lib/Transforms/LoopWrites.cpp). Test pass: sea-test-loop-writes.
//
//===----------------------------------------------------------------------===//

#ifndef SEA_TRANSFORMS_LOOPWRITES_H
#define SEA_TRANSFORMS_LOOPWRITES_H

#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Dialect/Sea/ShadowMemory.h"

#include "mlir/Pass/Pass.h"
#include "llvm/ADT/SmallVector.h"

#include <optional>
#include <string>

namespace sea {

/// One summand of an update's offset from its base: `scale * value`, with
/// `value` (an integer of the loop body, at most 64 bits) sign-extended to
/// 64 bits when narrower, as sea.ptr.index reads its indices.
struct LoopWriteTerm {
  mlir::Value value;
  /// 1 for a sea.ptr.add offset; the stride for a sea.ptr.index index
  int64_t scale = 1;
};

/// One update of the written memory's chain.
struct LoopWrite {
  /// the update: sea.store, sea.memset, sea.memmove (its destination),
  /// sea.memhavoc, sea.mem.fill or sea.box.set of stride 1; never tracked
  mlir::Operation *op = nullptr;
  /// its destination pointer
  mlir::Value ptr;
  /// the offset of `ptr` from the base, in bytes, modulo 2^64:
  /// `constant + sum(terms)`; the sea.ptr.add / sea.ptr.index chain from
  /// the base, its arithmetic made explicit as sea-lower-ptr-index does
  /// (no-wrap flags dropped), terms in the chain's order from `ptr` back
  llvm::SmallVector<LoopWriteTerm> terms;
  int64_t constant = 0;
  /// the length in bytes as a value of the body (memset, memmove,
  /// memhavoc: `len`; box.set: `count`); null for store and mem.fill,
  /// whose length is a constant
  mlir::Value length;
  /// the length when it is a constant: a store's byte size, a fill's
  /// cell count, or a `length` defined by sea.const
  std::optional<uint64_t> constantLength;
};

/// What a sea.loop body writes.
struct LoopWrites {
  /// the state index of the written memory; none: the body writes no
  /// memory (no update, every sea.loop.next passes each memory state
  /// argument unchanged)
  std::optional<unsigned> memory;
  /// the `ins` index of the base pointer b, shared by every update (only
  /// meaningful when `updates` is not empty)
  unsigned base = 0;
  /// every update of the written memory's chain, in body block order and
  /// op order within a block
  llvm::SmallVector<LoopWrite> updates;
};

/// Why loopWrites refused a loop: `kind` (summarize.write-memories,
/// .write-op, .write-base, .write-memory-kind, or
/// loop-writes.postcondition: a bug in the analysis), a message, and the
/// op it is about (the loop when there is no better one).
struct LoopWritesRefusal {
  std::string kind;
  std::string message;
  mlir::Operation *at = nullptr;
};

/// The writes of `loop`'s body, or none with `why` set. `roles`: the
/// memory roles of the loop's program (a shadow written memory is
/// refused). The written memory must be a pointer-indexed data memory of
/// the exact byte layout with 64-bit pointers. Refusals, in the order
/// checked: summarize.write-memories (two memory state components are
/// written, or their chains meet), summarize.write-memory-kind,
/// summarize.write-op (an update the rules do not handle: tracked,
/// sea.mem.reset_modified, a strided sea.box.set, a nested sea.loop, any
/// other consumer; or a chain version replaced by a memory that is not of
/// the chain), summarize.write-base (an update pointer that is not a
/// sea.ptr.add / sea.ptr.index chain from an `ins` pointer, or two
/// different `ins` pointers). The postcondition (every consumer of a
/// version of the chain in the body is a listed update, a branch, or
/// sea.loop.next / sea.loop.exit) is checked; a violation is
/// loop-writes.postcondition.
std::optional<LoopWrites> loopWrites(LoopOp loop, const MemoryRoles &roles,
                                     LoopWritesRefusal &why);

/// sea-test-loop-writes (tests only): loopWrites of every sea.loop, as
/// `loop-writes.*` lines on stderr; refusals as errors of their kind.
std::unique_ptr<mlir::Pass> createTestLoopWritesPass();

} // namespace sea

#endif // SEA_TRANSFORMS_LOOPWRITES_H
