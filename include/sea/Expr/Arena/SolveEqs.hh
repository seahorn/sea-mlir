// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#pragma once
// Solving equations: one engine for solve-eqs and QEL-style projection
// (docs/design/SolveEqs.md). A reusable component, not only for solving:
// eliminating intermediates for any producer, projecting symbols, VC
// simplification.
//
// The root is one conjunction and(c_1..c_n). A conjunct that is an
// equation offers candidate orientations x = t (x a symbol, or a term for
// the constant and term-term tiers). The engine selects a set of them (one
// per symbol and per equation, acyclic, honouring the client's tags) and
// commits it as certified arena steps of the existing checker classes:
//  - a solved form (tier T3) first replaces its equation l = r by x = t,
//    one e step of class lin (u * (l - r) = x - t as linear forms; units
//    +-1 only, which the class accepts as "up to sign");
//  - each selected x := t is one e step of class subst (adv [k]), in
//    the order of the mention graph (a term after the terms it mentions);
//    the defining conjunct stays, so the output is equivalent to the input.
//
// Three axes:
//  - Theory: which equations it owns (by sort), their candidates (tiers,
//    pivot, unit, exactness; side conditions and fresh symbols reserved),
//    the solved term (planned in a speculation, built when selected) and
//    the checker class of an orientation step.
//  - Client: per-symbol tags (must / may / keep), the cost oracle of a
//    planned substitution (it sees the planned conjuncts and the occurrence
//    positions, operator and argument slot of every user, of each symbol
//    the plan eliminates), and whether that cost is node-additive.
//  - Engine: theory-free. A batch congruence closure over the root
//    equalities in side arrays by node id (the census of classes, only with
//    Options::census; search only), the occurs check, SCC acyclicity with a
//    fewest-uses feedback set, selection (T0 and T1 always under a
//    node-additive client, then T2 and T3 by trial gain), the planned batch
//    substitution, the commit. It never reads a width or a coefficient: units
//    and pivots are the theory's.
#include "sea/Expr/Arena/Arena.hh"
#include "sea/Expr/Arena/Machine.hh"

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/SmallVector.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace expr {
namespace arena {
namespace solve {

/// Candidate tiers (SolveEqs.md, "Orientation nodes").
///  T0: x = c, c = x, a Boolean literal, T = c (constants);
///  T1: an original x = t or x = y (x an atom), in its written orientation
///      (x = y also y := x, not written);
///  T2: T = t, neither side an atom or a constant (both orientations);
///  T3: a solved form with a unit coefficient (BV v1: +-1);
///  T4: other coefficients: counted, never a candidate.
enum class Tier : uint8_t { T0 = 0, T1, T2, T3, T4 };
const char *tierName(Tier t);

/// Per-symbol tags of the client: Must (eliminate: hard), May (soft: the
/// cost decides), Keep (never eliminated).
enum class Tag : uint8_t { May, Must, Keep };

/// Where the solved term x sits in its conjunct after the orientation step
/// (the pair the subst class reads): the conjunct itself (x := true), the
/// argument of a `not` (x := false), the left or the right side of = / iff.
enum class VarAt : uint8_t { Self, NotArg, Lhs, Rhs };

/// A candidate orientation. Virtual: a solved form's term is not built
/// until it is costed (in a speculation) or selected.
struct Candidate {
  NodeId eq;         ///< the conjunct
  uint32_t slot = 0; ///< its position in the root
  NodeId var;        ///< the term solved for (an atom; T0 / T2: any term)
  /// the occurrence of var the theory solves for: the user node and the
  /// argument slot (var itself and 0 for T0 / T1 / T2)
  NodeId pivot;
  uint32_t pivotSlot = 0;
  /// u with u * (l - r) = var - t (opaque to the engine; BV v1: +1 / -1)
  int64_t unit = 1;
  Tier tier = Tier::T1;
  bool exact = true;   ///< var = t is equivalent to eq without side conditions
  bool written = true; ///< the orientation the input writes (tie-break)
  bool constant = false; ///< t is a constant (T0)
  VarAt at = VarAt::Lhs; ///< var's place in the (oriented) conjunct
  /// T0 to T2: the existing term (invalid: the Boolean constant boolConst,
  /// made when needed so that a candidate that does not fire makes no
  /// node); T3: invalid, the theory builds it
  NodeId term;
  int8_t boolConst = -1;
  /// reserved (SolveEqs.md, "Interface"): conjuncts that must be added
  /// (BV even coefficients, Int divisibility) and symbols the solved form
  /// introduces; the engine refuses a candidate with either (counted)
  llvm::SmallVector<NodeId, 0> sides, fresh;
  uint32_t theory = 0; ///< the index of the theory that made it (engine)
};

/// Theory counters (search only): reserved coefficients met.
struct TheoryCensus {
  uint64_t t4Odd = 0;  ///< odd units other than +-1 (reserved)
  uint64_t t4Even = 0; ///< even coefficients (reserved)
};

/// The theory axis. A theory owns the equations of the sorts it owns.
class Theory {
public:
  virtual ~Theory();
  virtual const char *name() const = 0;
  /// whether equations of sort \p s are this theory's (the sort of the
  /// sides of = / iff; Boolean for any other conjunct)
  virtual bool owns(Sort s) const = 0;
  /// The candidates of the conjunct \p eq at root slot \p slot, tiers up
  /// to \p maxTier, cheap tiers first. Reserved coefficients go to \p c.
  virtual void solve(Arena &A, NodeId eq, uint32_t slot, Tier maxTier,
                     std::vector<Candidate> &out, TheoryCensus &c) = 0;
  /// The existing nodes a T3 candidate's term is built over (its leaves):
  /// the engine's occurs check and mention graph read their cones.
  virtual void termLeaves(const Arena &A, const Candidate &c,
                          llvm::SmallVectorImpl<NodeId> &out) const;
  /// The solved term of a T3 candidate over the current structure
  /// (mkShared; tentative inside a speculation). Invalid: the candidate
  /// no longer holds (its equation changed).
  virtual NodeId build(Arena &A, const Candidate &c);
  /// The oriented conjunct var = t of a T3 candidate (default: = of var
  /// and t; mkShared), which the orientation step puts in place of l = r.
  virtual NodeId orient(Arena &A, const Candidate &c, NodeId t);
  /// The checker class (and witness) of the orientation step l = r ->
  /// var = t of a T3 candidate.
  struct Cert {
    const char *cls = nullptr;
    llvm::SmallVector<int64_t, 2> adv;
  };
  virtual Cert certify(const Candidate &c) const = 0;
};

/// Bit-vector equations: T0 / T1 / T2 from the sides, T3 solved forms
/// with units +-1 read through bvadd, bvsub, bvneg and bvmul by a numeral
/// (the sides and nested private linear nodes opened); other odd units and
/// even coefficients counted (T4). Orientation: class lin (up to sign).
std::unique_ptr<Theory> makeBvTheory();
/// Boolean conjuncts: a literal x / not x (T0), T := true for another
/// Boolean conjunct T and T := false for not T (T0 const-term), iff and
/// Boolean = like the sides of an equation (T0 / T1 / T2).
std::unique_ptr<Theory> makeBoolTheory();

/// An occurrence of a symbol: the user and the argument slot.
struct Occurrence {
  NodeId user;
  uint32_t slot = 0;
};

/// What the cost oracle sees of one planned substitution, inside the
/// engine's speculation (the planned nodes are tentative; rows from
/// \p mark up). The plan changes the root conjuncts at \p slots from
/// \p before to \p after; an invalid \p after is a definition that
/// drop-def would remove (SolveEqs.md, "Commit") when the client prices
/// the projected output.
struct PlanView {
  const Arena &A;
  uint32_t mark = 0;
  llvm::ArrayRef<uint32_t> slots;
  llvm::ArrayRef<NodeId> before, after;
  /// the symbols the plan eliminates, and for each its occurrences in the
  /// current formula outside its defining conjunct (operator and slot of
  /// every user: A.op(user)). Users inside the definition (the conjunct
  /// and the nodes private to it, reached through nodes of one use, such
  /// as the pivot's user of a solved form) are excluded; a user shared
  /// with another conjunct is included.
  llvm::ArrayRef<NodeId> vars;
  llvm::ArrayRef<llvm::SmallVector<Occurrence, 4>> occurrences;
};

/// cost(after) - cost(before) under \p cost, by a trial dereference: the
/// tentative nodes reachable from the planned conjuncts are made, an
/// existing node whose uses all go is freed (and its arguments lose a
/// use); the root loses one argument per dropped definition.
int64_t derefDelta(const PlanView &v, rw::NodeCost cost);

/// The client axis.
class Client {
public:
  virtual ~Client();
  virtual Tag tag(const Arena &A, NodeId var) const {
    (void)A, (void)var;
    return Tag::May;
  }
  /// the symbols tagged must (checked after the last phase)
  virtual void mustSymbols(llvm::SmallVectorImpl<NodeId> &out) const {
    (void)out;
  }
  /// node-additive and position-blind: eliminating an acyclic original
  /// definition (T0, T1) never costs more, so they are selected without a
  /// trial (SolveEqs.md, "When extraction is trivial")
  virtual bool nodeAdditive() const { return true; }
  /// whether the cost prices the projected output (definitions of
  /// eliminated symbols dropped)
  virtual bool dropDefs() const { return true; }
  /// cost(plan) - cost(current formula); search only, never certified
  virtual int64_t delta(const PlanView &v) = 0;
};

/// The arena's client: adderCost of the planned formula (with or without
/// the eliminated definitions), plus \p nonlinearPenalty per occurrence
/// of an eliminated symbol as an argument of a nonlinear operator (a
/// bvmul of two non-numerals, a division or remainder, a foreign
/// operator: SolveEqs.md, "The NIA example"); with a penalty the cost is
/// not node-additive. Tags: by node id (the tool resolves names), and
/// \p keepOthers keeps every atom that is not tagged must (QEL).
class AdderClient : public Client {
public:
  bool drop = true;
  int64_t nonlinearPenalty = 0;
  llvm::DenseSet<uint32_t> must, keep;
  bool keepOthers = false;
  Tag tag(const Arena &A, NodeId var) const override;
  void mustSymbols(llvm::SmallVectorImpl<NodeId> &out) const override;
  bool nodeAdditive() const override { return nonlinearPenalty == 0; }
  bool dropDefs() const override { return drop; }
  int64_t delta(const PlanView &v) override;
};

/// The switches of the engine. Every number is untuned.
struct Options {
  /// phases, each followed by a size phase (runArena); a phase that
  /// commits nothing ends the loop (the fixpoint). The bound is a
  /// safeguard, not a tuning (a run that reaches it is reported,
  /// ArenaRun::solveEqsCapped); 0: none
  unsigned rounds = 10000;
  /// the highest tier selected (T1: original definitions only; T2: also
  /// T = t; T3: also solved forms)
  Tier maxTier = Tier::T3;
  /// trial gains per phase (the improvement step; over it: counted)
  unsigned trials = 1000;
  /// the least trial gain of an improvement move (must symbols: any)
  int64_t minGain = 1;
  /// commit a phase's eliminations as batch subst steps (the terms, then
  /// the atoms); false: one single-hypothesis subst step each (chains)
  bool batch = true;
  /// build the congruence closure of the root equalities each phase and
  /// count it (Stats cc*); search only, nothing reads it
  bool census = false;
};

/// Counters, summed over the phases.
struct Stats {
  uint64_t phases = 0;  ///< phases that committed
  uint64_t fired = 0;   ///< eliminations committed
  uint64_t steps = 0;   ///< subst steps (one per batch, one per chain link)
  uint64_t dropped = 0; ///< definitions dropped (w steps, dropDefs)
  /// the size phase before drop-def: the definitions it took as gone
  /// (pendingDrops), and the steps it fired
  uint64_t dropPending = 0, dropSizeFired = 0;
  uint64_t byTier[5] = {};
  uint64_t oriented = 0;       ///< lin orientation steps (T3)
  uint64_t candidates[5] = {}; ///< candidates offered (T4: the census)
  uint64_t t4Odd = 0, t4Even = 0;
  uint64_t cycleDropped = 0; ///< orientations removed to break a cycle
  /// candidates not used: var tagged keep, var eliminated before or its
  /// term mentions an eliminated symbol, var in its term, var nowhere
  /// else, reserved fields (side conditions, fresh symbols), no theory
  uint64_t skipKeep = 0, skipEliminated = 0, skipOccurs = 0, skipQuiet = 0,
           skipReserved = 0, unowned = 0;
  /// at commit: a step whose conjunct changed shape, or whose var no
  /// longer occurs elsewhere
  uint64_t stale = 0, vanished = 0;
  uint64_t trials = 0, trialBudget = 0; ///< trial gains; phases out of budget
  int64_t gain = 0;                     ///< trial gain of the moves taken
  uint64_t mustLeft = 0;                ///< must symbols not eliminated
  uint64_t made = 0;                    ///< nodes the commits kept
  /// the census of the batch congruence closure (last phase): classes
  /// with two or more members in the root's cone, their members, the
  /// merges congruence found beyond the root equalities, atoms in a class
  /// with a constant member
  uint64_t ccClasses = 0, ccMembers = 0, ccMerges = 0, ccConstAtoms = 0;
};

/// The batch congruence closure over the root equalities (SolveEqs.md,
/// "Classes"): side arrays by node id, built once per phase, discarded at
/// its end; makes no arena node. Search only.
class EqClasses {
public:
  /// Unions the sides of every root conjunct = / iff of \p root (an and),
  /// x with true for a conjunct x, x with false for not x, and closes
  /// under congruence over the live cone of \p root (at most \p maxIters
  /// passes, counted in capped()).
  void build(const Arena &A, NodeId root, unsigned maxIters = 64);
  uint32_t find(NodeId n) const;
  bool same(NodeId a, NodeId b) const { return find(a) == find(b); }
  /// classes with two or more members in the cone, their members
  uint64_t classes() const { return m_classes; }
  uint64_t members() const { return m_members; }
  uint64_t merges() const { return m_merges; } ///< by congruence
  uint64_t constAtoms() const { return m_constAtoms; }
  bool capped() const { return m_capped; }

private:
  mutable std::vector<uint32_t> m_parent; ///< by node id
  uint64_t m_classes = 0, m_members = 0, m_merges = 0, m_constAtoms = 0;
  bool m_capped = false;
  bool unite(uint32_t a, uint32_t b);
};

/// Strongly connected components of a graph on 0..n-1 (Tarjan, iterative):
/// comp[i] = component id, ids in reverse topological order (a component
/// is numbered before every component that reaches it). Returns the count.
uint32_t sccs(uint32_t n, llvm::ArrayRef<llvm::SmallVector<uint32_t, 4>> succ,
              std::vector<uint32_t> &comp);

/// The engine of one run: the theories, the client, the switches and the
/// symbols eliminated so far (kept across phases).
class Engine {
public:
  Engine(Arena &A, Client &client, const Options &o, Stats &s);
  ~Engine();
  void addTheory(std::unique_ptr<Theory> t);
  /// One phase on the arena's root (one root, an `and`; otherwise
  /// nothing): T0 / T1 selection and commit if any is selected, else the
  /// improvement step (T2, T3 by trial gain). Returns the subst steps
  /// made. Not in a speculation.
  uint64_t phase();
  /// The must symbols that still occur outside a definition (after the
  /// last phase): counted in Stats::mustLeft, returned.
  uint64_t checkMust();
  /// the symbols eliminated so far
  const llvm::DenseSet<uint32_t> &eliminated() const { return m_eliminated; }

private:
  class Impl;
  std::unique_ptr<Impl> m;
  llvm::DenseSet<uint32_t> m_eliminated;
};

/// drop-def (docs/design/SolveEqs.md, "drop-def"), the final phase: while
/// the root and(c_1..c_n) has a conjunct x = t or t = x (iff alike) with x
/// an atom of one use (the conjunct) and the conjunct of one use (the
/// root), the conjunct becomes true: one `w` step per round for all
/// (Arena::weaken), the old root collected. Root conjuncts only; the checker
/// also accepts nested positive positions. After it no e step may follow (the
/// checker refuses one). The output is then equivalent to the input up to the
/// dropped atoms (exists-claim). Returns the conjuncts dropped (added to
/// s.dropped).
/// \p keep: atoms whose definitions stay (the client's keep tags).
/// \p onDrop (if given): called once per round, before its w step, with
/// the round's (conjunct, atom) pairs (a model of the output extends to the
/// input by the dropped definitions, evaluated in reverse drop order).
uint64_t dropDefs(
    Arena &A, Stats &s, llvm::function_ref<bool(NodeId)> keep = nullptr,
    llvm::function_ref<void(llvm::ArrayRef<std::pair<NodeId, NodeId>>)> onDrop =
        nullptr);

/// The root conjuncts that drop-def would remove (x = t or t = x, x an
/// atom, x not in t, x in no other conjunct: x has one use, the
/// conjunct, and the conjunct one, its root slot), and the adderCost of
/// the root's cone without them (the projected output; SolveEqs.md,
/// "Certification": drop-def is designed, not implemented).
struct Residual {
  uint64_t cost = 0, droppable = 0;
};
Residual residualCost(const Arena &A);

/// The nodes drop-def would free, for the size phase before it
/// (Arena::setDying; docs/design/Arena.md, "The size phase before
/// drop-def"): the root conjuncts dropDefs would drop, to its fixpoint
/// (dropping x = t can leave a definition of an atom of t alone), and the
/// nodes only they use (their MFFC: the definitions' atoms, the terms
/// private to them). Empty unless the one root is an `and` of one use, as
/// dropDefs needs. \p defs, if given, receives the number of definitions.
/// \p keep: as for dropDefs.
std::vector<NodeId> pendingDrops(const Arena &A,
                                 llvm::function_ref<bool(NodeId)> keep,
                                 uint64_t *defs = nullptr);

} // namespace solve
} // namespace arena
} // namespace expr
