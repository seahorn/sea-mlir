// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#pragma once
// Import of Expr terms into an arena and export back (docs/design/Arena.md,
// "Import and export"). The only code of the arena that touches Expr; export
// is the only code that makes Expr nodes.
//
// Import maps each ENode once to a new arena node (memoized: Expr sharing is
// arena sharing; no structural lookup, so a hash-consed Expr gives an arena
// on which hashcons() finds nothing to merge):
//   - the Boolean and bit-vector operators of arena::Op: their arena node,
//     with extract bounds and extension widths as parameters (the UINT /
//     BVSORT children of the Expr node are not imported);
//   - a numeral BIND(MPZ, BVSORT): Num, its value as written;
//   - a leaf: an arity-0 node other than true / false, a constant
//     FAPP(FDECL), an FDECL, a node of a mutable operator: Atom, keyed by
//     the node (pointer identity = structural identity under hash-consing);
//   - anything else, and a known operator of an unexpected shape: Opaque,
//     keyed by its Operator (by Operator equality), its children imported.
// The memo answers with what the node an Expr was imported to stands for
// now (Arena::find: followed through replaces and hashcons merges, both
// facts of the log), so an import after replace(a, b) links new parents to
// b, not to a. If that chain ends at a killed node (kill, collect), the Expr
// is imported again as a fresh node, equal to the old one by congruence.
// The bridge names the leaves for the arena's term order (leafIdentity: a
// constant's name and sort), so term keys do not depend on Expr ids or on
// the import order.
//
// Export rebuilds the Expr of a node bottom-up; a node that has an origin
// (it was imported) and whose exported arguments are its origin's arguments
// is its origin. So an untouched arena exports the identical Expr.
//
// Lifetime: the bridge holds Expr references; destroy it before the
// ExprFactory.
#include "sea/Expr/Arena/Arena.hh"
#include "sea/Expr/Arena/ArenaLog.hh"
#include "sea/Expr/Expr.hh"

#include "llvm/ADT/DenseMap.h"

#include <memory>
#include <unordered_map>
#include <vector>

namespace expr {
class TypeChecker;
namespace arena {

struct BridgeStats {
  uint64_t imported = 0;    ///< arena nodes made by import
  uint64_t atoms = 0;       ///< of them Atom
  uint64_t opaque = 0;      ///< of them Opaque
  uint64_t fallback = 0;    ///< known operators imported as Opaque (shape)
  uint64_t sortQueries = 0; ///< type checker queries (resolveSort)
  uint64_t reused = 0;      ///< exported nodes that were their origin
  uint64_t rebuilt = 0;     ///< exported nodes built anew
};

class ExprBridge final : public LogNames {
public:
  ExprBridge(Arena &arena, ExprFactory &efac);
  ~ExprBridge() override;
  ExprBridge(const ExprBridge &) = delete;

  /// The node of \p e (memoized; a hit is followed through replaces and
  /// merges, a killed one is imported again). Not inside a speculation.
  NodeId import(const Expr &e);
  /// Reserves room for an import of about \p nodes Expr nodes with \p edges
  /// arguments in all (a hint; growth is geometric without it).
  void reserve(size_t nodes, size_t edges) {
    m_arena.reserve(nodes, edges);
    m_origin.reserve(m_arena.size() + nodes);
  }
  /// import(e) as a root of the arena: the root's index.
  unsigned importRoot(const Expr &e) { return m_arena.addRoot(import(e)); }

  /// The Expr of each node. The memo lives across calls until an edge is
  /// patched (Arena::epoch), so exporting nodes one at a time costs their
  /// cones once. A tentative node is arena.export-tentative.
  std::vector<Expr> exportNodes(llvm::ArrayRef<NodeId> ns);
  Expr exportNode(NodeId n) { return exportNodes({n}).front(); }
  /// The Expr of every root, in order; logs q (in: the roots at import, out:
  /// the roots now).
  std::vector<Expr> exportRoots();

  /// The sort of \p n, resolving an unknown one through the type checker on
  /// the node's origin (recorded in the arena). Unknown if \p n has no
  /// origin.
  Sort resolveSort(NodeId n);
  /// resolveSort without recording the answer: the arena is not changed
  /// (the term writer's sorts, TermFormat.hh, must not change a rewrite).
  /// A type checker query still counts in BridgeStats::sortQueries.
  Sort peekSort(NodeId n);

  /// The Expr \p n was imported from (null for a node made in the arena).
  Expr origin(NodeId n) const {
    return n.v < m_origin.size() ? m_origin[n.v] : Expr();
  }

  const BridgeStats &stats() const { return m_stats; }

  /// Pointer sorts as their erasure: an atom or foreign node of sort ptr(w)
  /// gets the sort bv(w) instead of other (the rewrite log's ptr-erasure
  /// extension, docs/design/RewriteLog.md "Pointers"). Off by default; set
  /// before the first import.
  void setPtrSortAsBv(bool on) { m_ptrAsBv = on; }

  // LogNames
  void atomText(uint64_t key, llvm::raw_ostream &os) const override;
  std::string opaqueName(uint64_t key) const override;
  std::string leafIdentity(Op op, uint64_t key) const override;

private:
  struct OpHash {
    size_t operator()(const Operator *o) const { return o->hash(); }
  };
  struct OpEq {
    bool operator()(const Operator *a, const Operator *b) const {
      return *a == *b;
    }
  };

  Arena &m_arena;
  ExprFactory &m_efac;
  /// The memo: ENode id -> arena node, in pages of kMemoPage entries
  /// allocated on first use (Expr ids are factory-local and never reused,
  /// so an entry never names another Expr; the pages a query touches are
  /// about its id range, not the factory's).
  static constexpr unsigned kMemoPageBits = 12, kMemoPage = 1u << kMemoPageBits;
  std::vector<std::unique_ptr<uint32_t[]>> m_memo;
  std::vector<NodeId> m_kids; ///< import: arena ids of finished children
  // export memo by node id, the ids set in it, the arena epoch it is of
  std::vector<Expr> m_exported;
  std::vector<uint32_t> m_exportedIds;
  uint64_t m_exportEpoch = ~0ull;
  std::vector<Expr> m_origin; ///< by node id
  std::vector<Expr> m_atoms;  ///< by atom key
  llvm::DenseMap<const ENode *, uint32_t> m_atomKey;
  std::vector<Expr> m_opRep; ///< by operator key: a node of the operator
  std::unordered_map<const Operator *, uint32_t, OpHash, OpEq> m_opKey;
  std::unique_ptr<TypeChecker> m_tc;
  BridgeStats m_stats;
  bool m_ptrAsBv = false;
  Sort exprSort(const Expr &s) const;

  struct Plan;
  void classify(const Expr &e, Plan &p) const;
  NodeId build(const Expr &e, const Plan &p, llvm::ArrayRef<NodeId> kids);
  uint32_t atomKey(const Expr &e);
  uint32_t opKey(const Expr &e);
  NodeId memoFind(const ENode *e);
  void memoSet(const ENode *e, NodeId n);
  NodeId importLeafAtom(const Expr &e);
  NodeId importOpaque(const Expr &e, llvm::ArrayRef<NodeId> kids);
  void setOrigin(NodeId n, const Expr &e);
  Expr rebuild(NodeId n, llvm::ArrayRef<Expr> kids);
};

} // namespace arena
} // namespace expr
