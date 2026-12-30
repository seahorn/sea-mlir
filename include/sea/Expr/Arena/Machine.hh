// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#pragma once
// Rules as programs of a small instruction set, one interpreter for search
// and build, and the rewriting driver (docs/design/Arena.md, "The BV slice").
//
// A rule is data: a root operator, a checker class and either
//  - a program: structural instructions that read the matched node and its
//    arguments into registers, Int guards over them, search-only
//    instructions (the term order, "not this operator": priorities, never part
//    of a soundness argument), and a right-hand side of node templates; or
//  - a builtin: a named procedural normalizer (AC flatten / fold / sort, the
//    extract-of-concat loop, linear equalities) whose step the checker
//    checks by its class, with a witness on the advice tape where one helps.
// A match (search mode: pick instructions try every index and write the
// chosen one to the advice tape) yields a Candidate; the engine builds it
// (the match replayed from the advice, then the right-hand side, with
// Arena::mkShared, inside a speculation) and commits it if its Scheduler
// accepts. Each firing logs the rule id, the
// node registers (bind) and the advice tape (adv); the checker runs the same
// program in check mode (utils/arena-check.py) and matches the right-hand
// side against the logged b instead of building it.
//
// Nothing here sees Expr: a rule is written against the arena only.
#include "sea/Expr/Arena/Arena.hh"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallVector.h"

