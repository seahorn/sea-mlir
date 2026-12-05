// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- ExpandBoxSet.cpp - sea.box.set of constant count -> stores -*- C++
//-*-===//
//
// docs/design/BoxSet.md. A sea.box.set whose count n is a constant becomes
// one store per written cell, in order: the body cloned with t := the
// constant t (sccp / canonicalize fold it later), its yield stored at
//   addr + stride * t    for t = 0 .. min(n, 2^(w-a)) - 1
// (the clamp: the cells with stride * t < 2^w, utils/derive-box-set.py
// "expand"). n = 0 (or a clamp of 0 cells, which needs w < a: refused by
// the verifier) replaces the op by its memory operand: no store, no mark.
//
//   %m1 = sea.box.set %m0[%p] (%t) = 0 to %c2 { ... yield %v } inplace : !m
// ->
//   (body at t = 0)  %s0 = sea.store %m0[%p], %v0 inplace : !m, i8
//   (body at t = 1)  %q1 = sea.ptr.add %p, %c1
//                    %m1 = sea.store %s0[%q1], %v1 inplace : !m, i8
//
// Exact: the stores write the cells the op writes, with its values, and
// nothing else; distinct cells (stride * t < 2^w), so the order does not
// matter. `inplace` as sea-expand-mem-fill; `tracked` on every store (a
// tracked set of at least one cell marks the object of `addr`; so do the
// tracked stores at offsets of `addr`, while they stay in that object: a
// data memory's run is checked in its object, a shadow memory is tracked
// only per object). A data memory's checks: the stores check each cell,
// the op checks the extent; the same cells.
//
// Option keep (sea-vc --mem=lambda): every box.set stays, the lambda
// encoding takes the definition directly, for any count. Without it a set
// of a non-constant count is an error, vc.box-set-symbolic (no bounded
// expansion with an assume).
// A constant count above max-cells (default 2^16, memset's VC expansion
// limit, kVCMaxExpandedCells) is an error too, vc.box-set-large; above
// kVCWarnExpandedCells (1024) cells the expansion warns,
// vc.box-set-expanded-large. The interpreter's limit (2^20) is separate.
//
// Contract.
//   Accepts: any program.
//   Produces: no sea.box.set, or with keep the input unchanged (checked:
//     sea-expand-box-set.postcondition).
//
//===----------------------------------------------------------------------===//

#include "PassUtils.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Dialect/Sea/Semantics.h"
#include "sea/Support/Diag.h"
#include "sea/Transforms/Passes.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/IR/Matchers.h"
#include "mlir/Pass/Pass.h"

using namespace mlir;

namespace sea {
namespace {

class ExpandBoxSetPass
    : public PassWrapper<ExpandBoxSetPass, OperationPass<ProgramOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(ExpandBoxSetPass)

  ExpandBoxSetPass() = default;
  ExpandBoxSetPass(const ExpandBoxSetPass &other) : PassWrapper(other) {}
  explicit ExpandBoxSetPass(bool k) { keep = k; }

  StringRef getArgument() const final { return "sea-expand-box-set"; }
  StringRef getDescription() const final {
    return "Expand each sea.box.set of a constant count into one store per "
           "written cell, the body cloned at each index";
  }

  void runOnOperation() override;

  Option<bool> keep{
      *this, "keep",
      llvm::cl::desc("Keep every sea.box.set (sea-vc --mem=lambda encodes "
                     "them); else a non-constant count is an error"),
      llvm::cl::init(false)};
  Option<uint64_t> maxCells{
      *this, "max-cells",
      llvm::cl::desc("The most cells a constant count may expand into "
                     "(default: memset's VC expansion limit, 2^16)"),
      llvm::cl::init(kVCMaxExpandedCells)};
};

void ExpandBoxSetPass::runOnOperation() {
  ProgramOp program = getOperation();
  SmallVector<BoxSetOp> sets;
  program.walk([&](BoxSetOp op) { sets.push_back(op); });
  if (sets.empty() || keep)
    return markAllAnalysesPreserved();
  bool ok = true;
  for (BoxSetOp op : sets) {
    APInt n;
    if (!matchPattern(op.getCount(), m_ConstantInt(&n))) {
      diag::error("vc.box-set-symbolic",
                  "sea.box.set with a count that is not a constant: the "
                  "array encoding expands constant counts only (use "
                  "--mem=lambda)",
                  op.getLoc());
      ok = false;
      continue;
    }
    MemType memTy = op.getMem().getType();
    const unsigned a = op.getStrideLog2();
    const uint64_t cells = boxSetCells(n, a, memTy.getIndexWidth());
    if (cells > maxCells) {
      diag::error("vc.box-set-large",
                  "sea.box.set of " + std::to_string(cells) +
                      " cells: above the expansion limit of " +
                      std::to_string(maxCells) + " (use --mem=lambda)",
                  op.getLoc());
      ok = false;
      continue;
    }
    if (cells > kVCWarnExpandedCells)
      diag::warn("vc.box-set-expanded-large",
                 "sea.box.set of " + std::to_string(cells) +
                     " cells expanded into " + std::to_string(cells) +
                     " stores",
                 op.getLoc());
    OpBuilder b(op);
    Location loc = op.getLoc();
    Value mem = op.getMem();
    bool inplace = op.getInplace();
    auto i64 = b.getI64Type();
    Block &body = op.getBodyBlock();
    for (uint64_t t = 0; t < cells; ++t) {
      IRMapping map;
      map.map(op.getIndexArg(),
              ConstOp::create(b, loc, i64, IntegerAttr::get(i64, t)));
      for (Operation &bop : body.without_terminator())
        b.clone(bop, map);
      Value v = map.lookupOrDefault(op.getYielded());
      Value at = offsetIndex(b, loc, op.getAddr(), t << a);
      mem = StoreOp::create(b, loc, memTy, mem, at, v, inplace, IntegerAttr(),
                            op.getTracked());
      inplace = true; // a version only this chain uses
    }
    op.getResult().replaceAllUsesWith(mem);
    op.erase();
  }
  if (!ok)
    return signalPassFailure();
  WalkResult left = program.walk([&](BoxSetOp op) {
    (void)postconditionFailed("sea-expand-box-set", "a sea.box.set", op);
    return WalkResult::interrupt();
  });
  if (left.wasInterrupted())
    signalPassFailure();
  if (keyStepRefused(getOperation()))
    signalPassFailure();
}

} // namespace

std::unique_ptr<Pass> createExpandBoxSetPass() {
  return std::make_unique<ExpandBoxSetPass>();
}

std::unique_ptr<Pass> createExpandBoxSetPass(bool keep) {
  return std::make_unique<ExpandBoxSetPass>(keep);
}

} // namespace sea
