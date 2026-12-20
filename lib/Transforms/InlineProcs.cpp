// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- InlineProcs.cpp - seaimp.call -> the procedure's body --------------===//
//
// sea-inline-procs (docs/design/Procedures.md, section 3): the elaboration
// of procedures. Procedures exist only in seaimp; every seaimp.call in a
// sea.program becomes a copy of the callee's body, and the seaimp.proc ops
// are then dropped, so nothing downstream (the VC lowering, the VC,
// sea-run's interpreter, replay) sees a procedure.
//
// Steps.
//   1. Refuse a sea.func_addr that names a procedure (proc.func-addr: the
//      sea dialect cannot name a seaimp op), anywhere in the module.
//   2. Lower each procedure on its own (sea::lowerSeaImp, the steps of
//      sea-lower-seaimp): its variables become SSA values, a read of an
//      unset variable the variable's initial value at the procedure's
//      entry. A copy therefore carries no variable, and each call makes
//      its own initial values (one per iteration of a caller's loop, which
//      unrolling gives contexts).
//   3. Per program, the calls in block order (the program's blocks in
//      region order, the ops of a block in order; the verifier admits a
//      call only directly in a program block). For each call:
//      - its block is split after the call; the continuation block (right
//        after it) takes the call's results as block arguments;
//      - the callee's blocks are copied right before the continuation, in
//        the callee's order, the entry block's arguments mapped to the
//        call's operands; the copied entry block is then merged into the
//        call's block (it has no predecessor: the entry block of a region
//        has none);
//      - each seaimp.return becomes a sea.br to the continuation with its
//        operands (none: the continuation has no predecessor);
//      - every copied op and block argument gets the location
//        callsite(<its location in the callee> at <the call's location>),
//        as sea-inline-calls does for macros, so reports print
//        `assert-at: <callee position> inlined-at=<call>`;
//      - every copied site op (NondetSiteOpInterface with a site) gets a
//        fresh program site, numbered from one past the program's largest
//        site (as sea-lower-lemmas numbers its selectors), in call order,
//        and within a copy in the callee's pre-order (blocks in order, ops
//        in order). The numbering is a function of the module, so sea-vc
//        and sea-run number alike (a procedure's sites have no context:
//        the verifier's proc.site-context).
//   4. Erase the procedures.
//
// Meaning. The callee's body is a CFG whose only exits are seaimp.return;
// a call means running that body on the operands at the call's point and
// continuing with the returned values. The copy is that execution in the
// caller's CFG: the same ops in the same order on the same values, its
// inputs read from fresh sites. Leaf procedures only (no seaimp.call in a
// procedure, the verifier's proc.nested-call), so one round inlines all.
//
// Contract.
//   Accepts: any verified module (the seaimp.proc verifier refuses what
//     the first version does not take: docs/design/Procedures.md,
//     section 2).
//   Produces: no seaimp.call and no seaimp.proc in the module (checked:
//     sea-inline-procs.postcondition). A module without procedures and
//     calls is unchanged.
//   Errors: proc.func-addr; sea-lower-seaimp.postcondition from the
//     lowering of a procedure (a bug).
//   Reports: the log event lower.inline-procs (calls=<n> procs=<p>).
//
//===----------------------------------------------------------------------===//

#include "sea/Transforms/InlineProcs.h"
#include "PassUtils.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Dialect/SeaImp/SeaImpOps.h"
#include "sea/Support/Diag.h"
#include "sea/Support/Log.h"
#include "sea/Transforms/Passes.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/IR/SymbolTable.h"

using namespace mlir;