#include <algorithm>
#include <array>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace expr {
namespace arena {
namespace rw {

/// Instructions. Operands are register numbers (node n0..n15, Int i0..i15,
/// list l0..l3); n0 holds the matched node.
enum class Code : uint8_t {
  // structural (checked): fail when the node does not have the shape
  Op,    ///< op(n) is the operator
  Arity, ///< arity(n) = imm
  Arg,   ///< n' := arg(n, imm)
  ArgI,  ///< n' := arg(n, i) (i an Int register, e.g. from pick)
  Args,  ///< l := the arguments of n
  Width, ///< i := width of n (a bit-vector of known width)
  Hi,    ///< i := hi of an extract
  Lo,    ///< i := lo of an extract
  Num,   ///< i := value of numeral n, mod 2^w
  Same,  ///< n1 and n2 are one node (checker: one class)
  Len,   ///< i := length of l
  Sub,   ///< l' := l[i1, i2)
  Elem,  ///< n := l[i]
  Pick,  ///< i := an argument index of n (search: each in turn; advice)
  // Int (checked): unbounded integers
  IConst, ///< i := imm
  IAdd,
  ISub,
  IMul,
  IShl, ///< d := a << b
  IShr, ///< d := a >> b (a >= 0)
  INeg,
  IMod,  ///< d := a mod 2^w
  ISExt, ///< d := a (w bits) read signed
  IEq,
  INe,
  ILt,
  ILe,
  // search-only: priorities and termination, never checked
  NSame, ///< n1 and n2 are not one node
  NotOp, ///< op(n) is not the operator
  OpIn2, ///< op(n1) or op(n2) is in mask
  KeyLt, ///< n1 before n2 in the term order (Arena::termLess)
  // right-hand side
  Mk,     ///< n := op(refs; params) (find-or-make); collapse: arity 1 = arg
  MkNum,  ///< n := numeral of value i mod 2^w, width w
  MkBool, ///< n := true / false (imm)
  Result, ///< the replacement is n
  // P3b (docs/design/Arena.md, "The matching machine"); appended
  // builtin judgment (checked): the linear difference
  LinDiff, ///< t, c := lin(a) - lin(b) = sum c_k x_k + c (mod 2^w), t =
           ///< min(w, tz(c_k)): a - b = c (mod 2^t); fails unless a, b are
           ///< bit-vectors of one known width w
  // facts (checked): cite a fact (search: prove it; check: the next hint)
  FactNe,    ///< a fact ne(n1, n2)
  FactDiff,  ///< a fact diff(n1, n2, c): i := c
  FactRange, ///< a fact range(n, lo, hi): i1 := lo, i2 := hi
  // premises (checked): a named premise instance (imm: the rule file's
  // premise index; refs: its node arguments)
  Assume, ///< a stated assumption
  Oblige, ///< an instance a separate check discharges
  // a lemma's conclusion (its right-hand side)
  ConclNe,    ///< ne(n1, n2)
  ConclDiff,  ///< diff(n1, n2, i)
  ConclRange, ///< range(n, i1, i2)
  NumCodes
};
const char *codeName(Code c);
/// Search-only instructions: the checker skips them.
bool searchOnly(Code c);

/// An argument of Mk: a node register or a list register (spliced).
struct Ref {
  bool list = false;
  uint8_t r = 0;
};

struct Instr {
  Code code;
  uint8_t x[4] = {0, 0, 0, 0}; ///< register operands (by code)
  Op op = Op::NumOps;
  int64_t imm = 0;
  uint64_t mask = 0;                    ///< OpIn2: bit per Op
  llvm::SmallVector<Ref, 3> refs;       ///< Mk
  llvm::SmallVector<uint8_t, 2> params; ///< Mk: Int regs (hi, lo / width)
  bool collapse = false;                ///< Mk: arity 1 is that argument
};

class Machine;
struct GroupCandidate;
struct RuleDef;
struct Candidate;
/// A named premise of a rule file: what an `assume` states (a trusted
/// assumption of the run) or what an `oblige` asks a separate check to
/// discharge, over \p nodes node arguments. \p smt states it in SMT-LIB
/// over $0, $1, ... (the obligation generator's hypothesis).
struct PremiseDef {
  std::string name;
  bool oblige = false;
  unsigned nodes = 0;
  std::string statement; ///< in words
  std::string smt;
};

/// A builtin normalizer, the builder of its candidate: on success sets
/// \p out (built, != root), may fill f.adv (a witness) and may pick
/// \p label among the rule's labels; false: nothing to change.
using BuiltinFn = bool (*)(Machine &M, NodeId root, NodeId &out, Firing &f,
                           const char *&label);
/// A rule's dry-run estimator (docs/design/Arena.md, "Dry-run estimators"):
/// runs with the Machine in dry mode (Machine::dryBuild), where mk looks a
/// node up and, if it does not exist, plans it (a PlanNode, no arena node).
/// The contract of BuiltinFn, with \p out possibly a planned node; it may
/// give up (Machine::dryGiveUp: the engine then builds the candidate).
using EstimateFn = bool (*)(Machine &M, const RuleDef &r, Candidate &c,
                            NodeId &out, const char *&label);
/// The estimator of a program: the interpreter in count mode (the match
/// replayed, the right-hand side's mk / mknum / mkbool look up or plan).
bool estimateProgram(Machine &M, const RuleDef &r, Candidate &c, NodeId &out,
                     const char *&label);
/// The estimator of a builtin whose code is dry-safe (it reads a node it
/// made only through the Machine's accessors): the builtin in dry mode.
bool estimateBuiltin(Machine &M, const RuleDef &r, Candidate &c, NodeId &out,
                     const char *&label);

/// Lookahead (Rewriter::setLookahead) when none is asked for: the one line
/// that sets the default (docs/design/Arena.md, "Lookahead").
constexpr bool kDefaultLookahead = true;

/// Group phases to a fixpoint before the Boolean layer is visited again
/// (Rewriter::setGroupFixpoint) when none is asked for: the one line that
/// sets the default (docs/design/Arena.md, "Group phases to a fixpoint").
constexpr bool kDefaultGroupFixpoint = true;

/// Budgets of a rewriting run, as counters (never time). Exhaustion means
/// reject (preserve): the input stays as it is.
struct Budgets {
  unsigned candidatesPerNode = 16; ///< costed candidates per node (DAG)
  unsigned groupCandidates = 4096; ///< costed groups per group phase
  unsigned groupArity = 16;        ///< sums above it propose no pair
  unsigned eqLeaves = 64; ///< bv.eq.linear-deep: leaves per side read through
                          ///< sums; above it the rule does nothing
  /// lin.sum: bases of a sum's arguments read through linear nodes; above
  /// it the rule does nothing (untuned)
  unsigned linLeaves = 64;
  /// mffc.users: a shared sum with more users proposes no group
  unsigned groupUsers = 64;
  /// mffc.users: a group whose build makes more nodes is dropped
  unsigned groupNodes = 4096;
  /// lookahead (docs/design/Arena.md, "Lookahead"): follow-up firings
  /// costed with one step; the chain stops there
  unsigned lookaheadSteps = 16;
  /// lookahead: a root with more users follows no rule at its users
  unsigned lookaheadUsers = 64;
  /// lookahead: nodes walked per user to check that the root occurs in the
  /// user's cone only as its argument; over it, the user is left out
  unsigned lookaheadWalk = 4096;
};

/// A multi-root rule (docs/design/Arena.md, "DAG-aware scheduler"):
/// it proposes groups of nodes rewritten together (one speculation, a
/// commit with several roots, one replace per root). \p propose reads the
/// live cone of the arena's roots and appends groups within the Budgets
/// \p b (budget drops counted in \p overBudget); \p build makes the replacement
/// of every root of \p g, in order, with Machine::mk (deterministic given g),
/// or returns false (nothing to do).
struct GroupFns {
  void (*propose)(Machine &M, const Budgets &b,
                  std::vector<GroupCandidate> &out, uint64_t &overBudget);
  bool (*build)(Machine &M, const GroupCandidate &g,
                llvm::SmallVectorImpl<NodeId> &outs);
};

/// Schedule facts a rule declares (docs/design/Arena.md, "The BV slice",
/// "Rules and schedules"). The rule table says what a rule does; these say
/// what a scheduler may assume about it. Declared, not checked yet.
enum class Gate : uint8_t {
  NeverRaises, ///< never raises cost in any context: always fire
  CostGated,   ///< may raise cost (breaks sharing, duplicates): a policy
               ///< may gate it on gain
  EnablerOnly, ///< no gain of its own (orientation, a form other rules
               ///< read): fire when it enables
};
enum class ArgPre : uint8_t {
  Any,        ///< correct and complete on any arguments
  KidsNormal, ///< complete only if the arguments are normal (flat): reads
              ///< one level of nesting
};
const char *gateName(Gate g);
const char *argPreName(ArgPre p);

/// Where the follow-up rules of a step apply (docs/design/Arena.md,
/// "Lookahead"): at the step's replacement (a node the step made), or at
/// the users of the step's root, each rebuilt over the replacement.
enum class EnableAt : uint8_t { Result, Users };
/// A rule's declaration of the rules a step of it enables: the engine
/// costs a step that the policy rejects alone together with these
/// follow-ups (the first of them, in table order, that changes the
/// target), and the follow-ups' own declarations at their results, within
/// Budgets::lookaheadSteps. Search side only: not in the rule file.
struct Enable {
  EnableAt at = EnableAt::Result;
  std::vector<std::string> rules; ///< by name: every rule of that name
  std::vector<unsigned> ids;      ///< resolved by RuleSet::finish
};

/// A pluggable additive cost: the cost of one node; the cost of a DAG is the
/// sum over its nodes. adderCost is the initial one. It must depend only on
/// the node itself (not on fanout) and be nonnegative: the termination
/// argument and the shadow build rely on it.
using NodeCost = uint64_t (*)(const Arena &A, NodeId n);
/// The same cost as a function of the node's operator, sort, arity and its
/// first argument's sort (unknown without arguments): the cost of a planned
/// node (dry runs). A cost without one disables the estimators (every
/// candidate is shadow-built).
using ShapeCost = uint64_t (*)(Op op, Sort s, unsigned arity, Sort arg);

struct RuleDef {
  std::string name; ///< log label (a builtin may use one of labels)
  Op root;
  /// a lemma program (P3b): concludes an atom of this kind over its input
  /// registers n0 (, n1) instead of rewriting a root (root is then NumOps);
  /// NumKinds: a rewrite rule
  FactKind lemma = FactKind::NumKinds;
  /// the machine option that enables the rule in search (empty: always);
  /// the checker replays it either way
  std::string option;
  /// a lemma program over two nodes that can only succeed if the variables of
  /// their linear difference cancel (Machine::linCancels): prove() does not
  /// run it otherwise. Search side only: not in the rule file; check mode
  /// runs it and compares.
  bool needsCancel = false;
  /// the obligation status (P3b, utils/arena-obligations.py): the status
  /// recorded for this rule's obligation hash, "unproved" when none is
  /// recorded or the program changed since; empty for a builtin
  std::string obligation;
  std::string cls; ///< checker class (eval, ac(op), lin, slice, bool, cong)
  std::vector<Instr> code;         ///< a program; empty for a builtin
  BuiltinFn builtin = nullptr;     ///< a builtin
  const GroupFns *group = nullptr; ///< a multi-root rule (not in byOp)
  /// a group over the users of a shared sum (docs/design/Arena.md, "MFFC
  /// groups"; not in byOp): the engine proposes and builds it from the
  /// other rules' candidates, one per user; each root's step is logged as
  /// that rule's step
  bool usersGroup = false;
  /// the dry-run estimator (docs/design/Arena.md, "Dry-run estimators"):
  /// estimateProgram for a program (RuleSet::finish sets it), set per
  /// builtin whose code is dry-safe; null: the engine costs a candidate by
  /// building it in a speculation (the shadow build). Search side only: not
  /// in the rule file.
  EstimateFn estimate = nullptr;
  /// the follow-up rules a step of this rule enables (lookahead); empty:
  /// a step is costed alone
  std::vector<Enable> enables;
  /// the cost a step of this rule is judged by (its gain, the potential's
  /// cost component; docs/design/Arena.md, "Per-rule costs"); null: the
  /// run's (Rewriter::setCost). Rules that share a root operator share it,
  /// and a rule with a cost of its own neither enables nor is enabled
  /// (RuleSet::finish); its candidates join no mffc.users group. Search
  /// side only: not in the rule file.
  NodeCost cost = nullptr;
  std::string builtinName;         ///< its name in the rule file
  std::vector<std::string> labels; ///< a builtin's labels (name first)
  // schedule facts
  Gate gate = Gate::NeverRaises;
  ArgPre pre = ArgPre::Any;
  /// the component of the rule set's termination measure the rule
  /// decreases (see bvSlice)
  std::string measure;
  /// rules that must be tried before this one at the same node (a required
  /// precedence; every other order is free for a policy)
  std::vector<std::string> after;
  /// the place in the port order of a rule appended to a table (its id
  /// after the rules it precedes): tried right before the first rule of
  /// this name at the same node; empty: its id's place
  std::string before;
  /// relies on equal terms being one node (node identity tests, dedup,
  /// cancellation): run after a hashcons pass (derived from `same` for a
  /// program, declared for a builtin)
  bool needsHashcons = false;
  // wake table entries (derived from the program; declared for a builtin):
  // a change of an argument of op X wakes the root if bit X of wake1 is set
  // (or wakeAny); a change below an argument of op Y if bit Y of wake2 is.
  uint64_t wake1 = 0, wake2 = 0;
  bool wakeAny = false;
  // the root wakes when the term key of an argument changed by a rewrite
  // below it: a rule that reads the term order, more than two levels, or a
  // fact, and every builtin of wakeAny (implies wakeAny)
  bool wakeStale = false;
  unsigned depth = 0;    ///< deepest argument level the program reads
  unsigned nodeRegs = 0; ///< node registers the match writes (bind)
  size_t rhsStart = 0;   ///< the first right-hand-side instruction
};

/// A match: what a rule proposes at a node. Only the engine commits it: it
/// runs the builder (the rule's right-hand side, or its builtin) inside a
/// speculation, deterministic given the record (bind, adv), so it can run
/// twice.
struct Candidate {
  unsigned rule = 0;
  NodeId root;
  Firing rec; ///< rule id, class, bind, adv (a builtin adds its witness)
  llvm::SmallVector<FactId, 2> hints; ///< none in the BV slice
};

/// A group: what a multi-root rule proposes. \p roots are replaced
/// together; \p bind is the rule's data (e.g. the extracted pair; a users
/// group: the shared node), \p snapshot the roots' arguments when proposed
/// (a group whose roots changed since is dropped); \p steps (a users
/// group only): the candidate of another rule at each root.
struct GroupCandidate {
  unsigned rule = 0;
  llvm::SmallVector<NodeId, 4> roots;
  llvm::SmallVector<NodeId, 2> bind;
  std::vector<llvm::SmallVector<NodeId, 4>> snapshot;
  std::vector<Candidate> steps;
};

/// A rule table: the rules in priority order, the per-operator lists the
/// driver's switch selects from, the rule file and its hash.
class RuleSet {
public:
  std::vector<RuleDef> rules;
  std::array<std::vector<unsigned>, size_t(Op::NumOps)> byOp;
  /// lemma programs by the kind they conclude, in table order
  std::array<std::vector<unsigned>, size_t(FactKind::NumKinds)> byAtom;
  /// the named premises assume / oblige instructions refer to
  std::vector<PremiseDef> premises;
  /// Index rules by root, check every program's registers and stratum
  /// order (structure and guards before the right-hand side), derive wake
  /// entries. A malformed program is fatal (arena.rule).
  void finish();
  /// The rule file (JSON) and its hash ("fnv1a64:<hex>").
  std::string json() const;
  std::string hash() const;
  /// The obligation hash of rule \p id: FNV-1a 64 over its canonical
  /// program text (ruleCanon), "fnv1a64:<hex>"; empty for a builtin.
  std::string obligationHash(unsigned id) const;
  /// The canonical text of rule \p id's program that its obligation
  /// depends on: JSON with sorted keys, no spaces, of the root, the lemma
  /// atom, the code, the premises it names and the machine version.
  std::string ruleCanon(unsigned id) const;
};

/// The pure bit-vector slice of `--simplify` (BvRules.hh and the SeaM
/// rules that run before it on plain bit-vectors).
const RuleSet &bvSlice();
/// bvSlice and, after its rules (their ids unchanged), the rules a DAG-aware
/// policy chooses among (docs/design/Arena.md, "DAG-aware
/// scheduler"): AC normalization that splices only private arguments
/// (never raises cost), the linear equality read through nested sums
/// (virtual flattening), and common-pair extraction from sums (a group).
const RuleSet &bvSliceDag();

/// An assembler for programs: one method per instruction.
class Asm {
  std::vector<Instr> m_code;
  Instr &add(Code c, std::initializer_list<uint8_t> x) {
    Instr i;
    i.code = c;
    unsigned k = 0;
    for (uint8_t v : x)
      i.x[k++] = v;
    m_code.push_back(i);
    return m_code.back();
  }

public:
  static Ref N(uint8_t r) { return {false, r}; }
  static Ref L(uint8_t r) { return {true, r}; }
  Asm &op(uint8_t n, Op o) { return add(Code::Op, {n}).op = o, *this; }
  Asm &arity(uint8_t n, int64_t k) {
    return add(Code::Arity, {n}).imm = k, *this;
  }
  Asm &arg(uint8_t n, int64_t k, uint8_t d) {
    return add(Code::Arg, {n, d}).imm = k, *this;
  }
  Asm &argi(uint8_t n, uint8_t i, uint8_t d) {
    return add(Code::ArgI, {n, i, d}), *this;
  }
  Asm &args(uint8_t n, uint8_t l) { return add(Code::Args, {n, l}), *this; }
  Asm &width(uint8_t n, uint8_t i) { return add(Code::Width, {n, i}), *this; }
  Asm &hi(uint8_t n, uint8_t i) { return add(Code::Hi, {n, i}), *this; }
  Asm &lo(uint8_t n, uint8_t i) { return add(Code::Lo, {n, i}), *this; }
  Asm &num(uint8_t n, uint8_t i) { return add(Code::Num, {n, i}), *this; }
  Asm &same(uint8_t a, uint8_t b) { return add(Code::Same, {a, b}), *this; }
  Asm &len(uint8_t l, uint8_t i) { return add(Code::Len, {l, i}), *this; }
  Asm &sub(uint8_t l, uint8_t i1, uint8_t i2, uint8_t d) {
    return add(Code::Sub, {l, i1, i2, d}), *this;
  }
  Asm &elem(uint8_t l, uint8_t i, uint8_t n) {
    return add(Code::Elem, {l, i, n}), *this;
  }
  Asm &pick(uint8_t n, uint8_t i) { return add(Code::Pick, {n, i}), *this; }
  Asm &iconst(uint8_t i, int64_t v) {
    return add(Code::IConst, {i}).imm = v, *this;
  }
  Asm &iadd(uint8_t d, uint8_t a, uint8_t b) {
    return add(Code::IAdd, {d, a, b}), *this;
  }
  Asm &isub(uint8_t d, uint8_t a, uint8_t b) {
    return add(Code::ISub, {d, a, b}), *this;
  }
  Asm &imul(uint8_t d, uint8_t a, uint8_t b) {
    return add(Code::IMul, {d, a, b}), *this;
  }
  Asm &ishl(uint8_t d, uint8_t a, uint8_t b) {
    return add(Code::IShl, {d, a, b}), *this;
  }
  Asm &ishr(uint8_t d, uint8_t a, uint8_t b) {
    return add(Code::IShr, {d, a, b}), *this;
  }
  Asm &ineg(uint8_t d, uint8_t a) { return add(Code::INeg, {d, a}), *this; }
  Asm &imod(uint8_t d, uint8_t a, uint8_t w) {
    return add(Code::IMod, {d, a, w}), *this;
  }
  Asm &isext(uint8_t d, uint8_t a, uint8_t w) {
    return add(Code::ISExt, {d, a, w}), *this;
  }
  Asm &ieq(uint8_t a, uint8_t b) { return add(Code::IEq, {a, b}), *this; }
  Asm &ine(uint8_t a, uint8_t b) { return add(Code::INe, {a, b}), *this; }
  Asm &ilt(uint8_t a, uint8_t b) { return add(Code::ILt, {a, b}), *this; }
  Asm &ile(uint8_t a, uint8_t b) { return add(Code::ILe, {a, b}), *this; }
  Asm &nsame(uint8_t a, uint8_t b) { return add(Code::NSame, {a, b}), *this; }
  Asm &notop(uint8_t n, Op o) { return add(Code::NotOp, {n}).op = o, *this; }
  Asm &opin2(uint8_t a, uint8_t b, std::initializer_list<Op> ops) {
    Instr &i = add(Code::OpIn2, {a, b});
    for (Op o : ops)
      i.mask |= uint64_t(1) << unsigned(o);
    return *this;
  }
  Asm &keylt(uint8_t a, uint8_t b) { return add(Code::KeyLt, {a, b}), *this; }
  Asm &mk(uint8_t d, Op o, std::initializer_list<Ref> refs,
          std::initializer_list<uint8_t> params = {}, bool collapse = false) {
    Instr &i = add(Code::Mk, {d});
    i.op = o;
    i.refs.assign(refs.begin(), refs.end());
    i.params.assign(params.begin(), params.end());
    i.collapse = collapse;
    return *this;
  }
  Asm &mknum(uint8_t d, uint8_t v, uint8_t w) {
    return add(Code::MkNum, {d, v, w}), *this;
  }
  Asm &mkbool(uint8_t d, bool b) {
    return add(Code::MkBool, {d}).imm = b, *this;
  }
  Asm &result(uint8_t n) { return add(Code::Result, {n}), *this; }
  Asm &lindiff(uint8_t a, uint8_t b, uint8_t t, uint8_t c) {
    return add(Code::LinDiff, {a, b, t, c}), *this;
  }
  Asm &factNe(uint8_t a, uint8_t b) { return add(Code::FactNe, {a, b}), *this; }
  Asm &factDiff(uint8_t a, uint8_t b, uint8_t c) {
    return add(Code::FactDiff, {a, b, c}), *this;
  }
  Asm &factRange(uint8_t a, uint8_t lo, uint8_t hi) {
    return add(Code::FactRange, {a, lo, hi}), *this;
  }
  Asm &assume(unsigned premise, std::initializer_list<uint8_t> nodes) {
    Instr &i = add(Code::Assume, {});
    i.imm = premise;
    for (uint8_t n : nodes)
      i.refs.push_back(N(n));
    return *this;
  }
  Asm &oblige(unsigned premise, std::initializer_list<uint8_t> nodes) {
    Instr &i = add(Code::Oblige, {});
    i.imm = premise;
    for (uint8_t n : nodes)
      i.refs.push_back(N(n));
    return *this;
  }
  Asm &conclNe(uint8_t a, uint8_t b) {
    return add(Code::ConclNe, {a, b}), *this;
  }
  Asm &conclDiff(uint8_t a, uint8_t b, uint8_t c) {
    return add(Code::ConclDiff, {a, b, c}), *this;
  }
  Asm &conclRange(uint8_t a, uint8_t lo, uint8_t hi) {
    return add(Code::ConclRange, {a, lo, hi}), *this;
  }
  std::vector<Instr> take() { return std::move(m_code); }
};

/// A node a dry run would make (Machine::dryBuild): its arguments are arena
/// nodes or planned nodes (Machine::planned). The rank is the one mk would
/// give it (1 + the largest argument rank, 0 for a leaf).
struct PlanNode {
  Op op = Op::NumOps;
  Sort sort;
  uint64_t param = 0;
  uint32_t rank = 0;
  llvm::SmallVector<NodeId, 4> args;
  mpz_class num;    ///< a numeral's value, mod 2^w
  uint64_t key = 0; ///< its term key, once computed (Machine::orderLessDry)
};

/// What a dry run and its costing read beyond the structure of the root's
/// cone (docs/design/Arena.md, "Dry-run estimators", the probe cache): the
/// fanouts read, the nodes looked up (applications and leaves) and what the
/// lookup found, and the users of nodes whose users' operators were read.
/// valid(): all the same now (the lookups run again).
struct DryReads {
  llvm::SmallVector<std::pair<uint32_t, uint32_t>, 16> fanouts;
  /// nodes read at fanout 0 with their fanoutAll then: a live node that
  /// nothing uses can become dying (fanout() stays 0), and the dying view
  /// reads it as gone, so the probe is stale if that changes
  llvm::SmallVector<std::pair<uint32_t, uint32_t>, 4> zeroAll;
  struct App {
    Op op;
    Sort sort;
    uint64_t param;
    llvm::SmallVector<NodeId, 4> args;
    NodeId hit;
  };
  llvm::SmallVector<App, 4> apps;
  struct Leaf {
    Op op;
    unsigned width; ///< numeral
    mpz_class v;    ///< numeral
    NodeId hit;
  };
  llvm::SmallVector<Leaf, 2> leaves;
  std::vector<std::pair<uint32_t, std::vector<uint32_t>>> users;
  bool valid(Arena &A) const;
};

/// The interpreter (search mode) and the services builtins use.
class Machine {
public:
  static constexpr unsigned kNodeRegs = 16, kIntRegs = 16, kListRegs = 4;
  /// planned nodes have ids from here on (arena ids stay below it, else a
  /// dry run gives up)
  static constexpr uint32_t kPlanBase = 0x80000000u;

