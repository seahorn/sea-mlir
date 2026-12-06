// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#pragma once
// The arena: a mutable, transient term DAG for bit-vector and Boolean
// rewriting with a certificate log (docs/design/Arena.md, "Arena core").
//
// Nodes live in a struct-of-arrays table indexed by NodeId (u32). A killed
// node stays a tombstone, so every id the log names names one term for the
// life of the arena and of its log; only a rejected speculation gives its
// rows back (its nodes were never logged), and the next nodes reuse their
// ids. The core knows nothing of Expr; ExprBridge.hh imports and exports.
//
// Mutation goes through three logged primitives (ArenaLog.hh):
//   mk(...)              d  a node (or the live node of that structure)
//   replace(a, b, why)   e  the fact a = b; every use of a is patched to b
//   kill(n)              x  n leaves the arena
// replace takes a Reason, which has no default: a replace without a rule
// does not compile. Patching a user's edge after a replace logs nothing
// (see "Patch invariant" in the design note).
//
// Hash-consing is not part of mk, import or replace: mk makes a new node,
// and a replace may leave two live nodes of one structure. hashcons() is a
// separate pass that merges them (one x per absorbed node, the equality by
// congruence). mkShared() is the find-or-make variant for rules that want
// reuse; its search goes through a structural index of the live nodes,
// built on the first search and maintained from then on. Arguments are ordered
// (AC operators are n-ary but not sorted here; ordering is a rule).
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Support/Compiler.h"

#include "sea/Expr/ExprGmp.hh"

#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace expr {
namespace arena {

class ArenaLog;
class LogNames;

/// A node of an arena. Default: none.
struct NodeId {
  static constexpr uint32_t kNone = ~0u;
  uint32_t v = kNone;
  constexpr NodeId() = default;
  constexpr explicit NodeId(uint32_t x) : v(x) {}
  constexpr bool valid() const { return v != kNone; }
  constexpr bool operator==(NodeId o) const { return v == o.v; }
  constexpr bool operator!=(NodeId o) const { return v != o.v; }
};

/// A fact `a = b` of the log (the id of an e step). Hints name facts.
struct FactId {
  uint32_t v;
  constexpr explicit FactId(uint32_t x) : v(x) {}
  constexpr bool operator==(FactId o) const { return v == o.v; }
};

/// The name of a rewrite rule: an untrusted label the log carries. The
/// string must outlive the arena (a literal).
class Rule {
  const char *m_name;

public:
  constexpr explicit Rule(const char *name) : m_name(name) {}
  constexpr const char *name() const { return m_name; }
};

/// The kinds of fact atoms a lemma concludes (docs/design/Arena.md, "P3b:
/// the matching machine"). Over bit-vector nodes a, b of one width w:
///   ne(a, b)          a != b
///   diff(a, b, c)     a - b = c (mod 2^w)
///   range(a, lo, hi)  lo <= a <= hi (unsigned)
enum class FactKind : uint8_t { Ne, Diff, Range, NumKinds };
const char *factKindName(FactKind k);
/// nodes and Ints of an atom of kind \p k
unsigned factNodes(FactKind k);
unsigned factInts(FactKind k);

/// A use of a named premise by a step: `assume` (a stated assumption, e.g.
/// A-SEP) or `oblige` (an instance a separate check must discharge, e.g.
/// A-INB), over node arguments. The name is a premise of the rule file.
struct PremiseUse {
  const char *name = nullptr; ///< outlives the arena (the rule file's)
  bool oblige = false;
  llvm::SmallVector<uint32_t, 2> nodes;
  bool operator==(const PremiseUse &o) const {
    return oblige == o.oblige && nodes == o.nodes &&
           std::strcmp(name, o.name) == 0;
  }
};

struct Lemma;

/// What a rule program recorded for one firing (docs/design/Arena.md, "P3:
/// BV slice"): the rule's id in the rule file, the checker class that
/// cross-checks the step, the node registers at the end of the program
/// (bind) and the advice tape (adv: pick indices, witnesses). Untrusted
/// data: the checker replays the program from it.
///
/// P3b: \p hints are the facts the firing cites (fact instructions, a
/// builtin's decisions), in the order it read them; \p premises the named
/// premises it used; \p lemmas the lemma steps it derived and that are not
/// stated yet (stated at the commit, before the firing's own step, in
/// order; a hint with kPendingFact set names lemmas[v & ~kPendingFact]).
struct Firing {
  static constexpr uint32_t kPendingFact = 0x80000000u;
  int32_t ruleId = -1;       ///< index in the rule file; -1: none
  const char *cls = nullptr; ///< checker class, e.g. "slice", "ac(bvadd)"
  llvm::SmallVector<uint32_t, 6> bind;
  llvm::SmallVector<int64_t, 4> adv;
  llvm::SmallVector<FactId, 2> hints;
  llvm::SmallVector<PremiseUse, 0> premises;
  std::vector<Lemma> lemmas;
};

/// A lemma step: the atom it concludes and the firing of its lemma program.
struct Lemma {
  FactKind kind = FactKind::NumKinds;
  llvm::SmallVector<uint32_t, 2> nodes;
  llvm::SmallVector<mpz_class, 2> ints;
  const char *label = nullptr; ///< the lemma rule's name
  Firing rec;                  ///< its lemmas list is empty (see Firing)
};

/// Why a replace holds: a rule and the facts it rests on. No default
/// constructor: Arena::replace cannot be called without one.
class Reason {
  Rule m_rule;
  llvm::SmallVector<FactId, 2> m_hints;
  const Firing *m_firing = nullptr;

public:
  Reason() = delete;
  explicit Reason(Rule r) : m_rule(r) {}
  Reason(Rule r, llvm::ArrayRef<FactId> hints)
      : m_rule(r), m_hints(hints.begin(), hints.end()) {}
  /// a rule program's firing (\p f must outlive the replace)
  Reason(Rule r, const Firing &f) : m_rule(r), m_firing(&f) {}
  const Rule &rule() const { return m_rule; }
  llvm::ArrayRef<FactId> hints() const { return m_hints; }
  const Firing *firing() const { return m_firing; }
};

/// Operators. Atom and Opaque carry a client key in the parameter (the
/// bridge's table of leaves / of foreign operators); the others are the
/// bit-vector and Boolean operators of SMT-LIB.
enum class Op : uint8_t {
  // leaves
  Atom,  ///< an uninterpreted leaf (a constant, a terminal); param = key
  Num,   ///< a bit-vector numeral of the node's width; param = value
  True,  ///< Boolean true
  False, ///< Boolean false
  // a foreign operator: param = operator key, arguments imported
  Opaque,
  // Boolean
  Not,
  And, ///< n-ary, AC
  Or,  ///< n-ary, AC
  Xor, ///< n-ary, AC
  Implies,
  Iff,
  Ite, ///< (c, t, e): any sort
  Eq,  ///< any sort, Boolean
  Neq, ///< any sort, Boolean
  // bit-vector
  BNot,
  BNeg,
  BAdd, ///< n-ary, AC
  BSub,
  BMul, ///< n-ary, AC
  BAnd, ///< n-ary, AC
  BOr,  ///< n-ary, AC
  BXor, ///< n-ary, AC
  BUDiv,
  BSDiv,
  BURem,
  BSRem,
  BSMod,
  BShl,
  BLshr,
  BAshr,
  Concat,  ///< n-ary, most significant first
  Extract, ///< param = hi << 32 | lo
  ZExt,    ///< to the node's width
  SExt,    ///< to the node's width
  BUlt,
  BUle,
  BUgt,
  BUge,
  BSlt,
  BSle,
  BSgt,
  BSge,
  NumOps
};

/// Static facts about an operator.
struct OpInfo {
  const char *name;  ///< log name (SMT-LIB where there is one)
  uint32_t minArity; ///< smallest arity
  uint32_t maxArity; ///< largest arity (kVariadic: any)
  bool ac;           ///< associative and commutative (n-ary)
  static constexpr uint32_t kVariadic = ~0u;
};
const OpInfo &opInfo(Op op);

/// The sort of a node: Bool, bv(w) with w >= 1, another sort (arrays, ...;
/// only Atom and Opaque nodes have it), or not known yet (an Opaque node
/// whose sort nobody asked for; the bridge resolves it).
struct Sort {
  static constexpr uint32_t kBool = 0, kOther = ~0u - 1, kUnknown = ~0u;
  uint32_t raw = kUnknown;
  static constexpr Sort boolean() { return Sort{kBool}; }
  static constexpr Sort bv(uint32_t w) { return Sort{w}; }
  static constexpr Sort other() { return Sort{kOther}; }
  static constexpr Sort unknown() { return Sort{kUnknown}; }
  constexpr bool isBool() const { return raw == kBool; }
  constexpr bool isBv() const { return raw != kBool && raw < kOther; }
  constexpr bool known() const { return raw != kUnknown; }
  constexpr uint32_t width() const { return raw; } ///< isBv() only
  constexpr bool operator==(Sort o) const { return raw == o.raw; }
  constexpr bool operator!=(Sort o) const { return raw != o.raw; }
  std::string str() const; ///< bool, bv8, other, ?
};

/// Counters (no output of their own).
struct ArenaStats {
  uint64_t made = 0;   ///< nodes created by mk / mkShared
  uint64_t shared = 0; ///< mkShared calls answered by a live node
  uint64_t replaces = 0;
  uint64_t patches = 0;  ///< edges and root slots moved by replace / hashcons
  uint64_t merges = 0;   ///< nodes absorbed by hashcons
  uint64_t hashcons = 0; ///< hashcons passes
  uint64_t kills = 0;
  uint64_t facts = 0; ///< lemma steps (stateFact)
};

/// The arena. Single-threaded. Every precondition is checked (Release too)
/// except that the sorts of mk arguments fit the operator, which is checked
/// only under setParanoid(true); a violation is a bug in the caller and
/// stops the process with `error: [arena.<kind>]` (fatalArena).
class Arena {
public:
  Arena();
  ~Arena();
  Arena(const Arena &) = delete;
  Arena &operator=(const Arena &) = delete;

