// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- LoopWrites.cpp - what a sea.loop body writes -----------------------===//
//
// sea::loopWrites (docs/design/LoopWriteRules.md, section 3, "The writes
// of a body"), the analysis the loop write rules share. It reads the loop
// and changes nothing.
//
// The chain of a memory state component k: the head's block argument k and
// every version that descends from it in the body, through the result of
// an update (operand 0 of an op that returns the next version) or a branch
// to a block argument (sea::isMemConsumer). Component k is written when its
// chain holds an update, or some sea.loop.next passes at position k a value
// that is not a version of the chain. At most one component may be written.
//
// For the written chain:
//   - every block argument of the chain gets a version of the chain on
//     every edge, and every sea.loop.next passes a version of the chain at
//     position k (else a memory not of the chain, such as a sea.mem.nondet
//     of the body, would replace it unseen: summarize.write-op);
//   - every consumer of a version is a branch, sea.loop.next / exit, or an
//     update the rules handle: an untracked sea.store (length: the stored
//     type's bytes), sea.memset, sea.memmove (its destination), sea.memhavoc
//     (its `len`), sea.mem.fill (its cell count) or sea.box.set of stride 1
//     (its count). Anything else is summarize.write-op;
//   - each update's pointer is a chain of sea.ptr.add / sea.ptr.index from
//     one `ins` pointer b, the same for every update (summarize.write-base);
//     the offset is the chain's sum, a constant plus scaled terms.
// The written memory must be a pointer-indexed data memory of the exact
// byte layout over 64-bit pointers (summarize.write-memory-kind): the
// note's memory model, and what the rules' declared functions (i64
// offsets) and ghosts assume.
//
// Contract.
//   Accepts: a verified sea.loop (any nesting; the rules' callers apply
//     the summary refusals first).
//   Produces: nothing; the loop is read only.
//   Checks (postcondition, loop-writes.postcondition = a bug here): an
//     independent walk of every op of the body, nested regions included,
//     finds no consumer of a version of the written chain that is not a
//     listed update, a branch or a sea.loop.next / exit, and every listed
//     update's result is a version of the chain. The footprint and pair
//     theorems rest on this: no write of the chain is missed.
//
//===----------------------------------------------------------------------===//

#include "sea/Transforms/LoopWrites.h"

#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/Support/FormatVariadic.h"

using namespace mlir;