namespace sea {

static log::Tag logInlineProcs("lower.inline-procs", 2,
                               "sea-inline-procs: seaimp.call ops inlined");

namespace {
/// One lowered procedure: its site ops in pre-order (the copy numbering).
struct Callee {
  imp::ProcOp proc;
  SmallVector<Operation *> sites;
};
} // namespace

/// Inlines `call` (see the file comment, step 3); `nextSite` is the next
/// fresh program site.
static void inlineCall(imp::CallOp call, Callee &callee, uint64_t &nextSite) {
  Block *head = call->getBlock();
  Region *region = head->getParent();
  Location at = call.getLoc();
  Block *cont = head->splitBlock(std::next(call->getIterator()));
  for (Value r : call.getResults())
    r.replaceAllUsesWith(cont->addArgument(r.getType(), at));

  Region &body = callee.proc.getBody();
  Block &entry = body.front();
  IRMapping map;
  map.map(entry.getArguments(), call.getOperands());
  body.cloneInto(region, Region::iterator(cont), map);
  Block *copyEntry = map.lookup(&entry);

  auto located = [&](Location l) { return CallSiteLoc::get(l, at); };
  SmallVector<imp::ReturnOp> returns;
  for (Block *b = copyEntry; b != cont; b = b->getNextNode()) {
    for (BlockArgument a : b->getArguments())
      a.setLoc(located(a.getLoc()));
    b->walk([&](Operation *op) {
      op->setLoc(located(op->getLoc()));
      for (Region &r : op->getRegions())
        for (Block &nb : r)
          for (BlockArgument a : nb.getArguments())
            a.setLoc(located(a.getLoc()));
      if (auto ret = dyn_cast<imp::ReturnOp>(op))
        returns.push_back(ret);
    });
  }
  Builder builder(call->getContext());
  for (Operation *s : callee.sites) {
    Operation *copy = map.lookup(s);
    copy->setAttr("site", builder.getI64IntegerAttr(nextSite++));
  }
  for (imp::ReturnOp ret : returns) {
    OpBuilder b(ret);
    BrOp::create(b, ret.getLoc(), ret.getValues(), cont);
    ret.erase();
  }
  call.erase();
  head->getOperations().splice(head->end(), copyEntry->getOperations());
  copyEntry->erase();
}

FailureOr<uint64_t> inlineProcs(ModuleOp module) {
  SmallVector<imp::ProcOp> procs(module.getOps<imp::ProcOp>());
  bool anyCall = false;
  module.walk([&](imp::CallOp) {
    anyCall = true;
    return WalkResult::interrupt();
  });
  if (procs.empty() && !anyCall)
    return 0;

  SymbolTable symbols(module);
  // 1. a procedure has no address
  WalkResult addr = module.walk([&](FuncAddrOp f) {
    if (!symbols.lookup<imp::ProcOp>(f.getName()))
      return WalkResult::advance();
    diag::error("proc.func-addr",
                "sea.func_addr of @" + f.getName().str() +
                    ", a seaimp.proc: a procedure is inlined at its calls "
                    "and has no address (docs/design/Procedures.md)",
                f.getLoc());
    return WalkResult::interrupt();
  });
  if (addr.wasInterrupted())
    return failure();

  // 2. each procedure lowered on its own
  llvm::DenseMap<StringAttr, Callee> callees;
  for (imp::ProcOp p : procs) {
    if (failed(lowerSeaImp(p)))
      return failure();
    Callee c{p, {}};
    p.getBody().walk<WalkOrder::PreOrder>([&](NondetSiteOpInterface s) {
      if (s.getSite())
        c.sites.push_back(s);
    });
    callees[p.getSymNameAttr()] = std::move(c);
  }

  // 3. the calls of each program, in block order
  uint64_t n = 0;
  for (ProgramOp program : module.getOps<ProgramOp>()) {
    SmallVector<imp::CallOp> calls;
    for (Block &b : program.getBody())
      for (Operation &op : b)
        if (auto c = dyn_cast<imp::CallOp>(op))
          calls.push_back(c);
    if (calls.empty())
      continue;
    uint64_t nextSite = 0;
    program.walk([&](NondetSiteOpInterface s) {
      if (std::optional<uint64_t> v = s.getSite())
        nextSite = std::max(nextSite, *v + 1);
    });
    for (imp::CallOp call : calls) {
      auto it = callees.find(call.getCalleeAttr().getAttr());
      if (it == callees.end()) // the seaimp.call verifier's
        return (void)postconditionFailed("sea-inline-procs",
                                         "a call names no seaimp.proc", call),
               failure();
      inlineCall(call, it->second, nextSite);
      ++n;
    }
  }

  // postcondition: no call left (a call outside a program block is the
  // verifier's proc.call-place / proc.nested-call)
  Operation *left = nullptr;
  module.walk([&](imp::CallOp c) {
    left = c;
    return WalkResult::interrupt();
  });
  if (left)
    return (void)postconditionFailed("sea-inline-procs",
                                     "a seaimp.call is left", left),
           failure();
  // 4. the procedures are dropped: a module with one would still count as
  // seaimp input
  for (imp::ProcOp p : procs)
    p.erase();
  SEA_LOG(logInlineProcs, log::Flow).kv("calls", n).kv("procs", procs.size());
  return n;
}

namespace {
class InlineProcsPass
    : public PassWrapper<InlineProcsPass, OperationPass<ModuleOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(InlineProcsPass)

  StringRef getArgument() const final { return "sea-inline-procs"; }
  StringRef getDescription() const final {
    return "seaimp.call -> a copy of the procedure's lowered body, "
           "procedures dropped (docs/design/Procedures.md)";
  }
  void getDependentDialects(DialectRegistry &registry) const override {
    registry.insert<SeaDialect, imp::SeaImpDialect>();
  }
  void runOnOperation() override {
    if (failed(inlineProcs(getOperation())))
      signalPassFailure();
  }
};
} // namespace

std::unique_ptr<Pass> createInlineProcsPass() {
  return std::make_unique<InlineProcsPass>();
}

} // namespace sea
