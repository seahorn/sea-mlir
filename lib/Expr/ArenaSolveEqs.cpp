// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

// Solving equations (SolveEqs.hh; docs/design/SolveEqs.md).
#include "sea/Expr/Arena/SolveEqs.hh"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/Support/Allocator.h"

#include <algorithm>
#include <cassert>
#include <functional>
#include <limits>
#include <set>

namespace expr {
namespace arena {
namespace solve {

const char *tierName(Tier t) {
  switch (t) {
  case Tier::T0:
    return "t0";
  case Tier::T1:
    return "t1";
  case Tier::T2:
    return "t2";
  case Tier::T3:
    return "t3";
  case Tier::T4:
    return "t4";
  }
  return "t?";
}

Theory::~Theory() = default;
Client::~Client() = default;

void Theory::termLeaves(const Arena &, const Candidate &c,
                        llvm::SmallVectorImpl<NodeId> &out) const {
  if (c.term.valid())
    out.push_back(c.term);
}

NodeId Theory::build(Arena &, const Candidate &c) { return c.term; }

NodeId Theory::orient(Arena &A, const Candidate &c, NodeId t) {
  return A.mkShared(Op::Eq, Sort::boolean(), 0, {c.var, t});
}

namespace {

bool isConstLeaf(const Arena &A, NodeId n) {
  const Op o = A.op(n);
  return o == Op::Num || o == Op::True || o == Op::False;
}

/// T0 / T1 / T2 candidates from the two sides of = / iff (both theories).
void sideCandidates(const Arena &A, NodeId eq, uint32_t slot, Tier maxTier,
                    std::vector<Candidate> &out) {
  const NodeId a = A.arg(eq, 0), b = A.arg(eq, 1);
  const bool ca = isConstLeaf(A, a), cb = isConstLeaf(A, b);
  auto cand = [&](NodeId var, NodeId term, VarAt at, Tier tier, bool written) {
    Candidate c;
    c.eq = eq;
    c.slot = slot;
    c.var = var;
    c.pivot = var;
    c.term = term;
    c.at = at;
    c.tier = tier;
    c.written = written;
    c.constant = tier == Tier::T0;
    out.push_back(c);
  };
  if (ca && cb)
    return;
  if (ca || cb) {
    cand(ca ? b : a, ca ? a : b, ca ? VarAt::Rhs : VarAt::Lhs, Tier::T0, true);
    return;
  }
  const bool xa = A.op(a) == Op::Atom, xb = A.op(b) == Op::Atom;
  if (xa && xb) {
    cand(a, b, VarAt::Lhs, Tier::T1, true);
    cand(b, a, VarAt::Rhs, Tier::T1, false);
    return;
  }
  if (xa || xb) {
    // written: the atom on the left (x = t); t = x is the other orientation
    cand(xa ? a : b, xa ? b : a, xa ? VarAt::Lhs : VarAt::Rhs, Tier::T1, xa);
    return;
  }
  if (maxTier < Tier::T2)
    return;
  // T = t: the written orientation replaces the side of higher rank (toward
  // smaller terms), ties by the term order (as root elimination)
  const bool aUp =
      A.rank(a) != A.rank(b) ? A.rank(a) > A.rank(b) : A.termLess(b, a);
  cand(aUp ? a : b, aUp ? b : a, aUp ? VarAt::Lhs : VarAt::Rhs, Tier::T2, true);
  cand(aUp ? b : a, aUp ? a : b, aUp ? VarAt::Rhs : VarAt::Lhs, Tier::T2,
       false);
}

//===----------------------------------------------------------------------===//
// Bit-vectors
//===----------------------------------------------------------------------===//

/// gmp arithmetic on mpz_class (ExprGmp.hh has a few operators only)
mpz_class zadd(const mpz_class &a, const mpz_class &b) {
  mpz_class r;
  mpz_add(r.get_mpz_t(), a.get_mpz_t(), b.get_mpz_t());
  return r;
}
mpz_class zmul(const mpz_class &a, const mpz_class &b) {
  mpz_class r;
  mpz_mul(r.get_mpz_t(), a.get_mpz_t(), b.get_mpz_t());
  return r;
}
mpz_class zneg(const mpz_class &a) {
  mpz_class r;
  mpz_neg(r.get_mpz_t(), a.get_mpz_t());
  return r;
}

/// A linear form mod 2^w over leaves (by node identity, in the order of
/// first appearance), with the first occurrence of each leaf.
struct LinForm {
  std::vector<NodeId> leaves;
  std::vector<mpz_class> coef;
  std::vector<NodeId> user;
  std::vector<uint32_t> userSlot;
  llvm::DenseMap<uint32_t, unsigned> index;
  mpz_class k = 0;
  void add(NodeId leaf, const mpz_class &c, NodeId u, uint32_t s) {
    auto [it, fresh] = index.try_emplace(leaf.v, unsigned(leaves.size()));
    if (fresh) {
      leaves.push_back(leaf);
      coef.push_back(c);
      user.push_back(u);
      userSlot.push_back(s);
      return;
    }
    coef[it->second] = zadd(coef[it->second], c);
  }
};

mpz_class pow2(unsigned w) {
  mpz_class m;
  mpz_ui_pow_ui(m.get_mpz_t(), 2, w);
  return m;
}

mpz_class modW(const mpz_class &v, const mpz_class &m) {
  mpz_class r;
  mpz_fdiv_r(r.get_mpz_t(), v.get_mpz_t(), m.get_mpz_t());
  return r;
}

/// Reads \p side with coefficient \p sign into \p f: the side itself and
/// nested linear nodes of fanout 1 are opened (bvadd, bvsub, bvneg, a bvmul
/// with one non-numeral argument); any other node is a leaf.
void readSide(const Arena &A, NodeId eq, uint32_t eqSlot, int sign, unsigned w,
              LinForm &f) {
  struct Item {
    NodeId n;
    mpz_class c;
    NodeId user;
    uint32_t slot;
    bool top;
  };
  std::vector<Item> stack;
  stack.push_back({A.arg(eq, eqSlot), mpz_class(long(sign)), eq, eqSlot, true});
  while (!stack.empty()) {
    Item it = std::move(stack.back());
    stack.pop_back();
    const NodeId n = it.n;
    const Op op = A.op(n);
    if (op == Op::Num) {
      f.k = zadd(f.k, zmul(it.c, A.numValue(n)));
      continue;
    }
    const bool sameWidth = A.sort(n).isBv() && A.sort(n).width() == w;
    const bool open = sameWidth && (it.top || A.fanout(n) == 1);
    if (open && op == Op::BAdd) {
      for (uint32_t i = 0; i < A.arity(n); ++i)
        stack.push_back({A.arg(n, i), it.c, n, i, false});
      continue;
    }
    if (open && op == Op::BSub && A.arity(n) == 2) {
      stack.push_back({A.arg(n, 0), it.c, n, 0, false});
      stack.push_back({A.arg(n, 1), zneg(it.c), n, 1, false});
      continue;
    }
    if (open && op == Op::BNeg) {
      stack.push_back({A.arg(n, 0), zneg(it.c), n, 0, false});
      continue;
    }
    if (sameWidth && op == Op::BMul) {
      // a bvmul with one non-numeral argument: that argument with the
      // product of the numerals (the argument is opened by its own rule)
      int other = -1;
      unsigned others = 0;
      mpz_class k = 1;
      for (uint32_t i = 0; i < A.arity(n); ++i) {
        if (A.op(A.arg(n, i)) == Op::Num)
          k = zmul(k, A.numValue(A.arg(n, i)));
        else
          other = int(i), ++others;
      }
      if (others == 1 && (it.top || A.fanout(n) == 1)) {
        stack.push_back(
            {A.arg(n, unsigned(other)), it.c * k, n, unsigned(other), false});
        continue;
      }
    }
    f.add(n, it.c, it.user, it.slot);
  }
}

/// l - r of the equation \p eq as one linear form mod 2^w.
LinForm formOf(const Arena &A, NodeId eq, unsigned w) {
  LinForm f;
  readSide(A, eq, 0, 1, w, f);
  readSide(A, eq, 1, -1, w, f);
  const mpz_class m = pow2(w);
  for (mpz_class &c : f.coef)
    c = modW(c, m);
  f.k = modW(f.k, m);
  return f;
}

class BvTheory final : public Theory {
public:
  const char *name() const override { return "bv"; }
  bool owns(Sort s) const override { return s.isBv(); }

