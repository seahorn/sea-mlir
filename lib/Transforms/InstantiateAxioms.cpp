// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- InstantiateAxioms.cpp - unary triggers of axioms -------------------===//
//
// sea-instantiate-axioms (docs/design/UninterpretedFunctions.md, 9.4, 9.5):
// for every axiom with `trigger`, its trigger function f (sea::triggerOf:
// the one application in requires / when / ensures whose operands are
// the axiom's arguments in order), and every application of f in a block
// of a sea.program, a `sea.apply @A(args)` right after the application, at
// its location. One round: the applications the instances make (their
// when / ensures, copied by sea-lower-lemmas after this pass) are not
// instantiated again. The apply is the plain op a user writes: a trigger
// axiom's requires is the constant true (the verifier,
// lemma.trigger-requires), so sea-lower-lemmas asserts nothing for it and
// it lowers to the instance alone; no mark tells a triggered apply from a
// manual one, so none can be forged.
//
// Contract.
//   Accepts: a verified module, calls inlined (sea-vc runs sea-inline-calls
//     first when there is a trigger): a sea.call in a program whose callee
//     reaches an application of a trigger function is refused,
//     uf-instantiate.call (a call of a definition that replaced a sea.uf
//     declaration, sea.uf_overridden, counts as a macro call unless it is
//     a trigger function); a call of a trigger function with such a
//     definition (an application, kept by sea-vc's inlining) whose body
//     reaches an application of another one is refused too; an application of a
//     trigger function outside a program block (a sea.loop body, a box body) is
//     refused, uf-instantiate.region (sea.apply is allowed in program blocks
//     only).
//   Produces: the applies; nothing else changes. Checked:
//     sea-instantiate-axioms.postcondition (each inserted apply in its
//     application's block, after it).
//   Reports: AxiomInstanceCounts (per axiom, in module order); the pass prints
//     `uf.instances: lemma=<A> n=<n>` per trigger axiom on stderr.
//     Tripwires (untuned values): warning uf.instances-large above
//     maxInstances instances in all, uf.instance-size-large for an
//     instantiated axiom with more than maxSize ops in requires / when /
//     ensures (each instance copies them).
//
//===----------------------------------------------------------------------===//

#include "PassUtils.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Dialect/Sea/Uf.h"
#include "sea/Support/Diag.h"
#include "sea/Transforms/Lemmas.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/SymbolTable.h"
#include "llvm/ADT/StringMap.h"

using namespace mlir;

