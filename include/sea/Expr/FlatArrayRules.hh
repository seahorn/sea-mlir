// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#pragma once
// The flat array rules of `sea-vc --simplify --simplify-arrays`
// (docs/design/RewriteLog.md, "Arrays"; SeaMOptions::flatArrays): select,
// store and const-array as the SMT-LIB array theory, premise-free, without
// objects. Each rule is one shape of the arena class `array`
// (utils/arena_arrays.py), so a rewrite log checks every firing.
//
// Goal: an eager array eliminator. A read is walked down to a read of a
// base array (an array constant or havoc): hits and skips by an index fact,
// an undecided write expanded to an ite, a read of an ite of arrays split,
// a read of a const-array its value. What stays are reads of base arrays
// (Ackermann material) and array terms not under a read.
//
// Index facts (FlatArrayRules::decide) are the arena checker's own: the
// difference of the two indices as a linear form mod 2^w over the erased
// pointer operators (PTR_INDEX* is b + sum x_k s_k + c + K, the markers the
// identity; RewriteLog.md, "Pointers"), equal when it is 0, distinct when
// its constant is not 0 mod 2^t, t the least trailing-zero count of its
// coefficients (arena-check.py lin_diff). A pointer object (PTR_SEGMENT)
// below an index leaves the pair undecided: the checker has no definition
// for it.
//
// Sources (z3: src/ast/rewriter/array_rewriter.cpp; SeaM:
// include/sea/Expr/SeaMRules.hh, ExprRewriteRules.hh):
//   row.store-hit   select(store(a,i,v),j) -> v, i = j (z3 mk_select_core,
//                   the l_true case; SeaM row.store-hit), after skips
//   row.store-skip  select(store..(a)..,j) -> select(a,j), each index !=
//                   j (z3 mk_select_core's walk of distinct stores; SeaM
//                   row.store-skip, premise-free reasons only)
//   row.store       select(store(a,i,v),j) -> ite(i = j, v, select(a,j)),
//                   undecided (z3 mk_select_core, expand_select_store;
//                   ReadOverWriteRule, thesis Fig. 4.6); no size guard
//   row.ite         select(ite(c,a,b),j) -> ite(c,select(a,j),select(b,j))
//                   (z3 mk_select_core, expand_select_ite; ReadOverWriteRule)
//   row.const-array select(const-array(v),j) -> v (Rules::constRead, the
//                   existing rule of --simplify; z3 mk_select_core)
//   wow.collapse    store(store(a,i,u),j,w) -> store(a,j,w), i = j (z3
//                   mk_store_core, l_true; SeaM wow.collapse)
//   wow.squash      the same through stores whose indices are != j (z3
//                   squash_store, at most kSquashDepth levels)
//   wow.const-same  store(const-array(v),j,v) -> const-array(v) (z3
//                   mk_store_core)
//   wow.self        store(a,j,select(a,i)) -> a, i = j (z3 mk_store_core)
//   arr.const-eq    const-array(v) = const-array(w) -> v = w, one sort (z3
//                   mk_eq_core)
// An ite of arrays with equal arms is the existing ite.same.
#include "sea/Expr/Expr.hh"
#include "sea/Expr/ExprOpArray.hh"
#include "sea/Expr/ExprOpBv.hh"
#include "sea/Expr/ExprOpPtr.hh"
#include "sea/Expr/ExprRewriter.hh"
#include "sea/Expr/TypeChecker.hh"

#include <map>
#include <optional>
#include <unordered_map>

namespace expr {
namespace flatarr {

class FlatArrayRules {
public:
  /// the depth of the squash walk (z3's squash_store: 10)
  static constexpr unsigned kSquashDepth = 10;

  FlatArrayRules(ExprFactory &, RewriteStats &stats) : m_stats(stats) {}

  /// A read: hit / skip walk, the expansion of an undecided write, a read
  /// of an ite of arrays. A read of a const-array is Rules::constRead.
  RewriteResult select(const Expr &exp) {
    const Expr arr = exp->arg(0), j = exp->arg(1);
    Expr m = arr;
    unsigned skips = 0;
    while (isOpX<STORE>(m)) {
      std::optional<bool> d = decide(m->arg(1), j);
      if (d && *d) {
        m_stats.count("row.store-hit");
        return {m->arg(2), RWStatus::RW_DONE};
      }
      if (!d)
        break;
      ++skips;
      m = m->arg(0);
    }
    if (skips) {
      m_stats.count("row.store-skip");
      return {op::array::select(m, j), RWStatus::RW_1};
    }
    if (isOpX<STORE>(m)) {
      m_stats.count("row.store");
      Expr res = mk<ITE>(indexEq(m->arg(1), j), m->arg(2),
                         op::array::select(m->arg(0), j));
      return {res, RWStatus::RW_2};
    }
    if (isOpX<ITE>(m)) {
      m_stats.count("row.ite");
      Expr res = mk<ITE>(m->arg(0), op::array::select(m->arg(1), j),
                         op::array::select(m->arg(2), j));
      return {res, RWStatus::RW_2};
    }
    return {exp, RWStatus::RW_DONE};
  }