  explicit Machine(Arena &A) : m_A(A) {}
  Arena &arena() { return m_A; }
  /// Resolves an unknown sort (an Opaque node's) on demand: the arena's
  /// client (ExprBridge::resolveSort) answers.
  void setSortResolver(std::function<Sort(NodeId)> f) {
    m_resolve = std::move(f);
  }
  /// The sort of \p n, resolved if unknown and a resolver is set.
  Sort sortOf(NodeId n);
  /// The budgets of the run (Rewriter::setBudgets) and the drops a builtin
  /// counts against them (RewriteStats::overBudget).
  void setBudgets(const Budgets &b) { m_budgets = b; }
  const Budgets &budgets() const { return m_budgets; }
  void noteOverBudget() { ++m_overBudget; }
  uint64_t overBudget() const { return m_overBudget; }
  /// Check mode: a builtin that skips work it knows the answer of makes it
  /// anyway and stops with arena.<kind> on a different answer; the arena's
  /// lookups compare the structural index with the walk (arena.index).
  void setCheck(bool b) {
    m_check = b;
    m_A.setCheckIndex(b);
  }
  bool check() const { return m_check; }
  uint64_t takeOverBudget() {
    uint64_t n = m_overBudget;
    m_overBudget = 0;
    return n;
  }
  /// The width of a bit-vector node; 0 if not one (or not known).
  unsigned widthOf(NodeId n) {
    Sort s = sortOf(n);
    return s.isBv() ? s.width() : 0;
  }
  /// A numeral's value mod 2^w.
  bool numVal(NodeId n, mpz_class &v);
  /// numVal of a numeral of width at most 64, in a word (no GMP value made);
  /// false for a wider numeral, one written as a value outside [0, 2^64)
  /// (numVal reads both) and any other node.
  bool numVal64(NodeId n, uint64_t &v);
  /// op(args) of the sort inferAble from the arguments (resolving unknown
  /// argument sorts), find-or-make; \p width for ZExt / SExt. In dry mode:
  /// look up, else plan.
  NodeId mk(Op op, llvm::ArrayRef<NodeId> args, uint64_t param = 0,
            unsigned width = 0);
  NodeId mkNum(const mpz_class &v, unsigned w);
  NodeId mkBool(bool b);

  // ---- dry runs (docs/design/Arena.md, "Dry-run estimators") ------------
  /// The rule's estimator (RuleDef::estimate) in dry mode: build's contract,
  /// but mk / mkNum / mkBool look the node up (Arena::lookupShared) and plan
  /// it if it does not exist (plan()); no arena node is made. \p reads (may
  /// be null) records what the run read beyond the root's cone. \p
  /// unsupported: the rule has no estimator or the run gave up (the result
  /// is then meaningless).
  bool dryBuild(const RuleDef &r, Candidate &c, NodeId &out, const char *&label,
                DryReads *reads, bool &unsupported);
  bool dry() const { return m_dry; }
  /// a dry run cannot go on (it needs what only a built node has, e.g. the
  /// term order of a planned node): dryBuild reports unsupported
  void dryGiveUp() { m_dryFail = true; }
  bool dryFailed() const { return m_dryFail; }
  const std::vector<PlanNode> &plan() const { return m_plan; }
  bool planned(NodeId n) const { return n.valid() && n.v >= kPlanBase; }
  const PlanNode &planNode(NodeId n) const { return m_plan[n.v - kPlanBase]; }
  size_t planSize() const { return m_plan.size(); }
  DryReads *reads() { return m_reads; }
  // accessors of an arena or a planned node (builtins read what they made
  // through these, so they run in dry mode)
  Op opOf(NodeId n) const { return planned(n) ? planNode(n).op : m_A.op(n); }
  llvm::ArrayRef<NodeId> argsOf(NodeId n) const {
    return planned(n) ? llvm::ArrayRef<NodeId>(planNode(n).args) : m_A.args(n);
  }
  uint32_t rankOf(NodeId n) const {
    return planned(n) ? planNode(n).rank : m_A.rank(n);
  }
  /// the fanout of an arena node (recorded in a dry run's reads)
  uint32_t fanoutOf(NodeId n);
  /// The AC builtins open nodes of the operator to any depth below an
  /// argument they open, as long as each has one user (fanout 1).
  /// Rewriter::setDefer: 0: off, 1: and / or, 2: every AC operator. Below a
  /// private argument (fanout 1) the opened nodes die with the root. Below a
  /// shared one (the rules that open shared arguments) they do not: the
  /// shared argument stays and keeps them, so the step copies their
  /// operands into the root. The costing counts that; no rule relies on
  /// their dying.
  void setDeepOpen(unsigned d) { m_deepOpen = d; }
  bool deepOpen(Op op) const {
    return m_deepOpen == 2 || (m_deepOpen && (op == Op::And || op == Op::Or));
  }
  /// Lookahead: while on, a fanout read (fanoutOf) is noted. A follow-up is
  /// built over nodes whose fanout is not the one its commit sees (a
  /// tentative replacement has no users yet), so one that reads a fanout
  /// is not costed. With \p assumeShared a read is noted and answers at
  /// least 2 (shared): the rules read a fanout only to open a node of
  /// fanout 1, so "shared" opens less, never more (root elimination's trial
  /// estimate, where the fanouts after the commit are not known).
  void setFanoutGuard(bool on, bool assumeShared = false) {
    m_fanGuard = on;
    m_fanShared = on && assumeShared;
    m_fanRead = false;
  }
  bool fanoutRead() const { return m_fanRead; }
  /// orderLess, also when a side is planned: a planned node's term key and
  /// shallow comparison are computed from its parts (Arena::termKeyOfParts);
  /// gives up the dry run where termLess would compare structure (equal
  /// keys) or tie by id
  bool orderLessDry(NodeId x, NodeId y);

