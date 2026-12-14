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
// chain holds an update. Two chains must not meet. The written chain is the
// claimed component's when the caller names one (every other memory
// component is loop state, its updates unlisted; docs/design/
// LoopWriteRules.md, section 3, "The claimed memory"); without a claim at
// most one component may be written.
//
// Every memory that leaves the body or meets another path is a version of
// a state chain: each memory operand of a sea.loop.next (at position k: a
// version of k's chain), of a sea.loop.exit, and each edge into a memory
// block argument of the body (a nested sea.loop's exit edge never is).
// Else a memory not of the chain (a sea.mem.nondet of the body, an `ins`
// memory, a memmove into a body-made memory) would replace a chain or
// leave the loop unseen: summarize.write-op. This holds for a loop with no
// memory state too.
//
// For the written chain:
//   - every consumer of a version is a branch, sea.loop.next / exit, or an
//     update the rules handle: an untracked sea.store (length: the stored
//     type's bytes), sea.memset, sea.memmove (its destination), sea.memhavoc
//     (its `len`), sea.mem.fill (its cell count) or sea.box.set of stride 1
//     (its count). Anything else is summarize.write-op;
//   - each update's pointer is a chain of sea.ptr.add / sea.ptr.index from
//     one `ins` pointer b, the same for every update (summarize.write-base);
//     the offset is the chain's sum, a constant plus scaled terms;
//     LoopWrite::offsetSources / lengthSources say what the terms and the
//     length are computed from (state, inputs, nondet sites, reads of
//     memories: no state component, an unwritten state component, the
//     written one); no source is refused.
// The written memory must be a pointer-indexed data or shadow memory of
// the exact byte layout over 64-bit pointers (summarize.write-memory-kind):
// the note's memory model, and what the rules' declared functions (i64
// offsets) and ghosts assume. A shadow one (keys (object, offset), offsets
// without wrap) gets the rules' sea.loop.nowrap obligations (LoopRules.cpp);
// a memory that is shadow on some runs and data on others is refused.
//
// Contract.
//   Accepts: a verified sea.loop (any nesting; the rules' callers apply
//     the summary refusals first).
//   Produces: nothing; the loop is read only.
//   Checks (postcondition, loop-writes.postcondition = a bug here), by a
//     walk that does not use the chains: the origin of every memory value
//     of the body (the state component it descends from through operand 0
//     of ops that return one memory and through every edge into a block
//     argument, nested loop exits included; none for any other memory),
//     computed to a fixpoint. Every block argument, sea.loop.exit operand
//     and sea.loop.next operand (at k: origin k) has an origin; every
//     update of the written component is listed, and an update of
//     another component exists only for a component the claim made loop
//     state (LoopWrites::otherWritten); an exit passes at most one version
//     of the written chain; no nested sea.loop takes a version as state. It
//     shares only incoming() (the edges into a block argument) with the main
//     check. The footprint and pair theorems rest on this: no write of the
//     chain is missed and no memory replaces it unseen.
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

/// One incoming edge of a block argument: the value it passes (null when
/// that is not a forwarded operand of a branch: a nested sea.loop's exit,
/// an operand the terminator produces) and the terminator of the edge.
struct Incoming {
  Value value;
  Operation *from;
};

/// The incoming edges of `a`, a block argument of the body, one per
/// predecessor edge. Shared by the main check and the postcondition.
SmallVector<Incoming> incoming(BlockArgument a) {
  SmallVector<Incoming> in;
  Block *b = a.getOwner();
  for (auto it = b->pred_begin(), e = b->pred_end(); it != e; ++it) {
    Operation *t = (*it)->getTerminator();
    auto br = dyn_cast<BranchOpInterface>(t);
    if (!br) {
      in.push_back({Value(), t});
      continue;
    }
    SuccessorOperands so = br.getSuccessorOperands(it.getSuccessorIndex());
    unsigned n = a.getArgNumber(), produced = so.getProducedOperandCount();
    in.push_back(
        {n < produced ? Value() : so.getForwardedOperands()[n - produced], t});
  }
  return in;
}

