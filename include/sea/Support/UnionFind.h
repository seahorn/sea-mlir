// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- UnionFind.h - Disjoint sets without recursion ------------*- C++ -*-===//
//
// Disjoint sets over values of a hashable key type (mlir::Value, pointers).
// find is iterative with path compression, unite links by size: the depth
// stays O(log n) and no call recurses along a chain. The memory classes of
// a program follow its Mem-SSA chains; a recursive find over a 65536-store
// chain overflowed the stack.
//
// The representative of a set is some member; callers use it only as a
// key (which member it is may change with unite).
//
//===----------------------------------------------------------------------===//

#ifndef SEA_SUPPORT_UNIONFIND_H
#define SEA_SUPPORT_UNIONFIND_H

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallVector.h"

namespace sea {

template <typename T>
class UnionFind {
public:
  /// Adds \p x as a set of its own if it is not a member yet.
  void insert(T x) { nodes.try_emplace(x, Node{x, 1}); }

  bool contains(T x) const { return nodes.count(x); }

  /// The representative of \p x's set; \p x itself if it is not a member.
  T find(T x) const {
    auto it = nodes.find(x);
    if (it == nodes.end())
      return x;
    T root = x;
    for (T p = it->second.parent; p != root;
         p = nodes.find(root)->second.parent)
      root = p;
    // path compression: every node on the way points at the root
    for (T y = x; y != root;) {
      Node &n = nodes.find(y)->second;
      T next = n.parent;
      n.parent = root;
      y = next;
    }
    return root;
  }

  /// Joins the sets of \p a and \p b (inserting either if new); returns the
  /// representative of the union.
  T unite(T a, T b) {
    insert(a);
    insert(b);
    T ra = find(a), rb = find(b);
    if (ra == rb)
      return ra;
    Node &na = nodes.find(ra)->second, &nb = nodes.find(rb)->second;
    if (na.size < nb.size) {
      na.parent = rb;
      nb.size += na.size;
      return rb;
    }
    nb.parent = ra;
    na.size += nb.size;
    return ra;
  }

  void clear() { nodes.clear(); }

  /// Every member, in no particular order.
  template <typename F>
  void forEachMember(F f) const {
    for (const auto &kv : nodes)
      f(kv.first);
  }

private:
  struct Node {
    T parent;
    unsigned size;
  };
  mutable llvm::DenseMap<T, Node> nodes;
};

} // namespace sea

#endif // SEA_SUPPORT_UNIONFIND_H