  /// Search: runs the match of \p r at \p root (structure, guards,
  /// search-only tests; pick tries each index) up to the right-hand side.
  /// Builds nothing. A builtin matches any node of its root operator.
  bool match(const RuleDef &r, NodeId root, Candidate &c);
  /// Build: replays the match from the candidate's advice and runs the
  /// right-hand side (or the builtin), making nodes with mkShared. \p out:
  /// the replacement (may equal the root: nothing to change); \p label: the
  /// log label. False: the builtin found nothing to change.
  bool build(const RuleDef &r, Candidate &c, NodeId &out, const char *&label);

  // ---- facts (P3b) --------------------------------------------------------
  /// The rule set whose lemma programs prove() runs (Rewriter sets it).
  void setRules(const RuleSet *rs) { m_rules = rs; }
  const RuleSet *rules() const { return m_rules; }
  /// Enables the rules of option \p name in search (RuleDef::option).
  void setOption(const std::string &name, bool on);
  bool option(const std::string &name) const;
  /// Proves the atom \p k over \p nodes for the firing \p top: a fact
  /// already stated (the memo of stated lemmas), a lemma \p top derived
  /// already, or the first lemma program of kind \p k (table order,
  /// enabled) whose run succeeds, appended to top.lemmas (dependencies
  /// first). \p id is the fact (Firing::kPendingFact set: one of
  /// top.lemmas), \p ints the atom's Ints. False: not proved (no trace).
  bool prove(Firing &top, FactKind k, llvm::ArrayRef<NodeId> nodes, FactId &id,
             llvm::SmallVectorImpl<mpz_class> &ints);
  /// At a commit: states \p rec's pending lemmas (Arena::stateFact, in
  /// order), records them in the memo, and rewrites the pending hints of
  /// \p rec and of the lemmas to the stated facts.
  void stateLemmas(Firing &rec);
  /// The first node of a stated fact (the memo) that is not a row below
  /// \p rows, or an invalid id: the memo is keyed by node ids, which a
  /// row given back would alias (Rewriter::checkIds).
  NodeId factBeyond(uint32_t rows) const;
  /// LinDiff: lin(a) - lin(b) = sum c_k x_k + c (mod 2^w) through bvadd,
  /// bvsub, bvneg and bvmul with at most one non-numeral argument (any
  /// other node a leaf x_k by identity); t = min(w, tz(c_k)). False unless
  /// a and b are bit-vectors of one known width.
  bool linDiff(NodeId a, NodeId b, mpz_class &t, mpz_class &c);
  /// linDiff's t is the width: the difference is a numeral. Stops at the
  /// first leaf that does not cancel.
  bool linCancels(NodeId a, NodeId b);
  /// The leaves of the bvadd \p s read through nested bvadds (every
  /// argument that is neither a bvadd nor a numeral, once) if there are at
  /// most \p cap: true, \p out holds them in no fixed order (valid until
  /// the next call); false when there are more. Memoized per node until the
  /// arena's next edge patch (Arena::epoch) or a call with another cap; a
  /// tentative sum (and its cone) is walked each time, since a rejected
  /// speculation gives its id back. Check mode compares the memo with the
  /// walk (arena.sum-leaves).
  bool sumLeaves(NodeId s, size_t cap, llvm::ArrayRef<uint32_t> &out);

private:
  /// sumLeaves: per sum, its leaves in pool (or over the cap), valid for
  /// one epoch and cap
  struct SumLeafMemo {
    struct Entry {
      uint32_t begin = 0, size = 0;
      bool over = false;
    };
    uint64_t epoch = ~uint64_t(0);
    size_t cap = 0;
    llvm::DenseMap<uint32_t, Entry> entries;
    std::vector<uint32_t> pool;
    std::vector<uint32_t> walked; ///< the answer of a walk (tentative sum)
  } m_sumLeaves;
  Arena &m_A;
  std::function<Sort(NodeId)> m_resolve;
  Budgets m_budgets;
  uint64_t m_overBudget = 0;
  bool m_check = false;
  NodeId m_n[kNodeRegs];
  mpz_class m_i[kIntRegs];
  llvm::SmallVector<NodeId, 8> m_l[kListRegs];
  const RuleDef *m_rule = nullptr;
  Firing *m_f = nullptr;
  NodeId m_out;
  bool m_build = false; ///< build mode: pick reads the advice
  size_t m_advPos = 0;
  bool m_dry = false, m_dryFail = false;
  unsigned m_deepOpen = 0; ///< setDeepOpen
  bool m_fanGuard = false, m_fanShared = false, m_fanRead = false;
  std::vector<PlanNode> m_plan;
  DryReads *m_reads = nullptr;
  // P3b
  const RuleSet *m_rules = nullptr;
  std::vector<std::string> m_options;
  Firing *m_top = nullptr;  ///< the firing whose lemmas a fact search adds
  size_t m_hintPos = 0;     ///< build mode: the next hint a fact reads
  bool m_lemma = false;     ///< running a lemma program (to its conclusion)
  Lemma *m_concl = nullptr; ///< the lemma a conclusion fills
  unsigned m_proveDepth = 0;
  struct Stated {
    FactId id;
    llvm::SmallVector<mpz_class, 2> ints;
  };
  /// stated lemmas by (kind, nodes); facts by id (nodes and Ints)
  std::map<std::tuple<uint8_t, uint32_t, uint32_t>, Stated> m_stated;
  std::map<uint32_t, Lemma> m_byId;
  /// atoms no lemma proved, during one build (cleared by build())
  std::vector<std::tuple<uint8_t, uint32_t, uint32_t>> m_failed;
  /// the atom of fact \p id (stated or pending in m_top); null: unknown
  const Lemma *atomOf(FactId id) const;
  bool execFact(const Instr &I);
  bool exec(size_t pc);
  /// dry mode: \p p looked up (\p hit) or planned
  NodeId lookupOrPlan(PlanNode &&p, NodeId hit);
  /// the term key of an arena or planned node; false: not computable
  bool keyDry(NodeId n, uint64_t &k);
  friend bool estimateProgram(Machine &, const RuleDef &, Candidate &, NodeId &,
                              const char *&);
};

/// Counters of a rewriting run.
struct RewriteStats {
  uint64_t calls = 0;    ///< rule attempts
  uint64_t fired = 0;    ///< replaces
  uint64_t rounds = 0;   ///< hashcons rounds
  uint64_t merged = 0;   ///< nodes absorbed by the rounds' hashcons passes
  uint64_t woken = 0;    ///< wake notifications (wake table, merges)
  uint64_t rejected = 0; ///< candidates the scheduler did not accept
  uint64_t idle = 0;     ///< candidates whose builder changed nothing
  uint64_t fanoutEvents = 0;
  std::map<std::string, uint64_t> perRule; ///< firings by label
  // costed runs (Scheduler::costs, groups)
  uint64_t costed = 0; ///< candidates built and costed (shadow builds)
  std::map<std::string, uint64_t> perRuleRejected; ///< costed, not chosen
  /// cost-gated firings accepted at gain 0 for a strict drop of the potential
  std::map<std::string, uint64_t> perRuleTie;
  /// never-raises firings with a negative gain (the class is a claim; the
  /// potential admits one only if it removes a distinct, bvsub or =>)
  std::map<std::string, uint64_t> perRuleNegative;
  /// costed candidates whose step does not lower the potential (never
  /// admitted), counting revisits
  std::map<std::string, uint64_t> perRuleNoDrop;
  uint64_t groupPhases = 0, groupsProposed = 0, groupsFired = 0;
  std::map<std::string, uint64_t> perGroup; ///< groups fired, by group rule
  /// nodes held back while the group phases fire, and those of them queued
  /// when a phase fired nothing (Rewriter::setGroupFixpoint)
  uint64_t held = 0, heldWoken = 0;
  /// costed candidates by rule (RuleDef::name) and how: estimated (a dry
  /// run and its plan's costing, no build), bound (estimated, and only the
  /// gain computed: Scheduler::rejectsByGain), fallback (built in a
  /// speculation and shadow-costed: no estimator, or the dry run gave up);
  /// docs/design/Arena.md, "Dry-run estimators"
  std::map<std::string, uint64_t> perRuleEstimated, perRuleBound,
      perRuleFallback;
  /// mffc.users probes: computed, and reused from an earlier group phase
  uint64_t probesComputed = 0, probesReused = 0;
  /// nodes woken because a node their last try's candidates would have made
  /// came into existence (docs/design/Arena.md, "Revisiting rejected
  /// candidates")
  uint64_t revisits = 0;
  /// nodes woken because the fanout of a node their last try's view read
  /// left the range in which that view stays the same (same section)
  uint64_t fanoutRevisits = 0;
  /// lookahead (docs/design/Arena.md, "Lookahead"): joint costings of a
  /// step the policy rejected alone and its follow-ups; joint steps
  /// admitted; joint steps committed (a decision the step alone would not
  /// have taken), by the step's rule; their follow-up firings; follow-ups
  /// not costed because they read a fanout; chosen joint steps whose replay
  /// did not agree with the joint view (not committed: the candidate's own
  /// view took its place), by reason
  uint64_t lookaheadRan = 0, lookaheadAdmitted = 0, lookaheadChosen = 0,
           lookaheadFollowUps = 0, lookaheadFanout = 0, lookaheadFallback = 0;
  std::map<std::string, uint64_t> perRuleLookahead, perReasonLookaheadFallback;
  uint64_t estimateChecks = 0; ///< estimates a check mode compared
  uint64_t overBudget = 0;     ///< candidates or groups a budget dropped
  uint64_t gainChecks = 0;     ///< firings whose gain a whole recount checked
  int64_t gainTotal = 0;       ///< sum of the gains of the firings
};

/// w * (arity - 1) for an n-ary AC operator, w for any other operator, 0 for
/// a leaf; w is the width of a bit-vector node, 1 otherwise. Untuned.
uint64_t adderCost(const Arena &A, NodeId n);
uint64_t adderShapeCost(Op op, Sort s, unsigned arity, Sort arg = Sort());
/// adderCost, except that an order comparison of bit-vectors (bvult ...
/// bvsge) costs its operands' width w instead of 1 (a comparator is a w-bit
/// carry chain) and an extract costs 0 (wiring; adderCost's w would count
/// a narrow compare twice). The cost of the rules cmp.slice and cmp.range
/// (RuleDef::cost; docs/design/Arena.md, "Comparisons with numerals"); =
/// keeps adderCost's 1. Untuned.
uint64_t cmpCost(const Arena &A, NodeId n);
uint64_t cmpShapeCost(Op op, Sort s, unsigned arity, Sort arg);
/// The shape cost of \p c: adderShapeCost, cmpShapeCost, or null for a
/// cost without one.
ShapeCost shapeCostOf(NodeCost c);

/// The order of the AC builtins' arguments and of the equation
/// orientations: the term order (Arena::termLess), a numeral last (two
/// numerals tie). The potential's order component counts against it.
bool orderLess(const Arena &A, NodeId x, NodeId y);

/// sorts \p v stably by \p less, merging its sorted runs (a natural merge
/// sort): a node woken because one argument changed, or the concatenation
/// of sorted lists that a flatten makes, costs about one comparison per
/// element and run boundary instead of a full sort
template <class T, class Less>
void sortByRuns(T &v, Less less) {
  llvm::SmallVector<size_t, 8> b{0};
  for (size_t i = 1; i < v.size(); ++i)
    if (less(v[i], v[i - 1]))
      b.push_back(i);
  b.push_back(v.size());
  while (b.size() > 2) {
    llvm::SmallVector<size_t, 8> nb{0};
    size_t j = 0;
    for (; j + 2 < b.size(); j += 2) {
      std::inplace_merge(v.begin() + b[j], v.begin() + b[j + 1],
                         v.begin() + b[j + 2], less);
      nb.push_back(b[j + 2]);
    }
    if (j + 1 < b.size())
      nb.push_back(b[j + 1]);
    b.swap(nb);
  }
}

/// The orientation of a linear equation with terms on both sides,
/// P + cp = N + cn (P and N the two sides' terms sorted by orderLess, cp
/// and cn the sides' constants, d = cp - cn mod 2^w): true if N's side is
/// the left one (the normal form puts d on the left, terms on both sides).
/// The rule, first that decides (docs/design/Arena.md, "Structural order
/// keys"; untuned):
///  1. d = 0: the side whose terms come first in the term order is left.
///  2. one side has a constant: that side is left, its constant stays with
///     it (x + 255 = y stays; the input's sum is kept, no new sum).
///  3. both sides have one: the side with fewer terms takes d (the larger
///     sum stays constant-free: a family S + k_i = T shares S).
///  4. equal counts: the smaller of d and -d (mod 2^w) stays left; on
///     d = -d (2^(w-1)), rule 1.
bool linearSwap(const Arena &A, llvm::ArrayRef<NodeId> P,
                llvm::ArrayRef<NodeId> N, const mpz_class &cp,
                const mpz_class &cn, unsigned w);

/// The change of the potential by one step (after - before; see Potential).
/// ranks is known only if no rank changes (every replacement ranked no
/// higher than its root); order is computed only for such a single-root
/// step: the sign of the order vector's change at its lowest changed rank.
/// A component not known does not decide (the step must lower an earlier
/// one).
struct PotentialDelta {
  int64_t elim = 0, cost = 0, ops = 0, sharedRefs = 0, ranks = 0, nest = 0,
          negRefs = 0, leaves = 0;
  bool ranksKnown = true;
  int order = 0;
  /// -1: the potential drops (lexicographically), 0: ties or undecided,
  /// 1: rises
  int sign() const {
    for (int64_t d : {elim, cost, ops, sharedRefs})
      if (d)
        return d < 0 ? -1 : 1;
    if (!ranksKnown)
      return 0;
    for (int64_t d : {ranks, nest, negRefs, leaves})
      if (d)
        return d < 0 ? -1 : 1;
    return order;
  }
  /// the scalar components agree (ranks only if both know it)
  bool sameScalars(const PotentialDelta &o) const {
    return elim == o.elim && cost == o.cost && ops == o.ops &&
           sharedRefs == o.sharedRefs && nest == o.nest &&
           negRefs == o.negRefs && leaves == o.leaves &&
           (!ranksKnown || !o.ranksKnown || ranks == o.ranks);
  }
};

/// The potential of the DAG-aware engine (docs/design/Arena.md,
/// "DAG-aware scheduler", "Termination"): over the live nodes of the roots'
/// cones, lexicographic, every component a natural number:
///  1. elim: nodes of distinct, bvsub and => (no rule makes one);
///  2. cost: the cost (Rewriter::setCost) summed;
///  3. ops: nodes with arguments;
///  4. sharedRefs: uses of shared sums, the fanout summed over the bvadd
///     nodes of fanout > 1 (moving uses off a shared sum is how it becomes
///     private or dead);
///  5. ranks: the ranks summed (a replacement of lower rank than its root:
///     a step toward a smaller term, also below a shared node);
///  6. nest: arguments of an AC node (or concat) with the node's operator;
///  7. negRefs: uses of negations, the fanout summed over the not nodes;
///  8. leaves: nodes without arguments;
///  9. order: per rank, AC arguments out of key order (a numeral last) and
///     equations whose sides are out of the order bv.eq.linear and
///     bv.eq.order give them; compared from the lowest rank up.
/// A first choice of components and order, untuned.
struct Potential {
  uint64_t elim = 0, cost = 0, ops = 0, sharedRefs = 0, ranks = 0, nest = 0,
           negRefs = 0, leaves = 0;
  std::vector<uint64_t> order; ///< by rank
  /// this - \p b: the scalars, and the order vector's sign
  PotentialDelta minus(const Potential &b) const;
};

/// What a policy sees of one costed candidate (read-only): the rule (an
/// index into the RuleSet, whose schedule facts the policy reads), the gain
/// of a shadow build (cost freed: the MFFC of the replaced nodes less what
/// the new cone re-references; minus the cost of the nodes it makes), the
/// change of the potential, and the place of its (first) root.
struct CandidateView {
  unsigned rule = 0;
  int64_t gain = 0;
  uint64_t freedCost = 0, newCost = 0;
  PotentialDelta delta;
  /// only the gain is known (Scheduler::rejectsByGain said the policy never
  /// takes it at this gain): delta and the cost split are not computed
  bool bound = false;
  /// the step lowers the potential: the engine commits no other costed step
  bool drops() const { return !bound && delta.sign() < 0; }
  uint32_t rank = 0;    ///< of the first root
  uint64_t termKey = 0; ///< of the first root (Arena::termKey)
  unsigned roots = 1;   ///< > 1: a group
  /// > 0: a joint view (lookahead): the step and this many follow-up
  /// firings, costed together; roots > 1 if some are at the root's users
  unsigned followUps = 0;
};

/// Scheduling: which node is tried next, which candidates in which order,
/// and whether a matched candidate is committed. The rule table says what a
/// rule does; a scheduler decides where and whether it fires (P4's
/// DAG-aware policies are schedulers). The engine (Rewriter) matches rules,
/// builds a candidate in a speculation, commits accepted ones (replace,
/// collect), and tells the scheduler which nodes are new, which may match
/// again (the wake table, hashcons merges) and whose fanout dropped.
class Scheduler {
public:
  virtual ~Scheduler() = default;
  /// The run starts: the arena's roots are to be normalized.
  virtual void start(const Arena &A) = 0;
  /// The next node to try rules at; none: the round is over.
  virtual NodeId next(const Arena &A) = 0;
  /// The rules to match at \p n (ids into the RuleSet), in the order to try;
  /// the engine commits the first accepted candidate.
  virtual void candidates(const Arena &A, const RuleSet &rules, NodeId n,
                          llvm::SmallVectorImpl<unsigned> &out) = 0;
  /// A candidate built (in an open speculation: \p out and the nodes it
  /// made are tentative): commit it? A rejected candidate leaves no trace.
  virtual bool accept(const Arena &A, const RuleDef &r, const Candidate &c,
                      NodeId out) = 0;
  /// The rules at \p n were tried and none was committed.
  virtual void normal(const Arena &A, NodeId n) = 0;
  /// A node to normalize: the replacement of a committed candidate and the
  /// nodes its commit made (arguments first).
  virtual void added(const Arena &A, NodeId n) = 0;
  /// \p n may match again (the wake table, a hashcons merge).
  virtual void woken(const Arena &A, NodeId n) = 0;
  /// A commit is about to replace \p n by \p out (\p n still alive; the
  /// nodes the commit made are alive, not yet added()).
  virtual void replacing(const Arena &A, NodeId n, NodeId out) {
    (void)A, (void)n, (void)out;
  }
  /// Check mode (Rewriter::checkIds): what of the scheduler's per-node
  /// state names a row at or beyond \p rows (a row a rejected speculation
  /// gave back), and that id; {nullptr, 0}: nothing.
  virtual std::pair<const char *, uint32_t> staleId(uint32_t rows) const {
    (void)rows;
    return {nullptr, 0};
  }
  /// \p n's fanout dropped to the watched threshold (1): its users may
  /// match a fanout guard now. No rule of the BV slice reads fanout.
  virtual void fanoutDropped(const Arena &A, NodeId n) { (void)A, (void)n; }
  /// The next start() queues only these nodes (the dead ones and those
  /// outside every cone skipped) instead of the roots' cones: an
  /// incremental size phase after a change that made or touched only them
  /// (root elimination's rounds). Null: the whole cones.
  virtual void restrictStart(const std::vector<NodeId> *only) { (void)only; }