  // ---- reading ---------------------------------------------------------
  /// Node slots (killed ones included): ids are below it.
  uint32_t size() const { return uint32_t(m_op.size()); }
  uint32_t numAlive() const { return m_alive; }
  /// Argument slots of the edge pool (those of killed nodes included).
  uint32_t numEdges() const { return uint32_t(m_edgeTarget.size()); }
  bool alive(NodeId n) const { return !(m_flags[n.v] & kKilled); }
  bool tentative(NodeId n) const { return m_flags[n.v] & kTentative; }
  Op op(NodeId n) const { return m_op[n.v]; }
  Sort sort(NodeId n) const { return Sort{m_sort[n.v]}; }
  uint64_t param(NodeId n) const { return m_param[n.v]; }
  uint32_t arity(NodeId n) const { return m_arity[n.v]; }
  NodeId arg(NodeId n, uint32_t i) const {
    return m_edgeTarget[m_argBegin[n.v] + i];
  }
  llvm::ArrayRef<NodeId> args(NodeId n) const {
    return {m_edgeTarget.data() + m_argBegin[n.v], m_arity[n.v]};
  }
  /// Uses of \p n: argument edges of live nodes plus root slots, less the
  /// edges from dying nodes (setDying; none outside that phase).
  uint32_t fanout(NodeId n) const {
    uint32_t f = m_fanout[n.v];
    if (LLVM_UNLIKELY(m_flags[n.v] & kDyingUse))
      f -= m_dyingUses.lookup(n.v);
    return f;
  }
  /// Uses of \p n, those of dying nodes included.
  uint32_t fanoutAll(NodeId n) const { return m_fanout[n.v]; }
  /// True: \p n is dying (setDying).
  bool dying(NodeId n) const { return m_flags[n.v] & kDying; }
  /// True: \p n is dying and stays so while it lives (setDying: pinned).
  bool dyingPinned(NodeId n) const {
    return (m_flags[n.v] & kDying) && m_dyingPinned.count(n.v);
  }
  /// The term key of \p n: a 64-bit hash of n's term, computed bottom-up
  /// from the operator, the sort (not of Atom / Opaque), the parameter (a
  /// numeral's value as written), the identity of a leaf or foreign operator
  /// (setLeafNames: a text independent of creation order) and the
  /// arguments' term keys. Never 0. Cached per node; a patch of an argument
  /// edge marks the user and its users stale, and the next call recomputes
  /// the stale part of the cone (docs/design/Arena.md, "Structural order
  /// keys").
  uint64_t termKey(NodeId n) const {
    const uint64_t k = m_termKey[n.v];
    return LLVM_LIKELY(k != 0) ? k : computeTermKey(n.v);
  }
  /// True: \p n's term key is cached (termKey reads it without a walk).
  bool termKeyCached(NodeId n) const { return m_termKey[n.v] != 0; }
  /// Drop the cached term keys of \p ns, a set that holds every user of
  /// each of its nodes whose key is cached (the cache stays closed under
  /// arguments). A reader of keys ahead of the frontier (the walk of
  /// PortScheduler::Ties::Walk) restores the cache with it, so later
  /// patches below do not report the cones it read as stale.
  void forgetTermKeys(llvm::ArrayRef<NodeId> ns) const;
  /// The term order: < 0, 0, > 0 as a's term is below, equal to or above
  /// b's. A total order on terms, lexicographic on the top kLexDepth + 1
  /// levels (operator, sort, parameter, leaf identity, arity; then the
  /// arguments left to right), below them by term key (on a tie, a collision
  /// or one term, the same comparison all the way down). 0 iff the terms are
  /// equal (congruent nodes that hashcons has not merged yet, or a == b).
  /// The top decides many comparisons (operators, leaf names), so a rewrite
  /// deep below an AC node changes its arguments' order less often than a
  /// pure hash order would (docs/design/Arena.md, "Structural order keys").
  int termCompare(NodeId a, NodeId b) const;
  /// Argument levels compared lexicographically before the term keys
  /// decide (0: the node's own operator, sort, parameter and leaf identity
  /// only). Untuned: deeper levels made fewer re-sorts but slower
  /// comparisons (docs/design/Arena.md, "Structural order keys").
  static constexpr unsigned kLexDepth = 0;
  /// The order rules use: the term order, then the node id between two nodes
  /// of one term (they export to one Expr). A strict total order on nodes.
  bool termLess(NodeId a, NodeId b) const {
    if (a == b)
      return false;
    const int c = termCompare(a, b);
    return c != 0 ? c < 0 : a.v < b.v;
  }
  /// The term key and the shallow part of termCompare (operator, sort,
  /// parameter, arity) of a term that is not a node (a dry run's planned
  /// node, docs/design/Arena.md, "Dry-run estimators"), given its
  /// arguments' term keys; not of Atom, Opaque or Num (false: unsupported).
  static bool termKeyOfParts(Op op, Sort s, uint64_t param,
                             llvm::ArrayRef<uint64_t> argKeys, uint64_t &key);
  /// shallowCompare of such a term against node \p b (< 0, 0, > 0)
  int shallowCompareParts(Op op, Sort s, uint64_t param, uint32_t arity,
                          NodeId b) const;
  /// The client's names of leaves and foreign operators, the identity term
  /// keys use for Atom and Opaque (LogNames::leafIdentity). Without one (or
  /// before the first call), the identity is the client key itself. Set it
  /// before the first termKey.
  void setLeafNames(const LogNames *n) { m_leafNames = n; }
  /// The rank of \p n: 0 for a leaf, above the rank of every argument. Exact
  /// (1 + the largest argument rank) when made; a patch raises a user's rank
  /// when its new argument needs it and never lowers one, so it is an upper
  /// bound of the depth afterwards. replace uses it as its cycle guard.
  uint32_t rank(NodeId n) const { return m_rank[n.v]; }
  /// Bumped by every edge patch (replace, hashcons merges): an export memo
  /// of an earlier epoch may name stale Expr.
  uint64_t epoch() const { return m_epoch; }
  /// Cone tracking for caches of a function of a node's cone (the rule
  /// engine's probe cache, docs/design/Arena.md, "Dry-run estimators"): \p n
  /// is cone-clean if no argument edge in its cone was patched (replace,
  /// hashcons merges) since cleanCone(n). A new node is not clean. A patch
  /// marks the patched user and every user above it (the walk stops at a
  /// node that is not clean: its users are not either, since cleanCone
  /// cleans a node only after its arguments). Fanouts, other nodes' users
  /// and the existence of nodes outside the cone are not tracked.
  bool coneClean(NodeId n) const { return !m_coneDirty[n.v]; }
  /// cleans \p n and the part of its cone that is not clean; \p cleaned, if
  /// given, receives the nodes it cleans. Cleaning a node below \p n also
  /// makes it clean for a cache entry of its own made before the patch
  /// that marked it: such an entry is stale (the caller drops it)
  void cleanCone(NodeId n, llvm::SmallVectorImpl<NodeId> *cleaned = nullptr);

