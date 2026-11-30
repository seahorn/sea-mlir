// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- DagTest.cpp - the DAG-aware policy over the arena rule engine ------===//
//
// Plain-main driver (no gtest), run by test/Expr/arena-dag.test
// (docs/design/Arena.md, "P4a: DAG-aware scheduler"):
//  - families: on every synthetic family the DAG-aware policy's firings
//    have gains that a whole recount of the query's cost confirms
//    (Rewriter::setCheckGain), the gains add up to the cost change, the
//    cost never rises, no never-raises rule has a negative gain, and the
//    result is a fixpoint of the policy;
//  - fanout: a sum that becomes private (its other user dies) is opened by
//    its remaining user (the fanout event wakes it);
//  - groups: common-pair extraction lowers the cost below input and port;
//  - determinism: two runs give the same Expr (exploration leaves no trace
//    in the result).
//
//===----------------------------------------------------------------------===//

#include "sea/Expr/Arena/Arena.hh"
#include "sea/Expr/Arena/DagScheduler.hh"
#include "sea/Expr/Arena/ExprBridge.hh"
#include "sea/Expr/Arena/Machine.hh"
#include "sea/Expr/DagFamilies.hh"
#include "sea/Expr/Expr.hh"
#include "sea/Expr/RewriteFamilies.hh"
#include <boost/functional/hash.hpp>

#include "llvm/Support/raw_ostream.h"

#include <string>
#include <vector>

using namespace expr;
using namespace expr::arena;

namespace {

unsigned failures = 0;

#define CHECK(cond, msg)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      ++failures;                                                              \
      llvm::errs() << "FAIL: " << msg << " [" #cond "] (line " << __LINE__     \
                   << ")\n";                                                   \
    }                                                                          \
  } while (0)

#define VERIFY(A)                                                              \
  do {                                                                         \
    std::string v_ = (A).verify();                                             \
    CHECK(v_.empty(), "verify: " << v_);                                       \
  } while (0)

Expr family(ExprFactory &f, const std::string &name, unsigned n) {
  Expr e = rwbench::families::make(f, name, n);
  return e ? e : rwbench::dag::make(f, name, n);
}

struct Run {
  uint64_t costBefore = 0, costAfter = 0;
  rw::RewriteStats stats;
  uint64_t againFired = 0;
  Expr out;
};

Run runPolicy(ExprFactory &f, const Expr &root, rw::Policy p, bool again) {
  Run r;
  Arena A;
  A.setParanoid(true);
  ExprBridge B(A, f);
  B.importRoot(root);
  r.costBefore = rw::coneCost(A, rw::adderCost);
  {
    auto sched = rw::makeScheduler(p);
    rw::Rewriter R(A, rw::rulesFor(p), *sched);
    R.machine().setSortResolver([&](NodeId n) { return B.resolveSort(n); });
    R.setCheckGain(true); // stops with arena.gain on a disagreement
    R.run();
    r.stats = R.stats();
  }
  VERIFY(A);
  r.costAfter = rw::coneCost(A, rw::adderCost);
  if (again) {
    auto sched = rw::makeScheduler(p);
    rw::Rewriter R(A, rw::rulesFor(p), *sched);
    R.machine().setSortResolver([&](NodeId n) { return B.resolveSort(n); });
    R.run();
    r.againFired = R.stats().fired;
  }
  r.out = B.exportRoots().front();
  return r;
}

