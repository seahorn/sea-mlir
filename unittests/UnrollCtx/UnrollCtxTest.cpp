// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- UnrollCtxTest.cpp - the context of a copy and nested sites ---------===//
//
// No op with a region admits a site op today (sea.box.all's verifier
// refuses a nondet in its body), so sea-unroll cannot reach a nested site
// through a program. This test builds one under an unregistered op with a
// region (a stand-in for a future loop op) and checks the rule of
// sea::extendSiteContexts: the context of the copy goes in front of the
// site's own, at any depth, outermost first (the interpreter's run context
// is the copy's, then the nested loop's iteration); a site without a
// context gets the copy's. Prints `failures: N`.
//
//===----------------------------------------------------------------------===//

#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Transforms/Unroll.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/MLIRContext.h"
#include "mlir/Parser/Parser.h"

#include "llvm/Support/raw_ostream.h"

using namespace mlir;

static unsigned failures = 0;

static void expect(bool ok, const char *what) {
  if (!ok) {
    llvm::errs() << "FAIL: " << what << "\n";
    ++failures;
  }
}

int main() {
  MLIRContext ctx;
  ctx.loadDialect<sea::SeaDialect>();
  ctx.allowUnregisteredDialects();
  const char *src = R"(
    sea.program @p {
      %a = sea.nondet "a" [1] : i32
      "t.loop"() ({
        %b = sea.nondet "b" [2] : i32
        %c = sea.nondet "c" [3] ctx [5] : i32
        "t.loop"() ({
          %d = sea.nondet "d" [4] ctx [6, 7] : i32
          %e = sea.nondet "e" [5] : i32
          "t.end"() : () -> ()
        }) : () -> ()
        "t.end"() : () -> ()
      }) : () -> ()
      sea.halt
    }
  )";
  OwningOpRef<ModuleOp> m = parseSourceString<ModuleOp>(src, &ctx);
  if (!m) {
    llvm::errs() << "FAIL: parse\n";
    return 1;
  }
  Builder b(&ctx);
  ArrayAttr prefix =
      b.getArrayAttr({b.getI64IntegerAttr(3), b.getI64IntegerAttr(0)});
  m->walk([&](Operation *op) {
    if (op->getName().getStringRef() == "t.loop" &&
        op->getParentOp()->getName().getStringRef() == "sea.program")
      sea::extendSiteContexts(op, prefix);
  });
  std::string got;
  m->walk([&](sea::NondetSiteOpInterface s) {
    got += std::to_string(*s.getSite()) + ":" +
           sea::ctxText(sea::ctxEntries(s.getCtxAttr())) + " ";
  });
  expect(got == "1:[] 2:[3,0] 3:[3,0,5] 4:[3,0,6,7] 5:[3,0] ",
         ("contexts: " + got).c_str());
  // an empty prefix changes nothing
  std::string before = got;
  m->walk([&](Operation *op) { sea::extendSiteContexts(op, ArrayAttr()); });
  got.clear();
  m->walk([&](sea::NondetSiteOpInterface s) {
    got += std::to_string(*s.getSite()) + ":" +
           sea::ctxText(sea::ctxEntries(s.getCtxAttr())) + " ";
  });
  expect(got == before, "a null prefix changed a context");
  llvm::outs() << "failures: " << failures << "\n";
  return failures != 0;
}
