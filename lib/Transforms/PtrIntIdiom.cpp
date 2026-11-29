// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- PtrIntIdiom.cpp - pointer selects written through integers -*- C++ -*-//
//
// sea-ptr-int-idiom: a choice between a pointer and null written through
// integers (ptrtoint, an integer select or mask, inttoptr) becomes a select
// of pointers. Two forms, the only ones the benchmark corpora have:
//
//   select form (a branchless pointer select):
//     %a = sea.ptr.to_int %p ; %s = sea.select %c, 0, %a   (or %c, %a, 0)
//     %q = sea.ptr.from_int %s
//   -> %q = sea.select %c, null, %p                         (or %c, %p, null)
//
//   mask form (a speculation barrier):
//     %m = sea.sext %b : i1 to iW ; %a = sea.ptr.to_int %p
//     %x = sea.and %m, %a                                   (either order)
//     %q = sea.ptr.from_int %x
//   -> %q = sea.select %b, %p, null
//
// The 0 arm is any value the folders evaluate to 0 (foldConstant). The mask
// must be a sext of an i1, so it is 0 or all ones by its shape; no other
// mask is accepted. Every other sea.ptr.from_int stays, unchanged.
//
// What this changes (not a no-op). Every address stays: placement puts the
// null object at address 0, so after placement `select c, null, p` has the
// address `c ? 0 : addr(p)`, the address the integers computed. What
// changes is the result's object. Before the pass `%q` comes from an
// integer and has no object: sea-lower-fat-pointers gives it offset 0 and
// size 0 (every bounds check through it fails), the VC encodes it as
// PTR_FROM_INT (no view, address pointer mode), and the abstract
// interpreter stops at it (ptr.from_int of a non-zero value). After the
// pass `%q` is `%p`, with `%p`'s object, offset and size, or null. That is
// the named assumption `ptrint-provenance`: the integer round trip keeps the
// pointer's object. Bounds checks through `%q` are then checks against
// `%p`'s object. No check discharges the assumption (docs/design/PtrSort.md,
// "Removing the ptr-int idiom").
//
// Contract.
//   Accepts: any sea.program; reads only sea.ptr.from_int over the forms
//     above (abstract pointers: before sea-lower-fat-pointers and
//     placement, which turn sea.ptr ops into addresses).
//   Produces: each matched sea.ptr.from_int replaced by a sea.select of
//     pointers (a sea.ptr.null arm) at its place, with its location; the
//     ops of the idiom that become dead are erased (nothing else). The
//     counters on the program, kPtrIntIdiomStatsAttr: select, mask (forms
//     rewritten), from-int-left (sea.ptr.from_int ops left). sea-vc
//     --ptr-int-idiom reports the rewrites as `assume.ptrint-provenance:
//     select=<n> mask=<n>`; the ops left are its `vc.int-to-ptr` line.
//   Postcondition: no sea.ptr.from_int left that matches a form.
//
//===----------------------------------------------------------------------===//

#include "PassUtils.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Support/ExpensiveChecks.h"
#include "sea/Transforms/Passes.h"

#include "mlir/IR/Builders.h"
#include "mlir/Pass/Pass.h"
#include "mlir/Transforms/RegionUtils.h"

using namespace mlir;

namespace sea {
namespace {

enum class Form { Select, Mask };

/// The match of one form: %q = (cond ? (pIsTrue ? p : null)
///                                   : (pIsTrue ? null : p)).
struct Match {
  Form form;
  Value cond;
  Value ptr;
  bool ptrIsTrue;
};

static bool isZero(Value v) {
  std::optional<APInt> c = foldConstant(v);
  return c && c->isZero();
}

/// The pointer of `%a = sea.ptr.to_int %p` when %p has the type `t`.
static Value toIntOf(Value a, Type t) {
  auto ti = a.getDefiningOp<PtrToIntOp>();
  if (!ti || ti.getPtr().getType() != t)
    return {};
  return ti.getPtr();
}

/// The i1 of `sea.sext %b : i1 to iW`.
static Value sextOfI1(Value m) {
  auto s = m.getDefiningOp<SExtOp>();
  if (!s)
    return {};
  auto it = dyn_cast<IntegerType>(s.getInput().getType());
  if (!it || it.getWidth() != 1)
    return {};
  return s.getInput();
}

static std::optional<Match> matchIdiom(PtrFromIntOp fi) {
  Type pt = fi.getResult().getType();
  Value v = fi.getValue();
  if (auto sel = v.getDefiningOp<SelectOp>()) {
    if (isZero(sel.getTrueValue()))
      if (Value p = toIntOf(sel.getFalseValue(), pt))
        return Match{Form::Select, sel.getCondition(), p, false};
    if (isZero(sel.getFalseValue()))
      if (Value p = toIntOf(sel.getTrueValue(), pt))
        return Match{Form::Select, sel.getCondition(), p, true};
    return std::nullopt;
  }
  if (auto a = v.getDefiningOp<AndOp>()) {
    for (auto [m, x] :
         {std::pair(a.getLhs(), a.getRhs()), std::pair(a.getRhs(), a.getLhs())})
      if (Value b = sextOfI1(m))
        if (Value p = toIntOf(x, pt))
          return Match{Form::Mask, b, p, true};
    return std::nullopt;
  }
  return std::nullopt;
}

class PtrIntIdiomPass
    : public PassWrapper<PtrIntIdiomPass, OperationPass<ProgramOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(PtrIntIdiomPass)

