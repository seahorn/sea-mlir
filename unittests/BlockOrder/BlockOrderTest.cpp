// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- BlockOrderTest.cpp - ReachesBlock on random CFGs ---------*- C++ -*-===//
//
// Plain-main driver (no gtest). Random sea.program CFGs (fixed seed; 1-40
// blocks, br / cond_br / halt; two thirds loop-free by construction, the
// rest with arbitrary edges, so loops, self loops and unreachable blocks
// occur). For each program and each target block, three answers to "does
// block b have a path of at least one edge to the target" must agree for
// every b, asked in a random order on one ReachesBlock object (the
// bounded walk grows its closure as lower positions are asked):
//   - an oracle independent of BlockOrder.h: a forward search from each
//     successor of b;
//   - ReachesBlock without an order (the full backward walk: the walk the
//     no-clobber guard used before the order);
//   - ReachesBlock with the region's BlockOrder, when it is acyclic.
// BlockOrder must say acyclic exactly when no block reaches itself, and an
// acyclic order must be valid (every block placed, every edge forward).
// Then, inside a BlockOrderScope that is the listener of an IRRewriter,
// random CFG rewrites (an edge retargeted in place, which may make a
// cycle; a terminator replaced by a new br; a block's uses redirected without
// telling the listener and the block erased, as upstream identical-block
// merging does; a block merged into its only predecessor; a block split off; a
// new block made the target of an edge): after each, the scope's order of the
// region, if any, must be valid, and ReachesBlock(target) (the scope's order)
// must agree with the oracle. Prints `failures: N` and counts that show each
// case ran.
//
//===----------------------------------------------------------------------===//

#include "sea/Dialect/Sea/BlockOrder.h"
#include "sea/Dialect/Sea/SeaOps.h"

#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/MLIRContext.h"
#include "mlir/IR/PatternMatch.h"
#include "mlir/Parser/Parser.h"
#include "llvm/Support/raw_ostream.h"

#include <algorithm>
#include <random>
#include <string>
#include <vector>

using namespace mlir;

namespace {

int failures = 0;

#define CHECK(cond, msg)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      ++failures;                                                              \
      llvm::errs() << "FAIL: " << msg << " [" #cond "] (line " << __LINE__     \
                   << ")\n";                                                   \
    }                                                                          \
  } while (0)

/// per block, its successors (0: halt, 1: br, 2: cond_br)
using Cfg = std::vector<std::vector<unsigned>>;

Cfg randomCfg(std::mt19937 &rng, bool dag) {
  const unsigned n = 1 + rng() % 40;
  Cfg g(n);
  for (unsigned b = 0; b < n; ++b) {
    unsigned kind = rng() % 8; // halt 1/8, br 3/8, cond_br 4/8
    unsigned k = kind == 0 ? 0 : kind < 4 ? 1 : 2;
    // targets: never the entry; loop-free: only later blocks
    auto pick = [&]() -> int {
      unsigned lo = dag ? b + 1 : 1;
      if (lo >= n)
        return -1;
      return lo + rng() % (n - lo);
    };
    for (unsigned i = 0; i < k; ++i) {
      int t = pick();
      if (t < 0 ||
          std::find(g[b].begin(), g[b].end(), unsigned(t)) != g[b].end())
        continue;
      g[b].push_back(t);
    }
  }
  return g;
}

std::string text(const Cfg &g) {
  std::string s = "sea.program @p {\n";
  for (unsigned b = 0; b < g.size(); ++b) {
    if (b)
      s += "^b" + std::to_string(b) + ":\n";
    auto d = [&](unsigned i) { return "^b" + std::to_string(g[b][i]); };
    if (g[b].empty()) {
      s += "  sea.halt\n";
    } else if (g[b].size() == 1) {
      s += "  sea.br " + d(0) + "\n";
    } else {
      std::string c = "%c" + std::to_string(b);
      s += "  " + c + " = sea.nondet \"c\" [" + std::to_string(b) + "] : i1\n";
      s += "  sea.cond_br " + c + ", " + d(0) + ", " + d(1) + "\n";
    }
  }
  return s + "}\n";
}

/// the oracle: b has a path of at least one edge to t
bool oracle(Block *b, Block *t) {
  std::vector<Block *> work(b->getSuccessors().begin(),
                            b->getSuccessors().end());
  llvm::SmallPtrSet<Block *, 32> seen;
  while (!work.empty()) {
    Block *x = work.back();
    work.pop_back();
    if (x == t)
      return true;
    if (seen.insert(x).second)
      for (Block *s : x->getSuccessors())
        work.push_back(s);
  }
  return false;
}

std::vector<Block *> blocksOf(Region &r) {
  std::vector<Block *> v;
  for (Block &b : r)
    v.push_back(&b);
  return v;
}

unsigned queries = 0, boundedQueries = 0, positive = 0;

/// every target, every block in a random order: the oracle, the full walk
/// and (if given) the bounded walk agree; scoped: ReachesBlock(target) too
void compare(Region &r, const sea::BlockOrder *order, std::mt19937 &rng,
             bool scoped, const std::string &what) {
  std::vector<Block *> bs = blocksOf(r);
  for (Block *t : bs) {
    sea::ReachesBlock full(t, nullptr);
    sea::ReachesBlock bounded(t, order);
    sea::ReachesBlock inScope(t);
    std::vector<Block *> qs = bs;
    std::shuffle(qs.begin(), qs.end(), rng);
    for (Block *b : qs) {
      const bool want = oracle(b, t);
      ++queries;
      positive += want;
      CHECK(full(b) == want, what << ": full walk");
      if (order) {
        ++boundedQueries;
        CHECK(bounded(b) == want, what << ": bounded walk");
      }
      if (scoped)
        CHECK(inScope(b) == want, what << ": scope's order");
    }
  }
}

