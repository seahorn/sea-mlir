// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- VerifyShadow.cpp - the shadow-memory refusals ------------*- C++ -*-===//
//
// docs/design/ShadowMemories.md, section 4. A verifier: the program is not
// changed. The refusals that keep the contract of a shadow memory (a
// memory whose chain starts at `sea.mem.const ... shadow`: no memory-safety
// condition on its accesses, read by the interpreter and the VC alike) are
// sea::verifyShadowMemories (include/sea/Dialect/Sea/ShadowMemory.h); the
// interpreter runs the same function before a run, so both refuse the same
// programs.
//
// Contract.
//   Accepts: any program (seaimp ops lowered: run after sea-lower-seaimp).
//   Produces: the program unchanged, or errors shadow.mixed-chain,
//     shadow.memmove-mixed, shadow.pointer-cell and a pass failure. Warns
//     vc.shadow-address-keyed (once) for a pointer-indexed shadow access
//     that is not a load or store at a sea.ptr.base: the VC keys it by its
//     address until pair keys exist (docs/design/ShadowMemories.md).
//
//===----------------------------------------------------------------------===//

#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Dialect/Sea/ShadowMemory.h"
#include "sea/Support/Diag.h"
#include "sea/Transforms/Passes.h"

#include "mlir/Pass/Pass.h"

using namespace mlir;

namespace sea {
namespace {
class VerifyShadowPass
    : public PassWrapper<VerifyShadowPass, OperationPass<ProgramOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(VerifyShadowPass)

  StringRef getArgument() const final { return "sea-verify-shadow"; }
  StringRef getDescription() const final {
    return "Refuse programs that break the shadow-memory contract "
           "(docs/design/ShadowMemories.md)";
  }
  void runOnOperation() override {
    ProgramOp program = getOperation();
    if (failed(verifyShadowMemories(program)))
      return signalPassFailure();
    // The VC keys a pointer-indexed shadow memory by addresses (after
    // placement), the interpreter by (object, offset): they agree when every
    // key stays in its object's address room, which a key at sea.ptr.base
    // does (sea-lower-tracking's form). Pair keys, which make them agree
    // everywhere, are stage 2 of docs/design/ShadowMemories.md.
    MemoryRoles roles(program.getOperation());
    if (!roles.anyShadow())
      return;
    program.walk([&](Operation *op) {
      if (!isa<LoadOp, StoreOp, MemSetOp, MemMoveOp, MemHavocOp, MemFillOp>(
              op) ||
          !roles.isShadow(op->getOperand(0)) ||
          !isa<PtrType>(op->getOperand(1).getType()))
        return WalkResult::advance();
      if (op->getOperand(1).getDefiningOp<PtrBaseOp>() &&
          (isa<LoadOp, StoreOp>(op)))
        return WalkResult::advance();
      diag::warn("vc.shadow-address-keyed",
                 "a pointer-indexed shadow access not at a sea.ptr.base: "
                 "the VC keys it by its address, the interpreter by "
                 "(object, offset); they differ if it leaves its object's "
                 "address room (a counterexample then does not replay on "
                 "the input program; docs/design/ShadowMemories.md)",
                 op->getLoc());
      return WalkResult::interrupt();
    });
  }
};
} // namespace

std::unique_ptr<Pass> createVerifyShadowPass() {
  return std::make_unique<VerifyShadowPass>();
}
} // namespace sea
