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
//  - determinism: two runs give the same Expr, also when the candidates of
//    a node are costed in reverse order (exploration leaves no trace in the
//    result);
//  - planted errors: a cost that is not additive (it reads fanout) makes
//    the shadow build's gain wrong, and the whole recount stops the run
//    with arena.gain; a policy that chooses a step that does not lower the
//    potential (the termination argument) is stopped with arena.scheduler.
// Every run has a fire limit (arena.rw-limit): a policy that does not
// terminate fails instead of hanging.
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

#include <algorithm>
#include <csignal>
#include <fcntl.h>
#include <memory>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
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

/// a fire limit far above any terminating run (arena.rw-limit)
uint64_t fireLimit(const Arena &A) {
  return 100 * uint64_t(A.size()) + 1000000;
}

/// DagScheduler with the candidates of a node costed in reverse order: it
/// costs all of them and then decides as DagScheduler would have on the
/// forward order (the prefix its enough() stops at)
class ReversedDag final : public rw::Scheduler {
  rw::DagScheduler m_d;

public:
  void start(const Arena &A) override { m_d.start(A); }
  NodeId next(const Arena &A) override { return m_d.next(A); }
  void candidates(const Arena &A, const rw::RuleSet &rules, NodeId n,
                  llvm::SmallVectorImpl<unsigned> &out) override {
    m_d.candidates(A, rules, n, out);
    std::reverse(out.begin(), out.end());
  }
  bool accept(const Arena &, const rw::RuleDef &, const rw::Candidate &,
              NodeId) override {
    return false;
  }
  void normal(const Arena &A, NodeId n) override { m_d.normal(A, n); }
  void added(const Arena &A, NodeId n) override { m_d.added(A, n); }
  void woken(const Arena &A, NodeId n) override { m_d.woken(A, n); }
  void fanoutDropped(const Arena &A, NodeId n) override {
    m_d.fanoutDropped(A, n);
  }
  bool costs() const override { return true; }
  int choose(const Arena &A, const rw::RuleSet &rules,
             llvm::ArrayRef<rw::CandidateView> cands) override {
    std::vector<rw::CandidateView> fwd(cands.rbegin(), cands.rend());
    size_t k = fwd.size();
    for (size_t i = 1; i <= fwd.size(); ++i)
      if (m_d.enough(A, rules, llvm::ArrayRef(fwd).take_front(i))) {
        k = i;
        break;
      }
    const int i = m_d.choose(A, rules, llvm::ArrayRef(fwd).take_front(k));
    return i < 0 ? -1 : int(cands.size()) - 1 - i;
  }
  bool wantsGroups() const override { return true; }
  void chooseGroups(const Arena &A, const rw::RuleSet &rules,
                    llvm::ArrayRef<rw::CandidateView> groups,
                    llvm::SmallVectorImpl<unsigned> &out) override {
    m_d.chooseGroups(A, rules, groups, out);
  }
  bool admit(const Arena &A, const rw::RuleSet &rules,
             const rw::CandidateView &c) override {
    return m_d.admit(A, rules, c);
  }
};

/// adderCost plus the node's fanout: not additive over a DAG (a step
/// changes the cost of nodes it does not touch)
uint64_t fanoutCost(const Arena &A, NodeId n) {
  return rw::adderCost(A, n) + A.fanout(n);
}

