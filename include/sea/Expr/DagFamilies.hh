// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- DagFamilies.hh - the sum families of the DAG-aware experiment ------===//
//
// The families of docs/design/Arena.md, "P4a: DAG-aware scheduler", scaled
// by N: sums whose sharing a rewriter can keep or break. Users of the sums
// are opaque to the rules (bvult against a leaf z), so only the sum rules
// decide. Built like RewriteFamilies.hh (leaves first, in the caller's
// factory); shared by sea-rewrite-bench and sea-arena-dag-test.
//
//===----------------------------------------------------------------------===//

#ifndef SEA_EXPR_DAGFAMILIES_HH
#define SEA_EXPR_DAGFAMILIES_HH

#include "sea/Expr/RewriteFamilies.hh"

namespace expr {
namespace rwbench {
namespace dag {

using families::Builder;

inline Expr sumOf(const ExprVector &xs) {
  return xs.size() == 1 ? xs[0] : mknary<BADD>(xs.begin(), xs.end());
}
inline std::string ix(const char *p, unsigned i) {
  return p + std::to_string(i);
}

/// F1 fan: s = x1 + .. + xN (one flat sum), p_i = s + y_i for i < N, each
/// p_i used by an opaque root; \p sumUser: s also has a non-sum user.
inline Expr fan(Builder &b, unsigned n, bool sumUser) {
  ExprVector xs, ys, facts;
  for (unsigned i = 0; i < n; ++i)
    xs.push_back(b.bv(ix("x", i), 32));
  for (unsigned i = 0; i < n; ++i)
    ys.push_back(b.bv(ix("y", i), 32));
  Expr z = b.bv("z", 32);
  Expr s = sumOf(xs);
  for (unsigned i = 0; i < n; ++i)
    facts.push_back(mk<BULT>(mk<BADD>(s, ys[i]), z));
  if (sumUser)
    facts.push_back(mk<BULT>(s, z));
  return b.conj(facts);
}

/// F2 prefix chain: s_1 = x_0 + x_1, s_(i+1) = s_i + x_(i+1), every s_i
/// also used by an opaque root.
inline Expr prefix(Builder &b, unsigned n) {
  ExprVector xs, facts;
  for (unsigned i = 0; i <= n; ++i)
    xs.push_back(b.bv(ix("x", i), 32));
  Expr z = b.bv("z", 32);
  Expr s = xs[0];
  for (unsigned i = 1; i <= n; ++i) {
    s = mk<BADD>(s, xs[i]);
    facts.push_back(mk<BULT>(s, z));
  }
  return b.conj(facts);
}

/// F3 partial overlap: N copies of the flat sums a+b+c, a+b+d, b+c+e over
/// fresh leaves, each used by an opaque root.
inline Expr overlap(Builder &b, unsigned n) {
  ExprVector facts;
  Expr z = b.bv("z", 32);
  std::vector<ExprVector> ls(n);
  for (unsigned i = 0; i < n; ++i)
    for (const char *c : {"a", "b", "c", "d", "e"})
      ls[i].push_back(b.bv(std::string(c) + std::to_string(i), 32));
  for (unsigned i = 0; i < n; ++i) {
    const ExprVector &l = ls[i];
    for (ExprVector t :
         {ExprVector{l[0], l[1], l[2]}, ExprVector{l[0], l[1], l[3]},
          ExprVector{l[1], l[2], l[4]}})
      facts.push_back(mk<BULT>(sumOf(t), z));
  }
  return b.conj(facts);
}

/// F4 enabler: N copies of s = x1+x2+x3+x4 (shared: an opaque root uses
/// it), eq(s + y, s + w) and (s + 3) + 5 under an opaque root. \p partial
/// instead: eq(s + y, x1 + w), where only reading through s cancels; s has
/// 4 leaves in even copies and 2 in odd ones (reading through pays in the
/// odd ones only).
inline Expr enabler(Builder &b, unsigned n, bool partial) {
  ExprVector facts;
  Expr z = b.bv("z", 32);
  std::vector<ExprVector> xs(n);
  ExprVector ys, ws;
  for (unsigned i = 0; i < n; ++i) {
    const unsigned k4 = partial && i % 2 ? 2 : 4;
    for (unsigned k = 1; k <= k4; ++k)
      xs[i].push_back(
          b.bv("x" + std::to_string(i) + "_" + std::to_string(k), 32));
    ys.push_back(b.bv(ix("y", i), 32));
    ws.push_back(b.bv(ix("w", i), 32));
  }
  for (unsigned i = 0; i < n; ++i) {
    Expr s = sumOf(xs[i]);
    facts.push_back(mk<BULT>(s, z));
    if (partial) {
      facts.push_back(mk<EQ>(mk<BADD>(s, ys[i]), mk<BADD>(xs[i][0], ws[i])));
      continue;
    }
    facts.push_back(mk<EQ>(mk<BADD>(s, ys[i]), mk<BADD>(s, ws[i])));
    facts.push_back(
        mk<BULT>(mk<BADD>(mk<BADD>(s, b.num(3, 32)), b.num(5, 32)), z));
  }
  return b.conj(facts);
}

/// F5 neutral: no shared sum. N facts (a + b) + (c + 7) = d over fresh
/// leaves (nested private sums, a numeral), and N ands of an and.
inline Expr neutral(Builder &b, unsigned n) {
  ExprVector facts;
  for (unsigned i = 0; i < n; ++i) {
    Expr a = b.bv(ix("a", i), 32), c = b.bv(ix("c", i), 32),
         bb = b.bv(ix("b", i), 32), d = b.bv(ix("d", i), 32);
    Expr p = b.boolean(ix("p", i)), q = b.boolean(ix("q", i));
    facts.push_back(
        mk<EQ>(mk<BADD>(mk<BADD>(a, bb), mk<BADD>(c, b.num(7, 32))), d));
    facts.push_back(mk<OR>(p, mk<OR>(q, mk<BULT>(a, d))));
  }
  return b.conj(facts);
}

/// F6 users (docs/design/Arena.md, "MFFC groups"): N copies of two shapes
/// where a shared sum dies only if all its users are rewritten, and each
/// rewrite alone raises the cost.
///  - equations: s = m + n + 6 used by eq(s, a + n + 5) and eq(s, b + n +
///    5), the right-hand sums shared (an opaque root uses each). The linear
///    equality makes eq(m + 1, a) and eq(m + 1, b): one of them alone makes
///    m + 1 and frees nothing (gain -w); both free s (gain +w).
///  - flattening: s = x + y + 7 used by s + 5 and s + 9 (each under an
///    opaque root). Flattening one makes x + y + 12 and keeps s (gain -w);
///    both free s (gain 0, one node less).
inline Expr users(Builder &b, unsigned n) {
  ExprVector facts;
  Expr z = b.bv("z", 32);
  auto num = [&](unsigned v) { return b.num(v, 32); };
  for (unsigned i = 0; i < n; ++i) {
    Expr m = b.bv(ix("m", i), 32), nn = b.bv(ix("n", i), 32),
         a = b.bv(ix("a", i), 32), c = b.bv(ix("b", i), 32);
    Expr s = sumOf({m, nn, num(6)});
    Expr ra = sumOf({a, nn, num(5)}), rc = sumOf({c, nn, num(5)});
    facts.push_back(mk<EQ>(s, ra));
    facts.push_back(mk<EQ>(s, rc));
    facts.push_back(mk<BULT>(ra, z));
    facts.push_back(mk<BULT>(rc, z));
    Expr x = b.bv(ix("x", i), 32), y = b.bv(ix("y", i), 32);
    Expr t = sumOf({x, y, num(7)});
    facts.push_back(mk<BULT>(mk<BADD>(t, num(5)), z));
    facts.push_back(mk<BULT>(mk<BADD>(t, num(9)), z));
  }
  return b.conj(facts);
}

/// F7 chain (docs/design/Arena.md, "Lookahead"): N copies of a nested sum
/// s = x + (m + 4), with m + 4 shared (an opaque root uses it), used by
/// eq(y + 2, s) and eq(v + 5, s); x + m, y - 2 and v + 1 exist (opaque
/// roots). Flattening s alone makes x + m + 4 and keeps m + 4 (gain -w);
/// followed by the linear equality at both users, which then cancel the
/// constants into the existing sums, s and the users' sums die.
inline Expr chain(Builder &b, unsigned n) {
  ExprVector facts;
  Expr z = b.bv("z", 32);
  auto num = [&](unsigned v) { return b.num(v, 32); };
  for (unsigned i = 0; i < n; ++i) {
    Expr m = b.bv(ix("m", i), 32), x = b.bv(ix("x", i), 32),
         y = b.bv(ix("y", i), 32), v = b.bv(ix("v", i), 32);
    Expr k = mk<BADD>(m, num(4));
    Expr s = mk<BADD>(x, k);
    facts.push_back(mk<BULT>(k, z));
    facts.push_back(mk<EQ>(mk<BADD>(y, num(2)), s));
    facts.push_back(mk<EQ>(mk<BADD>(v, num(5)), s));
    facts.push_back(mk<BULT>(mk<BADD>(x, m), z));
    facts.push_back(mk<BULT>(mk<BADD>(y, num(0xfffffffe)), z));
    facts.push_back(mk<BULT>(mk<BADD>(v, num(1)), z));
  }
  return b.conj(facts);
}

/// The family \p name at scale \p n, or null for an unknown name: fan,
/// fan-use, prefix, overlap, enabler, enabler-partial, neutral, users,
/// chain.
inline Expr make(ExprFactory &efac, const std::string &name, unsigned n) {
  Builder b(efac);
  if (name == "fan")
    return fan(b, n, false);
  if (name == "fan-use")
    return fan(b, n, true);
  if (name == "prefix")
    return prefix(b, n);
  if (name == "overlap")
    return overlap(b, n);
  if (name == "enabler")
    return enabler(b, n, false);
  if (name == "enabler-partial")
    return enabler(b, n, true);
  if (name == "neutral")
    return neutral(b, n);
  if (name == "users")
    return users(b, n);
  if (name == "chain")
    return chain(b, n);
  return Expr();
}

} // namespace dag
} // namespace rwbench
} // namespace expr

#endif // SEA_EXPR_DAGFAMILIES_HH