  void solve(Arena &A, NodeId eq, uint32_t slot, Tier maxTier,
             std::vector<Candidate> &out, TheoryCensus &census) override {
    if (A.op(eq) != Op::Eq || A.arity(eq) != 2)
      return;
    sideCandidates(A, eq, slot, maxTier, out);
    if (maxTier < Tier::T3)
      return;
    const NodeId l = A.arg(eq, 0), r = A.arg(eq, 1);
    if (isConstLeaf(A, l) && isConstLeaf(A, r))
      return;
    const unsigned w = A.sort(l).width();
    const LinForm f = formOf(A, eq, w);
    const mpz_class m = pow2(w), minus1 = m - 1;
    for (unsigned i = 0; i < f.leaves.size(); ++i) {
      const NodeId x = f.leaves[i];
      const mpz_class &c = f.coef[i];
      // a side that is the atom itself is the T1 candidate
      if (A.op(x) != Op::Atom || c == 0 || x == l || x == r)
        continue;
      if (c != 1 && c != minus1) {
        if (mpz_odd_p(c.get_mpz_t()))
          ++census.t4Odd;
        else
          ++census.t4Even;
        continue;
      }
      Candidate cd;
      cd.eq = eq;
      cd.slot = slot;
      cd.var = x;
      cd.pivot = f.user[i];
      cd.pivotSlot = f.userSlot[i];
      cd.unit = c == 1 ? 1 : -1;
      cd.tier = Tier::T3;
      cd.written = false;
      cd.at = VarAt::Lhs;
      out.push_back(cd);
    }
  }

  void termLeaves(const Arena &A, const Candidate &c,
                  llvm::SmallVectorImpl<NodeId> &out) const override {
    if (c.tier != Tier::T3)
      return Theory::termLeaves(A, c, out);
    const LinForm f = formOf(A, c.eq, A.sort(c.var).width());
    for (unsigned i = 0; i < f.leaves.size(); ++i)
      if (f.leaves[i] != c.var && f.coef[i] != 0)
        out.push_back(f.leaves[i]);
  }

  NodeId build(Arena &A, const Candidate &c) override {
    if (c.tier != Tier::T3)
      return Theory::build(A, c);
    if (A.op(c.eq) != Op::Eq)
      return NodeId();
    const unsigned w = A.sort(c.var).width();
    const LinForm f = formOf(A, c.eq, w);
    const mpz_class m = pow2(w);
    mpz_class halfv;
    mpz_fdiv_q_2exp(halfv.get_mpz_t(), m.get_mpz_t(), 1);
    auto it = f.index.find(c.var.v);
    if (it == f.index.end())
      return NodeId();
    const mpz_class u = c.unit == 1 ? mpz_class(1L) : m - mpz_class(1L);
    if (f.coef[it->second] != u)
      return NodeId();
    // u * (l - r) = x - t, so t's coefficients are -u * c_i (i != x) and
    // its constant -u * k; emitted as P + c - N (lin.sum's form)
    const Sort s = Sort::bv(w);
    llvm::SmallVector<NodeId, 8> pos, neg;
    auto term = [&](NodeId leaf, const mpz_class &d) {
      if (d == 1)
        return leaf;
      return A.mkShared(Op::BMul, s, 0, {leaf, A.mkNumShared(d, w)});
    };
    for (unsigned i = 0; i < f.leaves.size(); ++i) {
      if (i == it->second)
        continue;
      const mpz_class d = modW(zneg(zmul(u, f.coef[i])), m);
      if (d == 0)
        continue;
      if (d <= halfv)
        pos.push_back(term(f.leaves[i], d));
      else
        neg.push_back(term(f.leaves[i], mpz_class(m - d)));
    }
    const mpz_class k = modW(zneg(zmul(u, f.k)), m);
    if (k != 0)
      pos.push_back(A.mkNumShared(k, w));
    auto sum = [&](llvm::ArrayRef<NodeId> ts) {
      return ts.size() == 1 ? ts.front() : A.mkShared(Op::BAdd, s, 0, ts);
    };
    if (neg.empty())
      return pos.empty() ? A.mkNumShared(0, w) : sum(pos);
    if (pos.empty())
      return A.mkShared(Op::BNeg, s, 0, {sum(neg)});
    return A.mkShared(Op::BSub, s, 0, {sum(pos), sum(neg)});
  }

  Cert certify(const Candidate &) const override {
    // units +-1: the lin class's equation case, "up to sign"
    Cert c;
    c.cls = "lin";
    return c;
  }
};

//===----------------------------------------------------------------------===//
// Booleans
//===----------------------------------------------------------------------===//

class BoolTheory final : public Theory {
public:
  const char *name() const override { return "bool"; }
  bool owns(Sort s) const override { return s.isBool(); }

  void solve(Arena &A, NodeId c, uint32_t slot, Tier maxTier,
             std::vector<Candidate> &out, TheoryCensus &) override {
    const Op op = A.op(c);
    auto lit = [&](NodeId var, VarAt at, bool v) {
      Candidate cd;
      cd.eq = c;
      cd.slot = slot;
      cd.var = var;
      cd.pivot = var;
      cd.at = at;
      cd.tier = Tier::T0;
      cd.constant = true;
      cd.boolConst = v ? 1 : 0;
      cd.term =
          A.lookupShared(v ? Op::True : Op::False, Sort::boolean(), 0, {});
      out.push_back(cd);
    };
    if (op == Op::Eq || op == Op::Iff) {
      if (A.arity(c) == 2)
        sideCandidates(A, c, slot, maxTier, out);
      return;
    }
    if (op == Op::True || op == Op::False || op == Op::Neq)
      return;
    if (op == Op::Not) {
      const NodeId p = A.arg(c, 0);
      if (!isConstLeaf(A, p))
        lit(p, VarAt::NotArg, false);
      return;
    }
    if (A.sort(c).isBool())
      lit(c, VarAt::Self, true);
  }

