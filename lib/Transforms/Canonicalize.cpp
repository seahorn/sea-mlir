// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- Canonicalize.cpp - canonicalize with the block order cache --------===//
//
// sea-canonicalize: upstream canonicalize (the canonicalization patterns
// of every loaded dialect and registered op, the default options of the
// `canonicalize` pass) run inside a BlockOrderScope
// that is the driver's listener (include/sea/Dialect/Sea/BlockOrder.h). The
// rewrites are the same: the scope only lets the no-clobber guard of the
// load folds (mayBeClobberedBefore, SeaOps.cpp) answer its reachability
// questions through a cached topological order of a loop-free region
// instead of a walk of every block above the load. The VC lowering runs
// it where it ran canonicalize.
//
//===----------------------------------------------------------------------===//

#include "sea/Dialect/Sea/BlockOrder.h"
#include "sea/Transforms/Passes.h"

#include "mlir/IR/PatternMatch.h"
#include "mlir/Pass/Pass.h"
#include "mlir/Rewrite/FrozenRewritePatternSet.h"
#include "mlir/Transforms/GreedyPatternRewriteDriver.h"

#include <memory>

using namespace mlir;

namespace sea {
namespace {

class CanonicalizePass : public PassWrapper<CanonicalizePass, OperationPass<>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(CanonicalizePass)

  StringRef getArgument() const final { return "sea-canonicalize"; }
  StringRef getDescription() const final {
    return "Upstream canonicalize with the block order cache of the load "
           "folds' no-clobber guard (same rewrites, faster on long block "
           "chains)";
  }

  LogicalResult initialize(MLIRContext *context) override {
    // as upstream Canonicalizer::initialize, without filters
    RewritePatternSet owning(context);
    for (Dialect *dialect : context->getLoadedDialects())
      dialect->getCanonicalizationPatterns(owning);
    for (RegisteredOperationName op : context->getRegisteredOperations())
      op.getCanonicalizationPatterns(owning, context);
    patterns = std::make_shared<FrozenRewritePatternSet>(std::move(owning));
    return success();
  }

  void runOnOperation() override {
    BlockOrderScope scope;
    // the defaults of upstream canonicalize's pass options (Passes.td,
    // CanonicalizerPass: top-down, region-simplify=normal, 10 iterations,
    // no rewrite limit, no cse between iterations), not those of
    // GreedyRewriteConfig
    GreedyRewriteConfig config;
    config.setUseTopDownTraversal(true)
        .setRegionSimplificationLevel(GreedySimplifyRegionLevel::Normal)
        .setMaxIterations(10)
        .setMaxNumRewrites(GreedyRewriteConfig::kNoLimit)
        .enableCSEBetweenIterations(false)
        .setListener(&scope);
    bool changed = false;
    // best effort, as upstream: non-convergence is not a failure
    (void)applyPatternsGreedily(getOperation(), *patterns, config, &changed);
    if (!changed)
      markAllAnalysesPreserved();
  }

private:
  std::shared_ptr<const FrozenRewritePatternSet> patterns;
};

} // namespace

std::unique_ptr<Pass> createCanonicalizePass() {
  return std::make_unique<CanonicalizePass>();
}

} // namespace sea
