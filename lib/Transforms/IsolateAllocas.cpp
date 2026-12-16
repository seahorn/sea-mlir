// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- IsolateAllocas.cpp - private stack objects -> own memories ---------===//
//
// sea-isolate-allocas (docs/design/PromoteAllocas.md, section 6): the
// memory-level counterpart of SROA, on a program in CFG form, through
// seaimp. No alias analysis: the escape check of sea-promote-allocas
// (PrivateObjects::check) without its slot conditions.
//
// The check. An object O, a `sea.alloca` of constant size in the program's
// region, is private when every use of its pointer, through `sea.ptr.add`
// / `sea.ptr.index`, is the address operand of a top-level `sea.load` or
// `sea.store` of an integer, all on one data memory whose Mem-SSA chain is
// linear and starts at one root in the entry block (a `sea.mem.nondet`, or
// a `sea.mem.const` of a constant), and the program has no
// `sea.ptr.from_int`. Offsets are constants, or with `symbolic-offsets`
// any value; a constant access outside O stays (out-of-bounds). The
// accesses may overlap at any widths. Kept objects: the reasons of
// sea-promote-allocas but `irreducible`, `width` and `layout` (which
// protect the accesses that promotion drops; isolation drops none), warned
// as in promotion: the first reason that is not an array reason
// (isArrayKeepReason) as `isolate.kept-<reason>`, else symbolic-offset as
// a warning (the option isolates), else the log event isolate.kept-array.
//
// The rewrite, per private object with accesses: a region variable
// `seaimp.var "<object>.mem" [site] : !seaimp.var<M>` of the memory's type
// M at the start of the entry block (a nondet root), or `seaimp.var
// "<object>.mem" init %c` (a constant root, the same cell constant); each
// load -> `seaimp.load` of the variable, each store -> `seaimp.store` with
// its memory result replaced by its memory operand (the update leaves M's
// chain). The alloca stays (placement does not change). sea-lower-seaimp
// then makes the variable a memory chain of its own: its root at the
// entry, block arguments at the joins.
//
// Contract.
//   Accepts: any verified sea.program (meant: CFG form, before
//     sea-lift-loops). Objects that fail the check stay as they are.
//   Produces: no sea.load / sea.store through an isolated object; the
//     program verifies (checked: sea-isolate-allocas.postcondition). The
//     result holds seaimp ops when an object was isolated.
//   Reports: the warnings above (and isolate.weak-print-mem once when a
//     program with an isolated object has a weak sea.print.mem: it shows
//     the old memory, which no longer holds the object's stores); on
//     stderr, per program, `isolate: program=<p> objects=<n> isolated=<i>
//     kept=<k> memories=<m> symbolic=<s>` and per reason
//     `isolate.kept: program=<p> reason=<r> count=<c>`.
//
//===----------------------------------------------------------------------===//

#include "sea/Transforms/IsolateAllocas.h"
#include "PassUtils.h"
#include "sea/Dialect/SeaImp/SeaImpOps.h"
#include "sea/Support/Diag.h"
#include "sea/Support/Log.h"
#include "sea/Transforms/Passes.h"
#include "sea/Transforms/PromoteAllocas.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/Verifier.h"
#include "llvm/Support/raw_ostream.h"

using namespace mlir;