namespace sea {

namespace {

/// The versions of the chain of `root` (a head argument): the closure
/// under updates' results and branches' block arguments; `consumers`: the
/// consumers that are not CFG terminators of the body (updates, a nested
/// sea.loop), in discovery order.
struct Chain {
  llvm::SetVector<Value> versions;
  llvm::SetVector<Operation *> consumers;
};

Chain chainOf(Value root) {
  Chain c;
  c.versions.insert(root);
  for (size_t i = 0; i < c.versions.size(); ++i) {
    Value v = c.versions[i];
    for (OpOperand &use : v.getUses()) {
      if (!isMemConsumer(use))
        continue;
      Operation *owner = use.getOwner();
      if (isa<LoopNextOp, LoopExitOp>(owner))
        continue;
      if (!isa<LoopOp>(owner) && owner->hasTrait<OpTrait::IsTerminator>()) {
        if (auto br = dyn_cast<BranchOpInterface>(owner))
          if (std::optional<BlockArgument> a =
                  br.getSuccessorBlockArgument(use.getOperandNumber()))
            c.versions.insert(*a);
        continue;
      }
      c.consumers.insert(owner);
      if (owner->getNumResults() == 1 &&
          isa<MemType>(owner->getResult(0).getType()))
        c.versions.insert(owner->getResult(0));
    }
  }
  return c;
}

/// A branch of the body that passes a memory not of `c` to a block
/// argument of `c` (a version of the chain replaced on that edge), or null.
Operation *foreignJoin(const Chain &c, LoopOp loop) {
  for (Block &b : loop.getBody()) {
    auto br = dyn_cast<BranchOpInterface>(b.getTerminator());
    if (!br)
      continue;
    for (unsigned s = 0, e = b.getNumSuccessors(); s < e; ++s) {
      SuccessorOperands so = br.getSuccessorOperands(s);
      for (auto [j, v] : llvm::enumerate(so.getForwardedOperands())) {
        BlockArgument a =
            b.getSuccessor(s)->getArgument(so.getProducedOperandCount() + j);
        if (c.versions.contains(a) && !c.versions.contains(v))
          return br;
      }
    }
  }
  return nullptr;
}

std::string opName(Operation *op) { return op->getName().getStringRef().str(); }

/// The update `op` of the chain as a LoopWrite (pointer, length), or an
/// empty message on success / why it is not one the rules handle.
std::string classify(Operation *op, LoopWrite &w) {
  w.op = op;
  if (op->hasAttr("tracked"))
    return "a tracked update (" + opName(op) +
           "): it also writes its object's modified mark";
  auto constOf = [](Value v) -> std::optional<uint64_t> {
    if (auto c = v.getDefiningOp<ConstOp>())
      if (auto i = dyn_cast<IntegerAttr>(c.getValue()))
        return i.getValue().getZExtValue();
    return std::nullopt;
  };
  if (auto st = dyn_cast<StoreOp>(op)) {
    w.ptr = st.getAddr();
    w.constantLength = bitWidthOf(st.getValue().getType()) / 8;
  } else if (auto ms = dyn_cast<MemSetOp>(op)) {
    w.ptr = ms.getAddr();
    w.length = ms.getLen();
  } else if (auto mm = dyn_cast<MemMoveOp>(op)) {
    w.ptr = mm.getAddr();
    w.length = mm.getLen();
  } else if (auto mh = dyn_cast<MemHavocOp>(op)) {
    w.ptr = mh.getAddr();
    w.length = mh.getLen();
  } else if (auto mf = dyn_cast<MemFillOp>(op)) {
    w.ptr = mf.getAddr();
    w.constantLength = mf.getNumCells();
  } else if (auto bs = dyn_cast<BoxSetOp>(op)) {
    if (bs.getStride() != 1)
      return llvm::formatv("a sea.box.set of stride {0} (only stride 1)",
                           bs.getStride())
          .str();
    w.ptr = bs.getAddr();
    w.length = bs.getCount();
  } else if (isa<LoopOp>(op)) {
    return "a nested sea.loop carries the written memory";
  } else {
    return "an update the rules do not handle (" + opName(op) + ")";
  }
  if (w.length)
    w.constantLength = constOf(w.length);
  return "";
}

/// Follows `w.ptr` back through sea.ptr.add / sea.ptr.index to its root;
/// fills the offset. Returns the root.
Value pointerChain(LoopWrite &w) {
  Value p = w.ptr;
  uint64_t c = 0;
  while (true) {
    if (auto a = p.getDefiningOp<PtrAddOp>()) {
      w.terms.push_back({a.getOffset(), 1});
      p = a.getPtr();
      continue;
    }
    if (auto ix = p.getDefiningOp<PtrIndexOp>()) {
      for (auto [i, s] : llvm::zip_equal(ix.getIndices(), ix.getStrides()))
        w.terms.push_back({i, s});
      c += uint64_t(ix.getOffset());
      p = ix.getBase();
      continue;
    }
    break;
  }
  w.constant = int64_t(c);
  return p;
}

/// Why `root` (the end of a pointer chain) is not an `ins` pointer.
std::string notInsWhy(Value root, LoopOp loop) {
  if (auto a = dyn_cast<BlockArgument>(root)) {
    if (a.getOwner() == &loop.getHead())
      return "a state pointer of the loop (not an `ins` pointer)";
    return "a block argument of the body";
  }
  Operation *d = root.getDefiningOp();
  if (isa<SelectOp>(d))
    return "a sea.select";
  if (isa<LoadOp>(d))
    return "a sea.load";
  return "a " + opName(d);
}

} // namespace

std::optional<LoopWrites> loopWrites(LoopOp loop, const MemoryRoles &roles,
                                     LoopWritesRefusal &why) {
  auto refuse = [&](StringRef kind, const Twine &msg, Operation *at) {
    why.kind = kind.str();
    why.message = msg.str();
    why.at = at ? at : loop.getOperation();
    return std::nullopt;
  };
  Block &head = loop.getHead();
  const unsigned nIter = loop.getIterInit().size();
  SmallVector<Operation *> nexts;
  for (Block &b : loop.getBody())
    if (auto n = dyn_cast<LoopNextOp>(b.getTerminator()))
      nexts.push_back(n);

  // the chains of the memory state components; the written ones
  LoopWrites out;
  Chain written;
  llvm::DenseMap<Value, unsigned> owner; // version -> component
  for (unsigned k = 0; k < nIter; ++k) {
    BlockArgument arg = head.getArgument(k);
    if (!isa<MemType>(arg.getType()))
      continue;
    Chain c = chainOf(arg);
    for (Value v : c.versions)
      if (auto [it, fresh] = owner.try_emplace(v, k); !fresh)
        return refuse("summarize.write-memories",
                      llvm::formatv("the chains of memory state components "
                                    "{0} and {1} meet",
                                    it->second, k),
                      loop);
    bool isWritten =
        !c.consumers.empty() ||
        llvm::any_of(nexts,
                     [&](Operation *n) {
                       return !c.versions.contains(n->getOperand(k));
                     }) ||
        foreignJoin(c, loop);
    if (!isWritten)
      continue;
    if (out.memory)
      return refuse("summarize.write-memories",
                    llvm::formatv("memory state components {0} and {1} are "
                                  "both written (one written memory only)",
                                  *out.memory, k),
                    loop);
    out.memory = k;
    written = std::move(c);
  }
  if (!out.memory)
    return out;
  const unsigned k = *out.memory;
  BlockArgument mem = head.getArgument(k);

  // the kind of the written memory
  auto mt = cast<MemType>(mem.getType());
  auto pt = dyn_cast<PtrType>(mt.getIndex());
  if (!pt || pt.getWidth() != 64 || mt.getLayout() != MemLayout::exact ||
      !mt.isByteCells() || roles.roleOf(mem) != MemoryRoles::Role::Data)
    return refuse("summarize.write-memory-kind",
                  llvm::formatv("the written memory (state component {0}) "
                                "is not a data memory of the exact byte "
                                "layout indexed by !sea.ptr<64>",
                                k),
                  loop);

  // the updates, in body order
  for (Block &b : loop.getBody())
    for (Operation &op : b) {
      if (!written.consumers.contains(&op))
        continue;
      LoopWrite w;
      if (std::string bad = classify(&op, w); !bad.empty())
        return refuse("summarize.write-op", bad, &op);
      out.updates.push_back(std::move(w));
    }
  if (out.updates.size() != written.consumers.size())
    return refuse("loop-writes.postcondition",
                  "a consumer of the written chain is not in the body's "
                  "top-level blocks",
                  written.consumers[0]);

  // every version passed at next, and every block argument of the chain,
  // comes from the chain
  for (Operation *n : nexts)
    if (!written.versions.contains(n->getOperand(k)))
      return refuse("summarize.write-op",
                    llvm::formatv("sea.loop.next passes, as memory state "
                                  "component {0}, a memory that is not a "
                                  "version of its chain",
                                  k),
                    n);
  if (Operation *br = foreignJoin(written, loop))
    return refuse("summarize.write-op",
                  "a block argument joins a version of the written "
                  "memory's chain with a memory that is not one",
                  br);

  // the base pointer
  std::optional<unsigned> base;
  for (LoopWrite &w : out.updates) {
    Value root = pointerChain(w);
    auto a = dyn_cast<BlockArgument>(root);
    if (!a || a.getOwner() != &head || a.getArgNumber() < nIter)
      return refuse("summarize.write-base",
                    "the update's pointer is not a sea.ptr.add / "
                    "sea.ptr.index chain from an `ins` pointer: it starts "
                    "at " +
                        notInsWhy(root, loop),
                    w.op);
    unsigned in = a.getArgNumber() - nIter;
    if (base && *base != in)
      return refuse("summarize.write-base",
                    llvm::formatv("two updates have different `ins` "
                                  "pointers as base ({0} and {1})",
                                  *base, in),
                    w.op);
    base = in;
  }
  out.base = base.value_or(0);

  // postcondition: an independent walk of every op of the body
  llvm::DenseSet<Operation *> listed;
  for (LoopWrite &w : out.updates) {
    listed.insert(w.op);
    if (!written.versions.contains(w.op->getResult(0)))
      return refuse("loop-writes.postcondition",
                    "a listed update's result is not a version of the "
                    "written chain",
                    w.op);
  }
  Operation *missed = nullptr;
  loop.getBody().walk([&](Operation *op) {
    for (OpOperand &use : op->getOpOperands()) {
      if (!written.versions.contains(use.get()) || !isMemConsumer(use))
        continue;
      bool cfg = !isa<LoopOp>(op) &&
                 isa<LoopNextOp, LoopExitOp, BranchOpInterface>(op);
      if (!cfg && !listed.contains(op)) {
        missed = op;
        return WalkResult::interrupt();
      }
    }
    return WalkResult::advance();
  });
  if (missed)
    return refuse("loop-writes.postcondition",
                  "a consumer of the written chain is not a listed update",
                  missed);
  return out;
}

} // namespace sea
