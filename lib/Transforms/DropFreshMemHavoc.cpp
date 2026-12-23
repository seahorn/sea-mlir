// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- DropFreshMemHavoc.cpp - memhavoc of fresh objects is a no-op -*- C++
//-*-===//
//
// The contents of a fresh object are unconstrained already, so a memhavoc
// of it before anything wrote or read them changes nothing: it is removed.
// That is SeaHorn's sound use of memhavoc (protecting a fresh allocation);
// a memhavoc elsewhere stays and is modeled as such (the VC: constant
// lengths only).
//
// Fresh: the memhavoc's pointer comes only from allocations (sea.alloca /
// sea.malloc, through ptr.add, select and block arguments) or null (a
// havoc of null touches nothing under --memhavoc-null=noop, the default;
// under =error a maybe-null memhavoc is kept), and for each such allocation A
// the memory chain back from the memhavoc's memory operand starts at a
// sea.mem.nondet (a sea.mem.const fixes the object's contents: its
// memhavoc is not a no-op) and no update on it may write A: an update
// that happens before A on every path (it properly dominates A, or A is
// reachable from it and not the other way) cannot; every other one must
// write an object provably not A (its pointer comes from one other
// allocation). An update not dominated by A may still follow it (a join
// after an allocation in one branch). Block arguments: all incoming
// versions must be fresh; a cycle is not.
//
// Unread: no read may have seen A's cells. A read (sea.load, the source of
// sea.memmove) of a version that descends from the chain's roots without
// passing the memhavoc (the chain, or a version that branches off it) whose
// pointer may come from A, or from somewhere unknown, makes the memhavoc
// observable (a later read of the object may differ from it), unless it
// happens before A. Such a memhavoc stays. The walk skips users in blocks
// and branch edges that no run through the memhavoc passes (a join after
// a path around the allocation), but does not order reads against the
// memhavoc: a read of an earlier version after it also keeps it (coarse,
// never unsound).
//
// Contract.
//   Accepts: abstract programs (pointer-indexed memory); runs before
//     sea-lower-tracking: a memhavoc of a fresh object is a no-op, so not a
//     modification either (verify-c-common allocates and havocs inputs
//     after sea_tracking_on and expects them unmodified, as SeaHorn, whose
//     memhavoc writes nothing).
//   Produces: no memhavoc of a data memory on a fresh, unread object (by
//     the rules above; a shadow memory's memhavocs all stay);
//     the others unchanged. Premise A-SEP (no cell accessed through two
//     provenances): a drop is sound only if no access through another
//     object touches a cell this one's accesses touch (after placement,
//     objects share one memory), the memhavoc's own range included. The
//     drops that rest on it are counted on the program (kDropFreshInbAttr):
//     every drop with an access (a read or a write, through any pointer) of
//     the versions the unread walk visits, or whose range is not provably in
//     its object (rangeInObject: the pointer is an allocation's result or
//     null, through select and block arguments, and the length at most the
//     allocation's size: constants, or one value up to `mul x, 1`). sea-vc
//     reports them (assume.a-sep), also with
//     --seam-premises=0. A separate memory-safety (bounds) check of the
//     program discharges A-INB, which implies A-SEP.
//   Once: a memhavoc whose block can reach itself in the CFG (a loop) may
//     run more than once; the soundness argument assumes one run per
//     execution, so such a memhavoc is kept.
//   Null: a pointer that may be null itself (through select and block
//     arguments; null + k is not null, and a memhavoc of it is kept) follows
//     --memhavoc-null. Under noop (the default) a memhavoc of null touches
//     nothing: such a drop rests on that open decision and is counted with
//     sea-guard-null-memhavoc's guards (kMemhavocNullGuardsAttr, reported
//     as assume.memhavoc-null-noop: vc sites). Under error the memhavoc is
//     kept, so the run on null stays an error.
//   Warns: drop-fresh-memhavoc.range for a drop whose range is not
//     provably in its object (rangeInObject): the static out-of-object
//     report of sea-vc --seam runs on the lowered program and no longer
//     sees the memhavoc. Best effort, syntactic and cheap; the A-SEP count
//     is the guarantee, not the warning.
//   Decides: in the order of the blocks as written, each memhavoc with the
//     earlier ones already dropped (a dropped one is no write any more).
//   Cost: one pass over the program, then little per memhavoc, for a memory
//     whose versions are used linearly in a loop-free CFG (FreshIndex,
//     which has the conditions and the argument that its answers are those
//     of the rules above). What grows faster: memories live across the
//     whole program (blocks x such memories), accesses of one object on
//     many paths that exclude each other, and memhavocs of an object
//     allocated in one branch x the accesses through unknown pointers
//     before the allocation. A memhavoc of any other memory (a
//     loop, two roots joined, an earlier version used after an update) is
//     decided by a walk of the program of its own (WalkDecider), counted in
//     the pass statistic `walks`. SEA_EXPENSIVE_CHECKS compares both in
//     programs of at most 256 memhavocs.
//
//===----------------------------------------------------------------------===//

#include "PassUtils.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Dialect/Sea/ShadowMemory.h"
#include "sea/Support/Diag.h"
#include "sea/Support/ExpensiveChecks.h"
#include "sea/Support/UnionFind.h"
#include "sea/Transforms/Passes.h"

#include "mlir/IR/Dominance.h"
#include "mlir/IR/Matchers.h"
#include "mlir/Pass/Pass.h"

#include <memory>
#include <set>
#include <vector>

using namespace mlir;

namespace sea {
namespace {

class DropFreshMemHavocPass
    : public PassWrapper<DropFreshMemHavocPass, OperationPass<ProgramOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(DropFreshMemHavocPass)