  unsigned extractHi(NodeId n) const { return unsigned(m_param[n.v] >> 32); }
  unsigned extractLo(NodeId n) const { return unsigned(m_param[n.v]); }
  /// A numeral's value as written (not reduced mod 2^w; Expr keeps what it
  /// was given, and the round trip keeps it too). The meaning is v mod 2^w.
  mpz_class numValue(NodeId n) const;
  /// The value of a numeral that is stored inline (fits in 64 bits, >= 0).
  bool numSmall(NodeId n, uint64_t &v) const {
    if (m_flags[n.v] & kWideNum)
      return false;
    v = m_param[n.v];
    return true;
  }

  /// The users of \p n, one entry per edge: (user, argument slot).
  class UseIterator {
    const Arena *A;
    uint32_t e;

  public:
    UseIterator(const Arena *a, uint32_t edge) : A(a), e(edge) {}
    std::pair<NodeId, uint32_t> operator*() const {
      NodeId u = A->m_edgeUser[e];
      return {u, e - A->m_argBegin[u.v]};
    }
    UseIterator &operator++() {
      e = A->m_useNext[e];
      return *this;
    }
    bool operator!=(const UseIterator &o) const { return e != o.e; }
  };
  struct UseRange {
    UseIterator b, e;
    UseIterator begin() const { return b; }
    UseIterator end() const { return e; }
  };
  UseRange users(NodeId n) const {
    return {UseIterator(this, m_firstUse[n.v]), UseIterator(this, kNil)};
  }