  Cert certify(const Candidate &) const override { return Cert(); }
};

} // namespace

std::unique_ptr<Theory> makeBvTheory() { return std::make_unique<BvTheory>(); }
std::unique_ptr<Theory> makeBoolTheory() {
  return std::make_unique<BoolTheory>();
}

//===----------------------------------------------------------------------===//
// Cost oracle
//===----------------------------------------------------------------------===//

int64_t derefDelta(const PlanView &v, rw::NodeCost cost) {
  const Arena &A = v.A;
  int64_t delta = 0;
  // the planned nodes a commit keeps: reachable from the planned conjuncts
  llvm::DenseSet<uint32_t> kept;
  llvm::SmallVector<NodeId, 32> stack;
  for (NodeId b : v.after)
    if (b.valid() && A.tentative(b))
      stack.push_back(b);
  while (!stack.empty()) {
    NodeId m = stack.pop_back_val();
    if (!kept.insert(m.v).second)
      continue;
    delta += int64_t(cost(A, m));
    for (NodeId a : A.args(m))
      if (A.tentative(a))
        stack.push_back(a);
  }
  // trial dereference: an existing node loses the uses of the dropped
  // planned nodes and of the old root at the changed slots, and gains the
  // planned root's; one whose uses all go is freed
  llvm::DenseMap<uint32_t, int64_t> lost;
  llvm::SmallVector<NodeId, 32> work;
  auto lose = [&](NodeId a, int64_t by) {
    if (A.tentative(a))
      return;
    lost[a.v] += by;
    if (by > 0)
      work.push_back(a);
  };
  for (uint32_t id = v.mark; id < A.size(); ++id) {
    const NodeId m(id);
    if (!A.alive(m) || !A.tentative(m) || kept.count(id))
      continue;
    for (NodeId a : A.args(m))
      lose(a, 1);
  }
  int64_t dropped = 0;
  for (size_t j = 0; j < v.slots.size(); ++j) {
    lose(v.before[j], 1);
    if (v.after[j].valid())
      lose(v.after[j], -1);
    else
      ++dropped;
  }
  llvm::DenseSet<uint32_t> freed;
  while (!work.empty()) {
    NodeId m = work.pop_back_val();
    if (freed.count(m.v) || int64_t(A.fanout(m)) - lost.lookup(m.v) > 0)
      continue;
    freed.insert(m.v);
    delta -= int64_t(cost(A, m));
    for (NodeId a : A.args(m))
      lose(a, 1);
  }
  // the root `and` loses an argument per dropped definition (adderCost of
  // a Boolean AC node: one per argument beyond the first)
  return delta - dropped;
}

Tag AdderClient::tag(const Arena &, NodeId var) const {
  if (must.count(var.v))
    return Tag::Must;
  if (keep.count(var.v) || keepOthers)
    return Tag::Keep;
  return Tag::May;
}

void AdderClient::mustSymbols(llvm::SmallVectorImpl<NodeId> &out) const {
  for (uint32_t id : must)
    out.push_back(NodeId(id));
  llvm::sort(out, [](NodeId a, NodeId b) { return a.v < b.v; });
}

int64_t AdderClient::delta(const PlanView &v) {
  int64_t d = derefDelta(v, rw::adderCost);
  if (!nonlinearPenalty)
    return d;
  const Arena &A = v.A;
  for (const auto &occs : v.occurrences)
    for (const Occurrence &o : occs) {
      const Op op = A.op(o.user);
      unsigned nonNum = 0;
      for (NodeId a : A.args(o.user))
        nonNum += A.op(a) != Op::Num;
      if ((op == Op::BMul && nonNum >= 2) || op == Op::BUDiv ||
          op == Op::BSDiv || op == Op::BURem || op == Op::BSRem ||
          op == Op::BSMod || op == Op::Opaque)
        d += nonlinearPenalty;
    }
  return d;
}

//===----------------------------------------------------------------------===//
// Classes
//===----------------------------------------------------------------------===//

uint32_t EqClasses::find(NodeId n) const {
  uint32_t x = n.v;
  if (x >= m_parent.size())
    return x;
  while (m_parent[x] != x) {
    m_parent[x] = m_parent[m_parent[x]];
    x = m_parent[x];
  }
  return x;
}

bool EqClasses::unite(uint32_t a, uint32_t b) {
  a = find(NodeId(a));
  b = find(NodeId(b));
  if (a == b)
    return false;
  if (a < b)
    std::swap(a, b);
  m_parent[a] = b; // the smaller id represents the class
  return true;
}

void EqClasses::build(const Arena &A, NodeId root, unsigned maxIters) {
  m_classes = m_members = m_merges = m_constAtoms = 0;
  m_capped = false;
  // ids A.size() and A.size() + 1 stand for true and false (they may have
  // no node)
  const uint32_t vTrue = A.size(), vFalse = A.size() + 1;
  m_parent.assign(A.size() + 2, 0);
  for (uint32_t i = 0; i < m_parent.size(); ++i)
    m_parent[i] = i;
  // the live cone of the root, arguments first
  std::vector<NodeId> cone;
  {
    std::vector<uint8_t> seen(A.size(), 0);
    llvm::SmallVector<std::pair<NodeId, bool>, 64> stack{{root, false}};
    while (!stack.empty()) {
      auto [n, done] = stack.pop_back_val();
      if (done) {
        cone.push_back(n);
        continue;
      }
      if (seen[n.v])
        continue;
      seen[n.v] = 1;
      stack.push_back({n, true});
      for (NodeId a : A.args(n))
        if (!seen[a.v])
          stack.push_back({a, false});
    }
  }
  for (NodeId n : cone) {
    if (A.op(n) == Op::True)
      unite(n.v, vTrue);
    else if (A.op(n) == Op::False)
      unite(n.v, vFalse);
  }
  if (A.op(root) == Op::And)
    for (NodeId c : A.args(root)) {
      const Op op = A.op(c);
      if ((op == Op::Eq || op == Op::Iff) && A.arity(c) == 2)
        unite(A.arg(c, 0).v, A.arg(c, 1).v);
      else if (op == Op::Not)
        unite(A.arg(c, 0).v, vFalse);
      else if (A.sort(c).isBool() && op != Op::Neq)
        unite(c.v, vTrue);
    }
  // congruence: passes over the cone (arguments first) until no class
  // merges; the signature is (op, sort, param, argument classes)
  llvm::DenseMap<llvm::ArrayRef<uint64_t>, uint32_t> sigs;
  llvm::BumpPtrAllocator pool;
  llvm::SmallVector<uint64_t, 16> sig;
  for (unsigned it = 0;; ++it) {
    if (it == maxIters) {
      m_capped = true;
      break;
    }
    // the signature table of the pass: a signature as it was when its first
    // node was seen -> that node (a hash table over copies in one pool)
    sigs.clear();
    pool.Reset();
    bool changed = false;
    for (NodeId n : cone) {
      if (!A.arity(n))
        continue;
      sig.assign({uint64_t(A.op(n)), A.sort(n).raw, A.param(n)});
      for (NodeId a : A.args(n))
        sig.push_back(find(a));
      auto pos = sigs.find(sig);
      if (pos == sigs.end()) {
        uint64_t *copy = pool.Allocate<uint64_t>(sig.size());
        std::copy(sig.begin(), sig.end(), copy);
        sigs.try_emplace(llvm::ArrayRef<uint64_t>(copy, sig.size()), n.v);
      } else if (unite(pos->second, n.v)) {
        ++m_merges;
        changed = true;
      }
    }
    if (!changed)
      break;
  }
  // the census
  llvm::DenseMap<uint32_t, uint32_t> size;
  llvm::DenseSet<uint32_t> hasConst;
  for (NodeId n : cone) {
    ++size[find(n)];
    if (isConstLeaf(A, n))
      hasConst.insert(find(n));
  }
  hasConst.insert(find(NodeId(vTrue)));
  hasConst.insert(find(NodeId(vFalse)));
  for (auto [cls, k] : size)
    if (k >= 2) {
      ++m_classes;
      m_members += k;
    }
  for (NodeId n : cone)
    if (A.op(n) == Op::Atom && hasConst.count(find(n)))
      ++m_constAtoms;
}

uint32_t sccs(uint32_t n, llvm::ArrayRef<llvm::SmallVector<uint32_t, 4>> succ,
              std::vector<uint32_t> &comp) {
  constexpr uint32_t kNone = ~0u;
  std::vector<uint32_t> index(n, kNone), low(n, 0);
  std::vector<uint8_t> onStack(n, 0);
  std::vector<uint32_t> stack;
  comp.assign(n, kNone);
  uint32_t next = 0, comps = 0;
  struct Frame {
    uint32_t v, e;
  };
  std::vector<Frame> call;
  for (uint32_t s = 0; s < n; ++s) {
    if (index[s] != kNone)
      continue;
    call.push_back({s, 0});
    index[s] = low[s] = next++;
    stack.push_back(s);
    onStack[s] = 1;
    while (!call.empty()) {
      Frame &f = call.back();
      if (f.e < succ[f.v].size()) {
        const uint32_t w = succ[f.v][f.e++];
        if (index[w] == kNone) {
          index[w] = low[w] = next++;
          stack.push_back(w);
          onStack[w] = 1;
          call.push_back({w, 0});
        } else if (onStack[w]) {
          low[f.v] = std::min(low[f.v], index[w]);
        }
        continue;
      }
      const uint32_t v = f.v;
      call.pop_back();
      if (!call.empty())
        low[call.back().v] = std::min(low[call.back().v], low[v]);
      if (low[v] == index[v]) {
        uint32_t w;
        do {
          w = stack.back();
          stack.pop_back();
          onStack[w] = 0;
          comp[w] = comps;
        } while (w != v);
        ++comps;
      }
    }
  }
  return comps;
}

//===----------------------------------------------------------------------===//
// The engine
//===----------------------------------------------------------------------===//

class Engine::Impl {
public:
  Arena &A;
  Client &client;
  const Options &o;
  Stats &s;
  llvm::DenseSet<uint32_t> &elim;
  std::vector<std::unique_ptr<Theory>> theories;
  /// ancestors of one node: mark[n] == stamp
  std::vector<uint32_t> mark;
  uint32_t stamp = 0;
  /// the root slots other than the candidate's that reach the marked node
  llvm::SmallVector<unsigned, 8> slots;

  Impl(Arena &a, Client &c, const Options &opt, Stats &st,
       llvm::DenseSet<uint32_t> &el)
      : A(a), client(c), o(opt), s(st), elim(el) {}

  bool marked(NodeId n) const {
    return n.v < mark.size() && mark[n.v] == stamp;
  }
  void newStamp() {
    if (mark.size() < A.size())
      mark.resize(A.size(), 0);
    if (++stamp == 0) {
      std::fill(mark.begin(), mark.end(), 0);
      stamp = 1;
    }
  }
  /// marks the users of \p x, transitively; returns whether a slot of root
  /// \p R other than \p k reaches x. With \p collect, slots holds those
  /// slots, sorted (otherwise it is left empty: a wide root makes the sort
  /// the cost of a caller that needs only the answer)
  bool markAncestors(NodeId x, NodeId R, unsigned k, bool collect = true) {
    newStamp();
    slots.clear();
    bool reached = false;
    llvm::SmallVector<NodeId, 32> stack{x};
    while (!stack.empty()) {
      NodeId m = stack.pop_back_val();
      for (auto [u, slot] : A.users(m)) {
        if (u == R && slot != k) {
          reached = true;
          if (collect)
            slots.push_back(slot);
        }
        if (u.v < mark.size() && mark[u.v] != stamp) {
          mark[u.v] = stamp;
          stack.push_back(u);
        }
      }
    }
    // std::sort: llvm::sort of unsigned is qsort with a callback
    std::sort(slots.begin(), slots.end());
    slots.erase(std::unique(slots.begin(), slots.end()), slots.end());
    return reached;
  }

