// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

// The arrays layer of the term format: include/sea/Expr/Arena/
// ArrayTerms.hh.
#include "sea/Expr/Arena/ArrayTerms.hh"

#include "sea/Expr/ExprOpArray.hh"
#include "sea/Expr/ExprOpBv.hh"
#include "sea/Expr/TypeChecker.hh"
// boost hash templates are only forward-declared by Expr.hh
#include <boost/functional/hash.hpp>

#include <unordered_set>

namespace expr {
namespace arena {

TermLayer makeTermLayer(const ArrayTermLayer *arr, bool ptr) {
  TermLayer layer;
  if (arr)
    layer = arr->layer();
  else
    layer.line = [](NodeId, std::string &, std::string &, std::vector<NodeId> &,
                    std::string &) { return true; };
  layer.words.clear();
  if (ptr)
    layer.words.push_back("ptr-erasure");
  if (arr)
    layer.words.push_back("arrays");
  return layer;
}

ArrayTermLayer::ArrayTermLayer(const Arena &A, ExprBridge &B, bool ptrAsBv)
    : m_A(A), m_B(B), m_ptrAsBv(ptrAsBv),
      m_tc(std::make_unique<TypeChecker>()) {
  m_layer.words = {"arrays"};
  m_layer.line = [this](NodeId n, std::string &sort, std::string &op,
                        std::vector<NodeId> &args, std::string &err) {
    return line(n, sort, op, args, err);
  };
}

ArrayTermLayer::~ArrayTermLayer() = default;

std::string ArrayTermLayer::sortWordOfType(const Expr &ty) const {
  if (!ty || !isOpX<op::ARRAY_TY>(ty))
    return std::string();
  auto bvWidth = [&](const Expr &s) -> unsigned {
    if (isOpX<op::BVSORT>(s))
      return op::bv::width(s);
    if (m_ptrAsBv && isOpX<op::PTRSORT>(s))
      return op::ptr::width(s);
    return 0;
  };
  unsigned i = bvWidth(sort::arrayIndexTy(ty)),
           e = bvWidth(sort::arrayValTy(ty));
  if (!i || !e)
    return std::string();
  return "array<bv" + std::to_string(i) + ",bv" + std::to_string(e) + ">";
}

std::string ArrayTermLayer::arraySort(NodeId n) {
  auto it = m_sort.find(n.v);
  if (it != m_sort.end())
    return it->second;
  std::string w;
  const Op op = m_A.op(n);
  if (Expr o = m_B.origin(n)) {
    // a node imported from Expr: its type (a const-array's domain operand
    // is a sort, of type TYPE_TY: not an array)
    w = sortWordOfType(m_tc->typeOf(o));
  }
  if (w.empty() && (op == Op::Opaque || op == Op::Ite)) {
    // a node made in the arena (a step's fresh copy), or one the type
    // checker has no type for (a store at a shadow key, a PTR_INDEX over a
    // bit-vector base, under pointer erasure): by its structure
    llvm::ArrayRef<NodeId> as = m_A.args(n);
    const std::string name =
        op == Op::Opaque ? m_B.opaqueName(m_A.param(n)) : std::string();
    if (op == Op::Ite && as.size() == 3)
      w = arraySort(as[1]);
    else if (name == "store" && as.size() == 3)
      w = arraySort(as[0]);
    else if (name == "const-array" && as.size() == 2) {
      Expr dom = m_B.origin(as[0]);
      Sort v = m_A.sort(as[1]);
      if (!v.known())
        v = m_B.peekSort(as[1]);
      if (dom && isOpX<op::BVSORT>(dom) && v.isBv())
        w = "array<bv" + std::to_string(op::bv::width(dom)) + ",bv" +
            std::to_string(v.width()) + ">";
    }
  }
  m_sort.emplace(n.v, w);
  return w;
}

bool ArrayTermLayer::isLayerOp(NodeId n) {
  if (m_A.op(n) != Op::Opaque)
    return false;
  const std::string name = m_B.opaqueName(m_A.param(n));
  llvm::ArrayRef<NodeId> as = m_A.args(n);
  if (name == "select")
    return as.size() == 2 && !arraySort(as[0]).empty();
  if (name == "store")
    return as.size() == 3 && !arraySort(n).empty();
  if (name == "const-array")
    return as.size() == 2 && !arraySort(n).empty();
  return false;
}

bool ArrayTermLayer::line(NodeId n, std::string &sort, std::string &op,
                          std::vector<NodeId> &args, std::string &err) {
  (void)err;
  sort = arraySort(n);
  if (!isLayerOp(n))
    return true;
  op = m_B.opaqueName(m_A.param(n));
  llvm::ArrayRef<NodeId> as = m_A.args(n);
  if (op == "const-array")
    args.assign(as.begin() + 1, as.end()); // the sort carries the domain
  else
    args.assign(as.begin(), as.end());
  if (op == "select") {
    Sort s = m_A.sort(n);
    if (!s.known())
      s = m_B.peekSort(n);
    sort = s.str();
    if (!s.known()) {
      // the array's cell sort (a read at an index the type checker has no
      // type for): array<bvI,bvE> gives bvE
      const std::string a = arraySort(as[0]);
      const size_t comma = a.rfind(',');
      if (comma != std::string::npos && a.back() == '>')
        sort = a.substr(comma + 1, a.size() - comma - 2);
    }
  }
  return true;
}

bool hasArrayOps(const Expr &e) {
  std::unordered_set<ENode *> seen;
  std::vector<ENode *> stack{e.get()};
  while (!stack.empty()) {
    ENode *n = stack.back();
    stack.pop_back();
    if (!seen.insert(n).second)
      continue;
    if (isOpX<op::SELECT>(n) || isOpX<op::STORE>(n) ||
        isOpX<op::CONST_ARRAY>(n))
      return true;
    for (size_t i = 0; i < n->arity(); ++i)
      stack.push_back(n->arg(i));
  }
  return false;
}

} // namespace arena
} // namespace expr