  /// The deferral of AC chains (Rewriter::setDefer) a Rewriter starts with
  /// under this policy; setDefer overrides it.
  virtual unsigned defaultDefer() const { return 0; }

  // ---- costed choice (P4a) ------------------------------------------------
  /// True: the engine builds and costs the candidates at a node (each in a
  /// speculation, rejected), then asks choose(); accept() is not called.
  virtual bool costs() const { return false; }
  /// After each costed candidate (\p seen, in candidate order): enough?
  virtual bool enough(const Arena &A, const RuleSet &rules,
                      llvm::ArrayRef<CandidateView> seen) {
    (void)A, (void)rules, (void)seen;
    return false;
  }
  /// The candidate to commit (an index into \p cands), or -1: none. It must
  /// lower the potential (CandidateView::drops); another index, or one out
  /// of range, stops with arena.scheduler.
  virtual int choose(const Arena &A, const RuleSet &rules,
                     llvm::ArrayRef<CandidateView> cands) {
    (void)A, (void)rules, (void)cands;
    return -1;
  }
  /// True: after the nodes of a round, the engine asks the group rules for
  /// groups, costs them and asks chooseGroups().
  virtual bool wantsGroups() const { return false; }
  /// The groups to commit, in order (indices into \p groups; one out of
  /// range stops with arena.scheduler). The engine skips a group whose roots
  /// a committed one touched, and re-costs each at its commit: admit() must
  /// still hold, and the group must lower the potential.
  virtual void chooseGroups(const Arena &A, const RuleSet &rules,
                            llvm::ArrayRef<CandidateView> groups,
                            llvm::SmallVectorImpl<unsigned> &out) {
    (void)A, (void)rules, (void)groups, (void)out;
  }
  /// Is this costed candidate acceptable on its own?
  virtual bool admit(const Arena &A, const RuleSet &rules,
                     const CandidateView &c) {
    (void)A, (void)rules, (void)c;
    return false;
  }
  /// True: the policy never chooses (choose) nor admits a single-root
  /// candidate of rule \p rule with gain \p gain, whatever its potential's
  /// change. The engine then may skip that change (CandidateView::bound);
  /// choosing such a view stops with arena.scheduler.
  virtual bool rejectsByGain(const RuleSet &rules, unsigned rule,
                             int64_t gain) const {
    (void)rules, (void)rule, (void)gain;
    return false;
  }
};

/// The port policy: the current rewriter's behaviour as one policy. Visit
/// bottom-up by rank (a node after its arguments), ties by id; the
/// rules of a node in table order (the order SeaMRewriteConfig::doRewrite
/// and BvRules try them: the if-chain, then the textual order); every
/// candidate is accepted (flatten unconditional); new and woken nodes are
/// queued.
class PortScheduler final : public Scheduler {
public:
  /// How nodes of one rank are ordered (docs/design/Arena.md, "Term-order
  /// ties in the queue"):
  ///  - Id: by id (the import's post-order, then creation order; the port).
  ///  - Term: by the term order (Arena::termLess): the queued nodes of the
  ///    lowest rank are taken at once, as a batch, and sorted when it starts
  ///    (their cones are below the frontier, so their term keys are about
  ///    to be read anyway); nodes of that rank queued during the batch form
  ///    the next one.
  ///  - Walk: by position in a post-order walk of the roots' cones made at
  ///    start, roots and each node's arguments in the term order (a
  ///    function of the terms that keeps a cone's nodes together); a node
  ///    a commit makes takes the position of the node it replaces, then id.
  enum class Ties { Id, Term, Walk };
  explicit PortScheduler(Ties t = Ties::Id) : m_ties(t) {}
  void start(const Arena &A) override;
  void restrictStart(const std::vector<NodeId> *only) override {
    m_only = only;
  }
  NodeId next(const Arena &A) override;
  void candidates(const Arena &A, const RuleSet &rules, NodeId n,
                  llvm::SmallVectorImpl<unsigned> &out) override;
  bool accept(const Arena &, const RuleDef &, const Candidate &,
              NodeId) override {
    return true;
  }
  void normal(const Arena &A, NodeId n) override;
  void added(const Arena &A, NodeId n) override { push(A, n); }
  void woken(const Arena &A, NodeId n) override;
  void replacing(const Arena &A, NodeId n, NodeId out) override;
  std::pair<const char *, uint32_t> staleId(uint32_t rows) const override;
  /// Ties::Id: the work of keeping the ranks in order so far, in words of
  /// the rank bitmap visited (a test bounds it per queued node)
  uint64_t rankVisits() const { return m_queued.visits(); }

private:
  std::vector<uint8_t> m_done;
  /// a min-heap of (rank, key, id): key is the id (Ties::Id, Ties::Term),
  /// the import's post-order and then creation order (not the term order:
  /// docs/design/Arena.md, "Structural order keys"), or the walk position
  /// (Ties::Walk)
  struct Item {
    uint32_t rank, key, id;
    bool operator>(const Item &o) const {
      if (rank != o.rank)
        return rank > o.rank;
      return key != o.key ? key > o.key : id > o.id;
    }
  };
  /// Ties::Walk: the position of each node (kNoPos: none yet), and the
  /// position of the node last returned by next() (the fallback of a node
  /// that no replacing() reached)
  static constexpr uint32_t kNoPos = ~0u;
  std::vector<uint32_t> m_pos;
  uint32_t m_lastPos = 0;
  void startWalk(const Arena &A);
  const std::vector<NodeId> *m_only = nullptr; ///< restrictStart
  uint32_t walkPos(NodeId n) const {
    return n.v < m_pos.size() ? m_pos[n.v] : kNoPos;
  }
  std::vector<Item> m_heap;
  /// Ties::Id: the queued ids of one rank, least first. Ids mostly come in
  /// order (the import's post-order, then creation order): those are a sorted
  /// run read from pos; the others a min-heap.
  struct RankQueue {
    std::vector<uint32_t> run, late;
    size_t pos = 0;
    bool empty() const { return pos == run.size() && late.empty(); }
    void push(uint32_t id) {
      if (pos == run.size()) {
        run.clear();
        pos = 0;
      }
      if (run.empty() || id > run.back()) {
        run.push_back(id);
      } else if (id != run.back()) {
        late.push_back(id);
        std::push_heap(late.begin(), late.end(), std::greater<uint32_t>());
      }
    }
    uint32_t pop() {
      if (late.empty() || (pos < run.size() && run[pos] <= late.front()))
        return run[pos++];
      std::pop_heap(late.begin(), late.end(), std::greater<uint32_t>());
      const uint32_t id = late.back();
      late.pop_back();
      return id;
    }
  };
  std::vector<RankQueue> m_ranks;
  /// Ties::Id: the ranks with a queued id, as a bitmap with summary levels:
  /// bit i of level l + 1 says whether word i of level l is nonzero, up to a
  /// level of one word. An operation visits at most one word per level, so
  /// the lowest rank is found without a walk over the empty ones, however
  /// often a push at a low rank follows a pop at a high one.
  class RankSet {
    std::vector<std::vector<uint64_t>> m_levels;
    uint64_t m_visits = 0;

