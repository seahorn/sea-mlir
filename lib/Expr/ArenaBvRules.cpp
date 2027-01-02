// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- ArenaBvRules.cpp - the pure bit-vector slice as arena rules --------===//
//
// The rules of `sea-vc --simplify` without memory rules on plain
// bit-vectors (include/sea/Expr/BvRules.hh, and the SeaM rules of
// SeaMRules.hh that SeaMRewriteConfig::doRewrite runs before them: ite,
// neg, neq, sub, the flatten / fold / sort of add), in the order doRewrite
// tries them, as programs of the arena machine (Machine.hh) or builtins.
// docs/design/Arena.md, "The BV slice", lists each rule, its class, and
// where it differs from the current rewriter.
//
// Term order: the current rewriter sorts AC arguments by Expr creation id
// (BvRules.hh, "Term order"); these rules sort by the arena's term order. The
// registered-bases-first order of a sum (BaseRegistry) has no arena
// counterpart: the arena has no base flag.
//
//===----------------------------------------------------------------------===//

#include "sea/Expr/Arena/Machine.hh"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"

#include <algorithm>
#include <cstring>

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
  mpz_class r;
  mpz_fdiv_r_2exp(r.get_mpz_t(), v.get_mpz_t(), w);
  return r;
}
mpz_class ones(unsigned w) { return pow2(w) - mpz_class(1L); }

/// AC terms with their positions in the one-level flattened argument list
/// (the witness: the position of each kept term, in output order).
struct Term {
  NodeId n;
  int64_t pos;
};

/// the term order (Arena::termLess): a function of the terms, so normal
/// forms do not depend on the history of the arena
bool keyLess(const Arena &A, NodeId a, NodeId b) { return A.termLess(a, b); }

/// a fixed order of proposals (a function of the terms, cheap: the term key
/// first; not the rules' order): group phases sort all sums of the cone
bool proposalLess(const Arena &A, NodeId a, NodeId b) {
  const uint64_t ka = A.termKey(a), kb = A.termKey(b);
  return ka != kb ? ka < kb : A.termLess(a, b);
}

/// The arguments of \p n with those of operator \p op opened one level;
/// with \p privateOnly only those of fanout 1 (n is their one user: they
/// die with it, so opening them never raises cost). Returns the number of
/// op arguments left closed. With Machine::deepOpen the nodes of op below an
/// opened one that have one user are opened too, to any depth. They die with
/// n only below a private argument: a shared one that is opened (privateOnly
/// off) stays and keeps them. They count as closed (the flattened list is
/// not the one-level one: no witness).
unsigned flatten1(Machine &M, NodeId n, Op op,
                  llvm::SmallVectorImpl<NodeId> &flat,
                  bool privateOnly = false) {
  const Arena &A = M.arena();
  unsigned closed = 0;
  for (NodeId a : A.args(n)) {
    if (A.op(a) == op && privateOnly && M.fanoutOf(a) != 1)
      ++closed, flat.push_back(a);
    else if (A.op(a) == op) {
      auto aa = A.args(a);
      if (!M.deepOpen(op)) {
        flat.append(aa.begin(), aa.end());
        continue;
      }
      llvm::SmallVector<NodeId, 16> stack(aa.rbegin(), aa.rend());
      while (!stack.empty()) {
        const NodeId x = stack.pop_back_val();
        if (A.op(x) == op && M.fanoutOf(x) == 1) {
          ++closed;
          auto xs = A.args(x);
          stack.append(xs.rbegin(), xs.rend());
        } else {
          flat.push_back(x);
        }
      }
    } else {
      flat.push_back(a);
    }
  }
  return closed;
}