  Theory &theoryOf(const Candidate &c) { return *theories[c.theory]; }

  void leavesOf(const Candidate &c, llvm::SmallVectorImpl<NodeId> &out) {
    if (c.term.valid() || c.boolConst >= 0 || c.tier != Tier::T3) {
      if (c.term.valid())
        out.push_back(c.term);
      return;
    }
    theoryOf(c).termLeaves(A, c, out);
  }

  /// the candidates of every conjunct of \p R, tiers up to \p maxTier
  void gather(NodeId R, Tier maxTier, std::vector<Candidate> &out) {
    TheoryCensus census;
    for (uint32_t k = 0; k < A.arity(R); ++k) {
      const NodeId c = A.arg(R, k);
      const Op op = A.op(c);
      const Sort sort = (op == Op::Eq || op == Op::Iff) && A.arity(c) == 2
                            ? A.sort(A.arg(c, 0))
                            : Sort::boolean();
      bool owned = false;
      for (uint32_t t = 0; t < theories.size() && !owned; ++t) {
        if (!theories[t]->owns(sort))
          continue;
        owned = true;
        const size_t before = out.size();
        theories[t]->solve(A, c, k, maxTier, out, census);
        for (size_t i = before; i < out.size(); ++i)
          out[i].theory = t;
      }
      if (!owned)
        ++s.unowned;
    }
    s.t4Odd += census.t4Odd;
    s.t4Even += census.t4Even;
    s.candidates[size_t(Tier::T4)] += census.t4Odd + census.t4Even;
    for (const Candidate &c : out)
      ++s.candidates[size_t(c.tier)];
  }

  enum class Why { Ok, Keep, Eliminated, Quiet, Occurs, Reserved };
  void count(Why w) {
    switch (w) {
    case Why::Keep:
      ++s.skipKeep;
      break;
    case Why::Eliminated:
      ++s.skipEliminated;
      break;
    case Why::Quiet:
      ++s.skipQuiet;
      break;
    case Why::Occurs:
      ++s.skipOccurs;
      break;
    case Why::Reserved:
      ++s.skipReserved;
      break;
    case Why::Ok:
      break;
    }
  }

  /// whether the cone of \p leaves holds an eliminated symbol
  bool mentionsEliminated(llvm::ArrayRef<NodeId> leaves) {
    if (elim.empty())
      return false;
    llvm::DenseSet<uint32_t> seen;
    llvm::SmallVector<NodeId, 32> stack(leaves.begin(), leaves.end());
    while (!stack.empty()) {
      NodeId m = stack.pop_back_val();
      if (!seen.insert(m.v).second)
        continue;
      if (elim.count(m.v))
        return true;
      for (NodeId a : A.args(m))
        stack.push_back(a);
    }
    return false;
  }

  /// the checks of a candidate against the current root \p R; Ok leaves
  /// var's ancestors marked
  Why admissible(const Candidate &c, NodeId R) {
    if (!c.sides.empty() || !c.fresh.empty())
      return Why::Reserved;
    if (client.tag(A, c.var) == Tag::Keep)
      return Why::Keep;
    if (elim.count(c.var.v))
      return Why::Eliminated;
    // var occurs outside its conjunct? (cheap test first: one use is the
    // conjunct's)
    if (A.fanout(c.var) < 2 && A.fanout(c.eq) < 2)
      return Why::Quiet;
    if (!markAncestors(c.var, R, c.slot, /*collect=*/false))
      return Why::Quiet;
    llvm::SmallVector<NodeId, 8> leaves;
    leavesOf(c, leaves);
    for (NodeId l : leaves)
      if (l == c.var || marked(l))
        return Why::Occurs;
    if (!c.constant && mentionsEliminated(leaves))
      return Why::Eliminated;
    return Why::Ok;
  }

  /// the nodes of the cones of \p leaves
  void coneOf(llvm::ArrayRef<NodeId> leaves, llvm::DenseSet<uint32_t> &out) {
    llvm::SmallVector<NodeId, 32> stack(leaves.begin(), leaves.end());
    while (!stack.empty()) {
      NodeId m = stack.pop_back_val();
      if (!out.insert(m.v).second)
        continue;
      for (NodeId a : A.args(m))
        stack.push_back(a);
    }
  }

  /// The mention graph of \p plan: succ[i] holds j when the term of i
  /// mentions var j (var j is in the cone of i's leaves).
  void mentionGraph(llvm::ArrayRef<Candidate> plan,
                    std::vector<llvm::SmallVector<uint32_t, 4>> &succ) {
    succ.assign(plan.size(), {});
    llvm::DenseMap<uint32_t, uint32_t> varIdx;
    for (uint32_t i = 0; i < plan.size(); ++i)
      varIdx[plan[i].var.v] = i;
    for (uint32_t i = 0; i < plan.size(); ++i) {
      llvm::SmallVector<NodeId, 8> leaves;
      leavesOf(plan[i], leaves);
      llvm::DenseSet<uint32_t> cone;
      coneOf(leaves, cone);
      for (uint32_t id : cone)
        if (auto it = varIdx.find(id); it != varIdx.end() && it->second != i)
          succ[i].push_back(it->second);
      llvm::sort(succ[i]);
    }
  }

  /// Removes orientations until the mention graph of \p plan is acyclic:
  /// in each non-trivial component the var with the fewest uses goes
  /// (ties: the later in the term order). Returns the removed ones.
  std::vector<Candidate> breakCycles(std::vector<Candidate> &plan) {
    std::vector<Candidate> dropped;
    for (;;) {
      std::vector<llvm::SmallVector<uint32_t, 4>> succ;
      mentionGraph(plan, succ);
      std::vector<uint32_t> comp;
      const uint32_t n = sccs(uint32_t(plan.size()), succ, comp);
      std::vector<uint32_t> sizes(n, 0), pick(n, ~0u);
      for (uint32_t i = 0; i < plan.size(); ++i)
        ++sizes[comp[i]];
      bool any = false;
      for (uint32_t i = 0; i < plan.size(); ++i) {
        const uint32_t c = comp[i];
        if (sizes[c] < 2)
          continue;
        any = true;
        uint32_t &p = pick[c];
        if (p == ~0u) {
          p = i;
          continue;
        }
        const uint32_t fi = A.fanout(plan[i].var), fp = A.fanout(plan[p].var);
        if (fi < fp || (fi == fp && A.termLess(plan[p].var, plan[i].var)))
          p = i;
      }
      if (!any)
        return dropped;
      std::vector<Candidate> rest;
      for (uint32_t i = 0; i < plan.size(); ++i) {
        if (sizes[comp[i]] >= 2 && pick[comp[i]] == i) {
          ++s.cycleDropped;
          dropped.push_back(plan[i]);
          continue;
        }
        rest.push_back(plan[i]);
      }
      plan = std::move(rest);
    }
  }

  /// \p plan in commit order: T0 first (slot order), then the others with
  /// every term after the terms it mentions (plan must be acyclic)
  std::vector<uint32_t> commitOrder(llvm::ArrayRef<Candidate> plan) {
    std::vector<llvm::SmallVector<uint32_t, 4>> succ;
    mentionGraph(plan, succ);
    std::vector<uint32_t> comp;
    sccs(uint32_t(plan.size()), succ, comp);
    std::vector<uint32_t> order(plan.size());
    for (uint32_t i = 0; i < plan.size(); ++i)
      order[i] = i;
    // Tarjan numbers a component after every component it reaches
    std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
      const bool ca = plan[a].tier == Tier::T0, cb = plan[b].tier == Tier::T0;
      if (ca != cb)
        return ca;
      if (ca)
        return plan[a].slot < plan[b].slot;
      return comp[a] < comp[b];
    });
    return order;
  }

  //===--------------------------------------------------------------------===//
  // Planning: the batch substitution of a plan, in a speculation
  //===--------------------------------------------------------------------===//

