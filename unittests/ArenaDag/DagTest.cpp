// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- DagTest.cpp - the DAG-aware policy over the arena rule engine ------===//
//
// Plain-main driver (no gtest), run by test/Expr/arena-dag.test
// (docs/design/Arena.md, "DAG-aware scheduler"):
//  - families: on every synthetic family the DAG-aware policy's firings
//    have gains that a whole recount of the query's cost confirms
//    (Rewriter::setCheckGain), the gains add up to the cost change, the
//    cost never rises, no never-raises rule has a negative gain, and the
//    result is a fixpoint of the policy;
//  - fanout: a sum that becomes private (its other user dies) is opened by
//    its remaining user (the fanout event wakes it);
//  - private costed: the private AC variants are costed only at a node with a
//    shared argument of its operator;
//  - groups: common-pair extraction lowers the cost below input and port;
//  - partial users: an mffc.users group over some of a shared sum's users
//    pays through a new sum they share, although the shared sum stays;
//  - determinism: two runs give the same Expr, also when the candidates of
//    a node are costed in reverse order (exploration leaves no trace in the
//    result);
//  - estimates (docs/design/Arena.md, "Dry-run estimators"): with the
//    estimators the policy takes the same steps (the same log and Expr) as
//    with every candidate built, builds fewer nodes, and the check mode,
//    which builds every estimated candidate, finds every estimate equal to
//    its shadow build; mffc.users probes are reused across group phases
//    and the check mode's recomputation agrees; a planted shape cost that
//    differs from the node cost is caught (arena.estimate);
//  - revisit: a node whose candidates were rejected is tried again when a
//    later step makes a node its candidate would make; on a case built for
//    it the output is then a fixpoint under re-import (it is not without);
//  - fanout revisit: ... and when the fanout of a node its candidate's
//    costing read changes so that the costing may differ (a sum the step
//    would reuse becomes shared); on a case built for it the output is then
//    a fixpoint under re-import (it is not without);
//  - lookahead (docs/design/Arena.md, "Lookahead"): a step rejected alone
//    is taken with the follow-ups its rule enables at the users of its
//    root, when they pay together; on the chain family the DAG-aware cost
//    is then the port's (above it without lookahead);
//  - lookahead replay: a chosen joint step whose commit would not add up
//    to its view (its replay in the commit's order disagrees) is not
//    committed: the candidate's own view takes its place;
//  - queue: ties by id pop the nodes in the order of (rank, id), as a
//    plain heap does, with ids queued out of order, twice, and at a rank a
//    patch raised since; on a deep chain the queue's work is linear in the
//    nodes (words of the rank bitmap visited, not time);
//  - deep open (docs/design/Arena.md, "Deferral of AC chains"): the opened
//    nodes die with the root below a private argument, not below a shared
//    one;
//  - term ties: with rank ties broken by the term order the DAG-aware
//    output does not depend on the order of a family's conjuncts (with ties
//    by id it does, on one family at least);
//  - gates: no never-raises rule has a negative gain on a redex below shared
//    arguments, the rules that have one are cost-gated, and a planted wrong
//    label is stopped with arena.gate;
//  - planted errors: a cost that is not additive (it reads fanout) makes
//    the shadow build's gain wrong, and the whole recount stops the run
//    with arena.gain; a policy that chooses a step that does not lower the
//    potential (the termination argument) is stopped with arena.scheduler.
// Every run has a fire limit (arena.rw-limit): a policy that does not
// terminate fails instead of hanging.
//
//===----------------------------------------------------------------------===//

#include "sea/Expr/Arena/Arena.hh"
#include "sea/Expr/Arena/ArenaCompare.hh"
#include "sea/Expr/Arena/ArenaLog.hh"
#include "sea/Expr/Arena/DagScheduler.hh"
#include "sea/Expr/Arena/ExprBridge.hh"
#include "sea/Expr/Arena/Machine.hh"
#include "sea/Expr/DagFamilies.hh"
#include "sea/Expr/Expr.hh"
#include "sea/Expr/RewriteFamilies.hh"
#include <boost/functional/hash.hpp>

#include "llvm/Support/JSON.h"
#include "llvm/Support/raw_ostream.h"

#include <algorithm>
#include <csignal>
#include <fcntl.h>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

using namespace expr;
using namespace expr::arena;