  /// Roots: external uses (a query's assertions). A root counts as a use.
  unsigned addRoot(NodeId n);
  unsigned numRoots() const { return unsigned(m_roots.size()); }
  NodeId root(unsigned i) const { return m_roots[i]; }
  /// The root as first added (before any replace).
  NodeId rootAtStart(unsigned i) const { return m_rootsAtStart[i]; }

  const ArenaStats &stats() const { return m_stats; }
  /// A speculation is open.
  bool inSpeculation() const { return m_spec != nullptr; }

  /// Records the sort of an Atom or Opaque node whose sort was unknown (the
  /// bridge resolves it on demand), and of every node on its forward chain
  /// whose sort is unknown; a known sort there that differs is arena.sort.
  /// Not logged: the sort of such a node is a function of its leaf /
  /// operator and arguments, which the checker reads from the dumps.
  void setSort(NodeId n, Sort s);

  // ---- the logged primitives ----------------------------------------------
  /// A new node op(args) of sort \p s and parameter \p param (logged d).
  /// No lookup: a live node of the same structure is not reused (mkShared
  /// does that). No normalization: mk builds exactly what it is given (a
  /// smart constructor is a rule with its own e). Checks the arity, that the
  /// arguments are live, the sort of a leaf and an extract's bounds; with
  /// setParanoid(true) also, for the operators of the core, that the
  /// argument sorts fit (arguments of unknown sort pass).
  NodeId mk(Op op, Sort s, uint64_t param, llvm::ArrayRef<NodeId> args);
  /// Find-or-make: a live node of that structure if there is one (the one
  /// with the smallest id), else mk. A node with arguments is searched in
  /// the structural index (setStructIndex; built on the first such search,
  /// kept up to date by mk, kill and patches after that), which answers as
  /// the walk of the users of the argument of least fanout does
  /// (lookupByWalk); a leaf in an index of leaves, built on the first
  /// mkShared of a leaf and kept up to date by mk after that.
  NodeId mkShared(Op op, Sort s, uint64_t param, llvm::ArrayRef<NodeId> args);
  /// mk with the sort inferred from the arguments (inferSort); a sort that
  /// cannot be inferred is arena.sort.
  NodeId mkApp(Op op, llvm::ArrayRef<NodeId> args, uint64_t param = 0);
  NodeId mkAppShared(Op op, llvm::ArrayRef<NodeId> args, uint64_t param = 0);
  NodeId mkNum(const mpz_class &v, unsigned width);
  NodeId mkNumShared(const mpz_class &v, unsigned width);
  /// Find without make: the node mkShared(op, s, param, args) would return
  /// if it finds one (the live node of that structure with the smallest id;
  /// in a speculation also a tentative one), else none. Makes no node and
  /// changes nothing a term, a log or an order reads (the leaf index may be
  /// built on the first call, as mkShared builds it). The dry-run estimators
  /// of the rule engine use it (docs/design/Arena.md, "Dry-run estimators").
  NodeId lookupShared(Op op, Sort s, uint64_t param,
                      llvm::ArrayRef<NodeId> args);
  /// The reference search of a node with arguments, without the
  /// structural index: the walk of the users of the argument of least fanout
  /// (the live user of that structure that no replace forwarded, the smallest
  /// id). lookupShared answers the same; check mode compares the two.
  NodeId lookupByWalk(Op op, Sort s, uint64_t param,
                      llvm::ArrayRef<NodeId> args) const;
  /// lookupShared of the numeral mkNumShared(v, width) would find
  NodeId lookupNum(const mpz_class &v, unsigned width);
  /// true / false: shared (one node each, through the leaf index).
  NodeId mkBool(bool b) {
    return mkShared(b ? Op::True : Op::False, Sort::boolean(), 0, {});
  }
  NodeId mkExtract(unsigned hi, unsigned lo, NodeId x) {
    return mkApp(Op::Extract, {x}, (uint64_t(hi) << 32) | lo);
  }
  NodeId mkExt(Op ext, NodeId x, unsigned width) {
    return mk(ext, Sort::bv(width), 0, {x});
  }

  /// Declare a = b because of \p why (logged e); returns the fact. Every use
  /// of a (edges and roots) moves to b; a stays live with fanout 0 (collect()
  /// removes it) and forwards to b (find). Users that become structurally
  /// equal to another live node stay as they are (hashcons() merges them).
  /// If one side's sort is unknown, it takes the other's. Requires: a != b,
  /// both live, equal known sorts, every hint an earlier fact, b does not
  /// contain a (arena.cycle: O(1) when rank(b) <= rank(a), else a walk of
  /// b's cone above rank(a); a full walk under setParanoid as a cross
  /// check), no open speculation.
  FactId replace(NodeId a, NodeId b, const Reason &why);
  /// drop-def (docs/design/SolveEqs.md, "drop-def"): the root a, a node
  /// with no users, is replaced at its root slots by b = a with the
  /// definitions defs[j].first of the atoms defs[j].second replaced by
  /// true. Not an equality: no forward, one `w` step in the log. The
  /// caller checks the definitions and their polarity (the checker does
  /// too) and collects a.
  void weaken(NodeId a, NodeId b,
              llvm::ArrayRef<std::pair<NodeId, NodeId>> defs,
              const char *label);

