// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- SolveEqsTest.cpp - the solve-eqs engine on hand-built arenas -------===//
//
// Plain-main driver (no gtest), run by test/Expr/arena-solve-eqs.test
// (docs/design/SolveEqs.md):
//  - sccs: Tarjan's components and their order (a component is numbered
//    after every component it reaches) on chains, cycles and a diamond;
//  - selection: T0 and T1 are selected and committed (one subst step each),
//    the eliminated symbols then occur only in their definitions;
//  - cycles: two definitions through each other: the symbol with fewer
//    uses loses its orientation, the other is eliminated;
//  - refill: an orientation dropped for a cycle frees its symbol for its
//    other definition in the same phase;
//  - tags: keep is never eliminated; a must symbol without an orientation
//    is counted by checkMust;
//  - solved forms: v - a = b gives v := b + a (unit +1), a - v = b gives
//    v := a - b (unit -1), 3 * v + a = b and 2 * v + a = b are counted
//    (T4), never solved; one lin step orients, one subst step eliminates;
//  - positions: under a client that prices an occurrence under a nonlinear
//    product, a T1 definition whose symbol is a factor is not taken;
//  - reserved: a candidate with side conditions or fresh symbols (a stub
//    theory) is refused;
//  - planning: a solved term that is (by sharing) the node of another
//    planned var gets that var's term, whatever the plan's order;
//  - classes: the congruence closure merges f(x) and f(y) after x = y.
//
//===----------------------------------------------------------------------===//

#include "sea/Expr/Arena/SolveEqs.hh"
#include "sea/Expr/Arena/Arena.hh"

#include "llvm/Support/raw_ostream.h"

#include <memory>
#include <set>
#include <string>
#include <vector>

using namespace expr;
using namespace expr::arena;
using namespace expr::arena::solve;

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

const Sort bv8 = Sort::bv(8), boolean = Sort::boolean();

struct Q {
  Arena A;
  uint64_t key = 1;
  NodeId atom(Sort s = bv8) { return A.mk(Op::Atom, s, key++, {}); }
  NodeId num(long v) { return A.mkNumShared(mpz_class(v), 8); }
  NodeId app(Op op, std::vector<NodeId> args, Sort s = bv8) {
    return A.mk(op, s, 0, args);
  }
  NodeId eq(NodeId a, NodeId b) { return A.mk(Op::Eq, boolean, 0, {a, b}); }
  NodeId ult(NodeId a, NodeId b) { return A.mk(Op::BUlt, boolean, 0, {a, b}); }
  void root(std::vector<NodeId> cs) {
    A.addRoot(A.mk(Op::And, boolean, 0, cs));
  }
  /// root slots whose conjunct contains n
  std::set<unsigned> slotsOf(NodeId n) {
    std::set<unsigned> out;
    const NodeId R = A.root(0);
    std::vector<NodeId> stack{n};
    std::set<uint32_t> seen;
    if (A.op(R) == Op::And)
      for (unsigned k = 0; k < A.arity(R); ++k)
        if (A.arg(R, k) == n)
          out.insert(k);
    while (!stack.empty()) {
      NodeId m = stack.back();
      stack.pop_back();
      for (auto [u, slot] : A.users(m)) {
        if (u == R)
          out.insert(slot);
        else if (seen.insert(u.v).second)
          stack.push_back(u);
      }
    }
    return out;
  }
  /// runs phases to a fixpoint (no size rules in between)
  uint64_t run(Client &c, Stats &s, Options o = {}) {
    Engine e(A, c, o, s);
    e.addTheory(makeBvTheory());
    e.addTheory(makeBoolTheory());
    uint64_t fired = 0;
    for (unsigned i = 0; i < 8; ++i) {
      const uint64_t f = e.phase();
      fired += f;
      if (!f)
        break;
    }
    e.checkMust();
    return fired;
  }
};