void testFamilies() {
  for (const char *fam :
       {"fan", "fan-use", "prefix", "overlap", "enabler", "enabler-partial",
        "neutral", "sum-chain", "sum-dag", "mixed", "bool", "bytes", "ac"}) {
    ExprFactory f;
    Expr root = family(f, fam, 30);
    Run d = runPolicy(f, root, rw::Policy::Dag, true);
    CHECK(d.stats.gainChecks == d.stats.fired,
          fam << ": every firing's gain recounted");
    CHECK(int64_t(d.costBefore) - int64_t(d.costAfter) == d.stats.gainTotal,
          fam << ": the gains add up to the cost change (" << d.stats.gainTotal
              << " vs " << d.costBefore << " -> " << d.costAfter << ")");
    CHECK(d.costAfter <= d.costBefore,
          fam << ": the DAG-aware policy raised the cost " << d.costBefore
              << " -> " << d.costAfter);
    for (const auto &[rule, n] : d.stats.perRuleNegative)
      CHECK(false, fam << ": never-raises rule " << rule << " had a negative "
                       << "gain " << n << " times");
    CHECK(d.againFired == 0, fam << ": not a fixpoint of the policy ("
                                 << d.againFired << " firings)");
    // the port policy's gains are recounted as well
    Run p = runPolicy(f, root, rw::Policy::Port, false);
    CHECK(int64_t(p.costBefore) - int64_t(p.costAfter) == p.stats.gainTotal,
          fam << ": port gains add up");
    CHECK(d.costAfter <= p.costAfter, fam << ": DAG-aware cost " << d.costAfter
                                          << " above port's " << p.costAfter);
  }
  llvm::outs() << "test: families ok\n";
}

// s = x1 + x2 is used by p = s + y and by q = s - s; q folds to 0 and dies,
// s is private to p now, and the fanout event wakes p, which opens s.
void testFanout() {
  Arena A;
  A.setParanoid(true);
  NodeId x1 = A.mk(Op::Atom, Sort::bv(8), 0, {});
  NodeId x2 = A.mk(Op::Atom, Sort::bv(8), 1, {});
  NodeId y = A.mk(Op::Atom, Sort::bv(8), 2, {});
  NodeId z = A.mk(Op::Atom, Sort::bv(8), 3, {});
  NodeId s = A.mkApp(Op::BAdd, {x1, x2});
  NodeId p = A.mkApp(Op::BAdd, {s, y});
  NodeId q = A.mkApp(Op::BSub, {s, s});
  A.addRoot(A.mkApp(Op::BUlt, {p, z}));
  A.addRoot(A.mkApp(Op::BUlt, {q, z}));
  rw::DagScheduler sched;
  rw::Rewriter R(A, rw::bvSliceDag(), sched);
  R.setCheckGain(true);
  R.run();
  VERIFY(A);
  NodeId p2 = A.find(p);
  CHECK(p2.valid() && A.op(p2) == Op::BAdd && A.arity(p2) == 3,
        "p opens the sum that became private");
  CHECK(R.stats().fanoutEvents > 0, "a fanout event was reported");
  CHECK(R.stats().perRule.count("add.private") ||
            R.stats().perRule.count("add.normalize"),
        "an add rule opened s");
  llvm::outs() << "test: fanout ok\n";
}

void testGroups() {
  ExprFactory f;
  Expr root = family(f, "overlap", 3);
  Run d = runPolicy(f, root, rw::Policy::Dag, true);
  Run p = runPolicy(f, root, rw::Policy::Port, false);
  CHECK(d.stats.groupsFired > 0, "a group fired");
  CHECK(d.costAfter < d.costBefore && d.costAfter < p.costAfter,
        "overlap: below input and port (" << d.costAfter << ", " << d.costBefore
                                          << ", " << p.costAfter << ")");
  llvm::outs() << "test: groups ok\n";
}

void testDeterminism() {
  for (const char *fam : {"overlap", "enabler", "sum-dag", "mixed"}) {
    ExprFactory f;
    Expr root = family(f, fam, 25);
    Run a = runPolicy(f, root, rw::Policy::Dag, false);
    Run b = runPolicy(f, root, rw::Policy::Dag, false);
    CHECK(a.out == b.out, fam << ": two DAG-aware runs differ");
  }
  llvm::outs() << "test: determinism ok\n";
}

} // namespace

int main() {
  testFamilies();
  testFanout();
  testGroups();
  testDeterminism();
  llvm::outs() << "failures: " << failures << "\n";
  return failures ? 1 : 0;
}