  public:
    static constexpr uint32_t kNone = ~0u;
    void insert(uint32_t r);
    void erase(uint32_t r); ///< \p r is in the set
    uint32_t first();       ///< the least member, or kNone
    uint64_t visits() const { return m_visits; }
  };
  RankSet m_queued;
  Ties m_ties;
  /// Ties::Term: per rank, the batch being taken (sorted ids, next index)
  struct Batch {
    std::vector<uint32_t> ids;
    size_t pos = 0;
  };
  std::map<uint32_t, Batch> m_batches;
  NodeId nextByTerm(const Arena &A);
  bool done(NodeId n) const { return n.v < m_done.size() && m_done[n.v]; }
  void setDone(NodeId n, bool d) {
    if (n.v >= m_done.size())
      m_done.resize(n.v + 1, 0);
    m_done[n.v] = d;
  }
  void push(const Arena &A, NodeId n);
};

/// Counters of the live cones of the roots (the measures P4 costs with).
struct ConeCounters {
  uint64_t nodes = 0, edges = 0;
  /// adder-equivalents: sum of w * (arity - 1) over bvadd, w per bvsub
  uint64_t adders = 0;
  uint64_t sharedSums = 0; ///< bvadd nodes with fanout > 1
  uint64_t maxArity = 0;   ///< the largest bvadd
  uint64_t cost = 0;       ///< adderCost summed over the cone
};
ConeCounters coneCounters(const Arena &A);
/// The sum of \p cost over the live cones of the roots.
uint64_t coneCost(const Arena &A, NodeCost cost);
/// The potential of the live cones of the roots (a whole recount; while a
/// set is dying, Arena::setDying, the cones do not enter dying nodes).
Potential potentialOf(const Arena &A, NodeCost cost);

/// Which operators' rules wake on a changed argument: per root operator, the
/// ops of a changed argument (w1), of a changed argument's argument (w2),
/// and whether any change wakes it.
struct OpWake {
  uint64_t w1[size_t(Op::NumOps)] = {}, w2[size_t(Op::NumOps)] = {};
  bool any[size_t(Op::NumOps)] = {};
  bool stale[size_t(Op::NumOps)] = {}; ///< RuleDef::wakeStale
};
OpWake opWake(const RuleSet &rs);

/// The engine: normalizes the cones of the arena's roots with the rules of
/// a RuleSet, to a fixpoint, in the order a Scheduler decides. Rounds: the
/// scheduler's nodes until it has none, then a hashcons pass (rules that
/// compare nodes rely on equal terms being one node) whose merges wake the
/// survivors' users; a round that merges nothing ends the run.
class Rewriter {
public:
  Rewriter(Arena &A, const RuleSet &rules, Scheduler &sched)
      : m_A(A), m_rules(rules), m_sched(sched), m_M(A), m_wake(opWake(rules)) {
    m_M.setRules(&rules);
    setDefer(sched.defaultDefer());
  }
  Machine &machine() { return m_M; }
  /// Stops with arena.rw-limit after this many firings (0: no limit).
  void setFireLimit(uint64_t n) { m_limit = n; }
  /// The cost of the shadow builds (default adderCost) and of planned
  /// nodes (\p shape; adderShapeCost for adderCost if not given). Without a
  /// shape cost no candidate is estimated.
  /// A rule with a cost of its own (RuleDef::cost) is judged by that one.
  void setCost(NodeCost c, ShapeCost shape = nullptr) {
    m_cost = c;
    m_shapeCost = shape ? shape : shapeCostOf(c);
  }
  void setBudgets(const Budgets &b) {
    m_budgets = b;
    m_M.setBudgets(b);
  }
  /// Recounts the cost and the potential of the roots' cones around every
  /// firing and stops with arena.gain if the change of the cost is not the
  /// firing's gain, with arena.potential if a scalar of the potential
  /// changed otherwise than the shadow build said or (costed policies) the
  /// potential did not drop, here or in a hashcons round that merged (a
  /// paranoid check of the shadow build and of the termination argument).
  /// Costs two cone walks per firing. Also builds every estimated
  /// candidate and stops with arena.estimate if its estimate is not the
  /// shadow build's view (a bound one: not its gain, or admitted), and
  /// recomputes every reused mffc.users probe (arena.probe-cache).
  void setCheckGain(bool b) {
    m_checkGain = b;
    // the short cuts of the rules are checked too
    m_M.setCheck(b);
  }
  /// Off: every candidate is built and shadow-costed and no mffc.users probe
  /// is reused, as before the estimators (an A/B switch: the decisions are
  /// the same; tests compare the two).
  void setEstimates(bool b) { m_estimates = b; }
  /// Off: a node whose candidates were all rejected is not woken when a node
  /// one of them would make comes into existence (as before; tests compare)
  void setRevisit(bool b) { m_revisit = b; }
  /// Off (with revisits on): a node whose candidates were all rejected is
  /// not woken when a fanout their costing read changes (as before; tests
  /// compare)
  void setFanoutRevisit(bool b) { m_fanoutRevisit = b; }
  /// Off: a step is costed alone; the rules' enables are not read (as
  /// before; tests compare). On: a step the policy rejects alone is costed
  /// together with the follow-ups its rule enables (docs/design/Arena.md,
  /// "Lookahead")
  void setLookahead(bool b) { m_lookahead = b; }
  /// On: after a group phase that fired, the engine normalizes only what the
  /// next phase reads: a stale wake, and a not / and / or / => taken from the
  /// queue, are held; when a phase fires nothing the held nodes are queued
  /// and the run goes on. Off: every phase is followed by a visit of all the
  /// nodes above the changed sums. No effect under a policy without groups.
  /// Untuned (docs/design/Arena.md, "Group phases to a fixpoint").
  void setGroupFixpoint(bool b) { m_groupFixpoint = b; }
  static constexpr unsigned kMaxDefer = 2;
  /// how often the unused term sets of the chain prints were dropped
  uint64_t termSetCollections() const { return m_termSetCollections; }
  /// Deferral of chains of one AC operator (0: off, 1: and / or, 2: every
  /// AC operator; a larger value stops with arena.defer): a node whose one
  /// use is an argument of a node of its operator is not tried when it is
  /// taken from the queue, unless another node is made of the same terms
  /// (chainRepeats: both are then normalized and merge) or an argument of its
  /// operator is shared; the top of the chain opens the nodes
  /// of one user below it in one step (Machine::setDeepOpen, which says what a
  /// shared argument on the way changes) instead of one level per step, which
  /// costs a chain of n nodes n steps of growing width. The deferred nodes that
  /// are still there when the queue is empty are tried then. The default is the
  /// policy's (Scheduler::defaultDefer; docs/design/Arena.md, "Deferral of AC
  /// chains").
  void setDefer(unsigned d) {
    if (d > kMaxDefer)
      fatalArena("defer", "setDefer(" + std::to_string(d) + "): 0, 1 or 2");
    m_defer = d;
    m_M.setDeepOpen(d);
  }
  void run();
  const RewriteStats &stats() const { return m_stats; }
  /// The waits of rejected candidates still open at the end of run() (a
  /// fanout to change, a structure to appear: "Revisiting rejected
  /// candidates"). They end with the run; an incremental phase after a
  /// change outside the engine (Scheduler::restrictStart) queues the
  /// waiters whose trigger the change fired (WaitCarry::triggered).
  struct WaitCarry {
    struct Fan {
      uint32_t x, lo, hi, node;
    };
    std::vector<Fan> fans;
    /// structure hash -> waiting nodes
    std::unordered_map<uint64_t, llvm::SmallVector<uint32_t, 1>> structs;
    /// the wide-node filter of structs (Rewriter::m_wideKeys)
    std::unordered_set<uint64_t> wideKeys;
    /// appends the waiters whose trigger fired since the run: a watched
    /// fanout out of its range (or the node dead), or a live node made at
    /// or after \p mark with a waited-for structure. \p check: the wide
    /// nodes the filter skips are hashed too, and one waited for stops the
    /// run with arena.wide-key (as Rewriter::exists in check mode)
    void triggered(const Arena &A, uint32_t mark, std::vector<NodeId> &out,
                   bool check = false) const;
  };
  const WaitCarry &leftWaits() const { return m_leftWaits; }
  /// The waits of the previous run on this arena, open again in the next
  /// run(): a structure that appears or a fanout that changes during it
  /// wakes their waiters as if one Rewriter had run both, except for a
  /// structure that appears by patching an existing node and a fanout that
  /// leaves its range and returns between the runs (the caller's
  /// whole-cone sweep covers those). The waits whose trigger fired before
  /// the run are the caller's to queue (WaitCarry::triggered).
  void giveWaits(WaitCarry c) {
    m_carry = std::move(c);
    m_hasCarry = true;
  }
  /// mffc.users: per shared sum, the users' candidates that drop uses of
  /// it, as groups (roots in the cone of another root left out). Public
  /// so that a unit test can inspect the proposal; run() calls it per
  /// group phase.
  void proposeUsers(std::vector<GroupCandidate> &out);
  /// The mffc.users probe cache (proposeUsers): handed from one Rewriter
  /// to the next on the same arena (runArena's size phases), so that a
  /// phase reuses the probes of users whose cone and reads did not change.
  /// Its validity is the arena's (Arena::coneClean, DryReads::valid), not
  /// the Rewriter's; entries of dead users are dropped at the next
  /// proposal, and killed rows are never reused (tombstones).
  struct ProbeStore;
  std::unique_ptr<ProbeStore> takeProbes();
  void giveProbes(std::unique_ptr<ProbeStore> s);

private:
  Arena &m_A;
  const RuleSet &m_rules;
  Scheduler &m_sched;
  Machine m_M;
  OpWake m_wake;
  RewriteStats m_stats;
  /// the per-label counters while a run is on, by the label's address (the
  /// rule set's strings and literals); run() adds them to m_stats at its end
  using LabelCounts = llvm::SmallDenseMap<const char *, uint64_t, 16>;
  struct {
    LabelCounts fired, rejected, tie, negative, noDrop, estimated, bound,
        fallback;
  } m_counts;
  uint64_t m_limit = 0;
  NodeCost m_cost = adderCost;
  ShapeCost m_shapeCost = adderShapeCost;
  Budgets m_budgets;
  /// mffc.users probes across group phases (docs/design/Arena.md, "Dry-run
  /// estimators"): valid while the user's cone is clean
  /// (Arena::coneClean) and its reads are the same (DryReads::valid)
  struct Probe {
    Candidate c;
    int64_t gain;
    llvm::SmallVector<std::pair<uint32_t, int64_t>, 2> after;
  };
  struct ProbeEntry {
    std::vector<Probe> ps;
    DryReads reads;
    bool cacheable = false; ///< every candidate was estimated
  };

public:
  struct ProbeStore {
    std::unordered_map<uint32_t, ProbeEntry> map;
  };

private:
  std::unique_ptr<ProbeStore> m_store = std::make_unique<ProbeStore>();
  std::unordered_map<uint32_t, ProbeEntry> &m_probes = m_store->map;
  /// computes the probes of \p u (cacheable if every candidate was
  /// estimated)
  void computeProbes(NodeId u, ProbeEntry &e);
  bool m_checkGain = false;
  bool m_revisit = true;
  bool m_fanoutRevisit = true;
  bool m_estimates = true;
  bool m_lookahead = kDefaultLookahead;
  /// a joint step of lookahead: the step, then each follow-up, from its
  /// target: the result of an earlier step (from >= 0), the candidate's
  /// root (step 0: from = kRoot) or a user of the root (kUser), patched by
  /// the root's replacement to \p args (an invalid id: the root's last
  /// result, step rootLast's)
  struct Chain {
    static constexpr int kRoot = -1, kUser = -2;
    struct Step {
      int from = kRoot;
      unsigned rule = 0;
      NodeId user;
      llvm::SmallVector<NodeId, 4> args;
    };
    std::vector<Step> steps;
    size_t rootLast = 0;
  };
  /// costs candidate \p c of rule \p ri at \p n with its follow-ups (one
  /// speculation, one shadow over the step's root and the users a
  /// follow-up rewrites). False: nothing follows (or the step is idle)
  bool lookahead(unsigned ri, const Candidate &c, NodeId n, CandidateView &v,
                 Chain &ch);
  /// the first of rule \p r's follow-ups at \p at that changes \p target
  /// (in the open speculation): its rule and replacement
  bool followUp(const RuleDef &r, EnableAt at, NodeId target, unsigned &rule,
                NodeId &out);
  /// the joint view of a speculation's chain: the shadow of replacing \p
  /// roots by \p outs (\p roots[0] = \p n, the step's root, left out if
  /// every use of it is by a rewritten user)
  CandidateView jointShadow(NodeId n, llvm::SmallVectorImpl<NodeId> &roots,
                            llvm::SmallVectorImpl<NodeId> &outs,
                            uint32_t before);
  /// replays a chosen joint step in a speculation, in the order of its
  /// commit, and compares it with the joint view \p jv: true if the commit
  /// will add up to it; else \p why says what differs (docs/design/Arena.md,
  /// "Commit, log and termination")
  bool replayChain(NodeId n, const Candidate &c, const Chain &ch,
                   const CandidateView &jv, const char *&why);
  /// commits a joint step: each step in order, logged as its rule's step;
  /// the sum of their changes must be the joint view's (arena.lookahead: a
  /// bug, replayChain agreed)
  void commitChain(NodeId n, Candidate &c, const Chain &ch,
                   const CandidateView &jv);
  /// inside commitChain: a step need not lower the potential alone
  bool m_inChain = false;
  /// some rule's own cost is not the run's (set by run): the check mode
  /// checks the termination premises of per-rule costs
  bool m_mixedCosts = false;
  /// rejected candidates waiting for a node to exist (docs/design/Arena.md,
  /// "Revisiting rejected candidates"): structure hash of a new node the
  /// candidate would make whose arguments exist -> (node, try number)
  std::unordered_map<uint64_t,
                     llvm::SmallVector<std::pair<uint32_t, uint32_t>, 1>>
      m_waits;
  std::vector<uint32_t> m_tryNo; ///< per node: tries made at it
  /// the keys (wideKey) of the wide frontier nodes collected so far and
  /// carried in (giveWaits): a superset of those of the wide nodes waited
  /// for, so exists() skips the full hash of a wide node whose key is not
  /// here
  std::unordered_set<uint64_t> m_wideKeys;
  /// the new nodes of the candidate being costed whose arguments exist (set
  /// by tryRulesCosted around its costing; null: not collected)
  std::vector<uint64_t> *m_frontier = nullptr;
  /// appends the structure hashes of the new nodes reachable from \p out
  /// (planned, or tentative in a speculation) whose arguments are not new
  void collectFrontier(NodeId out);
  /// \p x has its structure now (made, or patched): wakes the nodes waiting
  /// for it
  void exists(NodeId x);
  /// rejected candidates waiting for a fanout change (same section): the
  /// view of the waiter's try stays the same while the watched node's
  /// fanout is in [lo, hi]
  struct FanWait {
    uint32_t node, tryNo, lo, hi;
  };
  std::unordered_map<uint32_t, llvm::SmallVector<FanWait, 1>> m_fanWaits;
  WaitCarry m_leftWaits; ///< leftWaits()
  WaitCarry m_carry;     ///< giveWaits()
  bool m_hasCarry = false;
  /// (watched node, lo, hi) of the candidates being costed (set by
  /// tryRulesCosted around its costing; null: not collected)
  std::vector<std::array<uint32_t, 3>> *m_fanRange = nullptr;
  std::vector<NodeId> m_fanChanged; ///< Arena::setFanoutChangeWatch
  /// wakes the waiters of the nodes in m_fanChanged whose fanout left the
  /// waiter's range
  void flushFanoutWaits();
  /// drops the waits that can no longer wake (dead or re-tried waiters,
  /// dead watched nodes)
  void pruneWaits();
  std::vector<NodeId> m_fanoutEvents;
  std::vector<NodeId> m_staleEvents; ///< Arena::setStaleWatch
  /// wakes the users of every node whose term key went stale whose rules
  /// read the term order (wakeAny)
  void flushStaleEvents();
  void wakeUsers(NodeId changedArg, llvm::ArrayRef<NodeId> users, bool all);
  void tryRules(NodeId n);
  unsigned m_defer = 0;           ///< setDefer (the policy's at the start)
  std::vector<NodeId> m_deferred; ///< deferred, not tried since
  std::vector<uint8_t> m_noDefer; ///< per node: tried at an empty queue
  bool defers(NodeId n);
  /// \p n has one use, an argument of a node of its operator
  bool inOwnChain(NodeId n) const;
  /// What a node of an AC operator is made of: its arguments, those of its
  /// operator opened to any depth (shared ones too), in an order-independent
  /// form. Equal for two nodes that are permutations or bracketings of one
  /// another; an equality by collision, or one missed, costs only time or
  /// sharing, since it decides nothing but what is deferred.
  struct ChainPrint {
    uint64_t key = 0;   ///< the node's term key: another one, a stale print
    uint64_t terms = 0; ///< the keys of the other arguments, combined
    uint64_t num = 0;   ///< the numerals, folded (low 64 bits)
    // and, or, bvand, bvor: the terms as sets (m_termSets)
    bool hasSets = false; ///< made; else the arguments are the terms
    uint32_t set = 0;     ///< a shared argument of the operator opened, but not
                          ///< the shared nodes below it: what a step can open
    uint32_t own = 0;     ///< a shared argument of the operator as one term
  };
  llvm::DenseMap<uint32_t, ChainPrint> m_prints;
  ChainPrint chainPrint(NodeId n);
  /// Sets of term keys, for the operators where a repeated term counts once
  /// (and, or, bvand, bvor): binary tries on the bits of a key, never changed,
  /// so that sets share their common parts and joining a term to a set of k
  /// makes about log k rows. The shape depends on the set only. A set is a row
  /// number, 0 the empty one; equal sums are taken for equal sets.
  class TermSets {
    struct Row {
      uint64_t sum;  ///< of the keys; the key itself in a set of one
      uint32_t l, r; ///< the keys with the level's bit 0 and 1; a leaf: 0, 0
    };
    std::vector<Row> m_rows{{0, 0, 0}};
    static constexpr size_t kMinLimit = 1 << 16;
    size_t m_limit = kMinLimit;
    uint32_t make(uint32_t l, uint32_t r);

