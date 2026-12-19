// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- VCGen.h - VC generation for loop-free sea programs -------*- C++ -*-===//
//
// The half of the VC generator that connects symbols (SeaHorn's split; see
// OpSem.h for the other half). SeaHorn-style encoding, ported from SeaHorn's
// VCGen (lib/seahorn/VCGen.cc, dev18 0cb925cd) over a whole program instead of
// a cut-point edge:
//   - a Bool per block: the block executes;
//   - bb => OR(edges into bb); an edge is pred && bb, or a fresh edge
//     variable for a critical edge;
//   - edge => branch condition; edge => (arg = value passed on the edge);
//   - the exit block executes.
//
// Input must be in BMC form (verifyBmcForm). Then the program can fail its
// assertion iff side && !AND(guarantees) is satisfiable.
//
//===----------------------------------------------------------------------===//

#ifndef SEA_VC_VCGEN_H
#define SEA_VC_VCGEN_H

#include "sea/Support/Timer.h"
#include "sea/VC/JoinCases.h"
#include "sea/VC/OpSem.h"

#include "llvm/ADT/DenseMap.h"

#include <functional>
#include <memory>

namespace sea {

/// Checks the form the VC generator needs, emitting an error per violation:
/// loop-free; one sea.halt; exactly one sea.assert, immediately before the
/// sea.halt; no critical edges; sea.cond_br targets distinct. A program
/// with neither a sea.halt nor a sea.assert (every path ends in
/// sea.unreachable) is in the form too: it is statically safe.
mlir::LogicalResult verifyBmcForm(ProgramOp program);

/// True if no sea.halt is reachable from the entry block (none at all, or
/// only in blocks no path reaches): no execution reaches the assertion, so
/// it cannot fail. In BMC form the assert is right before the halt.
bool isStaticallySafe(ProgramOp program);

/// How a join defines its block arguments (SeaHorn's VCGen has both;
/// --horn-vcgen-use-ite is the dominant one).
enum class JoinEncoding {
  /// The argument is the term ite(e1, v1, ite(e2, v2, ... vn)) over the
  /// incoming edges (the last edge is the default): no new constant.
  Ite,
  /// The argument is a fresh constant with e_j -> (arg = v_j) per edge.
  Eq,
};

/// Where genVc is (VCGen::setProgress): the reachable blocks and their ops
/// (terminators excluded) in encoding order.
struct EncodeProgress {
  unsigned blocks = 0, blocksTotal = 0; ///< blocks encoded / to encode
  uint64_t ops = 0, opsTotal = 0;       ///< ops whose encoding started
  /// The op about to be encoded; null after a block is done (blocks counts
  /// it then).
  mlir::Operation *op = nullptr;
};

class VCGen {
public:
  explicit VCGen(SeaOpSem &sem, JoinEncoding join = JoinEncoding::Ite)
      : sem(sem), join(join) {}

  /// Encodes `program` into ctx.side() and ctx.guarantees(). The program
  /// must pass verifyBmcForm. With SeaM on (the SeaOpSem's seam()) the join
  /// encoding must be Ite (error vc.seam-join).
  mlir::LogicalResult genVc(ProgramOp program, OpSemContext &ctx);

  /// Seconds spent so far executing the ops of the blocks (sem.exec), and in
  /// the block guards, edges and block arguments (computePathCondForBb).
  double execSeconds() const { return execTimer.seconds(); }
  double joinSeconds() const { return joinTimer.seconds(); }

  /// The object bases of the encoded program (SeaM; see SeaOpSem).
  const expr::BaseRegistry &baseRegistry() const { return sem.baseRegistry(); }

  /// Reachability encoding (sea-vc --reach, lib/VC/Reach.cpp): the exit
  /// block is not required to execute and a block ending in sea.unreachable
  /// is not forbidden. Every constraint left is an implication from a block
  /// guard to what holds when the block executes (its edges, branch
  /// conditions and assumes), but for the unguarded ADDR(obj) = base
  /// equalities of placed objects under --seam, which are definitional (they
  /// name the layout and hold on every execution), so a model with guard(B)
  /// true is a path from
  /// the entry into B on which every assume of B and of the blocks before
  /// it holds; no block after B constrains it. An op is at the top of its
  /// block after sea-split-at-checks (sea/VC/Reach.h). Set before genVc.
  void setReach(bool on) { reach = on; }

  /// The Bool constant of `bb` (true iff the block executes), after genVc;
  /// null for a block no path from the entry reaches (never encoded).
  expr::Expr guard(mlir::Block *bb) const { return guards.lookup(bb); }

  /// Experimental (sea-vc --vc-join-cases): with the Ite encoding, build
  /// every join of block arguments and pointer companions as a cases term,
  /// counted and expanded at once to the same ite chain (sea/VC/JoinCases.h).
  /// \p reorder: the rearrangements of each cases term before its
  /// expansion (--vc-cases-reorder, --vc-cases-drop-default; they change the
  /// query). Set before genVc.
  void setJoinCases(bool on, JoinCases::Reorder reorder = {}) {
    cases = on ? std::make_unique<JoinCases>(reorder) : nullptr;
  }
  /// Calls \p f before each op is encoded (through OpSemContext::opHook,
  /// installed for the duration of genVc) and after each block (its join and
  /// its ops); f must not change the encoding. Null: none (the default; no
  /// counting). Set before genVc.
  void setProgress(std::function<void(const EncodeProgress &)> f) {
    progress = std::move(f);
  }

  /// The counters of setJoinCases; null when off.
  const JoinCases *joinCases() const { return cases.get(); }

private:
  expr::Expr computePathCondForBb(mlir::Block &bb,
                                  const llvm::DenseSet<mlir::Block *> &reached,
                                  OpSemContext &ctx);

  SeaOpSem &sem;
  JoinEncoding join;
  bool reach = false;
  llvm::DenseMap<mlir::Block *, expr::Expr> guards;
  sea::Timer execTimer{"exec"}, joinTimer{"join"};
  std::unique_ptr<JoinCases> cases;
  std::function<void(const EncodeProgress &)> progress;
};

/// The query: satisfiable iff some execution fails the assertion.
expr::Expr mkQuery(OpSemContext &ctx);

/// Why the safety goal is decided before the solver, if it is (sea-vc's
/// `vc.goal-constant`): "no-assert" when \p ctx has no guarantee (no
/// assertion in a block a path reaches), "folded" when every guarantee is
/// true by identity alone as encoded (`true`, `x = x`, the connectives
/// over them; no solver); null otherwise. Says nothing about whether the
/// answer is a proof: the folds that made an assertion true may use the
/// program's facts.
const char *goalConstantCause(const OpSemContext &ctx);

/// Checks that distinct constants in `e` have distinct names (solvers
/// identify constants by name, so a clash would merge two variables), and
/// distinct uninterpreted functions too. The prefix `fn.` is reserved for
/// the functions (docs/design/UninterpretedFunctions.md, D6): a constant
/// with that prefix is a clash, and sets \p reserved (if given).
mlir::LogicalResult verifyUniqueNames(expr::Expr e, std::string &clash,
                                      bool *reserved = nullptr);

} // namespace sea

#endif // SEA_VC_VCGEN_H
