// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- VerifyShadow.cpp - the shadow-memory refusals ------------*- C++ -*-===//
//
// docs/design/ShadowMemories.md, section 4. A verifier: the program is not
// changed. The refusals that keep the contract
// of a shadow memory (a memory whose chain starts at `sea.mem.const ...
// shadow`: no memory-safety condition on its accesses, read by the interpreter
// and the VC alike) are sea::verifyShadowMemories
// (include/sea/Dialect/Sea/ShadowMemory.h); the interpreter runs the same
// function before a run, so both refuse the same programs.
//
// Contract.
//   Accepts: any program (seaimp ops lowered: run after sea-lower-seaimp).
//   Produces: the program unchanged, or errors shadow.mixed-chain,
//     shadow.memmove-mixed, shadow.pointer-cell, shadow.key-base and a pass
//     failure.
//
//===----------------------------------------------------------------------===//

#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Dialect/Sea/ShadowMemory.h"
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
    if (failed(verifyShadowMemories(getOperation())))
      signalPassFailure();
  }
};
} // namespace

std::unique_ptr<Pass> createVerifyShadowPass() {
  return std::make_unique<VerifyShadowPass>();
}
} // namespace sea
