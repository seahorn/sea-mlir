// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- ArenaLinEq.cpp - linear equations as canonical differences --------===//
//
// include/sea/Expr/Arena/LinEq.hh has the contract; docs/design/Arena.md,
// "Linear equations", the design and the results. Prototype.
//
//===----------------------------------------------------------------------===//

#include "sea/Expr/Arena/LinEq.hh"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLExtras.h"

#include <algorithm>
#include <vector>

namespace expr {
namespace arena {
namespace {

mpz_class pow2(unsigned w) {
  mpz_class r;
  mpz_ui_pow_ui(r.get_mpz_t(), 2, w);
  return r;
}

mpz_class modW(const mpz_class &v, unsigned w) {
  mpz_class r;
  mpz_fdiv_r_2exp(r.get_mpz_t(), v.get_mpz_t(), w);
  return r;
}

unsigned bitLen(const mpz_class &v) {
  return v == 0 ? 0 : unsigned(mpz_sizeinbase(v.get_mpz_t(), 2));
}

unsigned ceilLog2(unsigned k) {
  unsigned r = 0;
  while ((1u << r) < k)
    ++r;
  return r;
}

/// A linear form mod 2^w: coefficient per base (node id, sorted), constant.
struct Form {
  std::vector<std::pair<uint32_t, mpz_class>> terms;
  mpz_class c;
  bool over = false; ///< more than maxBases bases
};

class LinEq {
public:
  LinEq(Arena &A, const LinEqOptions &o, LinEqStats &s) : A(A), o(o), s(s) {}
  uint64_t run();

private:
  Arena &A;
  const LinEqOptions &o;
  LinEqStats &s;

  unsigned width(NodeId n) const { return A.sort(n).width(); }
  bool isNum(NodeId n) const { return A.op(n) == Op::Num; }

  /// x * k, a binary bvmul with one numeral argument
  bool mulByNum(NodeId n, NodeId &x, mpz_class &k) const {
    if (A.op(n) != Op::BMul || A.arity(n) != 2)
      return false;
    for (unsigned i = 0; i < 2; ++i)
      if (isNum(A.arg(n, i)) && !isNum(A.arg(n, 1 - i))) {
        k = A.numValue(A.arg(n, i));
        x = A.arg(n, 1 - i);
        return true;
      }
    return false;
  }
  bool linOp(NodeId n) const {
    NodeId x;
    mpz_class k;
    const Op op = A.op(n);
    return op == Op::BAdd || op == Op::BSub || op == Op::BNeg ||
           mulByNum(n, x, k);
  }

  // ---- linear forms (memo per node) --------------------------------------
  llvm::DenseMap<uint32_t, Form> forms;
  const Form &formOf(NodeId n);
  static void addScaled(Form &acc, const Form &f, const mpz_class &k,
                        unsigned w, unsigned cap);

