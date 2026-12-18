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

#include <functional>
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

/// How an Expr node is imported. The children to import are a contiguous
/// range of the Expr node's arguments: all of them, the operand of an
/// extract (argument 2) or an extension (argument 0), or none.
struct ExprBridge::Plan {
  enum Kind : uint8_t { Mapped, Number, Leaf, Foreign } kind = Foreign;
  Op op = Op::Opaque;
  Sort sort = Sort::unknown(); ///< fixed by the node (ZExt / SExt)
  uint32_t kidFirst = 0, kidCount = 0;
  uint64_t param = 0;
};

ExprBridge::ExprBridge(Arena &arena, ExprFactory &efac)
    : m_arena(arena), m_efac(efac) {
  m_arena.setLeafNames(this);
}
ExprBridge::~ExprBridge() { m_arena.setLeafNames(nullptr); }

void ExprBridge::classify(const Expr &e, Plan &p) const {
  const Operator &o = e->op();
  const size_t n = e->arity();
  auto all = [&] {
    p.kidFirst = 0;
    p.kidCount = uint32_t(n);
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
          p.kidFirst = 2;
          p.kidCount = 1;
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
        p.kidFirst = 0;
        p.kidCount = 1;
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
  if (m_origin.size() <= n.v) {
    if (m_origin.capacity() <= n.v)
      m_origin.reserve(std::max<size_t>(size_t(n.v) + 1, 2 * m_origin.size()));
    m_origin.resize(size_t(n.v) + 1);
  }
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

Sort ExprBridge::exprSort(const Expr &s) const {
  if (m_ptrAsBv && s && isOpX<op::PTRSORT>(s))
    return Sort::bv(op::ptr::width(s));
  return sortOfExprSort(s);
}

NodeId ExprBridge::importLeafAtom(const Expr &e) {
  Sort s = Sort::other();
  if (e->op().isMutable())
    s = Sort::unknown();
  else if (isConstant(e))
    s = exprSort(op::bind::rangeTy(e->first()));
  ++m_stats.atoms;
  return m_arena.mk(Op::Atom, s, atomKey(e), {});
}

NodeId ExprBridge::importOpaque(const Expr &e, llvm::ArrayRef<NodeId> kids) {
  ++m_stats.opaque;
  return m_arena.mk(Op::Opaque, Sort::unknown(), opKey(e), kids);
}

NodeId ExprBridge::build(const Expr &e, const Plan &p,
                         llvm::ArrayRef<NodeId> kids) {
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
    // still unknown: keep the node as it is, every child imported (the
    // nested import may move the caller's storage of kids: copy them)
    ++m_stats.fallback;
    llvm::SmallVector<NodeId, 4> taken(kids.begin(), kids.end());
    kids = taken;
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
  const unsigned id = e->getId();
  const size_t page = id >> kMemoPageBits;
  if (page >= m_memo.size() || !m_memo[page])
    return NodeId();
  uint32_t &slot = m_memo[page][id & (kMemoPage - 1)];
  if (slot == NodeId::kNone)
    return NodeId();
  // the node the Expr was imported to, followed through replaces and merges
  // (a = b facts and congruence); a chain that ends at a killed node is a
  // miss: the Expr is imported again as a fresh node, equal by congruence
  NodeId n = m_arena.find(NodeId(slot));
  if (n.valid())
    slot = n.v;
  return n;
}

void ExprBridge::memoSet(const ENode *e, NodeId n) {
  const unsigned id = e->getId();
  const size_t page = id >> kMemoPageBits;
  if (page >= m_memo.size())
    m_memo.resize(page + 1);
  if (!m_memo[page]) {
    m_memo[page].reset(new uint32_t[kMemoPage]);
    std::fill_n(m_memo[page].get(), kMemoPage, NodeId::kNone);
  }
  m_memo[page][id & (kMemoPage - 1)] = n.v;
}

NodeId ExprBridge::import(const Expr &root) {
  if (m_arena.inSpeculation())
    fatalArena("import-in-speculation", "import while a speculation is open");
  if (&root->efac() != &m_efac)
    fatalArena("import-factory", "import of an Expr of another factory");
  if (NodeId hit = memoFind(root.get()); hit.valid())
    return hit;
  // An explicit stack of frames; the arena ids of imported children go to
  // one shared stack (m_kids), a frame's from kidBase up. Frames hold no
  // vector of their own, so pushing one copies a few words.
  struct Frame {
    Expr e;
    Plan plan;
    uint32_t next;    ///< the next child to visit (an Expr argument index)
    uint32_t kidBase; ///< the frame's children start here in m_kids
  };
  llvm::SmallVector<Frame, 32> stack;
  const size_t base = m_kids.size(); // a nested import (fallback) keeps it
  auto push = [&](const Expr &e) {
    Frame &f = stack.emplace_back();
    f.e = e;
    classify(e, f.plan);
    f.next = f.plan.kidFirst;
    f.kidBase = uint32_t(m_kids.size());
  };
  push(root);
  NodeId result;
  while (!stack.empty()) {
    Frame &f = stack.back();
    if (f.next < f.plan.kidFirst + f.plan.kidCount) {
      ENode *c = f.e->arg(f.next++);
      if (NodeId hit = memoFind(c); hit.valid()) {
        m_kids.push_back(hit);
        continue;
      }
      push(Expr(c)); // invalidates f
      continue;
    }
    const uint32_t before = m_arena.size();
    NodeId n = build(f.e, f.plan,
                     llvm::ArrayRef<NodeId>(m_kids.data() + f.kidBase,
                                            m_kids.size() - f.kidBase));
    if (m_arena.size() != before)
      ++m_stats.imported;
    setOrigin(n, f.e);
    memoSet(f.e.get(), n); // new, or in place of a killed node
    m_kids.resize(f.kidBase);
    stack.pop_back();
    if (stack.empty())
      result = n;
    else
      m_kids.push_back(n);
  }
  (void)base;
  assert(m_kids.size() == base && "import leaves the kid stack as it was");
  return result;
}

Sort ExprBridge::peekSort(NodeId n) {
  Sort s = m_arena.sort(n);
  if (s.known())
    return s;
  Expr o = origin(n);
  if (!o)
    return s;
  if (!m_tc)
    m_tc = std::make_unique<TypeChecker>();
  ++m_stats.sortQueries;
  Sort r = exprSort(m_tc->typeOf(o));
  if (r.known() || !m_ptrAsBv)
    return r;
  // under pointer erasure, terms over a shadow key (a PTR_INDEX over a
  // bit-vector base, sea-lower-shadow) have no type for the type checker:
  // their sort by structure (the erasure of such an index is the
  // bit-vector of the base's width)
  std::function<Expr(const Expr &)> ty = [&](const Expr &e) -> Expr {
    Expr t = m_tc->typeOf(e);
    if (t && !isOpX<op::ERROR_TY>(t))
      return t;
    if (op::ptr::isPtrIndex(e))
      return ty(e->arg(0));
    if (isOpX<op::ITE>(e) && e->arity() == 3)
      return ty(e->arg(1));
    if (isOpX<op::STORE>(e) && e->arity() == 3)
      return ty(e->arg(0));
    if (isOpX<op::SELECT>(e) && e->arity() == 2) {
      Expr a = ty(e->arg(0));
      return a && isOpX<op::ARRAY_TY>(a) ? sort::arrayValTy(a) : Expr();
    }
    return Expr();
  };
  Expr t = ty(o);
  if (t && isOpX<op::BVSORT>(t))
    r = Sort::bv(op::bv::width(t));
  return r;
}

Sort ExprBridge::resolveSort(NodeId n) {
  if (m_arena.sort(n).known())
    return m_arena.sort(n);
  Sort s = peekSort(n);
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
  // the memo lives across calls while no edge was patched (Arena::epoch):
  // exporting nodes one by one costs their cones once in all
  if (m_exportEpoch != A.epoch()) {
    for (uint32_t i : m_exportedIds)
      m_exported[i] = Expr();
    m_exportedIds.clear();
    m_exportEpoch = A.epoch();
  }
  if (m_exported.size() < A.size())
    m_exported.resize(std::max<size_t>(A.size(), 2 * m_exported.size()));
  std::vector<Expr> &memo = m_exported;
  llvm::SmallVector<std::pair<uint32_t, uint32_t>, 64> stack;
  llvm::SmallVector<Expr, 8> kids;
  for (NodeId r : ns) {
    if (r.v >= A.size() || !A.alive(r))
      fatalArena("dead-arg", "export of a killed or unknown node", r.v);
    // a tentative node has no Expr: speculation never touches the factory
    // (the cone of a committed node holds no tentative node)
    if (A.tentative(r))
      fatalArena("export-tentative", "export of a tentative node", r.v);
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
      m_exportedIds.push_back(n.v);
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

std::string ExprBridge::leafIdentity(Op op, uint64_t key) const {
  if (op == Op::Opaque)
    return opaqueName(key);
  // a constant: its name and sort (two declarations of one name are two
  // leaves); another leaf: its printed form
  const Expr &e = m_atoms[key];
  std::ostringstream s;
  if (isConstant(e))
    s << *e->first()->first() << " : " << *op::bind::rangeTy(e->first());
  else
    s << *e;
  return s.str();
}

std::string ExprBridge::opaqueName(uint64_t key) const {
  return m_opRep[key]->op().name();
}

} // namespace arena
} // namespace expr
