// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- FuzzMap.h - the ids of a fuzzed program ------------------*- C++ -*-===//
//
// The program map of the fuzz guidance library (docs/design/
// FuzzGuidance.md, section 3): the ids of one program's CFG blocks, the
// edges between them, its gates (sea.assume, sea.unreachable), its
// comparisons and its input sites, computed from the IR alone, so that an
// executor that reads the same program text gets the same ids. sea-run
// --fuzz and --fuzz-serve take their ids from it.
//
// No API stability promise (docs/guide/extending.md: pin a commit).
//
//===----------------------------------------------------------------------===//

#ifndef SEA_INTERP_FUZZMAP_H
#define SEA_INTERP_FUZZMAP_H

#include "sea/Interp/Fuzz.h"

#include "llvm/ADT/DenseMap.h"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace sea {

/// The ids of one program, computed from its IR alone (FuzzMap::of): the
/// same program text gives the same map in every process. Ids are
/// positions in lists built in a fixed order; nothing is stamped on the
/// program, and existing sea.block_ids attributes are not read. The map
/// holds handles into the program: valid while the program is unchanged.
struct FuzzMap {
  /// A CFG block: a block of the program body or of a sea.loop body
  /// region, nested ones included. Ids: the order of sea::cfgBlocks (that
  /// of sea-stamp-block-ids): a block, then the blocks of the sea.loop
  /// that ends it (recursively), then the next block of its region. That
  /// is the block order of the program after sea-inline-loops, and for a
  /// program without sea.loop the position in the program body.
  struct Block {
    mlir::Block *block = nullptr;
    /// The sea.loop whose body region holds it; null for a body block.
    mlir::Operation *loop = nullptr;
  };

  /// A control transfer between blocks. Id 0 is the entry of the run
  /// (from = -1, to = 0); then, per block in id order, the transfers of
  /// its terminator in successor order, each (from, to) pair once:
  /// sea.br and sea.cond_br to their successors, sea.loop to its head,
  /// sea.loop.next to its loop's head, sea.loop.exit to the exit block it
  /// names.
  struct Edge {
    int64_t from = -1;
    unsigned to = 0;
  };

  /// An op that can block a run: sea.assume or sea.unreachable, in
  /// blockingOpsOf order (the ids of --fuzz-sites, --fuzz-serve and the
  /// coverage file).
  struct Gate {
    mlir::Operation *op = nullptr;
    bool assume = false;
    /// An axiom instance of sea-lower-lemmas (axiomInstanceOf): a false
    /// condition ends the run as RunStatus::LemmaViolated, not
    /// AssumeBlocked.
    bool axiom = false;
    /// isAssumeBeforeAssertFalse.
    bool beforeAssertFalse = false;
    /// The comparison the condition is, through sea.xor with true
    /// (negated: an odd number of them, at most 7); none for other
    /// conditions and for sea.unreachable.
    std::optional<unsigned> cmp;
    bool negated = false;
  };

  /// A sea.icmp or sea.addr.cmp of the program, in the program's walk
  /// order (the ids of FuzzReport::cmps), those of regions that are no CFG
  /// blocks included (sea.box.all / sea.box.set bodies, sea.loop inv and
  /// post regions): listed, never evaluated by a trial.
  struct Cmp {
    mlir::Operation *op = nullptr;
    ICmpPredicate pred = ICmpPredicate::eq;
    /// The operands' width in bits (an address: its width).
    unsigned width = 0;
    /// Assume: the condition of a sea.assume (a gate's cmp); else Branch:
    /// the condition of a sea.cond_br; else Value.
    CmpRole role = CmpRole::Value;
  };

  /// An input site (inputSitesOf order).
  struct Site {
    InputSite site;
    /// The context of an unrolled copy (`ctx [3, 0]` on the op), else
    /// empty.
    std::vector<int64_t> staticCtx;
    /// The site is in a sea.loop body, or in a block of the program body
    /// inside a component of its WTO (a CFG cycle of a reducible program,
    /// programFactsOf): its context is the run's iteration indices
    /// (docs/design/FuzzGuidance.md, "Contexts"), which the executor
    /// tracks. A site with both a static and a dynamic context is an
    /// error of the run (interp.site-context), not of the map.
    bool dynamicCtx = false;
  };

  std::vector<Block> blocks;
  std::vector<Edge> edges;
  std::vector<Gate> gates;
  std::vector<Cmp> cmps;
  std::vector<Site> sites;

  /// The map of `program`. CFG blocks: the program body and sea.loop body
  /// regions; the other regions a program may hold (sea.box.all and
  /// sea.box.set bodies, sea.loop inv and post regions) are single blocks
  /// that end in sea.yield, never entered as blocks, and are skipped.
  /// Postcondition, checked: every listed block ends in a terminator the
  /// map knows (sea.br, sea.cond_br, sea.loop, sea.loop.next,
  /// sea.loop.exit, sea.halt, sea.unreachable), every successor of it is
  /// listed, and every region of an op in a listed block is a listed
  /// sea.loop body or a skipped region. A failure is a bug of the map (an
  /// op it does not know yet), error kind fuzz-map.postcondition in
  /// `error`, not an input error: every program the fuzzer runs today has
  /// a map.
  static mlir::FailureOr<FuzzMap> of(ProgramOp program, std::string &error);

  /// Lookups (none: not in the map).
  std::optional<unsigned> blockId(mlir::Block *block) const;
  std::optional<unsigned> edgeId(int64_t from, unsigned to) const;
  std::optional<unsigned> gateId(mlir::Operation *op) const;
  std::optional<unsigned> cmpId(mlir::Operation *op) const;

private:
  llvm::DenseMap<mlir::Block *, unsigned> blockIndex;
  llvm::DenseMap<std::pair<int64_t, unsigned>, unsigned> edgeIndex;
  llvm::DenseMap<mlir::Operation *, unsigned> gateIndex, cmpIndex;
};

} // namespace sea

#endif // SEA_INTERP_FUZZMAP_H
