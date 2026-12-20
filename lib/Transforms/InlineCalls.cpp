// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- InlineCalls.cpp - sea.call -> the callee's body --------------------===//
//
// sea-inline-calls (docs/design/PureFunctions.md, section 3, (I)): every
// sea.call in a sea.program (in a block, a sea.loop body or summary, a
// sea.box.all or sea.box.set body) is replaced by a copy of the callee's
// body right before it, the callee's arguments mapped to the operands, and
// its results by the copies of the returned values. A call in a copy (a
// macro that calls another) is inlined in turn; it ends because the
// sea.call verifier refuses recursion. Every copied op gets the location
// callsite(<its location in the callee> at <the call's location>), so
// reports name the macro's position with `inlined-at=` the call
// (Interpreter.h, positionsOf). The sea.func ops stay in the module,
// unused: tools select programs.
//
// Meaning. A macro body is one block of total integer sea ops without
// effects (the sea.func verifier), and a call means that body on the
// operands (the interpreter's execCall): the copy computes the same values
// at the call's position. The copy has no sites, so names, contexts and
// replay keys do not change.
//
// A call of a `sea.uf` declaration (an uninterpreted function,
// docs/design/UninterpretedFunctions.md, section 7) stays where it is, in
// the program or in a copy: the VC encodes it as an application.
//
// Contract.
//   Accepts: any verified module.
//   Produces: no sea.call in a sea.program but calls of sea.uf
//     declarations (and the calls of the callees `keep` accepts, not
//     inlined: sea-vc keeps the calls of a definition marked
//     sea.uf_overridden that is a trigger function, for the instantiation
//     of triggers before sea-lower-lemmas). Checked
//     (sea-inline-calls.postcondition). sea.func
//     bodies keep their calls.
//   Errors: call.undefined, a call anywhere in the module (any program or
//     macro) of a sea.func declaration without sea.uf that no side file
//     defined
//     (docs/design/PureFunctions.md, "Declarations"); checked once before
//     anything is inlined, as sea-run and the interpreter check the
//     module before a run (interp.call-undefined).
//   Reports: the log event lower.inline-calls (calls=<n>).
//
//===----------------------------------------------------------------------===//

#include "sea/Transforms/InlineCalls.h"
#include "PassUtils.h"
#include "sea/Dialect/SeaImp/SeaImpOps.h"
#include "sea/Interp/ParseInput.h"
#include "sea/Support/Diag.h"
#include "sea/Support/Log.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/IR/SymbolTable.h"

using namespace mlir;

