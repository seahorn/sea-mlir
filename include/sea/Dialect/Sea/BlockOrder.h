// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- BlockOrder.h - block reachability for the load folds ----*- C++ -*-===//
//
// Which blocks have a CFG path to a block: the question the no-clobber
// guard of the load folds (mayBeClobberedBefore, SeaOps.cpp) asks for each
// consumer of a memory version. The answer is the backward closure of the
// target; computed whole for each fold, n loads in a chain of n blocks cost
// O(n^2) (an unrolled loop is such a chain).
//
// A topological order t of a loop-free region (t(p) < t(s) for every edge
// p -> s) bounds the walk: a block b reaches the target only if t(b) <
// t(target), and every block on such a path has t >= t(b), so the backward
// walk that skips predecessors below t(b) finds exactly the blocks that
// reach the target among those at or above t(b). The common query (a
// consumer after the read, in its block or below it) is a comparison.
//
// The order is a cache over the IR: valid as long as no edge goes against
// it. It is kept only inside a BlockOrderScope, which is also the listener
// of the rewriter that changes the IR (sea-canonicalize: upstream
// canonicalize with this listener); outside a scope, and in a region with a
// cycle, ReachesBlock walks the whole closure as before. Invalidation (per
// region; everything for ops with regions):
//   - a block inserted (new, moved or split off): it has no position.
//     A second guard: block IDs are fresh and monotonic in a region, so
//     a new block has no position in the order anyway (position() is
//     none, and ReachesBlock falls back to the full walk);
//   - a block erased with its ops (RewriterBase::eraseBlock: a run of
//     erasures of the block's last op, then the block): the region
//     simplification of the greedy driver merges identical blocks at
//     region-simplify=aggressive only (simplifyRegions gets mergeBlocks =
//     level == Aggressive), and redirects the uses of a block before it
//     erases it, without telling the listener. sea-canonicalize runs at
//     normal, so this guards other drivers that use the scope; an empty
//     block erased (its ops moved into another, RewriterBase::mergeBlocks:
//     the moves come last) has no uses and keeps the order;
//   - an op with successors inserted, moved or modified whose block's
//     position is not below each successor's (an edge against the order;
//     the edges of the others are unchanged). An erased terminator only
//     removes edges: a topological order of a graph is one of its
//     subgraphs.
// Under SEA_EXPENSIVE_CHECKS each order handed out is checked against the
// region (every block placed, every edge forward), and each answer against
// the full walk: a missed invalidation is a fatal error.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_DIALECT_SEA_BLOCKORDER_H
#define SEA_DIALECT_SEA_BLOCKORDER_H

#include "mlir/IR/PatternMatch.h"
#include "mlir/IR/Region.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallVector.h"

#include <memory>
#include <optional>

namespace sea {

/// A topological order of the blocks of one region, by block ID (Kahn's
/// algorithm, FIFO from the blocks without predecessors in region order);
/// none if the region has a cycle.
class BlockOrder {
public:
  explicit BlockOrder(mlir::Region &r);
  /// false: the region has a cycle, there is no order
  bool acyclic() const { return isAcyclic; }
  /// the position of \p b, or none if \p b is not a block the order placed
  std::optional<unsigned> position(mlir::Block *b) const;
  /// every block of \p r placed, every edge forward (the order is valid)
  bool validFor(mlir::Region &r) const;

private:
  bool isAcyclic = false;
  /// by block ID: the block and its position
  llvm::SmallVector<mlir::Block *> blockOf;
  llvm::SmallVector<unsigned> pos;
};

/// The blocks with a path of at least one edge to \p target, computed on
/// demand. With an order (an acyclic region), only the part of the backward
/// closure at or above the lowest position asked so far; without one, the
/// whole closure on the first question.
class ReachesBlock {
public:
  /// the order of the active BlockOrderScope, if any (on first need)
  explicit ReachesBlock(mlir::Block *target) : target(target) {}
  /// \p order: the order of target's region, or null for the whole walk
  ReachesBlock(mlir::Block *target, const BlockOrder *order)
      : target(target), order(order), orderLooked(true) {}

  /// true if \p b has a CFG path of at least one edge to the target
  bool operator()(mlir::Block *b);

private:
  bool byWalk(mlir::Block *b);
  /// none: a block without a position (the order is not this region's)
  std::optional<bool> byOrder(mlir::Block *b, unsigned pb, unsigned pt);

  mlir::Block *target;
  const BlockOrder *order = nullptr;
  bool orderLooked = false;
  bool walked = false;
  llvm::SmallPtrSet<mlir::Block *, 32> reach;
  /// with an order: the lowest position the closure covers, and the
  /// predecessors skipped below it
  unsigned low = ~0u;
  llvm::SmallVector<mlir::Block *> below;
};

/// The block orders of the current thread while it lives (scopes nest: the
/// innermost one is active), and the listener that keeps them valid: pass
/// it to the rewriter that changes the IR in the scope (GreedyRewriteConfig::
/// setListener); every IR change inside the scope must reach it.
class BlockOrderScope : public mlir::RewriterBase::Listener {
public:
  BlockOrderScope();
  ~BlockOrderScope() override;
  BlockOrderScope(const BlockOrderScope &) = delete;
  BlockOrderScope &operator=(const BlockOrderScope &) = delete;

  /// the order of \p r of the active scope (computed on first need), or
  /// null without a scope
  static const BlockOrder *lookup(mlir::Region *r);

  void notifyBlockInserted(mlir::Block *block, mlir::Region *previous,
                           mlir::Region::iterator previousIt) override;
  void notifyBlockErased(mlir::Block *block) override;
  void notifyOperationInserted(mlir::Operation *op,
                               mlir::OpBuilder::InsertPoint previous) override;
  void notifyOperationModified(mlir::Operation *op) override;
  void notifyOperationErased(mlir::Operation *op) override;

private:
  const BlockOrder *get(mlir::Region *r);
  void invalidate(mlir::Region *r) { orders.erase(r); }
  void invalidateAll();
  void checkEdges(mlir::Operation *op);

  BlockOrderScope *outer;
  llvm::DenseMap<mlir::Region *, std::unique_ptr<BlockOrder>> orders;
  /// the block whose last op the latest notification erased: a block
  /// erase right after one is the erase of a block with ops
  mlir::Block *erasingFrom = nullptr;
};

} // namespace sea

#endif // SEA_DIALECT_SEA_BLOCKORDER_H