  /// A write: own read, over a const-array of its value, overwrite and
  /// squash.
  RewriteResult store(const Expr &exp) {
    const Expr n = exp->arg(0), j = exp->arg(1), w = exp->arg(2);
    if (isOpX<SELECT>(w) && w->arg(0) == n) {
      std::optional<bool> d = decide(w->arg(1), j);
      if (d && *d) {
        m_stats.count("wow.self");
        return {n, RWStatus::RW_DONE};
      }
    }
    if (isOpX<CONST_ARRAY>(n) && n->arg(1) == w) {
      m_stats.count("wow.const-same");
      return {n, RWStatus::RW_DONE};
    }
    // the stores below, down to one at j: at most kSquashDepth stores
    // looked at, the one at j included
    std::vector<Expr> mids; // top down
    Expr m = n;
    for (unsigned k = 0; k < kSquashDepth && isOpX<STORE>(m); ++k) {
      std::optional<bool> d = decide(m->arg(1), j);
      if (!d)
        break;
      if (*d) {
        Expr res = m->arg(0);
        for (auto it = mids.rbegin(); it != mids.rend(); ++it)
          res = op::array::store(res, (*it)->arg(1), (*it)->arg(2));
        res = op::array::store(res, j, w);
        if (mids.empty()) {
          m_stats.count("wow.collapse");
          return {res, RWStatus::RW_1};
        }
        m_stats.count("wow.squash");
        return {res, RWStatus::RW_FULL};
      }
      mids.push_back(m);
      m = m->arg(0);
    }
    return {exp, RWStatus::RW_DONE};
  }

  /// const-array(v) = const-array(w) of one sort, bit-vector cells
  std::optional<RewriteResult> eq(const Expr &exp) {
    const Expr a = exp->arg(0), b = exp->arg(1);
    if (!isOpX<CONST_ARRAY>(a) || !isOpX<CONST_ARRAY>(b) ||
        m_tc.typeOf(a) != m_tc.typeOf(b) ||
        !isOpX<BVSORT>(m_tc.typeOf(a->arg(1))))
      return std::nullopt;
    m_stats.count("arr.const-eq");
    return RewriteResult{mk<EQ>(a->arg(1), b->arg(1)), RWStatus::RW_1};
  }

  /// i = j (true), i != j (false), or undecided: the linear difference of
  /// the erased indices (the header).
  std::optional<bool> decide(const Expr &i, const Expr &j) {
    if (i == j)
      return true;
    unsigned w = width(i);
    if (!w || width(j) != w || hasSegment(i) || hasSegment(j))
      return std::nullopt;
    Lin a, b;
    if (!lin(i, w, a) || !lin(j, w, b))
      return std::nullopt;
    const mpz_class mod = pow2(w);
    // a - b
    for (const auto &[n, c] : b.coef)
      a.coef[n] = sub(a.coef[n], c);
    a.k = sub(a.k, b.k);
    unsigned t = w;
    for (auto &[n, c] : a.coef) {
      c = norm(c, mod);
      if (c != 0)
        t = std::min(t, tz(c, w));
    }
    mpz_class k = norm(a.k, mod);
    if (t == w)
      return k == 0;
    if (norm(k, pow2(t)) != 0)
      return false;
    return std::nullopt;
  }

private:
  struct Lin {
    std::map<ENode *, mpz_class> coef; ///< leaf -> coefficient
    mpz_class k{0UL};
  };