  explicit DropFreshMemHavocPass(bool memhavocNullNoop)
      : memhavocNullNoop(memhavocNullNoop) {}
  DropFreshMemHavocPass(const DropFreshMemHavocPass &other)
      : PassWrapper(other), memhavocNullNoop(other.memhavocNullNoop) {}

  StringRef getArgument() const final { return "sea-drop-fresh-memhavoc"; }
  StringRef getDescription() const final {
    return "Remove memhavoc of objects nothing has written or read since "
           "their allocation (a no-op)";
  }

  void runOnOperation() override;

private:
  /// --memhavoc-null=noop: a memhavoc of null is a no-op
  bool memhavocNullNoop;
  Statistic numWalks{this, "walks",
                     "memhavocs outside a regular memory web, each decided "
                     "by a walk of the program"};
};

/// Values visited by allocationsOf, with whether under an offset.
using PtrSeen = llvm::DenseSet<std::pair<Value, unsigned>>;

/// The allocations a pointer may point into: through ptr.add, ptr.index,
/// select and block arguments (every incoming value). Null itself adds none
/// and sets `null` (a memhavoc of null touches nothing under
/// --memhavoc-null=noop); null + k (under ptr.add / ptr.index) is no object:
/// false, as when some source is not an allocation.
static bool allocationsOf(Value p, llvm::SmallPtrSetImpl<Operation *> &allocs,
                          PtrSeen &seen, bool *null = nullptr,
                          bool offset = false, unsigned depth = 0) {
  if (depth > 64)
    return false;
  if (!seen.insert({p, offset ? 1u : 0u}).second)
    return true; // joins and cycles: the other paths decide
  if (auto arg = dyn_cast<BlockArgument>(p)) {
    Block *b = arg.getOwner();
    if (b->hasNoPredecessors())
      return false;
    for (auto it = b->pred_begin(); it != b->pred_end(); ++it) {
      auto br = dyn_cast<BranchOpInterface>((*it)->getTerminator());
      Value in = br ? br.getSuccessorOperands(
                          it.getSuccessorIndex())[arg.getArgNumber()]
                    : Value();
      if (!in || !allocationsOf(in, allocs, seen, null, offset, depth + 1))
        return false;
    }
    return true;
  }
  Operation *def = p.getDefiningOp();
  if (isa<AllocaOp, MallocOp>(def)) {
    allocs.insert(def);
    return true;
  }
  if (isa<PtrNullOp>(def)) {
    if (offset)
      return false;
    if (null)
      *null = true;
    return true;
  }
  if (auto add = dyn_cast<PtrAddOp>(def))
    return allocationsOf(add.getPtr(), allocs, seen, null, true, depth + 1);
  if (auto pi = dyn_cast<PtrIndexOp>(def))
    return allocationsOf(pi.getBase(), allocs, seen, null, true, depth + 1);
  if (auto sel = dyn_cast<SelectOp>(def))
    return allocationsOf(sel.getTrueValue(), allocs, seen, null, offset,
                         depth + 1) &&
           allocationsOf(sel.getFalseValue(), allocs, seen, null, offset,
                         depth + 1);
  return false;
}

/// The allocation a pointer points into, if it is exactly one.
static Operation *allocationOf(Value p) {
  llvm::SmallPtrSet<Operation *, 4> allocs;
  PtrSeen seen;
  if (!allocationsOf(p, allocs, seen) || allocs.size() != 1)
    return nullptr;
  return *allocs.begin();
}

/// Does `op` happen before `alloc` on every path that executes both: it
/// properly dominates `alloc`, or `alloc`'s block is reachable from its
/// block and not the other way (no cycle through both). An op merely not
/// dominated by `alloc` may follow it: a join block after an allocation in
/// one branch.
class HappensBefore {
public:
  explicit HappensBefore(DominanceInfo &dom) : dom(dom) {}
  bool operator()(Operation *op, Operation *alloc) {
    if (dom.properlyDominates(op, alloc))
      return true;
    Block *a = op->getBlock(), *b = alloc->getBlock();
    return a != b && reachable(a).contains(b) && !reachable(b).contains(a);
  }
  /// Is there a path of one or more edges from `a` to `b`?
  bool reaches(Block *a, Block *b) { return reachable(a).contains(b); }

private:
  const llvm::DenseSet<Block *> &reachable(Block *from) {
    auto [it, inserted] = cache.try_emplace(from);
    if (inserted) {
      SmallVector<Block *> work(from->getSuccessors().begin(),
                                from->getSuccessors().end());
      while (!work.empty()) {
        Block *b = work.pop_back_val();
        if (it->second.insert(b).second)
          work.append(b->getSuccessors().begin(), b->getSuccessors().end());
      }
    }
    return it->second;
  }
  DominanceInfo &dom;
  llvm::DenseMap<Block *, llvm::DenseSet<Block *>> cache;
};

/// Does `op` make a new version of its memory operand 0?
static bool isUpdate(Operation *op) {
  return isa<StoreOp, MemSetOp, MemMoveOp, MemHavocOp, MemFillOp, BoxSetOp,
             ResetModifiedOp>(op);
}

/// No update on the chain ending in `mem` may write `alloc`'s object, and
/// the chain starts at a sea.mem.nondet: only there are a fresh object's
/// contents unconstrained (a sea.mem.const gives them its value, which a
/// memhavoc changes). An update that happens before `alloc`
/// (HappensBefore) cannot write the object: walked through unchecked.
/// Every other update must write an object provably not `alloc`'s (its
/// pointer comes from one other allocation). `memo`: decided values; a
/// value being decided (a cycle) counts as not fresh.
static bool fresh(Value mem, Operation *alloc, HappensBefore &before,
                  llvm::DenseMap<Value, std::optional<bool>> &memo) {
  auto [it, inserted] = memo.try_emplace(mem, std::nullopt);
  if (!inserted)
    return it->second.value_or(false);
  // the linear part of the chain, iteratively (chains can be long)
  SmallVector<Value> walked{mem};
  Value cur = mem;
  bool r = false;
  while (true) {
    if (auto arg = dyn_cast<BlockArgument>(cur)) {
      Block *b = arg.getOwner();
      r = !b->hasNoPredecessors();
      for (auto p = b->pred_begin(); r && p != b->pred_end(); ++p) {
        auto br = dyn_cast<BranchOpInterface>((*p)->getTerminator());
        Value in = br ? br.getSuccessorOperands(
                            p.getSuccessorIndex())[arg.getArgNumber()]
                      : Value();
        r = in && fresh(in, alloc, before, memo);
      }
      break;
    }
    Operation *def = cur.getDefiningOp();
    if (isa<MemNondetOp>(def)) {
      r = true;
      break;
    }
    if (!isUpdate(def)) {
      r = false; // a sea.mem.const, or an unknown producer
      break;
    }
    if (!before(def, alloc)) {
      Operation *target = allocationOf(def->getOperand(1));
      if (!target || target == alloc) {
        r = false;
        break;
      }
    }
    cur = def->getOperand(0);
    auto [cit, cnew] = memo.try_emplace(cur, std::nullopt);
    if (!cnew) {
      r = cit->second.value_or(false);
      break;
    }
    walked.push_back(cur);
  }
  for (Value v : walked)
    memo[v] = r;
  return r;
}

/// The roots of the chain ending in `mem`: walked back through updates and
/// the incoming values of block arguments, a root is any other value (after
/// fresh(), a sea.mem.nondet; a memhavoc of null only skips that check).
static void rootsOf(Value mem, SmallVectorImpl<Value> &roots) {
  llvm::DenseSet<Value> seen;
  SmallVector<Value> work{mem};
  while (!work.empty()) {
    Value v = work.pop_back_val();
    if (!seen.insert(v).second)
      continue;
    if (auto arg = dyn_cast<BlockArgument>(v)) {
      Block *b = arg.getOwner();
      bool known = !b->hasNoPredecessors();
      SmallVector<Value> ins;
      for (auto p = b->pred_begin(); known && p != b->pred_end(); ++p) {
        auto br = dyn_cast<BranchOpInterface>((*p)->getTerminator());
        known = br != nullptr;
        if (known)
          ins.push_back(br.getSuccessorOperands(
              p.getSuccessorIndex())[arg.getArgNumber()]);
      }
      if (known)
        work.append(ins.begin(), ins.end());
      else
        roots.push_back(v);
      continue;
    }
    Operation *def = v.getDefiningOp();
    if (isUpdate(def))
      work.push_back(def->getOperand(0));
    else
      roots.push_back(v);
  }
}

/// The accesses of the memory that may see its cells as they are before
/// the memhavoc, in a run that executes it: the users of every version that
/// descends from the chain's roots without passing the memhavoc's result
/// (the chain itself, and versions that branch off it: a load may read an
/// earlier version, a non-inplace update makes a copy), as far as a path
/// through the memhavoc can hold them: a user in a block no such path
/// passes, or a branch edge none takes (a join after a path that skips the
/// allocation and the memhavoc), is not followed. Coarse otherwise: the
/// order of an access relative to the memhavoc is not looked at, and a
/// join reached both through the memhavoc and around it counts.
struct PriorAccesses {
  /// some load, store, memset, memmove or other memhavoc
  bool any = false;
  /// a read that may read a cell of one of the memhavoc's objects: its
  /// pointer may come from that allocation, or from somewhere unknown (and
  /// it does not happen before the allocation); also any user the walk does
  /// not know
  bool readsObject = false;
};

static PriorAccesses
priorAccesses(MemHavocOp op, const llvm::SmallPtrSetImpl<Operation *> &allocs,
              HappensBefore &before) {
  PriorAccesses acc;
  Block *hb = op->getBlock();
  Region *top = hb->getParent();
  // can a run execute both the memhavoc and an op in `b`?
  auto withHavoc = [&](Block *b) {
    return b == hb || before.reaches(b, hb) || before.reaches(hb, b);
  };
  // can a run take the edge from `p` to `s` and execute the memhavoc?
  auto edgeWithHavoc = [&](Block *p, Block *s) {
    return p == hb || before.reaches(hb, p) || s == hb || before.reaches(s, hb);
  };
  auto read = [&](Operation *user, Value ptr) {
    acc.any = true;
    llvm::SmallPtrSet<Operation *, 4> from;
    PtrSeen seen;
    bool known = allocationsOf(ptr, from, seen);
    for (Operation *alloc : allocs)
      if ((!known || from.contains(alloc)) && !before(user, alloc))
        acc.readsObject = true;
  };
  SmallVector<Value> work;
  rootsOf(op.getMem(), work);
  llvm::DenseSet<Value> seen;
  while (!work.empty() && !acc.readsObject) {
    Value v = work.pop_back_val();
    if (!seen.insert(v).second)
      continue;
    for (OpOperand &use : v.getUses()) {
      Operation *user = use.getOwner();
      if (user == op.getOperation())
        continue; // its result and what descends only from it come after
      // the op (or the region op holding it) in the memhavoc's region
      Operation *at = top->findAncestorOpInRegion(*user);
      if (at && !withHavoc(at->getBlock()))
        continue; // no run executes both
      if (auto load = dyn_cast<LoadOp>(user)) {
        read(user, load.getAddr());
      } else if (auto mv = dyn_cast<MemMoveOp>(user)) {
        if (&use == &mv.getSrcMutable()) {
          read(user, mv.getSrcAddr());
        } else {
          acc.any = true;
          work.push_back(mv.getResult());
        }
      } else if (isa<StoreOp, MemSetOp, MemHavocOp, MemFillOp, BoxSetOp>(
                     user)) {
        acc.any = true;
        work.push_back(user->getResult(0));
      } else if (isa<ResetModifiedOp>(user)) {
        work.push_back(user->getResult(0)); // no cell changes
      } else if (isa<IsModifiedOp, PrintMemOp>(user)) {
        // the set of modified objects, not the cells; a print changes nothing
      } else if (auto br = dyn_cast<BranchOpInterface>(user)) {
        if (auto arg = br.getSuccessorBlockArgument(use.getOperandNumber())) {
          if (at != user || edgeWithHavoc(user->getBlock(), arg->getOwner()))
            work.push_back(*arg);
        } else
          acc.readsObject = true;
      } else {
        acc.any = acc.readsObject = true; // an unknown user: assume it reads
      }
    }
  }
  return acc;
}

/// The allocations a pointer is the result of, at offset 0: through select
/// and block arguments (every incoming value); null adds none (a memhavoc
/// of null touches nothing). False if some source is anything else.
static bool objectStarts(Value p, llvm::SmallPtrSetImpl<Operation *> &allocs,
                         llvm::DenseSet<Value> &seen, unsigned depth = 0) {
  if (depth > 64)
    return false;
  if (!seen.insert(p).second)
    return true; // joins and cycles: the other paths decide
  if (auto arg = dyn_cast<BlockArgument>(p)) {
    Block *b = arg.getOwner();
    if (b->hasNoPredecessors())
      return false;
    for (auto it = b->pred_begin(); it != b->pred_end(); ++it) {
      auto br = dyn_cast<BranchOpInterface>((*it)->getTerminator());
      Value in = br ? br.getSuccessorOperands(
                          it.getSuccessorIndex())[arg.getArgNumber()]
                    : Value();
      if (!in || !objectStarts(in, allocs, seen, depth + 1))
        return false;
    }
    return true;
  }
  Operation *def = p.getDefiningOp();
  if (isa<AllocaOp, MallocOp>(def)) {
    allocs.insert(def);
    return true;
  }
  if (isa<PtrNullOp>(def))
    return true;
  if (auto sel = dyn_cast<SelectOp>(def))
    return objectStarts(sel.getTrueValue(), allocs, seen, depth + 1) &&
           objectStarts(sel.getFalseValue(), allocs, seen, depth + 1);
  return false;
}

/// `v` without the factors `mul x, 1` around it (the front end's
/// malloc(n * sizeof(char))): the same bit-vector value.
static Value withoutMulOne(Value v) {
  for (unsigned i = 0; i < 8; ++i) {
    auto mul = v.getDefiningOp<MulOp>();
    if (!mul)
      break;
    if (matchPattern(mul.getRhs(), m_One()))
      v = mul.getLhs();
    else if (matchPattern(mul.getLhs(), m_One()))
      v = mul.getRhs();
    else
      break;
  }
  return v;
}

/// Is `len` at most `size`: one value (up to `mul x, 1`), or two constants?
static bool lenFits(Value len, Value size) {
  if (len.getType() == size.getType() &&
      withoutMulOne(len) == withoutMulOne(size))
    return true;
  llvm::APInt l, n;
  if (!matchPattern(len, m_ConstantInt(&l)) ||
      !matchPattern(size, m_ConstantInt(&n)))
    return false;
  return l.getActiveBits() <= 64 && n.getActiveBits() <= 64 &&
         l.getZExtValue() <= n.getZExtValue();
}

/// Does the memhavoc's range provably lie in its object? Its pointer is an
/// allocation's result (offset 0; through select and block arguments, or
/// null) and its length at most that allocation's size (lenFits). Cheap and
/// syntactic: a range it cannot decide is reported as not in its object.
static bool rangeInObject(MemHavocOp op) {
  llvm::SmallPtrSet<Operation *, 4> allocs;
  llvm::DenseSet<Value> seen;
  if (!objectStarts(op.getAddr(), allocs, seen))
    return false;
  for (Operation *alloc : allocs)
    if (!lenFits(op.getLen(), alloc->getOperand(0)))
      return false;
  return true;
}

/// What the pass decides about one memhavoc.
struct Decision {
  /// fresh and unread: it is a no-op
  bool drop = false;
  /// with drop: some access precedes it (PriorAccesses::any)
  bool any = false;
};

/// The decision by the definition: one walk of the chain back and one of its
/// versions forward, for this memhavoc alone. Linear in the program; used
/// where FreshIndex has no answer, and to check it (expensive checks).
class WalkDecider {
public:
  explicit WalkDecider(ProgramOp program) : dom(program), before(dom) {}
  Decision operator()(MemHavocOp op, ArrayRef<Operation *> objects) {
    // a memhavoc that may run more than once (its block reaches itself)
    // stays: the values two runs see can differ, the drop makes them equal
    if (before.reaches(op->getBlock(), op->getBlock()))
      return {};
    for (Operation *alloc : objects) {
      llvm::DenseMap<Value, std::optional<bool>> memo;
      if (!fresh(op.getMem(), alloc, before, memo))
        return {};
    }
    // A read of the object since its allocation makes the memhavoc
    // observable: a later read may see other values. Then it stays.
    llvm::SmallPtrSet<Operation *, 4> allocs(objects.begin(), objects.end());
    PriorAccesses acc = priorAccesses(op, allocs, before);
    return {!acc.readsObject, acc.any};
  }

private:
  DominanceInfo dom;
  HappensBefore before;
};

/// allocationsOf of each pointer, computed once. (Not of the values on the
/// way: a cycle, a join and the depth limit make those answers depend on
/// where the walk started.) Dropping a memhavoc changes no pointer.
class PointerSources {
public:
  struct Sources {
    /// allocationsOf's answer; false: `allocs` is not the whole set
    bool known = false;
    bool null = false;
    SmallVector<Operation *, 1> allocs;
  };
  const Sources &of(Value p) {
    std::unique_ptr<Sources> &s = memo[p];
    if (!s) {
      s = std::make_unique<Sources>();
      llvm::SmallPtrSet<Operation *, 4> allocs;
      PtrSeen seen;
      s->known = allocationsOf(p, allocs, seen, &s->null);
      s->allocs.assign(allocs.begin(), allocs.end());
    }
    return *s;
  }

private:
  llvm::DenseMap<Value, std::unique_ptr<Sources>> memo;
};

/// Paths between the live blocks of a region (those reachable from its
/// entry), which must be loop-free. A block is its position in a topological
/// order; a second one (the successors taken in the opposite order) refutes
/// most pairs without a path: for the CFGs of nested ifs, all of them. The
/// other pairs are searched backward, over dominators: linear space, and a
/// search stays near the joins between the two blocks.
class LoopFreeCfg {
public:
  explicit LoopFreeCfg(Region &region) {
    SmallVector<Block *> other;
    if (!topological(region, /*reverse=*/false, blocks) ||
        !topological(region, /*reverse=*/true, other))
      return;
    const unsigned n = blocks.size();
    for (auto [i, b] : llvm::enumerate(blocks))
      position[b] = i;
    for (Block *b : blocks)
      for (Block *p : b->getPredecessors())
        if (!position.contains(p))
          return;
    second.resize(n);
    for (auto [i, b] : llvm::enumerate(other))
      second[position[b]] = i;
    preds.resize(n);
    idom.assign(n, 0);
    jump.assign(n, 0);
    depth.assign(n, 0);
    for (unsigned b = 1; b < n; ++b) {
      for (Block *p : blocks[b]->getPredecessors())
        preds[b].push_back(position[p]);
      // a topological order: the predecessors' dominators are known
      unsigned d = preds[b].front();
      for (unsigned p : preds[b])
        d = commonDominator(d, p);
      idom[b] = d;
      depth[b] = depth[d] + 1;
      // a skip list over the dominators: `jump` spans the two jumps before
      // it when they are equally long
      unsigned j = jump[d];
      jump[b] = depth[d] - depth[j] == depth[j] - depth[jump[j]] ? jump[j] : d;
    }
    isRegular = true;
  }
  /// The live blocks are loop-free, and no dead block branches to one: live
  /// code then uses no value of a dead block.
  bool regular() const { return isRegular; }
  ArrayRef<Block *> order() const { return blocks; }
  unsigned positionOf(Block *b) const { return position.lookup(b); }
  ArrayRef<unsigned> predecessors(unsigned b) const { return preds[b]; }