  /// States lemma \p l (logged f): an atom over live, committed nodes, with
  /// the firing of its lemma program (hints: earlier facts, none pending).
  /// Returns the fact. Not in a speculation. The atom is the lemma
  /// program's claim; the arena checks only liveness and the hints.
  FactId stateFact(const Lemma &l);
  /// The premises the steps used so far (q lists them), in first-use order.
  llvm::ArrayRef<PremiseUse> premisesUsed() const { return m_premises; }

  /// Dying nodes, a search-only view for the size phase before drop-def
  /// (docs/design/Arena.md, "The size phase before drop-def"): the nodes
  /// \p ns (live, not tentative) are marked dying, and fanout() leaves out
  /// their argument edges from then on, as if they were gone; the edges
  /// follow patches (a dying node's argument replaced: its replacement
  /// loses the use) and kills (a killed node is no longer dying). The set
  /// is closed outside a speculation: a node that is still held but only by
  /// dying nodes is dying (its edges leave fanout() too, to any depth), and
  /// a dying node that a node not dying uses again is not, unless it is
  /// pinned (one of \p ns that a node not dying used when the set was made:
  /// the definitions' conjuncts). So fanout() > 0 says the node is in the
  /// roots' cone through nodes that are not dying (less the cone of a
  /// pinned conjunct that a node not dying uses again). Nothing else changes:
  /// the structure, the log, kill and collect read every use. \p touched,
  /// if given, receives the nodes that are not dying and lose a use (once
  /// each). One set at a time; clearDying() ends it.
  void setDying(llvm::ArrayRef<NodeId> ns, std::vector<NodeId> *touched);
  void clearDying();
  /// Dying nodes now (setDying and its closure, less those killed since).
  size_t numDying() const { return m_numDying; }

  /// Merges the live nodes of one structure (operator, sort, parameter,
  /// argument ids), to a fixpoint: the classes of congruence of the live
  /// graph. Per class the survivor is a member that no replace forwarded,
  /// else any member, the smallest id among those; every other member
  /// is absorbed: its uses (edges and roots) move to the survivor, it
  /// forwards to the survivor, and it is killed (logged x with "into" = the
  /// survivor, in class order; no e: the equality is by congruence).
  /// Returns the number of absorbed nodes; \p survivors, if given, receives
  /// the survivor of every class that absorbed a node (the nodes whose
  /// uses changed). On an arena imported from
  /// hash-consed Expr and not changed since, it absorbs nothing. Not in a
  /// speculation.
  uint32_t hashcons(std::vector<NodeId> *survivors = nullptr);

  /// The node \p n stands for now: \p n followed through the replaces and
  /// hashcons merges that forwarded it (a = b facts and congruence), or none
  /// if that chain ends at a killed node. A replace onto a forwarded node
  /// drops that node's forward (it is a representative again).
  NodeId find(NodeId n) {
    if (LLVM_LIKELY(m_forward.empty() && n.v < size()))
      return alive(n) ? n : NodeId();
    return findSlow(n);
  }

  /// Reserves room for \p nodes more node rows and \p edges argument slots
  /// in total (a hint: import of a query of known size).
  void reserve(size_t nodes, size_t edges);

  /// Removes \p n (logged x). Requires: live, fanout 0 (not a root); in a
  /// speculation, tentative (nodes that existed before it are not touched).
  void kill(NodeId n);
  /// Kills \p n if its fanout is 0, then every argument whose fanout drops
  /// to 0 (the nodes only n used: its MFFC). In a speculation: \p n must be
  /// tentative, and only tentative arguments are collected.
  void collect(NodeId n);

  // ---- speculation -------------------------------------------------------
  /// A scope in which mk makes tentative nodes: not usable by replace or as
  /// a root. commit(roots) keeps the tentative nodes reachable from \p roots
  /// and kills the rest (the dropped ones after the last kept one give their
  /// rows back); reject() (also the destructor without commit) removes every
  /// tentative node and gives its rows back: the table, the edge pool, the
  /// use lists, the indexes, the cached columns and the wide numerals are as
  /// they were when the scope opened (setTruncate), and the next nodes reuse
  /// the ids. Nodes that existed before the scope are not touched either
  /// way, so a rejected speculation leaves no trace: the log defines (d) a
  /// tentative node only when a commit keeps it, at the commit, and logs no
  /// x for a dropped one. Log ids may have gaps (dropped nodes of a commit
  /// that are not at its end). One scope at a time; a client must not keep
  /// the id of a node a speculation dropped (docs/design/Arena.md,
  /// "Speculation").
  class Speculation {
    Arena &A;
    bool m_open = true;
    std::vector<uint32_t> m_nodes; ///< tentative nodes, in creation order
    /// the table when the scope opened: rows, edges, wide numerals
    uint32_t m_rows, m_edges, m_wide;

  public:
    explicit Speculation(Arena &a);
    ~Speculation() {
      if (m_open)
        reject();
    }
    Speculation(const Speculation &) = delete;
    void commit(llvm::ArrayRef<NodeId> roots);
    void reject();
  };