/// Whether \p n has an argument of its own operator with another use. If not,
/// flatten1 opens the same arguments with and without privateOnly, so a
/// private variant would propose its full rule's step again: it is idle then
/// (docs/design/Arena.md, "Rules of the DAG-aware set").
bool hasSharedOpArg(Machine &M, NodeId n) {
  const Arena &A = M.arena();
  const Op op = A.op(n);
  return llvm::any_of(
      A.args(n), [&](NodeId a) { return A.op(a) == op && M.fanoutOf(a) != 1; });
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
/// absorbs, sorted by the term order, duplicates dropped (bvand, bvor), equal
/// pairs cancel (bvxor). Class ac(op).
bool acImpl(Machine &M, NodeId n, NodeId &out, Firing &f, bool privateOnly) {
  Arena &A = M.arena();
  const Op op = A.op(n);
  const unsigned w = M.widthOf(n);
  if (!w)
    return false;
  llvm::SmallVector<NodeId, 8> flat;
  const bool closed = flatten1(M, n, op, flat, privateOnly) != 0;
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
  sortByRuns(terms, [&](const Term &a, const Term &b) {
    return keyLess(A, a.n, b.n);
  });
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
  if (!closed) // a closed argument is no position of the flattened list
    witness(f, terms);
  return true;
}
bool acBuiltin(Machine &M, NodeId n, NodeId &out, Firing &f,
               const char *&label) {
  (void)label;
  return acImpl(M, n, out, f, false);
}
/// acBuiltin opening only private arguments (fanout 1), for a node with a
/// shared one (hasSharedOpArg).
bool acPrivateBuiltin(Machine &M, NodeId n, NodeId &out, Firing &f,
                      const char *&label) {
  (void)label;
  return hasSharedOpArg(M, n) && acImpl(M, n, out, f, true);
}

/// bvadd (SeaMRules.hh, add, with simplify): one level flattened, numerals
/// folded mod 2^w (last, dropped if 0), the terms sorted by the term order.
/// Class ac(bvadd). Not ported: registered bases first; the ite pull of a
/// pointer sum (no pointer at the boundary).
bool addImpl(Machine &M, NodeId n, NodeId &out, Firing &f, bool privateOnly) {
  Arena &A = M.arena();
  const unsigned w = M.widthOf(n);
  if (!w)
    return false;
  llvm::SmallVector<NodeId, 8> flat;
  const bool closed = flatten1(M, n, Op::BAdd, flat, privateOnly) != 0;
  mpz_class sum(0L), v;
  llvm::SmallVector<Term, 8> terms;
  for (size_t i = 0; i < flat.size(); ++i) {
    if (M.numVal(flat[i], v))
      sum = sum + v;
    else
      terms.push_back({flat[i], int64_t(i)});
  }
  sum = modPow2(sum, w);
  sortByRuns(terms, [&](const Term &a, const Term &b) {
    return keyLess(A, a.n, b.n);
  });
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
  if (!closed)
    witness(f, terms);
  return true;
}
bool addBuiltin(Machine &M, NodeId n, NodeId &out, Firing &f,
                const char *&label) {
  (void)label;
  return addImpl(M, n, out, f, false);
}
/// addBuiltin opening only private sums (fanout 1): CanonicalSums'
/// SharedLeaf per node, kept current by fanout events.
bool addPrivateBuiltin(Machine &M, NodeId n, NodeId &out, Firing &f,
                       const char *&label) {
  (void)label;
  return hasSharedOpArg(M, n) && addImpl(M, n, out, f, true);
}

/// whether \p terms hold some x and not x: one pass over a hash set of the
/// terms (linear: a root `and` can have 10^5 conjuncts, and its dry builds
/// run this per candidate)
bool hasComplementPair(const Arena &A, llvm::ArrayRef<Term> terms) {
  if (llvm::none_of(terms, [&](const Term &t) { return A.op(t.n) == Op::Not; }))
    return false;
  llvm::DenseSet<uint32_t> present;
  present.reserve(terms.size());
  for (const Term &t : terms)
    present.insert(t.n.v);
  return llvm::any_of(terms, [&](const Term &t) {
    return A.op(t.n) == Op::Not && present.contains(A.arg(t.n, 0).v);
  });
}

/// and / or (BvRules.hh, andOr): units dropped, a zero is the result, one
/// level flattened, sorted by the term order, duplicates dropped, x with !x
/// gives the zero. Class ac(and) / ac(or).
bool andOrImpl(Machine &M, NodeId n, NodeId &out, Firing &f, bool privateOnly) {
  Arena &A = M.arena();
  const Op op = A.op(n);
  const bool isAnd = op == Op::And;
  const Op unitOp = isAnd ? Op::True : Op::False,
           zeroOp = isAnd ? Op::False : Op::True;
  llvm::SmallVector<NodeId, 8> flat;
  const bool closed = flatten1(M, n, op, flat, privateOnly) != 0;
  llvm::SmallVector<Term, 8> terms;
  for (size_t i = 0; i < flat.size(); ++i) {
    if (A.op(flat[i]) == zeroOp) {
      out = flat[i];
      return true;
    }
    if (A.op(flat[i]) != unitOp)
      terms.push_back({flat[i], int64_t(i)});
  }
  sortByRuns(terms, [&](const Term &a, const Term &b) {
    return keyLess(A, a.n, b.n);
  });
  terms.erase(
      std::unique(terms.begin(), terms.end(),
                  [](const Term &a, const Term &b) { return a.n == b.n; }),
      terms.end());
  if (terms.size() > 1 && hasComplementPair(A, terms)) {
    out = M.mkBool(!isAnd);
    return true;
  }
  if (terms.empty()) {
    out = M.mkBool(isAnd);
    return true;
  }
  llvm::SmallVector<NodeId, 8> args;
  for (const Term &t : terms)
    args.push_back(t.n);
  if (!build(M, n, op, args, out))
    return false;
  if (!closed)
    witness(f, terms);
  return true;
}
bool andOrBuiltin(Machine &M, NodeId n, NodeId &out, Firing &f,
                  const char *&label) {
  (void)label;
  return andOrImpl(M, n, out, f, false);
}
bool andOrPrivateBuiltin(Machine &M, NodeId n, NodeId &out, Firing &f,
                         const char *&label) {
  (void)label;
  return hasSharedOpArg(M, n) && andOrImpl(M, n, out, f, true);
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

/// The machine option that enables bv.extract.ext (sea-terms
/// --rewrite-extract-ext; docs/design/Arena.md, "Extracts of extensions").
constexpr const char *kExtractExtOption = "extract.ext";

/// bv.extract.ext: extract(hi, lo, zext / sext(v)), v of width n, read
/// through the extension (z3 reads a zero_extend as concat(0, v) and pushes
/// the extract):
///   - hi < n: extract(hi, lo, v) (v itself for all of its bits);
///   - zero_extend, lo >= n: the numeral 0;
///   - zero_extend, lo < n <= hi: zero_extend(hi - n + 1, v[n-1:lo]);
///   - sign_extend, lo < n <= hi: sign_extend(hi - n + 1, v[n-1:lo]);
///   - sign_extend, lo >= n: sign_extend(hi - lo, v[n-1:n-1]) (copies of
///     the sign bit; the sign bit itself for a 1-bit slice).
/// Class slice, cost-gated (adderCost: a slice in the extension bits frees
/// the old extract, the extension when it dies; a straddling slice of a
/// shared extension adds nodes and is rejected).
bool extractExtBuiltin(Machine &M, NodeId n, NodeId &out, Firing &f,
                       const char *&label) {
  (void)f;
  (void)label;
  Arena &A = M.arena();
  const NodeId x = A.arg(n, 0);
  const Op xo = A.op(x);
  if (xo != Op::ZExt && xo != Op::SExt)
    return false;
  const NodeId v = A.arg(x, 0);
  const unsigned nw = M.widthOf(v);
  if (!nw)
    return false;
  const unsigned hi = A.extractHi(n), lo = A.extractLo(n);
  auto slice = [&](unsigned h, unsigned l) {
    return (l == 0 && h + 1 == nw)
               ? v
               : M.mk(Op::Extract, {v}, (uint64_t(h) << 32) | l);
  };
  auto extend = [&](Op o, unsigned by, NodeId y) {
    return by == 0 ? y : M.mk(o, {y}, 0, M.widthOf(y) + by);
  };
  if (hi < nw)
    out = slice(hi, lo);
  else if (xo == Op::ZExt && lo >= nw)
    out = M.mkNum(mpz_class(0L), hi - lo + 1);
  else if (lo < nw)
    out = extend(xo, hi - nw + 1, slice(nw - 1, lo));
  else
    out = extend(Op::SExt, hi - lo, slice(nw - 1, nw - 1));
  return out != n;
}

/// The machine option that enables bv.eq.ext (sea-terms --rewrite-eq-ext;
/// docs/design/Arena.md, "Equations of extensions").
constexpr const char *kEqExtOption = "eq.ext";

/// bv.eq.ext: X = K, K a numeral (either side), X = [extract hi lo of]
/// zext / sext(v), v of width n: the bits of X are bits lo.. of v, then
/// zeros (zero_extend) or copies of v's sign bit (sign_extend). The
/// equation is decided on the extension bits and narrowed to v:
///   - a zero bit of X against a one bit of K: false; X all zero bits:
///     true (K = 0) or false;
///   - sign copies (and v's sign bit when the slice holds it) against bits
///     of K that are not all equal: false;
///   - otherwise v[min(hi, n-1):lo'] = K' with lo' = min(lo, n-1) and K'
///     the bits of K over v's part (one bit, the sign, when the slice
///     holds copies only); v itself for all of its bits.
/// Class slice (an equation against a constant: one set of bit literals),
/// cost-gated (adderCost, like every rule of =).
bool eqExtBuiltin(Machine &M, NodeId n, NodeId &out, Firing &f,
                  const char *&label) {
  (void)f;
  (void)label;
  Arena &A = M.arena();
  if (A.arity(n) != 2)
    return false;
  NodeId x = A.arg(n, 0), kn = A.arg(n, 1);
  if (A.op(x) == Op::Num)
    std::swap(x, kn);
  mpz_class k;
  if (A.op(x) == Op::Num || !M.numVal(kn, k))
    return false;
  const unsigned m = M.widthOf(x);
  if (!m)
    return false;
  unsigned lo = 0;
  NodeId e = x;
  if (A.op(x) == Op::Extract) {
    lo = A.extractLo(x);
    e = A.arg(x, 0);
  }
  const Op eo = A.op(e);
  if (eo != Op::ZExt && eo != Op::SExt)
    return false;
  const NodeId v = A.arg(e, 0);
  const unsigned nw = M.widthOf(v);
  if (!nw)
    return false;
  const unsigned hi = lo + m - 1;
  auto bit = [&](unsigned j) { return mpz_tstbit(k.get_mpz_t(), j) != 0; };
  if (eo == Op::ZExt) {
    // bits j >= nw - lo of X are zero
    for (unsigned j = lo >= nw ? 0 : nw - lo; j < m; ++j)
      if (bit(j)) {
        out = M.mkBool(false);
        return true;
      }
    if (lo >= nw) {
      out = M.mkBool(true);
      return true;
    }
  } else {
    // bits j >= s of X are copies of v's sign bit, and so is bit s - 1 when
    // the slice holds the sign bit (s = nw - 1 - lo + 1)
    const unsigned s = lo >= nw ? 0 : nw - 1 - lo;
    for (unsigned j = s + 1; j < m; ++j)
      if (bit(j) != bit(s)) {
        out = M.mkBool(false);
        return true;
      }
  }
  const unsigned l2 = std::min(lo, nw - 1), h2 = std::min(hi, nw - 1);
  NodeId y = (l2 == 0 && h2 + 1 == nw)
                 ? v
                 : M.mk(Op::Extract, {v}, (uint64_t(h2) << 32) | l2);
  mpz_class k2;
  if (lo >= nw) // copies only (sign_extend): the sign bit
    k2 = bit(0) ? 1L : 0L;
  else
    mpz_fdiv_r_2exp(k2.get_mpz_t(), k.get_mpz_t(), h2 - l2 + 1);
  out = M.mk(Op::Eq, {y, M.mkNum(k2, h2 - l2 + 1)});
  return out != n;
}

/// A lower bound of the low bits of \p e that are zero in every value
/// (BvRules.hh, zeroLow), looking \p depth levels down.
unsigned zeroLow(Machine &M, NodeId e, unsigned w, unsigned depth) {
  uint64_t u;
  if (M.numVal64(e, u)) // the numeral case below, in a word
    return u == 0 ? w : std::min<unsigned>(__builtin_ctzll(u), w);
  mpz_class v;
  if (M.numVal(e, v))
    return v == 0 ? w : std::min<unsigned>(mpz_scan1(v.get_mpz_t(), 0), w);
  if (!depth)
    return 0;
  switch (M.opOf(e)) {
  case Op::BMul: {
    unsigned z = 0;
    for (NodeId a : M.argsOf(e)) {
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
    for (NodeId a : M.argsOf(e)) {
      if (!z)
        break;
      z = std::min(z, zeroLow(M, a, w, depth - 1));
    }
    return z;
  }
  case Op::BAnd: {
    unsigned z = 0;
    for (NodeId a : M.argsOf(e))
      z = std::max(z, zeroLow(M, a, w, depth - 1));
    return z;
  }
  case Op::Ite:
    return std::min(zeroLow(M, M.argsOf(e)[1], w, depth - 1),
                    zeroLow(M, M.argsOf(e)[2], w, depth - 1));
  case Op::BShl:
    if (M.numVal(M.argsOf(e)[1], v)) {
      if (v >= mpz_class(static_cast<unsigned long>(w)))
        return w;
      return std::min<unsigned>(
          w, unsigned(v.get_ui()) + zeroLow(M, M.argsOf(e)[0], w, depth - 1));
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

/// \p c += the value of \p x if it is a numeral (Machine::numVal; \p tmp:
/// scratch), else false
bool addNumVal(Machine &M, NodeId x, mpz_class &c, mpz_class &tmp) {
  uint64_t u;
  if (M.numVal64(x, u)) { // no GMP value made
    mpz_add_ui(c.get_mpz_t(), c.get_mpz_t(), u);
    return true;
  }
  if (!M.numVal(x, tmp))
    return false;
  mpz_add(c.get_mpz_t(), c.get_mpz_t(), tmp.get_mpz_t());
  return true;
}

/// The sum of \p terms (sorted by key) and the numeral \p d (last, none if
/// 0), as the add builtin builds it.
NodeId sumOf(Machine &M, llvm::SmallVector<NodeId, 4> terms, const mpz_class &d,
             unsigned w) {
  Arena &A = M.arena();
  sortByRuns(terms, [&](NodeId a, NodeId b) { return keyLess(A, a, b); });
  if (d != 0)
    terms.push_back(M.mkNum(d, w));
  if (terms.empty())
    return M.mkNum(mpz_class(0L), w);
  if (terms.size() == 1)
    return terms[0];
  return M.mk(Op::BAdd, terms);
}

bool eqLinearTail(Machine &M, NodeId n, llvm::SmallVectorImpl<NodeId> &As,
                  const mpz_class &ca, llvm::SmallVectorImpl<NodeId> &Bs,
                  const mpz_class &cb, NodeId &out, const char *&label);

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
      if (!addNumVal(M, t, c, v))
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
  return eqLinearTail(M, n, As, ca, Bs, cb, out, label);
}

bool eqLinearTail(Machine &M, NodeId n, llvm::SmallVectorImpl<NodeId> &As,
                  const mpz_class &ca, llvm::SmallVectorImpl<NodeId> &Bs,
                  const mpz_class &cb, NodeId &out, const char *&label) {
  Arena &A = M.arena();
  const NodeId a = A.arg(n, 0), b = A.arg(n, 1);
  const unsigned w = M.widthOf(a);
  mpz_class v;
  auto less = [&](NodeId x, NodeId y) { return keyLess(A, x, y); };
  sortByRuns(As, less);
  sortByRuns(Bs, less);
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
    out = M.mkBool(d == 0);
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
    if (linearSwap(A, A2, B2, ca, cb, w)) {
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
      out = M.mkBool(false);
      return true;
    }
  }
  if (!A2.empty() && !B2.empty() && d != 0) {
    unsigned z = std::min(zeroLowSum(M, A2, w), zeroLowSum(M, B2, w));
    if (z && modPow2(d, z) != 0) {
      label = "bv.eq.low-zero2";
      out = M.mkBool(false);
      return true;
    }
  }
  if (l == a && r == b)
    return false; // l and r are a and b: nodes built for them are collected
  label = "bv.eq.linear";
  out = M.mk(Op::Eq, {l, r});
  return true;
}

/// cmp.ite-push, its pure bit-vector part (SeaMRules.hh, eq: ITE-EQ, with
/// decidePair limited to the decisions that need no pointer view): `l = r`
/// with an ite on either side is split over the leaf pairs of the two ite
/// trees (an ite on both sides with one condition node pairs its arms), at
/// most kLeaves pairs. A leaf pair is decided by node identity (true), two
/// numerals (their values mod 2^w), true / false, or a fact (P3b): equal by
/// diff(l, r, 0), different by ne(l, r), each proved by the lemma programs
/// (cmp.cancel: the difference is a numeral; ne.diff; cmp.congruence under
/// its option) and cited as a hint of the step. The rule fires only if one
/// pair is decided. The result is the ite tree of the leaf compares,
/// decided leaves true / false; if every pair is decided alike, that
/// constant. Not ported: cmp.same-base and cmp.cancel's reduction of an
/// undecided leaf (SeaM's buildEq), observation markers, decisions that
/// read pointer views. Class bool: a decision tree over the conditions,
/// with the cited facts deciding their compares, decides the step.
constexpr unsigned kItePushLeaves = 4; // SeaMOptions::maxEqLeaves

/// the leaf pairs of l = r split over their ites, as eqPairs; false: more
/// than kItePushLeaves
bool itePairs(const Arena &A, NodeId l, NodeId r,
              llvm::SmallVectorImpl<std::pair<NodeId, NodeId>> &out) {
  if (A.op(l) == Op::Ite && A.op(r) == Op::Ite && A.arg(l, 0) == A.arg(r, 0))
    return itePairs(A, A.arg(l, 1), A.arg(r, 1), out) &&
           itePairs(A, A.arg(l, 2), A.arg(r, 2), out);
  if (A.op(l) == Op::Ite)
    return itePairs(A, A.arg(l, 1), r, out) && itePairs(A, A.arg(l, 2), r, out);
  if (A.op(r) == Op::Ite)
    return itePairs(A, l, A.arg(r, 1), out) && itePairs(A, l, A.arg(r, 2), out);
  out.emplace_back(l, r);
  return out.size() <= kItePushLeaves;
}

/// 1 / 0: the pair is decided equal / different; -1: not decided. A
/// decision by a fact cites it in \p f's hints (once).
int decideLeafPair(Machine &M, Firing &f, NodeId l, NodeId r) {
  Arena &A = M.arena();
  if (l == r)
    return 1;
  mpz_class vl, vr;
  if (M.numVal(l, vl) && M.numVal(r, vr) && M.widthOf(l) == M.widthOf(r))
    return vl == vr;
  const Op ol = A.op(l), orr = A.op(r);
  if ((ol == Op::True || ol == Op::False) &&
      (orr == Op::True || orr == Op::False))
    return ol == orr;
  // SeaM's decidePair, in its order: cmp.cancel (the difference is a
  // numeral), then cmp.congruence (under its option); as lemma programs
  auto cite = [&](FactId id) {
    if (std::find(f.hints.begin(), f.hints.end(), id) == f.hints.end())
      f.hints.push_back(id);
  };
  FactId id(0);
  llvm::SmallVector<mpz_class, 2> ints;
  const NodeId lr[] = {l, r};
  if (M.prove(f, FactKind::Diff, lr, id, ints) && ints[0] == 0) {
    cite(id);
    return 1;
  }
  if (M.prove(f, FactKind::Ne, lr, id, ints)) {
    cite(id);
    return 0;
  }
  return -1;
}

/// the compare tree of l = r over the ites (as buildEq)
NodeId itePushBuild(Machine &M, Firing &f, NodeId l, NodeId r) {
  Arena &A = M.arena();
  auto branches = [&](NodeId c, NodeId lt, NodeId rt, NodeId le, NodeId re) {
    NodeId t = itePushBuild(M, f, lt, rt), e = itePushBuild(M, f, le, re);
    return M.mk(Op::Ite, {c, t, e});
  };
  if (A.op(l) == Op::Ite && A.op(r) == Op::Ite && A.arg(l, 0) == A.arg(r, 0))
    return branches(A.arg(l, 0), A.arg(l, 1), A.arg(r, 1), A.arg(l, 2),
                    A.arg(r, 2));
  if (A.op(l) == Op::Ite)
    return branches(A.arg(l, 0), A.arg(l, 1), r, A.arg(l, 2), r);
  if (A.op(r) == Op::Ite)
    return branches(A.arg(r, 0), l, A.arg(r, 1), l, A.arg(r, 2));
  const int d = decideLeafPair(M, f, l, r);
  if (d >= 0)
    return M.mkBool(d == 1);
  return M.mk(Op::Eq, {l, r});
}

bool itePushBuiltin(Machine &M, NodeId n, NodeId &out, Firing &f,
                    const char *&label) {
  (void)label;
  Arena &A = M.arena();
  if (A.arity(n) != 2)
    return false;
  const NodeId l = A.arg(n, 0), r = A.arg(n, 1);
  if (A.op(l) != Op::Ite && A.op(r) != Op::Ite)
    return false;
  llvm::SmallVector<std::pair<NodeId, NodeId>, kItePushLeaves + 1> pairs;
  if (!itePairs(A, l, r, pairs))
    return false;
  unsigned yes = 0, no = 0;
  for (auto [a, b] : pairs) {
    const int d = decideLeafPair(M, f, a, b);
    yes += d == 1;
    no += d == 0;
  }
  if (yes + no == 0)
    return false;
  if (yes == pairs.size() || no == pairs.size()) {
    out = M.mkBool(yes != 0);
    return true;
  }
  out = itePushBuild(M, f, l, r);
  return true;
}

/// bv.eq.ite-distinct: `t = v` (either order), t an ite tree and v a numeral,
/// is false if every leaf of t is a numeral other than v (mod 2^w). The
/// result is a constant, so shared ites do not matter. One walk of the tree's
/// DAG: an ite is opened once however many arms share it, and the walk stops
/// at the first leaf that is no numeral or is v. At most Budgets::iteNodes
/// ites; over it: nothing to do, counted. Class bool (its push check: every
/// leaf's compare is decided false).
bool eqIteDistinctBuiltin(Machine &M, NodeId n, NodeId &out, Firing &f,
                          const char *&label) {
  (void)f;
  (void)label;
  const Arena &A = M.arena();
  if (A.arity(n) != 2)
    return false;
  NodeId t = A.arg(n, 0), v = A.arg(n, 1);
  if (A.op(t) == Op::Num)
    std::swap(t, v);
  if (A.op(t) != Op::Ite || A.op(v) != Op::Num)
    return false;
  uint64_t v64 = 0;
  const bool small = M.numVal64(v, v64);
  mpz_class vz, xz;
  if (!small)
    M.numVal(v, vz);
  // the leaf x is a numeral other than v (by value: two nodes can be one
  // value until a hashcons round merges them)
  auto differs = [&](NodeId x) {
    if (x == v || A.op(x) != Op::Num)
      return false;
    uint64_t x64;
    if (small && M.numVal64(x, x64))
      return x64 != v64;
    if (small)
      M.numVal(v, vz);
    return M.numVal(x, xz) && xz != vz;
  };
  const unsigned budget = M.budgets().iteNodes;
  llvm::SmallDenseSet<uint32_t, 32> seen;
  llvm::SmallVector<NodeId, 32> todo;
  seen.insert(t.v);
  todo.push_back(t);
  while (!todo.empty()) {
    const NodeId x = todo.pop_back_val();
    for (unsigned i : {2u, 1u}) {
      const NodeId y = A.arg(x, i);
      if (A.op(y) != Op::Ite) {
        if (!differs(y))
          return false;
      } else if (seen.insert(y.v).second) {
        if (seen.size() > budget) {
          M.noteOverBudget();
          return false;
        }
        todo.push_back(y);
      }
    }
  }
  out = M.mkBool(false);
  return true;
}

/// Adds the leaves (no sum, no numeral) of \p e read through nested sums
/// to \p out; false when out then holds more than \p cap (a budget: the
/// rule then does nothing). A sum's leaves come from Machine::sumLeaves
/// (memoized; over the cap alone, they are over it in out too).
using LeafSet = llvm::SmallDenseSet<uint32_t, 32>;
bool sumLeaves(Machine &M, NodeId e, LeafSet &out, size_t cap) {
  const Arena &A = M.arena();
  if (A.op(e) == Op::Num)
    return true;
  if (A.op(e) != Op::BAdd) {
    out.insert(e.v);
    return out.size() <= cap;
  }
  llvm::ArrayRef<uint32_t> leaves;
  if (!M.sumLeaves(e, cap, leaves))
    return false;
  for (uint32_t l : leaves) {
    out.insert(l);
    if (out.size() > cap)
      return false;
  }
  return true;
}

bool eqLinearDeepOpen(Machine &M, NodeId n, llvm::SmallVectorImpl<NodeId> &As,
                      mpz_class &ca, llvm::SmallVectorImpl<NodeId> &Bs,
                      mpz_class &cb, NodeId &out, const char *&label);

/// bv.eq.linear read through nested sums ("virtual flattening",
/// docs/design/Arena.md, "DAG-aware scheduler"): after the one-level
/// cancellation, a sum term of either side is opened (recursively) only if
/// its leaves meet the other side's; the equation is then built directly,
/// one lin step, without materializing a flattened sum. Nothing to do when
/// no term needs opening (the one-level rule's case). Class lin.
bool eqLinearDeepBuiltin(Machine &M, NodeId n, NodeId &out, Firing &f,
                         const char *&label) {
  (void)f;
  // leaves per side (Budgets::eqLeaves); over it: nothing to do, counted
  const size_t leafBudget = M.budgets().eqLeaves;
  Arena &A = M.arena();
  const NodeId a = A.arg(n, 0), b = A.arg(n, 1);
  if (A.op(a) != Op::BAdd && A.op(b) != Op::BAdd)
    return false;
  const unsigned w = M.widthOf(a);
  if (!w)
    return false;
  mpz_class v, ca(0L), cb(0L);
  llvm::SmallVector<NodeId, 8> As, Bs;
  auto top = [&](NodeId e, llvm::SmallVectorImpl<NodeId> &t, mpz_class &c) {
    auto one = [&](NodeId x) {
      if (!addNumVal(M, x, c, v))
        t.push_back(x);
    };
    if (A.op(e) == Op::BAdd)
      for (NodeId x : A.args(e))
        one(x);
    else
      one(e);
  };
  top(a, As, ca);
  top(b, Bs, cb);
  // no term is a sum: nothing to open, the common case. The cancellation
  // (eqLinearDeepOpen) leaves no term on both sides, so the leaf sets (the
  // terms) do not meet, and neither is over the budget (as many leaves as
  // terms at most). Check mode: that path says the same.
  if (As.size() <= leafBudget && Bs.size() <= leafBudget &&
      llvm::none_of(As, [&](NodeId x) { return A.op(x) == Op::BAdd; }) &&
      llvm::none_of(Bs, [&](NodeId x) { return A.op(x) == Op::BAdd; })) {
    if (M.check()) {
      const uint64_t ob = M.overBudget();
      NodeId o;
      const char *lb = label;
      if (eqLinearDeepOpen(M, n, As, ca, Bs, cb, o, lb) || M.overBudget() != ob)
        fatalArena("eq-deep", "bv.eq.linear-deep: a flat equation is not idle",
                   n.v);
    }
    return false;
  }
  return eqLinearDeepOpen(M, n, As, ca, Bs, cb, out, label);
}

/// eqLinearDeepBuiltin after the top-level terms (\p As, \p Bs) and
/// constants are collected
bool eqLinearDeepOpen(Machine &M, NodeId n, llvm::SmallVectorImpl<NodeId> &As,
                      mpz_class &ca, llvm::SmallVectorImpl<NodeId> &Bs,
                      mpz_class &cb, NodeId &out, const char *&label) {
  const size_t leafBudget = M.budgets().eqLeaves;
  Arena &A = M.arena();
  mpz_class v;
  // the one-level cancellation (by node identity)
  llvm::SmallVector<NodeId, 8> A1, B1;
  {
    llvm::SmallDenseMap<uint32_t, int, 16> cnt;
    for (NodeId x : Bs)
      ++cnt[x.v];
    for (NodeId x : As) {
      auto it = cnt.find(x.v);
      if (it != cnt.end() && it->second > 0)
        --it->second;
      else
        A1.push_back(x);
    }
    llvm::SmallDenseMap<uint32_t, int, 16> cntA;
    for (NodeId x : As)
      ++cntA[x.v];
    for (NodeId x : Bs) {
      auto it = cntA.find(x.v);
      if (it != cntA.end() && it->second > 0)
        --it->second;
      else
        B1.push_back(x);
    }
  }
  LeafSet la, lb;
  for (NodeId x : A1)
    if (!sumLeaves(M, x, la, leafBudget)) {
      M.noteOverBudget();
      return false;
    }
  for (NodeId x : B1)
    if (!sumLeaves(M, x, lb, leafBudget)) {
      M.noteOverBudget();
      return false;
    }
  llvm::SmallDenseSet<uint32_t, 16> common;
  for (uint32_t x : la)
    if (lb.count(x))
      common.insert(x);
  if (common.empty())
    return false;
  bool opened = false;
  // a term: kept, or (a sum whose leaves meet the common ones) opened
  // (x is a sum in a term of A1 or B1: its leaves are within the budget)
  auto meets = [&](NodeId x) {
    llvm::ArrayRef<uint32_t> l;
    if (!M.sumLeaves(x, leafBudget, l))
      fatalArena("eq-deep",
                 "bv.eq.linear-deep: a sum of a side is over the leaf budget",
                 x.v);
    return llvm::any_of(l, [&](uint32_t y) { return common.count(y) != 0; });
  };
  auto open = [&](llvm::ArrayRef<NodeId> in, llvm::SmallVectorImpl<NodeId> &t,
                  mpz_class &c) {
    llvm::SmallVector<NodeId, 16> stack(in.rbegin(), in.rend());
    while (!stack.empty()) {
      NodeId x = stack.pop_back_val();
      if (addNumVal(M, x, c, v))
        continue;
      if (A.op(x) == Op::BAdd && meets(x)) {
        opened = true;
        auto xs = A.args(x);
        for (size_t i = xs.size(); i-- > 0;)
          stack.push_back(xs[i]);
      } else {
        t.push_back(x);
      }
    }
  };
  llvm::SmallVector<NodeId, 8> A2, B2;
  open(A1, A2, ca);
  open(B1, B2, cb);
  if (!opened)
    return false;
  if (!eqLinearTail(M, n, A2, ca, B2, cb, out, label))
    return false;
  if (std::strcmp(label, "bv.eq.linear") == 0)
    label = "bv.eq.linear-deep";
  return true;
}

//===--------------------------------------------------------------------===//
// linear sums outside equations
//===--------------------------------------------------------------------===//

/// The machine option that enables lin.sum (sea-terms --rewrite-lin-sums).
constexpr const char *kLinSumOption = "lin.sum";
/// The machine option that enables ite.chain (sea-terms
/// --rewrite-ite-chains).
constexpr const char *kIteChainOption = "ite.chain";

/// a linear operator lin.sum reads through: bvadd, bvsub, bvneg
bool linOp(Op o) { return o == Op::BAdd || o == Op::BSub || o == Op::BNeg; }

/// x * k (a binary bvmul, k a numeral last, as bv.ac.mul leaves it): x, k
bool mulByNum(Machine &M, NodeId e, NodeId &x, mpz_class &k) {
  if (M.opOf(e) != Op::BMul || M.argsOf(e).size() != 2)
    return false;
  if (!M.numVal(M.argsOf(e)[1], k))
    return false;
  x = M.argsOf(e)[0];
  return true;
}

/// The bases (no linear operator, no numeral; x of x * k) of \p e read
/// through bvadd, bvsub and bvneg; false when there are more than \p cap.
bool linLeaves(Machine &M, NodeId e, LeafSet &out, size_t cap) {
  llvm::SmallVector<NodeId, 16> stack{e};
  llvm::SmallDenseSet<uint32_t, 16> seen;
  mpz_class k;
  while (!stack.empty()) {
    NodeId x = stack.pop_back_val();
    if (!seen.insert(x.v).second)
      continue;
    NodeId b;
    if (linOp(M.opOf(x))) {
      for (NodeId y : M.argsOf(x))
        stack.push_back(y);
    } else if (M.opOf(x) == Op::Num) {
      continue;
    } else {
      out.insert(mulByNum(M, x, b, k) ? b.v : x.v);
      if (out.size() > cap)
        return false;
    }
  }
  return true;
}

/// The machine option that enables cmp.slice and cmp.range (sea-terms
/// --rewrite-cmp; docs/design/Arena.md, "Comparisons with numerals").
constexpr const char *kCmpOption = "cmp";

/// a + b (the wrapper's operator+ is not const)
mpz_class zadd(const mpz_class &a, const mpz_class &b) {
  mpz_class r;
  mpz_add(r.get_mpz_t(), a.get_mpz_t(), b.get_mpz_t());
  return r;
}

/// Comparisons with numerals (docs/design/Arena.md, "Comparisons with
/// numerals"): the narrowed forms, built through the Machine (dry-safe).
struct CmpBuild {
  Machine &M;
  NodeId x;   ///< the compared term
  unsigned w; ///< its width
  /// x is bits lo0 + w - 1..lo0 of inner (an extract): the slices of x are
  /// slices of inner, so that the step reads one base term
  NodeId inner = NodeId();
  unsigned lo0 = 0;
  /// bits hi..lo of x (x itself for all of them)
  NodeId ext(unsigned hi, unsigned lo) {
    if (lo == 0 && hi + 1 == w)
      return x;
    if (inner.valid())
      return M.mk(Op::Extract, {inner},
                  (uint64_t(hi + lo0) << 32) | (lo + lo0));
    return M.mk(Op::Extract, {x}, (uint64_t(hi) << 32) | lo);
  }
  NodeId eq(NodeId e, const mpz_class &v, unsigned ew) {
    return M.mk(Op::Eq, {e, M.mkNum(v, ew)});
  }
  NodeId neg(NodeId b) {
    if (M.opOf(b) == Op::True || M.opOf(b) == Op::False)
      return M.mkBool(M.opOf(b) == Op::False);
    if (M.opOf(b) == Op::Not)
      return M.argsOf(b)[0];
    return M.mk(Op::Not, {b});
  }
  /// x[hi:lo] <u c, 0 < c < 2^(hi-lo+1): a zero or all-ones test of a
  /// slice when c is 2^j or the low zeros of c follow ones only, else the
  /// compare
  NodeId narrow(unsigned hi, unsigned lo, const mpz_class &c) {
    const unsigned j = unsigned(mpz_scan1(c.get_mpz_t(), 0));
    mpz_class C;
    mpz_fdiv_q_2exp(C.get_mpz_t(), c.get_mpz_t(), j);
    const unsigned m = hi - lo + 1 - j;
    if (C == 1L)
      return eq(ext(hi, lo + j), mpz_class(0L), m);
    if (C == pow2(m) - mpz_class(1L))
      return neg(eq(ext(hi, lo + j), C, m));
    return M.mk(Op::BUlt, {ext(hi, lo), M.mkNum(c, hi - lo + 1)});
  }
  /// x <u c, 0 < c < 2^w: the low zero bits of c dropped (x[w-1:j] <u c >>
  /// j), then a zero high slice and a narrow compare (z3's bv_le2extract), or
  /// for a bound with high ones the negated all-ones test of the high bits
  /// or a narrow compare; c >> j = 1: the zero test alone
  NodeId lt(const mpz_class &c) {
    const unsigned j = unsigned(mpz_scan1(c.get_mpz_t(), 0));
    mpz_class C;
    mpz_fdiv_q_2exp(C.get_mpz_t(), c.get_mpz_t(), j);
    const unsigned m = w - j;
    const unsigned p = unsigned(mpz_sizeinbase(C.get_mpz_t(), 2));
    if (C == 1L)
      return eq(ext(w - 1, j), mpz_class(0L), m);
    if (p < m) // high zeros: x[w-1:j+p] = 0 and x[j+p-1:j] <u C
      return M.mk(Op::And, {eq(ext(w - 1, j + p), mpz_class(0L), m - p),
                            narrow(j + p - 1, j, C)});
    // high ones: q leading ones, then a zero (C is odd, so not all bits
    // are zero below the ones unless C is all ones)
    unsigned q = 0;
    while (q < m && mpz_tstbit(C.get_mpz_t(), m - 1 - q))
      ++q;
    const mpz_class ones = pow2(q) - mpz_class(1L);
    NodeId notOnes = neg(eq(ext(w - 1, w - q), ones, q));
    if (q == m)
      return notOnes;
    const mpz_class r = C - ones * pow2(m - q);
    return M.mk(Op::Or, {notOnes, narrow(j + m - q - 1, j, r)});
  }
  /// x in [a, zadd(a, len)) mod 2^w, 0 < len < 2^w
  NodeId range(const mpz_class &a, const mpz_class &len) {
    const mpz_class b = modPow2(zadd(a, len), w);
    if (a == 0L)
      return lt(b);
    if (b == 0L)
      return neg(lt(a));
    if (a < b)
      return M.mk(Op::And, {neg(lt(a)), lt(b)});
    return M.mk(Op::Or, {lt(b), neg(lt(a))});
  }
};

/// The root cmp(l, r) with exactly one numeral, as t op c (op as if the
/// numeral were on the right): false otherwise
bool cmpWithNum(Machine &M, NodeId n, NodeId &t, Op &op, mpz_class &c) {
  Arena &A = M.arena();
  if (A.arity(n) != 2)
    return false;
  NodeId l = A.arg(n, 0), r = A.arg(n, 1);
  op = A.op(n);
  const bool ln = A.op(l) == Op::Num, rn = A.op(r) == Op::Num;
  if (ln == rn)
    return false;
  if (ln) {
    std::swap(l, r);
    switch (op) {
    case Op::BUlt:
      op = Op::BUgt;
      break;
    case Op::BUle:
      op = Op::BUge;
      break;
    case Op::BUgt:
      op = Op::BUlt;
      break;
    case Op::BUge:
      op = Op::BUle;
      break;
    case Op::BSlt:
      op = Op::BSgt;
      break;
    case Op::BSle:
      op = Op::BSge;
      break;
    case Op::BSgt:
      op = Op::BSlt;
      break;
    case Op::BSge:
      op = Op::BSle;
      break;
    default:
      return false;
    }
  }
  t = l;
  return M.widthOf(t) != 0 && M.numVal(r, c);
}

/// t op c as the unsigned set [start, start + len) of t + shift (shift:
/// 2^(w-1) for a signed op, which makes it an unsigned one), len in
/// 0..2^w
void cmpInterval(Op op, const mpz_class &c, unsigned w, mpz_class &start,
                 mpz_class &len, mpz_class &shift) {
  const mpz_class mod = pow2(w);
  const bool sgn =
      op == Op::BSlt || op == Op::BSle || op == Op::BSgt || op == Op::BSge;
  shift = sgn ? pow2(w - 1) : mpz_class(0L);
  const mpz_class cc = modPow2(zadd(c, shift), w);
  switch (op) {
  case Op::BUlt:
  case Op::BSlt:
    start = 0L;
    len = cc;
    break;
  case Op::BUle:
  case Op::BSle:
    start = 0L;
    len = zadd(cc, mpz_class(1L));
    break;
  case Op::BUgt:
  case Op::BSgt:
    start = zadd(cc, mpz_class(1L));
    len = mod - cc - mpz_class(1L);
    break;
  default:
    start = cc;
    len = mod - cc;
    break;
  }
}

/// cmp.slice: t op c as zero / all-ones tests of high slices of t and
/// narrow compares (CmpBuild::lt); a signed op tests the sign bit: t <s c
/// is sign or t <u c (c >= 0), sign and t <u c (c < 0), the sign test
/// alone for c = 0. Class cmp, cost-gated, judged by cmpCost (RuleDef::cost).
bool cmpSliceBuiltin(Machine &M, NodeId n, NodeId &out, Firing &f,
                     const char *&label) {
  (void)f;
  (void)label;
  NodeId t;
  Op op;
  mpz_class c;
  if (!cmpWithNum(M, n, t, op, c))
    return false;
  const unsigned w = M.widthOf(t);
  CmpBuild B{M, t, w};
  if (M.opOf(t) == Op::Extract) {
    B.inner = M.argsOf(t)[0];
    B.lo0 = unsigned(M.arena().param(t) & 0xffffffffu);
  }
  const mpz_class mod = pow2(w), half = pow2(w - 1);
  const bool sgn =
      op == Op::BSlt || op == Op::BSle || op == Op::BSgt || op == Op::BSge;
  // strict lower form: t < k (negate: t >= k), with k in 0..2^w
  mpz_class k = c;
  bool negate = false;
  switch (op) {
  case Op::BUle:
  case Op::BSle:
    k = zadd(c, mpz_class(1L));
    break;
  case Op::BUgt:
  case Op::BSgt:
    k = zadd(c, mpz_class(1L));
    negate = true;
    break;
  case Op::BUge:
  case Op::BSge:
    negate = true;
    break;
  default:
    break;
  }
  NodeId r;
  if (!sgn) {
    r = k == 0L ? M.mkBool(false) : k == mod ? M.mkBool(true) : B.lt(k);
  } else {
    // signed: t <s ks, ks the signed value of c (+ 1), in -2^(w-1)..2^(w-1)
    mpz_class ks = c >= half ? mpz_class(c - mod) : c;
    if (k != c)
      ks = zadd(ks, mpz_class(1L));
    if (ks == mpz_class(mpz_class(0L) - half)) {
      r = M.mkBool(false);
    } else if (ks == half) {
      r = M.mkBool(true);
    } else {
      NodeId sign = B.eq(B.ext(w - 1, w - 1), mpz_class(1L), 1);
      if (ks == 0L) {
        if (negate) { // t >=s 0: the sign bit is 0
          out = B.eq(B.ext(w - 1, w - 1), mpz_class(0L), 1);
          return out != n;
        }
        r = sign;
      } else if (ks > 0L) {
        r = M.mk(Op::Or, {sign, B.lt(ks)});
      } else {
        r = M.mk(Op::And, {sign, B.lt(mpz_class(zadd(ks, mod)))});
      }
    }
  }
  out = negate ? B.neg(r) : r;
  return out != n;
}

/// cmp.range: (x + k) op c, the sum private, as x in [a, b) mod 2^w: one
/// bound (a = 0 or b = 0), else both, and for a wrapping range or; each
/// bound narrowed as cmp.slice narrows it. Class cmp, cost-gated. A shared
/// x + k is not rewritten: its other users keep it, and the bound must stay
/// on the term they share (docs/design/Arena.md, "Comparisons with
/// numerals", "Sharing").
bool cmpRangeBuiltin(Machine &M, NodeId n, NodeId &out, Firing &f,
                     const char *&label) {
  (void)f;
  (void)label;
  NodeId t;
  Op op;
  mpz_class c, k;
  if (!cmpWithNum(M, n, t, op, c))
    return false;
  if (M.opOf(t) != Op::BAdd || M.argsOf(t).size() != 2 || M.fanoutOf(t) != 1)
    return false;
  NodeId x = M.argsOf(t)[0], kn = M.argsOf(t)[1];
  if (M.opOf(x) == Op::Num)
    std::swap(x, kn);
  if (M.opOf(x) == Op::Num || !M.numVal(kn, k))
    return false;
  // the class cmp reads x + k as k added to the base x from its bit 0: an
  // extract (its compare reads through it) or another x' + k' (opened once)
  // as x would make the step's atoms read two base terms
  if (M.opOf(x) == Op::Extract ||
      (M.opOf(x) == Op::BAdd && M.argsOf(x).size() == 2 &&
       (M.opOf(M.argsOf(x)[0]) == Op::Num) !=
           (M.opOf(M.argsOf(x)[1]) == Op::Num)))
    return false;
  const unsigned w = M.widthOf(t);
  const mpz_class mod = pow2(w);
  mpz_class start, len, shift;
  cmpInterval(op, c, w, start, len, shift);
  if (len == 0L || len == mod) {
    out = M.mkBool(len != 0L);
    return true;
  }
  // x + k + shift in [start, start + len)
  const mpz_class a = modPow2(start - shift - k, w);
  CmpBuild B{M, x, w};
  out = B.range(a, len);
  return out != n;
}

/// lin.sum (docs/design/Arena.md, "Linear sums"): a bvadd or bvsub as a
/// canonical linear combination mod 2^w. The root's arguments are read
/// through bvadd, bvsub and bvneg; a nested linear node is opened when it
/// dies with the root (fanout 1 under opened nodes that die) or when its
/// bases meet another argument's (a cancellation or a merge is possible);
/// any other node is a term. x * k is the base x with coefficient k (x is
/// not opened: a constant is not distributed over a sum). Coefficients of
/// one base (node identity) are added, zero ones dropped, numerals folded.
/// Emitted: P + c, or P + c - N with N the terms of coefficient above
/// 2^(w-1), negated (coefficient 1: the term, else t * k); -N (bvneg) when
/// P and c are empty. A bvsub is emitted only when the step frees one (the
/// root, or an opened bvsub that dies): the potential counts bvsub nodes
/// first (elim), so a step that makes one is never admitted; otherwise
/// P + c + -N. Cost-gated:
/// opening a shared node keeps it alive, and the gain decides. Budget: the
/// bases of all arguments (Budgets::linLeaves). Class lin.
bool linSumBuiltin(Machine &M, NodeId n, NodeId &out, Firing &f,
                   const char *&label) {
  (void)f;
  (void)label;
  if (!M.option(kLinSumOption))
    return false;
  const size_t budget = M.budgets().linLeaves;
  const Op rop = M.opOf(n);
  const unsigned w = M.widthOf(n);
  if (!w || (rop != Op::BAdd && rop != Op::BSub))
    return false;
  const mpz_class mod = pow2(w);
  // the bases of each argument; a base met by two arguments is common
  llvm::SmallDenseMap<uint32_t, unsigned, 16> seenIn;
  size_t total = 0;
  for (NodeId x : M.argsOf(n)) {
    LeafSet l;
    if (!linLeaves(M, x, l, budget) || (total += l.size()) > budget) {
      M.noteOverBudget();
      return false;
    }
    for (uint32_t b : l)
      ++seenIn[b];
  }
  llvm::SmallDenseSet<uint32_t, 16> common;
  for (auto &[b, k] : seenIn)
    if (k > 1)
      common.insert(b);
  auto meets = [&](NodeId x) {
    if (common.empty())
      return false;
    LeafSet l;
    linLeaves(M, x, l, ~size_t(0));
    for (uint32_t y : l)
      if (common.count(y))
        return true;
    return false;
  };
  // the linear form: coefficient per base (first-met order), constant
  llvm::SmallVector<NodeId, 8> bases;
  llvm::SmallDenseMap<uint32_t, mpz_class, 16> coef;
  mpz_class c(0L), v, k;
  bool freesSub = rop == Op::BSub;
  struct Item {
    NodeId x;
    mpz_class k;     // the multiplier of x
    bool parentDies; // x's user here dies with the root
  };
  llvm::SmallVector<Item, 16> stack;
  {
    auto args = M.argsOf(n);
    for (size_t i = args.size(); i-- > 0;)
      stack.push_back(
          {args[i], rop == Op::BSub && i == 1 ? mpz_class(-1L) : mpz_class(1L),
           true});
  }
  auto addTerm = [&](NodeId b, const mpz_class &m) {
    auto [it, fresh] = coef.try_emplace(b.v, mpz_class(0L));
    if (fresh)
      bases.push_back(b);
    it->second = modPow2(it->second + m, w);
  };
  while (!stack.empty()) {
    Item it = stack.pop_back_val();
    const NodeId x = it.x;
    if (M.numVal(x, v)) {
      c = modPow2(c + it.k * v, w);
      continue;
    }
    const Op o = M.opOf(x);
    NodeId b;
    if (linOp(o)) {
      // x dies with the root at fanout 1 under a user that dies (the root
      // dies: it is replaced)
      const bool dies = it.parentDies && M.fanoutOf(x) == 1;
      if (dies || meets(x)) {
        if (o == Op::BSub && dies)
          freesSub = true;
        auto xs = M.argsOf(x);
        for (size_t i = xs.size(); i-- > 0;) {
          const bool neg = (o == Op::BSub && i == 1) || o == Op::BNeg;
          stack.push_back(
              {xs[i], neg ? mpz_class(mpz_class(0L) - it.k) : it.k, dies});
        }
        continue;
      }
      addTerm(x, it.k);
    } else if (mulByNum(M, x, b, k)) {
      addTerm(b, it.k * k);
    } else {
      addTerm(x, it.k);
    }
  }
  // P (coefficient at most 2^(w-1)) and N (the others, negated)
  const mpz_class half = pow2(w - 1);
  llvm::SmallVector<std::pair<NodeId, mpz_class>, 8> P, N;
  for (NodeId b : bases) {
    const mpz_class &kb = coef[b.v];
    if (kb == 0)
      continue;
    if (kb <= half)
      P.push_back({b, kb});
    else
      N.push_back({b, mod - kb});
  }
  auto term = [&](NodeId b, const mpz_class &m) {
    return m == 1 ? b : M.mk(Op::BMul, {b, M.mkNum(m, w)});
  };
  auto sortTerms = [&](llvm::SmallVectorImpl<NodeId> &ts) {
    sortByRuns(ts, [&](NodeId a, NodeId b2) { return M.orderLessDry(a, b2); });
  };
  // the sum of terms (sorted, numeral last, none if 0); 0 for no term
  auto sum = [&](llvm::SmallVectorImpl<NodeId> &ts, const mpz_class &d) {
    sortTerms(ts);
    if (d != 0)
      ts.push_back(M.mkNum(d, w));
    if (ts.empty())
      return M.mkNum(mpz_class(0L), w);
    return ts.size() == 1 ? ts[0] : M.mk(Op::BAdd, ts);
  };
  // Emitted (docs/design/Arena.md, "Linear sums"): a negative coefficient
  // goes through a subtraction, never as t * (2^w - k): adderCost counts a
  // bvmul as w whatever its constant, but a bit-blaster makes a shift-add
  // tree with one adder per set bit of k, and -k has the high bits set. P - N
  // and P + bvneg(N) tie under adderCost; P - N is one adder with a carry-in
  // in a bit-blaster, so it is taken where the potential allows a bvsub
  // (the step frees one: elim, above).
  llvm::SmallVector<NodeId, 8> ps, ns;
  for (auto &t : P)
    ps.push_back(term(t.first, t.second));
  for (auto &t : N)
    ns.push_back(term(t.first, t.second));
  if (ns.empty())
    out = sum(ps, c);
  else if (ps.empty() && c == 0)
    out = M.mk(Op::BNeg, {sum(ns, mpz_class(0L))});
  else if (freesSub)
    out = M.mk(Op::BSub, {sum(ps, c), sum(ns, mpz_class(0L))});
  else {
    ps.push_back(M.mk(Op::BNeg, {sum(ns, mpz_class(0L))}));
    out = sum(ps, c);
  }
  return out != n;
}

//===--------------------------------------------------------------------===//
// a group rule: common pairs of sums
//===--------------------------------------------------------------------===//

/// add.extract (docs/design/Arena.md, "DAG-aware scheduler"): a pair
/// of terms (x, y) that occurs in two or more sums of arity >= 3, or in one
/// such sum and as a live sum x + y of its own, becomes one sum t = x + y,
/// and each of those sums is rebuilt over t. Gain (k - 1) * w for k sums
/// and a new t; k * w when t exists. Negative for one sum and no t: no
/// per-root choice finds it. Proposes every such pair (budget: sums of at
/// most groupArity arguments); the policy chooses among the overlaps.
void extractPropose(Machine &M, const Budgets &bud,
                    std::vector<GroupCandidate> &out, uint64_t &overBudget) {
  Arena &A = M.arena();
  std::vector<uint8_t> seen(A.size(), 0);
  std::vector<NodeId> stack, sums;
  for (unsigned i = 0; i < A.numRoots(); ++i)
    stack.push_back(A.root(i));
  while (!stack.empty()) {
    NodeId n = stack.back();
    stack.pop_back();
    if (seen[n.v])
      continue;
    seen[n.v] = 1;
    // a dying node is gone for the search (Arena::setDying): not a sum of
    // a group, and its arguments only through other users
    if (A.dying(n))
      continue;
    if (A.op(n) == Op::BAdd)
      sums.push_back(n);
    for (NodeId a : A.args(n))
      stack.push_back(a);
  }
  // a deterministic order, a function of the terms
  std::sort(sums.begin(), sums.end(),
            [&](NodeId a, NodeId b) { return proposalLess(A, a, b); });
  using Pair = std::pair<uint32_t, uint32_t>;
  llvm::DenseMap<Pair, llvm::SmallVector<NodeId, 4>> occ;
  llvm::DenseMap<Pair, NodeId> provider;
  std::vector<Pair> pairs; // first occurrence order
  for (NodeId s : sums) {
    llvm::SmallVector<NodeId, 8> t;
    for (NodeId a : A.args(s))
      if (A.op(a) != Op::Num)
        t.push_back(a);
    std::stable_sort(t.begin(), t.end(),
                     [&](NodeId a, NodeId b) { return proposalLess(A, a, b); });
    t.erase(std::unique(t.begin(), t.end()), t.end());
    if (A.arity(s) == 2 && t.size() == 2) {
      provider.insert({{t[0].v, t[1].v}, s});
      continue;
    }
    if (A.arity(s) < 3 || t.size() < 2)
      continue;
    if (t.size() > bud.groupArity) {
      ++overBudget;
      continue;
    }
    for (size_t i = 0; i < t.size(); ++i)
      for (size_t j = i + 1; j < t.size(); ++j) {
        Pair p{t[i].v, t[j].v};
        auto &v = occ[p];
        if (v.empty())
          pairs.push_back(p);
        v.push_back(s);
      }
  }
  for (const Pair &p : pairs) {
    const auto &v = occ[p];
    const bool hasT = provider.count(p);
    if (v.size() < 2 && !(hasT && v.size() == 1))
      continue;
    GroupCandidate g;
    g.bind = {NodeId(p.first), NodeId(p.second)};
    // a sum that is an argument of another sum of the group stays out (its
    // replace would patch the other's new node)
    llvm::DenseSet<uint32_t> inGroup;
    for (NodeId s : v)
      inGroup.insert(s.v);
    for (NodeId s : v) {
      bool nested = false;
      for (auto [u, slot] : A.users(s)) {
        (void)slot;
        nested |= inGroup.count(u.v) != 0;
      }
      if (nested)
        continue;
      g.roots.push_back(s);
      auto as = A.args(s);
      g.snapshot.emplace_back(as.begin(), as.end());
    }
    if (g.roots.size() < 2 && !(hasT && g.roots.size() == 1))
      continue;
    out.push_back(std::move(g));
  }
}

bool extractBuild(Machine &M, const GroupCandidate &g,
                  llvm::SmallVectorImpl<NodeId> &outs) {
  Arena &A = M.arena();
  const NodeId x = g.bind[0], y = g.bind[1];
  const NodeId t = M.mk(Op::BAdd, {x, y});
  for (NodeId s : g.roots) {
    llvm::SmallVector<NodeId, 8> rest, nums;
    bool dx = false, dy = false;
    for (NodeId a : A.args(s)) {
      if (!dx && a == x)
        dx = true;
      else if (!dy && a == y)
        dy = true;
      else if (A.op(a) == Op::Num)
        nums.push_back(a);
      else
        rest.push_back(a);
    }
    if (!dx || !dy)
      return false;
    // t among the terms by key, numerals last
    auto at =
        std::upper_bound(rest.begin(), rest.end(), t,
                         [&](NodeId a, NodeId b) { return keyLess(A, a, b); });
    rest.insert(at, t);
    rest.append(nums.begin(), nums.end());
    outs.push_back(M.mk(Op::BAdd, rest));
  }
  return true;
}

const GroupFns kExtract = {extractPropose, extractBuild};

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
  void lemma(const char *name, FactKind k, const char *cls, Asm a) {
    RuleDef r;
    r.name = name;
    r.root = Op::NumOps;
    r.lemma = k;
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
    // every builtin of the slice reads a node it made only through the
    // Machine's accessors (opOf, argsOf, numVal, mkBool), so it runs in dry
    // mode as its own estimator (docs/design/Arena.md, "Dry-run
    // estimators"); a builtin that does not must leave this null
    r.estimate = estimateBuiltin;
    r.builtinName = bname;
    r.labels = std::move(labels);
    r.wake1 = wake1;
    r.wakeAny = r.wakeStale = wakeAny;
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
  // the two shapes below make a `not` beside the connective: w = 1, so they
  // cost 2 for the ite's 1 unless the `not` exists (gate: cost-gated)
  const size_t iteNot = T.rs.rules.size();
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
  // sides by the term order: all search-only, the swap holds always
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
  // SeaM's eq runs before BvRules' (doRewrite): cmp.ite-push is tried
  // before bv.eq.refl; appended, so the rule ids above stay
  T.builtin("cmp.ite-push", Op::Eq, B, "eq-ite-push", itePushBuiltin, {}, 0,
            true);
  T.rs.rules.back().before = "bv.eq.refl";

  // ---- lemmas (P3b): the side conditions of cmp.ite-push's leaf decisions,
  // SeaM's decidePair (SeaMRules.hh) as programs over the linear difference
  // (docs/design/Arena.md, "The matching machine"). Appended: the rule
  // ids above stay.
  // cmp.cancel: a - b is a numeral c (no variable part). SeaM's cancelDiff
  // asks for a sum on one side (search-only: soundness rests on lindiff)
  T.lemma("cmp.cancel", FactKind::Diff, "lin",
          Asm()
              .opin2(0, 1, {Op::BAdd})
              .lindiff(0, 1, 0, 1)
              .width(0, 2)
              .ieq(0, 2)
              .conclDiff(0, 1, 1));
  T.rs.rules.back().needsCancel = true;
  // a nonzero difference: a != b
  T.lemma("ne.diff", FactKind::Ne, "lin",
          Asm()
              .factDiff(0, 1, 0)
              .width(0, 1)
              .imod(2, 0, 1)
              .iconst(3, 0)
              .ine(2, 3)
              .conclNe(0, 1));
  T.rs.rules.back().needsCancel = true; // its diff fact is cmp.cancel's
  // cmp.congruence: a - b = c (mod 2^t), c not 0 mod 2^t: a != b. SeaM runs
  // it only with --seam-congruence (off in the plain slice:
  // plainSimplifyOptions), so it is a machine option here
  T.lemma("cmp.congruence", FactKind::Ne, "lin",
          Asm()
              .lindiff(0, 1, 0, 1)
              .imod(2, 1, 0)
              .iconst(3, 0)
              .ine(2, 3)
              .conclNe(0, 1));
  T.rs.rules.back().option = "congruence";

  // ---- schedule facts (Machine.hh, Gate / ArgPre; docs/design/Arena.md,
  // "Rules and schedules"). Untuned; the check mode tests the never-raises
  // label (arena.gate), the rest is not checked:
  // the termination measure of the set is lexicographic, (size, nest, neg,
  // order): size = nodes of the root's tree (folds, identities,
  // absorption, cancellation), nest = nesting of AC / concat operators
  // (flatten), neg = negations above ite / in conditions, order =
  // inversions against the term order (sorting, orientation).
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
       {"ite.true", "ite.false", "ite.same", "ite.bool", "ite.neg-cond",
        "bool.ite-same-cond", "bv.eq.refl", "bv.eq.bool", "bv.eq.ite-const",
        "bool.neg", "bool.impl", "sub.self", "bv.extract.num",
        "bv.extract.full", "bv.extract.extract", "bv.concat.num", "bv.zext.num",
        "bv.sext.num", "bool.ite-and-or"})
    set(n, NR, ANY, "size");
  for (size_t i : {iteNot, iteNot + 1})
    T.rs.rules[i].gate = CG;
  // cut parts of a slice (extract.concat) and a merged extract beside other
  // parts (concat.merge) are new nodes; what they replace may be shared
  set("bv.extract.concat", CG, ANY, "size");
  set("bv.concat.merge", CG, ANY, "size");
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
  // orientation by the term order: it must not fight bv.eq.linear's
  // orientation of a linear equation (its search-only guards say the same)
  set("bv.eq.order", EO, ANY, "order", {"bv.eq.linear"});
  // the compare tree of an ite side: cost-gated (it rebuilds the compare
  // per leaf; a shared ite stays, so the tree can cost more than it frees);
  // size: each compare it makes is over leaves of the input's ite trees;
  // decides by node identity
  set("cmp.ite-push", CG, ANY, "size", {}, 1);

  T.rs.finish();
  return std::move(T.rs);
}

} // namespace

const RuleSet &bvSlice() {
  static const RuleSet rs = makeBvSlice();
  return rs;
}

namespace {
RuleSet makeBvSliceDag() {
  TableBuilder T;
  T.rs = makeBvSlice();
  auto facts = [&](Gate g, ArgPre p, const char *measure, int hashcons) {
    RuleDef &r = T.rs.rules.back();
    r.gate = g;
    r.pre = p;
    r.measure = measure;
    r.needsHashcons = hashcons;
  };
  const uint64_t any = 0;
  // AC normalization opening private arguments only: never raises cost (a
  // private argument dies with its user); after the full flatten of each
  // operator in the table, so the port order is kept where both apply
  T.builtin("add.private", Op::BAdd, "ac(bvadd)", "add-private",
            addPrivateBuiltin, {}, any, true);
  facts(Gate::NeverRaises, ArgPre::KidsNormal, "nest", 0);
  for (Op o : {Op::BMul, Op::BAnd, Op::BOr, Op::BXor}) {
    std::string cls = std::string("ac(") + opInfo(o).name + ")";
    T.builtin("bv.ac.private", o, cls.c_str(), "ac-private", acPrivateBuiltin,
              {}, any, true);
    facts(Gate::NeverRaises, ArgPre::KidsNormal, "nest", o != Op::BMul);
  }
  T.builtin("bool.private", Op::And, "ac(and)", "and-or-private",
            andOrPrivateBuiltin, {}, any, true);
  facts(Gate::NeverRaises, ArgPre::KidsNormal, "nest", 1);
  T.builtin("bool.private", Op::Or, "ac(or)", "and-or-private",
            andOrPrivateBuiltin, {}, any, true);
  facts(Gate::NeverRaises, ArgPre::KidsNormal, "nest", 1);
  // the linear equality read through nested sums: an enabler of cancellation
  // without materialized flattening; cost-gated
  T.builtin(
      "bv.eq.linear-deep", Op::Eq, "lin", "eq-linear-deep", eqLinearDeepBuiltin,
      {"bv.eq.linear-deep", "bv.eq.low-zero", "bv.eq.low-zero2"}, any, true);
  facts(Gate::CostGated, ArgPre::Any, "size", 1);
  // common pairs of sums: a group rule, cost-gated
  {
    RuleDef r;
    r.name = "add.extract";
    r.root = Op::BAdd;
    r.cls = "ac(bvadd)";
    r.group = &kExtract;
    r.builtinName = "add-extract";
    r.gate = Gate::CostGated;
    r.pre = ArgPre::Any;
    r.measure = "size";
    r.needsHashcons = true;
    T.rs.rules.push_back(std::move(r));
  }
  // all users of a shared sum at once, each by its best candidate that
  // drops a use of the sum (docs/design/Arena.md, "MFFC groups"): a group
  // the engine assembles from the rules above; each root's step is logged
  // as its rule's step, so this entry is never cited by a log step
  {
    RuleDef r;
    r.name = "mffc.users";
    r.root = Op::BAdd;
    r.cls = "group";
    r.usersGroup = true;
    r.builtinName = "mffc-users";
    r.gate = Gate::CostGated;
    r.pre = ArgPre::Any;
    r.measure = "size";
    r.needsHashcons = true;
    T.rs.rules.push_back(std::move(r));
  }
  // canonical linear sums outside equations (docs/design/Arena.md, "Linear
  // sums"): off unless the machine option lin.sum is on; cost-gated (opens
  // shared linear nodes whose bases meet another argument's)
  for (Op o : {Op::BAdd, Op::BSub}) {
    T.builtin("lin.sum", o, "lin", "lin-sum", linSumBuiltin, {}, any, true);
    facts(Gate::CostGated, ArgPre::Any, "size", 1);
  }
  // ite chains with a repeated arm (docs/design/Arena.md, "ite chains"):
  // the cases of z3's mk_ite extra rules that bv.ite-merge does not cover.
  // Off unless the machine option ite.chain is on. Cost-gated: the inner
  // ites stay when shared, and the step pays only if one dies (gain w - 2
  // for a private inner ite and a new not and connective, -2 for a shared
  // one: rejected). d != c and inner ites not one node are priorities
  // (search-only): bool.ite-same-cond and ite.same own those cases.
  auto iteChain = [&](Asm a) {
    T.prog("ite.chain", Op::Ite, "bool", std::move(a));
    T.rs.rules.back().option = kIteChainOption;
    facts(Gate::CostGated, ArgPre::Any, "size", 1);
  };
  // ite(c, x, ite(d, y, x)) -> ite(c or not d, x, y)
  iteChain(with(Op::Ite, 3)
               .op(3, Op::Ite)
               .arg(3, 2, 4)
               .same(4, 2)
               .arg(3, 0, 5)
               .nsame(5, 1)
               .arg(3, 1, 6)
               .mk(7, Op::Not, {N(5)})
               .mk(8, Op::Or, {N(1), N(7)})
               .mk(9, Op::Ite, {N(8), N(2), N(6)})
               .result(9));
  // ite(c, ite(d, x, y), x) -> ite(c and not d, y, x)
  iteChain(with(Op::Ite, 3)
               .op(2, Op::Ite)
               .arg(2, 1, 4)
               .same(4, 3)
               .arg(2, 0, 5)
               .nsame(5, 1)
               .arg(2, 2, 6)
               .mk(7, Op::Not, {N(5)})
               .mk(8, Op::And, {N(1), N(7)})
               .mk(9, Op::Ite, {N(8), N(6), N(3)})
               .result(9));
  // ite(c, ite(d, x, y), ite(e, x, y)) -> ite(ite(c, d, e), x, y)
  iteChain(with(Op::Ite, 3)
               .op(2, Op::Ite)
               .op(3, Op::Ite)
               .nsame(2, 3)
               .arg(2, 1, 4)
               .arg(3, 1, 5)
               .same(4, 5)
               .arg(2, 2, 6)
               .arg(3, 2, 7)
               .same(6, 7)
               .arg(2, 0, 8)
               .arg(3, 0, 9)
               .mk(10, Op::Ite, {N(1), N(8), N(9)})
               .mk(11, Op::Ite, {N(10), N(4), N(6)})
               .result(11));
  // ite(c, ite(d, x, y), ite(e, y, x)) -> ite(ite(c, d, not e), x, y)
  iteChain(with(Op::Ite, 3)
               .op(2, Op::Ite)
               .op(3, Op::Ite)
               .arg(2, 1, 4)
               .arg(3, 2, 5)
               .same(4, 5)
               .arg(2, 2, 6)
               .arg(3, 1, 7)
               .same(6, 7)
               .nsame(4, 6)
               .arg(2, 0, 8)
               .arg(3, 0, 9)
               .mk(10, Op::Not, {N(9)})
               .mk(11, Op::Ite, {N(1), N(8), N(10)})
               .mk(12, Op::Ite, {N(11), N(4), N(6)})
               .result(12));
  // comparisons with numerals (docs/design/Arena.md, "Comparisons with
  // numerals"): off unless the machine option cmp is on (sea-terms
  // --rewrite-cmp); cost-gated, judged by cmpCost (RuleDef::cost; every
  // other rule keeps the run's cost). cmp.range first: on a private x + k
  // both propose, the policy takes the larger gain.
  for (Op o : {Op::BUlt, Op::BUle, Op::BUgt, Op::BUge, Op::BSlt, Op::BSle,
               Op::BSgt, Op::BSge}) {
    T.builtin("cmp.range", o, "cmp", "cmp-range", cmpRangeBuiltin, {}, any,
              true);
    T.rs.rules.back().option = kCmpOption;
    T.rs.rules.back().cost = cmpCost;
    facts(Gate::CostGated, ArgPre::Any, "size", 1);
    T.builtin("cmp.slice", o, "cmp", "cmp-slice", cmpSliceBuiltin, {}, any,
              true);
    T.rs.rules.back().option = kCmpOption;
    T.rs.rules.back().cost = cmpCost;
    facts(Gate::CostGated, ArgPre::Any, "size", 1);
  }
  // extracts of extensions (docs/design/Arena.md, "Extracts of
  // extensions"): off unless the machine option extract.ext is on (sea-terms
  // --rewrite-extract-ext); cost-gated under the run's cost, like every
  // other extract rule
  T.builtin("bv.extract.ext", Op::Extract, "slice", "extract-ext",
            extractExtBuiltin, {},
            (uint64_t(1) << unsigned(Op::ZExt)) |
                (uint64_t(1) << unsigned(Op::SExt)),
            false);
  T.rs.rules.back().option = kExtractExtOption;
  facts(Gate::CostGated, ArgPre::Any, "size", 0);
  // equations of extensions with a numeral (docs/design/Arena.md,
  // "Equations of extensions"): off unless the machine option eq.ext is on
  // (sea-terms --rewrite-eq-ext); cost-gated under the run's cost, like
  // every rule of =
  T.builtin("bv.eq.ext", Op::Eq, "slice", "eq-ext", eqExtBuiltin, {},
            (uint64_t(1) << unsigned(Op::ZExt)) |
                (uint64_t(1) << unsigned(Op::SExt)) |
                (uint64_t(1) << unsigned(Op::Extract)) |
                (uint64_t(1) << unsigned(Op::Num)),
            false);
  T.rs.rules.back().wake2 =
      (uint64_t(1) << unsigned(Op::ZExt)) | (uint64_t(1) << unsigned(Op::SExt));
  T.rs.rules.back().option = kEqExtOption;
  facts(Gate::CostGated, ArgPre::Any, "size", 0);
  // an order of two numerals: true / false (class eval). The comparison
  // rules above read one numeral side only, so `#x7 <u #x9` stayed when
  // a substitution made both sides numerals
  for (Op o : {Op::BUlt, Op::BUle, Op::BUgt, Op::BUge, Op::BSlt, Op::BSle,
               Op::BSgt, Op::BSge}) {
    const bool sgn =
        o == Op::BSlt || o == Op::BSle || o == Op::BSgt || o == Op::BSge;
    const bool strict =
        o == Op::BUlt || o == Op::BUgt || o == Op::BSlt || o == Op::BSgt;
    const bool flip =
        o == Op::BUgt || o == Op::BUge || o == Op::BSgt || o == Op::BSge;
    for (bool val : {true, false}) {
      Asm a = with(o, 2).num(1, 0).num(2, 1);
      uint8_t l = 0, r = 1;
      if (sgn) {
        a.width(1, 2).isext(3, 0, 2).isext(4, 1, 2);
        l = 3, r = 4;
      }
      if (flip)
        std::swap(l, r);
      // l op r: strict l < r, else l <= r; false: the negation
      if (val)
        strict ? a.ilt(l, r) : a.ile(l, r);
      else
        strict ? a.ile(r, l) : a.ilt(r, l);
      T.prog("bv.cmp.num", o, "eval", a.mkbool(5, val).result(5));
      // the cost of the operator's other rules (one cost per operator)
      T.rs.rules.back().cost = cmpCost;
      facts(Gate::NeverRaises, ArgPre::Any, "size", 0);
    }
  }
  // numeral folds of bvnot, bvneg and the shifts (class eval; Arena.md,
  // "Numeral folds and double negation"): these operators had no rule, so
  // `bvnot #b1` stayed when a substitution made its argument a numeral
  T.prog("bv.not.num", Op::BNot, "eval",
         with(Op::BNot, 1)
             .num(1, 0)
             .width(0, 1)
             .ineg(2, 0)
             .iconst(3, 1)
             .isub(4, 2, 3)
             .mknum(2, 4, 1)
             .result(2));
  facts(Gate::NeverRaises, ArgPre::Any, "size", 0);
  T.prog("bv.neg.num", Op::BNeg, "eval",
         with(Op::BNeg, 1)
             .num(1, 0)
             .width(0, 1)
             .ineg(2, 0)
             .mknum(2, 2, 1)
             .result(2));
  facts(Gate::NeverRaises, ArgPre::Any, "size", 0);
  // a shift by k < w; by w or more: 0 (bvshl, bvlshr) or the sign (bvashr:
  // a shift by w - 1). One program per case: a program does not branch
  for (Op o : {Op::BShl, Op::BLshr, Op::BAshr})
    for (bool wide : {false, true}) {
      // i0 the value, i1 the amount, i2 the width
      Asm a = with(o, 2).num(1, 0).num(2, 1).width(0, 2);
      if (wide)
        a.ile(2, 1);
      else
        a.ilt(1, 2);
      if (o == Op::BAshr) {
        a.isext(3, 0, 2);
        if (wide)
          a.iconst(4, 1).isub(5, 2, 4).ishr(6, 3, 5);
        else
          a.ishr(6, 3, 1);
      } else if (wide) {
        a.iconst(6, 0);
      } else if (o == Op::BShl) {
        a.ishl(6, 0, 1);
      } else {
        a.ishr(6, 0, 1);
      }
      T.prog("bv.shift.num", o, "eval", a.mknum(3, 6, 2).result(3));
      facts(Gate::NeverRaises, ArgPre::Any, "size", 0);
    }
  // double negation: bvneg(bvneg x) = x and bvnot(bvnot x) = x (class lin:
  // lin reads bvnot x as -x - 1, two's complement)
  T.prog("bv.neg.neg", Op::BNeg, "lin",
         with(Op::BNeg, 1).op(1, Op::BNeg).arg(1, 0, 2).result(2));
  facts(Gate::NeverRaises, ArgPre::Any, "size", 0);
  T.prog("bv.not.not", Op::BNot, "lin",
         with(Op::BNot, 1).op(1, Op::BNot).arg(1, 0, 2).result(2));
  facts(Gate::NeverRaises, ArgPre::Any, "size", 0);
  // an order of a term with itself (class bool; Arena.md, "Orders of a term
  // with itself"): t < t is false, t <= t true, unsigned and signed. The
  // other rules of an order need a numeral side, so `t <u t` stayed when
  // a substitution made its two sides one node
  for (Op o : {Op::BUlt, Op::BUle, Op::BUgt, Op::BUge, Op::BSlt, Op::BSle,
               Op::BSgt, Op::BSge}) {
    const bool strict =
        o == Op::BUlt || o == Op::BUgt || o == Op::BSlt || o == Op::BSgt;
    T.prog("bv.cmp.refl", o, "bool",
           with(o, 2).same(1, 2).mkbool(3, !strict).result(3));
    // the cost of the operator's other rules (one cost per operator)
    T.rs.rules.back().cost = cmpCost;
    facts(Gate::NeverRaises, ArgPre::Any, "size", 1);
  }
  // nested extensions (class slice; Arena.md, "Nested extensions"): an
  // extension of an extension is one extension of the innermost source.
  // sext(zext v) is zext v only if the inner extension adds a bit (the
  // sign bit read is then a zero), hence the width guard
  auto extExt = [&](Op outer, Op inner, Op to) {
    Asm a = with(outer, 1).op(1, inner).arg(1, 0, 2);
    if (outer == Op::SExt && inner == Op::ZExt)
      a.width(1, 1).width(2, 2).ilt(2, 1);
    T.prog("bv.ext.ext", outer, "slice",
           a.width(0, 0).mk(3, to, {N(2)}, {0}).result(3));
    facts(Gate::NeverRaises, ArgPre::Any, "size", 0);
  };
  extExt(Op::SExt, Op::ZExt, Op::ZExt);
  extExt(Op::ZExt, Op::ZExt, Op::ZExt);
  extExt(Op::SExt, Op::SExt, Op::SExt);
  // an ite tree of numerals against a numeral that is none of its leaves
  // (class bool; Arena.md, "Ite trees without the numeral"): false.
  // cmp.ite-push decides trees of at most four leaves only. Tried before it:
  // a step here needs no costing of the other rules of =
  T.builtin("bv.eq.ite-distinct", Op::Eq, "bool", "eq-ite-distinct",
            eqIteDistinctBuiltin, {}, any, true);
  T.rs.rules.back().before = "cmp.ite-push";
  T.rs.rules.back().argOps = uint64_t(1) << unsigned(Op::Ite);
  facts(Gate::NeverRaises, ArgPre::Any, "size", 0);
  // lookahead (docs/design/Arena.md, "Lookahead"): what a step enables,
  // where the port takes the follow-ups that pay for a step rejected alone.
  // A first choice from the runs where the DAG-aware cost is above the
  // port's; untuned.
  auto enable = [&](const char *name, EnableAt at,
                    std::vector<std::string> rules) {
    bool found = false;
    for (RuleDef &r : T.rs.rules)
      if (r.name == name) {
        Enable e;
        e.at = at;
        e.rules = rules;
        r.enables.push_back(std::move(e));
        found = true;
      }
    if (!found)
      fatalArena("rule", std::string("enables for no rule ") + name);
  };
  // a flattened shared sum: the equations over it cancel through its terms
  enable("add.normalize", EnableAt::Users, {"bv.eq.linear"});
  // (bv.ite-merge enabling cmp.ite-push at its users, ite(c, x, ite(d, x,
  // y)) under an equation with x, was tried: it closed no run against the
  // port and made 11 corpus runs costlier; not declared)
  // the compare tree of decided leaves: ite(c, true, e) and the like
  enable("cmp.ite-push", EnableAt::Result,
         {"ite.true", "ite.false", "ite.same", "ite.bool", "bool.ite-and-or"});
  T.rs.finish();
  return std::move(T.rs);
}
} // namespace

const RuleSet &bvSliceDag() {
  static const RuleSet rs = makeBvSliceDag();
  return rs;
}

} // namespace rw
} // namespace arena
} // namespace expr