  // ---- the estimate --------------------------------------------------------
  std::vector<uint32_t> ewMemo; ///< 0: not computed, else e + 1
  unsigned ew(NodeId n);        ///< bits that may be nonzero (unsigned)
  unsigned ewOne(NodeId n);     ///< ew of n, its arguments' known
  unsigned sigw(NodeId n);      ///< bits that are not copies of one bit
  uint64_t aig(NodeId n);
};

void LinEq::addScaled(Form &acc, const Form &f, const mpz_class &k, unsigned w,
                      unsigned cap) {
  acc.over |= f.over;
  acc.c = modW(acc.c + k * f.c, w);
  std::vector<std::pair<uint32_t, mpz_class>> out;
  out.reserve(acc.terms.size() + f.terms.size());
  size_t i = 0, j = 0;
  while (i < acc.terms.size() || j < f.terms.size()) {
    if (j >= f.terms.size() ||
        (i < acc.terms.size() && acc.terms[i].first < f.terms[j].first)) {
      out.push_back(std::move(acc.terms[i++]));
    } else if (i >= acc.terms.size() || f.terms[j].first < acc.terms[i].first) {
      mpz_class v = modW(k * f.terms[j].second, w);
      if (v != 0)
        out.emplace_back(f.terms[j].first, std::move(v));
      ++j;
    } else {
      mpz_class v = modW(acc.terms[i].second + k * f.terms[j].second, w);
      if (v != 0)
        out.emplace_back(acc.terms[i].first, std::move(v));
      ++i, ++j;
    }
  }
  acc.terms = std::move(out);
  if (acc.terms.size() > cap)
    acc.over = true;
}

const Form &LinEq::formOf(NodeId root) {
  // post order over linear nodes
  std::vector<std::pair<NodeId, bool>> stack{{root, false}};
  while (!stack.empty()) {
    auto [n, done] = stack.back();
    stack.pop_back();
    if (forms.count(n.v))
      continue;
    const unsigned w = width(n);
    NodeId x;
    mpz_class k;
    if (isNum(n)) {
      Form f;
      f.c = modW(A.numValue(n), w);
      forms[n.v] = std::move(f);
      continue;
    }
    if (!linOp(n)) {
      Form f;
      f.terms.emplace_back(n.v, mpz_class(1L));
      forms[n.v] = std::move(f);
      continue;
    }
    if (!done) {
      stack.push_back({n, true});
      for (NodeId a : A.args(n))
        if (!forms.count(a.v))
          stack.push_back({a, false});
      continue;
    }
    Form f;
    const unsigned cap = o.maxBases;
    if (mulByNum(n, x, k)) {
      addScaled(f, forms[x.v], k, w, cap);
    } else if (A.op(n) == Op::BNeg) {
      addScaled(f, forms[A.arg(n, 0).v], mpz_class(-1L), w, cap);
    } else if (A.op(n) == Op::BSub) {
      addScaled(f, forms[A.arg(n, 0).v], mpz_class(1L), w, cap);
      addScaled(f, forms[A.arg(n, 1).v], mpz_class(-1L), w, cap);
    } else {
      for (NodeId a : A.args(n))
        addScaled(f, forms[a.v], mpz_class(1L), w, cap);
    }
    forms[n.v] = std::move(f);
  }
  return forms[root.v];
}

unsigned LinEq::ew(NodeId root) {
  auto memo = [&](NodeId n) -> int {
    if (!A.sort(n).isBv())
      return 1;
    return n.v < ewMemo.size() && ewMemo[n.v] ? int(ewMemo[n.v]) - 1 : -1;
  };
  // the arguments ewOne reads (an iterative post order: sum chains are
  // deep)
  auto reads = [&](NodeId n) {
    switch (A.op(n)) {
    case Op::ZExt:
    case Op::BAdd:
    case Op::BMul:
    case Op::BAnd:
    case Op::BOr:
    case Op::BXor:
    case Op::Ite:
      return true;
    default:
      return false;
    }
  };
  if (memo(root) >= 0)
    return unsigned(memo(root));
  std::vector<NodeId> stack{root};
  while (!stack.empty()) {
    const NodeId n = stack.back();
    if (memo(n) >= 0) {
      stack.pop_back();
      continue;
    }
    bool ready = true;
    if (reads(n))
      for (NodeId a : A.args(n))
        if (memo(a) < 0) {
          stack.push_back(a);
          ready = false;
        }
    if (!ready)
      continue;
    stack.pop_back();
    const unsigned e = ewOne(n);
    if (ewMemo.size() <= n.v)
      ewMemo.resize(A.size(), 0);
    ewMemo[n.v] = e + 1;
  }
  return unsigned(memo(root));
}

unsigned LinEq::ewOne(NodeId n) {
  const unsigned w = width(n);
  unsigned e = w;
  NodeId x;
  mpz_class k;
  switch (A.op(n)) {
  case Op::Num:
    e = bitLen(A.numValue(n));
    break;
  case Op::ZExt:
    e = ew(A.arg(n, 0));
    break;
  case Op::Concat:
    if (isNum(A.arg(n, 0)))
      e = w - width(A.arg(n, 0)) + bitLen(A.numValue(A.arg(n, 0)));
    break;
  case Op::BAdd: {
    unsigned m = 0;
    for (NodeId a : A.args(n))
      m = std::max(m, ew(a));
    e = std::min(w, m + ceilLog2(A.arity(n)));
    break;
  }
  case Op::BMul:
    if (mulByNum(n, x, k))
      e = std::min(w, ew(x) + bitLen(modW(k, w)));
    break;
  case Op::BAnd:
    for (NodeId a : A.args(n))
      e = std::min(e, ew(a));
    break;
  case Op::BOr:
  case Op::BXor:
    e = 0;
    for (NodeId a : A.args(n))
      e = std::max(e, ew(a));
    break;
  case Op::Ite:
    e = std::max(ew(A.arg(n, 1)), ew(A.arg(n, 2)));
    break;
  default:
    break;
  }
  return std::min(e, w);
}

unsigned LinEq::sigw(NodeId n) {
  if (A.op(n) == Op::BSub)
    return std::min(width(n), std::max(ew(A.arg(n, 0)), ew(A.arg(n, 1))) + 1);
  return ew(n);
}

uint64_t LinEq::aig(NodeId n) {
  const LinEqCost &C = o.cost;
  const unsigned k = A.arity(n);
  if (k == 0)
    return 0;
  const bool bv = A.sort(n).isBv();
  const uint64_t w = bv ? width(n) : 1;
  NodeId x;
  mpz_class m;
  switch (A.op(n)) {
  case Op::Eq: {
    const NodeId l = A.arg(n, 0), r = A.arg(n, 1);
    if (!A.sort(l).isBv())
      return 3;
    const unsigned wl = width(l);
    if (isNum(l) || isNum(r)) {
      const NodeId t = isNum(l) ? r : l;
      return uint64_t(C.eqNumBit) * std::max(1u, std::min(wl, sigw(t)));
    }
    return uint64_t(C.eqBit) *
           std::max(1u, std::min(wl, std::max(sigw(l), sigw(r))));
  }
  case Op::BAdd: {
    const bool num =
        llvm::any_of(A.args(n), [&](NodeId a) { return isNum(a); });
    if (k < 2)
      return 0; // a unary sum (not made by the rules) is its argument
    return (uint64_t(C.adderBit) * (k - 1 - num) + (num ? C.addConstBit : 0)) *
           ew(n);
  }
  case Op::BSub:
    return uint64_t(C.subBit) * sigw(n);
  case Op::BNeg:
    return 3 * w;
  case Op::BMul:
    if (mulByNum(n, x, m)) {
      m = modW(m, unsigned(w));
      if (m == 0)
        return 0;
      const uint64_t pc = mpz_popcount(m.get_mpz_t());
      const uint64_t tz = mpz_scan1(m.get_mpz_t(), 0);
      return pc ? (pc - 1) * C.adderBit * (w - tz) : 0;
    }
    return uint64_t(C.adderBit) * w * w / 2;
  case Op::Extract:
  case Op::Concat:
  case Op::ZExt:
  case Op::SExt:
  case Op::Not:
    return 0;
  case Op::BAnd:
  case Op::BOr:
    return (k - 1) * w;
  case Op::BXor:
    return 3 * (k - 1) * w;
  case Op::Ite:
    return 3 * w;
  case Op::And:
  case Op::Or:
    return k - 1;
  default:
    return bv ? w : 1;
  }
}

uint64_t LinEq::run() {
  if (A.numRoots() == 0)
    return 0;
  A.hashcons();
  ++s.phases;
  // the live cone, children first
  std::vector<NodeId> live;
  {
    std::vector<uint8_t> seen(A.size(), 0);
    std::vector<std::pair<NodeId, bool>> st;
    for (unsigned i = 0; i < A.numRoots(); ++i)
      st.push_back({A.root(i), false});
    while (!st.empty()) {
      auto [n, done] = st.back();
      st.pop_back();
      if (done) {
        live.push_back(n);
        continue;
      }
      // a dying node (Arena::setDying, before drop-def) is gone here
      if (seen[n.v] || A.dying(n))
        continue;
      seen[n.v] = 1;
      st.push_back({n, true});
      for (NodeId a : A.args(n))
        if (!seen[a.v])
          st.push_back({a, false});
    }
  }
  // the candidate equations and their differences l - r
  struct Site {
    NodeId eq;
    Form d;
    /// the forms: 0 the equation as it is, 1 P - N = c, 2 P + c' = N
    /// (invalid: not offered)
    NodeId alt[3];
    const char *label = nullptr;
  };
  std::vector<Site> sites;
  for (NodeId n : live) {
    if (A.op(n) != Op::Eq || A.arity(n) != 2)
      continue;
    const NodeId l = A.arg(n, 0), r = A.arg(n, 1);
    if (!A.sort(l).isBv() || !(linOp(l) || linOp(r)))
      continue;
    const unsigned w = width(l);
    Form d;
    addScaled(d, formOf(l), mpz_class(1L), w, o.maxBases);
    addScaled(d, formOf(r), mpz_class(-1L), w, o.maxBases);
    if (d.over) {
      ++s.overBudget;
      continue;
    }
    sites.push_back({n, std::move(d), {n, NodeId(), NodeId()}, nullptr});
  }
  if (sites.empty())
    return 0;
  // the chain order
  llvm::DenseMap<uint32_t, uint32_t> freq;
  if (o.order == LinEqOptions::Order::Freq)
    for (const Site &st : sites)
      for (auto &t : st.d.terms)
        ++freq[t.first];
  auto before = [&](uint32_t a, uint32_t b) {
    if (o.order == LinEqOptions::Order::Freq) {
      const uint32_t fa = freq.lookup(a), fb = freq.lookup(b);
      if (fa != fb)
        return fa > fb;
    }
    return A.termLess(NodeId(a), NodeId(b));
  };
  Arena::Speculation spec(A);
  std::vector<Site> cands;
  for (Site &st : sites) {
    const unsigned w = width(A.arg(st.eq, 0));
    const mpz_class mod = pow2(w), half = pow2(w - 1);
    auto &ts = st.d.terms;
    // D = c0 with c0 = -(constant of l - r)
    mpz_class c0 = modW(mpz_class(0L) - st.d.c, w);
    const bool wantDiff = o.form != LinEqOptions::Form::Bal,
               wantBal = o.form != LinEqOptions::Form::Diff;
    if (ts.empty()) {
      st.alt[1] = A.mkBool(c0 == 0);
      st.label = "lin.eq-const";
    } else {
      std::sort(ts.begin(), ts.end(),
                [&](auto &a, auto &b) { return before(a.first, b.first); });
      if (ts.front().second > half) {
        for (auto &t : ts)
          t.second = modW(mod - t.second, w);
        c0 = modW(mod - c0, w);
      }
      auto term = [&](uint32_t b, const mpz_class &k) {
        if (k == 1)
          return NodeId(b);
        return A.mkAppShared(Op::BMul, {NodeId(b), A.mkNumShared(k, w)});
      };
      auto chain = [&](bool neg) {
        NodeId acc;
        for (auto &t : ts) {
          const bool isNeg = t.second > half;
          if (isNeg != neg)
            continue;
          const NodeId x =
              term(t.first, isNeg ? modW(mod - t.second, w) : t.second);
          acc = acc.valid() ? A.mkAppShared(Op::BAdd, {acc, x}) : x;
        }
        return acc;
      };
      const NodeId P = chain(false), N = chain(true);
      if (!N.valid()) {
        st.alt[1] = A.mkAppShared(Op::Eq, {P, A.mkNumShared(c0, w)});
      } else {
        if (wantBal) {
          const NodeId l =
              c0 == 0 ? P
                      : A.mkAppShared(Op::BAdd,
                                      {P, A.mkNumShared(modW(mod - c0, w), w)});
          st.alt[2] = A.mkAppShared(Op::Eq, {l, N});
        }
        if (wantDiff)
          st.alt[1] = A.mkAppShared(
              Op::Eq, {A.mkAppShared(Op::BSub, {P, N}), A.mkNumShared(c0, w)});
      }
      st.label = ts.size() == 1 ? "lin.eq-num" : "lin.eq-diff";
    }
    for (NodeId &x : st.alt)
      if (x == st.eq)
        x = NodeId();
    st.alt[0] = st.eq;
    if (!st.alt[1].valid() && !st.alt[2].valid()) {
      ++s.idle;
      continue;
    }
    cands.push_back(std::move(st));
  }
  s.sites += cands.size();
  if (cands.empty())
    return 0;
  // ---- the gate: reference counts over the DAG, sites as switches --------
  const uint32_t N = A.size();
  const uint32_t K = uint32_t(cands.size());
  llvm::DenseMap<uint32_t, uint32_t> sw; // site node -> switch
  for (uint32_t i = 0; i < K; ++i)
    sw[cands[i].eq.v] = i;
  // a form that is another candidate's equation node is not offered: that
  // node may itself be replaced (and collected), and the switches would
  // not model it
  for (uint32_t i = 0; i < K; ++i)
    for (unsigned f = 1; f < 3; ++f)
      if (cands[i].alt[f].valid() && sw.count(cands[i].alt[f].v)) {
        cands[i].alt[f] = NodeId();
        ++s.aliased;
      }
  std::vector<uint32_t> ref(N + K, 0);
  std::vector<uint8_t> on(K, 0); // the form in use
  std::vector<uint64_t> cost(N, 0);
  std::vector<uint8_t> costed(N, 0);
  int64_t total = 0;
  auto costOf = [&](uint32_t v) {
    if (!costed[v]) {
      costed[v] = 1;
      cost[v] = aig(NodeId(v));
    }
    return cost[v];
  };
  // the slot an edge to a (from a node other than a switch) counts in
  auto slotOf = [&](NodeId a) {
    auto it = sw.find(a.v);
    return it == sw.end() ? a.v : N + it->second;
  };
  std::vector<uint32_t> work;
  auto children = [&](uint32_t v, auto &&f) {
    if (v >= N) {
      const uint32_t i = v - N;
      f(cands[i].alt[on[i]].v);
      return;
    }
    for (NodeId a : A.args(NodeId(v)))
      if (!A.dying(a))
        f(slotOf(a));
  };
  auto inc = [&](uint32_t v0) {
    work.assign(1, v0);
    while (!work.empty()) {
      const uint32_t v = work.back();
      work.pop_back();
      if (ref[v]++)
        continue;
      if (v < N)
        total += int64_t(costOf(v));
      children(v, [&](uint32_t c) { work.push_back(c); });
    }
  };
  auto dec = [&](uint32_t v0) {
    work.assign(1, v0);
    while (!work.empty()) {
      const uint32_t v = work.back();
      work.pop_back();
      if (--ref[v])
        continue;
      if (v < N)
        total -= int64_t(costOf(v));
      children(v, [&](uint32_t c) { work.push_back(c); });
    }
  };
  auto set = [&](uint32_t i, uint8_t k) {
    if (on[i] == k)
      return;
    const uint32_t from = cands[i].alt[on[i]].v, to = cands[i].alt[k].v;
    on[i] = k;
    if (ref[N + i]) {
      inc(to);
      dec(from);
    }
  };
  // site i in its best form of those offered (the old one included) given
  // the others; ties: the form in use
  auto bestOf = [&](uint32_t i) {
    uint8_t best = on[i];
    int64_t bestT = total;
    for (uint8_t k = 0; k < 3; ++k) {
      if (k == best || !cands[i].alt[k].valid())
        continue;
      set(i, k);
      if (total < bestT)
        best = k, bestT = total;
    }
    set(i, best);
  };
  auto firstNew = [&](uint32_t i) {
    return uint8_t(cands[i].alt[1].valid()   ? 1
                   : cands[i].alt[2].valid() ? 2
                                             : 0);
  };
  for (unsigned i = 0; i < A.numRoots(); ++i)
    inc(slotOf(A.root(i)));
  const int64_t cost0 = total;
  if (o.gate != LinEqOptions::Gate::None) {
    // Site: greedy from none, each site in the form that lowers the
    // estimate most (the old one unless one lowers it)
    for (uint32_t i = 0; i < K; ++i)
      bestOf(i);
    const int64_t siteCost = total;
    std::vector<uint8_t> siteChoice(on);
    if (o.gate == LinEqOptions::Gate::Global) {
      // from all: each site in its best form given the others, passes to a
      // fixpoint
      for (uint32_t i = 0; i < K; ++i)
        if (!on[i])
          set(i, firstNew(i));
      for (unsigned pass = 0; pass < 8; ++pass) {
        const int64_t t0 = total;
        for (uint32_t i = 0; i < K; ++i)
          bestOf(i);
        if (total == t0)
          break;
      }
      if (siteCost <= total)
        for (uint32_t i = 0; i < K; ++i)
          set(i, siteChoice[i]);
    }
  } else {
    for (uint32_t i = 0; i < K; ++i)
      set(i, firstNew(i));
  }
  const std::vector<uint8_t> &choice = on;
  if (s.phases == 1)
    s.costBefore = cost0;
  s.costDelta += total - cost0;
  // ---- commit
  // ----------------------------------------------------------------
  std::vector<NodeId> keep;
  for (uint32_t i = 0; i < K; ++i)
    if (choice[i])
      keep.push_back(cands[i].alt[choice[i]]);
    else
      ++s.gated;
  if (keep.empty()) {
    spec.reject();
    return 0;
  }
  spec.commit(keep);
  uint64_t fired = 0;
  for (uint32_t i = 0; i < K; ++i) {
    if (!choice[i])
      continue;
    Site &st = cands[i];
    A.replace(st.eq, st.alt[choice[i]], Reason(Rule(st.label)));
    if (choice[i] == 2)
      ++s.bal;
    ++fired;
    if (st.label[7] == 'd')
      ++s.diff;
    else if (st.label[7] == 'n')
      ++s.num;
    else
      ++s.konst;
  }
  // collected after every replace: a site's old cone may hold a node a
  // later site's form reuses (hash-consed), which must stay alive until its
  // replace
  for (uint32_t i = 0; i < K; ++i)
    if (choice[i] && A.alive(cands[i].eq) && !A.fanout(cands[i].eq))
      A.collect(cands[i].eq);
  return fired;
}

} // namespace

uint64_t linEqPhase(Arena &A, const LinEqOptions &o, LinEqStats &s) {
  return LinEq(A, o, s).run();
}

} // namespace arena
} // namespace expr