void testSccs() {
  // 0 -> 1 -> 2 -> 0 (a cycle), 3 -> 0, 4 alone
  std::vector<llvm::SmallVector<uint32_t, 4>> succ(5);
  succ[0] = {1};
  succ[1] = {2};
  succ[2] = {0};
  succ[3] = {0};
  std::vector<uint32_t> comp;
  const uint32_t n = sccs(5, succ, comp);
  CHECK(n == 3, "three components");
  CHECK(comp[0] == comp[1] && comp[1] == comp[2], "the cycle is one");
  CHECK(comp[3] != comp[0] && comp[4] != comp[0], "3 and 4 apart");
  CHECK(comp[0] < comp[3], "the cycle (reached by 3) is numbered first");
  // a diamond 0 -> {1, 2} -> 3: 3 first, 0 last
  std::vector<llvm::SmallVector<uint32_t, 4>> d(4);
  d[0] = {1, 2};
  d[1] = {3};
  d[2] = {3};
  CHECK(sccs(4, d, comp) == 4, "a DAG: every node its own component");
  CHECK(comp[3] < comp[1] && comp[3] < comp[2] && comp[1] < comp[0] &&
            comp[2] < comp[0],
        "reverse topological numbering");
  // a long chain does not recurse
  const uint32_t N = 200000;
  std::vector<llvm::SmallVector<uint32_t, 4>> chain(N);
  for (uint32_t i = 0; i + 1 < N; ++i)
    chain[i] = {i + 1};
  CHECK(sccs(N, chain, comp) == N, "a chain of 200000");
  CHECK(comp[N - 1] == 0 && comp[0] == N - 1, "the chain's order");
}

void testSelection() {
  Q q;
  NodeId x = q.atom(), y = q.atom(), z = q.atom(), a = q.atom(), b = q.atom();
  q.root({q.eq(x, q.app(Op::BMul, {a, b})), q.ult(x, z),
          q.ult(q.app(Op::BAdd, {x, y}), z), q.eq(y, q.num(5))});
  AdderClient c;
  Stats s;
  const uint64_t f = q.run(c, s);
  CHECK(f == 2, "two subst steps, got " << f);
  CHECK(s.byTier[0] == 1 && s.byTier[1] == 1, "one T0, one T1");
  CHECK(q.slotsOf(x) == std::set<unsigned>{0}, "x only in its definition");
  CHECK(q.slotsOf(y) == std::set<unsigned>{3}, "y only in its definition");
  VERIFY(q.A);
}

void testCycle() {
  // x = y + 1, y = x + 2 (both T1, written): a cycle. x has more uses, so
  // y loses its orientation; x := y + 1
  Q q;
  NodeId x = q.atom(), y = q.atom(), z = q.atom();
  q.root({q.eq(x, q.app(Op::BAdd, {y, q.num(1)})),
          q.eq(y, q.app(Op::BAdd, {x, q.num(2)})), q.ult(x, z), q.ult(z, x),
          q.ult(q.app(Op::BMul, {x, z}), z)});
  AdderClient c;
  Stats s;
  q.run(c, s);
  CHECK(s.cycleDropped == 1, "one orientation dropped, got " << s.cycleDropped);
  CHECK(q.slotsOf(x) == std::set<unsigned>{0}, "x eliminated");
  CHECK(q.slotsOf(y).size() > 1, "y stays");
  VERIFY(q.A);
}

void testRefill() {
  // u = v + 1 (slot 0) and v = u - 1 (slot 1) are a cycle; v also has
  // v = a * b (slot 2), written later. v has fewer uses than u, so v loses
  // slot 1 and takes slot 2 in the same phase.
  Q q;
  NodeId u = q.atom(), v = q.atom(), a = q.atom(), b = q.atom(), z = q.atom();
  q.root({q.eq(u, q.app(Op::BAdd, {v, q.num(1)})),
          q.eq(v, q.app(Op::BSub, {u, q.num(1)})),
          q.eq(v, q.app(Op::BMul, {a, b})), q.ult(u, z), q.ult(z, u),
          q.ult(u, a)});
  AdderClient c;
  Stats s;
  Options o;
  o.maxTier = Tier::T1;
  Engine e(q.A, c, o, s);
  e.addTheory(makeBvTheory());
  e.addTheory(makeBoolTheory());
  const uint64_t f = e.phase();
  CHECK(s.cycleDropped == 1, "one dropped");
  CHECK(f == 2, "u and v in one phase, got " << f);
  CHECK(q.slotsOf(u) == std::set<unsigned>{0}, "u eliminated");
  VERIFY(q.A);
}

