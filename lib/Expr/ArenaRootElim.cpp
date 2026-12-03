// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

// Root elimination (RootElim.hh; docs/design/Arena.md, "Root elimination").
#include "sea/Expr/Arena/Machine.hh"
#include "sea/Expr/Arena/RootElim.hh"

#include <cassert>

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallVector.h"

namespace expr {
namespace arena {

namespace {

bool isConstLeaf(const Arena &A, NodeId n) {
  const Op o = A.op(n);
  return o == Op::Num || o == Op::True || o == Op::False;
}

/// The kinds of definitions, in the order a round uses them.
enum class Kind { Const, Lit, ConstTerm, Atom, Term, None };

const char *kindLabel(Kind k) {
  switch (k) {
  case Kind::Const:
    return "root-elim.const";
  case Kind::Lit:
    return "root-elim.lit";
  case Kind::ConstTerm:
    return "root-elim.const-term";
  case Kind::Atom:
    return "root-elim.atom";
  case Kind::Term:
    return "root-elim.term";
  case Kind::None:
    break;
  }
  return "root-elim";
}

bool isConstKind(Kind k) {
  return k == Kind::Const || k == Kind::Lit || k == Kind::ConstTerm;
}

/// A definition read from a conjunct: x := t. The pair is the one the
/// checker's subst class takes from the conjunct ((p, q) of = / iff, (l,
/// false) of not l, (c, true) of another conjunct c).
struct Def {
  Kind kind = Kind::None;
  NodeId x, t;
  /// t is the Boolean constant \p boolVal and may not exist yet (t invalid):
  /// tryAt makes it inside its speculation, so a candidate that does not
  /// fire makes no node.
  bool boolConst = false;
  bool boolVal = false;
};

/// The definition conjunct \p c gives, if any (\p A's true / false shared).
Def classify(Arena &A, NodeId c, const RootElimOptions &o) {
  Def d;
  const Op op = A.op(c);
  auto bconst = [&](Kind kind, NodeId x, bool v) {
    Def r{kind, x,
          A.lookupShared(v ? Op::True : Op::False, Sort::boolean(), 0, {})};
    r.boolConst = true;
    r.boolVal = v;
    return r;
  };
  auto atom = [&](NodeId n) { return A.op(n) == Op::Atom; };
  if (op == Op::Atom) {
    if (A.sort(c).isBool())
      d = bconst(Kind::Lit, c, true);
    return d;
  }
  if (op == Op::Not) {
    NodeId p = A.arg(c, 0);
    if (atom(p))
      d = bconst(Kind::Lit, p, false);
    else if (o.constTerms && !isConstLeaf(A, p))
      d = bconst(Kind::ConstTerm, p, false);
    return d;
  }
  if (op == Op::Eq || op == Op::Iff) {
    NodeId a = A.arg(c, 0), b = A.arg(c, 1);
    const bool ca = isConstLeaf(A, a), cb = isConstLeaf(A, b);
    if (ca && cb)
      return d;
    if (ca || cb) {
      NodeId x = ca ? b : a, t = ca ? a : b;
      if (atom(x))
        d = {Kind::Const, x, t};
      else if (o.constTerms)
        d = {Kind::ConstTerm, x, t};
      return d;
    }
    if (atom(a) && atom(b)) {
      // eliminate the atom with fewer uses (less to rebuild); ties: keep
      // the one first in the term order
      const uint32_t fa = A.fanout(a), fb = A.fanout(b);
      const bool elimA = fa != fb ? fa < fb : A.termLess(b, a);
      d = {Kind::Atom, elimA ? a : b, elimA ? b : a};
      return d;
    }
    if (atom(a))
      d = {Kind::Term, a, b};
    else if (atom(b))
      d = {Kind::Term, b, a};
    return d;
  }
  // another Boolean conjunct: (c, true); the class reads = / iff / not
  // otherwise, and true / false are no definition
  if (o.constTerms && A.sort(c).isBool() && op != Op::True && op != Op::False &&
      op != Op::Neq)
    d = bconst(Kind::ConstTerm, c, true);
  return d;
}

class RootElim {
  Arena &A;
  const RootElimOptions &o;
  RootElimStats &s;
  llvm::DenseSet<uint32_t> &eliminated;
  /// ancestors of the current x: mark[n] == stamp
  std::vector<uint32_t> mark;
  uint32_t stamp = 0;
  std::vector<uint32_t> seen; ///< cone walks of t: seen[n] == seenStamp
  uint32_t seenStamp = 0;

public:
  RootElim(Arena &a, const RootElimOptions &opt, RootElimStats &st,
           llvm::DenseSet<uint32_t> &el)
      : A(a), o(opt), s(st), eliminated(el) {}