  /// cost(plan) - cost(now) by the client; INT64_MAX if a solved term
  /// cannot be built. The plan must be acyclic.
  int64_t planDelta(llvm::ArrayRef<Candidate> plan, NodeId R) {
    ++s.trials;
    const uint32_t mark0 = A.size();
    Arena::Speculation spec(A);
    // ancestors of every planned var
    newStamp();
    llvm::DenseMap<uint32_t, uint32_t> varIdx;
    llvm::SmallVector<NodeId, 32> stack;
    for (uint32_t i = 0; i < plan.size(); ++i) {
      varIdx[plan[i].var.v] = i;
      stack.push_back(plan[i].var);
    }
    while (!stack.empty()) {
      NodeId m = stack.pop_back_val();
      for (auto [u, slot] : A.users(m)) {
        (void)slot;
        if (u.v < mark.size() && mark[u.v] != stamp) {
          mark[u.v] = stamp;
          stack.push_back(u);
        }
      }
    }
    const std::vector<uint32_t> order = commitOrder(plan);
    std::vector<NodeId> term(plan.size());
    std::vector<uint8_t> state(plan.size(), 0); // 1 in progress, 2 done
    bool failed = false;
    std::function<NodeId(uint32_t)> termOf;
    llvm::DenseMap<uint32_t, NodeId> memo;
    auto rebuild = [&](NodeId top) -> NodeId {
      llvm::SmallVector<std::pair<NodeId, bool>, 32> st{{top, false}};
      llvm::SmallVector<NodeId, 8> args;
      auto direct = [&](NodeId n, NodeId &out) {
        if (auto it = varIdx.find(n.v); it != varIdx.end()) {
          // a term built later may be (mkShared) the node of another
          // planned var: its term is made on demand; a cycle fails the plan
          out = termOf(it->second);
          if (!out.valid()) {
            failed = true;
            out = n;
          }
          return true;
        }
        if (!(n.v < mark0 && marked(n)) && !(n.v >= mark0 && A.tentative(n))) {
          out = n;
          return true;
        }
        if (auto it = memo.find(n.v); it != memo.end()) {
          out = it->second;
          return true;
        }
        return false;
      };
      NodeId res;
      if (direct(top, res))
        return res;
      while (!st.empty()) {
        auto [u, expanded] = st.pop_back_val();
        NodeId tmp;
        if (direct(u, tmp))
          continue;
        if (!expanded) {
          st.push_back({u, true});
          for (NodeId a : A.args(u))
            if (!direct(a, tmp))
              st.push_back({a, false});
          continue;
        }
        args.clear();
        for (NodeId a : A.args(u)) {
          NodeId b;
          [[maybe_unused]] bool ok = direct(a, b);
          assert(ok && "arguments are rebuilt first");
          args.push_back(b);
        }
        memo[u.v] = A.mkShared(A.op(u), A.sort(u), A.param(u), args);
      }
      direct(top, res);
      return res;
    };
    auto argsRebuilt = [&](NodeId n) {
      if (!A.arity(n))
        return n;
      llvm::SmallVector<NodeId, 8> args;
      for (NodeId a : A.args(n))
        args.push_back(rebuild(a));
      return A.mkShared(A.op(n), A.sort(n), A.param(n), args);
    };
    termOf = [&](uint32_t i) -> NodeId {
      if (state[i] == 2)
        return term[i];
      if (state[i] == 1)
        return NodeId();
      state[i] = 1;
      const Candidate &c = plan[i];
      NodeId base = c.term;
      if (c.boolConst >= 0)
        base = A.mkBool(c.boolConst == 1);
      else if (c.tier == Tier::T3)
        base = theoryOf(c).build(A, c);
      term[i] = base.valid() ? rebuild(base) : NodeId();
      if (!term[i].valid())
        failed = true;
      state[i] = 2;
      return term[i];
    };
    for (uint32_t i : order)
      termOf(i);
    if (failed) {
      spec.reject();
      return std::numeric_limits<int64_t>::max();
    }
    // the planned conjuncts
    llvm::DenseMap<uint32_t, uint32_t> defAt; // slot -> plan index
    for (uint32_t i = 0; i < plan.size(); ++i)
      defAt[plan[i].slot] = i;
    std::vector<uint32_t> vslots;
    std::vector<NodeId> before, after;
    for (uint32_t k = 0; k < A.arity(R); ++k) {
      const NodeId c = A.arg(R, k);
      NodeId nc;
      if (auto it = defAt.find(k); it != defAt.end()) {
        const Candidate &d = plan[it->second];
        const bool atom = A.op(d.var) == Op::Atom;
        if (atom && client.dropDefs()) {
          nc = NodeId(); // drop-def would remove it
        } else {
          const NodeId v = atom ? d.var : argsRebuilt(d.var);
          const NodeId t = term[it->second];
          switch (d.at) {
          case VarAt::Self:
            nc = v;
            break;
          case VarAt::NotArg:
            nc = A.mkShared(Op::Not, Sort::boolean(), 0, {v});
            break;
          case VarAt::Lhs:
          case VarAt::Rhs: {
            if (d.tier == Tier::T3)
              nc = theoryOf(d).orient(A, d, t);
            else
              nc = d.at == VarAt::Lhs
                       ? A.mkShared(A.op(c), Sort::boolean(), 0, {v, t})
                       : A.mkShared(A.op(c), Sort::boolean(), 0, {t, v});
            break;
          }
          }
        }
      } else {
        nc = rebuild(c);
      }
      if (nc != c) {
        vslots.push_back(k);
        before.push_back(c);
        after.push_back(nc);
      }
    }
    std::vector<NodeId> vars;
    std::vector<llvm::SmallVector<Occurrence, 4>> occs;
    for (const Candidate &c : plan) {
      vars.push_back(c.var);
      // the definition and the nodes private to it (reached from it
      // through nodes of one use): their uses of var are not occurrences;
      // a user shared with another conjunct is
      llvm::DenseSet<uint32_t> priv{c.eq.v};
      llvm::SmallVector<NodeId, 8> st{c.eq};
      while (!st.empty()) {
        const NodeId m = st.pop_back_val();
        for (NodeId a : A.args(m))
          if (!A.tentative(a) && A.fanout(a) == 1 && priv.insert(a.v).second)
            st.push_back(a);
      }
      llvm::SmallVector<Occurrence, 4> os;
      for (auto [u, slot] : A.users(c.var))
        if (!A.tentative(u) && !priv.count(u.v))
          os.push_back({u, slot});
      occs.push_back(std::move(os));
    }
    if (failed) {
      spec.reject();
      return std::numeric_limits<int64_t>::max();
    }
    PlanView view{A, mark0, vslots, before, after, vars, occs};
    const int64_t d = client.delta(view);
    spec.reject();
    return d;
  }

  //===--------------------------------------------------------------------===//
  // Commit
  //===--------------------------------------------------------------------===//

  enum class Step { Fired, Vanished, Stale };
  /// x := t at slot k of the current root: one subst step (the conjunct
  /// at k stays). Vanished: x no longer occurs elsewhere; Stale: x occurs
  /// in t.
  Step substStep(NodeId x, NodeId t, int8_t boolConst, unsigned k,
                 const char *label) {
    const NodeId R = A.root(0);
    markAncestors(x, R, k);
    if (slots.empty()) {
      ++s.vanished;
      return Step::Vanished;
    }
    if (t.valid() && (t == x || marked(t))) {
      ++s.stale;
      return Step::Stale;
    }
    Arena::Speculation spec(A);
    if (boolConst >= 0)
      t = A.mkBool(boolConst == 1);
    llvm::DenseMap<uint32_t, NodeId> memo;
    llvm::DenseSet<uint32_t> made;
    auto rebuild = [&](NodeId top) -> NodeId {
      if (top == x)
        return t;
      if (!marked(top))
        return top;
      if (auto it = memo.find(top.v); it != memo.end())
        return it->second;
      llvm::SmallVector<std::pair<NodeId, bool>, 32> stack{{top, false}};
      llvm::SmallVector<NodeId, 8> args;
      while (!stack.empty()) {
        auto [u, expanded] = stack.pop_back_val();
        if (memo.count(u.v))
          continue;
        if (!expanded) {
          stack.push_back({u, true});
          for (NodeId a : A.args(u))
            if (a != x && marked(a) && !memo.count(a.v))
              stack.push_back({a, false});
          continue;
        }
        args.clear();
        for (NodeId a : A.args(u))
          args.push_back(a == x ? t : marked(a) ? memo.lookup(a.v) : a);
        NodeId v = A.mkShared(A.op(u), A.sort(u), A.param(u), args);
        if (A.tentative(v))
          made.insert(v.v);
        memo[u.v] = v;
      }
      return memo.lookup(top.v);
    };
    llvm::SmallVector<NodeId, 16> rootArgs(A.args(R).begin(), A.args(R).end());
    for (unsigned i : slots)
      rootArgs[i] = rebuild(rootArgs[i]);
    const NodeId R2 = A.mkShared(Op::And, A.sort(R), A.param(R), rootArgs);
    spec.commit({R2});
    s.made += made.size() + (A.tentative(R2) ? 1 : 0);
    Firing f;
    f.cls = "subst";
    f.adv.push_back(int64_t(k));
    A.replace(R, R2, Reason(Rule(label), f));
    A.collect(R);
    return Step::Fired;
  }

