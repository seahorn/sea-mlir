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
enum class Kind { Const, Lit, ConstTerm, Atom, Term, TermTerm, None };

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
  case Kind::TermTerm:
    return "root-elim.term-term";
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
    else if (o.termTerms) {
      // neither side an atom or a constant: the base orientation replaces
      // the side of higher rank (toward smaller terms), ties by the term
      // order; tryAt costs the other one too
      const bool aUp =
          A.rank(a) != A.rank(b) ? A.rank(a) > A.rank(b) : A.termLess(b, a);
      d = {Kind::TermTerm, aUp ? a : b, aUp ? b : a};
    }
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
  rw::Machine *M;
  /// ancestors of the current x: mark[n] == stamp
  std::vector<uint32_t> mark;
  uint32_t stamp = 0;
  std::vector<uint32_t> seen; ///< cone walks of t: seen[n] == seenStamp
  uint32_t seenStamp = 0;
  /// the slots of the root, other than k, whose conjunct holds x (sorted;
  /// markAncestors)
  llvm::SmallVector<unsigned, 8> slots;

public:
  RootElim(Arena &a, const RootElimOptions &opt, RootElimStats &st,
           llvm::DenseSet<uint32_t> &el, rw::Machine *m)
      : A(a), o(opt), s(st), eliminated(el), M(m) {}

  uint64_t round();

private:
  bool marked(NodeId n) const {
    return n.v < mark.size() && mark[n.v] == stamp;
  }
  /// marks the nodes above \p x (its users, transitively) and collects the
  /// slots of root \p R other than \p k that reach x
  void markAncestors(NodeId x, NodeId R, unsigned k);
  /// t's cone within the size bound and free of eliminated nodes
  /// (non-constant definitions); \p tooBig / \p hasElim say which failed
  void walkDef(NodeId t, bool &tooBig, bool &hasElim);
  /// why a definition x := t at conjunct k cannot be used
  enum class Why { Ok, Quiet, Occurs, Eliminated, Size };
  /// the checks of x := t at conjunct \p k; Ok leaves x's ancestors marked
  /// and the slots set
  Why check(Kind kind, NodeId x, NodeId t, unsigned k);
  void count(Why w);
  /// The substitution x := t at conjunct k in a speculation (the slots and
  /// marks of check). FoldsDecide: the base step, the folds estimate and
  /// the commit if the gain allows it; FoldsEstimate: the estimate only;
  /// Commit: the commit, no estimate. \p gain: the folds estimate.
  enum class Mode { FoldsDecide, FoldsEstimate, Commit };
  bool build(Kind kind, NodeId x, NodeId t, const Def &d, unsigned k, Mode mode,
             int64_t &gain);
  /// Estimate::Trial: the gain of x := t at conjunct k with the size rules
  /// applied to the rebuilt nodes, by a trial dereference; no trace
  int64_t trialGain(NodeId x, NodeId t, const Def &d, unsigned k);
  /// the size rules at the new node \p v (port order, first that changes
  /// it), to a node that exists, no rule, or trialSteps firings
  NodeId normalize(NodeId v);
  /// tries the definition at conjunct \p k of the current root
  bool tryAt(unsigned k, Kind want);
  void fired(Kind kind, NodeId x, int64_t gain, uint64_t newNodes);
};

void RootElim::markAncestors(NodeId x, NodeId R, unsigned k) {
  if (mark.size() < A.size())
    mark.resize(A.size(), 0);
  if (++stamp == 0) {
    std::fill(mark.begin(), mark.end(), 0);
    stamp = 1;
  }
  slots.clear();
  llvm::SmallVector<NodeId, 32> stack{x};
  while (!stack.empty()) {
    NodeId m = stack.pop_back_val();
    for (auto [u, slot] : A.users(m)) {
      if (u == R && slot != k)
        slots.push_back(slot);
      if (mark[u.v] != stamp) {
        mark[u.v] = stamp;
        stack.push_back(u);
      }
    }
  }
  llvm::sort(slots);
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
    // atoms, and terms under termTerms (the set holds only atoms without)
    if (eliminated.count(m.v)) {
      hasElim = true;
      return;
    }
    for (NodeId a : A.args(m))
      stack.push_back(a);
  }
}