/// The value `v` equals on every path into its block (exitSource):
/// a block argument of a body block other than the head resolves to the one
/// value its incoming edges forward, when every edge forwards a value and
/// they all resolve to the same one; anything else is itself. A cycle of
/// body blocks (none in a verified body, whose back edges are loop.next)
/// stops the walk: the argument is itself. Exact: each edge passes a value
/// equal to the common one, so the argument is that value.
Value forwardedSource(Value v, Block *head,
                      llvm::DenseMap<Value, Value> &memo) {
  auto a = dyn_cast<BlockArgument>(v);
  if (!a || a.getOwner() == head ||
      a.getOwner()->getParent() != head->getParent())
    return v;
  if (auto it = memo.find(v); it != memo.end())
    return it->second ? it->second : v;
  memo[v] = Value(); // in progress: a cycle resolves to the argument
  Value common;
  bool one = true;
  for (Incoming in : incoming(a)) {
    Value r = in.value ? forwardedSource(in.value, head, memo) : Value();
    if (!r || (common && r != common)) {
      one = false;
      break;
    }
    common = r;
  }
  Value res = one && common ? common : v;
  memo[v] = res;
  return res;
}

/// LoopWriteExit::source of `operand`, the written memory's operand of the
/// sea.loop.exit `exit`: forwardedSource, kept only when that value is the
/// last version wherever the exit runs. The aliases S are the source and
/// the block arguments forwarded to the operand (each equals the source
/// when its block runs). A consumer of a value of S, other than `exit` and
/// the edges into those arguments, that reaches the exit's block
/// (memConsumerReach, the sea.loop verifier's test) took the version
/// before the exit: an update writes it in place, so the exit passes a
/// written memory under a stale name, `cond_br %c, ^e(%m), ^e(%m)` after
/// `sea.memset %m`. Then the source is the operand itself. The sea.loop
/// verifier refuses that body when the update is `inplace` (its in-place
/// rule); a plain update verifies, and this test refuses it
/// (test/VC/loop-rules-effect-lifted.test, @fwd_plain).
Value exitSource(Value operand, Operation *exit, Block *head,
                 llvm::DenseMap<Value, Value> &memo) {
  Value src = forwardedSource(operand, head, memo);
  if (src == operand)
    return operand;
  llvm::SetVector<Value> aliases;
  aliases.insert(operand);
  for (size_t i = 0; i < aliases.size(); ++i) {
    auto a = dyn_cast<BlockArgument>(aliases[i]);
    if (aliases[i] == src || !a)
      continue;
    for (Incoming in : incoming(a))
      aliases.insert(in.value);
  }
  llvm::SmallPtrSet<Block *, 16> seen;
  for (Value v : aliases)
    for (OpOperand &use : v.getUses()) {
      if (use.getOwner() == exit || !isMemConsumer(use))
        continue;
      if (auto br = dyn_cast<BranchOpInterface>(use.getOwner()))
        if (std::optional<BlockArgument> to =
                br.getSuccessorBlockArgument(use.getOperandNumber());
            to && aliases.contains(*to))
          continue;
      memConsumerReach(use, seen);
    }
  return seen.contains(exit->getBlock()) ? operand : src;
}