  unsigned commonDominator(unsigned a, unsigned b) const {
    while (depth[a] != depth[b]) {
      unsigned &deep = depth[a] > depth[b] ? a : b;
      unsigned to = std::min(depth[a], depth[b]);
      deep = depth[jump[deep]] >= to ? jump[deep] : idom[deep];
    }
    while (a != b) {
      bool far = jump[a] != jump[b];
      a = far ? jump[a] : idom[a];
      b = far ? jump[b] : idom[b];
    }
    return a;
  }

  /// Is there a path of one or more edges from `a` to `b`?
  bool reaches(unsigned a, unsigned b) const {
    auto below = [&](unsigned x) { return a < x && second[a] < second[x]; };
    if (!below(b))
      return false;
    llvm::SmallDenseSet<unsigned, 8> seen;
    SmallVector<unsigned> work{b};
    while (!work.empty()) {
      // a path from `a` to x passes each dominator of x that is not above
      // `a`: go on from the highest one
      unsigned x = work.pop_back_val();
      while (below(idom[x]))
        x = below(jump[x]) ? jump[x] : idom[x];
      if (idom[x] == a)
        return true;
      if (!seen.insert(x).second)
        continue;
      for (unsigned p : preds[x]) {
        if (p == a)
          return true;
        if (below(p))
          work.push_back(p);
      }
    }
    return false;
  }

private:
  /// The reverse postorder of a depth-first search from the entry. False if
  /// it finds a cycle.
  static bool topological(Region &region, bool reverse,
                          SmallVector<Block *> &out) {
    enum { Open = 1, Done = 2 };
    llvm::DenseMap<Block *, unsigned> state;
    SmallVector<std::pair<Block *, unsigned>> stack{{&region.front(), 0}};
    state[&region.front()] = Open;
    while (!stack.empty()) {
      auto &[b, next] = stack.back();
      const unsigned n = b->getNumSuccessors();
      if (next == n) {
        state[b] = Done;
        out.push_back(b);
        stack.pop_back();
        continue;
      }
      Block *s = b->getSuccessor(reverse ? n - 1 - next : next);
      ++next;
      unsigned &st = state[s];
      if (st == Open)
        return false;
      if (st == Done)
        continue;
      st = Open;
      stack.push_back({s, 0});
    }
    std::reverse(out.begin(), out.end());
    return true;
  }