RootElim::Why RootElim::check(Kind kind, NodeId x, NodeId t, unsigned k) {
  const NodeId R = A.root(0);
  const NodeId ck = A.arg(R, k);
  // does x occur outside conjunct k? (cheap test first: one use is ck's)
  if (A.fanout(x) < 2 && A.fanout(ck) < 2)
    return Why::Quiet;
  // the slots are found by the walk of x's users, not by a scan of the
  // root's arguments: the work is the ancestors of x, not the arity
  markAncestors(x, R, k);
  if (slots.empty())
    return Why::Quiet;
  if (t == x || marked(t))
    return Why::Occurs;
  if (!isConstKind(kind)) {
    if (eliminated.count(x.v))
      return Why::Eliminated;
    bool tooBig, hasElim;
    walkDef(t, tooBig, hasElim);
    if (tooBig)
      return Why::Size;
    if (hasElim)
      return Why::Eliminated;
  }
  return Why::Ok;
}

void RootElim::count(Why w) {
  switch (w) {
  case Why::Occurs:
    ++s.skipOccurs;
    break;
  case Why::Eliminated:
    ++s.skipEliminated;
    break;
  case Why::Size:
    ++s.skipSize;
    break;
  case Why::Ok:
  case Why::Quiet:
    break;
  }
}

void RootElim::fired(Kind kind, NodeId x, int64_t gain, uint64_t newNodes) {
  ++s.fired;
  s.made += newNodes;
  s.gain += gain;
  switch (kind) {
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
  case Kind::TermTerm:
    ++s.firedTermTerm;
    break;
  case Kind::None:
    break;
  }
  if (!isConstKind(kind))
    eliminated.insert(x.v);
}

bool RootElim::build(Kind kind, NodeId x, NodeId t, const Def &d, unsigned k,
                     Mode mode, int64_t &gain) {
  const NodeId R = A.root(0);
  const NodeId ck = A.arg(R, k);
  const bool estimate = mode != Mode::Commit;
  // the substitution, in a speculation: every ancestor of x outside
  // conjunct k is rebuilt over its rebuilt arguments (find-or-make), x
  // becomes t. Gain: adderCost of the old ancestors (they die; ck stays)
  // minus that of the new nodes, a node whose arguments are all constants
  // (or an = / iff of one node, an and / or / => with an absorbing true /
  // false) made at no cost, and an ite of a constant condition too: the
  // size rules fold them. An estimate: values other than true / false
  // are not computed, and what other rules make of the result is not seen.
  gain = 0;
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
    if (!estimate) {
      if (A.tentative(v))
        counted.insert(v.v);
      return;
    }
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
  // only the slots that hold x change (in slot order, as a scan of every
  // argument would rebuild them)
  llvm::SmallVector<NodeId, 16> rootArgs(A.args(R).begin(), A.args(R).end());
  for (unsigned i : slots)
    rootArgs[i] = rebuild(rootArgs[i]);
  NodeId R2 = A.mkShared(Op::And, A.sort(R), A.param(R), rootArgs);
  made(R, R2);
  if (mode == Mode::FoldsEstimate)
    return false; // spec rejects: no trace
  if (mode == Mode::FoldsDecide && (!isConstKind(kind) || o.constCosted) &&
      gain < o.minGain) {
    ++s.skipGain;
    return false; // spec rejects: no trace
  }
  uint64_t newNodes = counted.size();
  spec.commit({R2});
  Firing f;
  f.cls = "subst";
  f.adv.push_back(int64_t(k));
  A.replace(R, R2, Reason(Rule(kindLabel(kind)), f));
  A.collect(R);
  return fired(kind, x, gain, newNodes), true;
}