namespace {

unsigned failures = 0;

constexpr Rule kQueueTest{"test"};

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

bool abortsWith(void (*fn)(), const char *kind);

Expr family(ExprFactory &f, const std::string &name, unsigned n) {
  Expr e = rwbench::families::make(f, name, n);
  return e ? e : rwbench::dag::make(f, name, n);
}

struct Run {
  uint64_t costBefore = 0, costAfter = 0;
  rw::RewriteStats stats;
  uint64_t againFired = 0;
  uint64_t reimportFired = 0; ///< a run on the output in a fresh arena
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
              bool reversed = false, rw::NodeCost cost = rw::adderCost,
              const rw::Budgets &budgets = rw::Budgets()) {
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
    R.setBudgets(budgets);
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
  if (again) {
    Arena C;
    ExprBridge D(C, f);
    D.importRoot(r.out);
    auto sched = rw::makeScheduler(p);
    rw::Rewriter R(C, rw::rulesFor(p), *sched);
    R.machine().setSortResolver([&](NodeId n) { return D.resolveSort(n); });
    R.setCost(cost);
    R.setBudgets(budgets);
    R.setFireLimit(fireLimit(C));
    R.run();
    r.reimportFired = R.stats().fired;
  }
  return r;
}

void testFamilies() {
  for (const char *fam :
       {"fan", "fan-use", "prefix", "overlap", "enabler", "enabler-partial",
        "neutral", "users", "chain", "sum-chain", "sum-dag", "mixed", "bool",
        "bytes", "ac"}) {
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
    CHECK(d.reimportFired == 0, fam << ": not a fixpoint under re-import ("
                                    << d.reimportFired << " firings)");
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

// The private AC variants are costed only at a node with a shared argument
// of its operator: elsewhere they open what the full rule opens. Per
// operator: n1 = op(op(x1, x2), y) with a private argument (the full rule
// fires, the private one is not costed), and n2 = op(op(x3, x4), op(x5, x6),
// y) with the first argument shared and the second private (the private
// variant opens the second).
void testPrivateCosted() {
  struct Case {
    Op op;
    const char *priv;
  };
  for (const Case &k :
       {Case{Op::BAdd, "add.private"}, Case{Op::BMul, "bv.ac.private"},
        Case{Op::BAnd, "bv.ac.private"}, Case{Op::BOr, "bv.ac.private"},
        Case{Op::BXor, "bv.ac.private"}, Case{Op::And, "bool.private"},
        Case{Op::Or, "bool.private"}})
    for (bool shared : {false, true}) {
      const bool isBool = k.op == Op::And || k.op == Op::Or;
      const Sort srt = isBool ? Sort::boolean() : Sort::bv(8);
      Arena A;
      A.setParanoid(true);
      auto atom = [&](uint64_t i) { return A.mk(Op::Atom, srt, i, {}); };
      const NodeId y = atom(0), z = atom(1);
      const NodeId a = A.mkApp(k.op, {atom(2), atom(3)}),
                   b = A.mkApp(k.op, {atom(4), atom(5)});
      const NodeId n =
          shared ? A.mkApp(k.op, {a, b, y}) : A.mkApp(k.op, {b, y});
      A.addRoot(A.mkApp(Op::Eq, {n, z}));
      if (shared)
        A.addRoot(A.mkApp(Op::Eq, {a, atom(6)}));
      rw::DagScheduler sched;
      rw::Rewriter R(A, rw::bvSliceDag(), sched);
      R.setCheckGain(true);
      R.setFireLimit(fireLimit(A));
      R.run();
      VERIFY(A);
      const rw::RewriteStats &st = R.stats();
      uint64_t costed = 0;
      for (auto *m :
           {&st.perRuleEstimated, &st.perRuleBound, &st.perRuleFallback})
        if (auto it = m->find(k.priv); it != m->end())
          costed += it->second;
      const NodeId n2 = A.find(n);
      if (shared) {
        CHECK(st.perRule.count(k.priv) && n2.valid() && A.op(n2) == k.op &&
                  A.arity(n2) == 4,
              opInfo(k.op).name << ": the private variant opens the private "
                                   "argument beside a shared one");
      } else {
        CHECK(costed == 0, opInfo(k.op).name
                               << ": the private variant is costed without a "
                                  "shared argument ("
                               << costed << " times)");
        CHECK(n2.valid() && A.op(n2) == k.op && A.arity(n2) == 3,
              opInfo(k.op).name << ": the full rule opens the argument");
      }
    }
  llvm::outs() << "test: private costed ok\n";
}

// bv.eq.linear-deep, flat equation over the leaf budget: the short cut must
// not take it (the general path counts the budget); in check mode a wrong
// short cut stops with arena.eq-deep.
void testEqLeafBudget() {
  Arena A;
  A.setParanoid(true);
  rw::Budgets bud;
  std::vector<NodeId> xs;
  for (size_t i = 0; i < bud.eqLeaves + 6; ++i)
    xs.push_back(A.mk(Op::Atom, Sort::bv(8), i, {}));
  NodeId z = A.mk(Op::Atom, Sort::bv(8), xs.size(), {});
  NodeId s = A.mkApp(Op::BAdd, xs);
  A.addRoot(A.mkApp(Op::Eq, {s, z}));
  rw::DagScheduler sched;
  rw::Rewriter R(A, rw::bvSliceDag(), sched);
  R.setBudgets(bud);
  R.setCheckGain(true);
  R.setFireLimit(fireLimit(A));
  R.run();
  VERIFY(A);
  llvm::outs() << "test: eq-leaf-budget ok\n";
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

/// the equation shape of the users family, alone: s = m + n + 6 used by
/// eq(s, n + a + 5) and eq(s, n + b + 5), the right-hand sums also under
/// opaque roots. No step but the mffc.users group lowers the cost; the run
/// uses \p cost.
rw::RewriteStats runEqUsers(rw::NodeCost cost) {
  Arena A;
  A.setParanoid(true);
  auto atom = [&](uint64_t i) { return A.mk(Op::Atom, Sort::bv(8), i, {}); };
  auto num = [&](long v) { return A.mkNum(mpz_class(v), 8); };
  NodeId m = atom(0), n = atom(1), a = atom(2), b = atom(3), z = atom(4);
  // the sums' arguments in the term order, the numeral last: no re-sort
  auto sum = [&](NodeId x, NodeId y, long k) {
    if (A.termLess(y, x))
      std::swap(x, y);
    return A.mkApp(Op::BAdd, {x, y, num(k)});
  };
  NodeId s = sum(m, n, 6);
  NodeId ra = sum(n, a, 5);
  NodeId rb = sum(n, b, 5);
  A.addRoot(A.mkApp(Op::Eq, {s, ra}));
  A.addRoot(A.mkApp(Op::Eq, {s, rb}));
  A.addRoot(A.mkApp(Op::BUlt, {ra, z}));
  A.addRoot(A.mkApp(Op::BUlt, {rb, z}));
  rw::DagScheduler sched;
  rw::Rewriter R(A, rw::bvSliceDag(), sched);
  R.setCost(cost);
  R.setCheckGain(true);
  R.setFireLimit(fireLimit(A));
  R.run();
  VERIFY(A);
  return R.stats();
}

// mffc.users: on the users family every rewrite of a user of a shared sum
// raises the cost alone; only all users together free the sum. Without the
// group (budget groupUsers = 0: no shared sum proposes one) the DAG-aware
// result stays above the port's; with it, it is at or below.
void testUsersGroups() {
  ExprFactory f;
  Expr root = family(f, "users", 4);
  Run d = runPolicy(f, root, rw::Policy::Dag, true);
  rw::Budgets off;
  off.groupUsers = 0;
  Run o = runPolicy(f, root, rw::Policy::Dag, false, false, rw::adderCost, off);
  Run p = runPolicy(f, root, rw::Policy::Port, false);
  CHECK(d.stats.perGroup.count("mffc.users") &&
            d.stats.perGroup.at("mffc.users") > 0,
        "users: an mffc.users group fired");
  CHECK(!o.stats.perGroup.count("mffc.users"), "users: groupUsers = 0 is off");
  CHECK(o.costAfter > p.costAfter, "users: without the group, above port ("
                                       << o.costAfter << " vs " << p.costAfter
                                       << ")");
  CHECK(d.costAfter <= p.costAfter && d.costAfter < o.costAfter,
        "users: with the group, at or below port and below no group ("
            << d.costAfter << ", " << p.costAfter << ", " << o.costAfter
            << ")");
  CHECK(d.stats.perRule.count("bv.eq.linear") &&
            d.stats.perRule.count("add.normalize"),
        "users: the group's steps are logged as the members' rules");
  // alone, the equations change only through the group, and the first
  // firing is the group's (so the planted cost below is caught there)
  rw::RewriteStats e = runEqUsers(rw::adderCost);
  CHECK(e.groupsFired == 1 && e.perGroup.count("mffc.users") &&
            e.gainTotal > 0 && e.gainChecks == e.fired,
        "eq users: one mffc.users group of positive gain, recounted ("
            << e.groupsFired << " groups, gain " << e.gainTotal << ")");
  CHECK(e.perRule.count("bv.eq.linear") && e.perRule.at("bv.eq.linear") == 2,
        "eq users: both equations rewritten by bv.eq.linear");
  llvm::outs() << "test: users groups ok\n";
}

// mffc.users: a user of the shared sum that lies in the cone of another
// user stays out of the proposal (the other's replacement is built over it).
// s = m + n + 6 has three equation users; u1 = (s = n + a + 5) is also in
// the cone of u2 = (s = n + ite(u1, x, y) + 5), through the ite.
void testUsersNested() {
  Arena A;
  A.setParanoid(true);
  auto atom = [&](uint64_t i) { return A.mk(Op::Atom, Sort::bv(8), i, {}); };
  auto num = [&](long v) { return A.mkNum(mpz_class(v), 8); };
  NodeId m = atom(0), n = atom(1), a = atom(2), b = atom(3), x = atom(4),
         y = atom(5);
  NodeId s = A.mkApp(Op::BAdd, {m, n, num(6)});
  NodeId ra = A.mkApp(Op::BAdd, {n, a, num(5)});
  NodeId u1 = A.mkApp(Op::Eq, {s, ra});
  NodeId rc = A.mkApp(Op::BAdd, {n, A.mkApp(Op::Ite, {u1, x, y}), num(5)});
  NodeId u2 = A.mkApp(Op::Eq, {s, rc});
  NodeId rb = A.mkApp(Op::BAdd, {n, b, num(5)});
  NodeId u3 = A.mkApp(Op::Eq, {s, rb});
  A.addRoot(u2);
  A.addRoot(u3);
  CHECK(A.fanout(s) == 3, "nested users: s has three users");
  rw::DagScheduler sched;
  rw::Rewriter R(A, rw::bvSliceDag(), sched);
  std::vector<rw::GroupCandidate> gs;
  R.proposeUsers(gs);
  CHECK(gs.size() == 1,
        "nested users: one group proposed (" << gs.size() << ")");
  if (gs.size() == 1) {
    auto has = [&](NodeId r) {
      return std::find(gs[0].roots.begin(), gs[0].roots.end(), r) !=
             gs[0].roots.end();
    };
    CHECK(gs[0].roots.size() == 2 && has(u2) && has(u3) && !has(u1),
          "nested users: the root in the cone of another is excluded");
  }
  llvm::outs() << "test: users nested ok\n";
}

// mffc.users: a group over some of the users of the shared sum can pay
// although the sum stays. s = m + n + 6 has an opaque user and three
// equations s = p_i + q_i + 5. bv.eq.linear makes each m + n + 1 = p_i + q_i:
// alone it frees 2w and makes 3w, but the three share the new m + n + 1, so
// together they free 6w and make 5w. The search must not stop at the user
// without a step.
void testUsersPartial() {
  Arena A;
  A.setParanoid(true);
  auto atom = [&](uint64_t i) { return A.mk(Op::Atom, Sort::bv(8), i, {}); };
  auto num = [&](long v) { return A.mkNum(mpz_class(v), 8); };
  auto sum = [&](NodeId x, NodeId y, long k) {
    if (A.termLess(y, x))
      std::swap(x, y);
    return A.mkApp(Op::BAdd, {x, y, num(k)});
  };
  const NodeId s = sum(atom(0), atom(1), 6);
  for (uint64_t i = 0; i < 3; ++i)
    A.addRoot(A.mkApp(Op::Eq, {s, sum(atom(2 + 2 * i), atom(3 + 2 * i), 5)}));
  A.addRoot(A.mkApp(Op::BUlt, {s, atom(8)}));
  CHECK(A.fanout(s) == 4, "partial users: s has four users");
  const uint64_t before = rw::coneCost(A, rw::adderCost);
  rw::DagScheduler sched;
  rw::Rewriter R(A, rw::bvSliceDag(), sched);
  R.setCheckGain(true);
  R.setFireLimit(fireLimit(A));
  R.run();
  VERIFY(A);
  CHECK(R.stats().perGroup.count("mffc.users") &&
            R.stats().perRule.count("bv.eq.linear") &&
            R.stats().perRule.at("bv.eq.linear") == 3,
        "partial users: the three equations go as an mffc.users group");
  const uint64_t after = rw::coneCost(A, rw::adderCost);
  CHECK(after + 8 <= before, "partial users: the group gains a sum or more ("
                                 << before << " -> " << after << ")");
  llvm::outs() << "test: users partial ok\n";
}

/// one DAG-aware run, check mode off: its stats, the nodes it made, the
/// log text and the exported roots
struct EstRun {
  rw::RewriteStats stats;
  uint64_t made = 0;
  std::string log;
  Expr out;
};
EstRun runEstimates(ExprFactory &f, const Expr &root, bool estimates,
                    bool check = false, rw::ShapeCost shape = nullptr) {
  EstRun r;
  Arena A;
  ExprBridge B(A, f);
  std::string text;
  llvm::raw_string_ostream os(text);
  ArenaLog log(os);
  log.setNames(&B);
  A.setLog(&log);
  B.importRoot(root);
  const uint64_t made0 = A.stats().made;
  rw::DagScheduler sched;
  rw::Rewriter R(A, rw::bvSliceDag(), sched);
  R.machine().setSortResolver([&](NodeId n) { return B.resolveSort(n); });
  if (shape)
    R.setCost(rw::adderCost, shape);
  R.setEstimates(estimates);
  R.setCheckGain(check);
  R.setFireLimit(fireLimit(A));
  R.run();
  A.setLog(nullptr);
  r.stats = R.stats();
  r.made = A.stats().made - made0;
  r.log = os.str();
  r.out = B.exportRoots().front();
  return r;
}

/// node ids of a log renumbered densely in definition order: a rejected
/// speculation's ids leave gaps, and an estimate makes none
std::string denseIds(const std::string &log) {
  std::map<int64_t, int64_t> m;
  auto ren = [&](llvm::json::Value &v) {
    auto it = m.find(*v.getAsInteger());
    v = it == m.end() ? int64_t(-1) : it->second;
  };
  auto renList = [&](llvm::json::Object &o, const char *k) {
    if (llvm::json::Array *a = o.getArray(k))
      for (llvm::json::Value &v : *a)
        ren(v);
  };
  std::string out;
  llvm::raw_string_ostream os(out);
  llvm::StringRef rest(log);
  while (!rest.empty()) {
    auto [line, tail] = rest.split('\n');
    rest = tail;
    if (line.empty())
      continue;
    llvm::Expected<llvm::json::Value> v = llvm::json::parse(line);
    if (!v) {
      llvm::consumeError(v.takeError());
      return "unparsable log line: " + line.str();
    }
    llvm::json::Object &o = *v->getAsObject();
    const llvm::StringRef t = *o.getString("t");
    if (t == "d") {
      const int64_t id = *o.getInteger("id");
      m.emplace(id, int64_t(m.size()));
      ren(*o.get("id"));
      renList(o, "args");
    } else if (t == "e") {
      ren(*o.get("a"));
      ren(*o.get("b"));
      renList(o, "bind");
    } else if (t == "x") {
      ren(*o.get("id"));
      if (o.get("into"))
        ren(*o.get("into"));
    } else if (t == "q") {
      renList(o, "in");
      renList(o, "out");
    }
    os << llvm::json::Value(std::move(o)) << "\n";
  }
  return os.str();
}

/// adderCost's shape plus one per node with arguments: not the node cost
uint64_t offByOneShape(Op op, Sort s, unsigned arity, Sort) {
  return rw::adderShapeCost(op, s, arity) + (arity ? 1 : 0);
}

void plantedShapeCost() {
  ExprFactory f;
  Expr root = family(f, "enabler", 4);
  runEstimates(f, root, true, /*check=*/true, offByOneShape);
}
/// ... check mode off: the winner's estimate is checked before every commit
void plantedShapeCostDefault() {
  ExprFactory f;
  Expr root = family(f, "enabler", 4);
  runEstimates(f, root, true, /*check=*/false, offByOneShape);
}

void testEstimates() {
  uint64_t estimated = 0, fallback = 0, reused = 0, chkReused = 0;
  for (const char *fam : {"fan", "fan-use", "prefix", "overlap", "enabler",
                          "enabler-partial", "neutral", "users", "sum-chain",
                          "sum-dag", "mixed", "bool", "bytes", "ac"}) {
    ExprFactory f;
    Expr root = family(f, fam, 30);
    EstRun on = runEstimates(f, root, true);
    EstRun off = runEstimates(f, root, false);
    CHECK(on.out == off.out, fam << ": the estimates changed the result");
    CHECK(denseIds(on.log) == denseIds(off.log),
          fam << ": the estimates changed the steps (log)");
    CHECK(on.stats.fired == off.stats.fired,
          fam << ": the estimates changed the firings");
    CHECK(off.stats.perRuleEstimated.empty() && !off.stats.probesReused,
          fam << ": estimates off still estimated");
    uint64_t est = 0, fb = 0;
    for (auto *m : {&on.stats.perRuleEstimated, &on.stats.perRuleBound})
      for (const auto &kv : *m)
        est += kv.second;
    for (const auto &kv : on.stats.perRuleFallback)
      fb += kv.second;
    estimated += est;
    fallback += fb;
    reused += on.stats.probesReused;
    if (est)
      CHECK(on.made < off.made, fam << ": estimating built as many nodes ("
                                    << on.made << " vs " << off.made << ")");
    // the check mode builds every estimated candidate and compares
    EstRun chk = runEstimates(f, root, true, /*check=*/true);
    CHECK(chk.out == on.out, fam << ": the check mode changed the result");
    uint64_t chkEst = 0;
    for (auto *m : {&chk.stats.perRuleEstimated, &chk.stats.perRuleBound})
      for (const auto &kv : *m)
        chkEst += kv.second;
    chkReused += chk.stats.probesReused;
    CHECK(chk.stats.estimateChecks >= chkEst,
          fam << ": an estimate was not compared (" << chk.stats.estimateChecks
              << " checks, " << chkEst << " estimates)");
  }
  CHECK(estimated > 0, "no candidate was estimated");
  CHECK(estimated > 10 * fallback, "estimates: coverage "
                                       << estimated << " estimated, "
                                       << fallback << " built");
  CHECK(reused > 0, "no mffc.users probe was reused");
  CHECK(chkReused > 0,
        "the check mode recomputed no reused probe (it compares them)");
  {
    // the reads of a probe over a node that died since: invalid, and the
    // lookups are not run over the dead argument (no arena.dead-arg)
    Arena A;
    NodeId x = A.mk(Op::Atom, Sort::bv(8), 0, {});
    NodeId y = A.mk(Op::Atom, Sort::bv(8), 1, {});
    NodeId t = A.mkApp(Op::BNot, {x});
    rw::DryReads r;
    r.apps.push_back({Op::BAdd, Sort::bv(8), 0, {t, y}, NodeId()});
    CHECK(r.valid(A), "dry reads: valid while nothing changed");
    A.collect(t);
    CHECK(!A.alive(t) && !r.valid(A),
          "dry reads: a lookup over a killed argument is invalid");
  }
  CHECK(abortsWith(plantedShapeCost, "[arena.estimate]"),
        "a shape cost that is not the node cost is not caught");
  CHECK(abortsWith(plantedShapeCostDefault, "[arena.estimate]"),
        "a wrong estimate is committed without the check mode");
  llvm::outs() << "test: estimates ok\n";
}

struct RevRun {
  rw::RewriteStats stats;
  uint64_t cost = 0, reimportFired = 0;
  Expr out;
};
/// the DAG-aware policy with revisits on or off, then a run on the output
/// in a fresh arena (the re-import residue)
RevRun runRevisit(ExprFactory &f, const Expr &root, bool revisit,
                  bool check = false, bool fanout = true,
                  bool lookahead = true) {
  RevRun r;
  {
    Arena A;
    A.setParanoid(true);
    ExprBridge B(A, f);
    B.importRoot(root);
    rw::DagScheduler sched;
    rw::Rewriter R(A, rw::bvSliceDag(), sched);
    R.machine().setSortResolver([&](NodeId n) { return B.resolveSort(n); });
    R.setRevisit(revisit);
    R.setFanoutRevisit(fanout);
    R.setLookahead(lookahead);
    R.setCheckGain(check);
    R.setFireLimit(fireLimit(A));
    R.run();
    r.stats = R.stats();
    r.cost = rw::coneCost(A, rw::adderCost);
    r.out = B.exportRoots().front();
  }
  Arena C;
  ExprBridge D(C, f);
  D.importRoot(r.out);
  rw::DagScheduler sched;
  rw::Rewriter R(C, rw::bvSliceDag(), sched);
  R.machine().setSortResolver([&](NodeId n) { return D.resolveSort(n); });
  R.setFireLimit(fireLimit(C));
  R.run();
  r.reimportFired = R.stats().fired;
  return r;
}

/// E = eq(a + 1, b + 3) over shared sums: bv.eq.linear makes a new sum
/// (gain -w) and is rejected; a later step at s = (b + 1) + 1 (private
/// inner sum, the same rank, later in the queue) makes b + 2, after which the
/// step at E pays (the sum exists). With \p wide > 0, b is that many leaves
/// and a one more, in flat sums (b_0 + ... + 3, the inner b_0 + ... + 1): the
/// new sum b_0 + ... + 2 is a wide node, which exists() filters by its
/// wideKey before the full hash.
Expr revisitCase(ExprFactory &f, unsigned n, unsigned wide = 0) {
  rwbench::families::Builder b(f);
  ExprVector facts;
  Expr q = b.bv("q", 32);
  for (unsigned i = 0; i < n; ++i) {
    Expr a = b.bv(rwbench::dag::ix("a", i), 32),
         bb = b.bv(rwbench::dag::ix("b", i), 32);
    ExprVector as{a}, bs{bb};
    if (wide) {
      // a has more terms: b's side takes the difference (linearSwap)
      as.clear();
      bs.clear();
      for (unsigned j = 0; j <= wide; ++j)
        as.push_back(b.bv(
            (rwbench::dag::ix("a", i) + "_" + std::to_string(j)).c_str(), 32));
      for (unsigned j = 0; j < wide; ++j)
        bs.push_back(b.bv(
            (rwbench::dag::ix("b", i) + "_" + std::to_string(j)).c_str(), 32));
    }
    auto plus = [&](const ExprVector &ts, unsigned k) {
      ExprVector xs = ts;
      xs.push_back(b.num(k, 32));
      return mknary<BADD>(xs.begin(), xs.end());
    };
    Expr a1 = plus(as, 1), b3 = plus(bs, 3);
    facts.push_back(mk<EQ>(a1, b3));
    facts.push_back(mk<BULT>(a1, q));
    facts.push_back(mk<BULT>(b3, q));
    facts.push_back(mk<BULT>(mk<BADD>(plus(bs, 1), b.num(1, 32)), q));
  }
  return b.conj(facts);
}

void testRevisit() {
  ExprFactory f;
  Expr root = revisitCase(f, 3);
  RevRun off = runRevisit(f, root, false);
  // check mode: every revisited step's gain and potential recounted
  RevRun on = runRevisit(f, root, true, /*check=*/true);
  CHECK(off.reimportFired > 0,
        "revisit case: without revisits the output is a fixpoint under "
        "re-import (the case no longer exercises the gap)");
  CHECK(on.stats.revisits > 0, "revisit case: no node was revisited");
  CHECK(on.reimportFired == 0, "revisit case: not a fixpoint under re-import ("
                                   << on.reimportFired << " firings)");
  CHECK(on.cost <= off.cost, "revisit case: revisits raised the cost "
                                 << off.cost << " -> " << on.cost);
  // the same with a wide new sum (more than 64 arguments): check mode
  // stops with arena.wide-key if exists() filters out a waited-for node
  {
    Expr wroot = revisitCase(f, 3, 70);
    RevRun won = runRevisit(f, wroot, true, /*check=*/true);
    CHECK(won.stats.revisits > 0, "wide revisit case: no node was revisited");
    CHECK(won.reimportFired == 0,
          "wide revisit case: not a fixpoint under re-import ("
              << won.reimportFired << " firings)");
  }
  // the wait of a wide node carries over a phase: a case whose rejected step
  // stays open at the end of run() (no later step makes the sum it waits
  // for); a wide sum then made outside the engine fires WaitCarry::triggered
  // through the carried wideKeys
  {
    Arena A;
    A.setParanoid(true);
    ExprBridge B(A, f);
    rwbench::families::Builder b(f);
    constexpr unsigned wide = 70;
    ExprVector as, bs;
    for (unsigned j = 0; j <= wide; ++j)
      as.push_back(b.bv(("wa_" + std::to_string(j)).c_str(), 32));
    for (unsigned j = 0; j < wide; ++j)
      bs.push_back(b.bv(("wb_" + std::to_string(j)).c_str(), 32));
    auto plus = [&](ExprVector ts, unsigned k) {
      ts.push_back(b.num(k, 32));
      return mknary<BADD>(ts.begin(), ts.end());
    };
    Expr q = b.bv("wq", 32);
    Expr a1 = plus(as, 1), b3 = plus(bs, 3);
    ExprVector wf{mk<EQ>(a1, b3), mk<BULT>(a1, q), mk<BULT>(b3, q),
                  mk<BULT>(mk<BADD>(a1, q), q), mk<BULT>(mk<BADD>(b3, q), q)};
    B.importRoot(b.conj(wf));
    rw::DagScheduler sched;
    rw::Rewriter R(A, rw::bvSliceDag(), sched);
    R.machine().setSortResolver([&](NodeId n) { return B.resolveSort(n); });
    R.setRevisit(true);
    R.setLookahead(true);
    R.setFireLimit(fireLimit(A));
    R.run();
    const rw::Rewriter::WaitCarry &w = R.leftWaits();
    CHECK(!w.structs.empty() && !w.wideKeys.empty(),
          "wide carry case: no wait on a wide node is left open");
    // a sum the step planned: the flat (a_0 + ... + 1) + q, new in the arena
    // (the facts hold it nested)
    NodeId a1n, qn;
    for (uint32_t id = 0; id < A.size() && a1n.v == NodeId().v; ++id) {
      const NodeId n(id);
      if (!A.alive(n) || A.op(n) != Op::BAdd || A.arity(n) != 2)
        continue;
      for (unsigned k = 0; k < 2; ++k) {
        const NodeId c = A.args(n)[k];
        if (A.op(c) == Op::BAdd && A.arity(c) == wide + 2) {
          a1n = c;
          qn = A.args(n)[1 - k];
        }
      }
    }
    CHECK(a1n.v != NodeId().v, "wide carry case: no a-side sum");
    if (a1n.v != NodeId().v) {
      llvm::SmallVector<NodeId, 80> args(A.args(a1n).begin(),
                                         A.args(a1n).end());
      args.insert(args.end() - 1, qn); // the numeral stays last
      const uint32_t mark = A.size();
      const NodeId made = A.mkApp(Op::BAdd, args);
      CHECK(made.v >= mark, "wide carry case: the sum was not made new");
      for (const bool check : {false, true}) {
        std::vector<NodeId> out;
        w.triggered(A, mark, out, check);
        CHECK(!out.empty(),
              "wide carry case: the wide sum fired no waiter (check " << check
                                                                      << ")");
      }
    }
  }
  llvm::outs() << "test: revisit ok\n";
}

/// E = eq(p + t, y + p + 2) over shared sums (t = x + 32): bv.eq.linear
/// cancels p and makes eq(y + 2, t), reusing m = y + 2. While m has one use
/// the step makes m shared (sharedRefs +2 against the -1 of each side and
/// the +1 of t): the potential rises and the step (gain 0) is rejected. A
/// later step at E2 = eq((c + d) + y + 2, (c + d) + w) (the same rank,
/// later in the queue) gives m its second use; then E's step lowers the
/// potential (fewer ranks), and a fresh arena takes it.
Expr fanoutRevisitCase(ExprFactory &f) {
  rwbench::families::Builder b(f);
  const unsigned w = 32;
  Expr p = b.bv("p", w), x = b.bv("x", w), y = b.bv("y", w), q = b.bv("q", w),
       c = b.bv("c", w), d = b.bv("d", w), v = b.bv("w", w);
  Expr t = mk<BADD>(x, b.num(32, w));
  Expr l = mk<BADD>(p, t);
  ExprVector rs{y, p, b.num(2, w)};
  Expr r = rwbench::dag::sumOf(rs);
  Expr m = mk<BADD>(y, b.num(2, w));
  Expr cd = mk<BADD>(c, d);
  ExprVector e2l{cd, y, b.num(2, w)};
  ExprVector facts{
      mk<EQ>(l, r),   mk<BULT>(t, q),
      mk<BULT>(l, q), mk<BULT>(mk<BADD>(l, q), q),
      mk<BULT>(r, q), mk<BULT>(mk<BADD>(r, q), q),
      mk<BULT>(m, q), mk<EQ>(rwbench::dag::sumOf(e2l), mk<BADD>(cd, v)),
      mk<BULT>(cd, q)};
  return b.conj(facts);
}

void testFanoutRevisit() {
  ExprFactory f;
  Expr root = fanoutRevisitCase(f);
  RevRun off = runRevisit(f, root, true, false, /*fanout=*/false);
  // check mode: every revisited step's gain and potential recounted
  RevRun on = runRevisit(f, root, true, /*check=*/true);
  RevRun fast = runRevisit(f, root, true);
  CHECK(off.reimportFired > 0,
        "fanout revisit case: without fanout waits the output is a fixpoint "
        "under re-import (the case no longer exercises the gap)");
  CHECK(on.stats.fanoutRevisits > 0,
        "fanout revisit case: no node was woken by a fanout change");
  CHECK(on.reimportFired == 0,
        "fanout revisit case: not a fixpoint under re-import ("
            << on.reimportFired << " firings)");
  CHECK(on.cost <= off.cost, "fanout revisit case: the waits raised the cost "
                                 << off.cost << " -> " << on.cost);
  CHECK(fast.out == on.out,
        "fanout revisit case: the check mode changed the output");
  llvm::outs() << "test: fanout revisit ok\n";
}

/// F7 chain (docs/design/Arena.md, "Lookahead"): add.normalize at a shared
/// nested sum is rejected alone (gain -w); costed with the bv.eq.linear
/// steps it enables at the sum's users, the joint step frees the sum and
/// the users' sums. Each step is committed and logged as its own rule's.
void testLookahead() {
  ExprFactory f;
  Expr root = family(f, "chain", 4);
  // check mode: every step's gain and the joint step's potential recounted
  RevRun off = runRevisit(f, root, true, /*check=*/true, true,
                          /*lookahead=*/false);
  RevRun on = runRevisit(f, root, true, /*check=*/true, true,
                         /*lookahead=*/true);
  Run port = runPolicy(f, root, rw::Policy::Port, false);
  CHECK(off.stats.lookaheadRan == 0, "lookahead off: a joint step was costed");
  CHECK(off.cost > port.costAfter, "lookahead off: the DAG-aware cost "
                                       << off.cost << " is not above "
                                       << "the port's " << port.costAfter
                                       << " (the case no longer "
                                          "exercises lookahead)");
  CHECK(on.stats.lookaheadChosen == 4,
        "lookahead: " << on.stats.lookaheadChosen << " joint steps, not 4");
  CHECK(on.stats.lookaheadFallback == 0,
        "lookahead: " << on.stats.lookaheadFallback
                      << " joint steps whose replay disagreed");
  CHECK(on.stats.lookaheadFollowUps == 8,
        "lookahead: " << on.stats.lookaheadFollowUps
                      << " follow-ups, not 8 (two users each)");
  CHECK(on.cost < off.cost && on.cost <= port.costAfter,
        "lookahead: cost " << on.cost << " (off " << off.cost << ", port "
                           << port.costAfter << ")");
  // one logged firing per step: the step's rule and its follow-ups' rule
  auto at = [](const std::map<std::string, uint64_t> &m, const char *k) {
    auto it = m.find(k);
    return it == m.end() ? uint64_t(0) : it->second;
  };
  CHECK(at(on.stats.perRule, "bv.eq.linear") >= 8,
        "lookahead: the follow-ups are not logged as bv.eq.linear steps");
  CHECK(on.reimportFired == 0, "lookahead: not a fixpoint under re-import ("
                                   << on.reimportFired << " firings)");
  RevRun fast = runRevisit(f, root, true, false, true, true);
  CHECK(fast.out == on.out, "lookahead: the check mode changed the output");
  // a follow-up that reads a fanout (add.private at the next prefix sum,
  // rebuilt over the flattened one: that sum's fanout is not the one the
  // commit sees) is not costed
  {
    rw::RuleSet rs = rw::bvSliceDag();
    for (rw::RuleDef &r : rs.rules)
      if (r.name == "add.normalize") {
        rw::Enable e;
        e.at = rw::EnableAt::Users;
        e.rules = {"add.private"};
        r.enables.push_back(e);
      }
    rs.finish();
    ExprFactory g;
    Expr prefixRoot = family(g, "prefix", 6);
    Arena A;
    A.setParanoid(true);
    ExprBridge B(A, g);
    B.importRoot(prefixRoot);
    rw::DagScheduler sched;
    rw::Rewriter R(A, rs, sched);
    R.machine().setSortResolver([&](NodeId n) { return B.resolveSort(n); });
    R.setCheckGain(true);
    R.setFireLimit(fireLimit(A));
    R.run();
    CHECK(R.stats().lookaheadFanout > 0,
          "lookahead: a follow-up that reads a fanout was not left out");
  }
  llvm::outs() << "test: lookahead ok\n";
}

// ---- the replay of a joint step (docs/design/Arena.md, "Commit, log and
// termination") ----------------------------------------------------------

/// t.sub: x - y -> x + -y (removes a bvsub: the potential drops)
bool tSub(rw::Machine &M, NodeId n, NodeId &out, Firing &, const char *&) {
  Arena &A = M.arena();
  out = M.mk(Op::BAdd, {A.arg(n, 0), M.mk(Op::BNeg, {A.arg(n, 1)})});
  return true;
}
/// t.and-true: e -> e and true, at an equation: its result holds its target
bool tAndTrue(rw::Machine &M, NodeId n, NodeId &out, Firing &, const char *&) {
  Arena &A = M.arena();
  out =
      M.mk(Op::And, {M.mk(Op::Eq, {A.arg(n, 0), A.arg(n, 1)}), M.mkBool(true)});
  return true;
}
/// t.eq-not: a = b -> ~a = ~b
bool tEqNot(rw::Machine &M, NodeId n, NodeId &out, Firing &, const char *&) {
  Arena &A = M.arena();
  out = M.mk(Op::Eq,
             {M.mk(Op::BNot, {A.arg(n, 0)}), M.mk(Op::BNot, {A.arg(n, 1)})});
  return true;
}

/// t.sub, enabling \p follow at the users of its root
rw::RuleSet replayRules(const char *follow, rw::BuiltinFn fn) {
  rw::RuleSet rs;
  auto add = [&](const char *name, Op root, rw::BuiltinFn b) {
    rw::RuleDef r;
    r.name = name;
    r.root = root;
    r.cls = "test";
    r.builtin = b;
    r.builtinName = name;
    r.wakeAny = r.wakeStale = true;
    rs.rules.push_back(std::move(r));
  };
  add("t.sub", Op::BSub, tSub);
  add(follow, Op::Eq, fn);
  rw::Enable e;
  e.at = rw::EnableAt::Users;
  e.rules = {follow};
  rs.rules.front().enables.push_back(e);
  rs.finish();
  return rs;
}

/// A policy for the replay cases: t.sub only with its follow-ups (the
/// follow-up rule never alone), any step that lowers the potential
class JointOnly final : public rw::Scheduler {
  rw::PortScheduler m_port;

public:
  void start(const Arena &A) override { m_port.start(A); }
  NodeId next(const Arena &A) override { return m_port.next(A); }
  void candidates(const Arena &A, const rw::RuleSet &rules, NodeId n,
                  llvm::SmallVectorImpl<unsigned> &out) override {
    if (A.op(n) == Op::BSub)
      m_port.candidates(A, rules, n, out);
  }
  bool accept(const Arena &, const rw::RuleDef &, const rw::Candidate &,
              NodeId) override {
    return false;
  }
  void normal(const Arena &A, NodeId n) override { m_port.normal(A, n); }
  void added(const Arena &A, NodeId n) override { m_port.added(A, n); }
  void woken(const Arena &A, NodeId n) override { m_port.woken(A, n); }
  bool costs() const override { return true; }
  bool admit(const Arena &, const rw::RuleSet &,
             const rw::CandidateView &c) override {
    return !c.bound && c.drops() && c.followUps > 0;
  }
  int choose(const Arena &A, const rw::RuleSet &rules,
             llvm::ArrayRef<rw::CandidateView> cands) override {
    for (size_t i = 0; i < cands.size(); ++i)
      if (admit(A, rules, cands[i]))
        return int(i);
    return -1;
  }
};

/// s = x - y under u = (s = a) and, if \p other, w = ~s under (w = c);
/// t.sub at s with \p follow at u; returns the run's counters
rw::RewriteStats runReplayCase(const char *follow, rw::BuiltinFn fn, bool other,
                               std::string &verify) {
  rw::RuleSet rs = replayRules(follow, fn);
  Arena A;
  A.setParanoid(true);
  const Sort b8 = Sort::bv(8);
  NodeId x = A.mk(Op::Atom, b8, 0, {}), y = A.mk(Op::Atom, b8, 1, {}),
         a = A.mk(Op::Atom, b8, 2, {}), c = A.mk(Op::Atom, b8, 3, {});
  NodeId s = A.mkApp(Op::BSub, {x, y});
  NodeId u = A.mkApp(Op::Eq, {s, a});
  NodeId root = u;
  if (other)
    root = A.mkApp(Op::And, {u, A.mkApp(Op::Eq, {A.mkApp(Op::BNot, {s}), c})});
  A.addRoot(root);
  JointOnly sched;
  rw::Rewriter R(A, rs, sched);
  R.setCheckGain(true);
  R.setFireLimit(fireLimit(A));
  R.run();
  verify = A.verify();
  return R.stats();
}

/// A joint step whose commit would not add up to its view is not committed
/// (the replay disagrees; before the replay these stopped the run):
///  - the user's follow-up result holds the rebuilt user, which is the user
///    itself at the commit (u = u and true: a cycle);
///  - the user's follow-up makes ~(x + -y), and the commit finds the other
///    user ~s, patched to it, instead of making it (the gain differs).
void testLookaheadReplay() {
  std::string v;
  rw::RewriteStats a = runReplayCase("t.and-true", tAndTrue, false, v);
  CHECK(v.empty(), "replay (user reused): verify: " << v);
  CHECK(a.lookaheadAdmitted > 0,
        "replay (user reused): no joint step was admitted (the case no "
        "longer exercises the replay)");
  CHECK(a.lookaheadChosen == 0 && a.lookaheadFallback > 0 &&
            a.perReasonLookaheadFallback["user-reused"] == a.lookaheadFallback,
        "replay (user reused): chosen=" << a.lookaheadChosen
                                        << " fallback=" << a.lookaheadFallback);
  CHECK(a.fired == 0, "replay (user reused): " << a.fired << " firings");
  rw::RewriteStats b = runReplayCase("t.eq-not", tEqNot, true, v);
  CHECK(v.empty(), "replay (patched user): verify: " << v);
  CHECK(b.lookaheadAdmitted > 0,
        "replay (patched user): no joint step was admitted (the case no "
        "longer exercises the replay)");
  CHECK(b.lookaheadChosen == 0 && b.lookaheadFallback > 0 &&
            b.perReasonLookaheadFallback["patched-user"] == b.lookaheadFallback,
        "replay (patched user): chosen=" << b.lookaheadChosen << " fallback="
                                         << b.lookaheadFallback);
  // without the other user the same joint step agrees and is committed
  rw::RewriteStats c = runReplayCase("t.eq-not", tEqNot, false, v);
  CHECK(v.empty(), "replay (agrees): verify: " << v);
  CHECK(c.lookaheadChosen == 1 && c.lookaheadFallback == 0,
        "replay (agrees): chosen=" << c.lookaheadChosen
                                   << " fallback=" << c.lookaheadFallback);
  llvm::outs() << "test: lookahead replay ok\n";
}

/// The queue of ties by id as one heap of (rank when queued, id): the order
/// PortScheduler's buckets must keep.
class RefQueue {
  std::multiset<std::pair<uint32_t, uint32_t>> m_q;
  std::set<uint32_t> m_done;

public:
  unsigned raised = 0; ///< nodes taken at a rank below their present one
  void push(const Arena &A, NodeId n) {
    if (A.alive(n) && !m_done.count(n.v))
      m_q.insert({A.rank(n), n.v});
  }
  void normal(NodeId n) { m_done.insert(n.v); }
  void woken(const Arena &A, NodeId n) {
    if (A.alive(n) && m_done.erase(n.v))
      push(A, n);
  }
  NodeId next(const Arena &A) {
    while (!m_q.empty()) {
      const auto [rank, id] = *m_q.begin();
      m_q.erase(m_q.begin());
      const NodeId n(id);
      if (!A.alive(n) || m_done.count(id))
        continue;
      if (A.rank(n) == rank)
        return n;
      ++raised;
      push(A, n);
    }
    return NodeId();
  }
};

void testQueueOrder() {
  std::mt19937 rng(11);
  unsigned raised = 0, twice = 0, unordered = 0;
  for (unsigned round = 0; round < 60; ++round) {
    Arena A;
    uint64_t names = 0;
    auto atom = [&] { return A.mk(Op::Atom, Sort::bv(8), names++, {}); };
    std::vector<NodeId> ns, atoms;
    for (unsigned i = 0; i < 12; ++i)
      atoms.push_back(atom());
    ns = atoms;
    // odd rounds: recent arguments, ranks past 64; even: any arguments, many
    // nodes per rank
    for (unsigned i = 0; i < 150; ++i) {
      const size_t k = round % 2 ? rng() % 3 : rng() % ns.size();
      ns.push_back(
          A.mkApp(Op::BAdd, {ns[ns.size() - 1 - k], ns[rng() % ns.size()]}));
    }
    A.addRoot(ns.back());
    rw::PortScheduler q;
    RefQueue ref;
    std::map<uint32_t, uint32_t> lastAt; // the id queued last at a rank
    auto add = [&](NodeId n) {
      if (!A.alive(n))
        return;
      uint32_t &last = lastAt[A.rank(n)];
      unordered += last > n.v;
      last = n.v;
      q.added(A, n);
      ref.push(A, n);
    };
    auto take = [&] {
      const NodeId n = q.next(A), m = ref.next(A);
      CHECK(n == m, "queue: round " << round << " took node " << n.v
                                    << ", the heap " << m.v);
      if (n.valid()) { // as the engine: a node taken is normal or dies
        q.normal(A, n);
        ref.normal(n);
      }
      return n.valid();
    };
    for (unsigned step = 0; step < 600; ++step)
      switch (rng() % 8) {
      case 0:
      case 1:
        add(ns[rng() % ns.size()]);
        break;
      case 5:
        if (rng() % 4 == 0) { // new work, as a commit makes
          ns.push_back(A.mkApp(Op::BMul, {atom(), atom()}));
          add(ns.back());
        }
        break;
      case 2: { // the same node twice, at once and after another
        const NodeId n = ns[rng() % ns.size()];
        add(n), add(n), add(ns[rng() % ns.size()]), add(n);
        ++twice;
        break;
      }
      case 3: {
        const NodeId n = ns[rng() % ns.size()];
        q.woken(A, n);
        ref.woken(A, n);
        break;
      }
      case 4: { // a leaf becomes a deep node: the ranks above are raised
        if (atoms.empty() || rng() % 6)
          break;
        const NodeId a = atoms.back();
        atoms.pop_back();
        NodeId b = atom();
        for (unsigned d = rng() % 90; d > 0; --d)
          b = A.mkApp(Op::BNot, {b});
        A.replace(a, b, Reason(kQueueTest));
        A.collect(a); // a dead node may still be queued
        break;
      }
      default:
        take();
        break;
      }
    while (take())
      ;
    raised += ref.raised;
    CHECK(!q.staleId(A.size()).first, "queue: no stale id");
  }
  CHECK(raised > 0 && twice > 0 && unordered > 1000,
        "queue: the cases are not exercised: raised="
            << raised << " twice=" << twice << " unordered=" << unordered);
}

/// the rank bitmap's work while a chain of \p n nodes is taken bottom-up
/// and a node of rank 1 is woken after each: every push resets the lowest
/// rank, below all the ranks emptied so far
uint64_t chainVisits(unsigned n) {
  Arena A;
  NodeId t = A.mk(Op::Atom, Sort::bv(8), 0, {});
  const NodeId low = A.mkApp(Op::BNeg, {t});
  A.addRoot(low);
  for (unsigned i = 0; i < n; ++i)
    t = A.mkApp(Op::BNot, {t});
  A.addRoot(t);
  rw::PortScheduler q;
  q.start(A);
  unsigned taken = 0, lows = 0;
  uint32_t top = 0;
  for (NodeId x = q.next(A); x.valid(); x = q.next(A)) {
    q.normal(A, x);
    ++taken;
    if (x == low) {
      ++lows;
      continue;
    }
    CHECK(A.rank(x) >= top, "deep chain: taken by rank");
    top = A.rank(x);
    q.woken(A, low);
  }
  CHECK(taken >= 2 * n && lows >= n, "deep chain: " << taken << " taken");
  return q.rankVisits();
}

/// ... of a DAG-aware run on a chain of ites over an equation of two sums
/// each, \p n levels deep: rewriting a level queues nodes far below
uint64_t deepRunVisits(unsigned n, uint64_t &fired) {
  Arena A;
  uint64_t names = 0;
  auto atom = [&] { return A.mk(Op::Atom, Sort::bv(32), names++, {}); };
  NodeId t = atom();
  for (unsigned i = 0; i < n; ++i) {
    const NodeId y = atom(), z = atom();
    t = A.mkApp(Op::Ite,
                {A.mkApp(Op::Eq, {A.mkApp(Op::BAdd, {t, y}),
                                  A.mkApp(Op::BAdd, {t, z})}),
                 A.mkApp(Op::BMul, {t, y}), A.mkApp(Op::BXor, {t, z})});
  }
  A.addRoot(A.mkApp(Op::Eq, {t, A.mkNum(mpz_class(7L), 32)}));
  rw::DagScheduler sched;
  rw::Rewriter R(A, rw::bvSliceDag(), sched);
  R.setFireLimit(fireLimit(A));
  R.run();
  VERIFY(A);
  fired = R.stats().fired;
  return sched.rankVisits();
}

/// A rewrite far below an argument changes its term key and so its place in
/// the order, with no patch of the argument itself: the users whose rules read
/// the order are woken all the same. The pairs x + y are shared by the group
/// phase, after every node was tried; the xor over them is four levels up.
void testStaleOrder() {
  unsigned moved = 0;
  for (unsigned k = 0; k < 8; ++k) {
    Arena A;
    A.setParanoid(true);
    uint64_t names = 100 * k;
    auto atom = [&] { return A.mk(Op::Atom, Sort::bv(8), names++, {}); };
    const NodeId x = atom(), y = atom(), w = atom();
    llvm::SmallVector<NodeId, 6> before;
    for (unsigned i = 0; i < 6; ++i) {
      NodeId t = A.mkApp(Op::BAdd, {x, y, atom(), atom()});
      t = A.mkApp(Op::BUDiv, {t, w});
      t = A.mkApp(Op::BUDiv, {w, t});
      before.push_back(A.mkApp(Op::BUDiv, {t, w}));
    }
    llvm::sort(before, [&](NodeId a, NodeId b) { return A.termLess(a, b); });
    A.addRoot(A.mkApp(Op::BUlt, {A.mkApp(Op::BXor, before), w}));
    rw::DagScheduler sched;
    rw::Rewriter R(A, rw::bvSliceDag(), sched);
    R.run();
    VERIFY(A);
    CHECK(R.stats().groupsFired > 0, "stale order: no group fired");
    const NodeId sum = A.arg(A.root(0), 0);
    CHECK(A.op(sum) == Op::BXor && A.arity(sum) == 6, "stale order: the xor");
    moved += !llvm::equal(A.args(sum), before);
    for (unsigned i = 0; i + 1 < A.arity(sum); ++i)
      CHECK(A.termLess(A.arg(sum, i), A.arg(sum, i + 1)),
            "stale order: round " << k << ": argument " << i
                                  << " is out of order");
    rw::DagScheduler again;
    rw::Rewriter R2(A, rw::bvSliceDag(), again);
    R2.run();
    CHECK(R2.stats().fired == 0, "stale order: round "
                                     << k << ": a second run fires "
                                     << R2.stats().fired << " steps");
  }
  CHECK(moved > 0, "stale order: no round changed the order");
  llvm::outs() << "test: stale order ok\n";
}

void testQueue() {
  testQueueOrder();
  // three levels of the bitmap cover 2^18 ranks: at most three words each to
  // insert, find and erase
  for (unsigned n : {1000u, 20000u}) {
    const uint64_t v = chainVisits(n);
    CHECK(v > 0 && v <= 20 * uint64_t(n),
          "deep chain of " << n << ": " << v << " rank words visited");
  }
  uint64_t f1 = 0, f2 = 0;
  const uint64_t v1 = deepRunVisits(1000, f1), v2 = deepRunVisits(4000, f2);
  CHECK(f1 >= 1000 && f2 >= 4000,
        "deep run: " << f1 << ", " << f2 << " firings");
  CHECK(v1 > 0 && v2 <= 6 * v1, "deep run: four times the levels, "
                                    << v1 << " -> " << v2
                                    << " rank words visited");
  llvm::outs() << "test: queue ok\n";
}

/// e + t with t = d + (b + (a + c)), t used by another node or not: the
/// nodes of t's chain alive after add.normalize opened them in one step.
/// The rule is run by hand: in a run t is normalized before its user.
void testDeepOpen() {
  const rw::RuleSet &rs = rw::bvSliceDag();
  const rw::RuleDef *rule = nullptr;
  for (const rw::RuleDef &r : rs.rules)
    if (r.name == "add.normalize")
      rule = &r;
  CHECK(rule, "deep open: no rule add.normalize");
  if (!rule)
    return;
  for (unsigned deep : {0u, 2u})
    for (bool shared : {false, true}) {
      Arena A;
      A.setParanoid(true);
      llvm::SmallVector<NodeId, 6> x;
      for (uint64_t i = 0; i < 6; ++i)
        x.push_back(A.mk(Op::Atom, Sort::bv(8), i, {}));
      const NodeId ac = A.mkApp(Op::BAdd, {x[0], x[2]});
      const NodeId bac = A.mkApp(Op::BAdd, {x[1], ac});
      const NodeId t = A.mkApp(Op::BAdd, {x[3], bac});
      const NodeId n = A.mkApp(Op::BAdd, {x[4], t});
      A.addRoot(A.mkApp(Op::BUlt, {n, x[5]}));
      if (shared)
        A.addRoot(A.mkApp(Op::BUlt, {t, x[5]}));
      rw::Machine M(A);
      M.setRules(&rs);
      M.setDeepOpen(deep);
      rw::Candidate c;
      CHECK(M.match(*rule, n, c), "deep open: the rule matches");
      NodeId out;
      const char *label = nullptr;
      CHECK(M.build(*rule, c, out, label) && out.valid(),
            "deep open: the rule builds");
      CHECK(A.arity(out) == (deep ? 5u : 3u),
            "deep open: " << A.arity(out) << " arguments");
      CHECK(c.rec.adv.empty() == (deep != 0),
            "deep open: a witness exactly on the one-level step");
      A.replace(n, out, Reason(kQueueTest));
      A.collect(n);
      VERIFY(A);
      // private: the chain dies (with one level opened, its rest is used by
      // the result); shared: t stays and keeps it
      CHECK(A.alive(t) == shared, "deep open: t alive=" << A.alive(t));
      CHECK(A.alive(bac) == (shared || !deep) && A.alive(ac) == A.alive(bac),
            "deep open: the chain below t alive=" << A.alive(bac));
    }
  llvm::outs() << "test: deep open ok\n";
}

/// The deferral of AC chains is the policy's: a Rewriter and runArena without
/// a level of their own open a private chain in one step under dag and level
/// by level under port, and a level given is taken, also 0.
void testDeferDefault() {
  using rw::Policy;
  using Level = std::optional<unsigned>;
  ExprFactory f;
  Expr root;
  {
    // z < x4 + (x3 + (x2 + (x1 + x0)))
    auto var = [&](const char *n) {
      return op::bv::bvConst(mkTerm<std::string>(n, f), 8);
    };
    Expr t = var("x0");
    for (const char *n : {"x1", "x2", "x3", "x4"})
      t = mk<BADD>(var(n), t);
    root = mk<BULT>(var("z"), t);
  }
  // the steps of add.normalize: by a Rewriter, by runArena
  auto direct = [&](Policy p, Level level) {
    Arena A;
    ExprBridge B(A, f);
    B.importRoot(root);
    std::unique_ptr<rw::Scheduler> sched = rw::makeScheduler(p);
    rw::Rewriter R(A, rw::rulesFor(p), *sched);
    R.machine().setSortResolver([&](NodeId n) { return B.resolveSort(n); });
    if (level)
      R.setDefer(*level);
    R.run();
    return R.stats().perRule.at("add.normalize");
  };
  auto run = [&](Policy p, Level level) {
    rw::SchedTuning tune;
    tune.defer = level;
    ArenaRun r;
    CHECK(runArena(f, root, r, {}, p, false, tune), "defer default: runArena");
    return r.stats.perRule.at("add.normalize");
  };
  for (Policy p : {Policy::Dag, Policy::Port}) {
    const uint64_t own = p == Policy::Dag ? 1 : 4;
    CHECK(direct(p, std::nullopt) == own && run(p, std::nullopt) == own,
          "defer default: " << rw::policyName(p) << " takes "
                            << direct(p, std::nullopt) << " and "
                            << run(p, std::nullopt) << " steps, not " << own);
    CHECK(direct(p, 0u) == 4 && run(p, 0u) == 4,
          "defer default: " << rw::policyName(p) << " defers at level 0");
  }
  llvm::outs() << "test: defer default ok\n";
}

/// A node is not deferred while a node of its sorted form exists: in
/// d < c + (b + a) with a + b used elsewhere, b + a is merged with a + b,
/// as without deferral, and the sum stays shared.
void testDeferShared() {
  for (Op op : {Op::BAdd, Op::BOr, Op::BXor})
    for (unsigned level : {0u, 2u}) {
      Arena A;
      A.setParanoid(true);
      llvm::SmallVector<NodeId, 4> x;
      for (uint64_t i = 0; i < 5; ++i)
        x.push_back(A.mk(Op::Atom, Sort::bv(8), i, {}));
      NodeId a = x[0], b = x[1];
      if (A.termLess(b, a))
        std::swap(a, b);
      const NodeId ab = A.mkApp(op, {a, b});
      const NodeId ba = A.mkApp(op, {b, a});
      A.addRoot(A.mkApp(Op::BUlt, {x[3], A.mkApp(op, {x[2], ba})}));
      A.addRoot(A.mkApp(Op::BUlt, {x[3], ab}));
      A.addRoot(A.mkApp(Op::BUlt, {x[4], ab}));
      rw::DagScheduler sched;
      rw::Rewriter R(A, rw::bvSliceDag(), sched);
      R.setDefer(level);
      R.setCheckGain(true);
      R.run();
      VERIFY(A);
      CHECK(R.stats().groupsFired == 0,
            "defer shared: a group had to restore the pair");
      const NodeId top = A.arg(A.root(0), 1);
      CHECK(A.arity(top) == 2 && llvm::is_contained(A.args(top), ab),
            "defer shared: level " << level << ": the sum is not shared");
    }
  llvm::outs() << "test: defer shared ok\n";
}

/// DagScheduler, or PortScheduler, counting the tries of the Boolean layer
template <class Base>
class CountingSched final : public rw::Scheduler {
  Base m_d;

public:
  uint64_t boolTries = 0;
  std::vector<NodeId> tried; ///< every try, in order
  bool runsDry = false; ///< planted: the first call of next() finds nothing
  void start(const Arena &A) override { m_d.start(A); }
  NodeId next(const Arena &A) override {
    if (runsDry) {
      runsDry = false;
      return NodeId();
    }
    return m_d.next(A);
  }
  void candidates(const Arena &A, const rw::RuleSet &rules, NodeId n,
                  llvm::SmallVectorImpl<unsigned> &out) override {
    const Op op = A.op(n);
    tried.push_back(n);
    boolTries += op == Op::Not || op == Op::And || op == Op::Or;
    m_d.candidates(A, rules, n, out);
  }
  bool accept(const Arena &A, const rw::RuleDef &r, const rw::Candidate &c,
              NodeId out) override {
    return m_d.accept(A, r, c, out);
  }
  void normal(const Arena &A, NodeId n) override { m_d.normal(A, n); }
  void added(const Arena &A, NodeId n) override { m_d.added(A, n); }
  void woken(const Arena &A, NodeId n) override { m_d.woken(A, n); }
  void fanoutDropped(const Arena &A, NodeId n) override {
    m_d.fanoutDropped(A, n);
  }
  bool costs() const override { return m_d.costs(); }
  bool enough(const Arena &A, const rw::RuleSet &rules,
              llvm::ArrayRef<rw::CandidateView> seen) override {
    return m_d.enough(A, rules, seen);
  }
  int choose(const Arena &A, const rw::RuleSet &rules,
             llvm::ArrayRef<rw::CandidateView> cands) override {
    return m_d.choose(A, rules, cands);
  }
  bool wantsGroups() const override { return m_d.wantsGroups(); }
  void chooseGroups(const Arena &A, const rw::RuleSet &rules,
                    llvm::ArrayRef<rw::CandidateView> groups,
                    llvm::SmallVectorImpl<unsigned> &out) override {
    m_d.chooseGroups(A, rules, groups, out);
  }
  bool admit(const Arena &A, const rw::RuleSet &rules,
             const rw::CandidateView &c) override {
    return m_d.admit(A, rules, c);
  }
  bool rejectsByGain(const rw::RuleSet &rules, unsigned rule,
                     int64_t gain) const override {
    return m_d.rejectsByGain(rules, rule, gain);
  }
};

/// Private terms over the same leaves of one AC operator, permuted and
/// bracketed in their own ways, below tops d_i op t_i: they end as one shared
/// node where they do without deferral (chains, of one height), and never as
/// more nodes than without it (any bracketing: a term that is reached and
/// opened before its equal is normalized is lost at every level).
void testDeferPermuted() {
  enum Shape { Chain, Mixed, Numerals, LateLeaves };
  for (Op op : {Op::BAdd, Op::BMul, Op::BOr, Op::BXor, Op::BAnd, Op::And})
    for (Shape shape : {Chain, Mixed, Numerals, LateLeaves}) {
      const bool isBool = op == Op::And;
      if (isBool && (shape == Numerals || shape == LateLeaves))
        continue;
      size_t terms[2];
      for (unsigned level : {0u, 2u}) {
        std::mt19937 rng(5);
        Arena A;
        A.setParanoid(true);
        uint64_t names = 0;
        const Sort sort = isBool ? Sort::boolean() : Sort::bv(16);
        auto atom = [&] { return A.mk(Op::Atom, sort, names++, {}); };
        const unsigned n = 12, m = 20;
        llvm::SmallVector<NodeId, 20> x;
        for (unsigned i = 0; i < m; ++i)
          x.push_back(atom());
        for (unsigned i = 0; i < n; ++i) {
          std::vector<NodeId> leaves(x.begin(), x.end());
          if (shape == LateLeaves) // ~~x: equal leaves only after a rewrite
            for (unsigned k = i % 3; k < m; k += 3)
              leaves[k] = A.mkApp(Op::BNot, {A.mkApp(Op::BNot, {leaves[k]})});
          if (shape == Numerals) {
            // two numerals that fold to the same one in each term
            const uint64_t a = 2 * i + 1;
            const uint64_t b = op == Op::BAdd   ? (0x1234 - a) & 0xffff
                               : op == Op::BXor ? 0x1234 ^ a
                                                : 0x0ff0;
            if (op == Op::BAdd || op == Op::BXor)
              leaves.push_back(A.mkNum(a, 16));
            leaves.push_back(A.mkNum(b, 16));
          }
          std::shuffle(leaves.begin(), leaves.end(), rng);
          while (leaves.size() > 1) {
            // a chain, or any two neighbours
            const size_t k = shape != Mixed ? 0 : rng() % (leaves.size() - 1);
            llvm::SmallVector<NodeId, 2> two{leaves[k], leaves[k + 1]};
            if (rng() % 2)
              std::swap(two[0], two[1]);
            leaves[k] = A.mkApp(op, two);
            leaves.erase(leaves.begin() + k + 1);
          }
          const NodeId top = A.mkApp(op, {atom(), leaves[0]});
          A.addRoot(isBool ? A.mkApp(Op::Iff, {top, atom()})
                           : A.mkApp(Op::BUlt, {top, atom()}));
        }
        rw::DagScheduler sched;
        rw::Rewriter R(A, rw::bvSliceDag(), sched);
        R.setDefer(level);
        R.setCheckGain(true);
        R.run();
        VERIFY(A);
        std::set<uint32_t> inner; // the terms t_i; a top that opened its own
        for (unsigned i = 0; i < n; ++i)
          for (NodeId top : A.args(A.root(i)))
            if (A.op(top) == op) {
              if (A.arity(top) != 2)
                inner.insert(top.v);
              else
                for (NodeId a : A.args(top))
                  if (A.op(a) == op)
                    inner.insert(a.v);
            }
        terms[level / 2] = inner.size();
      }
      CHECK(terms[1] <= terms[0] && (shape != Chain || terms[1] == 1),
            "defer permuted: " << opInfo(op).name << " shape " << shape << ": "
                               << terms[1] << " inner terms, " << terms[0]
                               << " at level 0");
    }
  llvm::outs() << "test: defer permuted ok\n";
}

/// A deferred node that the top's step leaves alive is tried when the queue
/// is empty: x | (x | y) becomes the inner node itself.
void testDeferLeftover() {
  Arena A;
  A.setParanoid(true);
  NodeId x = A.mk(Op::Atom, Sort::bv(8), 0, {});
  NodeId y = A.mk(Op::Atom, Sort::bv(8), 1, {});
  if (A.termLess(y, x))
    std::swap(x, y);
  const NodeId xy = A.mkApp(Op::BOr, {x, y});
  A.addRoot(A.mkApp(Op::BUlt, {A.mkApp(Op::BOr, {x, xy}),
                               A.mk(Op::Atom, Sort::bv(8), 2, {})}));
  CountingSched<rw::DagScheduler> sched;
  rw::Rewriter R(A, rw::bvSliceDag(), sched);
  R.setDefer(2);
  R.run();
  VERIFY(A);
  CHECK(A.arg(A.root(0), 0) == xy, "defer leftover: not the inner node");
  CHECK(llvm::is_contained(sched.tried, xy),
        "defer leftover: the deferred node was never tried");
  llvm::outs() << "test: defer leftover ok\n";
}

/// a queue that runs dry with a node in it: the end-of-run check stops
void plantedDryQueue() {
  Arena A;
  const NodeId x = A.mk(Op::Atom, Sort::bv(8), 0, {});
  A.addRoot(A.mkApp(Op::BUlt, {x, A.mk(Op::Atom, Sort::bv(8), 1, {})}));
  CountingSched<rw::DagScheduler> sched;
  sched.runsDry = true;
  rw::Rewriter R(A, rw::bvSliceDag(), sched);
  R.run();
}

/// Two sums over m common atoms and one of their own, each compared under a
/// layer of or / not / and: a group phase extracts one pair of atoms, so the
/// common part takes several phases, and each changes the term keys of the
/// comparisons.
struct NestRun {
  rw::RewriteStats stats;
  uint64_t cost = 0, again = 0, boolTries = 0;
};
template <class Base>
NestRun runNest(rw::Policy p, bool fixpoint, unsigned defer, unsigned m) {
  Arena A;
  A.setParanoid(true);
  uint64_t name = 0;
  auto bv = [&] { return A.mk(Op::Atom, Sort::bv(8), name++, {}); };
  auto pred = [&] { return A.mk(Op::Atom, Sort::boolean(), name++, {}); };
  llvm::SmallVector<NodeId, 16> x;
  for (unsigned i = 0; i < m; ++i)
    x.push_back(bv());
  NodeId sums[2];
  for (NodeId &t : sums) {
    llvm::SmallVector<NodeId, 16> args(x);
    args.push_back(bv());
    std::sort(args.begin(), args.end(),
              [&](NodeId a, NodeId b) { return A.termLess(a, b); });
    t = A.mkApp(Op::BAdd, args);
  }
  llvm::SmallVector<NodeId, 32> ors;
  for (unsigned i = 0; i < 24; ++i) {
    const NodeId c = A.mkApp(Op::Eq, {sums[i % 2], bv()});
    const NodeId d = A.mkApp(Op::BUlt, {sums[(i / 2) % 2], bv()});
    ors.push_back(A.mkApp(Op::Or, {c, d, pred()}));
    if (i % 3 == 0)
      ors.back() = A.mkApp(Op::Not, {ors.back()});
  }
  A.addRoot(A.mkApp(Op::And, ors));
  NestRun r;
  auto run = [&](bool fix) {
    CountingSched<Base> sched;
    rw::Rewriter R(A, rw::rulesFor(p), sched);
    R.setGroupFixpoint(fix);
    R.setDefer(defer);
    R.setCheckGain(true); // also checkIds
    R.run();
    if (!r.boolTries)
      r.boolTries = sched.boolTries;
    return R.stats();
  };
  r.stats = run(fixpoint);
  VERIFY(A);
  r.cost = rw::coneCost(A, rw::adderCost);
  r.again = run(false).fired;
  return r;
}

/// The group phases run to a fixpoint before the Boolean layer is visited
/// again: the visits of that layer do not grow with the number of phases;
/// at the end nothing is left to do for the nodes held meanwhile.
void testGroupFixpoint() {
  for (unsigned defer : {0u, 2u}) {
    const NestRun off =
        runNest<rw::DagScheduler>(rw::Policy::Dag, false, defer, 9);
    const NestRun on =
        runNest<rw::DagScheduler>(rw::Policy::Dag, true, defer, 9);
    CHECK(off.stats.groupPhases >= 5,
          "group fixpoint: " << off.stats.groupPhases
                             << " phases: no nested sums");
    CHECK(2 * on.boolTries < off.boolTries,
          "group fixpoint: " << on.boolTries << " tries of the Boolean layer, "
                             << off.boolTries << " without");
    CHECK(off.stats.held == 0 && on.stats.heldWoken > 0,
          "group fixpoint: held " << off.stats.held << " and "
                                  << on.stats.heldWoken);
    CHECK(on.again == 0,
          "group fixpoint: " << on.again << " steps left at the held nodes");
    CHECK(on.cost == off.cost,
          "group fixpoint: cost " << on.cost << ", " << off.cost << " without");
  }
  const NestRun a = runNest<rw::PortScheduler>(rw::Policy::Port, true, 0, 9),
                b = runNest<rw::PortScheduler>(rw::Policy::Port, false, 0, 9);
  CHECK(a.stats.held == 0 && a.stats.calls == b.stats.calls &&
            a.stats.woken == b.stats.woken,
        "group fixpoint: the port policy holds nodes");
  llvm::outs() << "test: group fixpoint ok\n";
}

/// the DAG-aware output of \p root with rank ties by \p t
Expr runTies(ExprFactory &f, const Expr &root, rw::PortScheduler::Ties t) {
  Arena A;
  ExprBridge B(A, f);
  B.importRoot(root);
  rw::DagScheduler sched(t);
  rw::Rewriter R(A, rw::bvSliceDag(), sched);
  R.machine().setSortResolver([&](NodeId n) { return B.resolveSort(n); });
  R.setFireLimit(fireLimit(A));
  R.run();
  return B.exportRoots().front();
}

/// the conjuncts of a family's root in another order (a rotation): the
/// import's post-order, so the node ids, change
Expr rotated(const Expr &root, unsigned k) {
  ExprVector args(root->args_begin(), root->args_end());
  std::rotate(args.begin(), args.begin() + (k % args.size()), args.end());
  return mknary<AND>(args.begin(), args.end());
}

void testTermTies() {
  // the families' conjuncts in other orders: with rank ties by the term
  // order or by the term-ordered walk the output is the same Expr; by id it
  // is not on every family (the case shows the test can tell)
  using Ties = rw::PortScheduler::Ties;
  unsigned idDiffers = 0;
  for (const char *fam : {"fan", "fan-use", "prefix", "overlap", "enabler",
                          "enabler-partial", "neutral", "users", "sum-chain",
                          "sum-dag", "mixed", "bool", "bytes", "ac"}) {
    ExprFactory f;
    Expr root = family(f, fam, 12);
    if (!isOpX<AND>(root) || root->arity() < 2)
      continue;
    for (Ties t : {Ties::Term, Ties::Walk}) {
      const Expr base = runTies(f, root, t);
      for (unsigned k : {1u, 2u, 5u})
        CHECK(runTies(f, rotated(root, k), t) == base,
              fam << ": with " << rw::tiesName(t)
                  << " ties the DAG-aware output depends on the order of "
                     "the conjuncts (rotation "
                  << k << ")");
    }
    for (unsigned k : {1u, 2u, 5u})
      idDiffers +=
          runTies(f, root, Ties::Id) != runTies(f, rotated(root, k), Ties::Id);
  }
  CHECK(idDiffers > 0, "term ties: no family's output depends on the input "
                       "order with id ties (the test no longer tells)");
  llvm::outs() << "test: term ties ok\n";
}

void testDeterminism() {
  for (const char *fam : {"overlap", "enabler", "sum-dag", "mixed", "users"}) {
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

/// a cost that is not additive: the mffc.users group's (multi-root) shadow
/// gain disagrees with the whole recount
void plantedGroupNonAdditiveCost() { runEqUsers(fanoutCost); }

/// DagScheduler that commits every mffc.users group, admissible or not
class GreedyGroups final : public rw::Scheduler {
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
  int choose(const Arena &A, const rw::RuleSet &rules,
             llvm::ArrayRef<rw::CandidateView> cands) override {
    return m_d.choose(A, rules, cands);
  }
  bool wantsGroups() const override { return true; }
  void chooseGroups(const Arena &, const rw::RuleSet &rules,
                    llvm::ArrayRef<rw::CandidateView> groups,
                    llvm::SmallVectorImpl<unsigned> &out) override {
    for (unsigned i = 0; i < groups.size(); ++i)
      if (rules.rules[groups[i].rule].usersGroup)
        out.push_back(i);
  }
  bool admit(const Arena &, const rw::RuleSet &,
             const rw::CandidateView &) override {
    return true;
  }
};

void plantedGreedyGroups() {
  // fan: flattening the shared sum into all its users raises the cost and
  // does not lower the potential; the engine stops the group
  ExprFactory f;
  Expr root = family(f, "fan", 4);
  Arena A;
  ExprBridge B(A, f);
  B.importRoot(root);
  GreedyGroups sched;
  rw::Rewriter R(A, rw::bvSliceDag(), sched);
  R.machine().setSortResolver([&](NodeId n) { return B.resolveSort(n); });
  R.setFireLimit(fireLimit(A));
  R.run();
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

/// per-rule costs (docs/design/Arena.md, "Per-rule costs"): x <u 16 and
/// x <u 19 (cmp.slice; the second makes a narrow compare), (y + 4) <u 28 on a
/// private sum (a cmp.range), and the low half of a shared concat of eight
/// bytes (bv.extract.concat: gain 0 under adderCost, -32 under cmpCost, where
/// an extract is free). Option cmp on or off, the run's cost \p cost; check
/// mode (each step recounted under its rule's cost, the termination premise
/// checked).
rw::RewriteStats runRuleCost(bool cmp, rw::NodeCost cost) {
  Arena A;
  A.setParanoid(true);
  auto atom = [&](uint64_t i, unsigned w) {
    return A.mk(Op::Atom, Sort::bv(w), i, {});
  };
  auto num = [&](long v) { return A.mkNum(mpz_class(v), 8); };
  const NodeId x = atom(0, 8), y = atom(1, 8);
  A.addRoot(A.mkApp(Op::BUlt, {x, num(16)}));
  // a narrow compare: x <u 19 is x[7:5] = 0 and x[4:0] <u 19
  A.addRoot(A.mkApp(Op::BUlt, {x, num(19)}));
  A.addRoot(A.mkApp(Op::BUlt, {A.mkApp(Op::BAdd, {y, num(4)}), num(28)}));
  llvm::SmallVector<NodeId, 8> bytes;
  for (uint64_t i = 0; i < 8; ++i)
    bytes.push_back(atom(2 + i, 8));
  const NodeId c = A.mkApp(Op::Concat, bytes);
  A.addRoot(A.mkApp(Op::Eq, {c, atom(10, 64)}));
  A.addRoot(A.mkApp(Op::Eq, {A.mkExtract(31, 0, c), atom(11, 32)}));
  rw::DagScheduler sched;
  rw::Rewriter R(A, rw::bvSliceDag(), sched);
  R.setCost(cost);
  R.machine().setOption("cmp", cmp);
  R.setCheckGain(true);
  R.setFireLimit(fireLimit(A));
  R.run();
  VERIFY(A);
  return R.stats();
}

// cmp.slice and cmp.range are judged by their own cost, cmpCost; every
// other rule keeps the run's (adderCost), whether cmp is on or not. A run
// whose cost is cmpCost (sea-terms --rewrite-cmp before the rules carried
// their cost) leaves the extract: an extract is free under it.
void testRuleCost() {
  auto fired = [](const rw::RewriteStats &s, const char *r) {
    auto it = s.perRule.find(r);
    return it == s.perRule.end() ? uint64_t(0) : it->second;
  };
  const rw::RewriteStats on = runRuleCost(true, rw::adderCost);
  CHECK(fired(on, "cmp.slice") >= 1, "cmp.slice fires under cmpCost");
  CHECK(fired(on, "cmp.range") == 1, "cmp.range fires under cmpCost");
  CHECK(fired(on, "bv.extract.concat") == 1,
        "bv.extract.concat is judged by adderCost with cmp on");
  CHECK(on.gainChecks == on.fired, "every firing's gain recounted");
  const rw::RewriteStats off = runRuleCost(false, rw::adderCost);
  CHECK(fired(off, "cmp.slice") + fired(off, "cmp.range") == 0,
        "no comparison rule without the option");
  CHECK(fired(off, "bv.extract.concat") == 1,
        "bv.extract.concat fires with cmp off");
  const rw::RewriteStats global = runRuleCost(true, rw::cmpCost);
  CHECK(fired(global, "bv.extract.concat") == 0,
        "a run cost of cmpCost judges bv.extract.concat by it");
  llvm::outs() << "test: rule cost ok\n";
}

/// a redex of each never-raises rule, by rule name; runGate builds it with
/// every node below the redex also a root, so a step frees only the redex
struct GateCase {
  const char *rule;
  NodeId (*make)(Arena &A);
};
NodeId gBool(Arena &A, uint64_t i) {
  return A.mk(Op::Atom, Sort::boolean(), i, {});
}
NodeId gBv(Arena &A, uint64_t i, unsigned w = 8) {
  return A.mk(Op::Atom, Sort::bv(w), i, {});
}
NodeId gNum(Arena &A, long v, unsigned w = 8) {
  return A.mkNum(mpz_class(v), w);
}
const GateCase kNeverRaises[] = {
    {"ite.true",
     [](Arena &A) {
       return A.mkApp(Op::Ite, {A.mkBool(true), gBv(A, 1), gBv(A, 2)});
     }},
    {"ite.false",
     [](Arena &A) {
       return A.mkApp(Op::Ite, {A.mkBool(false), gBv(A, 1), gBv(A, 2)});
     }},
    {"ite.same",
     [](Arena &A) {
       NodeId x = gBv(A, 1);
       return A.mkApp(Op::Ite, {gBool(A, 0), x, x});
     }},
    {"ite.bool",
     [](Arena &A) {
       return A.mkApp(Op::Ite, {gBool(A, 0), A.mkBool(true), A.mkBool(false)});
     }},
    {"ite.bool",
     [](Arena &A) {
       return A.mkApp(Op::Ite, {gBool(A, 0), A.mkBool(false), A.mkBool(true)});
     }},
    {"ite.neg-cond",
     [](Arena &A) {
       NodeId c = gBool(A, 0);
       NodeId in = A.mkApp(Op::Ite, {c, gBv(A, 1), gBv(A, 2)});
       return A.mkApp(Op::Ite, {A.mkApp(Op::Not, {c}), gBv(A, 3), in});
     }},
    {"bool.ite-same-cond",
     [](Arena &A) {
       NodeId c = gBool(A, 0);
       NodeId in = A.mkApp(Op::Ite, {c, gBv(A, 1), gBv(A, 2)});
       return A.mkApp(Op::Ite, {c, gBv(A, 3), in});
     }},
    {"bool.ite-same-cond",
     [](Arena &A) {
       NodeId c = gBool(A, 0);
       NodeId in = A.mkApp(Op::Ite, {c, gBv(A, 1), gBv(A, 2)});
       return A.mkApp(Op::Ite, {c, in, gBv(A, 3)});
     }},
    {"bool.ite-and-or",
     [](Arena &A) {
       return A.mkApp(Op::Ite, {gBool(A, 0), gBool(A, 1), A.mkBool(false)});
     }},
    {"bool.ite-and-or",
     [](Arena &A) {
       NodeId c = gBool(A, 0);
       return A.mkApp(Op::Ite, {c, gBool(A, 1), c});
     }},
    {"bool.ite-and-or",
     [](Arena &A) {
       return A.mkApp(Op::Ite, {gBool(A, 0), A.mkBool(true), gBool(A, 1)});
     }},
    {"bool.ite-and-or",
     [](Arena &A) {
       NodeId c = gBool(A, 0);
       return A.mkApp(Op::Ite, {c, c, gBool(A, 1)});
     }},
    {"bv.eq.refl",
     [](Arena &A) {
       NodeId x = gBv(A, 1);
       return A.mkApp(Op::Eq, {x, x});
     }},
    {"bv.eq.bool",
     [](Arena &A) {
       return A.mkApp(Op::Eq, {A.mkBool(true), A.mkBool(false)});
     }},
    {"bv.eq.bool",
     [](Arena &A) { return A.mkApp(Op::Eq, {gBool(A, 0), A.mkBool(true)}); }},
    {"bv.eq.bool",
     [](Arena &A) { return A.mkApp(Op::Eq, {gBool(A, 0), A.mkBool(false)}); }},
    {"bv.eq.ite-distinct",
     [](Arena &A) {
       NodeId t = A.mkApp(Op::Ite, {gBool(A, 0), gNum(A, 1), gNum(A, 2)});
       return A.mkApp(Op::Eq, {t, gNum(A, 3)});
     }},
    {"bv.eq.ite-const",
     [](Arena &A) {
       NodeId t = A.mkApp(Op::Ite, {gBool(A, 0), gNum(A, 1), gNum(A, 2)});
       return A.mkApp(Op::Eq, {t, gNum(A, 2)});
     }},
    {"bool.neg", [](Arena &A) { return A.mkApp(Op::Not, {A.mkBool(true)}); }},
    {"bool.neg",
     [](Arena &A) {
       return A.mkApp(Op::Not, {A.mkApp(Op::Not, {gBool(A, 0)})});
     }},
    {"bool.impl",
     [](Arena &A) {
       return A.mkApp(Op::Implies, {A.mkBool(true), gBool(A, 0)});
     }},
    {"bool.impl",
     [](Arena &A) {
       return A.mkApp(Op::Implies, {gBool(A, 0), A.mkBool(false)});
     }},
    {"sub.self",
     [](Arena &A) {
       NodeId x = gBv(A, 1);
       return A.mkApp(Op::BSub, {x, x});
     }},
    {"bv.extract.num", [](Arena &A) { return A.mkExtract(5, 2, gNum(A, 77)); }},
    {"bv.extract.full", [](Arena &A) { return A.mkExtract(7, 0, gBv(A, 1)); }},
    {"bv.extract.extract",
     [](Arena &A) { return A.mkExtract(2, 1, A.mkExtract(6, 2, gBv(A, 1))); }},
    {"bv.concat.num",
     [](Arena &A) {
       return A.mkApp(Op::Concat, {gNum(A, 1), gNum(A, 2), gBv(A, 1)});
     }},
    {"bv.zext.num",
     [](Arena &A) { return A.mkExt(Op::ZExt, gNum(A, 200), 16); }},
    {"bv.sext.num",
     [](Arena &A) { return A.mkExt(Op::SExt, gNum(A, 200), 16); }},
    {"bv.cmp.num",
     [](Arena &A) { return A.mkApp(Op::BSlt, {gNum(A, 7), gNum(A, 200)}); }},
    {"bv.cmp.refl",
     [](Arena &A) {
       NodeId x = gBv(A, 1);
       return A.mkApp(Op::BUle, {x, x});
     }},
    {"bv.not.num", [](Arena &A) { return A.mkApp(Op::BNot, {gNum(A, 5)}); }},
    {"bv.neg.num", [](Arena &A) { return A.mkApp(Op::BNeg, {gNum(A, 5)}); }},
    {"bv.shift.num",
     [](Arena &A) { return A.mkApp(Op::BShl, {gNum(A, 5), gNum(A, 2)}); }},
    {"bv.neg.neg",
     [](Arena &A) {
       return A.mkApp(Op::BNeg, {A.mkApp(Op::BNeg, {gBv(A, 1)})});
     }},
    {"bv.not.not",
     [](Arena &A) {
       return A.mkApp(Op::BNot, {A.mkApp(Op::BNot, {gBv(A, 1)})});
     }},
    {"bv.ext.ext",
     [](Arena &A) {
       return A.mkExt(Op::SExt, A.mkExt(Op::ZExt, gBv(A, 1), 16), 32);
     }},
};
/// redexes of the cost-gated slice and ite rules, each of negative gain
/// below shared arguments
const GateCase kRaises[] = {
    // x[7:4] and y[3:0] are new, the concat stays
    {"bv.extract.concat",
     [](Arena &A) {
       return A.mkExtract(11, 4, A.mkApp(Op::Concat, {gBv(A, 1), gBv(A, 2)}));
     }},
    // x[7:2] is new beside y, its two halves stay
    {"bv.concat.merge",
     [](Arena &A) {
       NodeId x = gBv(A, 1);
       return A.mkApp(Op::Concat,
                      {A.mkExtract(7, 4, x), A.mkExtract(3, 2, x), gBv(A, 2)});
     }},
    // not c is new
    {"bool.ite-and-or",
     [](Arena &A) {
       return A.mkApp(Op::Ite, {gBool(A, 0), gBool(A, 1), A.mkBool(true)});
     }},
    {"bool.ite-and-or",
     [](Arena &A) {
       return A.mkApp(Op::Ite, {gBool(A, 0), A.mkBool(false), gBool(A, 1)});
     }},
};

/// runs \p c with the rules \p rs in check mode, every node below the redex
/// a root too
rw::RewriteStats runGate(const GateCase &c, const rw::RuleSet &rs) {
  Arena A;
  A.setParanoid(true);
  const NodeId n = c.make(A);
  A.addRoot(n);
  for (uint32_t i = 0; i < n.v; ++i)
    if (A.arity(NodeId(i)))
      A.addRoot(NodeId(i));
  rw::DagScheduler sched;
  rw::Rewriter R(A, rs, sched);
  R.setCheckGain(true);
  R.setFireLimit(fireLimit(A));
  R.run();
  VERIFY(A);
  return R.stats();
}

void plantedGate() {
  rw::RuleSet rs = rw::bvSliceDag();
  for (rw::RuleDef &r : rs.rules)
    if (r.name == "bv.extract.concat")
      r.gate = rw::Gate::NeverRaises;
  runGate(kRaises[0], rs);
}

// The never-raises gate is a claim about a rule's cost in any context. Each
// such rule is costed on a redex whose arguments are shared; the check mode
// stops with arena.gate at a negative gain. The private AC variants are
// covered by the families and testPrivateCosted. The rules that can raise
// the cost are cost-gated and do not fire there.
void testGates() {
  auto get = [](const std::map<std::string, uint64_t> &m, const char *k) {
    auto it = m.find(k);
    return it == m.end() ? uint64_t(0) : it->second;
  };
  std::set<std::string> covered;
  for (const GateCase &c : kNeverRaises) {
    const rw::RewriteStats st = runGate(c, rw::bvSliceDag());
    CHECK(get(st.perRuleEstimated, c.rule) + get(st.perRuleFallback, c.rule) >
              0,
          "gates: " << c.rule << " is not costed on its redex");
    covered.insert(c.rule);
  }
  for (const rw::RuleDef &r : rw::bvSliceDag().rules)
    if (r.gate == rw::Gate::NeverRaises && r.lemma == FactKind::NumKinds &&
        !llvm::StringRef(r.name).ends_with(".private"))
      CHECK(covered.count(r.name),
            "gates: no redex for the never-raises rule " << r.name);
  for (const GateCase &c : kRaises) {
    const rw::RewriteStats st = runGate(c, rw::bvSliceDag());
    CHECK(get(st.perRuleBound, c.rule) > 0 && get(st.perRule, c.rule) == 0,
          "gates: " << c.rule
                    << " is not rejected by its gain below shared arguments");
  }
  CHECK(abortsWith(plantedGate, "[arena.gate]"),
        "gates: a wrong never-raises label is not caught by the check mode");
  // the gate also decides whether the search stops at the first match: a
  // gain-0 step to or(not c, x) does not hide a later candidate of higher
  // gain
  {
    Arena A;
    A.setParanoid(true);
    const NodeId c = gBool(A, 0), d = gBool(A, 1), y = gBool(A, 2);
    NodeId n4 = c;
    for (int i = 0; i < 4; ++i)
      n4 = A.mkApp(Op::Not, {n4});
    const NodeId t = A.mkBool(true);
    const NodeId in = A.mkApp(Op::Ite, {d, y, t});
    const NodeId top = A.mkApp(Op::Ite, {n4, in, t});
    A.addRoot(top);
    A.addRoot(A.mkApp(Op::Not, {c}));
    A.addRoot(A.mkApp(Op::And, {c, d}));
    rw::DagScheduler sched;
    rw::Rewriter R(A, rw::bvSliceDag(), sched);
    R.setCheckGain(true);
    R.setFireLimit(fireLimit(A));
    R.run();
    VERIFY(A);
    const NodeId r = A.find(top);
    CHECK(r.valid() && A.op(r) == Op::Ite,
          "gates: the gain-0 step hides a candidate of higher gain");
    CHECK(rw::coneCost(A, rw::adderCost) == 3,
          "gates: final cost " << rw::coneCost(A, rw::adderCost)
                               << " of the shared negation redex");
  }
  llvm::outs() << "test: gates ok\n";
}

// bv.cmp.refl: an order of a term with itself folds (strict: false, else
// true), for each of the 8 orders; an order of two terms is left
void testCmpRefl() {
  const Op orders[] = {Op::BUlt, Op::BUle, Op::BUgt, Op::BUge,
                       Op::BSlt, Op::BSle, Op::BSgt, Op::BSge};
  for (Op o : orders) {
    const bool strict =
        o == Op::BUlt || o == Op::BUgt || o == Op::BSlt || o == Op::BSgt;
    Arena A;
    A.setParanoid(true);
    NodeId x = A.mk(Op::Atom, Sort::bv(8), 0, {});
    NodeId y = A.mk(Op::Atom, Sort::bv(8), 1, {});
    NodeId t = A.mkApp(Op::BMul, {x, y});
    NodeId self = A.mkApp(o, {t, t});
    NodeId two = A.mkApp(o, {x, y});
    A.addRoot(self);
    A.addRoot(two);
    rw::DagScheduler sched;
    rw::Rewriter R(A, rw::bvSliceDag(), sched);
    R.setCheckGain(true);
    R.setFireLimit(fireLimit(A));
    R.run();
    VERIFY(A);
    NodeId s2 = A.find(self), t2 = A.find(two);
    CHECK(s2.valid() && A.op(s2) == (strict ? Op::False : Op::True),
          "an order of a term with itself folds");
    CHECK(t2.valid() && A.op(t2) == o, "an order of two terms is left");
    auto it = R.stats().perRule.find("bv.cmp.refl");
    CHECK(it != R.stats().perRule.end() && it->second == 1,
          "bv.cmp.refl fires once");
  }
  llvm::outs() << "test: cmp refl ok\n";
}

/// what the run did to `t = v` (or `v = t`), t the ite tree \p make builds
/// over Boolean atoms
struct IteDistinct {
  Op op = Op::NumOps;      ///< the equation's operator after the run
  uint64_t fired = 0;      ///< firings of bv.eq.ite-distinct
  uint64_t overBudget = 0; ///< tries a budget dropped
  bool treeKept = false;   ///< the tree is still there for its other use
};
template <class Make>
IteDistinct runIteDistinct(unsigned w, const mpz_class &v, bool flip, Make make,
                           const rw::Budgets &bud = rw::Budgets()) {
  Arena A;
  A.setParanoid(true);
  uint64_t atoms = 0;
  auto cond = [&]() { return A.mk(Op::Atom, Sort::boolean(), atoms++, {}); };
  NodeId y = A.mk(Op::Atom, Sort::bv(w), atoms++, {});
  NodeId t = make(A, cond);
  NodeId k = A.mkNum(v, w);
  NodeId e = flip ? A.mkApp(Op::Eq, {k, t}) : A.mkApp(Op::Eq, {t, k});
  A.addRoot(e);
  A.addRoot(A.mkApp(Op::BUlt, {t, y})); // t is shared
  rw::DagScheduler sched;
  rw::Rewriter R(A, rw::bvSliceDag(), sched);
  R.setBudgets(bud);
  R.setCheckGain(true);
  R.setFireLimit(fireLimit(A));
  R.run();
  VERIFY(A);
  IteDistinct r;
  r.op = A.op(A.find(e));
  auto it = R.stats().perRule.find("bv.eq.ite-distinct");
  r.fired = it == R.stats().perRule.end() ? 0 : it->second;
  r.overBudget = R.stats().overBudget;
  r.treeKept = A.op(A.find(t)) == Op::Ite;
  return r;
}

// bv.eq.ite-distinct: an ite tree of numerals against a numeral that is no
// leaf is false, at any number of leaves, for a shared tree and for shared
// arms; one leaf equal to the numeral, one symbolic leaf, or a tree over the
// budget leave the equation
void testIteDistinct() {
  auto chain = [](unsigned w, unsigned n, int64_t symbolicAt = -1) {
    return [=](Arena &A, auto &cond) {
      NodeId t = A.mkNum(mpz_class(3L), w);
      for (unsigned i = 0; i < n; ++i) {
        NodeId leaf = int64_t(i) == symbolicAt
                          ? A.mk(Op::Atom, Sort::bv(w), 1000 + i, {})
                          : A.mkNum(mpz_class((unsigned long)(10 + 2 * i)), w);
        t = A.mkApp(Op::Ite, {cond(), leaf, t});
      }
      return t;
    };
  };
  const mpz_class odd(21L), leaf(20L);
  for (bool flip : {false, true}) {
    IteDistinct r = runIteDistinct(8, odd, flip, chain(8, 40));
    CHECK(r.op == Op::False && r.fired == 1 && r.treeKept,
          "a numeral that is no leaf of a shared tree: false");
    r = runIteDistinct(8, leaf, flip, chain(8, 40));
    CHECK(r.op == Op::Eq && r.fired == 0, "one leaf is the numeral: kept");
    // the leaf of the last ite (the first one read) and of the first
    for (int64_t at : {39, 0}) {
      r = runIteDistinct(8, odd, flip, chain(8, 40, at));
      CHECK(r.op == Op::Eq && r.fired == 0, "one symbolic leaf: kept");
    }
  }
  // numerals wider than a word, equal in their low 64 bits
  mpz_class wide;
  mpz_ui_pow_ui(wide.get_mpz_t(), 2, 100);
  wide = wide + leaf;
  CHECK(runIteDistinct(128, wide, false, chain(128, 40)).op == Op::False,
        "wide numerals: compared in full");
  CHECK(runIteDistinct(128, leaf, false, chain(128, 40)).op == Op::Eq,
        "wide numerals: a leaf that is the numeral");
  // both arms of every level read the level below: 2^30 paths, 90 ites
  auto lattice = [](Arena &A, auto &cond) {
    NodeId a = A.mkNum(mpz_class(1L), 8), b = A.mkNum(mpz_class(2L), 8);
    for (unsigned i = 0; i < 30; ++i) {
      NodeId c = cond(), d = cond();
      NodeId na = A.mkApp(Op::Ite, {c, a, b});
      NodeId nb = A.mkApp(Op::Ite, {d, b, a});
      a = na, b = nb;
    }
    return A.mkApp(Op::Ite, {cond(), a, b});
  };
  IteDistinct r = runIteDistinct(8, odd, false, lattice);
  CHECK(r.op == Op::False && r.fired == 1, "shared arms are read once");
  CHECK(runIteDistinct(8, mpz_class(2L), false, lattice).op == Op::Eq,
        "shared arms: a leaf that is the numeral");
  // the budget counts distinct ites: 40 fit in 40, not in 39
  rw::Budgets bud;
  bud.iteNodes = 40;
  r = runIteDistinct(8, odd, false, chain(8, 40), bud);
  CHECK(r.op == Op::False && r.overBudget == 0, "a tree at the budget");
  bud.iteNodes = 39;
  r = runIteDistinct(8, odd, false, chain(8, 40), bud);
  CHECK(r.op == Op::Eq && r.fired == 0 && r.overBudget > 0,
        "a tree over the budget: kept and counted");
  llvm::outs() << "test: ite distinct ok\n";
}

void testPlanted() {
  CHECK(abortsWith(plantedNonAdditiveCost, "[arena.gain]"),
        "a non-additive cost is not caught by the gain check");
  CHECK(abortsWith(plantedDryQueue, "[arena.queue]"),
        "a run that ends with a queued node is not stopped");
  CHECK(abortsWith(plantedGreedyPolicy, "[arena.scheduler]"),
        "a step that does not lower the potential is committed");
  CHECK(abortsWith(plantedGroupNonAdditiveCost, "mffc.users"),
        "a non-additive cost is not caught at an mffc.users group");
  CHECK(abortsWith(plantedGroupNonAdditiveCost, "[arena.gain]"),
        "the planted group cost is not caught by the gain check");
  CHECK(abortsWith(plantedGreedyGroups, "mffc.users"),
        "the planted greedy policy is not stopped at an mffc.users group");
  CHECK(abortsWith(plantedGreedyGroups, "[arena.scheduler]"),
        "an mffc.users group that does not lower the potential is "
        "committed");
  llvm::outs() << "test: planted ok\n";
}

} // namespace

int main() {
  testFamilies();
  testFanout();
  testPrivateCosted();
  testEqLeafBudget();
  testGroups();
  testUsersGroups();
  testUsersNested();
  testUsersPartial();
  testDeterminism();
  testEstimates();
  testRevisit();
  testFanoutRevisit();
  testLookahead();
  testLookaheadReplay();
  testQueue();
  testStaleOrder();
  testDeepOpen();
  testDeferDefault();
  testDeferShared();
  testDeferPermuted();
  testDeferLeftover();
  testGroupFixpoint();
  testTermTies();
  testRuleCost();
  testGates();
  testCmpRefl();
  testIteDistinct();
  testPlanted();
  llvm::outs() << "failures: " << failures << "\n";
  return failures ? 1 : 0;
}
