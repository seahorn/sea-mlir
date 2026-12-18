// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#pragma once
// The arrays layer of the term format (docs/design/ArenaFormat.md, "Versions
// and layers"; docs/design/RewriteLog.md, "Arrays"): the sort
// array<bvI,bvE> and the operators select, store and const-array with the
// SMT-LIB array theory, written in place of the foreign `app`s the arena
// keeps them as. The header names the layer: `sea-terms 2 bv arrays`.
//
// A node is in the layer when its Expr sort is an array of bit-vectors to
// bit-vectors (ptr(w) as bv(w) when the bridge erases pointer sorts), or it
// is a select of such an array. Other arrays stay foreign apps of sort
// other (sound: uninterpreted). const-array drops its domain argument (the
// sort atom `bv(N)`): its sort carries the index width.
//
// The layer reads sorts through the bridge (origins and the type checker);
// it never changes the arena.
#include "sea/Expr/Arena/Arena.hh"
#include "sea/Expr/Arena/ExprBridge.hh"
#include "sea/Expr/Arena/TermFormat.hh"

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace expr {
class TypeChecker;
namespace arena {

class ArrayTermLayer;

/// The layer of a term file for writeTerms: the words `ptr-erasure` (if
/// \p ptr) and `arrays` (if \p arr), the arrays layer's lines (none
/// without \p arr: every node is written as the core does).
TermLayer makeTermLayer(const ArrayTermLayer *arr, bool ptr);

class ArrayTermLayer {
public:
  ArrayTermLayer(const Arena &A, ExprBridge &B, bool ptrAsBv);
  ~ArrayTermLayer();

  /// The layer for writeTerms (words {"arrays"}).
  const TermLayer &layer() const { return m_layer; }
  /// The overrides of node \p n (TermLayer::line).
  bool line(NodeId n, std::string &sort, std::string &op,
            std::vector<NodeId> &args, std::string &err);
  /// The sort word of \p n if it is an array of the layer, else empty.
  std::string arraySort(NodeId n);
  /// \p n is one of the three operators written by the layer.
  bool isLayerOp(NodeId n);

private:
  std::string sortWordOfType(const Expr &ty) const;
  const Arena &m_A;
  ExprBridge &m_B;
  bool m_ptrAsBv;
  std::unique_ptr<TypeChecker> m_tc;
  std::unordered_map<uint32_t, std::string> m_sort;
  TermLayer m_layer;
};

/// Does \p e contain a select, store or const-array (any array operator)?
bool hasArrayOps(const Expr &e);

} // namespace arena
} // namespace expr