  bool isRegular = false;
  SmallVector<Block *> blocks; // by position
  llvm::DenseMap<Block *, unsigned> position;
  // by position: the position in the second order; the predecessors; the
  // immediate dominator, a dominator further up, the depth in the tree
  SmallVector<unsigned> second;
  SmallVector<SmallVector<unsigned, 2>> preds;
  SmallVector<unsigned> idom, jump, depth;
};

/// The same decisions as WalkDecider, from one pass over the program.
///
/// A web is a class of memory versions joined by updates and block
/// arguments. The index answers for the memhavocs of a regular web:
///   - the program's CFG is regular (LoopFreeCfg); no path from or to a
///     live block passes a dead one, so what dead blocks do is no matter;
///   - every version is a block argument of the program's own region (fed by
///     branches), an update's result or the web's one root (sea.mem.nondet /
///     sea.mem.const);
///   - every user is known, and a user in a nested region only reads;
///   - linear: each update, read and branch uses the version current at that
///     point, the last one on every path to it (none is used after a later
///     one was made).
/// Notation: e < f, e is executed before f on some path (loop-free: never
/// also f < e). In a regular web, for a memhavoc H of the web:
///   (1) The updates on the chain back from H are the updates U < H of the
///       web. Follow a path through U and H: H's chain and U's result both
///       lead back to the one root, and if U were not on H's chain, the
///       version where the two part would have two users on that path, the
///       second of which does not use the current version.
///   (2) The accesses priorAccesses visits are the accesses < H of the web:
///       each is on such a path; and one after H that sees a version made
///       before H without passing H is a use of a version no longer current.
///   (3) HappensBefore(e, A), for an allocation A, is e < A (dominance
///       implies a path; an op of a nested region never happens before A).
///   (4) A pointer that may point into A is used after A only (SSA).
/// So H stays iff for one of its allocations A some e < H is
///   own:    an update of A alone, or a read whose pointer may come from A:
///           by (4) not before A;
///   open:   an update whose target is no single allocation, or a read
///           through an unknown pointer, and not e < A;
///   nested: a read through an unknown pointer in a nested region;
/// or the web's root is no sea.mem.nondet. If A dominates H, every e < H is
/// before A or after it, and numbering the ops along a topological order
/// tells which: only the last open e < H matters, found for all
/// memhavocs in one sweep over the blocks. If not, the undecided ones lie
/// between A and the last common dominator of A and H.
///
/// Memhavocs the pass may still drop are kept apart (own, openHavocs,
/// havocs of the web) and leave with dropped(); everything else is fixed.
class FreshIndex {
public:
  FreshIndex(ProgramOp program, ArrayRef<MemHavocOp> havocs,
             PointerSources &sources)
      : cfg(program.getBody()), sources(sources) {
    if (cfg.regular())
      build(program.getBody(), havocs);
  }

