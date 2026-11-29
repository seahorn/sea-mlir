// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- ArenaBvRules.cpp - the pure bit-vector slice as arena rules --------===//
//
// The rules of `sea-vc --simplify` without memory rules on plain
// bit-vectors (include/sea/Expr/BvRules.hh, and the SeaM rules of
// SeaMRules.hh that SeaMRewriteConfig::doRewrite runs before them: ite,
// neg, neq, sub, the flatten / fold / sort of add), in the order doRewrite
// tries them, as programs of the arena machine (Machine.hh) or builtins.
// docs/design/Arena.md, "P3: BV slice", lists each rule, its class, and
// where it differs from the current rewriter.
//
// Term order: the current rewriter sorts AC arguments by Expr creation id
// (BvRules.hh, "Term order"); these rules sort by the arena's order key. The
// registered-bases-first order of a sum (BaseRegistry) has no arena
// counterpart: the arena has no base flag.
//
//===----------------------------------------------------------------------===//

#include "sea/Expr/Arena/Machine.hh"

#include <algorithm>

namespace expr {
namespace arena {
namespace rw {

namespace {

mpz_class pow2(unsigned w) {
  mpz_class m;
  mpz_ui_pow_ui(m.get_mpz_t(), 2, w);
  return m;
}
mpz_class modPow2(const mpz_class &v, unsigned w) {
  mpz_class r, m = pow2(w);
  mpz_fdiv_r(r.get_mpz_t(), v.get_mpz_t(), m.get_mpz_t());
  return r;
}
mpz_class ones(unsigned w) { return pow2(w) - mpz_class(1L); }

/// AC terms with their positions in the one-level flattened argument list
/// (the witness: the position of each kept term, in output order).
struct Term {
  NodeId n;
  int64_t pos;
};

bool keyLess(const Arena &A, NodeId a, NodeId b) {
  return A.orderKey(a) < A.orderKey(b);
}

/// The arguments of \p n with those of operator \p op opened one level.
void flatten1(const Arena &A, NodeId n, Op op,
              llvm::SmallVectorImpl<NodeId> &flat) {
  for (NodeId a : A.args(n)) {
    if (A.op(a) == op) {
      auto aa = A.args(a);
      flat.append(aa.begin(), aa.end());
    } else {
      flat.push_back(a);
    }
  }
}

/// op(args) unless that is \p n's own structure (no firing): out stays none.
bool build(Machine &M, NodeId n, Op op, llvm::ArrayRef<NodeId> args,
           NodeId &out) {
  Arena &A = M.arena();
  if (A.op(n) == op && A.args(n) == args)
    return false;
  out = args.size() == 1 ? args[0] : M.mk(op, args);
  return out != n;
}

void witness(Firing &f, llvm::ArrayRef<Term> terms) {
  for (const Term &t : terms)
    f.adv.push_back(t.pos);
}

//===--------------------------------------------------------------------===//
// builtins
//===--------------------------------------------------------------------===//

/// bvmul / bvand / bvor / bvxor (BvRules.hh, ac): one level flattened,
/// numerals folded (last, dropped if the unit), a zero (or bvor's all-ones)
/// absorbs, sorted by order key, duplicates dropped (bvand, bvor), equal
/// pairs cancel (bvxor). Class ac(op).
bool acBuiltin(Machine &M, NodeId n, NodeId &out, Firing &f,
               const char *&label) {
  (void)label;
  Arena &A = M.arena();
  const Op op = A.op(n);
  const unsigned w = M.widthOf(n);
  if (!w)
    return false;
  llvm::SmallVector<NodeId, 8> flat;
  flatten1(A, n, op, flat);
  mpz_class acc, v;
  bool haveNum = false;
  llvm::SmallVector<Term, 8> terms;
  for (size_t i = 0; i < flat.size(); ++i) {
    if (!M.numVal(flat[i], v)) {
      terms.push_back({flat[i], int64_t(i)});
      continue;
    }
    if (!haveNum)
      acc = v, haveNum = true;
    else if (op == Op::BMul)
      acc = modPow2(acc * v, w);
    else if (op == Op::BAnd)
      acc = acc & v;
    else if (op == Op::BOr)
      acc = acc | v;
    else
      acc = acc ^ v;
  }
  const mpz_class unit = op == Op::BAnd   ? ones(w)
                         : op == Op::BMul ? mpz_class(1L)
                                          : mpz_class(0L);
  if (haveNum && (((op == Op::BMul || op == Op::BAnd) && acc == 0) ||
                  (op == Op::BOr && acc == ones(w)))) {
    out = M.mkNum(acc, w);
    return true;
  }
  std::stable_sort(
      terms.begin(), terms.end(),
      [&](const Term &a, const Term &b) { return keyLess(A, a.n, b.n); });
  if (op == Op::BAnd || op == Op::BOr) {
    terms.erase(
        std::unique(terms.begin(), terms.end(),
                    [](const Term &a, const Term &b) { return a.n == b.n; }),
        terms.end());
  } else if (op == Op::BXor) {
    llvm::SmallVector<Term, 8> odd;
    for (size_t i = 0; i < terms.size();) {
      size_t j = i;
      while (j < terms.size() && terms[j].n == terms[i].n)
        ++j;
      if ((j - i) % 2)
        odd.push_back(terms[i]);
      i = j;
    }
    terms.swap(odd);
  }
  llvm::SmallVector<NodeId, 8> args;
  for (const Term &t : terms)
    args.push_back(t.n);
  if (haveNum && acc != unit)
    args.push_back(M.mkNum(acc, w));
  if (args.empty()) {
    out = M.mkNum(haveNum ? acc : unit, w);
    return true;
  }
  if (!build(M, n, op, args, out))
    return false;
  witness(f, terms);
  return true;
}

/// bvadd (SeaMRules.hh, add, with simplify): one level flattened, numerals
/// folded mod 2^w (last, dropped if 0), the terms sorted by order key.
/// Class ac(bvadd). Not ported: registered bases first; the ite pull of a
/// pointer sum (no pointer at the boundary).
bool addBuiltin(Machine &M, NodeId n, NodeId &out, Firing &f,
                const char *&label) {
  (void)label;
  Arena &A = M.arena();
  const unsigned w = M.widthOf(n);
  if (!w)
    return false;
  llvm::SmallVector<NodeId, 8> flat;
  flatten1(A, n, Op::BAdd, flat);
  mpz_class sum(0L), v;
  llvm::SmallVector<Term, 8> terms;
  for (size_t i = 0; i < flat.size(); ++i) {
    if (M.numVal(flat[i], v))
      sum = sum + v;
    else
      terms.push_back({flat[i], int64_t(i)});
  }
  sum = modPow2(sum, w);
  std::stable_sort(
      terms.begin(), terms.end(),
      [&](const Term &a, const Term &b) { return keyLess(A, a.n, b.n); });
  llvm::SmallVector<NodeId, 8> args;
  for (const Term &t : terms)
    args.push_back(t.n);
  if (sum != 0)
    args.push_back(M.mkNum(sum, w));
  if (args.empty()) {
    out = M.mkNum(sum, w);
    return true;
  }
  if (!build(M, n, Op::BAdd, args, out))
    return false;
  witness(f, terms);
  return true;
}

/// and / or (BvRules.hh, andOr): units dropped, a zero is the result, one
/// level flattened, sorted by order key, duplicates dropped, x with !x gives
/// the zero. Class ac(and) / ac(or).
bool andOrBuiltin(Machine &M, NodeId n, NodeId &out, Firing &f,
                  const char *&label) {
  (void)label;
  Arena &A = M.arena();
  const Op op = A.op(n);
  const bool isAnd = op == Op::And;
  const Op unitOp = isAnd ? Op::True : Op::False,
           zeroOp = isAnd ? Op::False : Op::True;
  llvm::SmallVector<NodeId, 8> flat;
  flatten1(A, n, op, flat);
  llvm::SmallVector<Term, 8> terms;
  for (size_t i = 0; i < flat.size(); ++i) {
    if (A.op(flat[i]) == zeroOp) {
      out = flat[i];
      return true;
    }
    if (A.op(flat[i]) != unitOp)
      terms.push_back({flat[i], int64_t(i)});
  }
  std::stable_sort(
      terms.begin(), terms.end(),
      [&](const Term &a, const Term &b) { return keyLess(A, a.n, b.n); });
  terms.erase(
      std::unique(terms.begin(), terms.end(),
                  [](const Term &a, const Term &b) { return a.n == b.n; }),
      terms.end());
  if (terms.size() > 1)
    for (const Term &t : terms)
      if (A.op(t.n) == Op::Not)
        for (const Term &u : terms)
          if (u.n == A.arg(t.n, 0)) {
            out = A.mkBool(!isAnd);
            return true;
          }
  if (terms.empty()) {
    out = A.mkBool(isAnd);
    return true;
  }
  llvm::SmallVector<NodeId, 8> args;
  for (const Term &t : terms)
    args.push_back(t.n);
  if (!build(M, n, op, args, out))
    return false;
  witness(f, terms);
  return true;
}

/// extract(h, l, concat(...)) (BvRules.hh, extract): the parts that overlap
/// [l, h], the outer ones cut. Class slice.
bool extractConcatBuiltin(Machine &M, NodeId n, NodeId &out, Firing &f,
                          const char *&label) {
  (void)f;
  (void)label;
  Arena &A = M.arena();
  const NodeId x = A.arg(n, 0);
  if (A.op(x) != Op::Concat)
    return false;
  const unsigned h = A.extractHi(n), l = A.extractLo(n);
  const unsigned k = A.arity(x);
  llvm::SmallVector<unsigned, 8> ws(k);
  for (unsigned i = 0; i < k; ++i)
    if (!(ws[i] = M.widthOf(A.arg(x, i))))
      return false;
  llvm::SmallVector<NodeId, 8> parts;
  unsigned lo = 0;
  for (unsigned i = k; i-- > 0;) {
    const unsigned hi = lo + ws[i] - 1;
    if (hi >= l && lo <= h) {
      unsigned a = std::max(l, lo) - lo, b = std::min(h, hi) - lo;
      NodeId p = A.arg(x, i);
      parts.insert(parts.begin(),
                   (a == 0 && b + 1 == ws[i])
                       ? p
                       : M.mk(Op::Extract, {p}, (uint64_t(b) << 32) | a));
    }
    lo = hi + 1;
  }
  out = parts.size() == 1 ? parts[0] : M.mk(Op::Concat, parts);
  return out != x || parts.size() != 1;
}

/// A lower bound of the low bits of \p e that are zero in every value
/// (BvRules.hh, zeroLow), looking \p depth levels down.
unsigned zeroLow(Machine &M, NodeId e, unsigned w, unsigned depth) {
  Arena &A = M.arena();
  mpz_class v;
  if (M.numVal(e, v))
    return v == 0 ? w : std::min<unsigned>(mpz_scan1(v.get_mpz_t(), 0), w);
  if (!depth)
    return 0;
  switch (A.op(e)) {
  case Op::BMul: {
    unsigned z = 0;
    for (NodeId a : A.args(e)) {
      if (z >= w)
        break;
      z += zeroLow(M, a, w, depth - 1);
    }
    return std::min(z, w);
  }
  case Op::BAdd:
  case Op::BOr:
  case Op::BXor: {
    unsigned z = w;
    for (NodeId a : A.args(e)) {
      if (!z)
        break;
      z = std::min(z, zeroLow(M, a, w, depth - 1));
    }
    return z;
  }
  case Op::BAnd: {
    unsigned z = 0;
    for (NodeId a : A.args(e))
      z = std::max(z, zeroLow(M, a, w, depth - 1));
    return z;
  }
  case Op::Ite:
    return std::min(zeroLow(M, A.arg(e, 1), w, depth - 1),
                    zeroLow(M, A.arg(e, 2), w, depth - 1));
  case Op::BShl:
    if (M.numVal(A.arg(e, 1), v)) {
      if (v >= mpz_class(static_cast<unsigned long>(w)))
        return w;
      return std::min<unsigned>(w, unsigned(v.get_ui()) +
                                       zeroLow(M, A.arg(e, 0), w, depth - 1));
    }
    return 0;
  default:
    return 0;
  }
}

unsigned zeroLowSum(Machine &M, llvm::ArrayRef<NodeId> terms, unsigned w) {
  if (terms.size() == 1)
    return zeroLow(M, terms.front(), w, 3);
  unsigned z = w;
  for (size_t i = 0; i < terms.size() && z; ++i)
    z = std::min(z, zeroLow(M, terms[i], w, 2));
  return z;
}

/// The sum of \p terms (sorted by key) and the numeral \p d (last, none if
/// 0), as the add builtin builds it.
NodeId sumOf(Machine &M, llvm::SmallVector<NodeId, 4> terms, const mpz_class &d,
             unsigned w) {
  Arena &A = M.arena();
  std::stable_sort(terms.begin(), terms.end(),
                   [&](NodeId a, NodeId b) { return keyLess(A, a, b); });
  if (d != 0)
    terms.push_back(M.mkNum(d, w));
  if (terms.empty())
    return M.mkNum(mpz_class(0L), w);
  if (terms.size() == 1)
    return terms[0];
  return M.mk(Op::BAdd, terms);
}

/// a = b with a side a sum or a numeral (BvRules.hh, eq: bv.eq.linear and
/// the low-zero refutations). Class lin.
bool eqLinearBuiltin(Machine &M, NodeId n, NodeId &out, Firing &f,
                     const char *&label) {
  (void)f;
  Arena &A = M.arena();
  const NodeId a = A.arg(n, 0), b = A.arg(n, 1);
  mpz_class v;
  const bool linear = A.op(a) == Op::BAdd || A.op(b) == Op::BAdd ||
                      A.op(a) == Op::Num || A.op(b) == Op::Num;
  if (!linear)
    return false;
  const unsigned w = M.widthOf(a);
  if (!w)
    return false;
  llvm::SmallVector<NodeId, 4> As, Bs;
  mpz_class ca(0L), cb(0L);
  auto collect = [&](NodeId e, llvm::SmallVectorImpl<NodeId> &terms,
                     mpz_class &c) {
    auto one = [&](NodeId t) {
      if (M.numVal(t, v))
        c = c + v;
      else
        terms.push_back(t);
    };
    if (A.op(e) == Op::BAdd)
      for (NodeId t : A.args(e))
        one(t);
    else
      one(e);
  };
  collect(a, As, ca);
  collect(b, Bs, cb);
  auto less = [&](NodeId x, NodeId y) { return keyLess(A, x, y); };
  std::stable_sort(As.begin(), As.end(), less);
  std::stable_sort(Bs.begin(), Bs.end(), less);
  llvm::SmallVector<NodeId, 4> A2, B2;
  for (size_t i = 0, j = 0; i < As.size() || j < Bs.size();) {
    if (i < As.size() && j < Bs.size() && As[i] == Bs[j]) {
      ++i, ++j;
    } else if (j >= Bs.size() || (i < As.size() && less(As[i], Bs[j]))) {
      A2.push_back(As[i++]);
    } else {
      B2.push_back(Bs[j++]);
    }
  }
  mpz_class d = modPow2(ca - cb, w);
  if (A2.empty() && B2.empty()) {
    label = "bv.eq.linear";
    out = A.mkBool(d == 0);
    return true;
  }
  NodeId l, r;
  if (B2.empty()) {
    l = sumOf(M, A2, mpz_class(0L), w);
    r = M.mkNum(mpz_class(0L) - d, w);
  } else if (A2.empty()) {
    l = sumOf(M, B2, mpz_class(0L), w);
    r = M.mkNum(d, w);
  } else {
    if (std::lexicographical_compare(B2.begin(), B2.end(), A2.begin(), A2.end(),
                                     less)) {
      std::swap(A2, B2);
      d = modPow2(mpz_class(0L) - d, w);
    }
    l = sumOf(M, A2, d, w);
    r = sumOf(M, B2, mpz_class(0L), w);
  }
  if (M.numVal(r, v) && v != 0) {
    unsigned z = zeroLow(M, l, w, 3);
    if (z && modPow2(v, z) != 0) {
      label = "bv.eq.low-zero";
      out = A.mkBool(false);
      return true;
    }
  }
  if (!A2.empty() && !B2.empty() && d != 0) {
    unsigned z = std::min(zeroLowSum(M, A2, w), zeroLowSum(M, B2, w));
    if (z && modPow2(d, z) != 0) {
      label = "bv.eq.low-zero2";
      out = A.mkBool(false);
      return true;
    }
  }
  if (l == a && r == b)
    return false; // l and r are a and b: nodes built for them are collected
  label = "bv.eq.linear";
  out = M.mk(Op::Eq, {l, r});
  return true;
}

//===--------------------------------------------------------------------===//
// the table
//===--------------------------------------------------------------------===//

constexpr auto N = Asm::N;
constexpr auto L = Asm::L;

struct TableBuilder {
  RuleSet rs;
  void prog(const char *name, Op root, const char *cls, Asm a) {
    RuleDef r;
    r.name = name;
    r.root = root;
    r.cls = cls;
    r.code = a.take();
    rs.rules.push_back(std::move(r));
  }
  void builtin(const char *name, Op root, const char *cls, const char *bname,
               BuiltinFn fn, std::vector<std::string> labels, uint64_t wake1,
               bool wakeAny) {
    RuleDef r;
    r.name = name;
    r.root = root;
    r.cls = cls;
    r.builtin = fn;
    r.builtinName = bname;
    r.labels = std::move(labels);
    r.wake1 = wake1;
    r.wakeAny = wakeAny;
    rs.rules.push_back(std::move(r));
  }
};

/// root, then its arguments in n1, n2, ...
Asm with(Op root, unsigned k) {
  Asm a;
  a.op(0, root);
  for (unsigned i = 0; i < k; ++i)
    a.arg(0, i, uint8_t(i + 1));
  return a;
}

RuleSet makeBvSlice() {
  TableBuilder T;
  const char *B = "bool";

  // ---- ite: SeaMRules.hh ite (plain bit-vectors), then BvRules.hh ite ----
  T.prog("ite.true", Op::Ite, B, with(Op::Ite, 3).op(1, Op::True).result(2));
  T.prog("ite.false", Op::Ite, B, with(Op::Ite, 3).op(1, Op::False).result(3));
  // sameAddr on plain bit-vectors: one node (see Arena.md)
  T.prog("ite.same", Op::Ite, B, with(Op::Ite, 3).same(2, 3).result(2));
  T.prog("ite.bool", Op::Ite, B,
         with(Op::Ite, 3).op(2, Op::True).op(3, Op::False).result(1));
  T.prog("ite.bool", Op::Ite, B,
         with(Op::Ite, 3)
             .op(2, Op::False)
             .op(3, Op::True)
             .mk(4, Op::Not, {N(1)})
             .result(4));
  // ite(a, b, ite(!a, c, d)) and ite(!a, b, ite(a, c, d)) -> ite(., b, c)
  T.prog("ite.neg-cond", Op::Ite, B,
         with(Op::Ite, 3)
             .op(3, Op::Ite)
             .arg(3, 0, 4)
             .op(4, Op::Not)
             .arg(4, 0, 5)
             .same(5, 1)
             .arg(3, 1, 6)
             .mk(7, Op::Ite, {N(1), N(2), N(6)})
             .result(7));
  T.prog("ite.neg-cond", Op::Ite, B,
         with(Op::Ite, 3)
             .op(3, Op::Ite)
             .op(1, Op::Not)
             .arg(1, 0, 4)
             .arg(3, 0, 5)
             .same(4, 5)
             .arg(3, 1, 6)
             .mk(7, Op::Ite, {N(1), N(2), N(6)})
             .result(7));
  T.prog("bool.ite-neg-cond", Op::Ite, B,
         with(Op::Ite, 3)
             .op(1, Op::Not)
             .arg(1, 0, 4)
             .mk(5, Op::Ite, {N(4), N(3), N(2)})
             .result(5));
  T.prog(
      "bool.ite-and-or", Op::Ite, B,
      with(Op::Ite, 3).op(3, Op::False).mk(4, Op::And, {N(1), N(2)}).result(4));
  T.prog("bool.ite-and-or", Op::Ite, B,
         with(Op::Ite, 3).same(3, 1).mk(4, Op::And, {N(1), N(2)}).result(4));
  T.prog("bool.ite-and-or", Op::Ite, B,
         with(Op::Ite, 3)
             .op(3, Op::True)
             .mk(4, Op::Not, {N(1)})
             .mk(5, Op::Or, {N(4), N(2)})
             .result(5));
  T.prog("bool.ite-and-or", Op::Ite, B,
         with(Op::Ite, 3)
             .op(2, Op::False)
             .mk(4, Op::Not, {N(1)})
             .mk(5, Op::And, {N(4), N(3)})
             .result(5));
  T.prog(
      "bool.ite-and-or", Op::Ite, B,
      with(Op::Ite, 3).op(2, Op::True).mk(4, Op::Or, {N(1), N(3)}).result(4));
  T.prog("bool.ite-and-or", Op::Ite, B,
         with(Op::Ite, 3).same(2, 1).mk(4, Op::Or, {N(1), N(3)}).result(4));
  // the same value on two paths; d != c is a priority (search-only): the
  // rewrite holds for d = c too
  T.prog("bv.ite-merge", Op::Ite, B,
         with(Op::Ite, 3)
             .op(3, Op::Ite)
             .arg(3, 1, 4)
             .same(4, 2)
             .arg(3, 0, 5)
             .nsame(5, 1)
             .arg(3, 2, 6)
             .mk(7, Op::Or, {N(1), N(5)})
             .mk(8, Op::Ite, {N(7), N(2), N(6)})
             .result(8));
  T.prog("bv.ite-merge", Op::Ite, B,
         with(Op::Ite, 3)
             .op(2, Op::Ite)
             .arg(2, 2, 4)
             .same(4, 3)
             .arg(2, 0, 5)
             .nsame(5, 1)
             .arg(2, 1, 6)
             .mk(7, Op::And, {N(1), N(5)})
             .mk(8, Op::Ite, {N(7), N(6), N(3)})
             .result(8));
  T.prog("bool.ite-same-cond", Op::Ite, B,
         with(Op::Ite, 3)
             .op(3, Op::Ite)
             .arg(3, 0, 4)
             .same(4, 1)
             .arg(3, 2, 5)
             .mk(6, Op::Ite, {N(1), N(2), N(5)})
             .result(6));
  T.prog("bool.ite-same-cond", Op::Ite, B,
         with(Op::Ite, 3)
             .op(2, Op::Ite)
             .arg(2, 0, 4)
             .same(4, 1)
             .arg(2, 1, 5)
             .mk(6, Op::Ite, {N(1), N(5), N(3)})
             .result(6));

  // ---- = : BvRules.hh eq (SeaM's decisions are not ported) ---------------
  T.prog("bv.eq.refl", Op::Eq, B,
         with(Op::Eq, 2).same(1, 2).mkbool(3, true).result(3));
  T.prog("bv.eq.bool", Op::Eq, B,
         with(Op::Eq, 2)
             .op(1, Op::True)
             .op(2, Op::False)
             .mkbool(3, false)
             .result(3));
  T.prog("bv.eq.bool", Op::Eq, B,
         with(Op::Eq, 2)
             .op(1, Op::False)
             .op(2, Op::True)
             .mkbool(3, false)
             .result(3));
  T.prog("bv.eq.bool", Op::Eq, B, with(Op::Eq, 2).op(2, Op::True).result(1));
  T.prog("bv.eq.bool", Op::Eq, B,
         with(Op::Eq, 2).op(2, Op::False).mk(3, Op::Not, {N(1)}).result(3));
  T.prog("bv.eq.bool", Op::Eq, B, with(Op::Eq, 2).op(1, Op::True).result(2));
  T.prog("bv.eq.bool", Op::Eq, B,
         with(Op::Eq, 2).op(1, Op::False).mk(3, Op::Not, {N(2)}).result(3));
  // ite(c, n1, n2) = n3 over numerals, either side
  for (int side = 0; side < 2; ++side) {
    const uint8_t it = side ? 2 : 1, nm = side ? 1 : 2;
    auto pre = [&]() {
      Asm a = with(Op::Eq, 2);
      a.op(it, Op::Ite)
          .arg(it, 1, 3)
          .num(3, 0)
          .arg(it, 2, 4)
          .num(4, 1)
          .num(nm, 2);
      return a;
    };
    T.prog("bv.eq.ite-const", Op::Eq, B,
           pre().ieq(0, 2).ieq(1, 2).mkbool(5, true).result(5));
    T.prog("bv.eq.ite-const", Op::Eq, B,
           pre().ine(0, 2).ine(1, 2).mkbool(5, false).result(5));
    T.prog("bv.eq.ite-const", Op::Eq, B,
           pre().ieq(0, 2).ine(1, 2).arg(it, 0, 5).result(5));
    T.prog("bv.eq.ite-const", Op::Eq, B,
           pre()
               .ine(0, 2)
               .ieq(1, 2)
               .arg(it, 0, 5)
               .mk(6, Op::Not, {N(5)})
               .result(6));
  }
  T.builtin("bv.eq.linear", Op::Eq, "lin", "eq-linear", eqLinearBuiltin,
            {"bv.eq.linear", "bv.eq.low-zero", "bv.eq.low-zero2"}, 0, true);
  // neither side a sum or a numeral (else the builtin above applies), the
  // sides by order key: all search-only, the swap holds always
  T.prog("bv.eq.order", Op::Eq, B,
         with(Op::Eq, 2)
             .notop(1, Op::BAdd)
             .notop(2, Op::BAdd)
             .notop(1, Op::Num)
             .notop(2, Op::Num)
             .keylt(2, 1)
             .mk(3, Op::Eq, {N(2), N(1)})
             .result(3));

  // ---- distinct, not, and / or, => ---------------------------------------
  T.prog("cmp.neq", Op::Neq, B,
         with(Op::Neq, 2)
             .mk(3, Op::Eq, {N(1), N(2)})
             .mk(4, Op::Not, {N(3)})
             .result(4));
  T.prog("bool.neg", Op::Not, B,
         with(Op::Not, 1).op(1, Op::True).mkbool(2, false).result(2));
  T.prog("bool.neg", Op::Not, B,
         with(Op::Not, 1).op(1, Op::False).mkbool(2, true).result(2));
  T.prog("bool.neg", Op::Not, B,
         with(Op::Not, 1).op(1, Op::Not).arg(1, 0, 2).result(2));
  // a branch true / false / a negation is a priority (search-only)
  T.prog("bool.neg-ite", Op::Not, B,
         with(Op::Not, 1)
             .op(1, Op::Ite)
             .arg(1, 0, 2)
             .arg(1, 1, 3)
             .arg(1, 2, 4)
             .opin2(3, 4, {Op::True, Op::False, Op::Not})
             .mk(5, Op::Not, {N(3)})
             .mk(6, Op::Not, {N(4)})
             .mk(7, Op::Ite, {N(2), N(5), N(6)})
             .result(7));
  T.builtin("bool.and", Op::And, "ac(and)", "and-or", andOrBuiltin, {}, 0,
            true);
  T.builtin("bool.or", Op::Or, "ac(or)", "and-or", andOrBuiltin, {}, 0, true);
  T.prog("bool.impl", Op::Implies, B,
         with(Op::Implies, 2).op(1, Op::True).result(2));
  T.prog("bool.impl", Op::Implies, B,
         with(Op::Implies, 2).op(2, Op::True).mkbool(3, true).result(3));
  T.prog("bool.impl", Op::Implies, B,
         with(Op::Implies, 2).op(1, Op::False).mkbool(3, true).result(3));
  T.prog("bool.impl", Op::Implies, B,
         with(Op::Implies, 2).same(1, 2).mkbool(3, true).result(3));
  T.prog(
      "bool.impl", Op::Implies, B,
      with(Op::Implies, 2).op(2, Op::False).mk(3, Op::Not, {N(1)}).result(3));

  // ---- bvadd, bvsub: SeaMRules.hh add / sub ------------------------------
  T.builtin("add.normalize", Op::BAdd, "ac(bvadd)", "add", addBuiltin, {}, 0,
            true);
  T.prog("sub.self", Op::BSub, "lin",
         with(Op::BSub, 2)
             .same(1, 2)
             .width(0, 0)
             .iconst(1, 0)
             .mknum(3, 1, 0)
             .result(3));
  T.prog("sub.const", Op::BSub, "lin",
         with(Op::BSub, 2)
             .num(2, 0)
             .width(0, 1)
             .ineg(2, 0)
             .mknum(3, 2, 1)
             .mk(4, Op::BAdd, {N(1), N(3)})
             .result(4));

  // ---- extract / concat / extensions: BvRules.hh ------------------------
  T.prog("bv.extract.num", Op::Extract, "eval",
         with(Op::Extract, 1)
             .num(1, 0)
             .hi(0, 1)
             .lo(0, 2)
             .ishr(3, 0, 2)
             .isub(4, 1, 2)
             .iconst(5, 1)
             .iadd(6, 4, 5)
             .mknum(2, 3, 6)
             .result(2));
  T.prog("bv.extract.full", Op::Extract, "slice",
         with(Op::Extract, 1)
             .width(1, 0)
             .lo(0, 1)
             .iconst(2, 0)
             .ieq(1, 2)
             .hi(0, 3)
             .iconst(4, 1)
             .iadd(5, 3, 4)
             .ieq(5, 0)
             .result(1));
  T.prog("bv.extract.extract", Op::Extract, "slice",
         with(Op::Extract, 1)
             .op(1, Op::Extract)
             .arg(1, 0, 2)
             .hi(0, 0)
             .lo(0, 1)
             .lo(1, 2)
             .iadd(3, 0, 2)
             .iadd(4, 1, 2)
             .mk(3, Op::Extract, {N(2)}, {3, 4})
             .result(3));
  T.builtin("bv.extract.concat", Op::Extract, "slice", "extract-concat",
            extractConcatBuiltin, {}, uint64_t(1) << unsigned(Op::Concat),
            false);
  // concat: one nested concat / adjacent numeral pair / adjacent extract
  // pair at a time, at the position pick chooses (the advice)
  T.prog("bv.concat.flatten", Op::Concat, "slice",
         Asm()
             .op(0, Op::Concat)
             .pick(0, 0)
             .argi(0, 0, 1)
             .op(1, Op::Concat)
             .args(0, 0)
             .iconst(1, 0)
             .sub(0, 1, 0, 1)
             .args(1, 2)
             .iconst(2, 1)
             .iadd(3, 0, 2)
             .len(0, 4)
             .sub(0, 3, 4, 3)
             .mk(2, Op::Concat, {L(1), L(2), L(3)}, {}, true)
             .result(2));
  T.prog("bv.concat.num", Op::Concat, "slice",
         Asm()
             .op(0, Op::Concat)
             .pick(0, 0)
             .argi(0, 0, 1)
             .num(1, 5)
             .iconst(2, 1)
             .iadd(3, 0, 2)
             .argi(0, 3, 2)
             .num(2, 6)
             .width(2, 7)
             .width(1, 8)
             .args(0, 0)
             .iconst(1, 0)
             .sub(0, 1, 0, 1)
             .iconst(12, 2)
             .iadd(12, 0, 12)
             .len(0, 4)
             .sub(0, 12, 4, 2)
             .ishl(9, 5, 7)
             .iadd(10, 9, 6)
             .iadd(11, 8, 7)
             .mknum(3, 10, 11)
             .mk(4, Op::Concat, {L(1), N(3), L(2)}, {}, true)
             .result(4));
  T.prog("bv.concat.merge", Op::Concat, "slice",
         Asm()
             .op(0, Op::Concat)
             .pick(0, 0)
             .argi(0, 0, 1)
             .op(1, Op::Extract)
             .iconst(2, 1)
             .iadd(3, 0, 2)
             .argi(0, 3, 2)
             .op(2, Op::Extract)
             .arg(1, 0, 3)
             .arg(2, 0, 4)
             .same(3, 4)
             .lo(1, 5)
             .hi(2, 6)
             .iadd(7, 6, 2)
             .ieq(5, 7)
             .hi(1, 8)
             .lo(2, 9)
             .args(0, 0)
             .iconst(1, 0)
             .sub(0, 1, 0, 1)
             .iconst(10, 2)
             .iadd(10, 0, 10)
             .len(0, 4)
             .sub(0, 10, 4, 2)
             .mk(5, Op::Extract, {N(3)}, {8, 9})
             .mk(6, Op::Concat, {L(1), N(5), L(2)}, {}, true)
             .result(6));
  T.prog("bv.zext.num", Op::ZExt, "eval",
         with(Op::ZExt, 1).num(1, 0).width(0, 1).mknum(2, 0, 1).result(2));
  T.prog("bv.sext.num", Op::SExt, "eval",
         with(Op::SExt, 1)
             .num(1, 0)
             .width(1, 2)
             .isext(3, 0, 2)
             .width(0, 1)
             .mknum(2, 3, 1)
             .result(2));

  // ---- bvmul / bvand / bvor / bvxor: BvRules.hh ac -----------------------
  T.builtin("bv.ac.mul", Op::BMul, "ac(bvmul)", "ac", acBuiltin, {}, 0, true);
  T.builtin("bv.ac.and", Op::BAnd, "ac(bvand)", "ac", acBuiltin, {}, 0, true);
  T.builtin("bv.ac.or", Op::BOr, "ac(bvor)", "ac", acBuiltin, {}, 0, true);
  T.builtin("bv.ac.xor", Op::BXor, "ac(bvxor)", "ac", acBuiltin, {}, 0, true);

  // ---- schedule facts (Machine.hh, Gate / ArgPre; docs/design/Arena.md,
  // "Rules and schedules"). A first classification, untuned and not checked:
  // the termination measure of the set is lexicographic, (size, nest, neg,
  // order): size = nodes of the root's tree (folds, identities,
  // absorption, cancellation), nest = nesting of AC / concat operators
  // (flatten), neg = negations above ite / in conditions, order =
  // inversions against the order key (sorting, orientation).
  auto set = [&](const char *name, Gate g, ArgPre pre, const char *measure,
                 std::vector<std::string> after = {}, int hashcons = -1) {
    bool found = false;
    for (RuleDef &r : T.rs.rules)
      if (r.name == name) {
        r.gate = g;
        r.pre = pre;
        r.measure = measure;
        r.after = after;
        if (hashcons >= 0)
          r.needsHashcons = hashcons;
        found = true;
      }
    if (!found)
      fatalArena("rule", std::string("schedule facts for no rule ") + name);
  };
  const Gate NR = Gate::NeverRaises, CG = Gate::CostGated,
             EO = Gate::EnablerOnly;
  const ArgPre ANY = ArgPre::Any, KN = ArgPre::KidsNormal;
  for (const char *n :
       {"ite.true",          "ite.false",       "ite.same",
        "ite.bool",          "ite.neg-cond",    "bool.ite-same-cond",
        "bv.eq.refl",        "bv.eq.bool",      "bv.eq.ite-const",
        "bool.neg",          "bool.impl",       "sub.self",
        "bv.extract.num",    "bv.extract.full", "bv.extract.extract",
        "bv.extract.concat", "bv.concat.num",   "bv.concat.merge",
        "bv.zext.num",       "bv.sext.num"})
    set(n, NR, ANY, "size");
  set("bool.ite-and-or", NR, ANY, "size");
  set("bool.ite-neg-cond", EO, ANY, "neg");
  set("bv.ite-merge", CG, ANY, "size");
  set("bool.neg-ite", CG, ANY, "neg");
  set("cmp.neq", EO, ANY, "size");
  set("sub.const", EO, ANY, "size");
  // flatten breaks sharing: cost-gated; one level, complete on flat kids
  set("add.normalize", CG, KN, "nest");
  set("bool.and", CG, KN, "nest", {}, 1);
  set("bool.or", CG, KN, "nest", {}, 1);
  set("bv.ac.mul", CG, KN, "nest", {}, 0); // a multiset: no identity test
  for (const char *n : {"bv.ac.and", "bv.ac.or", "bv.ac.xor"})
    set(n, CG, KN, "nest", {}, 1);
  set("bv.concat.flatten", CG, ANY, "nest");
  // rebuilds both sides as sums; cancels common terms by node identity
  set("bv.eq.linear", CG, KN, "size", {}, 1);
  // orientation by order key: it must not fight bv.eq.linear's orientation
  // of a linear equation (its search-only guards say the same)
  set("bv.eq.order", EO, ANY, "order", {"bv.eq.linear"});

  T.rs.finish();
  return std::move(T.rs);
}

} // namespace

const RuleSet &bvSlice() {
  static const RuleSet rs = makeBvSlice();
  return rs;
}

} // namespace rw
} // namespace arena
} // namespace expr
