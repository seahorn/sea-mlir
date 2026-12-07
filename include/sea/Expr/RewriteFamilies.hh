// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- RewriteFamilies.hh - scaled synthetic inputs of the BV slice -------===//
//
// The synthetic families of `sea-rewrite-bench --family` (docs/design/
// Arena.md, "Measurement drivers"): terms of the pure bit-vector slice of
// `--simplify`, built in the caller's factory with the operand order of AC
// operators against creation order, so the ordering rules fire as they do
// on a VC. Shared by sea-rewrite-bench and sea-arena-test.
//
//===----------------------------------------------------------------------===//

#ifndef SEA_EXPR_REWRITEFAMILIES_HH
#define SEA_EXPR_REWRITEFAMILIES_HH

#include "sea/Expr/Expr.hh"

#include <cstdint>
#include <string>

namespace expr {
namespace rwbench {
namespace families {

/// A deterministic generator (xorshift64*): the families do not depend on
/// the library's distributions.
struct Rng {
  uint64_t s;
  explicit Rng(uint64_t seed) : s(seed ? seed : 0x9e3779b97f4a7c15ULL) {}
  uint64_t next() {
    s ^= s >> 12;
    s ^= s << 25;
    s ^= s >> 27;
    return s * 0x2545f4914f6cdd1dULL;
  }
  unsigned below(unsigned n) { return n ? next() % n : 0; }
};

struct Builder {
  ExprFactory &efac;
  explicit Builder(ExprFactory &efac) : efac(efac) {}
  Expr bv(const std::string &n, unsigned w) {
    return op::bv::bvConst(mkTerm<std::string>(n, efac), w);
  }
  Expr boolean(const std::string &n) {
    return op::bind::boolConst(mkTerm<std::string>(n, efac));
  }
  Expr num(uint64_t v, unsigned w) {
    return op::bv::bvnum(mpz_class((unsigned long)v), w, efac);
  }
  Expr conj(ExprVector &v) {
    return v.empty() ? mk<TRUE>(efac) : mknary<AND>(v.begin(), v.end());
  }
};

/// x_0 .. x_N made first (low ids), then s_i = bvadd(s_(i-1), x_i) and the
/// facts s_i = y_i: every s_i is shared by s_(i+1) and its fact.
inline Expr sumChain(Builder &b, unsigned n) {
  ExprVector xs, facts;
  for (unsigned i = 0; i <= n; ++i)
    xs.push_back(b.bv("x" + std::to_string(i), 64));
  Expr s = xs[0];
  for (unsigned i = 1; i <= n; ++i) {
    // the new leaf first: against the id order
    s = mk<BADD>(xs[i], s);
    facts.push_back(mk<EQ>(s, b.bv("y" + std::to_string(i), 64)));
  }
  return b.conj(facts);
}

/// N sums, each of two earlier sums (or leaves) and a leaf, sometimes a
/// numeral or a subtraction; every sum has a fact.
inline Expr sumDag(Builder &b, unsigned n) {
  Rng rng(1);
  ExprVector leaves, sums, facts;
  for (unsigned i = 0; i < 64; ++i)
    leaves.push_back(b.bv("x" + std::to_string(i), 32));
  auto pick = [&]() {
    if (sums.empty() || rng.below(3) == 0)
      return leaves[rng.below(leaves.size())];
    return sums[rng.below(sums.size())];
  };
  for (unsigned i = 0; i < n; ++i) {
    Expr a = pick(), c = pick(), l = leaves[rng.below(leaves.size())];
    Expr s;
    switch (rng.below(4)) {
    case 0:
      s = mknary<BADD>(ExprVector{l, c, a});
      break;
    case 1:
      s = mk<BADD>(mk<BSUB>(a, l), b.num(rng.below(16), 32));
      break;
    case 2:
      s = mk<BADD>(a, mk<BMUL>(b.num(3, 32), l));
      break;
    default:
      s = mk<BADD>(c, a);
      break;
    }
    sums.push_back(s);
    facts.push_back(mk<EQ>(s, b.bv("y" + std::to_string(i), 32)));
  }
  return b.conj(facts);
}

/// Byte reassembly: w_i split into bytes and concatenated back (merges to
/// w_i), a slice across two words, extracts of extracts, extensions of
/// numerals.
inline Expr bytes(Builder &b, unsigned n) {
  ExprVector ws, facts;
  for (unsigned i = 0; i <= n; ++i)
    ws.push_back(b.bv("w" + std::to_string(i), 32));
  for (unsigned i = 0; i < n; ++i) {
    const Expr &w = ws[i], &v = ws[i + 1];
    Expr r = op::bv::extract(7, 0, w);
    for (unsigned k = 1; k < 4; ++k)
      r = op::bv::concat(op::bv::extract(8 * k + 7, 8 * k, w), r);
    facts.push_back(mk<EQ>(r, v));
    // the high half of w over the low half of v, its middle bytes
    Expr cross =
        op::bv::concat(op::bv::extract(31, 16, w), op::bv::extract(15, 0, v));
    facts.push_back(mk<EQ>(op::bv::extract(23, 8, cross),
                           op::bv::extract(15, 0, op::bv::extract(23, 0, v))));
    // the low byte widened, against a numeral extended
    facts.push_back(mk<EQ>(op::bv::zext(op::bv::extract(7, 0, v), 32),
                           op::bv::sext(b.num(i % 256, 8), 32)));
  }
  return b.conj(facts);
}

/// Boolean structure: ite over a repeated or negated condition, and / or
/// with repeats and nested copies, implications, Boolean equalities.
inline Expr boolean(Builder &b, unsigned n) {
  ExprVector cs, xs, facts;
  for (unsigned i = 0; i <= n; ++i) {
    cs.push_back(b.boolean("c" + std::to_string(i)));
    xs.push_back(b.bv("a" + std::to_string(i), 16));
  }
  for (unsigned i = 0; i < n; ++i) {
    const Expr &c = cs[i], &d = cs[i + 1];
    const Expr &x = xs[i], &y = xs[i + 1];
    Expr inner = mk<ITE>(c, x, y);
    facts.push_back(mk<EQ>(mk<ITE>(c, inner, y), x));
    facts.push_back(mk<EQ>(mk<ITE>(mk<NEG>(d), y, x), y));
    facts.push_back(mk<OR>(d, mk<AND>(c, mk<AND>(d, c))));
    facts.push_back(mk<IMPL>(d, mk<EQ>(c, mk<TRUE>(b.efac))));
    facts.push_back(mk<ITE>(c, d, mk<FALSE>(b.efac)));
  }
  return b.conj(facts);
}

/// AC operators over operand lists in reverse id order, nested two deep.
inline Expr ac(Builder &b, unsigned n) {
  ExprVector xs, facts;
  for (unsigned i = 0; i < n + 4; ++i)
    xs.push_back(b.bv("x" + std::to_string(i), 32));
  for (unsigned i = 0; i < n; ++i) {
    ExprVector rev{xs[i + 3], xs[i + 2], xs[i + 1], xs[i]};
    Expr a = mknary<BAND>(rev);
    Expr o = mk<BOR>(xs[i + 2], mk<BOR>(xs[i + 1], xs[i]));
    Expr x = mk<BXOR>(mk<BXOR>(xs[i + 3], xs[i]), xs[i + 1]);
    Expr m = mk<BMUL>(xs[i + 1], b.num(5, 32));
    facts.push_back(mk<EQ>(mk<BAND>(a, o), mk<BXOR>(x, m)));
  }
  return b.conj(facts);
}

/// A seeded random DAG: N nodes, each an operator of the slice over earlier
/// nodes of its sort; the roots are the facts of every tenth node.
inline Expr mixed(Builder &b, unsigned n) {
  Rng rng(7);
  ExprVector bvs, bools, facts;
  for (unsigned i = 0; i < 32; ++i)
    bvs.push_back(b.bv("x" + std::to_string(i), 32));
  for (unsigned i = 0; i < 8; ++i)
    bools.push_back(b.boolean("p" + std::to_string(i)));
  auto bvAt = [&]() {
    return bvs[bvs.size() - 1 - rng.below(std::min<size_t>(bvs.size(), 64))];
  };
  auto boolAt = [&]() {
    return bools[bools.size() - 1 -
                 rng.below(std::min<size_t>(bools.size(), 64))];
  };
  for (unsigned i = 0; i < n; ++i) {
    Expr e;
    switch (rng.below(10)) {
    case 0:
      e = mk<BADD>(bvAt(), bvAt());
      break;
    case 1:
      e = mk<BSUB>(bvAt(), bvAt());
      break;
    case 2:
      e = mk<BAND>(bvAt(), bvAt());
      break;
    case 3:
      e = mk<BXOR>(bvAt(), mk<BOR>(bvAt(), bvAt()));
      break;
    case 4: {
      unsigned l = 8 * rng.below(3);
      e = op::bv::concat(op::bv::extract(31, l + 8, bvAt()),
                         op::bv::extract(l + 7, 0, bvAt()));
      break;
    }
    case 5:
      e = mk<ITE>(boolAt(), bvAt(), bvAt());
      break;
    case 6:
      e = mk<BMUL>(bvAt(), b.num(rng.below(8) + 1, 32));
      break;
    case 7:
      bools.push_back(mk<EQ>(bvAt(), bvAt()));
      continue;
    case 8:
      bools.push_back(rng.below(2) ? mk<AND>(boolAt(), boolAt())
                                   : mk<OR>(boolAt(), mk<NEG>(boolAt())));
      continue;
    default:
      bools.push_back(mk<IMPL>(boolAt(), boolAt()));
      continue;
    }
    bvs.push_back(e);
    if (i % 10 == 0)
      facts.push_back(mk<EQ>(e, b.bv("y" + std::to_string(i), 32)));
  }
  for (size_t k = 8; k < bools.size(); k += 10)
    facts.push_back(bools[k]);
  return b.conj(facts);
}

/// The family \p name at scale \p n, or null for an unknown name.
inline Expr make(ExprFactory &efac, const std::string &name, unsigned n) {
  Builder b(efac);
  if (name == "sum-chain")
    return sumChain(b, n);
  if (name == "sum-dag")
    return sumDag(b, n);
  if (name == "bytes")
    return bytes(b, n);
  if (name == "bool")
    return boolean(b, n);
  if (name == "ac")
    return ac(b, n);
  if (name == "mixed")
    return mixed(b, n);
  return Expr();
}

} // namespace families
} // namespace rwbench
} // namespace expr

#endif // SEA_EXPR_REWRITEFAMILIES_HH
