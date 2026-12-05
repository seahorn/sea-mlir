// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#pragma once
// Root elimination: a costed, DAG-aware replacement for z3's solve-eqs and
// propagate-values on the arena (docs/design/Arena.md, "Root elimination").
//
// The root is one conjunction and(c_1..c_n). A conjunct c_k that defines a
// term x (x = t, t = x, iff, a literal x or not x) lets every occurrence of
// x in the other conjuncts become t; c_k itself stays. Each such
// substitution is one e step of the checker class `subst` (adv [k]): the
// old root = the new root, which differs from it only where x became t. No
// rule program, no rewriting inside the step: the size rules simplify what
// the substitution exposes, in the phase after it (runArena).
//
// Candidates, the cost and the order are in the design note. In short:
//  - constant definitions (x = numeral / true / false, a literal) fire
//    whenever x occurs in another conjunct (RootElimOptions::constCosted
//    off), since a constant helps a bit-blaster even when the DAG does not
//    shrink;
//  - x = y (atoms) and x = t fire when the estimated gain (adderCost of
//    the nodes the substitution frees minus that of the nodes it makes,
//    nodes that become constants made at no cost) is at least minGain.
//    The estimate is the immediate folds (Estimate::Folds) or a trial: the
//    substitution with the size rules applied to the rebuilt nodes inside
//    the speculation, costed by a trial dereference (Estimate::Trial);
//  - T = t with T and t not constants (termTerms): either side may be the
//    one replaced; the orientation of larger gain is taken.
// x never occurs in t (occurs check), and a definition is never read in
// the other direction once x is eliminated, so no substitution undoes
// another.
#include "sea/Expr/Arena/Arena.hh"
#include "sea/Expr/Arena/Machine.hh"

#include "llvm/ADT/DenseSet.h"

#include <cstdint>

namespace expr {
namespace arena {

/// The switches of root elimination (sea-terms --rewrite-root-elim and the
/// --root-elim-* options). Every number here is untuned.
struct RootElimOptions {
  /// rounds of substitution, each followed by a size phase (runArena); a
  /// round that substitutes nothing ends the loop (the fixpoint). The bound
  /// is a safeguard, not a tuning: an atom substituted by a constant or a
  /// term never occurs outside its definition again (no rule makes an
  /// atom), but a non-atomic term with a constant value (const-term) can
  /// be made again by the size rules, so no measure bounds the rounds. A
  /// run that reaches it is reported (ArenaRun::rootElimCapped). 0: none.
  unsigned rounds = 10000;
  /// the size phase after a round starts from the nodes the round made
  /// and the users of nodes it left private, not from every node of the
  /// cones (runArena; Scheduler::restrictStart)
  bool incremental = true;
  /// incremental: a whole-cone size phase checks the fixpoint when a round
  /// substitutes nothing (off: sea-terms --rewrite-effort=fast)
  bool sweep = true;
  /// x = y and x = t: the least estimated gain (adderCost) to substitute
  int64_t minGain = 1;
  /// constant definitions costed too (against minGain); off: they fire
  /// whenever x occurs in another conjunct
  bool constCosted = false;
  /// x = t: the most nodes in t's cone (0: no bound)
  uint32_t maxDefNodes = 0;
  /// non-atomic x with a constant value (T = numeral, a Boolean conjunct
  /// that is not an atom, its negation); off: atoms only
  bool constTerms = true;
  /// The gain estimate of a costed definition. Folds: the nodes the
  /// rebuild merges and the folds it makes immediately (constant arguments,
  /// absorbing Boolean constants). Trial: the rebuild with the size rules
  /// applied to every new node (the port order of its operator, the first
  /// rule that changes it, up to trialSteps times) inside the speculation,
  /// costed by a trial dereference of the old root; under Trial the
  /// costed kinds (atom, term, term-term) run only in a round in which no
  /// constant definition fired. Folds is the default (Trial: untuned).
  enum class Estimate { Folds, Trial };
  Estimate estimate = Estimate::Folds;
  /// Trial: rule firings per new node (untuned)
  unsigned trialSteps = 16;
  /// T = t, neither side a constant, T not an atom (or t := x of x = t,
  /// x an atom): a candidate in both orientations, the one of larger gain
  /// taken (ties: the base orientation); off by default
  bool termTerms = false;
};

/// Counters of root elimination, summed over the rounds.
struct RootElimStats {
  uint64_t rounds = 0; ///< rounds that substituted
  uint64_t fired = 0;  ///< subst steps
  /// fired by kind: an atom = a constant (const), an atom or its negation
  /// as a conjunct (lit), a non-atomic term with a constant value
  /// (const-term), atom = atom (atom), atom = term (term)
  uint64_t firedConst = 0, firedLit = 0, firedConstTerm = 0, firedAtom = 0,
           firedTerm = 0;
  /// a non-atomic term := a non-constant (termTerms); of them, those whose
  /// conjunct read x = t with x an atom (the reversed orientation won)
  uint64_t firedTermTerm = 0, reversed = 0;
  /// Trial: costed candidates, rule firings inside them, of those the ones
  /// that read a fanout (answered "shared": Machine::setFanoutGuard)
  uint64_t trials = 0, trialSteps = 0, trialFanout = 0;
  /// definitions not used: x in t, the gain below minGain, t over
  /// maxDefNodes, x or an atom of t eliminated before (non-constant only)
  uint64_t skipOccurs = 0, skipGain = 0, skipSize = 0, skipEliminated = 0;
  uint64_t made = 0; ///< nodes the substitutions made (kept)
  int64_t gain = 0;  ///< estimated gain of the fired steps, summed
};

/// One round of root elimination on \p A (one root, an `and`; otherwise
/// nothing). \p eliminated: the ids of the atoms (and, under termTerms,
/// the terms) eliminated by a non-constant definition so far (kept across
/// the rounds of a run).
/// \p M: the size rules' machine (rules, sort resolver, options), needed
/// by Estimate::Trial (null otherwise). Returns the subst steps made. Not
/// in a speculation.
uint64_t rootElimRound(Arena &A, const RootElimOptions &o, RootElimStats &s,
                       llvm::DenseSet<uint32_t> &eliminated,
                       rw::Machine *M = nullptr);

} // namespace arena
} // namespace expr