  // ---- log and checks ----------------------------------------------------
  /// The log to write to (null: none; the default). Logging off costs one
  /// pointer test per primitive.
  void setLog(ArenaLog *log) { m_log = log; }
  ArenaLog *log() const { return m_log; }
  /// Logs q: the roots at start and now (closes a round).
  void logQuery();
  /// Fanout events: after this call, every node whose fanout drops to
  /// \p threshold through a kill (kill, collect, hashcons merges; not the
  /// kills that end a speculation) is appended to \p sink (null: off). A
  /// scheduler re-queues their users: a guard such as "fanout(s) = 1" may
  /// hold now (docs/design/Arena.md, "P3: BV slice").
  void setFanoutWatch(uint32_t threshold, std::vector<NodeId> *sink) {
    m_watchAt = threshold;
    m_watch = sink;
  }
  /// Term-key events: after this call, every node whose cached term key a
  /// patch makes stale (an argument edge below it moved; the node's own
  /// arguments may be the same nodes) is appended to \p sink (null: off).
  /// The order of its users' arguments may have changed: a scheduler wakes
  /// the users whose rules read the term order. A node whose key is stale
  /// already is not reported again: nothing read its key since its users
  /// were told (docs/design/Arena.md, "Structural order keys").
  void setStaleWatch(std::vector<NodeId> *sink) { m_staleWatch = sink; }
  /// Fanout changes: after this call, every node marked by watchFanout
  /// whose fanout changes outside a speculation (mk, kill, replace, a
  /// committed speculation's new uses; not the uses a rejected speculation
  /// made and dropped) is appended to \p sink (null: off), once per change.
  /// A rejected candidate whose view reads that fanout may be admitted now
  /// (docs/design/Arena.md, "Revisiting rejected candidates").
  void setFanoutChangeWatch(std::vector<NodeId> *sink) { m_fanChange = sink; }
  void watchFanout(NodeId n) { m_flags[n.v] |= kFanWatch; }
  void unwatchFanout(NodeId n) { m_flags[n.v] &= uint8_t(~kFanWatch); }
  /// Expensive checks in the primitives (mk: argument sorts; replace: b does
  /// not depend on a).
  void setParanoid(bool b) { m_paranoid = b; }
  /// Off: a speculation's dropped nodes stay as tombstones and ids are never
  /// reused (as before; tests compare). On (the default): they give their
  /// rows back (Speculation).
  void setTruncate(bool on) { m_truncateOn = on; }
  /// Tests only: the restores of a truncation skipped (mutants of the
  /// truncation test, which must find each).
  enum TruncSite : uint16_t {
    kTruncNodes = 1,     ///< the node columns
    kTruncEdges = 2,     ///< the edge pool
    kTruncUses = 4,      ///< the use lists of the nodes that stay
    kTruncIndex = 8,     ///< the structural index and its hash column
    kTruncLeaves = 16,   ///< the index of leaves
    kTruncKeys = 32,     ///< the term key and cone columns
    kTruncWide = 64,     ///< the wide numerals
    kTruncLeafIds = 128, ///< the leaf identity column
    kTruncAlive = 256,   ///< the live count
    kTruncFanouts = 512, ///< the fanouts of the nodes that stay
  };
  void dropTruncSites(uint16_t sites) { m_truncDrop = sites; }
  /// The structural index of the lookups of nodes with arguments (mkShared,
  /// lookupShared; docs/design/Arena.md, "Structural index"). On (the
  /// default): built on the first such lookup, then kept by mk, kill and
  /// the patches of replace and hashcons. Off: every lookup walks the users
  /// of an argument (as before the index; the answers are the same).
  void setStructIndex(bool on);
  /// Check mode of the index: every lookup of a node with arguments also
  /// walks (lookupByWalk), and a different answer stops the process with
  /// arena.index.
  void setCheckIndex(bool b) { m_checkIndex = b; }
  /// Slots and entries of the structural index (0, 0: not built).
  size_t indexSlots() const { return m_index.size(); }
  uint32_t indexEntries() const { return m_indexCount; }
  /// Tests only: the index maintenance sites skipped (mutants of the index
  /// fuzz, which must find each).
  enum IndexSite : uint8_t {
    kIndexSiteMk = 1,       ///< mk adds the node
    kIndexSiteKill = 2,     ///< a kill removes it
    kIndexSitePatchOut = 4, ///< a patch removes the user's old structure
    kIndexSitePatchIn = 8,  ///< and adds its new one
    kIndexSiteHash = 16,    ///< a patch updates the user's structure hash
  };
  void dropIndexSites(uint8_t sites) { m_indexDrop = sites; }

  /// The invariants of the table (tests): edges, use lists and fanouts
  /// agree, root slots are recorded, killed nodes are unreachable, no node
  /// is tentative outside a speculation, cached term keys are current, ranks
  /// grow along edges, forwards are acyclic, the graph is
  /// acyclic. Empty if all hold, else the first violation.
  std::string verify() const;
  /// Every column of the table as text (tests): two arenas print the same
  /// text if their rows, edge pool, use lists, roots, forwards, cached
  /// columns, wide numerals and indexes (as sets of entries) are the same.
  /// A rejected speculation leaves it as it was (truncation test).
  std::string state() const;

