// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- WtoTest.cpp - the WTO on random CFGs ---------------------*- C++ -*-===//
//
// Plain-main driver (no gtest). Random sea.program CFGs (fixed seed; 2-12
// blocks, br / cond_br / halt, unreachable blocks allowed), and for each:
//   - every block reachable from the entry is in the order once, no other;
//   - every edge u -> v goes forward in the order or is a feedback edge (v
//     heads a component containing u): the definition of a WTO;
//   - Wto::edge agrees with componentContains (exits contain u and not v,
//     entries v and not u, the rest contain both or neither);
//   - the irreducible flag equals a reference independent of the WTO: a
//     DFS from the entry whose retreating edges all target a dominator of
//     their source (the classical characterization of reducibility);
//   - on reducible CFGs, checkAgainstLoopInfo finds no difference (heads,
//     depths and innermost loops equal CFGLoopInfo's);
//   - a second computation gives the same WTO (determinism).
// Both reducible and irreducible CFGs with loops must occur. Prints
// `failures: N`.
//
//===----------------------------------------------------------------------===//

#include "sea/Analysis/Wto.h"
#include "sea/Dialect/Sea/SeaOps.h"

#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/Dominance.h"
#include "mlir/IR/MLIRContext.h"
#include "mlir/Parser/Parser.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/Support/raw_ostream.h"

#include <random>
#include <string>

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

std::string randomProgram(std::mt19937 &rng) {
  unsigned n = 2 + rng() % 11;
  std::string s = "sea.program @p {\n";
  for (unsigned k = 0; k < n; ++k) {
    if (k)
      s += "^b" + std::to_string(k) + ":\n";
    auto target = [&] { return "^b" + std::to_string(1 + rng() % (n - 1)); };
    unsigned kind = rng() % 8; // halt 1/8, br 3/8, cond_br 4/8
    if (k == 0 && kind == 0)
      kind = 1;
    if (kind == 0) {
      s += "  sea.halt\n";
    } else if (kind < 4) {
      s += "  sea.br " + target() + "\n";
    } else {
      s += "  %c" + std::to_string(k) + " = sea.nondet \"c\" [" +
           std::to_string(k) + "] : i1\n";
      s += "  sea.cond_br %c" + std::to_string(k) + ", " + target() + ", " +
           target() + "\n";
    }
  }
  return s + "}\n";
}

/// Reducibility without the WTO: in a DFS from the entry, every edge to a
/// block on the DFS stack targets a dominator of its source.
bool reducibleByDominance(Region &r) {
  llvm::DominatorTreeBase<Block, false> dt;
  dt.recalculate(r);
  llvm::DenseMap<Block *, int> state; // 1: on the stack, 2: done
  SmallVector<std::pair<Block *, unsigned>> stack{{&r.front(), 0}};
  state[&r.front()] = 1;
  while (!stack.empty()) {
    auto &[b, i] = stack.back();
    if (i < b->getNumSuccessors()) {
      Block *s = b->getSuccessor(i++);
      int &st = state[s];
      if (st == 1 && !dt.dominates(s, b))
        return false;
      if (st == 0) {
        st = 1;
        stack.push_back({s, 0});
      }
      continue;
    }
    state[b] = 2;
    stack.pop_back();
  }
  return true;
}

llvm::DenseSet<Block *> reachable(Region &r) {
  llvm::DenseSet<Block *> seen{&r.front()};
  SmallVector<Block *> work{&r.front()};
  while (!work.empty()) {
    Block *b = work.pop_back_val();
    for (Block *s : b->getSuccessors())
      if (seen.insert(s).second)
        work.push_back(s);
  }
  return seen;
}

std::string blockName(Region &r, Block *b) {
  unsigned i = 0;
  for (Block &x : r) {
    if (&x == b)
      return "^b" + std::to_string(i);
    ++i;
  }
  return "?";
}

} // namespace

int main() {
  MLIRContext ctx;
  ctx.loadDialect<sea::SeaDialect>();
  std::mt19937 rng(20261201);
  unsigned reducibleLoops = 0, irreducible = 0, programs = 0;
  for (unsigned t = 0; t < 3000; ++t) {
    std::string text = randomProgram(rng);
    OwningOpRef<ModuleOp> m = parseSourceString<ModuleOp>(text, &ctx);
    if (!m) {
      llvm::errs() << "FAIL: parse\n" << text;
      return 1;
    }
    ++programs;
    sea::ProgramOp p = *m->getOps<sea::ProgramOp>().begin();
    Region &r = p.getBody();
    auto name = [&](Block *b) { return blockName(r, b); };
    sea::Wto wto(r);
    std::string ctxt = "\n" + text + "wto: " + wto.str(name);

    llvm::DenseSet<Block *> reach = reachable(r);
    CHECK(wto.order().size() == reach.size(), "order size" << ctxt);
    llvm::DenseSet<Block *> inOrder;
    for (Block *b : wto.order()) {
      CHECK(reach.count(b), "unreachable block in order" << ctxt);
      CHECK(inOrder.insert(b).second, "block twice in order" << ctxt);
    }

    for (Block *u : wto.order())
      for (Block *v : u->getSuccessors()) {
        bool fwd = wto.position(v) > wto.position(u);
        CHECK(fwd || wto.isFeedback(u, v),
              "backward edge " << name(u) << "->" << name(v) << ctxt);
        sea::WtoEdge e = wto.edge(u, v);
        for (unsigned c : e.exits)
          CHECK(wto.componentContains(c, u) && !wto.componentContains(c, v),
                "exit" << ctxt);
        for (unsigned c : e.entries)
          CHECK(!wto.componentContains(c, u) && wto.componentContains(c, v),
                "entry" << ctxt);
        CHECK(wto.depth(u) - e.exits.size() == wto.depth(v) - e.entries.size(),
              "common components" << ctxt);
        CHECK(e.feedback.has_value() == wto.isFeedback(u, v),
              "feedback" << ctxt);
      }

    bool reducible = reducibleByDominance(r);
    CHECK(reducible == !wto.isIrreducible(),
          "irreducible flag, reference reducible=" << reducible << ctxt);
    if (reducible && !wto.isIrreducible()) {
      std::string diff = sea::checkAgainstLoopInfo(wto, r, name);
      CHECK(diff.empty(), "CFGLoopInfo: " << diff << ctxt);
      if (wto.numComponents())
        ++reducibleLoops;
    }
    if (!reducible)
      ++irreducible;

    sea::Wto again(r);
    CHECK(again.str(name) == wto.str(name), "determinism" << ctxt);
  }
  CHECK(reducibleLoops > 100, "too few reducible CFGs with loops");
  CHECK(irreducible > 100, "too few irreducible CFGs");
  llvm::outs() << "programs: " << programs
               << "\nreducible-with-loops: " << reducibleLoops
               << "\nirreducible: " << irreducible << "\nfailures: " << failures
               << "\n";
  return failures != 0;
}
