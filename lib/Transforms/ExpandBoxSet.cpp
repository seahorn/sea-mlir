// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- ExpandBoxSet.cpp - sea.box.set of constant count -> stores -*- C++
//-*-===//
//
// docs/design/BoxSet.md. A sea.box.set whose count n is a constant becomes
// one store per written cell, in order: the body cloned with t := the
// constant t (sccp / canonicalize fold it later), its yield stored at
//   addr + stride * t    for t = 0 .. min(n, 2^(w-a)) - 1
// (the clamp: the cells with stride * t < 2^w, utils/derive-box-set.py
// "expand"). n = 0 (or a clamp of 0 cells, which needs w < a: refused by
// the verifier) replaces the op by its memory operand: no store, no mark.
//
//   %m1 = sea.box.set %m0[%p] (%t) = 0 to %c2 { ... yield %v } inplace : !m
// ->
//   (body at t = 0)  %s0 = sea.store %m0[%p], %v0 inplace : !m, i8
//   (body at t = 1)  %q1 = sea.ptr.add %p, %c1
//                    %m1 = sea.store %s0[%q1], %v1 inplace : !m, i8
//
// Exact: the stores write the cells the op writes, with its values, and
// nothing else; distinct cells (stride * t < 2^w), so the order does not
// matter. `inplace` as sea-expand-mem-fill; `tracked` on every store (a
// tracked set of at least one cell marks the object of `addr`; so do the
// tracked stores at offsets of `addr`, while they stay in that object: a
// data memory's run is checked in its object, a shadow memory is tracked
// only per object). A data memory's checks: the stores check each cell,
// the op checks the extent; the same cells.
//
// Option keep (sea-vc --mem=lambda): every box.set stays, the lambda
// encoding takes the definition directly, for any count. Without it a set
// of a non-constant count is an error, vc.box-set-symbolic (no bounded
// expansion with an assume).
// Option keep-seam (sea-vc --seam; docs/design/BoxSet.md, "SeaM"): the sets
// the SeaM term mgen encodes stay: those of a shadow memory with an
// address index, a key index, or a pointer index (sea-lower-shadow gives it
// pair keys and clamps its count; BoxSet.md, "Pair keys"), and of a
// data memory of the exact layout with an index of at least 64 bits (its
// run is one A-INB range of n units: a w-bit length holds every count only
// at w >= 64). `symbolic` keeps them when the count is not a constant
// (constants are expanded as without the option), `all` keeps every one.
// Any other set is expanded or refused as without the option, the refusal
// naming why mgen does not take it.
// A constant count above max-cells (default 2^16, memset's VC expansion
// limit, kVCMaxExpandedCells) is an error too, vc.box-set-large; above
// kVCWarnExpandedCells (1024) cells the expansion warns,
// vc.box-set-expanded-large. The interpreter's limit (2^20) is separate.
//
// A set of a pointer-indexed shadow memory that is not kept is never
// expanded here: its cells (obj, off + stride*t) keep the offset in w + 1
// bits, while ptr.add steps wrap it mod 2^w (a run from off = 2^w - 4
// would write the object's first cells). With defer-pointer-shadow (the VC
// lowering) it stays, and the run after sea-lower-shadow expands it over
// its pair keys (offsetIndex steps the key's offset); without it, error
// box-set.shadow-pointer-expand.
//
// Contract.
//   Accepts: any program.
//   Produces: no sea.box.set, or with keep the input unchanged, or with
//     keep-seam only sets mgen takes, or with defer-pointer-shadow sets of
//     pointer-indexed shadow memories (checked:
//     sea-expand-box-set.postcondition).
//
//===----------------------------------------------------------------------===//

#include "PassUtils.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Dialect/Sea/Semantics.h"
#include "sea/Dialect/Sea/ShadowMemory.h"
#include "sea/Support/Diag.h"
#include "sea/Transforms/Passes.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/IR/Matchers.h"
#include "mlir/Pass/Pass.h"

using namespace mlir;

namespace sea {
namespace {

class ExpandBoxSetPass
    : public PassWrapper<ExpandBoxSetPass, OperationPass<ProgramOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(ExpandBoxSetPass)

  ExpandBoxSetPass() = default;
  ExpandBoxSetPass(const ExpandBoxSetPass &other) : PassWrapper(other) {}
  explicit ExpandBoxSetPass(bool k) { keep = k; }
  explicit ExpandBoxSetPass(BoxSetKeep k, bool defer) {
    deferPointerShadow = defer;
    keep = k == BoxSetKeep::All;
    keepSeam = k == BoxSetKeep::SeamSymbolic ? "symbolic"
               : k == BoxSetKeep::SeamAll    ? "all"
                                             : "off";
  }