  /// None: `op` is not in a regular web.
  std::optional<Decision> decide(MemHavocOp op,
                                 ArrayRef<Operation *> objects) const {
    auto it = queries.find(op);
    if (it == queries.end())
      return std::nullopt;
    const Query &q = it->second;
    const Web &web = *q.web;
    if (!objects.empty() && (q.nested || !web.nondetRoot))
      return Decision{};
    for (Operation *alloc : objects)
      if (observes(q, alloc))
        return Decision{};
    return Decision{true, q.any || anyBefore(web.havocs, q.at)};
  }

  /// The pass dropped `op`, a memhavoc decide() answered for.
  void dropped(MemHavocOp op) {
    auto it = queries.find(op);
    if (it == queries.end())
      return;
    Query &q = it->second;
    q.web->havocs.erase(q.at);
    q.web->openHavocs.erase(q.at);
    const PointerSources::Sources &src = sources.of(op.getAddr());
    if (src.allocs.size() == 1)
      q.web->own[src.allocs.front()].erase(q.at);
    queries.erase(it);
  }

private:
  /// The position of an op: a number from 1 along the topological order of
  /// the blocks, and its block. An op of a nested region has its ancestor's.
  struct Position {
    unsigned at = 0, block = 0;
    bool operator<(const Position &o) const { return at < o.at; }
  };
  using Positions = std::set<Position>;