void testTags() {
  Q q;
  NodeId x = q.atom(), y = q.atom(), z = q.atom(), a = q.atom(), w = q.atom();
  q.root({q.eq(x, q.app(Op::BAdd, {a, z})), q.ult(x, z), q.eq(y, q.num(3)),
          q.ult(y, z), q.ult(w, z)});
  AdderClient c;
  c.keep.insert(x.v);
  c.must.insert(w.v); // no definition
  Stats s;
  q.run(c, s);
  CHECK(s.skipKeep >= 1, "x kept");
  CHECK(q.slotsOf(x).size() >= 2, "x not eliminated");
  CHECK(q.slotsOf(y) == std::set<unsigned>{2}, "y eliminated");
  CHECK(s.mustLeft == 1, "w is a must symbol left, got " << s.mustLeft);
  VERIFY(q.A);
}

void testSolvedForms() {
  {
    // v - a = b: v := b + a (unit +1)
    Q q;
    NodeId v = q.atom(), a = q.atom(), b = q.atom(), z = q.atom();
    q.root({q.eq(q.app(Op::BSub, {v, a}), b), q.ult(v, z),
            q.ult(q.app(Op::BMul, {v, z}), z)});
    AdderClient c;
    Stats s;
    q.run(c, s);
    CHECK(s.oriented == 1 && s.byTier[3] == 1, "v solved, one lin step");
    CHECK(q.slotsOf(v) == std::set<unsigned>{0}, "v eliminated");
    VERIFY(q.A);
  }
  {
    // a - v = b: v := a - b (unit -1); keep a and b
    Q q;
    NodeId v = q.atom(), a = q.atom(), b = q.atom(), z = q.atom();
    q.root({q.eq(q.app(Op::BSub, {a, v}), b), q.ult(v, z),
            q.ult(q.app(Op::BMul, {v, z}), z)});
    AdderClient c;
    c.keep.insert(a.v);
    c.keep.insert(b.v);
    Stats s;
    q.run(c, s);
    CHECK(s.oriented == 1, "one lin step (unit -1)");
    const NodeId d = q.A.arg(q.A.root(0), 0);
    CHECK(q.A.op(d) == Op::Eq && q.A.arg(d, 0) == v &&
              q.A.op(q.A.arg(d, 1)) == Op::BSub,
          "the definition is v = a - b");
    CHECK(q.slotsOf(v) == std::set<unsigned>{0}, "v eliminated");
    VERIFY(q.A);
  }
  {
    // 3 * v + a = b and 2 * v + a = b: T4, never solved for v
    Q q;
    NodeId v = q.atom(), a = q.atom(), b = q.atom(), z = q.atom();
    q.root({q.eq(q.app(Op::BAdd, {q.app(Op::BMul, {v, q.num(3)}), a}), b),
            q.eq(q.app(Op::BAdd, {q.app(Op::BMul, {v, q.num(2)}), z}), b),
            q.ult(v, z), q.ult(z, v)});
    AdderClient c;
    c.keep.insert(a.v);
    c.keep.insert(b.v);
    c.keep.insert(z.v);
    Stats s;
    q.run(c, s);
    CHECK(s.t4Odd >= 1 && s.t4Even >= 1, "odd and even counted");
    CHECK(s.oriented == 0 && s.fired == 0, "nothing solved");
    VERIFY(q.A);
  }
  {
    // x * 255 + a = b is -x + a = b: unit -1, solved
    Q q;
    NodeId x = q.atom(), a = q.atom(), b = q.atom(), z = q.atom();
    q.root({q.eq(q.app(Op::BAdd, {q.app(Op::BMul, {x, q.num(255)}), a}), b),
            q.ult(x, z), q.ult(z, x)});
    AdderClient c;
    c.keep.insert(a.v);
    c.keep.insert(b.v);
    Stats s;
    q.run(c, s);
    CHECK(s.oriented == 1 && s.t4Odd == 0, "255 is the unit -1");
    VERIFY(q.A);
  }
}

void testPositions() {
  // x = a - b, x * y <u z, x <u y: eliminating x puts a - b under a
  // product; with a penalty for that position x stays
  auto build = [](Q &q, NodeId &x) {
    x = q.atom();
    NodeId a = q.atom(), b = q.atom(), y = q.atom(), z = q.atom();
    q.root({q.eq(x, q.app(Op::BSub, {a, b})), q.ult(q.app(Op::BMul, {x, y}), z),
            q.ult(x, y)});
  };
  {
    Q q;
    NodeId x;
    build(q, x);
    AdderClient c;
    Stats s;
    q.run(c, s);
    CHECK(s.byTier[1] == 1, "adder cost: T1 taken");
  }
  {
    Q q;
    NodeId x;
    build(q, x);
    AdderClient c;
    c.nonlinearPenalty = 100;
    Stats s;
    q.run(c, s);
    CHECK(s.byTier[1] == 0 && s.trials >= 1, "penalty: T1 costed, not taken");
    CHECK(q.slotsOf(x).size() == 3, "x stays");
  }
}