  static const char *label(Tier t) {
    switch (t) {
    case Tier::T0:
      return "solve-eqs.t0";
    case Tier::T1:
      return "solve-eqs.t1";
    case Tier::T2:
      return "solve-eqs.t2";
    case Tier::T3:
      return "solve-eqs.t3";
    case Tier::T4:
      break;
    }
    return "solve-eqs";
  }

  /// Commits \p plan (acyclic): the orientation steps of T3, then one
  /// subst step per orientation in commit order. Returns the subst steps.
  uint64_t commit(std::vector<Candidate> plan) {
    const std::vector<uint32_t> order = commitOrder(plan);
    std::vector<uint8_t> live(plan.size(), 1);
    for (uint32_t i : order) {
      Candidate &c = plan[i];
      if (c.tier != Tier::T3)
        continue;
      if (!A.alive(c.eq) || A.arg(A.root(0), c.slot) != c.eq) {
        ++s.stale;
        live[i] = 0;
        continue;
      }
      Arena::Speculation spec(A);
      const NodeId t = theoryOf(c).build(A, c);
      if (!t.valid()) {
        ++s.stale;
        live[i] = 0;
        continue;
      }
      const NodeId eq2 = theoryOf(c).orient(A, c, t);
      if (eq2 == c.eq) {
        ++s.stale;
        live[i] = 0;
        continue;
      }
      spec.commit({eq2});
      const Theory::Cert cert = theoryOf(c).certify(c);
      Firing f;
      f.cls = cert.cls;
      f.adv.assign(cert.adv.begin(), cert.adv.end());
      A.replace(c.eq, eq2, Reason(Rule("solve-eqs.orient"), f));
      A.collect(c.eq);
      c.eq = eq2;
      c.at = VarAt::Lhs;
      ++s.oriented;
    }
    if (o.batch) {
      // the terms (T0 const-term, T2) first, raw and their definitions
      // untouched, then the atoms with their substituted terms; each group
      // one subst step (docs/design/SolveEqs.md, "Batch subst")
      std::vector<uint32_t> terms, atoms;
      for (uint32_t i : order)
        if (live[i])
          (A.op(plan[i].var) == Op::Atom ? atoms : terms).push_back(i);
      return batchStep(plan, terms, /*raw=*/true) +
             batchStep(plan, atoms, /*raw=*/false);
    }
    uint64_t fired = 0;
    for (uint32_t i : order) {
      if (!live[i])
        continue;
      const Candidate &c = plan[i];
      NodeId x, t;
      if (!reread(c, x, t))
        continue;
      const bool atom = A.op(c.var) == Op::Atom;
      const Step st = substStep(x, t, c.boolConst, c.slot, label(c.tier));
      if (st != Step::Stale && (atom || c.tier == Tier::T2))
        elim.insert(x.v);
      if (st != Step::Fired)
        continue;
      ++fired;
      ++s.fired;
      ++s.steps;
      ++s.byTier[size_t(c.tier)];
    }
    return fired;
  }

  /// the var and term of c from its conjunct in the current root; false
  /// (counted stale) when the conjunct changed shape
  bool reread(const Candidate &c, NodeId &x, NodeId &t) {
    const NodeId conj = A.arg(A.root(0), c.slot);
    const Op op = A.op(conj);
    x = t = NodeId();
    switch (c.at) {
    case VarAt::Self:
      x = conj;
      break;
    case VarAt::NotArg:
      if (op == Op::Not)
        x = A.arg(conj, 0);
      break;
    case VarAt::Lhs:
    case VarAt::Rhs:
      if ((op == Op::Eq || op == Op::Iff) && A.arity(conj) == 2) {
        const unsigned side = c.at == VarAt::Lhs ? 0 : 1;
        x = A.arg(conj, side);
        t = A.arg(conj, 1 - side);
      }
      break;
    }
    if (!x.valid() || (A.op(c.var) == Op::Atom && x != c.var)) {
      ++s.stale;
      return false;
    }
    return true;
  }

  /// The orientations \p idx of \p plan (in witness order) as one subst
  /// step: every var occurrence outside its definition becomes its term.
  /// raw: the terms as they are and the definitions untouched (terms
  /// that are vars: a term occurrence is replaced whole); else each term
  /// is substituted too and each definition becomes x = sigma(t). One
  /// orientation: the single step. Returns the eliminations committed.
  uint64_t batchStep(const std::vector<Candidate> &plan,
                     llvm::ArrayRef<uint32_t> idx, bool raw) {
    struct E {
      uint32_t i;
      NodeId x, t;
    };
    std::vector<E> es;
    for (uint32_t i : idx) {
      NodeId x, t;
      if (reread(plan[i], x, t))
        es.push_back({i, x, t});
    }
    auto done = [&](const E &e) {
      const Candidate &c = plan[e.i];
      if (A.op(c.var) == Op::Atom || c.tier == Tier::T2)
        elim.insert(e.x.v);
    };
    if (es.size() == 1) {
      const Candidate &c = plan[es[0].i];
      const Step st =
          substStep(es[0].x, es[0].t, c.boolConst, c.slot, label(c.tier));
      if (st != Step::Stale)
        done(es[0]);
      if (st != Step::Fired)
        return 0;
      ++s.fired, ++s.steps, ++s.byTier[size_t(c.tier)];
      return 1;
    }
    if (es.empty())
      return 0;
    const NodeId R = A.root(0);
    const uint32_t mark0 = A.size();
    newStamp();
    llvm::DenseMap<uint32_t, uint32_t> varIdx, defAt;
    llvm::SmallVector<NodeId, 32> stack;
    for (uint32_t j = 0; j < es.size(); ++j) {
      varIdx[es[j].x.v] = j;
      defAt[plan[es[j].i].slot] = j;
      stack.push_back(es[j].x);
    }
    while (!stack.empty()) {
      const NodeId m = stack.pop_back_val();
      for (auto [u, slot] : A.users(m)) {
        (void)slot;
        if (u.v < mark.size() && mark[u.v] != stamp) {
          mark[u.v] = stamp;
          stack.push_back(u);
        }
      }
    }
    Arena::Speculation spec(A);
    std::vector<NodeId> term(es.size());
    std::vector<uint8_t> state(es.size(), 0);
    llvm::DenseMap<uint32_t, NodeId> memo;
    std::function<NodeId(uint32_t)> termOf;
    bool failed = false;
    // the rebuild of n (iterative post-order): a var becomes its term; a
    // node above no var stays
    auto direct = [&](NodeId n, NodeId &out) {
      if (auto it = varIdx.find(n.v); it != varIdx.end())
        return out = termOf(it->second), true;
      if (!(n.v < mark0 && marked(n)) && !(n.v >= mark0 && A.tentative(n)))
        return out = n, true;
      if (auto it = memo.find(n.v); it != memo.end())
        return out = it->second, true;
      return false;
    };
    std::function<NodeId(NodeId)> rebuild = [&](NodeId top) -> NodeId {
      NodeId res;
      if (direct(top, res))
        return res;
      llvm::SmallVector<std::pair<NodeId, bool>, 32> st{{top, false}};
      llvm::SmallVector<NodeId, 8> args;
      while (!st.empty()) {
        auto [u, expanded] = st.pop_back_val();
        NodeId tmp;
        if (direct(u, tmp))
          continue;
        if (!expanded) {
          st.push_back({u, true});
          for (NodeId a : A.args(u))
            if (!varIdx.count(a.v) && !direct(a, tmp))
              st.push_back({a, false});
          continue;
        }
        args.clear();
        for (NodeId a : A.args(u)) {
          NodeId b;
          direct(a, b);
          args.push_back(b);
        }
        memo[u.v] = A.mkShared(A.op(u), A.sort(u), A.param(u), args);
      }
      direct(top, res);
      return res;
    };
    termOf = [&](uint32_t j) -> NodeId {
      if (state[j] == 2)
        return term[j];
      if (state[j] == 1) {
        failed = true;
        return es[j].x;
      }
      state[j] = 1;
      const Candidate &c = plan[es[j].i];
      NodeId base = c.boolConst >= 0 ? A.mkBool(c.boolConst == 1) : es[j].t;
      term[j] = raw ? base : rebuild(base);
      state[j] = 2;
      return term[j];
    };
    for (uint32_t j = 0; j < es.size(); ++j)
      termOf(j);
    llvm::SmallVector<NodeId, 16> args(A.args(R).begin(), A.args(R).end());
    for (uint32_t k = 0; k < args.size(); ++k) {
      auto it = defAt.find(k);
      if (it == defAt.end()) {
        args[k] = rebuild(args[k]);
        continue;
      }
      const E &e = es[it->second];
      const Candidate &c = plan[e.i];
      if (raw || c.at == VarAt::Self || c.at == VarAt::NotArg)
        continue; // the definition stays
      const NodeId t = term[it->second];
      args[k] = A.mkShared(A.op(args[k]), Sort::boolean(), 0,
                           c.at == VarAt::Lhs ? llvm::ArrayRef<NodeId>{e.x, t}
                                              : llvm::ArrayRef<NodeId>{t, e.x});
    }
    if (failed)
      fatalArena("solve-eqs", "a cyclic batch (the plan must be acyclic)");
    const NodeId R2 = A.mkShared(Op::And, A.sort(R), A.param(R), args);
    if (R2 == R) {
      spec.reject();
      s.vanished += es.size();
      for (const E &e : es)
        done(e);
      return 0;
    }
    uint64_t made = 0;
    for (uint32_t id = mark0; id < A.size(); ++id)
      made += A.alive(NodeId(id)) && A.tentative(NodeId(id));
    spec.commit({R2});
    s.made += made;
    Firing f;
    f.cls = "subst";
    for (const E &e : es)
      f.adv.push_back(int64_t(plan[e.i].slot));
    A.replace(R, R2, Reason(Rule("solve-eqs.batch"), f));
    A.collect(R);
    ++s.steps;
    for (const E &e : es) {
      done(e);
      ++s.fired;
      ++s.byTier[size_t(plan[e.i].tier)];
    }
    return es.size();
  }