  StringRef getArgument() const final { return "sea-expand-box-set"; }
  StringRef getDescription() const final {
    return "Expand each sea.box.set of a constant count into one store per "
           "written cell, the body cloned at each index";
  }

  void runOnOperation() override;

  Option<bool> keep{
      *this, "keep",
      llvm::cl::desc("Keep every sea.box.set (sea-vc --mem=lambda encodes "
                     "them); else a non-constant count is an error"),
      llvm::cl::init(false)};
  Option<std::string> keepSeam{
      *this, "keep-seam",
      llvm::cl::desc("off | symbolic | all: keep the sets SeaM encodes as "
                     "mgen terms (sea-vc --seam): those of a non-constant "
                     "count, or every one"),
      llvm::cl::init("off")};
  Option<bool> deferPointerShadow{
      *this, "defer-pointer-shadow",
      llvm::cl::desc("Leave the sets of pointer-indexed shadow memories that "
                     "are not kept, for a run after sea-lower-shadow (else "
                     "they are an error)"),
      llvm::cl::init(false)};
  Option<uint64_t> maxCells{
      *this, "max-cells",
      llvm::cl::desc("The most cells a constant count may expand into "
                     "(default: memset's VC expansion limit, 2^16)"),
      llvm::cl::init(kVCMaxExpandedCells)};
};

void ExpandBoxSetPass::runOnOperation() {
  ProgramOp program = getOperation();
  SmallVector<BoxSetOp> sets;
  program.walk([&](BoxSetOp op) { sets.push_back(op); });
  // a set kept on a shadow key (a key-indexed memory written by hand: those
  // of sea-lower-shadow come after this pass) steps the key's offset by
  // up to 2^a * (n - 1) without a check in the VC: refused unless no step
  // can carry into the base, as offsetIndex's steps (shadow.key-step)
  auto keyRunRefused = [&](BoxSetOp op) {
    if (!isa<KeyType>(op.getAddr().getType()) ||
        keyRunBounded(op.getAddr(), op.getCount(), op.getStrideLog2()))
      return false;
    diag::error("shadow.key-step",
                "a sea.box.set on a shadow key whose cells may carry into "
                "its base (offset + stride * (count - 1) not provably below "
                "2^(w+1)); keys from sea-lower-shadow have bounded offsets",
                op.getLoc());
    return true;
  };
  if (keep) {
    bool refused = false;
    for (BoxSetOp op : sets)
      refused |= keyRunRefused(op);
    if (refused)
      return signalPassFailure();
  }
  if (sets.empty() || keep)
    return markAllAnalysesPreserved();
  if (keepSeam != "off" && keepSeam != "symbolic" && keepSeam != "all") {
    diag::error("box-set.option",
                "sea-expand-box-set: keep-seam must be off, symbolic or all, "
                "not '" +
                    keepSeam + "'");
    return signalPassFailure();
  }
  const bool seam = keepSeam != "off";
  std::optional<MemoryRoles> roles;
  roles.emplace(program);
  // why SeaM's mgen does not take a set (empty: it does)
  auto notGen = [&](BoxSetOp op) -> std::string {
    MemType mt = op.getMem().getType();
    // a shadow memory: an address index, a key index, or a pointer index
    // (sea-lower-shadow gives it pair keys and clamps the count)
    if (roles->isShadow(op.getMem()))
      return "";
    if (roles->roleOf(op.getMem()) != MemoryRoles::Role::Data)
      return "a memory of no single role";
    if (mt.isKeyed())
      return "a keyed memory that is not a shadow memory (root it at "
             "`sea.mem.const ... shadow` or `sea.mem.nondet ... shadow`)";
    if (mt.getIndexWidth() < 64)
      return "a data memory with an index of fewer than 64 bits";
    return "";
  };
  bool ok = true;
  // a set of a pointer-indexed shadow memory: its cells are (obj, off +
  // stride*t) with the offset in w + 1 bits, no wrap (the interpreter, the
  // pair keys); a store chain through ptr.add would wrap off + stride*t
  // mod 2^w and write other cells. It is expanded over its pair keys
  // after sea-lower-shadow (defer-pointer-shadow), never here
  auto pointerShadow = [&](BoxSetOp op) {
    return isa<PtrType>(op.getMem().getType().getIndex()) &&
           roles->isShadow(op.getMem());
  };
  SmallVector<BoxSetOp> expand;
  for (BoxSetOp op : sets) {
    const bool constant = matchPattern(op.getCount(), m_Constant());
    if (seam && (keepSeam == "all" || !constant) && notGen(op).empty()) {
      if (keyRunRefused(op))
        ok = false;
      continue; // an mgen term
    }
    if (pointerShadow(op)) {
      if (deferPointerShadow)
        continue; // expanded or refused after sea-lower-shadow
      diag::error("box-set.shadow-pointer-expand",
                  "sea.box.set of a pointer-indexed shadow memory cannot be "
                  "expanded before its pair keys (its offsets do not wrap; "
                  "sea-lower-shadow first, as sea-vc --lower does)",
                  op.getLoc());
      ok = false;
      continue;
    }
    expand.push_back(op);
  }
  for (BoxSetOp op : expand) {
    APInt n;
    if (!matchPattern(op.getCount(), m_ConstantInt(&n))) {
      diag::error(
          "vc.box-set-symbolic",
          seam ? "sea.box.set of " + notGen(op) +
                     " with a count that is not a constant: SeaM's "
                     "mgen does not encode it (it takes a shadow "
                     "memory, rooted at `sea.mem.const ... shadow` "
                     "or `sea.mem.nondet ... shadow`, and a data "
                     "memory of the exact layout (not keyed) with an "
                     "index of at least 64 bits) and "
                     "the expansion needs a constant count (use "
                     "--mem=lambda)"
               : std::string("sea.box.set with a count that is not a "
                             "constant: the array encoding expands constant "
                             "counts only (use --mem=lambda, or --seam for a "
                             "shadow memory, rooted at `sea.mem.const ... "
                             "shadow` or `sea.mem.nondet ... shadow`, or a "
                             "data memory of the exact layout (not keyed) "
                             "with an index of at least 64 bits)"),
          op.getLoc());
      ok = false;
      continue;
    }
    MemType memTy = op.getMem().getType();
    const unsigned a = op.getStrideLog2();
    const uint64_t cells = boxSetCells(n, a, memTy.getIndexWidth());
    if (cells > maxCells) {
      diag::error("vc.box-set-large",
                  "sea.box.set of " + std::to_string(cells) +
                      " cells: above the expansion limit of " +
                      std::to_string(maxCells) + " (use --mem=lambda)",
                  op.getLoc());
      ok = false;
      continue;
    }
    if (cells > kVCWarnExpandedCells)
      diag::warn("vc.box-set-expanded-large",
                 "sea.box.set of " + std::to_string(cells) +
                     " cells expanded into " + std::to_string(cells) +
                     " stores",
                 op.getLoc());
    OpBuilder b(op);
    Location loc = op.getLoc();
    Value mem = op.getMem();
    bool inplace = op.getInplace();
    auto i64 = b.getI64Type();
    Block &body = op.getBodyBlock();
    for (uint64_t t = 0; t < cells; ++t) {
      IRMapping map;
      map.map(op.getIndexArg(),
              ConstOp::create(b, loc, i64, IntegerAttr::get(i64, t)));
      for (Operation &bop : body.without_terminator())
        b.clone(bop, map);
      Value v = map.lookupOrDefault(op.getYielded());
      Value at = offsetIndex(b, loc, op.getAddr(), t << a);
      mem = StoreOp::create(b, loc, memTy, mem, at, v, inplace, IntegerAttr(),
                            op.getTracked());
      inplace = true; // a version only this chain uses
    }
    op.getResult().replaceAllUsesWith(mem);
    op.erase();
  }
  if (!ok)
    return signalPassFailure();
  WalkResult left = program.walk([&](BoxSetOp op) {
    if (seam && notGen(op).empty())
      return WalkResult::advance(); // kept for mgen
    if (deferPointerShadow && pointerShadow(op))
      return WalkResult::advance(); // expanded after sea-lower-shadow
    (void)postconditionFailed("sea-expand-box-set", "a sea.box.set", op);
    return WalkResult::interrupt();
  });
  if (left.wasInterrupted())
    signalPassFailure();
  if (keyStepRefused(getOperation()))
    signalPassFailure();
}

} // namespace

std::unique_ptr<Pass> createExpandBoxSetPass() {
  return std::make_unique<ExpandBoxSetPass>();
}

std::unique_ptr<Pass> createExpandBoxSetPass(bool keep) {
  return std::make_unique<ExpandBoxSetPass>(keep);
}

std::unique_ptr<Pass> createExpandBoxSetPass(BoxSetKeep keep,
                                             bool deferPointerShadow) {
  return std::make_unique<ExpandBoxSetPass>(keep, deferPointerShadow);
}

} // namespace sea
