// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- WrapFlags.cpp - nsw / nuw promises into assumes or asserts -*- C++ -*-//
//
// add / sub / mul / shl may carry LLVM's nsw / nuw flags (abs: nsw only):
// promises that the signed / unsigned result fits. Their value is always the
// wrapped one; this pass decides what the promise means for verification:
//   mode=assume  sea.assume "no overflow" (executions that break it are
//                infeasible: LLVM's poison is assumed not to happen);
//   mode=assert  sea.assert "no overflow" (overflow is checked);
//   mode=drop    the promise is forgotten (SeaHorn's behavior).
// In every mode the flags are removed. Overflow is expressed with the
// overflow ops (sea.saddo, ...), which sea-expand-intrinsics lowers; shl
// has no SMT-LIB overflow op and is checked by shifting back. sea.abs may
// carry nsw (LLVM's is_int_min_poison): the promise that its negation does
// not overflow, checked by sea.nego.
//
// Contract.
//   Accepts: any program. Produces: no nsw / nuw on add / sub / mul / shl /
//   abs (checked; sea.ptr.index keeps its GEP flags, its promise is
//   --check-ptr-index's); in assume / assert mode, one check per flag,
//   inserted right before the flagged op (mode=assert output has several
//   asserts: not BMC form).
//
//===----------------------------------------------------------------------===//

#include "PassUtils.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Transforms/Passes.h"

#include "mlir/IR/Builders.h"
#include "mlir/Pass/Pass.h"

using namespace mlir;
using llvm::APInt;

namespace sea {
namespace {

class WrapFlagsPass
    : public PassWrapper<WrapFlagsPass, OperationPass<ProgramOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(WrapFlagsPass)

  WrapFlagsPass() = default;
  WrapFlagsPass(const WrapFlagsPass &other) : PassWrapper(other) {}
  explicit WrapFlagsPass(StringRef m) { mode = m.str(); }

  StringRef getArgument() const final { return "sea-wrap-flags"; }
  StringRef getDescription() const final {
    return "Turn nsw / nuw promises into sea.assume or sea.assert of no "
           "overflow, or drop them";
  }

  void runOnOperation() override;

  Option<std::string> mode{*this, "mode",
                           llvm::cl::desc("assume, assert or drop"),
                           llvm::cl::init("assume")};
};

/// 1 iff shifting x left by s loses bits (unsigned: non-zero bits; signed:
/// bits that disagree with the sign): shifting back does not give x. The
/// shift computes the flagged shl's value and gets its location (`named`);
/// the other ops compute other values and get `loc`, without names.
static Value shlOverflows(OpBuilder &b, Location named, Location loc,
                          bool isSigned, Value x, Value s) {
  Value r = ShlOp::create(b, named, x.getType(), x, s);
  Value back = isSigned ? Value(AShrOp::create(b, loc, x.getType(), r, s))
                        : Value(LShrOp::create(b, loc, x.getType(), r, s));
  return ICmpOp::create(b, loc, ICmpPredicate::ne, back, x);
}

/// 1 iff the op's signed (isSigned) or unsigned result overflows. The ops
/// it builds compute other values than the op's: their location is the op's
/// without names (a weak print of the op's name must not show them;
/// docs/design/Print.md), but for shl's shift (shlOverflows).
static Value overflows(OpBuilder &b, Operation *op, bool isSigned) {
  Location loc = withoutNames(op->getLoc());
  Value x = op->getOperand(0);
  if (isa<AbsOp>(op))
    return NegOOp::create(b, loc, x);
  Value y = op->getOperand(1);
  if (isa<AddOp>(op))
    return isSigned ? Value(SAddOOp::create(b, loc, x, y))
                    : Value(UAddOOp::create(b, loc, x, y));
  if (isa<SubOp>(op))
    return isSigned ? Value(SSubOOp::create(b, loc, x, y))
                    : Value(USubOOp::create(b, loc, x, y));
  if (isa<MulOp>(op))
    return isSigned ? Value(SMulOOp::create(b, loc, x, y))
                    : Value(UMulOOp::create(b, loc, x, y));
  return shlOverflows(b, op->getLoc(), loc, isSigned, x, y);
}

void WrapFlagsPass::runOnOperation() {
  if (mode != "assume" && mode != "assert" && mode != "drop") {
    getOperation().emitError("sea-wrap-flags: mode must be assume, assert or "
                             "drop");
    return signalPassFailure();
  }
  OpBuilder b(&getContext());
  getOperation().walk([&](Operation *op) {
    if (!isa<AddOp, SubOp, MulOp, ShlOp, AbsOp>(op))
      return;
    for (StringRef flag : {"nsw", "nuw"}) {
      if (!op->hasAttr(flag))
        continue;
      op->removeAttr(flag);
      if (mode == "drop")
        continue;
      // the check keeps the op's location (names included); the values
      // it tests have other names than the op's result (overflows)
      Location loc = op->getLoc();
      b.setInsertionPoint(op);
      Value ov = overflows(b, op, flag == "nsw");
      Location at = withoutNames(loc);
      Value one = ConstOp::create(b, at, b.getI1Type(),
                                  IntegerAttr::get(b.getI1Type(), APInt(1, 1)));
      Value ok = XorOp::create(b, at, b.getI1Type(), ov, one);
      if (mode == "assume")
        AssumeOp::create(b, loc, ok);
      else
        AssertOp::create(b, loc, ok);
    }
  });
  getOperation().walk([&](Operation *op) {
    // sea.ptr.index keeps its GEP flags (its promise is --check-ptr-index's)
    if (isa<AddOp, SubOp, MulOp, ShlOp, AbsOp>(op) &&
        (op->hasAttr("nsw") || op->hasAttr("nuw"))) {
      (void)postconditionFailed("sea-wrap-flags", "a no-wrap flag", op);
      signalPassFailure();
      return WalkResult::interrupt();
    }
    return WalkResult::advance();
  });
}

} // namespace

std::unique_ptr<Pass> createWrapFlagsPass() {
  return std::make_unique<WrapFlagsPass>();
}

std::unique_ptr<Pass> createWrapFlagsPass(StringRef mode) {
  return std::make_unique<WrapFlagsPass>(mode);
}

} // namespace sea