  /// A use of a version of the web, or a block argument (op null)
  struct Event {
    Position at;
    Value version; // the version used, or the argument
    Operation *op;
    bool read; // else an update
  };
  struct Web {
    Value root;
    bool nondetRoot = false;
    bool regular = true;
    bool wanted = false; // has a memhavoc to decide
    SmallVector<Event> events;
    // after the sweep:
    llvm::DenseMap<Operation *, Positions> own; // by allocation
    SmallVector<Position> open;                 // fixed ones, ascending
    Positions openHavocs, havocs;
  };
  /// What precedes a memhavoc, of the events no drop removes
  struct Query {
    Web *web;
    Position at;
    Position lastOpen;
    bool nested, any;
  };

  void build(Region &region, ArrayRef<MemHavocOp> havocs);
  void collect(Region &region, ArrayRef<MemHavocOp> havocs);
  void sweep(Web &web);

  /// is p executed before q on some path?
  bool before(Position p, Position q) const {
    return p < q && (p.block == q.block || cfg.reaches(p.block, q.block));
  }
  bool anyBefore(const Positions &ps, Position q) const {
    for (Position p : ps) {
      if (!(p < q))
        return false;
      if (before(p, q))
        return true;
    }
    return false;
  }
  /// Is some own or open event of `alloc` before the memhavoc?
  bool observes(const Query &q, Operation *alloc) const {
    const Web &web = *q.web;
    auto own = web.own.find(alloc);
    if (own != web.own.end() && anyBefore(own->second, q.at))
      return true;
    const Position a = position.lookup(alloc);
    if (a < q.lastOpen)
      return true;
    // an open event above the last common dominator is before `alloc`
    const unsigned d = cfg.commonDominator(a.block, q.at.block);
    const Position from = d == a.block ? a : lastIn[d];
    auto seen = [&](Position p) { return before(p, q.at) && !before(p, a); };
    // the fixed ones after `alloc` in the order are not before the memhavoc
    for (auto it = llvm::upper_bound(web.open, from);
         it != web.open.end() && *it < a; ++it)
      if (seen(*it))
        return true;
    for (auto it = web.openHavocs.upper_bound(from);
         it != web.openHavocs.end() && *it < q.at; ++it)
      if (seen(*it))
        return true;
    return false;
  }

