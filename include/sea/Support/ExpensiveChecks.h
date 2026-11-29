// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- ExpensiveChecks.h - checks of IR handle lifetimes --------*- C++ -*-===//
//
// Checks that cost a walk of the IR or a set of the ops a pass erased, built
// only with -DSEA_EXPENSIVE_CHECKS=ON (CMake; on by default in Debug
// builds, off otherwise). NDEBUG does not gate them: a Release build
// against an LLVM built with assertions keeps assertions on.
//
// The rule they check (docs/agents/rules.md, "IR handles"): no ProgramOp,
// Operation *, Value or Block * is used after the step that may erase it.
//   - A work list collected before a rewrite loop: each entry is checked
//     before use (ErasedOps), or the loop erases nothing but the entry it
//     rewrites.
//   - The program sea-vc encodes does not change from the start of VC
//     encoding until the last VC run (irFingerprint): Expr terms, ValueNames
//     and split targets hold its Values and Blocks.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_SUPPORT_EXPENSIVECHECKS_H
#define SEA_SUPPORT_EXPENSIVECHECKS_H

#include "mlir/IR/Operation.h"
#include "mlir/IR/PatternMatch.h"
#include "llvm/ADT/Hashing.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/Support/ErrorHandling.h"

#ifndef SEA_EXPENSIVE_CHECKS
#define SEA_EXPENSIVE_CHECKS 0
#endif

namespace sea {

inline constexpr bool kExpensiveChecks = SEA_EXPENSIVE_CHECKS;

/// The ops a rewriter erased, nested ones included (RewriterBase::eraseOp
/// reports each). A pass that collects a work list and then rewrites erases
/// through an IRRewriter with listener(); before it uses an entry, it asks
/// wasErased(entry). Without expensive checks, listener() is null, the
/// rewriter erases in one go and wasErased is false: no cost. checkLive
/// stops with a fatal error.
class ErasedOps : public mlir::RewriterBase::Listener {
public:
  /// the listener for the rewriter (null without expensive checks)
  mlir::RewriterBase::Listener *listener() {
    return kExpensiveChecks ? this : nullptr;
  }
  bool wasErased(mlir::Operation *op) const { return erased.contains(op); }
  /// A fatal error if `op`, an entry of `pass`'s work list, was erased (a
  /// bug in the pass: a rewrite erased beyond its root)
  void checkLive(mlir::Operation *op, llvm::StringRef pass) const {
    if (kExpensiveChecks && wasErased(op))
      llvm::report_fatal_error(llvm::Twine(pass) +
                               ": a work-list entry was erased by an earlier "
                               "rewrite (expensive checks)");
  }
  void notifyOperationErased(mlir::Operation *op) override {
    erased.insert(op);
  }

private:
  llvm::SmallPtrSet<mlir::Operation *, 16> erased;
};

/// A hash of the IR under `root`, by identity: every op's address, name,
/// location, attributes and properties, operands, result types, successors,
/// and every block's address and arguments. An op erased and made again
/// changes it even when it prints the same: the hash is about the handles
/// held into the IR, not about its meaning. One walk, no allocation.
inline llvm::hash_code irFingerprint(mlir::Operation *root) {
  llvm::hash_code h = llvm::hash_value(root);
  root->walk<mlir::WalkOrder::PreOrder>([&](mlir::Operation *op) {
    h = llvm::hash_combine(h, op, op->getName().getAsOpaquePointer(),
                           op->getLoc().getAsOpaquePointer(),
                           op->getRawDictionaryAttrs().getAsOpaquePointer(),
                           op->hashProperties());
    for (mlir::Value v : op->getOperands())
      h = llvm::hash_combine(h, v.getAsOpaquePointer());
    for (mlir::Type t : op->getResultTypes())
      h = llvm::hash_combine(h, t.getAsOpaquePointer());
    for (mlir::Block *s : op->getSuccessors())
      h = llvm::hash_combine(h, s);
    for (mlir::Region &r : op->getRegions())
      for (mlir::Block &b : r) {
        h = llvm::hash_combine(h, &b);
        for (mlir::BlockArgument a : b.getArguments())
          h = llvm::hash_combine(h, a.getAsOpaquePointer(),
                                 a.getType().getAsOpaquePointer());
      }
  });
  return h;
}

} // namespace sea

#endif // SEA_SUPPORT_EXPENSIVECHECKS_H
