// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- BlockOrder.cpp - block reachability for the load folds -------------===//
//
// See include/sea/Dialect/Sea/BlockOrder.h.
//
//===----------------------------------------------------------------------===//

#include "sea/Dialect/Sea/BlockOrder.h"
#include "sea/Support/ExpensiveChecks.h"

#include "mlir/IR/Block.h"
#include "mlir/IR/Operation.h"
#include "llvm/Support/ErrorHandling.h"

using namespace mlir;

namespace sea {

BlockOrder::BlockOrder(Region &r) {
  const unsigned ids = r.getMaxBlockID();
  blockOf.assign(ids, nullptr);
  pos.assign(ids, ~0u);
  // Kahn: in-degree = number of incoming edges (a predecessor appears once
  // per edge)
  SmallVector<unsigned> indeg(ids, 0);
  SmallVector<Block *> queue;
  unsigned numBlocks = 0;
  for (Block &b : r) {
    ++numBlocks;
    blockOf[b.getBlockID()] = &b;
    unsigned d = 0;
    for (auto it = b.pred_begin(), e = b.pred_end(); it != e; ++it)
      ++d;
    indeg[b.getBlockID()] = d;
    if (d == 0)
      queue.push_back(&b);
  }
  unsigned next = 0;
  for (size_t head = 0; head < queue.size(); ++head) {
    Block *b = queue[head];
    pos[b->getBlockID()] = next++;
    if (b->empty())
      continue;
    Operation *t = &b->back();
    for (Block *s : t->getSuccessors())
      if (s->getParent() == &r && --indeg[s->getBlockID()] == 0)
        queue.push_back(s);
  }
  isAcyclic = next == numBlocks;
}

std::optional<unsigned> BlockOrder::position(Block *b) const {
  if (!isAcyclic || !b->getParent())
    return std::nullopt;
  const unsigned id = b->getBlockID();
  if (id >= blockOf.size() || blockOf[id] != b || pos[id] == ~0u)
    return std::nullopt;
  return pos[id];
}

bool BlockOrder::validFor(Region &r) const {
  if (!isAcyclic)
    return false;
  for (Block &b : r) {
    std::optional<unsigned> pb = position(&b);
    if (!pb)
      return false;
    if (b.empty())
      continue;
    for (Block *s : b.back().getSuccessors()) {
      std::optional<unsigned> ps = position(s);
      if (!ps || *ps <= *pb)
        return false;
    }
  }
  return true;
}

bool ReachesBlock::byWalk(Block *b) {
  if (!walked) {
    walked = true;
    SmallVector<Block *> work(target->getPredecessors());
    while (!work.empty()) {
      Block *p = work.pop_back_val();
      if (reach.insert(p).second)
        llvm::append_range(work, p->getPredecessors());
    }
  }
  return reach.contains(b);
}

std::optional<bool> ReachesBlock::byOrder(Block *b, unsigned pb, unsigned pt) {
  // a path p -> ... -> target climbs the order: none from at or below it
  if (pb >= pt)
    return false;
  if (pb < low) {
    // extend the closure down to pb: the skipped predecessors at or above
    // it, and on from them
    SmallVector<Block *> work;
    if (low == ~0u)
      llvm::append_range(below, target->getPredecessors());
    low = pb;
    SmallVector<Block *> still;
    for (Block *p : below) {
      std::optional<unsigned> pp = order->position(p);
      if (!pp)
        return std::nullopt;
      (*pp >= low ? work : still).push_back(p);
    }
    below = std::move(still);
    while (!work.empty()) {
      Block *p = work.pop_back_val();
      if (!reach.insert(p).second)
        continue;
      for (Block *q : p->getPredecessors()) {
        std::optional<unsigned> pq = order->position(q);
        if (!pq)
          return std::nullopt;
        if (*pq >= low)
          work.push_back(q);
        else
          below.push_back(q);
      }
    }
  }
  return reach.contains(b);
}

bool ReachesBlock::operator()(Block *b) {
  if (!orderLooked) {
    orderLooked = true;
    order = BlockOrderScope::lookup(target->getParent());
  }
  if (order) {
    std::optional<unsigned> pb = order->position(b),
                            pt = order->position(target);
    // every block of a valid order is placed (expensive checks: lookup)
    std::optional<bool> r;
    if (pb && pt)
      r = byOrder(b, *pb, *pt);
    if (r) {
      if (kExpensiveChecks) {
        ReachesBlock full(target, nullptr);
        if (full(b) != *r)
          llvm::report_fatal_error("BlockOrder: the bounded walk disagrees "
                                   "with the full one (expensive checks)");
      }
      return *r;
    }
    if (kExpensiveChecks)
      llvm::report_fatal_error("BlockOrder: a block without a position in a "
                               "cached order (expensive checks)");
    order = nullptr;
    reach.clear();
  }
  return byWalk(b);
}

static thread_local BlockOrderScope *activeScope = nullptr;

BlockOrderScope::BlockOrderScope() : outer(activeScope) { activeScope = this; }

BlockOrderScope::~BlockOrderScope() { activeScope = outer; }

const BlockOrder *BlockOrderScope::lookup(Region *r) {
  return activeScope ? activeScope->get(r) : nullptr;
}

const BlockOrder *BlockOrderScope::get(Region *r) {
  std::unique_ptr<BlockOrder> &o = orders[r];
  if (!o) {
    o = std::make_unique<BlockOrder>(*r);
    ++numComputed;
  } else if (kExpensiveChecks && o->acyclic() && !o->validFor(*r)) {
    llvm::report_fatal_error("BlockOrder: a cached order is stale: an IR "
                             "change missed its invalidation (expensive "
                             "checks)");
  }
  return o->acyclic() ? o.get() : nullptr;
}

void BlockOrderScope::invalidateAll() { orders.clear(); }

void BlockOrderScope::checkEdges(Operation *op) {
  Block *b = op->getBlock();
  if (!b || !b->getParent())
    return;
  Region *r = b->getParent();
  auto it = orders.find(r);
  if (it == orders.end())
    return;
  const BlockOrder &o = *it->second;
  std::optional<unsigned> pb = o.position(b);
  bool ok = pb.has_value();
  for (Block *s : op->getSuccessors()) {
    if (!ok)
      break;
    std::optional<unsigned> ps = o.position(s);
    ok = ps && *ps > *pb;
  }
  if (!ok)
    invalidate(r);
}

void BlockOrderScope::notifyBlockInserted(Block *block, Region *previous,
                                          Region::iterator) {
  erasingFrom = nullptr;
  invalidate(block->getParent());
  if (previous)
    invalidate(previous);
}

void BlockOrderScope::notifyBlockErased(Block *block) {
  // erased with its ops (RewriterBase::eraseBlock erased them just now,
  // from the back): its uses may have been redirected unseen; an empty
  // block (its ops moved out, the last notification) keeps the order
  if (erasingFrom == block)
    invalidate(block->getParent());
  erasingFrom = nullptr;
}

void BlockOrderScope::notifyOperationInserted(Operation *op,
                                              OpBuilder::InsertPoint) {
  erasingFrom = nullptr;
  if (op->getNumRegions())
    return invalidateAll();
  if (op->getNumSuccessors())
    checkEdges(op);
}

void BlockOrderScope::notifyOperationModified(Operation *op) {
  erasingFrom = nullptr;
  if (op->getNumSuccessors())
    checkEdges(op);
}

void BlockOrderScope::notifyOperationErased(Operation *op) {
  if (op->getNumRegions()) {
    erasingFrom = nullptr;
    return invalidateAll();
  }
  // a run of erasures of a block's last op, as RewriterBase::eraseBlock
  // makes
  Block *b = op->getBlock();
  erasingFrom = b && op == &b->back() ? b : nullptr;
}

} // namespace sea
