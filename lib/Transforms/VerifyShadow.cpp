// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- VerifyShadow.cpp - the shadow-memory refusals ------------*- C++ -*-===//
//
// docs/design/ShadowMemories.md, section 4. A verifier, which also marks
// the accesses that rest on A-SHADOW-ROOM. The refusals that keep the contract
// of a shadow memory (a memory whose chain starts at `sea.mem.const ...
// shadow`: no memory-safety condition on its accesses, read by the interpreter
// and the VC alike) are sea::verifyShadowMemories
// (include/sea/Dialect/Sea/ShadowMemory.h); the interpreter runs the same
// function before a run, so both refuse the same programs.
//
// Contract.
//   Accepts: any program (seaimp ops lowered: run after sea-lower-seaimp).
//   Produces: errors shadow.mixed-chain, shadow.memmove-mixed,
//     shadow.pointer-cell and a pass failure; otherwise the program, its
//     ops unchanged, with the marks of A-SHADOW-ROOM: kShadowRoomAttr on
//     the root of each shadow class whose accesses rest on it, and
//     kShadowRoomCountAttr (their number) on the program
//     (shadowRoomAccesses, sea/Dialect/Sea/ShadowMemory.h).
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
    // The VC keys a pointer-indexed shadow memory by address (after
    // placement), the interpreter by (object, offset): until pair keys
    // exist, an answer rests on A-SHADOW-ROOM for the accesses
    // shadowRoomAccesses lists. Their roots are marked (the VC counts their
    // accesses as A-INB accesses under --seam), and their number goes on
    // the program (sea-vc: assume.a-shadow-room: accesses=<n>).
    MemoryRoles roles(program.getOperation());
    SmallVector<ShadowRoomAccess> room = shadowRoomAccesses(program, roles);
    if (room.empty())
      return;
    MLIRContext *ctx = &getContext();
    // every shadow root of the class (a join of chains has several; the VC
    // asks the one it finds)
    for (const ShadowRoomAccess &a : room)
      for (Value root : roles.shadowRootsOf(a.mem))
        if (Operation *def = root.getDefiningOp())
          def->setAttr(kShadowRoomAttr, UnitAttr::get(ctx));
    program->setAttr(kShadowRoomCountAttr,
                     IntegerAttr::get(IntegerType::get(ctx, 64), room.size()));
  }
};
} // namespace

std::unique_ptr<Pass> createVerifyShadowPass() {
  return std::make_unique<VerifyShadowPass>();
}
} // namespace sea