  public:
    bool has(uint32_t s) const { return s < m_rows.size(); }
    uint64_t sum(uint32_t s) const { return m_rows[s].sum; }
    uint32_t of(llvm::MutableArrayRef<uint64_t> keys, unsigned bit = 63);
    uint32_t join(uint32_t a, uint32_t b, unsigned bit = 63);
    /// appends the terms of \p s; false if \p keys would get more than \p most
    bool list(uint32_t s, llvm::SmallVectorImpl<uint64_t> &keys,
              size_t most) const;
    /// time to call keep(): the rows doubled since the last one, and they
    /// outnumber the sets it went through, so its cost is shared out
    bool full() const { return m_rows.size() > m_limit; }
    /// drops the rows that no set of \p sets uses, and renumbers those
    void keep(llvm::ArrayRef<uint32_t *> sets);
  };
  TermSets m_termSets;
  uint64_t m_termSetCollections = 0;
  void makeTermSets(NodeId n, ChainPrint &p);
  void collectTermSets();     ///< drops the prints and the sets of dead nodes
  void checkTermSets() const; ///< each print still names its own sets
  /// per print (hashed with the operator and the sort): the last node tried
  /// or deferred that had it, and whether two nodes had it at one time
  struct ChainClass {
    NodeId node;
    bool several = false;
  };
  llvm::DenseMap<uint64_t, ChainClass> m_chains;
  uint64_t chainClassOf(NodeId n);
  /// notes \p n's print; true if another node has or had it. The first time,
  /// that node is queued again if it was deferred.
  bool chainRepeats(NodeId n);
  /// queues the deferred nodes that are still there; true if there is one
  bool flushDeferred();
  bool m_groupFixpoint = kDefaultGroupFixpoint;
  bool m_holding = false; ///< the last group phase fired
  /// Pending: in m_held, to be queued by releaseHeld; Settled: in m_held,
  /// but tried since it was held
  enum class Hold : uint8_t { None, Pending, Settled };
  std::vector<NodeId> m_held;    ///< each node once
  std::vector<Hold> m_holdState; ///< per node
  /// \p n (a node outside every speculation) is tried after the group phases
  void hold(NodeId n);
  /// queues the held nodes that are still pending and alive; true if there
  /// is one. Nothing is held after it.
  bool releaseHeld();
  void tryRulesCosted(NodeId n, llvm::ArrayRef<unsigned> cands);
  /// commits the open speculation's \p outs as the replacements of \p as
  /// (one replace and collect each), queues and wakes; \p before: the
  /// first id the speculation made
  /// \p v: the shadow build's view (null: not costed, no check)
  /// \p labels: one per root
  void commitStep(Arena::Speculation &spec, llvm::ArrayRef<NodeId> as,
                  llvm::ArrayRef<NodeId> outs, llvm::ArrayRef<Firing> recs,
                  llvm::ArrayRef<const char *> labels, uint32_t before,
                  const CandidateView *v);
  /// the gain and the potential's change of replacing \p as by \p outs in
  /// the open speculation that made the ids from \p before on; \p probes
  /// (nodes that existed before): their fanout after the commit, in \p
  /// probeAfter
  /// (\p cost: the cost of the view, costOf of its rule)
  CandidateView shadow(NodeCost cost, llvm::ArrayRef<NodeId> as,
                       llvm::ArrayRef<NodeId> outs, uint32_t before,
                       llvm::ArrayRef<NodeId> probes = {},
                       llvm::SmallVectorImpl<int64_t> *probeAfter = nullptr);
  /// the cost a step of rule \p rule is judged by: its own (RuleDef::cost),
  /// else the run's; a joint step (lookahead) and a group are judged by the
  /// run's
  NodeCost costOf(unsigned rule) const {
    const NodeCost c = m_rules.rules[rule].cost;
    return c ? c : m_cost;
  }
  /// the shape cost of costOf(\p rule) (null: no estimates)
  ShapeCost shapeCostOfRule(unsigned rule) const {
    const NodeCost c = m_rules.rules[rule].cost;
    return c && c != m_cost ? shapeCostOf(c) : m_shapeCost;
  }
  /// what one costing (shadowOver) knows of a node: one record per node
  /// instead of a hash table per fact. A record counts only if its epoch is
  /// the current costing's (beginCosting), so nothing is cleared, and rows
  /// given back and reused between costings need no reset.
  struct CostSlot {
    enum : uint32_t {
      Kept = 1,    ///< a new node a commit keeps
      Freed = 2,   ///< an arena node the step frees
      Keep = 4,    ///< a replacement
      Revived = 8, ///< a gone node the step uses again (dying view)
      Touched = 16,
      HasEff = 32 ///< eff is set
    };
    uint32_t epoch = 0;
    uint32_t bits = 0;
    int32_t tentIn = 0; ///< uses by the speculation's tentative nodes
    int32_t keptIn = 0; ///< uses by the kept nodes
    int32_t moved = 0;  ///< uses a replacement takes over from its roots
    int32_t eff = 0;    ///< fanout after the commit
  };
  /// Records by index, allocated (empty) in chunks when one is first used:
  /// solve-eqs runs hundreds of size phases, each with its own Rewriter, that
  /// cost a few nodes of a large arena. A record does not move.
  class CostTable {
    static constexpr unsigned kLog = 8;
    std::vector<std::unique_ptr<CostSlot[]>> m_chunks;