  uint64_t round();

private:
  bool marked(NodeId n) const {
    return n.v < mark.size() && mark[n.v] == stamp;
  }
  /// marks the nodes above \p x (its users, transitively)
  void markAncestors(NodeId x);
  /// t's cone within the size bound and free of eliminated atoms
  /// (non-constant definitions); \p tooBig / \p hasElim say which failed
  void walkDef(NodeId t, bool &tooBig, bool &hasElim);
  /// tries the definition at conjunct \p k of the current root
  bool tryAt(unsigned k, Kind want);
};

void RootElim::markAncestors(NodeId x) {
  if (mark.size() < A.size())
    mark.resize(A.size(), 0);
  if (++stamp == 0) {
    std::fill(mark.begin(), mark.end(), 0);
    stamp = 1;
  }
  llvm::SmallVector<NodeId, 32> stack{x};
  while (!stack.empty()) {
    NodeId m = stack.pop_back_val();
    for (auto [u, slot] : A.users(m)) {
      (void)slot;
      if (mark[u.v] != stamp) {
        mark[u.v] = stamp;
        stack.push_back(u);
      }
    }
  }
}

void RootElim::walkDef(NodeId t, bool &tooBig, bool &hasElim) {
  tooBig = hasElim = false;
  if (seen.size() < A.size())
    seen.resize(A.size(), 0);
  if (++seenStamp == 0) {
    std::fill(seen.begin(), seen.end(), 0);
    seenStamp = 1;
  }
  uint64_t count = 0;
  llvm::SmallVector<NodeId, 32> stack{t};
  while (!stack.empty()) {
    NodeId m = stack.pop_back_val();
    if (seen[m.v] == seenStamp)
      continue;
    seen[m.v] = seenStamp;
    if (o.maxDefNodes && ++count > o.maxDefNodes) {
      tooBig = true;
      return;
    }
    if (A.op(m) == Op::Atom && eliminated.count(m.v)) {
      hasElim = true;
      return;
    }
    for (NodeId a : A.args(m))
      stack.push_back(a);
  }
}

bool RootElim::tryAt(unsigned k, Kind want) {
  const NodeId R = A.root(0);
  const NodeId ck = A.arg(R, k);
  const Def d = classify(A, ck, o);
  if (d.kind != want)
    return false;
  const NodeId x = d.x;
  NodeId t = d.t;
  // does x occur outside conjunct k? (cheap test first: one use is ck's)
  if (A.fanout(x) < 2 && A.fanout(ck) < 2)
    return false;
  markAncestors(x);
  const unsigned n = A.arity(R);
  bool needed = false;
  for (unsigned i = 0; i < n && !needed; ++i)
    if (i != k) {
      NodeId a = A.arg(R, i);
      needed = a == x || marked(a);
    }
  if (!needed)
    return false;
  if (t == x || marked(t)) {
    ++s.skipOccurs;
    return false;
  }
  if (!isConstKind(d.kind)) {
    if (eliminated.count(x.v)) {
      ++s.skipEliminated;
      return false;
    }
    bool tooBig, hasElim;
    walkDef(t, tooBig, hasElim);
    if (tooBig) {
      ++s.skipSize;
      return false;
    }
    if (hasElim) {
      ++s.skipEliminated;
      return false;
    }
  }

  // the substitution, in a speculation: every ancestor of x outside
  // conjunct k is rebuilt over its rebuilt arguments (find-or-make), x
  // becomes t. Gain: adderCost of the old ancestors (they die; ck stays)
  // minus that of the new nodes, a node whose arguments are all constants
  // (or an = / iff of one node, an and / or / => with an absorbing true /
  // false) made at no cost, and an ite of a constant condition too: the
  // size rules fold them. An estimate: values other than true / false
  // are not computed, and what other rules make of the result is not seen.
  int64_t gain = 0;
  llvm::DenseMap<uint32_t, NodeId> memo;
  // folds by an estimate: 0 none, 1 a constant, 2 an ite of a constant
  // condition (the node goes, its branch stays); \p cs: the nodes of the
  // same side found constant so far
  auto folds = [&](NodeId v, const llvm::DenseSet<uint32_t> &cs) -> int {
    auto isConst = [&](NodeId a) { return isConstLeaf(A, a) || cs.count(a.v); };
    bool allConst = A.arity(v) > 0;
    bool hasTrue = false, hasFalse = false;
    for (NodeId a : A.args(v)) {
      allConst = allConst && isConst(a);
      hasTrue = hasTrue || A.op(a) == Op::True;
      hasFalse = hasFalse || A.op(a) == Op::False;
    }
    const Op op = A.op(v);
    // an absorbing Boolean constant (true in an or, false in an and, an
    // implication from false or to true)
    const bool absorbed =
        (op == Op::Or && hasTrue) || (op == Op::And && hasFalse) ||
        (op == Op::Implies &&
         (A.op(A.arg(v, 0)) == Op::False || A.op(A.arg(v, 1)) == Op::True));
    if (allConst || absorbed ||
        ((op == Op::Eq || op == Op::Iff) && A.arg(v, 0) == A.arg(v, 1)))
      return 1;
    if (op == Op::Ite && isConst(A.arg(v, 0)))
      return 2;
    return 0;
  };
  // the old side counts the same way: a fold the size rules could make
  // already (none after a size phase; within a round, an earlier step's)
  // is not this step's gain
  llvm::DenseSet<uint32_t> oldConst, constish, counted;
  Arena::Speculation spec(A);
  if (d.boolConst && !t.valid())
    t = A.mkBool(d.boolVal);
  auto made = [&](NodeId old, NodeId v) {
    if (old != ck) {
      const int f = folds(old, oldConst);
      if (f == 1)
        oldConst.insert(old.v);
      if (!f)
        gain += int64_t(rw::adderCost(A, old));
    }
    if (!A.tentative(v) || !counted.insert(v.v).second)
      return;
    const int f = folds(v, constish);
    if (f == 1)
      constish.insert(v.v);
    if (!f)
      gain -= int64_t(rw::adderCost(A, v));
  };
  // iterative post-order over the marked nodes below the root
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
      made(u, v);
      memo[u.v] = v;
    }
    return memo.lookup(top.v);
  };
  llvm::SmallVector<NodeId, 16> rootArgs;
  for (unsigned i = 0; i < n; ++i) {
    NodeId a = A.arg(R, i);
    rootArgs.push_back(i == k ? a : rebuild(a));
  }
  NodeId R2 = A.mkShared(Op::And, A.sort(R), A.param(R), rootArgs);
  made(R, R2);
  if ((!isConstKind(d.kind) || o.constCosted) && gain < o.minGain) {
    ++s.skipGain;
    return false; // spec rejects: no trace
  }
  uint64_t newNodes = counted.size();
  spec.commit({R2});
  Firing f;
  f.cls = "subst";
  f.adv.push_back(int64_t(k));
  A.replace(R, R2, Reason(Rule(kindLabel(d.kind)), f));
  A.collect(R);
  ++s.fired;
  s.made += newNodes;
  s.gain += gain;
  switch (d.kind) {
  case Kind::Const:
    ++s.firedConst;
    break;
  case Kind::Lit:
    ++s.firedLit;
    break;
  case Kind::ConstTerm:
    ++s.firedConstTerm;
    break;
  case Kind::Atom:
    ++s.firedAtom;
    break;
  case Kind::Term:
    ++s.firedTerm;
    break;
  case Kind::None:
    break;
  }
  if (!isConstKind(d.kind))
    eliminated.insert(x.v);
  return true;
}

uint64_t RootElim::round() {
  assert(!A.inSpeculation());
  if (A.numRoots() != 1 || A.op(A.root(0)) != Op::And)
    return 0;
  uint64_t fired = 0;
  // constants first, then atom = atom, then atom = term; positions are
  // stable within a round (a step keeps the root's arity)
  for (Kind want :
       {Kind::Const, Kind::Lit, Kind::ConstTerm, Kind::Atom, Kind::Term}) {
    const unsigned n = A.arity(A.root(0));
    for (unsigned k = 0; k < n; ++k)
      fired += tryAt(k, want);
  }
  if (fired)
    ++s.rounds;
  return fired;
}

} // namespace

uint64_t rootElimRound(Arena &A, const RootElimOptions &o, RootElimStats &s,
                       llvm::DenseSet<uint32_t> &eliminated) {
  return RootElim(A, o, s, eliminated).round();
}

} // namespace arena
} // namespace expr