NodeId RootElim::normalize(NodeId v) {
  const rw::RuleSet &rules = *M->rules();
  for (unsigned step = 0; step < o.trialSteps && A.tentative(v); ++step) {
    bool changed = false;
    for (unsigned ri : rules.byOp[size_t(A.op(v))]) {
      const rw::RuleDef &r = rules.rules[ri];
      // a rule with a cost of its own is judged by that cost, and the
      // trial counts adderCost only: it takes no step of such a rule
      // (docs/design/Arena.md, "Per-rule costs")
      if (r.cost)
        continue;
      rw::Candidate c;
      c.rule = ri;
      c.rec.ruleId = int32_t(ri);
      // a new node has no users yet, and an arena node's fanout after the
      // commit is not known: a fanout read (in the match or the build)
      // answers "shared", so the rule opens no node for its fanout (lin.sum
      // still opens a linear node whose bases meet another argument's: the
      // cancellation of (y + 1) - y)
      M->setFanoutGuard(true, /*assumeShared=*/true);
      bool ok = M->match(r, v, c);
      NodeId out;
      const char *label = nullptr;
      ok = ok && M->build(r, c, out, label);
      const bool fan = M->fanoutRead();
      M->setFanoutGuard(false);
      if (!ok || !out.valid() || out == v)
        continue;
      if (fan)
        ++s.trialFanout;
      ++s.trialSteps;
      v = out;
      changed = true;
      break;
    }
    if (!changed)
      break;
  }
  return v;
}

int64_t RootElim::trialGain(NodeId x, NodeId t, const Def &d, unsigned k) {
  ++s.trials;
  const NodeId R = A.root(0);
  const uint32_t before = A.size();
  Arena::Speculation spec(A);
  if (d.boolConst && !t.valid())
    t = A.mkBool(d.boolVal);
  llvm::DenseMap<uint32_t, NodeId> memo;
  // post-order over the marked nodes below the root, each new node
  // normalized by the size rules before its users are rebuilt over it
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
        v = normalize(v);
      memo[u.v] = v;
    }
    return memo.lookup(top.v);
  };
  llvm::SmallVector<NodeId, 8> outs;
  for (unsigned i : slots)
    outs.push_back(rebuild(A.arg(R, i)));
  // the new nodes a commit would keep: reachable from the new conjuncts
  llvm::DenseSet<uint32_t> kept;
  llvm::SmallVector<NodeId, 32> stack;
  for (NodeId b : outs)
    if (A.tentative(b))
      stack.push_back(b);
  int64_t gain = 0;
  while (!stack.empty()) {
    NodeId m = stack.pop_back_val();
    if (!kept.insert(m.v).second)
      continue;
    gain -= int64_t(rw::adderCost(A, m));
    for (NodeId a : A.args(m))
      if (A.tentative(a))
        stack.push_back(a);
  }
  // trial dereference: the uses an arena node loses (by the dropped new
  // nodes, by the old root at the changed slots; the new root's uses
  // count back); a node whose fanout drops to 0 is freed, and its
  // arguments lose a use. The root and its replacement cost the same.
  llvm::DenseMap<uint32_t, int64_t> lost;
  llvm::SmallVector<NodeId, 32> work;
  auto lose = [&](NodeId a, int64_t by) {
    if (A.tentative(a))
      return;
    lost[a.v] += by;
    if (by > 0)
      work.push_back(a);
  };
  for (uint32_t id = before; id < A.size(); ++id) {
    const NodeId m(id);
    if (!A.alive(m) || !A.tentative(m) || kept.count(id))
      continue;
    for (NodeId a : A.args(m))
      lose(a, 1);
  }
  for (size_t j = 0; j < slots.size(); ++j) {
    lose(A.arg(R, slots[j]), 1);
    lose(outs[j], -1);
  }
  llvm::DenseSet<uint32_t> freed;
  while (!work.empty()) {
    NodeId m = work.pop_back_val();
    if (freed.count(m.v) || int64_t(A.fanout(m)) - lost.lookup(m.v) > 0)
      continue;
    freed.insert(m.v);
    gain += int64_t(rw::adderCost(A, m));
    for (NodeId a : A.args(m))
      lose(a, 1);
  }
  spec.reject();
  return gain;
}