void testPlanSharedTerm() {
  // the solved term of v - a = b is a + b, the node a T2 var T = a + b
  // also names: planning the T3 move first and the T2 move second, the
  // T3 term (mkShared) is T itself, whose term the plan must make first
  // (it is not in the mention graph, which reads the leaves a and b)
  Q q;
  NodeId v = q.atom(), a = q.atom(), b = q.atom(), c = q.atom(), d = q.atom(),
         z = q.atom();
  NodeId T = q.app(Op::BAdd, {a, b}), cd = q.app(Op::BMul, {c, d});
  q.root({q.eq(q.app(Op::BSub, {v, a}), b), q.eq(T, cd), q.ult(T, z),
          q.ult(cd, z), q.ult(q.app(Op::BMul, {v, z}), z)});
  AdderClient c0;
  for (NodeId k : {a, b, c, d, z})
    c0.keep.insert(k.v);
  Stats s;
  q.run(c0, s);
  CHECK(s.byTier[3] == 1, "v solved, got " << s.byTier[3]);
  CHECK(s.byTier[2] == 1, "T = c * d taken, got " << s.byTier[2]);
  VERIFY(q.A);
}

/// A theory whose candidates carry a side condition or a fresh symbol
/// (reserved fields): the engine must refuse them.
class ReservedTheory final : public Theory {
public:
  bool fresh = false;
  const char *name() const override { return "reserved"; }
  bool owns(Sort s) const override { return s.isBv(); }
  void solve(Arena &A, NodeId eq, uint32_t slot, Tier,
             std::vector<Candidate> &out, TheoryCensus &) override {
    if (A.op(eq) != Op::Eq || A.op(A.arg(eq, 0)) != Op::Atom)
      return;
    Candidate c;
    c.eq = eq;
    c.slot = slot;
    c.var = c.pivot = A.arg(eq, 0);
    c.term = A.arg(eq, 1);
    c.tier = Tier::T1;
    (fresh ? c.fresh : c.sides).push_back(A.arg(eq, 1));
    out.push_back(c);
  }
  Cert certify(const Candidate &) const override { return Cert(); }
};

void testReserved() {
  for (bool fresh : {false, true}) {
    Q q;
    NodeId x = q.atom(), a = q.atom(), b = q.atom(), z = q.atom();
    q.root({q.eq(x, q.app(Op::BMul, {a, b})), q.ult(x, z)});
    AdderClient c;
    Stats s;
    Options o;
    Engine e(q.A, c, o, s);
    auto t = std::make_unique<ReservedTheory>();
    t->fresh = fresh;
    e.addTheory(std::move(t));
    CHECK(e.phase() == 0, "nothing fired");
    CHECK(s.skipReserved == 1, "the candidate refused, got " << s.skipReserved);
    CHECK(q.slotsOf(x).size() == 2, "x stays");
  }
}

void testClasses() {
  Q q;
  NodeId x = q.atom(), y = q.atom(), z = q.atom(), w = q.atom();
  NodeId fx = q.app(Op::BAdd, {x, q.num(1)});
  NodeId fy = q.app(Op::BAdd, {y, q.num(1)});
  q.root({q.eq(x, y), q.eq(fx, z), q.eq(fy, w)});
  EqClasses cc;
  cc.build(q.A, q.A.root(0));
  CHECK(cc.same(x, y), "x ~ y");
  CHECK(cc.same(fx, fy), "congruence: x + 1 ~ y + 1");
  CHECK(cc.same(z, w), "z ~ w through the congruence");
  CHECK(cc.merges() >= 1, "a merge by congruence");
  CHECK(!cc.capped(), "closed");
}

} // namespace

int main() {
  testSccs();
  testSelection();
  testCycle();
  testRefill();
  testTags();
  testSolvedForms();
  testPositions();
  testPlanSharedTerm();
  testReserved();
  testClasses();
  llvm::outs() << "failures: " << failures << "\n";
  return failures ? 1 : 0;
}