  /// The sort op(args) has, or unknown (an argument it needs is unknown, or
  /// the operator's sort is not a function of its arguments: Num, ZExt,
  /// SExt, Atom, Opaque).
  Sort inferSort(Op op, llvm::ArrayRef<NodeId> args, uint64_t param) const;
  /// inferSort over the arguments' sorts
  static Sort inferSortOf(Op op, llvm::ArrayRef<Sort> argSorts, uint64_t param);

private:
  static constexpr uint32_t kNil = ~0u;
  enum Flag : uint8_t {
    kKilled = 1,
    kTentative = 2,
    kWideNum = 4,    ///< Num: param indexes m_wide
    kFanWatch = 8,   ///< fanout changes are reported (setFanoutChangeWatch)
    kRoot = 16,      ///< a root slot holds it
    kReindex = 32,   ///< redirect: out of the structural index while patched
    kDying = 64,     ///< setDying: its argument edges leave fanout()
    kDyingUse = 128, ///< m_dyingUses has an entry (a dying node uses it)
  };
  /// a dying node's argument edge to \p t comes (+1) or goes (-1)
  void dyingUse(uint32_t t, int d);
  /// a fanout change of node \p t (outside a speculation)
  void noteFanout(uint32_t t) {
    if (LLVM_UNLIKELY(m_flags[t] & kFanWatch) && m_fanChange && !m_spec)
      m_fanChange->push_back(NodeId(t));
    if (LLVM_UNLIKELY(m_numDying != 0) && !m_spec)
      m_dyingWork.push_back(t);
  }
  /// the dying view's closure (setDying): a node that only dying nodes use
  /// becomes dying, a dying node that is not pinned and has a use again
  /// stops being dying, from the nodes whose fanout changed
  void settleDying() {
    if (LLVM_UNLIKELY(!m_dyingWork.empty()))
      settleDyingSlow();
  }
  void settleDyingSlow();
  /// the flags that are part of the structure (hash, equality)
  static constexpr uint8_t kKeyFlags = kWideNum;

  // node columns
  std::vector<Op> m_op;
  std::vector<uint8_t> m_flags;
  std::vector<uint32_t> m_sort;
  std::vector<uint64_t> m_param;
  std::vector<uint32_t> m_argBegin;
  std::vector<uint32_t> m_arity;
  std::vector<uint32_t> m_fanout;
  /// term keys (0: stale; termKey recomputes); mutable: a cache of a
  /// function of the structure
  mutable std::vector<uint64_t> m_termKey;
  std::vector<uint32_t> m_rank; ///< > the rank of every argument
  /// 1: not cone-clean (coneClean); a patch marks the users above it
  std::vector<uint8_t> m_coneDirty;
  std::vector<uint32_t> m_firstUse;
  // edge columns (the argument pool): edge e is argument e - argBegin[user]
  std::vector<NodeId> m_edgeTarget;
  std::vector<NodeId> m_edgeUser;
  std::vector<uint32_t> m_useNext, m_usePrev;
  // wide numerals (interned: equal values share an index)
  std::vector<mpz_class> m_wide;
  std::unordered_multimap<size_t, uint32_t> m_wideIndex;
  // roots
  std::vector<NodeId> m_roots, m_rootsAtStart;
  /// node -> the root slots that hold it (a redirect moves exactly these)
  llvm::DenseMap<uint32_t, llvm::SmallVector<uint32_t, 1>> m_rootSlots;
  // forwards: a replaced or absorbed node -> what replaced it (find)
  llvm::DenseMap<uint32_t, uint32_t> m_forward;
  // the leaf index of mkShared: (param, op | key flags | key sort) -> nodes;
  // built on demand, then maintained by mkRaw
  // (every live leaf of the key; a kill removes it, so a lookup never meets
  // a stale entry)
  llvm::DenseMap<std::pair<uint64_t, uint64_t>, llvm::SmallVector<uint32_t, 1>>
      m_leaves;
  bool m_leavesBuilt = false;
  // the structural index of the nodes with arguments (findShared): open
  // addressing with linear probing; a slot holds a live node and the 32-bit
  // hash of its current structure (kNil: empty). Every live node with
  // arguments has one slot; forwarded nodes too (a lookup skips them, as
  // the walk does). Built on the first lookup of a node with arguments.
  struct IndexSlot {
    uint32_t node, hash;
  };
  /// the largest load of m_index (untuned; docs/design/Arena.md,
  /// "Structural index")
  static constexpr size_t kIndexLoadNum = 3, kIndexLoadDen = 4;
  std::vector<IndexSlot> m_index;
  /// per node (once the index is built): the hash of its current structure
  /// (0 for a leaf), kept by mk and patches, so that a patch and a kill
  /// find a node's slot without hashing its arguments
  std::vector<uint32_t> m_structHash;
  uint32_t m_indexCount = 0;
  bool m_indexBuilt = false;
  bool m_indexOn = true;
  bool m_checkIndex = false;
  uint8_t m_indexDrop = 0; ///< tests: IndexSite mutants

  uint32_t m_alive = 0;
  uint64_t m_epoch = 0; ///< bumped by every edge patch (replace, hashcons)
  // leaf identities of term keys: (op, client key) -> index
  const LogNames *m_leafNames = nullptr;
  mutable llvm::DenseMap<std::pair<uint64_t, uint64_t>, uint32_t> m_leafIdIndex;
  mutable std::vector<std::string> m_leafIdText;
  mutable std::vector<uint64_t> m_leafIdHash;
  mutable std::vector<uint64_t> m_leafIdKey; ///< the client key
  /// identity index -> its place in the order of (text, client key), for
  /// the identities known when it was computed (recomputed when one more is
  /// met: leaves come from import, so that is rare once rules run)
  mutable std::vector<uint32_t> m_leafIdRank;
  uint32_t leafRank(uint32_t id) const;
  /// node -> its leaf identity index (Atom / Opaque; kNil: not looked up)
  mutable std::vector<uint32_t> m_leafIdOf;
  uint32_t leafIdOfNode(uint32_t n) const {
    if (n >= m_leafIdOf.size())
      m_leafIdOf.resize(size(), kNil);
    uint32_t &i = m_leafIdOf[n];
    if (i == kNil)
      i = leafId(m_op[n], m_param[n]);
    return i;
  }
  uint32_t m_nextFact = 0;
  std::vector<PremiseUse> m_premises; ///< premises used (stateFact, replace)
  void notePremises(llvm::ArrayRef<PremiseUse> p);
  void checkHints(llvm::ArrayRef<FactId> hints, uint32_t at) const;
  ArenaStats m_stats;
  ArenaLog *m_log = nullptr;
  bool m_paranoid = false;
  std::vector<uint32_t> *m_spec = nullptr; ///< tentative nodes of the scope
  std::vector<NodeId> *m_watch = nullptr;  ///< fanout events (setFanoutWatch)
  std::vector<NodeId> *m_staleWatch = nullptr; ///< term-key events
  std::vector<NodeId> *m_fanChange = nullptr;  ///< setFanoutChangeWatch
  uint32_t m_watchAt = 1;
  /// node -> its edges from dying nodes (setDying)
  llvm::DenseMap<uint32_t, uint32_t> m_dyingUses;
  size_t m_numDying = 0;
  /// the dying nodes setDying found in use by a node that is not dying (the
  /// definitions' conjuncts): they stay dying while they live
  llvm::DenseSet<uint32_t> m_dyingPinned;
  /// nodes whose fanout changed since the last settleDying
  std::vector<uint32_t> m_dyingWork;