  StringRef getArgument() const final { return "sea-ptr-int-idiom"; }
  StringRef getDescription() const final {
    return "A choice between a pointer and null written through integers "
           "(to_int, select with 0 or a sext-of-i1 mask, from_int) -> a "
           "pointer select: assumes the round trip keeps the pointer's "
           "object (ptrint-provenance)";
  }

  void runOnOperation() override;
};

void PtrIntIdiomPass::runOnOperation() {
  ProgramOp program = getOperation();
  // collect, then rewrite: the cleanup below erases no from_int but the
  // entry it rewrites, so every later entry stays (checked with expensive
  // checks: sea/Support/ExpensiveChecks.h)
  SmallVector<PtrFromIntOp> work;
  program.walk([&](PtrFromIntOp fi) { work.push_back(fi); });
  uint64_t selects = 0, masks = 0;
  OpBuilder b(&getContext());
  ErasedOps erased;
  IRRewriter rewriter(&getContext(), erased.listener());
  for (PtrFromIntOp fi : work) {
    erased.checkLive(fi, "sea-ptr-int-idiom");
    // matched here, not at the walk: a nested idiom sees the rewritten inner
    std::optional<Match> matched = matchIdiom(fi);
    if (!matched)
      continue;
    const Match &m = *matched;
    Location loc = fi.getLoc();
    b.setInsertionPoint(fi);
    Type pt = fi.getResult().getType();
    Value null = PtrNullOp::create(b, loc, pt);
    Value q = SelectOp::create(b, loc, pt, m.cond, m.ptrIsTrue ? m.ptr : null,
                               m.ptrIsTrue ? null : m.ptr);
    fi.getResult().replaceAllUsesWith(q);
    // the integer ops of the idiom that nothing else uses
    SmallVector<Operation *> dead{fi};
    while (!dead.empty()) {
      Operation *op = dead.pop_back_val();
      // another from_int may still be queued: only the root goes
      if (!op->use_empty() ||
          (op != fi.getOperation() && isa<PtrFromIntOp>(op)) ||
          !isa<PtrFromIntOp, SelectOp, AndOp, SExtOp, ConstOp, PtrToIntOp>(op))
        continue;
      SmallVector<Operation *> defs;
      for (Value o : op->getOperands())
        if (Operation *d = o.getDefiningOp())
          defs.push_back(d);
      rewriter.eraseOp(op);
      for (Operation *d : defs)
        if (!llvm::is_contained(dead, d))
          dead.push_back(d);
    }
    ++(m.form == Form::Select ? selects : masks);
  }
  uint64_t left = 0;
  WalkResult w = program.walk([&](PtrFromIntOp fi) {
    ++left;
    if (matchIdiom(fi)) {
      (void)postconditionFailed("sea-ptr-int-idiom",
                                "a ptr.from_int of a pointer select idiom", fi);
      return WalkResult::interrupt();
    }
    return WalkResult::advance();
  });
  if (w.wasInterrupted())
    return signalPassFailure();
  MLIRContext *ctx = &getContext();
  auto i64 = IntegerType::get(ctx, 64);
  NamedAttribute stats[] = {
      {StringAttr::get(ctx, "select"), IntegerAttr::get(i64, selects)},
      {StringAttr::get(ctx, "mask"), IntegerAttr::get(i64, masks)},
      {StringAttr::get(ctx, "from-int-left"), IntegerAttr::get(i64, left)}};
  program->setAttr(kPtrIntIdiomStatsAttr, DictionaryAttr::get(ctx, stats));
}

} // namespace

std::unique_ptr<Pass> createPtrIntIdiomPass() {
  return std::make_unique<PtrIntIdiomPass>();
}

} // namespace sea