namespace sea {

static constexpr StringLiteral kPass = "sea-isolate-allocas";

static log::Tag logKept("isolate.kept-array", 2,
                        "an object kept in its memory for an array use");

static std::string objectName(AllocaOp a) {
  if (std::optional<StringRef> l = a.getLabel())
    return l->str();
  return "alloca." + std::to_string(a.getSite());
}

FailureOr<IsolateCounts>
isolateAllocas(ProgramOp program, const IsolateOptions &opts, bool report) {
  if (failed(refuseFloatValues(program, "isolate", "sea-isolate-allocas")))
    return failure();
  IsolateCounts counts;
  SmallVector<AllocaOp> allocas;
  program.walk([&](AllocaOp a) { allocas.push_back(a); });
  SmallVector<std::pair<AllocaOp, PrivateObject>> isolate;
  {
    PrivateObjects check(program);
    PrivateCheckOptions co;
    co.slots = false;
    co.symbolicOffsets = opts.symbolicOffsets;
    for (AllocaOp a : allocas) {
      PrivateObject r = check.check(a, co);
      ++counts.objects;
      counts.verdict[a.getSite()] = r.reason;
      if (!r) {
        ++counts.kept;
        ++counts.keptBy[r.reason];
        Location at = (r.at ? r.at : a.getOperation())->getLoc();
        // a reason that is no array reason warns, also behind a counted
        // array reason; symbolic-offset is the option's choice, which the
        // hint names
        if (!r.surprise.empty())
          diag::warn(
              "isolate.kept-" + r.surprise,
              Twine(kPass) + ": " + objectName(a) +
                  " stays in its memory: " + r.surpriseDetail +
                  (r.surprise == r.reason ? ""
                                          : " (counted as " + r.reason + ")"),
              (r.surpriseAt ? r.surpriseAt : a.getOperation())->getLoc());
        else if (r.reason == "symbolic-offset")
          diag::warn("isolate.kept-" + r.reason,
                     Twine(kPass) + ": " + objectName(a) +
                         " stays in its memory: " + r.detail +
                         " (sea-isolate-allocas{symbolic-offsets=true} "
                         "isolates it)",
                     at);
        else
          SEA_LOG(logKept, log::Object)
              .msg("kept")
              .kv("object", objectName(a))
              .kv("reason", r.reason)
              .kv("detail", r.detail)
              .at(at);
        continue;
      }
      ++counts.isolated;
      counts.symbolic += r.symbolic;
      isolate.push_back({a, std::move(r)});
    }
  }

  // a weak print.mem names a memory: after the isolation it shows the
  // object's cells as the old memory holds them (no longer written)
  if (!isolate.empty()) {
    Operation *weak = nullptr;
    program.walk([&](PrintMemOp pm) {
      if (!weak && !pm.isStrong())
        weak = pm;
    });
    if (weak)
      diag::warn("isolate.weak-print-mem",
                 Twine(kPass) +
                     ": a weak sea.print.mem in a program with isolated "
                     "objects shows their cells without their stores",
                 weak->getLoc());
  }

  // fresh sites: above every site of the program
  uint64_t nextSite = 0;
  program.walk([&](NondetSiteOpInterface op) {
    if (std::optional<uint64_t> s = op.getSite())
      nextSite = std::max(nextSite, *s + 1);
  });

  MLIRContext *ctx = program.getContext();
  Block &entry = program.getBody().front();
  OpBuilder entryB(&entry, entry.begin());
  for (auto &[alloca, obj] : isolate) {
    IsolatedObject io;
    io.allocaSite = alloca.getSite();
    io.symbolic = obj.symbolic;
    if (obj.accesses.empty()) {
      counts.isolatedObjects.push_back(io);
      continue;
    }
    ++counts.memories;
    Value first = isa<LoadOp>(obj.accesses.front())
                      ? cast<LoadOp>(obj.accesses.front()).getMem()
                      : cast<StoreOp>(obj.accesses.front()).getMem();
    auto memType = cast<MemType>(first.getType());
    auto varType = imp::VarType::get(ctx, memType);
    StringAttr name = entryB.getStringAttr(objectName(alloca) + ".mem");
    Value var;
    if (auto mn = dyn_cast<MemNondetOp>(obj.root)) {
      io.rootSite = mn.getSite();
      io.varSite = nextSite++;
      var = imp::VarOp::create(entryB, alloca.getLoc(), varType, name,
                               entryB.getI64IntegerAttr(int64_t(*io.varSite)),
                               /*init=*/Value(), /*shadow=*/UnitAttr());
    } else {
      // the root's cell constant (the check made it one; no shadow root)
      auto mc = cast<MemConstOp>(obj.root);
      APInt cell = *foldConstant(mc.getValue());
      Type ct = mc.getValue().getType();
      Value c = ConstOp::create(entryB, alloca.getLoc(), ct,
                                IntegerAttr::get(ct, cell));
      var = imp::VarOp::create(entryB, alloca.getLoc(), varType, name,
                               IntegerAttr(), c, /*shadow=*/UnitAttr());
    }
    for (Operation *op : obj.accesses) {
      OpBuilder b(op);
      if (auto ld = dyn_cast<LoadOp>(op)) {
        Value v = imp::LoadOp::create(b, ld.getLoc(), ld.getType(), var,
                                      ld.getAddr(), ld.getAlignAttr())
                      .getResult();
        ld.getResult().replaceAllUsesWith(v);
      } else {
        auto st = cast<StoreOp>(op);
        // the check refused tracked stores
        imp::StoreOp::create(b, st.getLoc(), var, st.getAddr(), st.getValue(),
                             st.getAlignAttr(), /*tracked=*/UnitAttr());
        st.getResult().replaceAllUsesWith(st.getMem());
      }
      op->erase();
    }
    counts.isolatedObjects.push_back(io);
  }

  // postcondition: no sea.load / sea.store through an isolated object;
  // the program verifies
  for (auto &[alloca, obj] : isolate) {
    SmallVector<Value> work{alloca.getResult()};
    while (!work.empty()) {
      Value p = work.pop_back_val();
      for (Operation *user : p.getUsers()) {
        if (isa<LoadOp, StoreOp>(user))
          return postconditionFailed(
              kPass, "an access of an isolated object on the old memory", user);
        if (isa<PtrAddOp, PtrIndexOp>(user))
          work.push_back(user->getResult(0));
      }
    }
  }
  if (!isolate.empty() && failed(verify(program)))
    return postconditionFailed(kPass, "the program does not verify", program);

  if (report) {
    // one write per program (programs may run in parallel)
    std::string text;
    llvm::raw_string_ostream os(text);
    os << "isolate: program=" << program.getSymName()
       << " objects=" << counts.objects << " isolated=" << counts.isolated
       << " kept=" << counts.kept << " memories=" << counts.memories
       << " symbolic=" << counts.symbolic << "\n";
    for (const auto &[r, c] : counts.keptBy)
      os << "isolate.kept: program=" << program.getSymName() << " reason=" << r
         << " count=" << c << "\n";
    llvm::errs() << text;
  }
  return counts;
}

namespace {

class IsolateAllocasPass
    : public PassWrapper<IsolateAllocasPass, OperationPass<ProgramOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(IsolateAllocasPass)

  IsolateAllocasPass() = default;
  IsolateAllocasPass(const IsolateAllocasPass &other) : PassWrapper(other) {}

  StringRef getArgument() const final { return "sea-isolate-allocas"; }
  StringRef getDescription() const final {
    return "Move private sea.alloca objects (a syntactic escape check, no "
           "alias analysis) into memories of their own, seaimp region "
           "variables; run sea-lower-seaimp next "
           "(docs/design/PromoteAllocas.md)";
  }
  void getDependentDialects(DialectRegistry &registry) const override {
    registry.insert<SeaDialect, imp::SeaImpDialect>();
  }
  void runOnOperation() override {
    IsolateOptions o;
    o.symbolicOffsets = symbolicOffsets;
    if (failed(isolateAllocas(getOperation(), o, /*report=*/true)))
      signalPassFailure();
  }

  Option<bool> symbolicOffsets{
      *this, "symbolic-offsets",
      llvm::cl::desc("Also isolate objects accessed at offsets that are not "
                     "constants (docs/design/PromoteAllocas.md, 6.3)"),
      llvm::cl::init(false)};
};

} // namespace

std::unique_ptr<Pass> createIsolateAllocasPass() {
  return std::make_unique<IsolateAllocasPass>();
}

} // namespace sea
