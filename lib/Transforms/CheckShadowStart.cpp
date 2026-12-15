// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- CheckShadowStart.cpp - shadow ranges that start before their object ===//
//
// docs/design/ShadowMemories.md, "Ranges that start before their object".
// A pointer-keyed shadow memory of the pair form keys a cell by (object,
// offset) with offsets of w + 1 bits and no wrap. A range operation whose
// start pointer is before its object (offset negative as a signed number,
// e.g. buf - 1) starts at offset 2^w - k: its cells are (object, 2^w - k +
// j), none of the object's cells 0, 1, ... it seems to cover. That is the
// semantics (sea-run agrees: it counts such accesses, interp.shadow-outside),
// but rarely what a client means. This pass is the job that asks whether any
// execution does it: before every range operation of a pair-form shadow
// memory (memset, memmove per shadow side, memhavoc, mem.fill, box.set)
//     sea.assert (len == 0) | (sea.ptr.diff p, (sea.ptr.base p)) >=s 0
//                | sea.ptr.dereferenceable p, 1
// named `sea.shadow.start` (loc("sea.shadow.start"(<op's loc>))). A range of
// length 0 touches no cell, as in sea-run, whose count is per cell access.
// The last disjunct keeps a start cell that is in its object (an object of
// more than 2^(w-1) units, whose offsets above 2^(w-1) read negative):
// dereferenceable p, 1 is off <u size and p not null, the complement of
// sea-run's "outside" for the start cell but for liveness, so every
// execution that fails the assert is one sea-run counts in
// interp.shadow-outside (a negative offset, the start cell null or past its
// object's size); ranges that run past the end are not checked (they are
// intended).
//
// The program's own asserts are dropped (the job checks every execution,
// not the functional property); premise asserts (kPremiseAttr) stay, and the
// top of a tagged assert stays a reach target, as in sea-check-align.
// Run on the abstract program before sea-lower-shadow (pointers still have
// their objects). A program with no such range operation gets no assert
// (warning check-shadow-start.none: the unsat says nothing).
//
// Contract.
//   Accepts: an abstract program after sea-verify-shadow.
//   Produces: one assert per (range operation, shadow side), no original
//     assert but the premise asserts.
//
//===----------------------------------------------------------------------===//

#include "PassUtils.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Dialect/Sea/ShadowMemory.h"
#include "sea/Support/Diag.h"
#include "sea/Transforms/Passes.h"

#include "mlir/IR/Builders.h"
#include "mlir/Pass/Pass.h"

#include "llvm/ADT/DenseSet.h"

using namespace mlir;

namespace sea {
namespace {

class CheckShadowStartPass
    : public PassWrapper<CheckShadowStartPass, OperationPass<ProgramOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(CheckShadowStartPass)

  StringRef getArgument() const final { return "sea-check-shadow-start"; }
  StringRef getDescription() const final {
    return "Assert that no range operation of a pointer-keyed shadow memory "
           "starts before its object; drop the program's asserts";
  }

  void runOnOperation() override;
};

void CheckShadowStartPass::runOnOperation() {
  ProgramOp program = getOperation();
  MLIRContext *ctx = &getContext();
  OpBuilder b(ctx);
  SmallVector<AssertOp> original;
  program.walk([&](AssertOp a) {
    if (!a->hasAttr(kPremiseAttr))
      original.push_back(a);
  });
  MemoryRoles roles(program.getOperation());
  unsigned checks = 0;
  llvm::DenseSet<std::pair<Operation *, Value>> done;
  for (const PairFormAccess &a :
       pairFormAccesses(program.getOperation(), roles)) {
    Operation *op = a.op;
    if (isa<LoadOp, StoreOp>(op) || !done.insert({op, a.addr}).second)
      continue;
    Value len;
    if (auto ms = dyn_cast<MemSetOp>(op))
      len = ms.getLen();
    else if (auto mv = dyn_cast<MemMoveOp>(op))
      len = mv.getLen();
    else if (auto mh = dyn_cast<MemHavocOp>(op))
      len = mh.getLen();
    else if (auto bs = dyn_cast<BoxSetOp>(op))
      len = bs.getCount();
    else if (auto mf = dyn_cast<MemFillOp>(op)) {
      if (mf.getData().getNumElements() == 0)
        continue;
    } else {
      continue;
    }
    Location loc = op->getLoc();
    b.setInsertionPoint(op);
    unsigned w = cast<PtrType>(a.addr.getType()).getWidth();
    auto iW = b.getIntegerType(w);
    Value base = PtrBaseOp::create(b, loc, a.addr);
    Value off = PtrDiffOp::create(b, loc, iW, a.addr, base);
    Value zero = ConstOp::create(b, loc, iW, IntegerAttr::get(iW, 0));
    Value ok = ICmpOp::create(b, loc, ICmpPredicate::sge, off, zero);
    // a start cell inside its object is no start before it, whatever the
    // sign of its offset (an object larger than 2^(w-1)): sea-run's
    // shadowKey counts no such cell as outside
    Value one = ConstOp::create(b, loc, iW, IntegerAttr::get(iW, 1));
    Value in = PtrDereferenceableOp::create(b, loc, a.addr, one);
    ok = OrOp::create(b, loc, ok, in);
    if (len) {
      Type lt = len.getType();
      Value lz = ConstOp::create(b, loc, lt, IntegerAttr::get(lt, 0));
      Value empty = ICmpOp::create(b, loc, ICmpPredicate::eq, len, lz);
      ok = OrOp::create(b, loc, empty, ok);
    }
    AssertOp::create(
        b, NameLoc::get(StringAttr::get(ctx, kShadowStartAssertName), loc), ok);
    ++checks;
  }
  for (AssertOp a : original) {
    b.setInsertionPoint(a);
    // the top of a tagged assert stays a reach target (sea-vc --reach)
    if (Attribute site = a->getAttr(kReachSiteAttr))
      createReachSiteMarker(b, a.getLoc(), a->getName().getStringRef(), site);
    a.erase();
  }
  if (!checks)
    diag::warn("check-shadow-start.none",
               "no range operation of a pointer-keyed shadow memory: nothing "
               "to check (an unsat says nothing)",
               program.getLoc());
}

} // namespace

std::unique_ptr<Pass> createCheckShadowStartPass() {
  return std::make_unique<CheckShadowStartPass>();
}

} // namespace sea