Run runPolicy(ExprFactory &f, const Expr &root, rw::Policy p, bool again,
              bool reversed = false, rw::NodeCost cost = rw::adderCost) {
  Run r;
  Arena A;
  A.setParanoid(true);
  ExprBridge B(A, f);
  B.importRoot(root);
  r.costBefore = rw::coneCost(A, rw::adderCost);
  {
    std::unique_ptr<rw::Scheduler> sched;
    if (reversed)
      sched = std::make_unique<ReversedDag>();
    else
      sched = rw::makeScheduler(p);
    rw::Rewriter R(A, rw::rulesFor(p), *sched);
    R.machine().setSortResolver([&](NodeId n) { return B.resolveSort(n); });
    R.setCost(cost);
    R.setFireLimit(fireLimit(A));
    R.setCheckGain(true); // stops with arena.gain / arena.potential
    R.run();
    r.stats = R.stats();
  }
  VERIFY(A);
  r.costAfter = rw::coneCost(A, rw::adderCost);
  if (again) {
    auto sched = rw::makeScheduler(p);
    rw::Rewriter R(A, rw::rulesFor(p), *sched);
    R.machine().setSortResolver([&](NodeId n) { return B.resolveSort(n); });
    R.setFireLimit(fireLimit(A));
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
  R.setFireLimit(fireLimit(A));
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
    Run c = runPolicy(f, root, rw::Policy::Dag, false, /*reversed=*/true);
    CHECK(a.out == c.out,
          fam << ": costing the candidates in reverse order changed the "
                 "result");
  }
  llvm::outs() << "test: determinism ok\n";
}

/// runs \p fn in a child process; true if it aborted with \p kind on its
/// stderr
bool abortsWith(void (*fn)(), const char *kind) {
  llvm::outs().flush();
  llvm::errs().flush();
  int fds[2];
  if (pipe(fds) != 0)
    return false;
  pid_t pid = fork();
  if (pid == 0) {
    close(fds[0]);
    dup2(fds[1], 2);
    fn();
    _exit(0);
  }
  close(fds[1]);
  std::string err;
  char buf[512];
  for (ssize_t k; (k = read(fds[0], buf, sizeof buf)) > 0;)
    err.append(buf, size_t(k));
  close(fds[0]);
  int st = 0;
  if (pid < 0 || waitpid(pid, &st, 0) != pid)
    return false;
  return WIFSIGNALED(st) && WTERMSIG(st) == SIGABRT &&
         err.find(kind) != std::string::npos;
}

void plantedNonAdditiveCost() {
  ExprFactory f;
  Expr root = family(f, "enabler", 4);
  runPolicy(f, root, rw::Policy::Dag, false, false, fanoutCost);
}

/// DagScheduler that takes the first costed candidate, admissible or not
class Greedy final : public rw::Scheduler {
  rw::DagScheduler m_d;

public:
  void start(const Arena &A) override { m_d.start(A); }
  NodeId next(const Arena &A) override { return m_d.next(A); }
  void candidates(const Arena &A, const rw::RuleSet &rules, NodeId n,
                  llvm::SmallVectorImpl<unsigned> &out) override {
    m_d.candidates(A, rules, n, out);
  }
  bool accept(const Arena &, const rw::RuleDef &, const rw::Candidate &,
              NodeId) override {
    return false;
  }
  void normal(const Arena &A, NodeId n) override { m_d.normal(A, n); }
  void added(const Arena &A, NodeId n) override { m_d.added(A, n); }
  void woken(const Arena &A, NodeId n) override { m_d.woken(A, n); }
  bool costs() const override { return true; }
  int choose(const Arena &, const rw::RuleSet &,
             llvm::ArrayRef<rw::CandidateView>) override {
    return 0;
  }
};

void plantedGreedyPolicy() {
  // fan: flattening the shared sum into a user raises the cost
  ExprFactory f;
  Expr root = family(f, "fan", 4);
  Arena A;
  ExprBridge B(A, f);
  B.importRoot(root);
  Greedy sched;
  rw::Rewriter R(A, rw::bvSliceDag(), sched);
  R.machine().setSortResolver([&](NodeId n) { return B.resolveSort(n); });
  R.setFireLimit(fireLimit(A));
  R.run();
}

void testPlanted() {
  CHECK(abortsWith(plantedNonAdditiveCost, "[arena.gain]"),
        "a non-additive cost is not caught by the gain check");
  CHECK(abortsWith(plantedGreedyPolicy, "[arena.scheduler]"),
        "a step that does not lower the potential is committed");
  llvm::outs() << "test: planted ok\n";
}

} // namespace

int main() {
  testFamilies();
  testFanout();
  testGroups();
  testDeterminism();
  testPlanted();
  llvm::outs() << "failures: " << failures << "\n";
  return failures ? 1 : 0;
}
