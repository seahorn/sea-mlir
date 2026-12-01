// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- Wto.h - weak topological order of a CFG region -----------*- C++ -*-===//
//
// The weak topological order (WTO) of the CFG of one region (Bourdoncle,
// "Efficient chaotic iteration strategies with widenings", FMPA 1993), the
// loop structure the unroller works from (docs/design/Unroll.md, "The weak
// topological order").
//
// Contract.
//   Input: a non-empty region whose blocks end in terminators (a
//     sea.program body; seaimp ops change nothing: the CFG is the same).
//   Result: a sequence of elements, each a block or a component `(h e1 ...
//     en)` with a head h and a WTO of its other blocks. Every block
//     reachable from the entry occurs once; unreachable blocks are not in
//     it (`contains` is false; queries on them assert). Every cycle passes
//     through the head of a component that contains it, and every edge
//     u -> v with v not after u in the order is a feedback edge: v is the
//     head of a component that contains u.
//   Determinism: the depth-first search starts at the entry block and
//     visits successors in the order of the terminator's successor operands
//     (`sea.cond_br %c, ^t, ^f`: ^t first). The result depends only on the
//     CFG and that order, so on an irreducible CFG the head choice is fixed
//     too.
//   Complexity: O(nesting depth x edges) time (each component's body is
//     searched again), linear space.
//   Depth: the search keeps its own stack; it does not recurse per block,
//     so the depth of the CFG does not reach the C++ stack.
//   Reducibility: the CFG is irreducible iff some edge enters a component
//     at a block other than its head (an edge that enters two components at
//     once is such an edge). `irreducibleEdge` gives the first one, in WTO
//     order of its source and then successor order; its target lies on a
//     cycle through the head of the entered component, and that cycle has
//     two entries, the head and the target (the head is entered from the
//     DFS parent outside the component). On a reducible CFG the heads are the
//     natural-loop headers of mlir::CFGLoopInfo and each component is the loop
//     of its head, loops that share a header being one; `checkAgainstLoopInfo`
//     checks it.
//   Handles: a Wto holds Block pointers of the region; it is valid while the
//     region's CFG is unchanged (docs/agents/rules.md, "IR handles").
//
//===----------------------------------------------------------------------===//

#ifndef SEA_ANALYSIS_WTO_H
#define SEA_ANALYSIS_WTO_H

#include "mlir/IR/Block.h"
#include "mlir/IR/Region.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/SmallVector.h"

#include <optional>
#include <string>
#include <utility>

namespace sea {

/// One element of a WTO: a block, or a component (by its id in the Wto).
class WtoElement {
public:
  static WtoElement block(mlir::Block *b) { return WtoElement(b, kNone); }
  static WtoElement component(unsigned id) { return WtoElement(nullptr, id); }
  bool isComponent() const { return comp != kNone; }
  /// The block of a block element.
  mlir::Block *getBlock() const;
  /// The id of a component element.
  unsigned getComponent() const;

private:
  static constexpr unsigned kNone = ~0u;
  WtoElement(mlir::Block *b, unsigned c) : blk(b), comp(c) {}
  mlir::Block *blk;
  unsigned comp;
};

/// A component `(head body...)`.
struct WtoComponent {
  mlir::Block *head = nullptr;
  /// The WTO of the component's blocks other than the head.
  llvm::SmallVector<WtoElement> body;
  /// The innermost component that contains this one; none at the top.
  std::optional<unsigned> parent;
  /// The number of components that contain this one, itself included (an
  /// outermost component has depth 1).
  unsigned depth = 0;
};

/// What an edge u -> v does to the component nesting.
struct WtoEdge {
  /// Components that contain u and not v, innermost first.
  llvm::SmallVector<unsigned> exits;
  /// Components that contain v and not u, outermost first. On a reducible
  /// CFG at most one, entered at its head.
  llvm::SmallVector<unsigned> entries;
  /// A feedback edge: the component whose head is v and that contains u.
  /// `exits` then lists the components inside it that the edge leaves.
  std::optional<unsigned> feedback;
};

class Wto {
public:
  /// Computes the WTO of `region` (non-empty).
  explicit Wto(mlir::Region &region);

  /// The top-level elements, in order.
  llvm::ArrayRef<WtoElement> elements() const { return top; }
  unsigned numComponents() const { return comps.size(); }
  const WtoComponent &component(unsigned id) const { return comps[id]; }
  mlir::Block *head(unsigned id) const { return comps[id].head; }

  /// The reachable blocks in WTO order (a component's head before its body).
  llvm::ArrayRef<mlir::Block *> order() const { return flat; }
  /// True if `b` is reachable from the entry (so in the WTO).
  bool contains(mlir::Block *b) const { return info.count(b); }
  /// The index of `b` in `order()`.
  unsigned position(mlir::Block *b) const;
  /// The innermost component that contains `b` (a head is in the component
  /// it heads); none for a top-level block.
  std::optional<unsigned> componentOf(mlir::Block *b) const;
  /// The component `b` heads, if any.
  std::optional<unsigned> componentHeadedBy(mlir::Block *b) const;
  bool isHead(mlir::Block *b) const { return componentHeadedBy(b).has_value(); }
  /// The number of components that contain `b` (0 at the top level).
  unsigned depth(mlir::Block *b) const;
  /// True if component `id` contains `b`.
  bool componentContains(unsigned id, mlir::Block *b) const;

  /// True if u -> v is a feedback edge: v heads a component containing u.
  bool isFeedback(mlir::Block *u, mlir::Block *v) const;
  /// The components the edge u -> v exits and enters. Both blocks
  /// reachable; u -> v need not be an edge of the CFG.
  WtoEdge edge(mlir::Block *u, mlir::Block *v) const;

  /// True if the CFG (its reachable part) is irreducible.
  bool isIrreducible() const { return irreducible.has_value(); }
  /// The first edge that enters a component other than at its head
  /// (contract above); none on a reducible CFG.
  std::optional<std::pair<mlir::Block *, mlir::Block *>>
  irreducibleEdge() const {
    return irreducible;
  }

  /// Bourdoncle's notation, e.g. `b0 (b1 b2 (b3 b4)) b5`, each block named
  /// by `name`.
  std::string str(llvm::function_ref<std::string(mlir::Block *)> name) const;

private:
  struct BlockInfo {
    unsigned position = 0;
    std::optional<unsigned> component; // innermost containing component
    bool head = false;                 // heads `component`
  };
  const BlockInfo &infoOf(mlir::Block *b) const;

  llvm::SmallVector<WtoElement> top;
  llvm::SmallVector<WtoComponent> comps;
  llvm::SmallVector<mlir::Block *> flat;
  llvm::DenseMap<mlir::Block *, BlockInfo> info;
  std::optional<std::pair<mlir::Block *, mlir::Block *>> irreducible;
};

/// Checks `wto` of `region` against mlir::CFGLoopInfo: on a reducible CFG
/// the component heads are the loop headers and every reachable block has
/// the loop depth of its WTO depth and, if in a loop, the header of its
/// innermost loop heads its innermost component. Returns an empty string on
/// agreement, else what differs (naming blocks by `name`). Not meaningful on
/// an irreducible CFG (asserts).
std::string
checkAgainstLoopInfo(const Wto &wto, mlir::Region &region,
                     llvm::function_ref<std::string(mlir::Block *)> name);

} // namespace sea

#endif // SEA_ANALYSIS_WTO_H
