// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- LowerShadow.cpp - pair keys for pointer-indexed shadow memories ----===//
//
// docs/design/ShadowMemories.md, section 3. A pointer-indexed shadow memory
// is a total map from (object, offset) to cells (the interpreter's keys).
// After placement a pointer is an address, and an address-keyed map is not
// that map: a key outside its object can meet another object's cell. This
// pass gives every such memory, before placement, keys the VC can tell
// apart without a premise:
//
//   per-object form: every access of the class is a single-cell load or
//     store at a sea.ptr.base (sea-lower-tracking's form; pairFormAccesses
//     lists none of them): unchanged but for its root's mark
//     (kShadowPerObjectAttr, which sea-place-static asks for). Its keys are the
//     objects' own bases, distinct after placement.
//   pair form: every other pointer-indexed shadow class. Its memory type
//     becomes !sea.mem<!sea.key<w>, C, L>, and each access's pointer p
//     (load, store, memset, memmove both sides, memhavoc, fill, box.set,
//     strong print.mem) becomes
//       %b = sea.ptr.base %p
//       %d = sea.ptr.diff %p, %b            (w bits: p's offset)
//       %o = sea.zext %d : iw to i(w+1)
//       %k = sea.shadow.key %b, %o          (2w + 1 bits)
//     and each range length is zero-extended to 2w + 1 bits; a sea.box.set's
//     count becomes min(n, 2^(w-a)) (the pointer set's clamp, below). The
//     cells of an access of k units are k + j (offsetIndex steps the key's
//     offset), so offsets do not wrap: the (w + 1)-th offset bit holds the
//     carry, as the interpreter's (object, offset + j) keys.
//
// sea-lower-fat-pointers (after this pass) makes ptr.base / ptr.diff
// arithmetic on the offset companion; placement makes the base an address.
// The key of a pointer loaded from memory rests on that companion
// (ptr-meta-intact, reported by the fat-pointer lowering when it applies).
//
// Contract.
//   Accepts: an abstract program after sea-verify-shadow (no mixed chain,
//     no pointer cell).
//   Produces: no pointer-indexed shadow memory but those of the per-object
//     form; the pair-form classes keyed by sea.shadow.key, range lengths of
//     their index width. Errors (the program is not lowered):
//       shadow.key-from-int  a pair-form key that may come from
//                            sea.ptr.from_int of a value other than the
//                            constant 0 (no object: the abstract
//                            interpreter stops on it; for integer keys use
//                            an address-indexed shadow memory)
//       shadow.tracked       a tracked update, is_modified or
//                            reset_modified of a pair-form memory
//     Warning: shadow.range-before-object, a range operation (memset,
//       memmove side, memhavoc, fill, box.set) of a pair-form memory whose
//       start offset is a constant negative as a signed number (an
//       allocation, global, ptr.base or null through ptr.add / ptr.index of
//       constants): it covers none of the object's cells from offset 0
//       (ShadowMemories.md, "Ranges that start before their object";
//       sea-vc --check-shadow-start checks every execution).
//
//===----------------------------------------------------------------------===//

#include "PassUtils.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Dialect/Sea/ShadowMemory.h"
#include "sea/Support/Diag.h"
#include "sea/Transforms/Passes.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/Matchers.h"
#include "mlir/Pass/Pass.h"

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/StringExtras.h"

using namespace mlir;