  //===--------------------------------------------------------------------===//
  // The phase
  //===--------------------------------------------------------------------===//

  uint64_t phase() {
    assert(!A.inSpeculation());
    if (A.numRoots() != 1 || A.op(A.root(0)) != Op::And)
      return 0;
    const NodeId R = A.root(0);
    if (o.census) {
      EqClasses cc;
      cc.build(A, R);
      s.ccClasses = cc.classes();
      s.ccMembers = cc.members();
      s.ccMerges = cc.merges();
      s.ccConstAtoms = cc.constAtoms();
    }
    // T0, then T1 written (x = t, x = y), then the other orientations (t =
    // x, y := x of x = y); orientations removed to break a cycle are not
    // tried again, their var and equation are free for another
    // orientation (to a fixpoint)
    std::vector<Candidate> cands;
    gather(R, o.maxTier, cands);
    // an equation with solved forms (T3) offers a choice: its T1 that is
    // not written (t = x) competes with them in the improvement step
    llvm::DenseSet<uint32_t> contested;
    for (const Candidate &c : cands)
      if (c.tier == Tier::T3)
        contested.insert(c.slot);
    std::vector<Candidate> plan;
    llvm::DenseSet<uint32_t> usedVar, usedSlot;
    std::set<std::pair<uint32_t, uint32_t>> rejected; // (slot, var)
    std::vector<uint8_t> bad(cands.size(), 0);        // inadmissible
    const bool additive = client.nodeAdditive();
    auto pass = [&](Tier tier, bool written) {
      for (size_t i = 0; i < cands.size(); ++i) {
        const Candidate &c = cands[i];
        if (c.tier != tier || c.written != written || bad[i])
          continue;
        if (tier == Tier::T1 && !written && contested.count(c.slot))
          continue;
        if (usedSlot.count(c.slot) || usedVar.count(c.var.v) ||
            rejected.count({c.slot, c.var.v}))
          continue;
        // a client that is not node-additive costs T1 (improvement step,
        // which checks and counts it)
        if (tier == Tier::T1 && !additive)
          continue;
        const Why w = admissible(c, R);
        if (w != Why::Ok) {
          count(w);
          bad[i] = 1;
          continue;
        }
        plan.push_back(c);
        usedSlot.insert(c.slot);
        usedVar.insert(c.var.v);
      }
    };
    pass(Tier::T0, true);
    pass(Tier::T1, true);
    pass(Tier::T1, false);
    for (;;) {
      const std::vector<Candidate> dropped = breakCycles(plan);
      if (dropped.empty())
        break;
      for (const Candidate &d : dropped) {
        usedSlot.erase(d.slot);
        usedVar.erase(d.var.v);
        rejected.insert({d.slot, d.var.v});
      }
      const size_t before = plan.size();
      pass(Tier::T1, true);
      pass(Tier::T1, false);
      if (plan.size() == before)
        break;
    }
    if (!plan.empty()) {
      const uint64_t f = commit(std::move(plan));
      if (f) {
        ++s.phases;
        return f;
      }
    }
    if (o.maxTier < Tier::T2 && additive)
      return 0;
    return improve(R, std::move(cands), contested);
  }

  /// The improvement step on a formula with no T0 / T1 selection left:
  /// T2 and T3 candidates (and T1 under a cost that is not node-additive,
  /// and T1 that is not written on an equation with solved forms),
  /// one pass over the conjuncts in slot order; at each, the candidate of
  /// largest trial gain over the plan so far is taken if its gain is at
  /// least minGain (a must symbol: any gain); acyclic with the plan.
  uint64_t improve(NodeId R, std::vector<Candidate> cands,
                   const llvm::DenseSet<uint32_t> &contested) {
    const bool additive = client.nodeAdditive();
    std::vector<Candidate> plan;
    llvm::DenseSet<uint32_t> usedVar;
    int64_t cost = 0; // delta of the plan so far
    unsigned trials = 0;
    bool outOfBudget = false;
    // per slot, in tier order, the written orientation first
    std::stable_sort(cands.begin(), cands.end(),
                     [](const Candidate &a, const Candidate &b) {
                       if (a.slot != b.slot)
                         return a.slot < b.slot;
                       if (a.tier != b.tier)
                         return a.tier < b.tier;
                       return a.written && !b.written;
                     });
    for (size_t i = 0; i < cands.size() && !outOfBudget;) {
      size_t j = i;
      while (j < cands.size() && cands[j].slot == cands[i].slot)
        ++j;
      // the best candidate, and the best whose var is tagged must (taken
      // when no candidate reaches minGain)
      struct Best {
        int idx = -1;
        int64_t gain = 0, delta = 0;
      } best, bestMust;
      // ties: the written orientation, then fewer uses of var (less to
      // rebuild), then the term order
      auto better = [&](const Best &b, size_t c, int64_t gain) {
        if (b.idx < 0 || gain > b.gain)
          return true;
        if (gain != b.gain)
          return false;
        const Candidate &cd = cands[c], &bc = cands[size_t(b.idx)];
        if (bc.written || cd.written)
          return false;
        return A.fanout(cd.var) != A.fanout(bc.var)
                   ? A.fanout(cd.var) < A.fanout(bc.var)
                   : A.termLess(cd.var, bc.var);
      };
      for (size_t c = i; c < j; ++c) {
        const Candidate &cd = cands[c];
        const bool eligible =
            cd.tier == Tier::T2 || cd.tier == Tier::T3 ||
            (cd.tier == Tier::T1 &&
             (!additive || (!cd.written && contested.count(cd.slot))));
        if (!eligible || usedVar.count(cd.var.v))
          continue;
        const Why w = admissible(cd, R);
        if (w != Why::Ok) {
          count(w);
          continue;
        }
        if (trials++ >= o.trials) {
          outOfBudget = true;
          break;
        }
        plan.push_back(cd);
        bool cyclic = false;
        {
          std::vector<llvm::SmallVector<uint32_t, 4>> succ;
          mentionGraph(plan, succ);
          std::vector<uint32_t> comp;
          cyclic = sccs(uint32_t(plan.size()), succ, comp) != plan.size();
        }
        const int64_t d =
            cyclic ? std::numeric_limits<int64_t>::max() : planDelta(plan, R);
        plan.pop_back();
        if (d == std::numeric_limits<int64_t>::max())
          continue;
        const int64_t gain = cost - d;
        if (better(best, c, gain))
          best = {int(c), gain, d};
        if (client.tag(A, cd.var) == Tag::Must && better(bestMust, c, gain))
          bestMust = {int(c), gain, d};
      }
      const Best &take =
          best.idx >= 0 && best.gain >= o.minGain ? best : bestMust;
      if (take.idx >= 0) {
        plan.push_back(cands[size_t(take.idx)]);
        usedVar.insert(cands[size_t(take.idx)].var.v);
        cost = take.delta;
        s.gain += take.gain;
      }
      i = j;
    }
    if (outOfBudget)
      ++s.trialBudget;
    if (plan.empty())
      return 0;
    const uint64_t f = commit(std::move(plan));
    if (f)
      ++s.phases;
    return f;
  }

