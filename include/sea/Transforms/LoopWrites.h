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

/// Where the value of an update's offset or length comes from
/// (docs/design/LoopWriteRules.md, section 3): what its definition reaches
/// through the body, as a set of these bits. None: a constant.
namespace write_source {
enum : unsigned {
  /// a state component of the loop (a head argument before the inputs)
  State = 1,
  /// an `ins` operand: a value fixed for the whole loop
  Invariant = 2,
  /// a nondet site of the body
  Nondet = 4,
  /// a read (sea.load, ...) of a memory that is no state component: an
  /// `ins` memory (with Invariant) or a memory made in the body; the same
  /// memory in the iteration and pair programs as in the loop
  UnwrittenMemory = 8,
  /// a read of a memory state component other than the written one (the
  /// claimed one when the rule names it), written by the loop or not: an
  /// arbitrary memory in the iteration and pair programs (fresh state)
  StateMemory = 16,
  /// a read of a version of the written memory's chain: arbitrary at the
  /// head in the iteration and pair programs
  WrittenMemory = 32,
};
} // namespace write_source

/// The names of the bits of `sources`, in the order of write_source:
/// `state`, `invariant`, `nondet`, `unwritten-memory`, `state-memory`,
/// `written-memory`.
llvm::SmallVector<llvm::StringRef, 6> writeSourceNames(unsigned sources);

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
  /// where the offset terms and the length come from (write_source bits):
  /// the leaves the values reach through operands, through every edge into
  /// a block argument of the body and through the values an op with
  /// regions uses from outside them; a memory operand of a state chain is
  /// a leaf (WrittenMemory, StateMemory), any other memory is
  /// UnwrittenMemory and followed. No rule refuses a source: the rules'
  /// theorems quantify over every state, view and memory of the iteration
  /// (docs/design/LoopWriteRules.md, section 3, "Offsets of any source");
  /// the manifest records them, and a StateMemory or WrittenMemory source
  /// is warned about (incomplete, not unsound)
  unsigned offsetSources = 0;
  /// the same for `length`; 0 without one
  unsigned lengthSources = 0;
};

/// A sea.loop.exit of the body and the operand that passes the written
/// memory's chain.
struct LoopWriteExit {
  mlir::Operation *op = nullptr;
  /// the index of the exit's operand that is a version of the written
  /// chain (at most one: summarize.write-op otherwise); none: the exit
  /// passes no version of it, or the body writes no memory
  std::optional<unsigned> operand;
  /// the value that operand equals whenever the exit runs (null without
  /// `operand`): the operand itself, or, for a block argument of a body
  /// block other than the head, the value every incoming edge forwards
  /// when all of them resolve to one value (recursively; sea-lift-loops
  /// routes an exit edge of a cond_br through a block `^e(%x): loop.exit
  /// j(%x)`), kept only when no consumer of the source or of a forwarding
  /// argument, other than the forwarding edges and the exit, reaches the
  /// exit's block (sea::memConsumerReach; the sea.loop verifier refuses
  /// an `inplace` consumer there, not a plain one); the operand itself
  /// otherwise. The head's
  /// argument of the written memory here means the exiting iteration
  /// passes the memory it started with: no update lies on the path.
  mlir::Value source;
};

/// What a sea.loop body writes.
struct LoopWrites {
  /// the state index of the written memory, the one the rules make claims
  /// about: the claimed memory when the caller names one (written or not),
  /// else the one memory state component the body writes; none: no claim
  /// and the body writes no memory (no update; every sea.loop.next and
  /// sea.loop.exit passes each memory unchanged or as a version of its
  /// state chain)
  std::optional<unsigned> memory;
  /// `memory` was named by the caller (a claimed memory)
  bool claimed = false;
  /// the other memory state components the body writes (only with a
  /// claim), in index order: loop state to the rules, havocked by the
  /// summary like any state (docs/design/LoopWriteRules.md, section 3,
  /// "The claimed memory")
  llvm::SmallVector<unsigned> otherWritten;
  /// the `ins` index of the base pointer b, shared by every update (only
  /// meaningful when `updates` is not empty)
  unsigned base = 0;
  /// every update of the written memory's chain, in body block order and
  /// op order within a block
  llvm::SmallVector<LoopWrite> updates;
  /// every sea.loop.exit of the body, in body block order
  llvm::SmallVector<LoopWriteExit> exits;
};

/// Why loopWrites refused a loop: `kind` (summarize.rule-memory,
/// .write-memories, .write-op, .write-base, .write-memory-kind, or
/// loop-writes.postcondition: a bug in the analysis), a message, and the
/// op it is about (the loop when there is no better one).
struct LoopWritesRefusal {
  std::string kind;
  std::string message;
  mlir::Operation *at = nullptr;
};

/// The writes of `loop`'s body, or none with `why` set. `roles`: the
/// memory roles of the loop's program. `claimed`: the state index of the
/// memory the rules are about (docs/design/LoopWriteRules.md, section 3,
/// "The claimed memory"); its chain is the written chain and every other
/// memory state component is loop state, whatever the body does with it
/// (any update but a nested sea.loop). Without it at most one memory
/// state component may be written. The written memory must be a
/// pointer-indexed data or shadow memory of the exact byte layout over
/// !sea.ptr<64> (a Mixed class is refused). Refusals, in the order
/// checked: summarize.rule-memory (`claimed` is not the index of a memory
/// state component), summarize.write-memories (without `claimed`, two
/// memory state components are written; or two chains meet at a block
/// argument),
/// summarize.write-memory-kind, summarize.write-op (a sea.loop.next,
/// sea.loop.exit or block argument of the body gets a memory that is not
/// a version of a state component's chain, for sea.loop.next of its own
/// position's; an exit passes two versions of the written chain; a memory
/// block argument of a block without predecessors; or an update the rules do
/// not handle: tracked, sea.mem.reset_modified, a strided sea.box.set, a nested
/// sea.loop, any other consumer; a nested sea.loop that carries another
/// state component's chain), summarize.write-base (an update pointer that
/// is not a sea.ptr.add / sea.ptr.index chain from an `ins` pointer, or two
/// different `ins` pointers). The postcondition is checked by a walk of
/// the body that does not use the chains (lib/Transforms/LoopWrites.cpp);
/// a violation is loop-writes.postcondition.
std::optional<LoopWrites>
loopWrites(LoopOp loop, const MemoryRoles &roles, LoopWritesRefusal &why,
           std::optional<unsigned> claimed = std::nullopt);

/// sea-test-loop-writes (tests only): loopWrites of every sea.loop, as
/// `loop-writes.*` lines on stderr; refusals as errors of their kind.
std::unique_ptr<mlir::Pass> createTestLoopWritesPass();

} // namespace sea

#endif // SEA_TRANSFORMS_LOOPWRITES_H