namespace sea {
namespace {

/// May \p p come from sea.ptr.from_int of anything but the constant 0
/// (through ptr.add, ptr.index, ptr.base, select and block arguments)?
bool mayComeFromInt(Value p) {
  llvm::DenseSet<Value> seen;
  SmallVector<Value> work{p};
  while (!work.empty()) {
    Value v = work.pop_back_val();
    if (!seen.insert(v).second)
      continue;
    if (auto arg = dyn_cast<BlockArgument>(v)) {
      Block *b = arg.getOwner();
      for (auto it = b->pred_begin(); it != b->pred_end(); ++it) {
        auto br = dyn_cast<BranchOpInterface>((*it)->getTerminator());
        if (!br)
          continue;
        if (Value in = br.getSuccessorOperands(
                it.getSuccessorIndex())[arg.getArgNumber()])
          work.push_back(in);
      }
      continue;
    }
    Operation *def = v.getDefiningOp();
    if (auto fi = dyn_cast<PtrFromIntOp>(def)) {
      APInt k;
      if (!matchPattern(fi.getValue(), m_ConstantInt(&k)) || !k.isZero())
        return true;
      continue;
    }
    if (auto add = dyn_cast<PtrAddOp>(def))
      work.push_back(add.getPtr());
    else if (auto pi = dyn_cast<PtrIndexOp>(def))
      work.push_back(pi.getBase());
    else if (auto pb = dyn_cast<PtrBaseOp>(def))
      work.push_back(pb.getPtr());
    else if (auto sel = dyn_cast<SelectOp>(def)) {
      work.push_back(sel.getTrueValue());
      work.push_back(sel.getFalseValue());
    }
    // allocations, globals, null, nondet and loaded pointers: an object
  }
  return false;
}

/// The size of \p p's object, zero-extended to \p m bits, when it is a
/// constant: an allocation of a constant size or a global, through ptr.add,
/// ptr.index and ptr.base (offsets do not matter). None otherwise (null,
/// nondet, loaded pointers, symbolic sizes).
std::optional<APInt> constObjectSize(Value p, unsigned m) {
  for (unsigned steps = 0; steps < 64; ++steps) {
    Operation *def = p.getDefiningOp();
    if (!def)
      return std::nullopt;
    if (auto g = dyn_cast<GlobalOp>(def))
      return APInt(64, g.getSize()).zextOrTrunc(m);
    if (isa<AllocaOp, MallocOp>(def)) {
      APInt c;
      if (!matchPattern(def->getOperand(0), m_ConstantInt(&c)))
        return std::nullopt;
      return c.zextOrTrunc(m);
    }
    if (auto add = dyn_cast<PtrAddOp>(def))
      p = add.getPtr();
    else if (auto pi = dyn_cast<PtrIndexOp>(def);
             pi && isa<PtrType>(pi.getBase().getType()))
      p = pi.getBase();
    else if (auto pb = dyn_cast<PtrBaseOp>(def))
      p = pb.getPtr();
    else
      return std::nullopt;
  }
  return std::nullopt;
}

/// The offset of \p p in its object, w bits, when it is a constant: an
/// allocation, a global, a ptr.base or null (offset 0) through ptr.add of
/// a constant and ptr.index of constant indices. None otherwise.
std::optional<APInt> constOffset(Value p) {
  unsigned w = cast<PtrType>(p.getType()).getWidth();
  APInt off(w, 0);
  for (unsigned steps = 0; steps < 64; ++steps) {
    Operation *def = p.getDefiningOp();
    if (!def)
      return std::nullopt;
    if (isa<AllocaOp, MallocOp, GlobalOp, PtrBaseOp, PtrNullOp>(def))
      return off;
    if (auto add = dyn_cast<PtrAddOp>(def)) {
      APInt c;
      if (!matchPattern(add.getOffset(), m_ConstantInt(&c)))
        return std::nullopt;
      off += c;
      p = add.getPtr();
      continue;
    }
    if (auto pi = dyn_cast<PtrIndexOp>(def)) {
      if (!isa<PtrType>(pi.getBase().getType()))
        return std::nullopt;
      off += APInt(w, uint64_t(pi.getOffset()), /*isSigned=*/true,
                   /*implicitTrunc=*/true);
      for (auto [k, i] : llvm::enumerate(pi.getIndices())) {
        APInt c;
        if (!matchPattern(i, m_ConstantInt(&c)))
          return std::nullopt;
        APInt s(w, uint64_t(pi.getStrides()[k]), /*isSigned=*/true,
                /*implicitTrunc=*/true);
        off += c.sextOrTrunc(w) * s;
      }
      p = pi.getBase();
      continue;
    }
    return std::nullopt;
  }
  return std::nullopt;
}

class LowerShadowPass
    : public PassWrapper<LowerShadowPass, OperationPass<ProgramOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(LowerShadowPass)