bool hasSelfReach(Region &r) {
  for (Block &b : r)
    if (oracle(&b, &b))
      return true;
  return false;
}

} // namespace

int main() {
  MLIRContext ctx;
  ctx.loadDialect<sea::SeaDialect>();
  std::mt19937 rng(20261202);
  unsigned programs = 0, acyclic = 0, cyclic = 0, retargets = 0,
           silentMerges = 0, merges = 0, splits = 0, newTargets = 0,
           newBranches = 0, scopedOrders = 0, madeCycles = 0;
  for (unsigned t = 0; t < 1500; ++t) {
    const bool dag = rng() % 3 != 0;
    Cfg g = randomCfg(rng, dag);
    std::string src = text(g);
    OwningOpRef<ModuleOp> m = parseSourceString<ModuleOp>(src, &ctx);
    if (!m) {
      llvm::errs() << "FAIL: parse\n" << src;
      return 1;
    }
    ++programs;
    sea::ProgramOp p = *m->getOps<sea::ProgramOp>().begin();
    Region &r = p.getBody();
    sea::BlockOrder order(r);
    const bool self = hasSelfReach(r);
    CHECK(order.acyclic() == !self, "acyclic iff no block reaches itself");
    if (order.acyclic())
      CHECK(order.validFor(r), "a fresh order is valid");
    (order.acyclic() ? acyclic : cyclic)++;
    compare(r, order.acyclic() ? &order : nullptr, rng, false, "fresh");

    // random rewrites under a scope
    sea::BlockOrderScope scope;
    IRRewriter rw(&ctx, &scope);
    const bool wasAcyclic = order.acyclic();
    for (unsigned step = 0; step < 8; ++step) {
      // warm the scope's cache so the rewrite has an order to invalidate
      (void)sea::BlockOrderScope::lookup(&r);
      std::vector<Block *> bs = blocksOf(r);
      Block *b = bs[rng() % bs.size()];
      Operation *term = &b->back();
      const unsigned kind = rng() % 6;
      if (kind == 0 && term->getNumSuccessors() && bs.size() > 1) {
        // retarget one edge in place (any non-entry block)
        Block *nt = bs[1 + rng() % (bs.size() - 1)];
        unsigned i = rng() % term->getNumSuccessors();
        rw.modifyOpInPlace(term, [&] { term->setSuccessor(nt, i); });
        ++retargets;
      } else if (kind == 1 && bs.size() > 2 && !b->isEntryBlock()) {
        // redirect b's uses to another non-entry block unseen, then erase b
        Block *l = bs[1 + rng() % (bs.size() - 1)];
        if (l == b)
          continue;
        b->replaceAllUsesWith(l);
        rw.eraseBlock(b);
        ++silentMerges;
      } else if (kind == 2 && term->getNumSuccessors() == 1) {
        Block *s = term->getSuccessor(0);
        if (s == b || s->isEntryBlock() || !s->getSinglePredecessor())
          continue;
        rw.eraseOp(term);
        rw.mergeBlocks(s, b);
        ++merges;
      } else if (kind == 3) {
        // split b at its start (its ops move on), joined by a br
        Block *tail = rw.splitBlock(b, b->begin());
        rw.setInsertionPointToEnd(b);
        sea::BrOp::create(rw, p.getLoc(), ValueRange{}, tail);
        ++splits;
      } else if (kind == 4 && term->getNumSuccessors()) {
        // a new block (halt) made the target of one edge
        Block *nb = rw.createBlock(&r, r.end());
        sea::HaltOp::create(rw, p.getLoc());
        unsigned i = rng() % term->getNumSuccessors();
        rw.modifyOpInPlace(term, [&] { term->setSuccessor(nb, i); });
        ++newTargets;
      } else if (kind == 5 && bs.size() > 1) {
        // the terminator replaced by a new br to any non-entry block (an
        // inserted branch, not a modified one)
        Block *nt = bs[1 + rng() % (bs.size() - 1)];
        rw.eraseOp(term);
        rw.setInsertionPointToEnd(b);
        sea::BrOp::create(rw, p.getLoc(), ValueRange{}, nt);
        ++newBranches;
      } else {
        continue;
      }
      if (wasAcyclic && hasSelfReach(r))
        ++madeCycles;
      const sea::BlockOrder *o = sea::BlockOrderScope::lookup(&r);
      CHECK(!o == hasSelfReach(r), "scope: an order iff no cycle");
      if (o) {
        ++scopedOrders;
        CHECK(o->validFor(r), "scope: the order is valid after a rewrite");
      }
      compare(r, o, rng, true, "rewritten");
    }
  }
  llvm::outs() << "programs: " << programs << "\n"
               << "acyclic: " << acyclic << "\n"
               << "cyclic: " << cyclic << "\n"
               << "queries: " << queries << "\n"
               << "bounded-queries: " << boundedQueries << "\n"
               << "positive: " << positive << "\n"
               << "retargets: " << retargets << "\n"
               << "silent-merges: " << silentMerges << "\n"
               << "merges: " << merges << "\n"
               << "splits: " << splits << "\n"
               << "new-targets: " << newTargets << "\n"
               << "new-branches: " << newBranches << "\n"
               << "made-cycles: " << madeCycles << "\n"
               << "scoped-orders: " << scopedOrders << "\n"
               << "failures: " << failures << "\n";
  return failures ? 1 : 0;
}