  LoopFreeCfg cfg;
  PointerSources &sources;
  SmallVector<Position> lastIn;                   // by block: its terminator
  llvm::DenseMap<Operation *, Position> position; // of the allocations
  llvm::DenseSet<Operation *> candidates;
  std::vector<std::unique_ptr<Web>> webs;
  llvm::DenseMap<Operation *, Query> queries;
};

void FreshIndex::build(Region &region, ArrayRef<MemHavocOp> havocs) {
  collect(region, havocs);
  for (std::unique_ptr<Web> &web : webs) {
    if (web->wanted && web->regular && web->root)
      sweep(*web);
    web->events = {};
  }
}

/// The webs and their events, in the order of the blocks.
void FreshIndex::collect(Region &region, ArrayRef<MemHavocOp> havocs) {
  auto isMem = [](Value v) { return isa<MemType>(v.getType()); };
  UnionFind<Value> classes;
  SmallVector<Value> roots, unknown;
  for (Block *b : cfg.order()) {
    for (BlockArgument arg : b->getArguments()) {
      if (!isMem(arg))
        continue;
      classes.insert(arg);
      if (b->hasNoPredecessors())
        unknown.push_back(arg);
      for (auto p = b->pred_begin(); p != b->pred_end(); ++p) {
        auto br = dyn_cast<BranchOpInterface>((*p)->getTerminator());
        Value in = br ? br.getSuccessorOperands(
                            p.getSuccessorIndex())[arg.getArgNumber()]
                      : Value();
        if (in)
          classes.unite(arg, in);
        else
          unknown.push_back(arg);
      }
    }
    for (Operation &op : *b)
      for (Value r : op.getResults()) {
        if (!isMem(r))
          continue;
        classes.insert(r);
        if (isUpdate(&op))
          classes.unite(op.getOperand(0), r);
        else
          (isa<MemNondetOp, MemConstOp>(op) ? roots : unknown).push_back(r);
      }
  }
  llvm::DenseMap<Value, Web *> byLeader;
  auto webOf = [&](Value v) -> Web & {
    Web *&w = byLeader[classes.find(v)];
    if (!w)
      w = webs.emplace_back(std::make_unique<Web>()).get();
    return *w;
  };
  for (Value r : roots) {
    Web &w = webOf(r);
    w.regular &= !w.root;
    w.root = r;
    w.nondetRoot = isa<MemNondetOp>(r.getDefiningOp());
  }
  for (Value v : unknown)
    webOf(v).regular = false;
  for (MemHavocOp op : havocs)
    if (op->getParentRegion() == &region) {
      candidates.insert(op);
      webOf(op.getMem()).wanted = true;
    }

  Position at;
  for (auto [block, b] : llvm::enumerate(cfg.order())) {
    auto add = [&](Value version, Operation *op, bool read) {
      Web &w = webOf(version);
      if (w.wanted && w.regular)
        w.events.push_back({at, version, op, read});
    };
    at = {at.at + 1, unsigned(block)};
    for (BlockArgument arg : b->getArguments())
      if (isMem(arg))
        add(arg, nullptr, false);
    for (Operation &op : *b) {
      ++at.at;
      if (isa<AllocaOp, MallocOp>(op))
        position[&op] = at;
      op.walk([&](Operation *user) {
        const bool nested = user != &op;
        if (isa<IsModifiedOp, PrintMemOp>(user))
          return; // the set of modified objects; a print changes nothing
        if (isa<LoadOp>(user)) {
          if (classes.contains(user->getOperand(0)))
            add(user->getOperand(0), user, true);
          return;
        }
        if (!nested && isUpdate(user)) {
          // the source is read before the write
          if (auto mv = dyn_cast<MemMoveOp>(user))
            add(mv.getSrc(), user, true);
          add(user->getOperand(0), user, false);
          return;
        }
        auto br = dyn_cast<BranchOpInterface>(user);
        for (OpOperand &use : user->getOpOperands())
          if (isMem(use.get()) && classes.contains(use.get()) &&
              (nested || !br ||
               !br.getSuccessorBlockArgument(use.getOperandNumber())))
            webOf(use.get()).regular = false;
      });
    }
    lastIn.push_back(at);
  }
}

/// Checks that the web is linear, and finds what precedes each of its
/// memhavocs, by one forward pass over the blocks between its first and its
/// last event.
void FreshIndex::sweep(Web &web) {
  if (web.events.empty())
    return;
  struct State {
    Value current; // null: the paths to here differ
    Position lastOpen;
    bool nested = false, any = false;
  };
  State start;
  start.current = web.root;
  const unsigned first = web.events.front().at.block,
                 last = web.events.back().at.block;
  SmallVector<State> out(last - first + 1);
  // no event of the web is before `first`
  auto atEndOf = [&](unsigned b) -> const State & {
    return b < first ? start : out[b - first];
  };
  SmallVector<std::pair<Operation *, Query>> found;
  auto event = web.events.begin();
  for (unsigned b = first; b <= last; ++b) {
    ArrayRef<unsigned> preds = cfg.predecessors(b);
    State s = preds.empty() ? start : atEndOf(preds.front());
    for (unsigned p : preds) {
      const State &in = atEndOf(p);
      if (in.current != s.current)
        s.current = Value();
      s.lastOpen = std::max(s.lastOpen, in.lastOpen);
      s.nested |= in.nested;
      s.any |= in.any;
    }
    bool hasArg = false;
    for (; event != web.events.end() && event->at.block == b; ++event) {
      if (!event->op) {
        auto arg = cast<BlockArgument>(event->version);
        Block *block = arg.getOwner();
        for (auto p = block->pred_begin(); p != block->pred_end(); ++p) {
          auto br = cast<BranchOpInterface>((*p)->getTerminator());
          Value in = br.getSuccessorOperands(
              p.getSuccessorIndex())[arg.getArgNumber()];
          if (in != atEndOf(cfg.positionOf(*p)).current)
            return; // not linear
        }
        if (std::exchange(hasArg, true))
          return; // two current versions
        s.current = arg;
        continue;
      }
      if (event->version != s.current)
        return; // not linear
      Operation *op = event->op;
      auto open = [&] {
        s.lastOpen = event->at;
        web.open.push_back(event->at);
      };
      if (event->read) {
        auto mv = dyn_cast<MemMoveOp>(op);
        const PointerSources::Sources &src =
            sources.of(mv ? mv.getSrcAddr() : cast<LoadOp>(op).getAddr());
        s.any = true;
        if (src.known)
          for (Operation *alloc : src.allocs)
            web.own[alloc].insert(event->at);
        else if (op->getParentRegion() == cfg.order().front()->getParent())
          open();
        else
          s.nested = true;
        continue;
      }
      const PointerSources::Sources &src = sources.of(op->getOperand(1));
      const bool single = src.known && src.allocs.size() == 1;
      if (single)
        web.own[src.allocs.front()].insert(event->at);
      if (src.known && candidates.contains(op)) {
        found.push_back({op, {&web, event->at, s.lastOpen, s.nested, s.any}});
        web.havocs.insert(event->at);
        if (!single)
          web.openHavocs.insert(event->at);
      } else {
        s.any |= !isa<ResetModifiedOp>(op); // no cell changes
        if (!single)
          open();
      }
      s.current = op->getResult(0);
    }
    out[b - first] = s;
  }
  queries.insert(found.begin(), found.end());
}

void DropFreshMemHavocPass::runOnOperation() {
  ProgramOp program = getOperation();
  SmallVector<MemHavocOp> havocs;
  // not of a shadow memory: null is a key there, and a shadow chain starts
  // at a constant or an arbitrary shadow root (sea.mem.const / sea.mem.nondet
  // ... shadow; a memhavoc of null with no allocation would pass the
  // freshness test vacuously; docs/design/ShadowMemories.md)
  MemoryRoles roles(program.getOperation());
  program.walk([&](MemHavocOp op) {
    if (isa<PtrType>(op.getAddr().getType()) && !roles.isShadow(op.getMem()))
      havocs.push_back(op);
  });
  if (havocs.empty())
    return;
  PointerSources sources;
  FreshIndex index(program, havocs, sources);
  std::optional<WalkDecider> walk;
  auto byWalk = [&](MemHavocOp op, ArrayRef<Operation *> objects) {
    if (!walk)
      walk.emplace(program);
    return (*walk)(op, objects);
  };
  // each check walks the program: small programs only
  const bool check = kExpensiveChecks && havocs.size() <= 256;
  uint64_t inbDrops = 0, nullDrops = 0;
  for (MemHavocOp op : havocs) {
    const PointerSources::Sources &src = sources.of(op.getAddr());
    if (!src.known)
      continue;
    const bool mayBeNull = src.null;
    // --memhavoc-null=error: a memhavoc of null is an error, not a no-op;
    // it stays so the run on null keeps it
    if (mayBeNull && !memhavocNullNoop)
      continue;
    std::optional<Decision> indexed = index.decide(op, src.allocs);
    if (!indexed)
      ++numWalks;
    Decision decision = indexed ? *indexed : byWalk(op, src.allocs);
    if (check && indexed) {
      Decision walked = byWalk(op, src.allocs);
      if (walked.drop != decision.drop ||
          (walked.drop && walked.any != decision.any))
        llvm::report_fatal_error(
            "sea-drop-fresh-memhavoc: the index disagrees with the walk of "
            "the memory chain (expensive checks)");
    }
    if (!decision.drop)
      continue;
    // A-SEP: the drop is sound only if no access through another provenance
    // touches the object's cells (after placement objects share one
    // memory): an access before the memhavoc (a write the chain walk passed,
    // a read of another object, or one before the allocation) must not, and
    // the memhavoc's cells outside its object (if any) are touched by no
    // other provenance. With no such access and the range in the object,
    // the object's cells are the initial memory's: unconstrained already,
    // and nothing saw them.
    bool inObject = rangeInObject(op);
    if (decision.any || !inObject)
      ++inbDrops;
    // The static out-of-object report (sea-vc --seam) runs on the lowered
    // program, where this memhavoc is gone: say it here. Best effort, as
    // cheap as rangeInObject; the A-SEP count above is the guarantee.
    if (!inObject)
      diag::warn("drop-fresh-memhavoc.range",
                 "dropped a memhavoc whose range this pass could not show "
                 "to be in its object: the drop rests on A-SEP, and the "
                 "out-of-object report does not see it",
                 op.getLoc());
    // a pointer that may be null: the drop rests on memhavoc(null) being a
    // no-op, counted with sea-guard-null-memhavoc's guards
    if (mayBeNull)
      ++nullDrops;
    index.dropped(op);
    op.getResult().replaceAllUsesWith(op.getMem());
    op.erase();
  }
  auto i64 = IntegerType::get(&getContext(), 64);
  if (inbDrops)
    program->setAttr(kDropFreshInbAttr, IntegerAttr::get(i64, inbDrops));
  if (nullDrops) {
    if (auto n = program->getAttrOfType<IntegerAttr>(kMemhavocNullGuardsAttr))
      nullDrops += n.getInt();
    program->setAttr(kMemhavocNullGuardsAttr, IntegerAttr::get(i64, nullDrops));
  }
}

} // namespace

std::unique_ptr<Pass> createDropFreshMemHavocPass(bool memhavocNullNoop) {
  return std::make_unique<DropFreshMemHavocPass>(memhavocNullNoop);
}

} // namespace sea