  StringRef getArgument() const final { return "sea-lower-shadow"; }
  StringRef getDescription() const final {
    return "Pair keys (object base, offset) for pointer-indexed shadow "
           "memories (docs/design/ShadowMemories.md)";
  }
  void runOnOperation() override;
};

void LowerShadowPass::runOnOperation() {
  ProgramOp program = getOperation();
  MemoryRoles roles(program.getOperation());
  SmallVector<PairFormAccess> accesses =
      pairFormAccesses(program.getOperation(), roles);
  // the per-object classes keep their pointer keys: marked for placement
  llvm::DenseSet<Value> pairRoots;
  for (const PairFormAccess &a : accesses)
    for (Value r : roles.shadowRootsOf(a.mem))
      pairRoots.insert(r);
  program.walk([&](Operation *op) {
    if (isShadowRoot(op) &&
        isa<PtrType>(cast<MemType>(op->getResult(0).getType()).getIndex()) &&
        !pairRoots.contains(op->getResult(0)))
      op->setAttr(kShadowPerObjectAttr, UnitAttr::get(&getContext()));
  });
  if (accesses.empty())
    return;
  auto inPair = [&](Value mem) {
    Value r = roles.shadowRootOf(mem);
    return r && pairRoots.contains(r);
  };

  // refusals first: nothing changes on an error
  bool ok = true;
  program.walk([&](Operation *op) {
    if (op->getNumOperands() == 0 || !isa<MemType>(op->getOperand(0).getType()))
      return;
    if ((isa<IsModifiedOp, ResetModifiedOp>(op) || op->hasAttr("tracked")) &&
        inPair(op->getOperand(0))) {
      diag::error("shadow.tracked",
                  "modification tracking of a shadow memory with pair keys "
                  "is not defined",
                  op->getLoc());
      ok = false;
    }
  });
  for (const PairFormAccess &a : accesses)
    if (mayComeFromInt(a.addr)) {
      diag::error("shadow.key-from-int",
                  "a shadow key that may come from sea.ptr.from_int: the "
                  "pointer has no object; for metadata over integer keys "
                  "use an address-indexed shadow memory",
                  a.op->getLoc());
      ok = false;
    }
  if (!ok)
    return signalPassFailure();
  // a range that starts before its object: by the contract its cells are
  // (object, 2^w - k + j), none of the object's own; rarely what is meant.
  // Not when the start cell is inside an object of a known size above
  // 2^(w-1) (sea-run counts no such access as outside: shadowKey)
  for (const PairFormAccess &a : accesses) {
    if (isa<LoadOp, StoreOp>(a.op))
      continue;
    std::optional<APInt> off = constOffset(a.addr);
    if (!off || !off->isNegative())
      continue;
    unsigned m = off->getBitWidth() + 64;
    std::optional<APInt> size = constObjectSize(a.addr, m);
    if (size && size->ugt(off->zext(m)))
      continue;
    {
      diag::warn("shadow.range-before-object",
                 "a range operation of a pointer-keyed shadow memory starts at "
                 "offset " +
                     llvm::toString(*off, 10, /*Signed=*/true) +
                     " of its object: it writes or reads none of "
                     "the object's cells from offset 0 (keys do not wrap; "
                     "sea-vc --check-shadow-start checks every execution)",
                 a.op->getLoc());
    }
  }

  MLIRContext *ctx = &getContext();
  // the new memory types: every memory value of a pair class
  SmallVector<Value> members;
  program.walk([&](Operation *op) {
    for (Value r : op->getResults())
      if (isa<MemType>(r.getType()) && inPair(r))
        members.push_back(r);
    for (Region &reg : op->getRegions())
      for (Block &b : reg)
        for (BlockArgument a : b.getArguments())
          if (isa<MemType>(a.getType()) && inPair(a))
            members.push_back(a);
  });
  for (Value v : members) {
    auto t = cast<MemType>(v.getType());
    auto pt = cast<PtrType>(t.getIndex());
    v.setType(MemType::get(ctx, KeyType::get(ctx, pt.getWidth()), t.getCell(),
                           t.getLayout()));
  }

  OpBuilder b(ctx);
  auto keyOf = [&](Operation *at, Value p) -> Value {
    b.setInsertionPoint(at);
    Location loc = at->getLoc();
    auto pt = cast<PtrType>(p.getType());
    unsigned w = pt.getWidth();
    Value base = PtrBaseOp::create(b, loc, p);
    Value d = PtrDiffOp::create(b, loc, b.getIntegerType(w), p, base);
    Value o = ZExtOp::create(b, loc, b.getIntegerType(w + 1), d);
    return ShadowKeyOp::create(b, loc, KeyType::get(ctx, w), base, o);
  };
  auto widenLen = [&](Operation *at, OpOperand &len) {
    unsigned w = cast<MemType>(at->getOperand(0).getType()).getIndexWidth();
    if (bitWidthOf(len.get().getType()) == w)
      return;
    b.setInsertionPoint(at);
    len.set(ZExtOp::create(b, at->getLoc(), b.getIntegerType(w), len.get()));
  };
  // a sea.box.set: the pointer-indexed set writes (obj, off + s * t) for
  // t < min(n, 2^(w-a)) (the clamp at the pointer's w bits); the key-indexed
  // set clamps at the key's 2w + 1 bits, so the count becomes
  // min(n, 2^(w-a)) unless it is a constant no larger, or w - a >= 64 (no
  // i64 count reaches the clamp). Then off < 2^w and s * t < 2^w: every
  // cell's offset stays below 2^(w+1), in the key's block, and the cells
  // are the pointer set's (docs/design/BoxSet.md, "Pair keys").
  auto clampCount = [&](BoxSetOp op) {
    unsigned w = cast<KeyType>(op.getAddr().getType()).getWidth();
    unsigned a = op.getStrideLog2();
    if (w - a >= 64)
      return;
    APInt n, cap = APInt::getOneBitSet(64, w - a);
    const bool constant = matchPattern(op.getCount(), m_ConstantInt(&n));
    if (constant && n.ule(cap))
      return;
    b.setInsertionPoint(op);
    Location loc = op.getLoc();
    auto i64 = b.getI64Type();
    Value c = ConstOp::create(b, loc, i64, IntegerAttr::get(i64, cap));
    if (constant) { // the clamp itself, still a constant to expand
      op.getCountMutable().set(c);
      return;
    }
    Value lt = ICmpOp::create(b, loc, ICmpPredicate::ult, op.getCount(), c);
    op.getCountMutable().set(
        SelectOp::create(b, loc, i64, lt, op.getCount(), c));
  };
  llvm::DenseSet<Operation *> lengthsDone;
  for (const PairFormAccess &a : accesses) {
    Operation *op = a.op;
    for (OpOperand &u : op->getOpOperands())
      if (u.get() == a.addr && isa<PtrType>(u.get().getType())) {
        // a memmove with one pointer for both sides: each operand once
        if (auto mv = dyn_cast<MemMoveOp>(op)) {
          bool dst = &u == &mv.getAddrMutable();
          if ((dst ? mv.getMem() : mv.getSrc()) != a.mem)
            continue;
        }
        u.set(keyOf(op, a.addr));
        break;
      }
    if (!lengthsDone.insert(op).second)
      continue;
    if (auto bs = dyn_cast<BoxSetOp>(op))
      clampCount(bs);
    if (auto ms = dyn_cast<MemSetOp>(op))
      widenLen(op, ms.getLenMutable());
    else if (auto mv = dyn_cast<MemMoveOp>(op))
      widenLen(op, mv.getLenMutable());
    else if (auto mh = dyn_cast<MemHavocOp>(op))
      widenLen(op, mh.getLenMutable());
  }
  // strong prints of a pair memory: the key like a load's
  program.walk([&](PrintMemOp pm) {
    if (!pm.isStrong() ||
        !isa<KeyType>(cast<MemType>(pm.getMemValue().getType()).getIndex()))
      return;
    Value p = pm.getAddrValue();
    if (isa<PtrType>(p.getType()))
      pm->setOperand(1, keyOf(pm, p));
  });
  // postcondition: no pointer key of a key-indexed memory
  WalkResult bad = program.walk([&](Operation *op) {
    if (op->getNumOperands() < 2 || !isa<MemType>(op->getOperand(0).getType()))
      return WalkResult::advance();
    auto t = cast<MemType>(op->getOperand(0).getType());
    if (isa<KeyType>(t.getIndex()) && isa<PtrType>(op->getOperand(1).getType()))
      return WalkResult::interrupt();
    return WalkResult::advance();
  });
  if (bad.wasInterrupted()) {
    (void)postconditionFailed("sea-lower-shadow",
                              "a pair-form memory accessed by a pointer",
                              program);
    return signalPassFailure();
  }
  // every box.set's cells stay in its key's block (clampCount)
  for (const PairFormAccess &a : accesses)
    if (auto bs = dyn_cast<BoxSetOp>(a.op);
        bs && !keyRunBounded(bs.getAddr(), bs.getCount(), bs.getStrideLog2())) {
      (void)postconditionFailed("sea-lower-shadow",
                                "a sea.box.set whose key may carry", bs);
      return signalPassFailure();
    }
}

} // namespace

std::unique_ptr<Pass> createLowerShadowPass() {
  return std::make_unique<LowerShadowPass>();
}

} // namespace sea
