// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- ArenaBridge.cpp - Expr import and export of the arena -------------===//
//
// docs/design/Arena.md, "Import and export"; the contract is in
// include/sea/Expr/Arena/ExprBridge.hh.
//
//===----------------------------------------------------------------------===//

#include "sea/Expr/Arena/ExprBridge.hh"
#include "sea/Expr/TypeChecker.hh"
// boost hash templates are only forward-declared by Expr.hh
#include <boost/functional/hash.hpp>

#include "llvm/ADT/SmallVector.h"

#include <sstream>

namespace expr {
namespace arena {

namespace {
Sort sortOfExprSort(const Expr &s) {
  if (!s)
    return Sort::unknown();
  if (isOpX<op::BVSORT>(s))
    return Sort::bv(op::bv::width(s));
  if (isOpX<op::BOOL_TY>(s))
    return Sort::boolean();
  if (isOpX<op::ERROR_TY>(s))
    return Sort::unknown();
  return Sort::other();
}

bool isConstant(const Expr &e) {
  return isOpX<FAPP>(e) && e->arity() == 1 && isOpX<FDECL>(e->first());
}

template <typename T>
Expr nary(ExprFactory &f, llvm::ArrayRef<Expr> k) {
  return f.mkNary(T(), k.begin(), k.end());
}
} // namespace

/// How an Expr node is imported.
struct ExprBridge::Plan {
  enum Kind { Mapped, Number, Leaf, Foreign } kind = Foreign;
  Op op = Op::Opaque;
  uint64_t param = 0;
  Sort sort = Sort::unknown();         ///< fixed by the node (ZExt / SExt)
  llvm::SmallVector<unsigned, 4> kids; ///< Expr children to import, in order
};

ExprBridge::ExprBridge(Arena &arena, ExprFactory &efac)
    : m_arena(arena), m_efac(efac) {}
ExprBridge::~ExprBridge() = default;

void ExprBridge::classify(const Expr &e, Plan &p) const {
  const Operator &o = e->op();
  const size_t n = e->arity();
  auto all = [&] {
    p.kids.clear();
    for (unsigned i = 0; i < n; ++i)
      p.kids.push_back(i);
  };
  auto mapped = [&](Op op) {
    const OpInfo &info = opInfo(op);
    if (n < info.minArity ||
        (info.maxArity != OpInfo::kVariadic && n > info.maxArity)) {
      p.kind = Plan::Foreign; // an unexpected shape stays as it is
      all();
      return;
    }
    p.kind = Plan::Mapped;
    p.op = op;
    all();
  };
  p.kind = Plan::Foreign;
  p.op = Op::Opaque;
  if (o.isMutable() || (n == 0 && o.getFamilyId() != OpFamilyId::BoolOp)) {
    p.kind = Plan::Leaf;
    return;
  }
  switch (o.getFamilyId()) {
  case OpFamilyId::BoolOp:
    switch (llvm::cast<op::BoolOp>(&o)->m_kind) {
    case op::BoolOpKind::TRUE:
      return n == 0 ? mapped(Op::True) : all();
    case op::BoolOpKind::FALSE:
      return n == 0 ? mapped(Op::False) : all();
    case op::BoolOpKind::AND:
      return mapped(Op::And);
    case op::BoolOpKind::OR:
      return mapped(Op::Or);
    case op::BoolOpKind::XOR:
      return mapped(Op::Xor);
    case op::BoolOpKind::NEG:
      return mapped(Op::Not);
    case op::BoolOpKind::IMPL:
      return mapped(Op::Implies);
    case op::BoolOpKind::ITE:
      return mapped(Op::Ite);
    case op::BoolOpKind::IFF:
      return mapped(Op::Iff);
    default:
      return all();
    }
  case OpFamilyId::CompareOp:
    switch (llvm::cast<op::CompareOp>(&o)->m_kind) {
    case op::CompareOpKind::EQ:
      return mapped(Op::Eq);
    case op::CompareOpKind::NEQ:
      return mapped(Op::Neq);
    default:
      return all();
    }
  case OpFamilyId::BindOp:
    if (op::bv::is_bvnum(e)) {
      p.kind = Plan::Number;
      return;
    }
    if (isConstant(e) || isOpX<FDECL>(e)) {
      p.kind = Plan::Leaf;
      return;
    }
    return all();
  case OpFamilyId::BvOp: {
    using K = op::BvOpKind;
    switch (llvm::cast<op::BvOp>(&o)->m_kind) {
    case K::BNOT:
      return mapped(Op::BNot);
    case K::BNEG:
      return mapped(Op::BNeg);
    case K::BADD:
      return mapped(Op::BAdd);
    case K::BSUB:
      return mapped(Op::BSub);
    case K::BMUL:
      return mapped(Op::BMul);
    case K::BAND:
      return mapped(Op::BAnd);
    case K::BOR:
      return mapped(Op::BOr);
    case K::BXOR:
      return mapped(Op::BXor);
    case K::BUDIV:
      return mapped(Op::BUDiv);
    case K::BSDIV:
      return mapped(Op::BSDiv);
    case K::BUREM:
      return mapped(Op::BURem);
    case K::BSREM:
      return mapped(Op::BSRem);
    case K::BSMOD:
      return mapped(Op::BSMod);
    case K::BSHL:
      return mapped(Op::BShl);
    case K::BLSHR:
      return mapped(Op::BLshr);
    case K::BASHR:
      return mapped(Op::BAshr);
    case K::BCONCAT:
      return mapped(Op::Concat);
    case K::BULT:
      return mapped(Op::BUlt);
    case K::BULE:
      return mapped(Op::BUle);
    case K::BUGT:
      return mapped(Op::BUgt);
    case K::BUGE:
      return mapped(Op::BUge);
    case K::BSLT:
      return mapped(Op::BSlt);
    case K::BSLE:
      return mapped(Op::BSle);
    case K::BSGT:
      return mapped(Op::BSgt);
    case K::BSGE:
      return mapped(Op::BSge);
    case K::BEXTRACT:
      if (n == 3 && isOpX<UINT>(e->arg(0)) && isOpX<UINT>(e->arg(1))) {
        unsigned hi = op::bv::high(e), lo = op::bv::low(e);
        if (hi >= lo) {
          p.kind = Plan::Mapped;
          p.op = Op::Extract;
          p.param = (uint64_t(hi) << 32) | lo;
          p.kids = {2};
          return;
        }
      }
      return all();
    case K::BZEXT:
    case K::BSEXT:
      if (n == 2 && isOpX<op::BVSORT>(e->arg(1)) &&
          op::bv::width(e->arg(1)) > 0) {
        p.kind = Plan::Mapped;
        p.op = isOpX<BZEXT>(e) ? Op::ZExt : Op::SExt;
        p.sort = Sort::bv(op::bv::width(e->arg(1)));
        p.kids = {0};
        return;
      }
      return all();
    default:
      return all();
    }
  }
  default:
    return all();
  }
}

void ExprBridge::setOrigin(NodeId n, const Expr &e) {
  if (m_origin.size() <= n.v)
    m_origin.resize(size_t(n.v) + 1);
  Expr &o = m_origin[n.v];
  // import makes a new node per Expr node (mk does not look up)
  if (o)
    fatalArena("import-collision", "two Expr nodes import to one arena node",
               n.v);
  o = e;
}

uint32_t ExprBridge::atomKey(const Expr &e) {
  auto it = m_atomKey.find(e.get());
  if (it != m_atomKey.end())
    return it->second;
  uint32_t k = uint32_t(m_atoms.size());
  m_atoms.push_back(e);
  m_atomKey.try_emplace(e.get(), k);
  return k;
}

uint32_t ExprBridge::opKey(const Expr &e) {
  auto it = m_opKey.find(&e->op());
  if (it != m_opKey.end())
    return it->second;
  uint32_t k = uint32_t(m_opRep.size());
  m_opRep.push_back(e);
  m_opKey.emplace(&e->op(), k);
  return k;
}

NodeId ExprBridge::importLeafAtom(const Expr &e) {
  Sort s = Sort::other();
  if (e->op().isMutable())
    s = Sort::unknown();
  else if (isConstant(e))
    s = sortOfExprSort(op::bind::rangeTy(e->first()));
  ++m_stats.atoms;
  return m_arena.mk(Op::Atom, s, atomKey(e), {});
}

NodeId ExprBridge::importOpaque(const Expr &e, llvm::ArrayRef<NodeId> kids) {
  ++m_stats.opaque;
  return m_arena.mk(Op::Opaque, Sort::unknown(), opKey(e), kids);
}

NodeId ExprBridge::build(const Expr &e, Plan &p) {
  // p.kids now holds arena ids (as uint32) of the imported children
  llvm::SmallVector<NodeId, 4> kids;
  for (unsigned k : p.kids)
    kids.push_back(NodeId(k));
  switch (p.kind) {
  case Plan::Leaf:
    return importLeafAtom(e);
  case Plan::Number:
    return m_arena.mkNum(op::bv::toMpz(e), op::bv::widthBvNum(e));
  case Plan::Foreign:
    return importOpaque(e, kids);
  case Plan::Mapped:
    break;
  }
  if (p.op == Op::True || p.op == Op::False)
    return m_arena.mk(p.op, Sort::boolean(), 0, {}); // fresh: no lookup
  Sort s = p.sort.known() ? p.sort : m_arena.inferSort(p.op, kids, p.param);
  if (!s.known()) {
    // an argument of unknown sort (an Opaque node): ask the type checker
    for (NodeId k : kids)
      resolveSort(k);
    s = m_arena.inferSort(p.op, kids, p.param);
  }
  if (!s.known()) {
    // still unknown: keep the node as it is, every child imported
    ++m_stats.fallback;
    llvm::SmallVector<NodeId, 4> all;
    size_t j = 0;
    for (unsigned i = 0; i < e->arity(); ++i) {
      bool taken = false;
      if (p.op == Op::Extract)
        taken = i == 2;
      else if (p.op == Op::ZExt || p.op == Op::SExt)
        taken = i == 0;
      else
        taken = true;
      all.push_back(taken ? kids[j++] : import(e->arg(i)));
    }
    return importOpaque(e, all);
  }
  return m_arena.mk(p.op, s, p.param, kids);
}

NodeId ExprBridge::memoFind(const ENode *e) {
  auto it = m_memo.find(e);
  if (it == m_memo.end())
    return NodeId();
  // the node the Expr was imported to, followed through replaces and merges
  // (a = b facts and congruence); a chain that ends at a killed node is a
  // miss: the Expr is imported again as a fresh node, equal by congruence
  NodeId n = m_arena.find(it->second);
  if (n.valid())
    it->second = n;
  return n;
}

NodeId ExprBridge::import(const Expr &root) {
  if (m_arena.inSpeculation())
    fatalArena("import-in-speculation", "import while a speculation is open");
  if (NodeId hit = memoFind(root.get()); hit.valid())
    return hit;
  struct Frame {
    Expr e;
    Plan plan;
    unsigned next = 0;
    llvm::SmallVector<unsigned, 4> done; ///< arena ids of imported kids
  };
  llvm::SmallVector<Frame, 32> stack;
  auto push = [&](const Expr &e) {
    stack.emplace_back();
    stack.back().e = e;
    classify(e, stack.back().plan);
  };
  push(root);
  NodeId result;
  while (!stack.empty()) {
    Frame &f = stack.back();
    if (f.next < f.plan.kids.size()) {
      Expr c = f.e->arg(f.plan.kids[f.next++]);
      if (NodeId hit = memoFind(c.get()); hit.valid()) {
        f.done.push_back(hit.v);
        continue;
      }
      push(c); // invalidates f
      continue;
    }
    f.plan.kids = f.done;
    const uint32_t before = m_arena.size();
    NodeId n = build(f.e, f.plan);
    if (m_arena.size() != before)
      ++m_stats.imported;
    setOrigin(n, f.e);
    m_memo[f.e.get()] = n; // new, or in place of a killed node
    stack.pop_back();
    if (stack.empty())
      result = n;
    else
      stack.back().done.push_back(n.v);
  }
  return result;
}

Sort ExprBridge::resolveSort(NodeId n) {
  Sort s = m_arena.sort(n);
  if (s.known())
    return s;
  Expr o = origin(n);
  if (!o)
    return s;
  if (!m_tc)
    m_tc = std::make_unique<TypeChecker>();
  ++m_stats.sortQueries;
  s = sortOfExprSort(m_tc->typeOf(o));
  if (s.known())
    m_arena.setSort(n, s);
  return s;
}

Expr ExprBridge::rebuild(NodeId n, llvm::ArrayRef<Expr> k) {
  ExprFactory &f = m_efac;
  const Arena &A = m_arena;
  switch (A.op(n)) {
  case Op::Atom:
    return m_atoms[A.param(n)];
  case Op::Num:
    return op::bv::bvnum(A.numValue(n), A.sort(n).width(), f);
  case Op::True:
    return f.mkTerm(op::TRUE());
  case Op::False:
    return f.mkTerm(op::FALSE());
  case Op::Opaque:
    return f.mkNary(m_opRep[A.param(n)]->op(), k.begin(), k.end());
  case Op::Not:
    return nary<op::NEG>(f, k);
  case Op::And:
    return nary<op::AND>(f, k);
  case Op::Or:
    return nary<op::OR>(f, k);
  case Op::Xor:
    return nary<op::XOR>(f, k);
  case Op::Implies:
    return nary<op::IMPL>(f, k);
  case Op::Iff:
    return nary<op::IFF>(f, k);
  case Op::Ite:
    return nary<op::ITE>(f, k);
  case Op::Eq:
    return nary<op::EQ>(f, k);
  case Op::Neq:
    return nary<op::NEQ>(f, k);
  case Op::BNot:
    return nary<op::BNOT>(f, k);
  case Op::BNeg:
    return nary<op::BNEG>(f, k);
  case Op::BAdd:
    return nary<op::BADD>(f, k);
  case Op::BSub:
    return nary<op::BSUB>(f, k);
  case Op::BMul:
    return nary<op::BMUL>(f, k);
  case Op::BAnd:
    return nary<op::BAND>(f, k);
  case Op::BOr:
    return nary<op::BOR>(f, k);
  case Op::BXor:
    return nary<op::BXOR>(f, k);
  case Op::BUDiv:
    return nary<op::BUDIV>(f, k);
  case Op::BSDiv:
    return nary<op::BSDIV>(f, k);
  case Op::BURem:
    return nary<op::BUREM>(f, k);
  case Op::BSRem:
    return nary<op::BSREM>(f, k);
  case Op::BSMod:
    return nary<op::BSMOD>(f, k);
  case Op::BShl:
    return nary<op::BSHL>(f, k);
  case Op::BLshr:
    return nary<op::BLSHR>(f, k);
  case Op::BAshr:
    return nary<op::BASHR>(f, k);
  case Op::Concat:
    return nary<op::BCONCAT>(f, k);
  case Op::Extract:
    return op::bv::extract(A.extractHi(n), A.extractLo(n), k[0]);
  case Op::ZExt:
    return op::bv::zext(k[0], A.sort(n).width());
  case Op::SExt:
    return op::bv::sext(k[0], A.sort(n).width());
  case Op::BUlt:
    return nary<op::BULT>(f, k);
  case Op::BUle:
    return nary<op::BULE>(f, k);
  case Op::BUgt:
    return nary<op::BUGT>(f, k);
  case Op::BUge:
    return nary<op::BUGE>(f, k);
  case Op::BSlt:
    return nary<op::BSLT>(f, k);
  case Op::BSle:
    return nary<op::BSLE>(f, k);
  case Op::BSgt:
    return nary<op::BSGT>(f, k);
  case Op::BSge:
    return nary<op::BSGE>(f, k);
  case Op::NumOps:
    break;
  }
  fatalArena("op", "export of an unknown operator", n.v);
}

std::vector<Expr> ExprBridge::exportNodes(llvm::ArrayRef<NodeId> ns) {
  const Arena &A = m_arena;
  std::vector<Expr> memo(A.size());
  llvm::SmallVector<std::pair<uint32_t, uint32_t>, 64> stack;
  llvm::SmallVector<Expr, 8> kids;
  for (NodeId r : ns) {
    if (r.v >= A.size() || !A.alive(r))
      fatalArena("dead-arg", "export of a killed or unknown node", r.v);
    if (memo[r.v])
      continue;
    stack.push_back({r.v, 0});
    while (!stack.empty()) {
      auto &[m, i] = stack.back();
      if (i < A.arity(NodeId(m))) {
        uint32_t c = A.arg(NodeId(m), i++).v;
        if (!memo[c])
          stack.push_back({c, 0}); // invalidates m, i
        continue;
      }
      const NodeId n(m);
      stack.pop_back();
      if (memo[n.v]) // reached twice on the stack
        continue;
      kids.clear();
      for (NodeId a : A.args(n))
        kids.push_back(memo[a.v]);
      const Expr o = origin(n);
      bool reuse = false;
      if (o) {
        switch (A.op(n)) {
        case Op::Atom:
        case Op::Num:
        case Op::True:
        case Op::False:
          reuse = true;
          break;
        case Op::Extract:
          reuse = kids[0].get() == o->arg(2);
          break;
        case Op::ZExt:
        case Op::SExt:
          reuse = kids[0].get() == o->arg(0);
          break;
        default:
          reuse =
              o->arity() == kids.size() &&
              std::equal(kids.begin(), kids.end(), o->args_begin(),
                         [](const Expr &x, ENode *y) { return x.get() == y; });
        }
      }
      if (reuse) {
        ++m_stats.reused;
        memo[n.v] = o;
      } else {
        ++m_stats.rebuilt;
        memo[n.v] = rebuild(n, kids);
      }
    }
  }
  std::vector<Expr> out;
  out.reserve(ns.size());
  for (NodeId r : ns)
    out.push_back(memo[r.v]);
  return out;
}

std::vector<Expr> ExprBridge::exportRoots() {
  llvm::SmallVector<NodeId, 8> roots;
  for (unsigned i = 0; i < m_arena.numRoots(); ++i)
    roots.push_back(m_arena.root(i));
  std::vector<Expr> out = exportNodes(roots);
  m_arena.logQuery();
  return out;
}

void ExprBridge::atomText(uint64_t key, llvm::raw_ostream &os) const {
  const Expr &e = m_atoms[key];
  std::ostringstream s;
  if (isConstant(e))
    s << *e->first()->first(); // the constant's name
  else
    s << *e;
  os << s.str();
}

std::string ExprBridge::opaqueName(uint64_t key) const {
  return m_opRep[key]->op().name();
}

} // namespace arena
} // namespace expr