/// The write_source bits of `vs` (values of the body of the loop with head
/// `head` and `nIter` state components): the leaves their definitions reach
/// through operands, every edge into a block argument of the body, and the
/// values an op with regions uses from outside them. `owner` maps each
/// version of a memory state chain to its component, `written` is the
/// written component. A union over everything reached, so a cycle (a body
/// CFG loop, or a block the head does not reach) needs no fixpoint.
unsigned sourcesOf(ArrayRef<Value> vs, Block *head, unsigned nIter,
                   const llvm::DenseMap<Value, unsigned> &owner,
                   std::optional<unsigned> written) {
  namespace ws = write_source;
  unsigned out = 0;
  llvm::DenseSet<Value> seen;
  SmallVector<Value> work(vs.begin(), vs.end());
  // an operand: a version of a state chain is a leaf, any other value
  // (an `ins` memory or a body-made one included) is followed
  auto operand = [&](Value v) {
    if (isa<MemType>(v.getType())) {
      auto it = owner.find(v);
      if (it != owner.end()) {
        out |= written && it->second == *written ? ws::WrittenMemory
                                                 : ws::StateMemory;
        return;
      }
      out |= ws::UnwrittenMemory;
    }
    work.push_back(v);
  };
  while (!work.empty()) {
    Value v = work.pop_back_val();
    if (!seen.insert(v).second)
      continue;
    if (auto a = dyn_cast<BlockArgument>(v)) {
      if (a.getOwner() == head) {
        out |= a.getArgNumber() < nIter ? ws::State : ws::Invariant;
        continue;
      }
      // a join of the body: every incoming value; an edge without one (no
      // branch op) passes an unknown value
      for (Incoming in : incoming(a)) {
        if (in.value)
          operand(in.value);
        else
          out |= ws::Nondet;
      }
      continue;
    }
    Operation *d = v.getDefiningOp();
    if (isa<NondetSiteOpInterface>(d))
      out |= ws::Nondet;
    for (Value o : d->getOperands())
      operand(o);
    // an op with regions (a sea.box.all): the values its regions use from
    // outside it
    d->walk([&](Operation *inner) {
      if (inner == d)
        return;
      for (Value o : inner->getOperands())
        if (!d->isAncestor(o.getParentRegion()->getParentOp()))
          operand(o);
    });
  }
  return out;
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
/// fills the offset. Returns the root; on a cycle (possible only in a
/// block the head does not reach), the op where it repeats.
Value pointerChain(LoopWrite &w) {
  Value p = w.ptr;
  uint64_t c = 0;
  llvm::SmallPtrSet<Operation *, 8> seen;
  while (!p.getDefiningOp() || seen.insert(p.getDefiningOp()).second) {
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

SmallVector<StringRef, 6> writeSourceNames(unsigned sources) {
  SmallVector<StringRef, 6> names;
  for (auto [bit, name] :
       {std::pair<unsigned, StringRef>{write_source::State, "state"},
        {write_source::Invariant, "invariant"},
        {write_source::Nondet, "nondet"},
        {write_source::UnwrittenMemory, "unwritten-memory"},
        {write_source::StateMemory, "state-memory"},
        {write_source::WrittenMemory, "written-memory"}})
    if (sources & bit)
      names.push_back(name);
  return names;
}

/// The postcondition, by a walk that does not use the chains: the origin of
/// every memory value of the body (the state component it is a version
/// of), propagated through operand 0 of every op that returns one memory
/// and through every edge into a block argument; a memory made otherwise
/// (a body-made memory, an `ins` memory, a nested loop's exit) has none.
/// Then: every sea.loop.next passes at position k a version of k, every
/// sea.loop.exit and every block argument a version of some component,
/// every update of the written component is listed, an update of another
/// component exists only for one in LoopWrites::otherWritten, and no
/// nested sea.loop consumes a version. Returns
/// the op that breaks it, or null.
static Operation *postconditionBreak(LoopOp loop, const LoopWrites &out) {
  enum : int { Unknown = -3, Foreign = -2, Conflict = -1 };
  Block &head = loop.getHead();
  const unsigned nIter = loop.getIterInit().size();
  llvm::DenseMap<Value, int> origin;
  auto get = [&](Value v) {
    auto it = origin.find(v);
    return it == origin.end() ? int(Unknown) : it->second;
  };
  auto meet = [](int a, int b) {
    if (a == Unknown)
      return b;
    if (b == Unknown || a == b)
      return a;
    return int(Conflict);
  };
  for (BlockArgument a : head.getArguments())
    if (isa<MemType>(a.getType()))
      origin[a] = a.getArgNumber() < nIter ? int(a.getArgNumber()) : Foreign;
  auto isUpdate = [](Operation &op) {
    return op.getNumOperands() > 0 &&
           isa<MemType>(op.getOperand(0).getType()) &&
           op.getNumResults() == 1 && isa<MemType>(op.getResult(0).getType());
  };
  for (bool changed = true; changed;) {
    changed = false;
    auto set = [&](Value v, int o) {
      if (get(v) != o) {
        origin[v] = o;
        changed = true;
      }
    };
    for (Block &b : loop.getBody()) {
      if (&b != &head)
        for (BlockArgument a : b.getArguments()) {
          if (!isa<MemType>(a.getType()))
            continue;
          int o = Unknown;
          for (Incoming in : incoming(a))
            o = meet(o, in.value ? get(in.value) : int(Foreign));
          set(a, o);
        }
      for (Operation &op : b)
        for (Value r : op.getResults())
          if (isa<MemType>(r.getType()))
            set(r, isUpdate(op) ? get(op.getOperand(0)) : int(Foreign));
    }
  }

  llvm::DenseSet<Operation *> listed;
  for (const LoopWrite &w : out.updates)
    listed.insert(w.op);
  unsigned updatesOfWritten = 0;
  for (Block &b : loop.getBody()) {
    if (&b != &head)
      for (BlockArgument a : b.getArguments())
        if (isa<MemType>(a.getType()) && get(a) < 0)
          return b.getTerminator();
    for (Operation &op : b) {
      if (auto next = dyn_cast<LoopNextOp>(op)) {
        for (unsigned k = 0; k < nIter; ++k)
          if (isa<MemType>(next->getOperand(k).getType()) &&
              get(next->getOperand(k)) != int(k))
            return &op;
      } else if (isa<LoopExitOp>(op)) {
        unsigned ofWritten = 0;
        for (Value v : op.getOperands()) {
          if (isa<MemType>(v.getType()) && get(v) < 0)
            return &op;
          ofWritten += out.memory && isa<MemType>(v.getType()) &&
                       get(v) == int(*out.memory);
        }
        if (ofWritten > 1)
          return &op;
      } else if (auto inner = dyn_cast<LoopOp>(op)) {
        for (Value v : inner.getIterInit())
          if (isa<MemType>(v.getType()) && get(v) >= 0)
            return &op;
      } else if (isUpdate(op) && get(op.getOperand(0)) >= 0) {
        int o = get(op.getOperand(0));
        if (out.memory && o == int(*out.memory)) {
          if (!listed.contains(&op))
            return &op;
          ++updatesOfWritten;
        } else if (!llvm::is_contained(out.otherWritten, unsigned(o))) {
          // an update of a component that is neither the written one nor
          // a written one of the claim's loop state
          return &op;
        }
      }
    }
  }
  if (updatesOfWritten != out.updates.size())
    return loop;
  return nullptr;
}

std::optional<LoopWrites> loopWrites(LoopOp loop, const MemoryRoles &roles,
                                     LoopWritesRefusal &why,
                                     std::optional<unsigned> claimed) {
  auto refuse = [&](StringRef kind, const Twine &msg, Operation *at) {
    why.kind = kind.str();
    why.message = msg.str();
    why.at = at ? at : loop.getOperation();
    return std::nullopt;
  };
  Block &head = loop.getHead();
  const unsigned nIter = loop.getIterInit().size();

  // the claimed memory: a memory state component
  if (claimed && (*claimed >= nIter ||
                  !isa<MemType>(head.getArgument(*claimed).getType())))
    return refuse("summarize.rule-memory",
                  llvm::formatv("the claimed memory @{0} is not a memory "
                                "state component (the loop has {1} state "
                                "components{2})",
                                *claimed, nIter,
                                *claimed < nIter ? ", and this one is not a "
                                                   "memory"
                                                 : ""),
                  loop);

  // the chains of the memory state components; the written one (the
  // claimed one, when named)
  LoopWrites out;
  out.claimed = claimed.has_value();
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
                                    "{0} and {1} meet at a block argument",
                                    it->second, k),
                      loop);
    if (claimed) {
      if (k == *claimed) {
        out.memory = k;
        written = std::move(c);
        continue;
      }
      // another component: loop state, whatever updates it, but a nested
      // loop's state is not followed (the postcondition's origins stop
      // there)
      for (Operation *op : c.consumers)
        if (isa<LoopOp>(op))
          return refuse("summarize.write-op",
                        llvm::formatv("a nested sea.loop carries memory state "
                                      "component {0}",
                                      k),
                        op);
      if (!c.consumers.empty())
        out.otherWritten.push_back(k);
      continue;
    }
    if (c.consumers.empty())
      continue;
    if (out.memory)
      return refuse("summarize.write-memories",
                    llvm::formatv("memory state components {0} and {1} are "
                                  "both written: name the one the rules are "
                                  "about, <rule>=<head>@<index> (the others "
                                  "are then loop state; docs/design/"
                                  "LoopWriteRules.md, section 3, \"The "
                                  "claimed memory\")",
                                  *out.memory, k),
                    loop);
    out.memory = k;
    written = std::move(c);
  }

  // the kind of the written memory
  if (out.memory) {
    const unsigned k = *out.memory;
    BlockArgument mem = head.getArgument(k);
    auto mt = cast<MemType>(mem.getType());
    auto pt = dyn_cast<PtrType>(mt.getIndex());
    if (!pt || pt.getWidth() != 64 || mt.getLayout() != MemLayout::exact ||
        !mt.isByteCells() || roles.roleOf(mem) == MemoryRoles::Role::Mixed)
      return refuse("summarize.write-memory-kind",
                    llvm::formatv("the written memory (state component {0}) "
                                  "is not a data or shadow memory of the "
                                  "exact byte layout indexed by "
                                  "!sea.ptr<64>",
                                  k),
                    loop);
  }

  // the updates of the written chain, in body order
  if (out.memory)
    for (Block &b : loop.getBody())
      for (Operation &op : b) {
        if (!written.consumers.contains(&op))
          continue;
        LoopWrite w;
        if (std::string bad = classify(&op, w); !bad.empty())
          return refuse("summarize.write-op", bad, &op);
        out.updates.push_back(std::move(w));
      }

  // every memory that leaves the body or reaches a block argument is a
  // version of a state component's chain (next: of its own position's);
  // anything else replaces a chain, or hands out a memory, unseen
  llvm::DenseMap<Value, Value> sources;
  for (Block &b : loop.getBody()) {
    Operation *t = b.getTerminator();
    if (auto next = dyn_cast<LoopNextOp>(t)) {
      for (unsigned k = 0; k < nIter; ++k) {
        Value v = next->getOperand(k);
        auto it = owner.find(v);
        if (isa<MemType>(v.getType()) && (it == owner.end() || it->second != k))
          return refuse("summarize.write-op",
                        llvm::formatv("sea.loop.next passes, as memory state "
                                      "component {0}, a memory that is not a "
                                      "version of its chain",
                                      k),
                        t);
      }
    } else if (isa<LoopExitOp>(t)) {
      LoopWriteExit ex{t, std::nullopt, Value()};
      for (auto [j, v] : llvm::enumerate(t->getOperands())) {
        if (!isa<MemType>(v.getType()))
          continue;
        auto it = owner.find(v);
        if (it == owner.end())
          return refuse("summarize.write-op",
                        "sea.loop.exit passes a memory that is not a version "
                        "of a memory state component's chain",
                        t);
        if (!out.memory || it->second != *out.memory)
          continue;
        if (ex.operand)
          return refuse("summarize.write-op",
                        llvm::formatv("sea.loop.exit passes two versions of "
                                      "the written memory's chain (operands "
                                      "{0} and {1}; one per exit)",
                                      *ex.operand, j),
                        t);
        ex.operand = j;
        ex.source = exitSource(v, t, &head, sources);
      }
      out.exits.push_back(ex);
    }
    if (&b == &head)
      continue;
    for (BlockArgument a : b.getArguments()) {
      if (!isa<MemType>(a.getType()))
        continue;
      SmallVector<Incoming> ins = incoming(a);
      if (ins.empty())
        return refuse("summarize.write-op",
                      "a memory block argument of a body block without "
                      "predecessors",
                      b.getTerminator());
      for (Incoming in : ins)
        if (!in.value || !owner.count(in.value))
          return refuse("summarize.write-op",
                        "a block argument of the body receives a memory that "
                        "is not a version of a memory state component's "
                        "chain",
                        in.from);
    }
  }

  if (out.memory) {
    // the base pointer, and where offsets and lengths come from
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
      SmallVector<Value> terms;
      for (const LoopWriteTerm &t : w.terms)
        terms.push_back(t.value);
      w.offsetSources = sourcesOf(terms, &head, nIter, owner, out.memory);
      if (w.length)
        w.lengthSources =
            sourcesOf({w.length}, &head, nIter, owner, out.memory);
    }
    out.base = base.value_or(0);
  }

  if (Operation *bad = postconditionBreak(loop, out))
    return refuse("loop-writes.postcondition",
                  "a memory of the body is not accounted for: a version of "
                  "no state chain reaches a block argument, sea.loop.next or "
                  "sea.loop.exit, or an update of a state chain is not listed",
                  bad);
  return out;
}

} // namespace sea
