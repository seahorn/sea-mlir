// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- ShadowMemory.cpp - which memory values are shadow memories ---------===//
//
// include/sea/Dialect/Sea/ShadowMemory.h.
//
//===----------------------------------------------------------------------===//

#include "sea/Dialect/Sea/ShadowMemory.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Support/Diag.h"

#include "llvm/ADT/DenseSet.h"

#include "mlir/IR/Matchers.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"

using namespace mlir;

namespace sea {

static bool isMem(Value v) { return v && isa<MemType>(v.getType()); }

Value MemoryRoles::find(Value v) const { return classes.find(v); }

void MemoryRoles::unite(Value a, Value b) {
  if (!isMem(a) || !isMem(b))
    return;
  classes.unite(a, b);
}

MemoryRoles::MemoryRoles(Operation *root) {
  SmallVector<Value> shadowRoots, dataRoots;
  root->walk([&](Operation *op) {
    if (auto mc = dyn_cast<MemConstOp>(op)) {
      (mc.getShadow() ? shadowRoots : dataRoots).push_back(mc.getResult());
      classes.insert(mc.getResult());
    } else if (auto mn = dyn_cast<MemNondetOp>(op)) {
      dataRoots.push_back(mn.getResult());
      classes.insert(mn.getResult());
    } else if (isa<StoreOp, MemSetOp, MemMoveOp, MemHavocOp, MemFillOp,
                   BoxSetOp, ResetModifiedOp>(op)) {
      unite(op->getOperand(0), op->getResult(0));
    } else if (auto loop = dyn_cast<LoopOp>(op)) {
      Block &head = loop.getHead();
      unsigned i = 0;
      for (Value v : loop.getIterInit())
        unite(v, head.getArgument(i++));
      for (Value v : loop.getIns())
        unite(v, head.getArgument(i++));
      // a summary's regions read the same values: Inv over (state, ins),
      // Post_j over (ins, s0, v_j)
      if (loop.hasSummary()) {
        Block &inv = loop.getInv().front();
        for (unsigned k = 0, n = std::min(inv.getNumArguments(),
                                          head.getNumArguments());
             k < n; ++k)
          unite(inv.getArgument(k), head.getArgument(k));
      }
      for (unsigned j = 0, e = loop.getExits().size(); j < e; ++j) {
        Region *post = loop.getPost(j);
        if (!post)
          continue;
        SmallVector<Value> outer(loop.getIns());
        outer.append(loop.getIterInit().begin(), loop.getIterInit().end());
        for (BlockArgument a : loop.getExits()[j]->getArguments())
          outer.push_back(a);
        Block &pb = post->front();
        for (unsigned k = 0, n = std::min<unsigned>(pb.getNumArguments(),
                                                    outer.size());
             k < n; ++k)
          unite(pb.getArgument(k), outer[k]);
      }
    } else if (auto next = dyn_cast<LoopNextOp>(op)) {
      Block &head = next->getParentOfType<LoopOp>().getHead();
      for (auto [i, v] : llvm::enumerate(next.getValues()))
        unite(v, head.getArgument(i));
    } else if (auto exit = dyn_cast<LoopExitOp>(op)) {
      auto loop = exit->getParentOfType<LoopOp>();
      Block *dest = loop.getExits()[exit.getExit()];
      for (auto [i, v] : llvm::enumerate(exit.getValues()))
        unite(v, dest->getArgument(i));
    } else if (auto br = dyn_cast<BranchOpInterface>(op)) {
      for (unsigned s = 0, n = op->getNumSuccessors(); s < n; ++s) {
        SuccessorOperands ops = br.getSuccessorOperands(s);
        for (unsigned j = 0, m = ops.size(); j < m; ++j)
          if (Value in = ops[j])
            unite(in, op->getSuccessor(s)->getArgument(j));
      }
    }
  });
  for (Value r : shadowRoots) {
    roots[find(r)].shadow = r;
    hasShadow = true;
  }
  this->shadowRoots = shadowRoots;
  for (Value r : dataRoots)
    roots[find(r)].data = r;
}

Value MemoryRoles::shadowRootOf(Value mem) const {
  if (!hasShadow || !isMem(mem))
    return Value();
  auto it = roots.find(find(mem));
  return it == roots.end() ? Value() : it->second.shadow;
}

SmallVector<Value> MemoryRoles::shadowRootsOf(Value mem) const {
  SmallVector<Value> out;
  if (!hasShadow || !isMem(mem))
    return out;
  Value leader = find(mem);
  for (Value r : shadowRoots)
    if (find(r) == leader)
      out.push_back(r);
  return out;
}

MemoryRoles::Role MemoryRoles::roleOf(Value mem) const {
  if (!hasShadow || !isMem(mem))
    return Role::Data;
  auto it = roots.find(find(mem));
  if (it == roots.end() || !it->second.shadow)
    return Role::Data;
  return it->second.data ? Role::Mixed : Role::Shadow;
}

SmallVector<MemoryRoles::MixedClass> MemoryRoles::mixedClasses() const {
  SmallVector<MixedClass> out;
  llvm::DenseSet<Value> seen;
  for (Value s : shadowRoots) {
    Value leader = find(s);
    const Roots &r = roots.find(leader)->second;
    if (r.data && seen.insert(leader).second)
      out.push_back({r.shadow, r.data});
  }
  return out;
}

LogicalResult verifyShadowMemories(Operation *program) {
  MemoryRoles roles(program);
  bool ok = true;
  // a stride above 1 on a data memory of the exact layout: not in v1
  // (docs/design/BoxSet.md; the bounds check of a strided data run is the
  // convex extent, not built yet)
  program->walk([&](BoxSetOp set) {
    if (set.getStride() != 1 && !set.getMem().getType().isKeyed() &&
        roles.roleOf(set.getMem()) != MemoryRoles::Role::Shadow) {
      diag::error("box-set.stride-layout",
                  "sea.box.set with a stride above 1 on a data memory of the "
                  "exact layout (strides need a keyed or a shadow memory)",
                  set.getLoc());
      ok = false;
    }
  });
  // a key's base points to the start of an object (sea.shadow.key's
  // contract): a base visibly past it, sea.ptr.add of a nonzero constant,
  // is refused here; the interpreter refuses any other at run time
  program->walk([&](ShadowKeyOp sk) {
    auto add = sk.getBase().getDefiningOp<PtrAddOp>();
    APInt off;
    if (add && matchPattern(add.getOffset(), m_ConstantInt(&off)) &&
        !off.isZero()) {
      diag::error("shadow.key-base",
                  "sea.shadow.key of a base that is not the start of an "
                  "object (sea.ptr.add of a nonzero constant); use "
                  "sea.ptr.base",
                  sk.getLoc());
      ok = false;
    }
  });
  if (!roles.anyShadow())
    return success(ok);
  for (const MemoryRoles::MixedClass &m : roles.mixedClasses()) {
    diag::error("shadow.mixed-chain",
                "a memory value may be a shadow memory (started by the "
                "sea.mem.const ... shadow here) on one path and a data "
                "memory on another; keep them apart",
                m.shadowRoot.getLoc());
    ok = false;
  }
  auto isPointerLike = [](Type t) { return isa<PtrType, AddrType>(t); };
  program->walk([&](Operation *op) {
    if (auto mv = dyn_cast<MemMoveOp>(op)) {
      MemoryRoles::Role d = roles.roleOf(mv.getMem()),
                        s = roles.roleOf(mv.getSrc());
      if ((d == MemoryRoles::Role::Shadow) !=
          (s == MemoryRoles::Role::Shadow)) {
        diag::error("shadow.memmove-mixed",
                    "a memmove between a shadow memory and a data memory: "
                    "copy metadata into data (or back) by loads and stores",
                    op->getLoc());
        ok = false;
      }
      return;
    }
    Value mem;
    Type cell;
    if (auto ld = dyn_cast<LoadOp>(op)) {
      mem = ld.getMem();
      cell = ld.getResult().getType();
    } else if (auto st = dyn_cast<StoreOp>(op)) {
      mem = st.getMem();
      cell = st.getValue().getType();
    } else if (auto pm = dyn_cast<PrintMemOp>(op)) {
      if (!pm.isStrong())
        return; // weak: named, read as the name says
      mem = pm.getMemValue();
      cell = pm.getType();
    }
    if (mem && cell && isPointerLike(cell) &&
        roles.roleOf(mem) != MemoryRoles::Role::Data) {
      diag::error("shadow.pointer-cell",
                  "a pointer or address in a shadow memory: its cells hold "
                  "integers (metadata), not pointers",
                  op->getLoc());
      ok = false;
    }
  });
  return success(ok);
}

SmallVector<PairFormAccess> pairFormAccesses(Operation *program,
                                             const MemoryRoles &roles) {
  SmallVector<PairFormAccess> out;
  if (!roles.anyShadow())
    return out;
  // the accesses of each pointer-indexed shadow class, by its root; a class
  // leaves the per-object form at its first access that is not a single-cell
  // load or store at a sea.ptr.base
  llvm::DenseMap<Value, SmallVector<PairFormAccess>> byRoot;
  llvm::DenseSet<Value> notPerObject;
  SmallVector<Value> order;
  auto note = [&](Operation *op, Value mem, Value addr, bool perObject) {
    if (roles.roleOf(mem) != MemoryRoles::Role::Shadow ||
        !isa<PtrType>(addr.getType()))
      return;
    Value root = roles.shadowRootOf(mem);
    auto [it, fresh] = byRoot.try_emplace(root);
    if (fresh)
      order.push_back(root);
    it->second.push_back({op, mem, addr});
    if (!perObject)
      notPerObject.insert(root);
  };
  auto singleCell = [](Value mem, Type value) {
    auto t = cast<MemType>(mem.getType());
    return t.isKeyed() ||
           value.getIntOrFloatBitWidth() == t.getCell().getWidth();
  };
  auto atBase = [](Value addr) {
    return bool(addr.getDefiningOp<PtrBaseOp>());
  };
  program->walk([&](Operation *op) {
    if (auto ld = dyn_cast<LoadOp>(op))
      note(op, ld.getMem(), ld.getAddr(),
           atBase(ld.getAddr()) &&
               singleCell(ld.getMem(), ld.getResult().getType()));
    else if (auto st = dyn_cast<StoreOp>(op))
      note(op, st.getMem(), st.getAddr(),
           atBase(st.getAddr()) &&
               singleCell(st.getMem(), st.getValue().getType()));
    else if (auto mv = dyn_cast<MemMoveOp>(op)) {
      note(op, mv.getMem(), mv.getAddr(), false);
      note(op, mv.getSrc(), mv.getSrcAddr(), false);
    } else if (isa<MemSetOp, MemHavocOp, MemFillOp, BoxSetOp>(op))
      note(op, op->getOperand(0), op->getOperand(1), false);
  });
  for (Value root : order)
    if (notPerObject.contains(root))
      out.append(byRoot[root]);
  return out;
}

} // namespace sea