namespace sea {

static log::Tag logInlineCalls("lower.inline-calls", 2,
                               "sea-inline-calls: sea.call ops inlined");

Operation *findCallOp(ProgramOp program) {
  Operation *found = nullptr;
  program.walk([&](CallOp c) {
    if (ufCallee(c))
      return WalkResult::advance();
    found = c;
    return WalkResult::interrupt();
  });
  return found;
}

FailureOr<uint64_t> inlineCalls(ModuleOp module,
                                llvm::function_ref<bool(FuncOp)> keep) {
  if (failed(checkUndefinedCalls(module, "call.undefined")))
    return failure();
  SymbolTable symbols(module);
  SmallVector<CallOp> work;
  for (ProgramOp p : module.getOps<ProgramOp>())
    p.walk([&](CallOp c) { work.push_back(c); });
  uint64_t n = 0;
  while (!work.empty()) {
    CallOp call = work.pop_back_val();
    auto fn = symbols.lookup<FuncOp>(call.getCallee());
    if (!fn) // the sea.call verifier's
      return (void)postconditionFailed("sea-inline-calls",
                                       "a call names no sea.func", call),
             failure();
    if (isUfDecl(fn)) // an uninterpreted function: the call stays
      continue;
    // a callee the caller keeps (sea-vc: a linked body of a sea.uf that is
    // a trigger function, inlined after sea-lower-lemmas)
    if (keep && keep(fn))
      continue;
    Block &body = fn.getBody().front();
    IRMapping map;
    map.map(body.getArguments(), call.getOperands());
    OpBuilder b(call);
    Location at = call.getLoc();
    for (Operation &op : body.without_terminator()) {
      Operation *copy = b.clone(op, map);
      copy->setLoc(CallSiteLoc::get(op.getLoc(), at));
      if (auto inner = dyn_cast<CallOp>(copy))
        work.push_back(inner);
    }
    auto ret = cast<ReturnOp>(body.getTerminator());
    for (auto [r, v] : llvm::zip_equal(call.getResults(), ret.getValues()))
      r.replaceAllUsesWith(map.lookupOrDefault(v));
    call.erase();
    ++n;
  }
  for (ProgramOp p : module.getOps<ProgramOp>()) {
    Operation *left = nullptr;
    p.walk([&](CallOp c) {
      if (ufCallee(c))
        return WalkResult::advance();
      if (auto fn = SymbolTable::lookupNearestSymbolFrom<FuncOp>(
              c, c.getCalleeAttr());
          keep && fn && keep(fn))
        return WalkResult::advance();
      left = c;
      return WalkResult::interrupt();
    });
    if (left)
      return (void)postconditionFailed("sea-inline-calls", "a sea.call is left",
                                       left),
             failure();
  }
  return n;
}

static Operation *findProcCall(ProgramOp program) {
  Operation *found = nullptr;
  program.walk([&](imp::CallOp c) {
    found = c;
    return WalkResult::interrupt();
  });
  return found;
}

namespace {
class InlineCallsPass
    : public PassWrapper<InlineCallsPass, OperationPass<ModuleOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(InlineCallsPass)

  StringRef getArgument() const final { return "sea-inline-calls"; }
  StringRef getDescription() const final {
    return "sea.call -> a copy of the macro's body "
           "(docs/design/PureFunctions.md)";
  }
  void runOnOperation() override {
    FailureOr<uint64_t> n = inlineCalls(getOperation());
    if (failed(n))
      return signalPassFailure();
    if (*n)
      SEA_LOG(logInlineCalls, log::Flow).kv("calls", *n);
  }
};
/// In the VC lowering: no pass of it takes a sea.call or a seaimp.call.
class RefuseCallsPass
    : public PassWrapper<RefuseCallsPass, OperationPass<ProgramOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(RefuseCallsPass)

  StringRef getArgument() const final { return "sea-refuse-calls"; }
  StringRef getDescription() const final {
    return "Refuse a sea.call (lower.call-op) or a seaimp.call "
           "(lower.proc-call): the VC lowering takes programs with their "
           "calls inlined";
  }
  void runOnOperation() override {
    // a procedure call: elaboration inlines it (sea-inline-procs), right
    // after parsing in sea-vc and sea-run; a missed one is named here, not
    // left to sea-lower-seaimp's postcondition
    if (auto call = findProcCall(getOperation())) {
      diag::error("lower.proc-call",
                  "seaimp.call of a procedure in the VC lowering: inline it "
                  "first (sea-inline-procs; sea-vc and sea-run do; "
                  "docs/design/Procedures.md)",
                  call->getLoc());
      return signalPassFailure();
    }
    if (Operation *call = findCallOp(getOperation())) {
      diag::error("lower.call-op",
                  "sea.call of a macro in the VC lowering: inline it first "
                  "(sea-inline-calls; sea-vc does; "
                  "docs/design/PureFunctions.md)",
                  call->getLoc());
      signalPassFailure();
    }
  }
};
} // namespace

std::unique_ptr<Pass> createInlineCallsPass() {
  return std::make_unique<InlineCallsPass>();
}

std::unique_ptr<Pass> createRefuseCallsPass() {
  return std::make_unique<RefuseCallsPass>();
}

} // namespace sea