  bool sameKey(uint32_t n, Op op, uint32_t sort, uint64_t param,
               uint8_t keyFlags, llvm::ArrayRef<NodeId> args) const;
  /// the sort as part of the structure: not for Atom (its key fixes it) and
  /// Opaque (a function of the operator and the arguments), whose sort may
  /// be resolved later (setSort)
  static uint32_t keySort(Op op, uint32_t sort) {
    return op == Op::Opaque || op == Op::Atom ? Sort::kUnknown : sort;
  }
  static std::pair<uint64_t, uint64_t>
  leafKey(Op op, uint32_t sort, uint64_t param, uint8_t keyFlags) {
    return {param, uint64_t(op) | (uint64_t(keyFlags) << 8) |
                       (uint64_t(keySort(op, sort)) << 32)};
  }

  NodeId mkRaw(Op op, Sort s, uint64_t param, uint8_t keyFlags,
               llvm::ArrayRef<NodeId> args);
  NodeId mkSharedRaw(Op op, Sort s, uint64_t param, uint8_t keyFlags,
                     llvm::ArrayRef<NodeId> args);
  /// the search of mkSharedRaw: the node it would return, or none
  NodeId findShared(Op op, Sort s, uint64_t param, uint8_t keyFlags,
                    llvm::ArrayRef<NodeId> args);
  /// the parameter and key flags of the numeral v (wide: its m_wide index,
  /// interned if \p intern, else none if it is not there)
  bool numKey(const mpz_class &v, bool intern, uint64_t &param, uint8_t &flags);
  NodeId mkNumMode(const mpz_class &v, unsigned width, bool shared);
  void buildLeafIndex();
  /// the structural index (m_index)
  static uint32_t structHash(Op op, uint32_t keySort, uint64_t param,
                             uint8_t keyFlags, llvm::ArrayRef<NodeId> args);
  uint32_t structHashOf(uint32_t n) const;
  /// the term of argument slot \p i holding node \p a in structHash
  static uint32_t argHash(uint32_t i, uint32_t a);
  void buildStructIndex();
  void indexInsert(uint32_t n, uint32_t hash);
  void indexErase(uint32_t n);
  void indexGrow(size_t slots);
  NodeId indexFind(Op op, uint32_t keySort, uint64_t param, uint8_t keyFlags,
                   llvm::ArrayRef<NodeId> args) const;
  /// "" or what is wrong with the structural index (verify)
  std::string verifyIndex() const;
  void checkMk(Op op, Sort s, llvm::ArrayRef<NodeId> args) const;
  void linkEdge(uint32_t e, uint32_t target);
  void unlinkEdge(uint32_t e);
  /// kills n (logged x; \p into: the survivor n is merged into, if any)
  void killRaw(uint32_t n, uint32_t into = kNil);
  /// moves every use of \p from (edges, root slots) to \p to
  void redirect(uint32_t from, uint32_t to,
                llvm::SmallVectorImpl<uint32_t> &raise);
  NodeId findSlow(NodeId n);
  /// records that \p from now stands for \p to (find)
  void forward(uint32_t from, uint32_t to);
  bool reaches(uint32_t from, uint32_t target) const;
  /// b's cone holds a: a walk of the nodes ranked above a only
  bool reachesByRank(uint32_t b, uint32_t a) const;
  /// restores rank(user) > rank(arg) above the users in \p work
  void raiseRanks(llvm::SmallVectorImpl<uint32_t> &work);
  /// commit: the tentative nodes reachable from \p roots become permanent
  void keepReachable(llvm::ArrayRef<NodeId> roots);
  uint64_t computeTermKey(uint32_t n) const;
  uint64_t nodeTermHash(uint32_t n) const;
  /// index of the identity of a leaf / foreign operator (op, client key)
  uint32_t leafId(Op op, uint64_t key) const;
  /// termCompare below kLexDepth: by term key, then on a tie the structure
  /// (a collision or one term), all the way down
  int hashCompare(uint32_t a, uint32_t b) const;
  int lexCompare(uint32_t a, uint32_t b, unsigned depth) const;
  /// shallow part of termCompare: everything but the arguments' terms
  int shallowCompare(uint32_t a, uint32_t b) const;
  /// marks \p u and every user above it stale (stops at stale nodes: their
  /// users are stale already)
  void markStale(uint32_t u);
  /// marks \p u and every user above it not cone-clean (stops at nodes
  /// that are not)
  void markConeDirty(uint32_t u);
  void endSpeculation(std::vector<uint32_t> &nodes);
  /// gives the rows from \p rows (edges from \p edges, wide numerals from
  /// \p wide) back: every node there is a dropped tentative one, killed
  void truncate(uint32_t rows, uint32_t edges, uint32_t wide);
  bool m_truncateOn = true;
  uint16_t m_truncDrop = 0; ///< tests: TruncSite mutants

  friend class ArenaLog;
  class LogNames;
};

/// Stops the process: `error: [arena.<kind>] <msg> node=<n>`. Out of line, a
/// stable breakpoint.
[[noreturn]] void fatalArena(const char *kind, const std::string &msg,
                             uint32_t node = NodeId::kNone);

} // namespace arena
} // namespace expr