bool RootElim::tryAt(unsigned k, Kind want) {
  const NodeId R = A.root(0);
  const NodeId ck = A.arg(R, k);
  const Def d = classify(A, ck, o);
  if (d.kind != want)
    return false;
  const bool costed = !isConstKind(d.kind) || o.constCosted;
  const bool twoWays =
      o.termTerms && (d.kind == Kind::Term || d.kind == Kind::TermTerm);
  if (!twoWays && o.estimate == RootElimOptions::Estimate::Folds) {
    // the base step: one orientation, the folds estimate in the build
    const Why w = check(d.kind, d.x, d.t, k);
    if (w != Why::Ok)
      return count(w), false;
    int64_t gain;
    return build(d.kind, d.x, d.t, d, k, Mode::FoldsDecide, gain);
  }
  // the orientations: x := t, and t := x for T = t (termTerms)
  struct Ori {
    NodeId x, t;
    Kind kind;
  };
  llvm::SmallVector<Ori, 2> oris{{d.x, d.t, d.kind}};
  if (twoWays)
    oris.push_back({d.t, d.x, Kind::TermTerm});
  int best = -1;
  int64_t bestGain = 0;
  Why why = Why::Quiet;
  for (unsigned i = 0; i < oris.size(); ++i) {
    const Ori &r = oris[i];
    const Why w = check(r.kind, r.x, r.t, k);
    if (w != Why::Ok) {
      if (why == Why::Quiet)
        why = w;
      continue;
    }
    int64_t gain = 0;
    if (costed) {
      if (o.estimate == RootElimOptions::Estimate::Trial)
        gain = trialGain(r.x, r.t, d, k);
      else
        build(r.kind, r.x, r.t, d, k, Mode::FoldsEstimate, gain);
    }
    // ties: the base orientation
    if (best < 0 || gain > bestGain) {
      best = int(i);
      bestGain = gain;
    }
  }
  if (best < 0)
    return count(why), false;
  if (costed && bestGain < o.minGain) {
    ++s.skipGain;
    return false;
  }
  const Ori &r = oris[best];
  // the marks and slots of the chosen orientation
  if (oris.size() > 1) {
    [[maybe_unused]] const Why again = check(r.kind, r.x, r.t, k);
    assert(again == Why::Ok && "the checks passed above");
  }
  if (best > 0 && d.kind == Kind::Term)
    ++s.reversed;
  int64_t unused;
  const bool ok = build(r.kind, r.x, r.t, d, k, Mode::Commit, unused);
  if (ok)
    s.gain += bestGain;
  return ok;
}

uint64_t RootElim::round() {
  assert(!A.inSpeculation());
  if (A.numRoots() != 1 || A.op(A.root(0)) != Op::And)
    return 0;
  const bool trial = o.estimate == RootElimOptions::Estimate::Trial;
  if (trial && (!M || !M->rules()))
    fatalArena("root-elim", "the trial estimate needs the size rules");
  uint64_t fired = 0;
  // constants first, then atom = atom, then atom = term (then T = t);
  // positions are stable within a round (a step keeps the root's arity).
  // Trial: the costed kinds only in a round without a constant step, so
  // that their trial sees the size rules' normal form of the arena
  llvm::SmallVector<Kind, 6> kinds{Kind::Const, Kind::Lit, Kind::ConstTerm,
                                   Kind::Atom, Kind::Term};
  if (o.termTerms)
    kinds.push_back(Kind::TermTerm);
  uint64_t firedConst = 0;
  for (Kind want : kinds) {
    if (trial && !isConstKind(want) && firedConst)
      break;
    const unsigned n = A.arity(A.root(0));
    uint64_t f = 0;
    for (unsigned k = 0; k < n; ++k)
      f += tryAt(k, want);
    fired += f;
    if (isConstKind(want))
      firedConst += f;
  }
  if (fired)
    ++s.rounds;
  return fired;
}

} // namespace

uint64_t rootElimRound(Arena &A, const RootElimOptions &o, RootElimStats &s,
                       llvm::DenseSet<uint32_t> &eliminated, rw::Machine *M) {
  return RootElim(A, o, s, eliminated, M).round();
}

} // namespace arena
} // namespace expr