  public:
    void cover(size_t n) { // indices below n may be used
      const size_t k = (n + (size_t(1) << kLog) - 1) >> kLog;
      if (k > m_chunks.size())
        m_chunks.resize(k);
    }
    CostSlot &operator[](uint32_t i) {
      std::unique_ptr<CostSlot[]> &c = m_chunks[i >> kLog];
      if (LLVM_UNLIKELY(!c))
        c = std::make_unique<CostSlot[]>(size_t(1) << kLog);
      return c[i & ((1u << kLog) - 1)];
    }
    void clear() { m_chunks.clear(); }
  };
  /// the records by arena id and by planned id (less kPlanBase)
  CostTable m_costArena, m_costPlan;
  uint32_t m_costEpoch = 0;
  /// starts a costing: the records cover the arena's rows and the plan's
  /// nodes (no node is made while it runs), all of them empty
  void beginCosting();
  CostSlot &costSlot(NodeId x) {
    CostSlot &s = x.v >= Machine::kPlanBase
                      ? m_costPlan[x.v - Machine::kPlanBase]
                      : m_costArena[x.v];
    if (s.epoch != m_costEpoch) {
      s = CostSlot();
      s.epoch = m_costEpoch;
    }
    return s;
  }
  /// the lists of a costing (kept for their capacity)
  std::vector<NodeId> m_costKept, m_costFreed, m_costTouched, m_costStack;
  /// the costing of shadow and dryShadow over the step's new nodes (\p nn:
  /// the tentative nodes of a speculation or the planned ones of a dry run)
  template <class New>
  bool shadowOver(New &nn, NodeCost cost, llvm::ArrayRef<NodeId> as,
                  llvm::ArrayRef<NodeId> outs, int rule, CandidateView &v,
                  llvm::ArrayRef<NodeId> probes,
                  llvm::SmallVectorImpl<int64_t> *probeAfter, DryReads *reads);
  /// shadow over the Machine's plan of a dry run (no speculation): the same
  /// view, computed from the planned nodes the build would have made. \p
  /// rule >= 0: stops after the gain if the scheduler rejects the rule at it
  /// (a bound view). false: the costing needs what a planned node does not
  /// have (the term order of one); build instead.
  bool dryShadow(NodeCost cost, ShapeCost shape, llvm::ArrayRef<NodeId> as,
                 llvm::ArrayRef<NodeId> outs, int rule, CandidateView &v,
                 llvm::ArrayRef<NodeId> probes,
                 llvm::SmallVectorImpl<int64_t> *probeAfter, DryReads *reads);
  /// costs candidate \p c of rule \p ri at \p n: estimated if it can be,
  /// else built and shadow-costed in a speculation. False: the builder
  /// changes nothing (idle). \p bound: a bound view is allowed.
  bool costCandidate(unsigned ri, Candidate &c, NodeId n, bool bound,
                     CandidateView &v, const char *&label,
                     llvm::ArrayRef<NodeId> probes = {},
                     llvm::SmallVectorImpl<int64_t> *probeAfter = nullptr,
                     DryReads *reads = nullptr, bool *estimated = nullptr);
  unsigned groupPhase();
  /// builds group \p g in the open speculation (from \p before): the
  /// replacements, the log records and labels; false: nothing to do (or a
  /// users group whose steps no longer match or exceed the node budget)
  bool buildGroup(GroupCandidate &g, uint32_t before,
                  llvm::SmallVectorImpl<NodeId> &outs,
                  llvm::SmallVectorImpl<Firing> &recs,
                  llvm::SmallVectorImpl<const char *> &labels, bool rematch);
  void flushFanoutEvents();
  /// check mode: the per-node state names only rows of the table
  /// (arena.stale-id)
  void checkIds() const;
};

} // namespace rw
} // namespace arena
} // namespace expr