namespace sea {

FailureOr<AxiomInstanceCounts>
instantiateAxioms(ModuleOp module, const AxiomInstantiateOptions &options) {
  AxiomInstanceCounts counts;
  // the trigger axioms, by their trigger function
  llvm::StringMap<SmallVector<LemmaOp, 2>> byFn;
  for (LemmaOp l : module.getOps<LemmaOp>()) {
    if (!l.getTrigger())
      continue;
    std::optional<UfApplication> t = triggerOf(l);
    if (!t) // the verifier's
      return diag::error("sea-instantiate-axioms.postcondition",
                         "axiom @" + l.getSymName().str() +
                             " has trigger but no unary trigger",
                         l.getLoc()),
             failure();
    byFn[t->fn].push_back(l);
    counts.perAxiom.push_back({l.getSymName().str(), 0});
  }
  if (byFn.empty())
    return counts;
  auto countOf = [&](StringRef name) -> uint64_t & {
    for (auto &e : counts.perAxiom)
      if (e.first == name)
        return e.second;
    llvm_unreachable("an axiom not counted");
  };
  for (ProgramOp p : module.getOps<ProgramOp>()) {
    SmallVector<std::pair<Operation *, std::string>> apps;
    Operation *bad = nullptr;
    std::string badKind, badWhy;
    p.walk([&](Operation *op) {
      std::optional<UfApplication> app = ufApplication(op);
      // a call of a definition that replaced a sea.uf declaration is an
      // application only for a trigger function; otherwise it is a macro
      // call like any other
      if (app && ufOverriddenCallee(op) && !byFn.count(app->fn))
        app.reset();
      if (auto call = dyn_cast<CallOp>(op); call && !app) {
        auto f = SymbolTable::lookupNearestSymbolFrom<FuncOp>(
            op, call.getCalleeAttr());
        // every application in the macro and the macros it calls, not
        // only the first
        if (f)
          if (Operation *a = findUfApplication(f, [&](const UfApplication &u) {
                return byFn.count(u.fn);
              })) {
            bad = op;
            badKind = "uf-instantiate.call";
            badWhy = "a call of @" + f.getSymName().str() + ", which applies " +
                     ufApplication(a)->fn +
                     ", a trigger function: inline calls first "
                     "(sea-inline-calls; sea-vc does)";
            return WalkResult::interrupt();
          }
        return WalkResult::advance();
      }
      // a kept call of a trigger function with a linked body (sea-vc keeps
      // it for this pass): an application of another such function in the
      // body would get no instance once the body is inlined (one of a
      // sea.uf or math op is link.uf-axiom-mixed in sea-lower-lemmas: the
      // body is in the regions of the axiom over the kept function)
      if (FuncOp f = app ? ufOverriddenCallee(op) : FuncOp())
        if (Operation *a = findUfApplication(f, [&](const UfApplication &u) {
              return ufOverriddenCallee(u.op) && byFn.count(u.fn);
            })) {
          bad = op;
          badKind = "uf-instantiate.call";
          badWhy = "a call of @" + f.getSymName().str() +
                   ", whose body (linked by --link-override-uf) applies " +
                   ufApplication(a)->fn +
                   ", a trigger function: no instance is made inside a "
                   "linked body. Pass --uf-instantiate=none and write the "
                   "sea.apply instances by hand outside the body, or drop "
                   "the `trigger` of one of the two axioms";
          return WalkResult::interrupt();
        }
      std::optional<UfApplication> a = app;
      if (!a || !byFn.count(a->fn))
        return WalkResult::advance();
      if (!isa<ProgramOp>(op->getParentOp())) {
        bad = op;
        badKind = "uf-instantiate.region";
        const std::string parent =
            op->getParentOp()->getName().getStringRef().str();
        const std::string fn =
            std::string(StringRef(a->fn).starts_with("sea.fp.") ? "" : "@") +
            a->fn;
        badWhy =
            fn + " is applied in a '" + parent +
            "' body, where an axiom instance cannot be placed (instances go "
            "in a program block). " +
            (isa<LoopOp>(op->getParentOp())
                 ? "Lower the loop to a CFG loop first (sea-opt "
                   "--sea-inline-loops), or pass --uf-instantiate=none and "
                   "write the sea.apply instances by hand outside the loop"
                 : "Pass --uf-instantiate=none and write the sea.apply "
                   "instances by hand outside the body");
        return WalkResult::interrupt();
      }
      apps.emplace_back(op, a->fn);
      return WalkResult::advance();
    });
    if (bad) {
      (void)diag::error(badKind, badWhy, bad->getLoc());
      return failure();
    }
    for (auto &[op, fn] : apps) {
      OpBuilder b(op->getContext());
      b.setInsertionPointAfter(op);
      for (LemmaOp l : byFn[fn]) {
        auto apply = ApplyOp::create(b, op->getLoc(),
                                     FlatSymbolRefAttr::get(l.getSymNameAttr()),
                                     op->getOperands());
        if (apply->getBlock() != op->getBlock()) {
          (void)postconditionFailed("sea-instantiate-axioms",
                                    "an instance not after its application",
                                    apply);
          return failure();
        }
        b.setInsertionPointAfter(apply);
        ++countOf(l.getSymName());
        ++counts.total;
      }
    }
  }
  // the tripwires (untuned values)
  if (options.maxInstances && counts.total > options.maxInstances)
    diag::warn("uf.instances-large",
               "raise --uf-instances-warn (sea-opt max-instances) to silence "
               "this, or drop the `trigger` of an axiom that is not needed "
               "everywhere: " +
                   Twine(counts.total) +
                   " axiom instances from triggers, above " +
                   Twine(options.maxInstances) +
                   ", each copies its axiom's when / ensures into the "
                   "query");
  if (options.maxSize)
    for (LemmaOp l : module.getOps<LemmaOp>()) {
      if (!l.getTrigger())
        continue;
      uint64_t n = 0;
      for (Region *r : l.getFormulaRegions())
        n += r->front().getOperations().size() - 1;
      if (n > options.maxSize && countOf(l.getSymName()))
        diag::warn("uf.instance-size-large",
                   "axiom @" + l.getSymName().str() + " has " + Twine(n) +
                       " ops in requires / when / ensures, above " +
                       Twine(options.maxSize) +
                       " (--uf-instance-size-warn, sea-opt max-size), copied "
                       "at each of its " +
                       Twine(countOf(l.getSymName())) +
                       " instances; shorten the axiom, or raise the option",
                   l.getLoc());
    }
  return counts;
}

namespace {
class InstantiateAxiomsPass
    : public PassWrapper<InstantiateAxiomsPass, OperationPass<ModuleOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(InstantiateAxiomsPass)

  InstantiateAxiomsPass() = default;
  InstantiateAxiomsPass(const InstantiateAxiomsPass &other)
      : PassWrapper(other) {}

  StringRef getArgument() const final { return "sea-instantiate-axioms"; }
  StringRef getDescription() const final {
    return "a sea.apply of every axiom with a unary trigger after each "
           "application of its trigger function in a program "
           "(docs/design/UninterpretedFunctions.md, 9.4)";
  }
  void runOnOperation() override {
    AxiomInstantiateOptions o;
    o.maxInstances = maxInstances;
    o.maxSize = maxSize;
    FailureOr<AxiomInstanceCounts> n = instantiateAxioms(getOperation(), o);
    if (failed(n))
      return signalPassFailure();
    for (const auto &[l, k] : n->perAxiom)
      llvm::errs() << "uf.instances: lemma=" << l << " n=" << k
                   << " scope=module\n";
  }

  Option<uint64_t> maxInstances{
      *this, "max-instances",
      llvm::cl::desc("warn uf.instances-large above this many instances; "
                     "0: never (default 1000, untuned)"),
      llvm::cl::init(1000)};
  Option<uint64_t> maxSize{
      *this, "max-size",
      llvm::cl::desc("warn uf.instance-size-large for an instantiated axiom "
                     "with more ops in requires / when / ensures; 0: never "
                     "(default 64, untuned)"),
      llvm::cl::init(64)};
};
} // namespace

std::unique_ptr<Pass> createInstantiateAxiomsPass() {
  return std::make_unique<InstantiateAxiomsPass>();
}

} // namespace sea