  uint64_t checkMust() {
    uint64_t left = 0;
    llvm::SmallVector<NodeId, 8> must;
    client.mustSymbols(must);
    // eliminated: x occurs in no root conjunct, or in one that defines it
    // (x = t, t = x, iff, x, not x); read from the arena, not from the
    // eliminated set
    const bool oneRoot = A.numRoots() == 1 && A.op(A.root(0)) == Op::And;
    auto defines = [&](NodeId c, NodeId x) {
      const Op op = A.op(c);
      if (c == x)
        return true;
      if (op == Op::Not)
        return A.arg(c, 0) == x;
      return (op == Op::Eq || op == Op::Iff) && A.arity(c) == 2 &&
             (A.arg(c, 0) == x || A.arg(c, 1) == x);
    };
    for (NodeId x : must) {
      if (!A.alive(x))
        continue;
      if (oneRoot) {
        markAncestors(x, A.root(0), ~0u);
        if (slots.empty() ||
            (slots.size() == 1 && defines(A.arg(A.root(0), slots[0]), x)))
          continue;
      }
      ++left;
    }
    s.mustLeft = left;
    return left;
  }
};

Engine::Engine(Arena &A, Client &client, const Options &o, Stats &s)
    : m(std::make_unique<Impl>(A, client, o, s, m_eliminated)) {}
Engine::~Engine() = default;
void Engine::addTheory(std::unique_ptr<Theory> t) {
  m->theories.push_back(std::move(t));
}
uint64_t Engine::phase() { return m->phase(); }
uint64_t Engine::checkMust() { return m->checkMust(); }

//===----------------------------------------------------------------------===//
// Residual
//===----------------------------------------------------------------------===//

uint64_t
dropDefs(Arena &A, Stats &s, llvm::function_ref<bool(NodeId)> keep,
         llvm::function_ref<void(llvm::ArrayRef<std::pair<NodeId, NodeId>>)>
             onDrop) {
  uint64_t dropped = 0;
  auto droppable = [&](NodeId c, NodeId &x) {
    const Op op = A.op(c);
    if ((op != Op::Eq && op != Op::Iff) || A.arity(c) != 2 || A.fanout(c) != 1)
      return false;
    for (unsigned side = 0; side < 2; ++side) {
      x = A.arg(c, side);
      if (A.op(x) == Op::Atom && A.fanout(x) == 1 && A.arg(c, 1 - side) != x &&
          !(keep && keep(x)))
        return true;
    }
    return false;
  };
  for (bool changed = true; changed;) {
    changed = false;
    if (A.numRoots() != 1)
      break;
    // root conjuncts only (the positive drop's simplest case; nested
    // positive positions are later work); every droppable conjunct of the
    // root in one w step: each atom has one use, its definition, so the
    // definitions are distinct and no term holds another's atom
    const NodeId R = A.root(0);
    if (A.op(R) != Op::And || A.fanout(R) != 1)
      break;
    llvm::SmallVector<NodeId, 16> args(A.args(R).begin(), A.args(R).end());
    llvm::SmallVector<std::pair<NodeId, NodeId>, 16> defs;
    for (unsigned k = 0; k < args.size(); ++k) {
      NodeId x;
      if (!droppable(args[k], x))
        continue;
      defs.push_back({args[k], x});
      args[k] = A.mkBool(true);
    }
    if (defs.empty())
      break;
    const NodeId b = A.mkShared(Op::And, A.sort(R), A.param(R), args);
    if (b == R || A.fanout(b) != 0)
      break; // b is in use elsewhere: not a fresh root (rare)
    if (onDrop)
      onDrop(defs);
    A.weaken(R, b, defs, "drop-def");
    A.collect(R);
    dropped += defs.size();
    changed = true;
  }
  s.dropped += dropped;
  return dropped;
}

namespace {
/// The conjuncts of \p conj that drop-def removes, to its fixpoint (a trial
/// dereference: uses lost by the dropped conjuncts), and the nodes freed
/// (the dropped conjuncts and the nodes only they use).
void dropClosure(const Arena &A, const std::vector<NodeId> &conj,
                 llvm::function_ref<bool(NodeId)> keep,
                 std::vector<uint8_t> &dropped, llvm::DenseSet<uint32_t> &freed,
                 uint64_t &count) {
  llvm::DenseMap<uint32_t, int64_t> lost;
  auto uses = [&](NodeId n) { return int64_t(A.fanout(n)) - lost.lookup(n.v); };
  dropped.assign(conj.size(), 0);
  auto deref = [&](NodeId c) {
    llvm::SmallVector<NodeId, 32> work{c};
    lost[c.v] += 1;
    while (!work.empty()) {
      NodeId m = work.pop_back_val();
      if (uses(m) > 0 || !freed.insert(m.v).second)
        continue;
      for (NodeId a : A.args(m)) {
        lost[a.v] += 1;
        work.push_back(a);
      }
    }
  };
  for (bool changed = true; changed;) {
    changed = false;
    for (size_t k = 0; k < conj.size(); ++k) {
      const NodeId c = conj[k];
      if (dropped[k] || uses(c) != 1)
        continue;
      const Op op = A.op(c);
      if ((op != Op::Eq && op != Op::Iff) || A.arity(c) != 2)
        continue;
      bool ok = false;
      for (unsigned side = 0; side < 2 && !ok; ++side) {
        const NodeId x = A.arg(c, side), t = A.arg(c, 1 - side);
        ok =
            A.op(x) == Op::Atom && x != t && uses(x) == 1 && !(keep && keep(x));
      }
      if (!ok)
        continue;
      dropped[k] = 1;
      ++count;
      deref(c);
      changed = true;
    }
  }
}
} // namespace

std::vector<NodeId> pendingDrops(const Arena &A,
                                 llvm::function_ref<bool(NodeId)> keep,
                                 uint64_t *defs) {
  std::vector<NodeId> out;
  if (defs)
    *defs = 0;
  if (A.numRoots() != 1)
    return out;
  const NodeId R = A.root(0);
  if (A.op(R) != Op::And || A.fanout(R) != 1)
    return out;
  const std::vector<NodeId> conj(A.args(R).begin(), A.args(R).end());
  std::vector<uint8_t> dropped;
  llvm::DenseSet<uint32_t> freed;
  uint64_t count = 0;
  dropClosure(A, conj, keep, dropped, freed, count);
  if (defs)
    *defs = count;
  out.reserve(freed.size());
  for (uint32_t n : freed)
    out.push_back(NodeId(n));
  std::sort(out.begin(), out.end(),
            [](NodeId a, NodeId b) { return a.v < b.v; });
  return out;
}

Residual residualCost(const Arena &A) {
  Residual r;
  if (A.numRoots() != 1)
    return r;
  const NodeId R = A.root(0);
  std::vector<NodeId> conj;
  if (A.op(R) == Op::And)
    conj.assign(A.args(R).begin(), A.args(R).end());
  else
    conj.push_back(R);
  std::vector<uint8_t> dropped;
  llvm::DenseSet<uint32_t> freed;
  dropClosure(A, conj, nullptr, dropped, freed, r.droppable);
  // the cone of the kept conjuncts
  llvm::DenseSet<uint32_t> seen;
  llvm::SmallVector<NodeId, 64> stack;
  uint64_t kept = 0;
  for (size_t k = 0; k < conj.size(); ++k)
    if (!dropped[k]) {
      stack.push_back(conj[k]);
      ++kept;
    }
  while (!stack.empty()) {
    NodeId m = stack.pop_back_val();
    if (!seen.insert(m.v).second)
      continue;
    r.cost += rw::adderCost(A, m);
    for (NodeId a : A.args(m))
      stack.push_back(a);
  }
  if (A.op(R) == Op::And && kept > 1)
    r.cost += kept - 1;
  return r;
}

} // namespace solve
} // namespace arena
} // namespace expr
