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

#include "mlir/Interfaces/ControlFlowInterfaces.h"

using namespace mlir;

namespace sea {

static bool isMem(Value v) { return v && isa<MemType>(v.getType()); }

Value MemoryRoles::find(Value v) const {
  auto it = parent.find(v);
  if (it == parent.end() || it->second == v)
    return v;
  Value r = find(it->second);
  parent[v] = r;
  return r;
}

void MemoryRoles::unite(Value a, Value b) {
  if (!isMem(a) || !isMem(b))
    return;
  parent.try_emplace(a, a);
  parent.try_emplace(b, b);
  Value ra = find(a), rb = find(b);
  if (ra != rb)
    parent[ra] = rb;
}

MemoryRoles::MemoryRoles(Operation *root) {
  SmallVector<Value> shadowRoots, dataRoots;
  root->walk([&](Operation *op) {
    if (auto mc = dyn_cast<MemConstOp>(op)) {
      (mc.getShadow() ? shadowRoots : dataRoots).push_back(mc.getResult());
      parent.try_emplace(mc.getResult(), mc.getResult());
    } else if (auto mn = dyn_cast<MemNondetOp>(op)) {
      dataRoots.push_back(mn.getResult());
      parent.try_emplace(mn.getResult(), mn.getResult());
    } else if (isa<StoreOp, MemSetOp, MemMoveOp, MemHavocOp, MemFillOp,
                   ResetModifiedOp>(op)) {
      unite(op->getOperand(0), op->getResult(0));
    } else if (auto loop = dyn_cast<LoopOp>(op)) {
      Block &head = loop.getHead();
      unsigned i = 0;
      for (Value v : loop.getIterInit())
        unite(v, head.getArgument(i++));
      for (Value v : loop.getIns())
        unite(v, head.getArgument(i++));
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
  if (!roles.anyShadow())
    return success();
  bool ok = true;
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

} // namespace sea
