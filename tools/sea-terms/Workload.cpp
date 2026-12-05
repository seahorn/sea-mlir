// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

// Workloads of solve-eqs (Workload.h). The query is imported into an
// arena, named there, and exported back to Expr.
#include "Workload.h"

#include "sea/Expr/Arena/Arena.hh"
#include "sea/Expr/Arena/ExprBridge.hh"
#include <boost/functional/hash.hpp>

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Support/raw_ostream.h"

#include <vector>

using namespace expr;
using namespace expr::arena;

namespace sea_terms {

namespace {

/// splitmix64: a seeded, portable generator (the output depends on the
/// seed only)
struct Rng {
  uint64_t s;
  uint64_t next() {
    uint64_t z = (s += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
  }
  unsigned below(unsigned n) { return unsigned(next() % n); }
};

bool isLeaf(const Arena &A, NodeId n) { return A.arity(n) == 0; }

} // namespace

bool makeWorkload(ExprFactory &efac, const Expr &in, const WorkloadOptions &o,
                  Expr &out, WorkloadStats &st, std::string &err) {
  Arena A;
  ExprBridge B(A, efac);
  const NodeId R = B.import(in);
  // the names in use, so that the fresh ones differ
  llvm::StringSet<> used;
  for (uint32_t id = 0; id < A.size(); ++id)
    if (A.op(NodeId(id)) == Op::Atom) {
      std::string s;
      llvm::raw_string_ostream os(s);
      B.atomText(A.param(NodeId(id)), os);
      used.insert(os.str());
    }
  uint64_t counter = 0;
  auto fresh = [&](Sort s) -> NodeId {
    std::string name;
    do
      name = "sew." + std::to_string(counter++);
    while (used.count(name));
    used.insert(name);
    Expr nm = mkTerm<std::string>(name, efac);
    Expr c = s.isBool() ? bind::boolConst(nm) : op::bv::bvConst(nm, s.width());
    return B.import(c);
  };
  llvm::SmallVector<NodeId, 16> conj;
  if (A.op(R) == Op::And)
    conj.assign(A.args(R).begin(), A.args(R).end());
  else
    conj.push_back(R);
  llvm::DenseSet<uint32_t> isConj;
  for (NodeId c : conj)
    isConj.insert(c.v);
  // post order of the internal nodes below the conjuncts
  std::vector<NodeId> post;
  {
    llvm::DenseSet<uint32_t> seen;
    llvm::SmallVector<std::pair<NodeId, bool>, 64> stack;
    for (auto it = conj.rbegin(); it != conj.rend(); ++it)
      stack.push_back({*it, false});
    while (!stack.empty()) {
      auto [n, done] = stack.pop_back_val();
      if (done) {
        post.push_back(n);
        continue;
      }
      if (isLeaf(A, n) || !seen.insert(n.v).second)
        continue;
      stack.push_back({n, true});
      for (unsigned i = A.arity(n); i-- > 0;)
        stack.push_back({A.arg(n, i), false});
    }
  }
  Rng rng{o.seed};
  const bool w3 = o.kind == WorkloadOptions::Kind::W3;
  llvm::DenseMap<uint32_t, NodeId> name, body; // old node -> atom / rebuilt
  llvm::SmallVector<NodeId, 64> defs;
  auto ref = [&](NodeId a) {
    if (auto it = name.find(a.v); it != name.end())
      return it->second;
    if (auto it = body.find(a.v); it != body.end())
      return it->second;
    return a;
  };
  auto sum = [&](Sort s, llvm::ArrayRef<NodeId> ts) {
    return ts.size() == 1 ? ts.front() : A.mk(Op::BAdd, s, 0, ts);
  };
  const Sort boolean = Sort::boolean();
  for (NodeId n : post) {
    llvm::SmallVector<NodeId, 8> args;
    for (NodeId a : A.args(n))
      args.push_back(ref(a));
    const NodeId nb = A.mk(A.op(n), A.sort(n), A.param(n), args);
    body[n.v] = nb;
    const Sort s = A.sort(n);
    // a top-level conjunct stays as itself; nodes outside the Boolean /
    // bit-vector layer keep their structure (not named)
    if (isConj.count(n.v) || !(s.isBool() || s.isBv()))
      continue;
    const NodeId v = fresh(s);
    name[n.v] = v;
    ++st.named;
    const Op eqOp = s.isBool() ? Op::Iff : Op::Eq;
    if (!w3) {
      defs.push_back(A.mk(eqOp, boolean, 0, {v, nb}));
      continue;
    }
    const Op op = A.op(n);
    const bool isSum = s.isBv() && op == Op::BAdd && args.size() >= 2;
    const bool isDiff = s.isBv() && op == Op::BSub && args.size() == 2;
    if (isSum && o.odd && rng.below(100) < o.odd) {
      // 3 * v = 3 * a + 3 * b + ... (3 is odd: an equivalent equation)
      const NodeId three = A.mkNumShared(mpz_class(3L), s.width());
      llvm::SmallVector<NodeId, 8> scaled;
      for (NodeId a : args)
        scaled.push_back(A.mk(Op::BMul, s, 0, {a, three}));
      defs.push_back(A.mk(Op::Eq, boolean, 0,
                          {A.mk(Op::BMul, s, 0, {v, three}), sum(s, scaled)}));
      ++st.odd;
    } else {
      const unsigned forms = (isSum || isDiff) ? 3 : 2;
      switch (rng.below(forms)) {
      case 0:
        defs.push_back(A.mk(eqOp, boolean, 0, {v, nb}));
        break;
      case 1:
        defs.push_back(A.mk(eqOp, boolean, 0, {nb, v}));
        ++st.reversed;
        break;
      default:
        if (isSum) {
          // v - a = b + ...
          llvm::SmallVector<NodeId, 8> rest(args.begin() + 1, args.end());
          defs.push_back(
              A.mk(Op::Eq, boolean, 0,
                   {A.mk(Op::BSub, s, 0, {v, args[0]}), sum(s, rest)}));
        } else {
          // v + b = a
          defs.push_back(A.mk(Op::Eq, boolean, 0,
                              {A.mk(Op::BAdd, s, 0, {v, args[1]}), args[0]}));
        }
        ++st.moved;
        break;
      }
    }
    if (isSum && o.cycles && rng.below(100) < o.cycles) {
      // a named summand u, defined again through v: u = v - (the others)
      for (unsigned j = 0; j < args.size(); ++j) {
        if (A.op(args[j]) != Op::Atom || !name.count(A.arg(n, j).v))
          continue;
        llvm::SmallVector<NodeId, 8> others;
        for (unsigned i = 0; i < args.size(); ++i)
          if (i != j)
            others.push_back(args[i]);
        defs.push_back(
            A.mk(Op::Eq, boolean, 0,
                 {args[j], A.mk(Op::BSub, s, 0, {v, sum(s, others)})}));
        ++st.cyclic;
        break;
      }
    }
  }
  llvm::SmallVector<NodeId, 64> roots;
  for (NodeId c : conj)
    roots.push_back(isLeaf(A, c) ? c : body.lookup(c.v));
  roots.append(defs.begin(), defs.end());
  if (w3)
    for (size_t i = roots.size(); i > 1; --i)
      std::swap(roots[i - 1], roots[rng.below(unsigned(i))]);
  const NodeId top =
      roots.size() == 1 ? roots.front() : A.mk(Op::And, boolean, 0, roots);
  out = B.exportNode(top);
  if (!out) {
    err = "the named query could not be exported";
    return false;
  }
  return true;
}

} // namespace sea_terms
