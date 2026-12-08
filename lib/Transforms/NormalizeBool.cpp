// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- NormalizeBool.cpp - the i1 normal forms before the fact folds -----===//
//
// sea-normalize-bool: the i1 normal forms of the sea ops' folders and
// canonicalization patterns (row K8 of docs/design/FactFolds.md, SeaOps.cpp),
// applied to the i1-result ops of a program only:
//   - `select x, true, false` (i1) -> x;
//   - `icmp P v, K`, v an i1 or its zext / sext, K a constant -> 0, 1, x,
//     or `icmp ne x, true` (by evalPureOp at x = 0 and x = 1);
//   - `xor c, true` with c an icmp / addr.cmp of no other use -> the
//     inverse comparison.
// Canonicalize applies the same rewrites; this pass runs them early in the
// VC lowering (after sccp, before its cse), so that cse merges a negated
// comparison with an existing inverse one and sea-assume-fold, which reads
// facts by SSA value, sees one value where the program had two.
//
// Contract.
//   Accepts: any program (the rewrites are local and exact: every execution
//     computes the same values for the ops that stay; a rewritten op's
//     value is computed by its replacement).
//   Produces: no i1 select / icmp / xor that folds, and no negation of a
//     single-use comparison (checked: sea-normalize-bool.postcondition;
//     the negation form of an icmp is not rechecked).
//   Never adds an op but the replacement of the one it rewrites, and the
//     `true` constant of a negation form; never changes a block or a
//     check.
//
//===----------------------------------------------------------------------===//

#include "PassUtils.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Transforms/Passes.h"

#include "mlir/IR/PatternMatch.h"
#include "mlir/Pass/Pass.h"
#include "mlir/Rewrite/FrozenRewritePatternSet.h"
#include "mlir/Transforms/GreedyPatternRewriteDriver.h"

using namespace mlir;

namespace sea {
namespace {

bool isCandidate(Operation *op) {
  if (!isa<SelectOp, ICmpOp, XorOp>(op))
    return false;
  return op->getResult(0).getType().isInteger(1);
}

/// An i1 `xor c, true` the negation row applies to (c a comparison with
/// no other use).
bool isPendingNegation(Operation *op) {
  auto x = dyn_cast<XorOp>(op);
  return x && negatedSingleUseCompare(x);
}

class NormalizeBoolPass
    : public PassWrapper<NormalizeBoolPass, OperationPass<ProgramOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(NormalizeBoolPass)

  StringRef getArgument() const final { return "sea-normalize-bool"; }
  StringRef getDescription() const final {
    return "The i1 normal forms (select x, true, false; icmp of an i1 or its "
           "extension with a constant; the negation of a single-use "
           "comparison), on the i1-result ops only (docs/design/FactFolds.md "
           "K8)";
  }

  LogicalResult initialize(MLIRContext *context) override {
    RewritePatternSet owning(context);
    ICmpOp::getCanonicalizationPatterns(owning, context);
    XorOp::getCanonicalizationPatterns(owning, context);
    patterns = std::make_shared<FrozenRewritePatternSet>(std::move(owning));
    return success();
  }

  void runOnOperation() override {
    GreedyRewriteConfig config;
    // the candidates and what the rewrites make of them; folding on (the
    // folds are the rows 0, 1 and x)
    config.setStrictness(GreedyRewriteStrictness::ExistingAndNewOps);
    bool changed = false;
    // The first round on every candidate; then rounds on the negations it
    // left.
    // The negation row depends on the use count of the comparison, not on
    // the xor: a rewrite that drops another use of it (the driver erasing
    // a dead user, a fold of an icmp of it to a constant) enables the xor,
    // but the driver revisits only the comparison, whose patterns are not
    // the xor's. The other rows depend on their operands only: those folds
    // read operand values, not defining ops (except an i1's zext / sext),
    // so a negation rewritten in a later round enables only another
    // negation, which the next round's walk finds. Later rounds therefore
    // take the xors that negate a single-use comparison and nothing else
    // (a walk, no driver run when there is none). The negated comparison
    // is listed too: it is not in the driver's strict op set, and the
    // driver erases it only when it is listed and dead. The bound only
    // turns a bug into the postcondition.
    for (unsigned round = 0; round < kMaxRounds; ++round) {
      SmallVector<Operation *> ops;
      getOperation().walk([&](Operation *op) {
        if (round == 0) {
          if (isCandidate(op))
            ops.push_back(op);
        } else if (isPendingNegation(op)) {
          ops.push_back(op);
          Operation *c = negatedSingleUseCompare(cast<XorOp>(op));
          if (c && !llvm::is_contained(ops, c))
            ops.push_back(c);
        }
      });
      if (ops.empty())
        break;
      bool roundChanged = false;
      (void)applyOpPatternsGreedily(ops, *patterns, config, &roundChanged);
      if (!roundChanged)
        break;
      changed = true;
    }
    // postcondition: no candidate left that a rewrite applies to
    WalkResult r = getOperation().walk([&](Operation *op) {
      if (!isCandidate(op))
        return WalkResult::advance();
      SmallVector<OpFoldResult> folded;
      if (succeeded(op->fold(folded)))
        return WalkResult::interrupt();
      auto x = dyn_cast<XorOp>(op);
      if (x && negatedSingleUseCompare(x))
        return WalkResult::interrupt();
      return WalkResult::advance();
    });
    if (r.wasInterrupted()) {
      (void)postconditionFailed("sea-normalize-bool", "a foldable i1 op",
                                getOperation());
      return signalPassFailure();
    }
    if (!changed)
      markAllAnalysesPreserved();
  }

private:
  static constexpr unsigned kMaxRounds = 8;
  std::shared_ptr<const FrozenRewritePatternSet> patterns;
};

} // namespace

std::unique_ptr<Pass> createNormalizeBoolPass() {
  return std::make_unique<NormalizeBoolPass>();
}

} // namespace sea
