// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- sea-ext-opt.cpp - a driver outside sea-mlir --------------*- C++ -*-===//
//
// The driver of the external test project (test/DevPackage): mlir-opt with
// the sea dialects, every sea pass, and one pass of its own,
// sea-ext-count-asserts (a remark with the number of sea.assert ops of
// each program; the program is unchanged).
//
//===----------------------------------------------------------------------===//

#include "mlir/IR/DialectRegistry.h"
#include "mlir/Pass/Pass.h"
#include "mlir/Tools/mlir-opt/MlirOptMain.h"
#include "mlir/Transforms/Passes.h"

#include "sea/Dialect/Sea/SeaDialect.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Dialect/SeaImp/SeaImpDialect.h"
#include "sea/Transforms/Passes.h"

namespace {
struct CountAssertsPass
    : mlir::PassWrapper<CountAssertsPass, mlir::OperationPass<sea::ProgramOp>> {
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(CountAssertsPass)
  llvm::StringRef getArgument() const final { return "sea-ext-count-asserts"; }
  llvm::StringRef getDescription() const final {
    return "remark: the number of sea.assert ops of each program";
  }
  void runOnOperation() override {
    unsigned n = 0;
    getOperation()->walk([&](sea::AssertOp) { ++n; });
    getOperation()->emitRemark() << "sea-ext: asserts=" << n;
    markAllAnalysesPreserved();
  }
};
} // namespace

int main(int argc, char **argv) {
  mlir::registerTransformsPasses();
  sea::registerPasses();
  mlir::PassRegistration<CountAssertsPass>();
  mlir::DialectRegistry registry;
  registry.insert<sea::SeaDialect, sea::imp::SeaImpDialect>();
  return mlir::asMainReturnCode(
      mlir::MlirOptMain(argc, argv, "sea-ext driver\n", registry));
}
