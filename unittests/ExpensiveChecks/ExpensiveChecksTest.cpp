// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- ExpensiveChecksTest.cpp - tests of the expensive checks ------------===//
//
// Plain-main driver (no gtest): prints `key: value` lines, exits non-zero if a
// check fails. Run by test/Support/expensive-checks.test.
//
// What is tested (include/sea/Support/ExpensiveChecks.h):
//  - irFingerprint is stable without a change and changes when an attribute
//    of an inner op changes;
//  - ErasedOps: with expensive checks, an op erased through an IRRewriter
//    with listener() is reported by wasErased, and so is an op nested in a
//    region of it; without them listener() is null.
//
//===----------------------------------------------------------------------===//

#include "sea/Support/ExpensiveChecks.h"
#include "sea/Dialect/Sea/SeaDialect.h"
#include "sea/Dialect/Sea/SeaOps.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/MLIRContext.h"
#include "mlir/Parser/Parser.h"
#include "llvm/Support/raw_ostream.h"

using namespace mlir;

static int failures = 0;

static void require(bool ok, const char *what) {
  llvm::outs() << "check: " << what << (ok ? " ok" : " FAIL") << "\n";
  if (!ok)
    ++failures;
}

static const char *kProgram = R"(
sea.program @p {
  %n = sea.const 2 : i64
  %all = sea.box.all (%i) = (0) to (%n) {
    %t = sea.const 1 : i1
    sea.yield %t
  }
  sea.halt
}
)";

int main() {
  MLIRContext ctx;
  ctx.loadDialect<sea::SeaDialect>();
  OwningOpRef<ModuleOp> module = parseSourceString<ModuleOp>(kProgram, &ctx);
  if (!module) {
    llvm::errs() << "FAIL: parse\n";
    return 1;
  }
  llvm::outs() << "expensive-checks: " << (sea::kExpensiveChecks ? "on" : "off")
               << "\n";

  // (a) the fingerprint
  llvm::hash_code before = sea::irFingerprint(*module);
  require(sea::irFingerprint(*module) == before, "fingerprint stable");
  sea::ConstOp inner;
  module->walk([&](sea::ConstOp c) { inner = c; }); // the last: nested
  Builder b(&ctx);
  inner->setAttr("test.tag", b.getUnitAttr());
  require(sea::irFingerprint(*module) != before,
          "fingerprint changes with an attribute");

  // (b) the erased ops
  sea::BoxAllOp box;
  module->walk([&](sea::BoxAllOp x) { box = x; });
  Operation *nested = nullptr;
  box.walk([&](sea::ConstOp c) { nested = c; });
  if (!box || !nested) {
    llvm::errs() << "FAIL: no box.all or nested op\n";
    return 1;
  }
  Operation *boxOp = box;
  sea::ErasedOps erased;
  if (sea::kExpensiveChecks) {
    IRRewriter rewriter(&ctx, erased.listener());
    rewriter.eraseOp(boxOp);
    require(erased.wasErased(boxOp), "erased op reported");
    require(erased.wasErased(nested), "op nested in an erased op reported");
  } else {
    require(erased.listener() == nullptr, "no listener");
  }
  llvm::outs() << "failures: " << failures << "\n";
  return failures != 0;
}