  static mpz_class sum(const mpz_class &x, const mpz_class &y) {
    mpz_class r;
    mpz_add(r.get_mpz_t(), x.get_mpz_t(), y.get_mpz_t());
    return r;
  }
  static mpz_class sub(const mpz_class &x, const mpz_class &y) {
    mpz_class r;
    mpz_sub(r.get_mpz_t(), x.get_mpz_t(), y.get_mpz_t());
    return r;
  }
  static mpz_class mul(const mpz_class &x, const mpz_class &y) {
    mpz_class r;
    mpz_mul(r.get_mpz_t(), x.get_mpz_t(), y.get_mpz_t());
    return r;
  }
  static mpz_class negate(const mpz_class &x) { return sub(mpz_class(0UL), x); }
  static mpz_class pow2(unsigned w) {
    mpz_class r;
    mpz_ui_pow_ui(r.get_mpz_t(), 2, w);
    return r;
  }
  static mpz_class norm(const mpz_class &v, const mpz_class &mod) {
    mpz_class r;
    mpz_fdiv_r(r.get_mpz_t(), v.get_mpz_t(), mod.get_mpz_t());
    return r;
  }
  static unsigned tz(const mpz_class &c, unsigned w) {
    return c == 0 ? w : std::min<unsigned>(w, mpz_scan1(c.get_mpz_t(), 0));
  }

  /// the bit width of a bit-vector or pointer term; 0 otherwise
  unsigned width(const Expr &e) {
    Expr s = m_tc.typeOf(e);
    if (isOpX<BVSORT>(s))
      return op::bv::width(s);
    if (isOpX<PTRSORT>(s))
      return op::ptr::width(s);
    return 0;
  }

  /// a PTR_SEGMENT below \p e (memoized)
  bool hasSegment(const Expr &e) {
    auto it = m_seg.find(e.get());
    if (it != m_seg.end())
      return it->second.second;
    bool r = isOpX<PTR_SEGMENT>(e);
    for (size_t k = 0; !r && k < e->arity(); ++k)
      r = hasSegment(Expr(e->arg(k)));
    m_seg.emplace(e.get(), std::make_pair(e, r)); // e kept alive: the key
    return r;
  }

  /// \p e += its linear form at width w times \p f; false: not readable
  bool add(const Expr &e, unsigned w, const mpz_class &f, Lin &out) {
    if (op::bv::is_bvnum(e)) {
      out.k = sum(out.k, mul(f, op::bv::toMpz(e)));
      return true;
    }
    if (isOpX<BADD>(e)) {
      for (size_t k = 0; k < e->arity(); ++k)
        if (!add(Expr(e->arg(k)), w, f, out))
          return false;
      return true;
    }
    if (isOpX<BSUB>(e) && e->arity() == 2)
      return add(Expr(e->arg(0)), w, f, out) &&
             add(Expr(e->arg(1)), w, negate(f), out);
    if (isOpX<BNEG>(e) && e->arity() == 1)
      return add(Expr(e->arg(0)), w, negate(f), out);
    if (isOpX<BMUL>(e) && e->arity() == 2) {
      if (op::bv::is_bvnum(e->arg(0)))
        return add(Expr(e->arg(1)), w, mul(f, op::bv::toMpz(e->arg(0))), out);
      if (op::bv::is_bvnum(e->arg(1)))
        return add(Expr(e->arg(0)), w, mul(f, op::bv::toMpz(e->arg(1))), out);
    }
    if (op::ptr::isMarker(e) && width(Expr(e->arg(0))) == w)
      return add(Expr(e->arg(0)), w, f, out);
    if (op::ptr::isPtrIndex(e)) {
      // b + sum x_k s_k + c + K (PtrIndexExpander::arith)
      if (!add(op::ptr::base(e), w, f, out))
        return false;
      for (size_t k = 0; k < op::ptr::numIndices(e); ++k)
        if (!add(op::ptr::index(e, k), w, mul(f, op::ptr::stride(e, k)), out))
          return false;
      out.k =
          sum(out.k, mul(f, sum(op::ptr::constant(e), op::ptr::byteOffset(e))));
      return true;
    }
    if (width(e) != w)
      return false;
    mpz_class &c = out.coef[e.get()];
    c = sum(c, f);
    return true;
  }
  bool lin(const Expr &e, unsigned w, Lin &out) {
    return add(e, w, mpz_class(1UL), out);
  }

  /// i = j: PTR_EQ for pointers (an address compare), EQ otherwise
  Expr indexEq(const Expr &i, const Expr &j) {
    if (isOpX<PTRSORT>(m_tc.typeOf(i)))
      return mk<PTR_EQ>(i, j);
    return mk<EQ>(i, j);
  }

  RewriteStats &m_stats;
  TypeChecker m_tc;
  std::unordered_map<ENode *, std::pair<Expr, bool>> m_seg;
};

} // namespace flatarr
} // namespace expr
