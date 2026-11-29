// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#pragma once
// The arena: a mutable, transient term DAG for bit-vector and Boolean
// rewriting with a certificate log (docs/design/Arena.md, "Arena core").
//
// Nodes live in a struct-of-arrays table indexed by NodeId (u32). Ids are
// never reused: a killed node stays a tombstone, so every id names one term
// for the life of the arena and of its log. The core knows nothing of Expr;
// ExprBridge.hh imports and exports.
//
// Mutation goes through three logged primitives (ArenaLog.hh):
//   mk(...)              d  a node (or the live node of that structure)
//   replace(a, b, why)   e  the fact a = b; every use of a is patched to b
//   kill(n)              x  n leaves the arena
// replace takes a Reason, which has no default: a replace without a rule
// does not compile. Patching a user's edge after a replace logs nothing;
// a user that becomes structurally equal to a live node is merged into it
// and killed (one x, no e): see "Patch invariant" in the design note.
//
// Structural hashing is always on for live nodes: no two live nodes have the
// same operator, sort, parameter and argument ids. Arguments are ordered
// (AC operators are n-ary but not sorted here; ordering is a rule).
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Support/Compiler.h"

#include "sea/Expr/ExprGmp.hh"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace expr {
namespace arena {

class ArenaLog;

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

/// Why a replace holds: a rule and the facts it rests on. No default
/// constructor: Arena::replace cannot be called without one.
class Reason {
  Rule m_rule;
  llvm::SmallVector<FactId, 2> m_hints;

public:
  Reason() = delete;
  explicit Reason(Rule r) : m_rule(r) {}
  Reason(Rule r, llvm::ArrayRef<FactId> hints)
      : m_rule(r), m_hints(hints.begin(), hints.end()) {}
  const Rule &rule() const { return m_rule; }
  llvm::ArrayRef<FactId> hints() const { return m_hints; }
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
  uint64_t made = 0; ///< nodes created by mk
  uint64_t hits = 0; ///< mk calls answered by a live node
  uint64_t replaces = 0;
  uint64_t patches = 0; ///< edges and root slots moved by replace / merge
  uint64_t merges = 0;  ///< users merged into an equal live node
  uint64_t kills = 0;
};

/// The arena. Single-threaded. Every precondition is checked (Release too);
/// a violation is a bug in the caller and stops the process with
/// `error: [arena.<kind>]` (fatalArena).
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
  /// Uses of \p n: argument edges of live nodes plus root slots.
  uint32_t fanout(NodeId n) const { return m_fanout[n.v]; }
  /// The order key (kNoKey for a tentative node). Keys are given in creation
  /// order outside a speculation and at commit inside one, never reused.
  uint32_t orderKey(NodeId n) const { return m_orderKey[n.v]; }
  static constexpr uint32_t kNoKey = ~0u;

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
  /// bridge resolves it on demand). Not logged: the sort of such a node is a
  /// function of its leaf / operator and arguments.
  void setSort(NodeId n, Sort s);

  // ---- the logged primitives ----------------------------------------------
  /// The node op(args) of sort \p s and parameter \p param: the live node of
  /// that structure, else a new one (logged d). No normalization: mk builds
  /// exactly what it is given (a smart constructor is a rule with its own e).
  /// Checks the arity, that the arguments are live, and for the operators of
  /// the core that the argument sorts fit (arguments of unknown sort pass).
  NodeId mk(Op op, Sort s, uint64_t param, llvm::ArrayRef<NodeId> args);
  /// mk with the sort inferred from the arguments (inferSort); a sort that
  /// cannot be inferred is arena.sort.
  NodeId mkApp(Op op, llvm::ArrayRef<NodeId> args, uint64_t param = 0);
  NodeId mkNum(const mpz_class &v, unsigned width);
  NodeId mkBool(bool b) {
    return mk(b ? Op::True : Op::False, Sort::boolean(), 0, {});
  }
  NodeId mkExtract(unsigned hi, unsigned lo, NodeId x) {
    return mkApp(Op::Extract, {x}, (uint64_t(hi) << 32) | lo);
  }
  NodeId mkExt(Op ext, NodeId x, unsigned width) {
    return mk(ext, Sort::bv(width), 0, {x});
  }

  /// Declare a = b because of \p why (logged e); returns the fact. Every use
  /// of a (edges and roots) moves to b; a stays live with fanout 0 (collect()
  /// removes it). Users that become equal to a live node are merged into it
  /// and killed (logged x). Requires: a != b, both live, equal known sorts,
  /// b does not depend on a (checked with setParanoid), no open speculation.
  FactId replace(NodeId a, NodeId b, const Reason &why);

  /// Removes \p n (logged x). Requires: live, fanout 0 (not a root).
  void kill(NodeId n);
  /// Kills \p n if its fanout is 0, then every argument whose fanout drops
  /// to 0 (the nodes only n used: its MFFC).
  void collect(NodeId n);

  // ---- speculation -------------------------------------------------------
  /// A scope in which mk makes tentative nodes: no order key, not usable by
  /// replace or as a root. commit(roots) keeps the tentative nodes reachable
  /// from \p roots (order keys in post-order from them) and kills the rest;
  /// reject() (also the destructor without commit) kills every tentative
  /// node. Nodes that existed before the scope are not touched either way,
  /// so a rejected speculation leaves no trace but its d / x steps (and the
  /// ids it used). One scope at a time.
  class Speculation {
    Arena &A;
    bool m_open = true;
    std::vector<uint32_t> m_nodes; ///< tentative nodes, in creation order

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
  /// Expensive checks in the primitives (replace: b does not depend on a).
  void setParanoid(bool b) { m_paranoid = b; }

  /// The invariants of the table (tests): every live node is in the hash
  /// table once under its current structure, no two live nodes are equal,
  /// edges, use lists and fanouts agree, killed nodes are unreachable, order
  /// keys of committed nodes are distinct, the graph is acyclic. Empty if all
  /// hold, else the first violation.
  std::string verify() const;

  /// The sort op(args) has, or unknown (an argument it needs is unknown, or
  /// the operator's sort is not a function of its arguments: Num, ZExt,
  /// SExt, Atom, Opaque).
  Sort inferSort(Op op, llvm::ArrayRef<NodeId> args, uint64_t param) const;

private:
  static constexpr uint32_t kNil = ~0u;
  enum Flag : uint8_t {
    kKilled = 1,
    kTentative = 2,
    kWideNum = 4, ///< Num: param indexes m_wide
    kPending = 8, ///< out of the hash table during a replace
    kRoot = 16,   ///< a root slot holds it
  };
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
  std::vector<uint32_t> m_orderKey;
  std::vector<uint32_t> m_hash;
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
  llvm::DenseMap<uint32_t, uint32_t> m_rootRefs;
  // hash table of live nodes (open addressing, linear probing)
  std::vector<uint32_t> m_table;
  uint32_t m_tableUsed = 0; ///< live entries + tombstones
  static constexpr uint32_t kEmpty = ~0u, kTomb = ~0u - 1;

  uint32_t m_alive = 0;
  uint32_t m_nextKey = 0;
  uint32_t m_nextFact = 0;
  ArenaStats m_stats;
  ArenaLog *m_log = nullptr;
  bool m_paranoid = false;
  std::vector<uint32_t> *m_spec = nullptr; ///< tentative nodes of the scope

  uint32_t hashOf(Op op, uint32_t sort, uint64_t param, uint8_t keyFlags,
                  llvm::ArrayRef<NodeId> args) const;
  uint32_t hashNode(uint32_t n) const;
  bool sameKey(uint32_t n, Op op, uint32_t sort, uint64_t param,
               uint8_t keyFlags, llvm::ArrayRef<NodeId> args) const;
  /// the live node with this structure, or kNil; \p slot gets the insertion
  /// slot (first tombstone or the empty slot ending the probe)
  uint32_t tableFind(uint32_t h, Op op, uint32_t sort, uint64_t param,
                     uint8_t keyFlags, llvm::ArrayRef<NodeId> args,
                     uint32_t &slot) const;
  void tableInsertAt(uint32_t slot, uint32_t n);
  void tableRemove(uint32_t n);
  void tableGrow();
  /// the sort as part of the structure: not for Atom (its key fixes it) and
  /// Opaque (a function of the operator and the arguments), whose sort may
  /// be resolved later (setSort)
  static uint32_t keySort(Op op, uint32_t sort) {
    return op == Op::Opaque || op == Op::Atom ? Sort::kUnknown : sort;
  }

  NodeId mkRaw(Op op, Sort s, uint64_t param, uint8_t keyFlags,
               llvm::ArrayRef<NodeId> args);
  void checkMk(Op op, Sort s, llvm::ArrayRef<NodeId> args) const;
  void linkEdge(uint32_t e, uint32_t target);
  void unlinkEdge(uint32_t e);
  void killRaw(uint32_t n, bool inTable);
  void redirect(uint32_t from, uint32_t to, std::vector<uint32_t> &pending);
  bool reaches(uint32_t from, uint32_t target) const;
  void assignKeys(llvm::ArrayRef<NodeId> roots);
  void endSpeculation(std::vector<uint32_t> &nodes);

  friend class ArenaLog;
};

/// Stops the process: `error: [arena.<kind>] <msg> node=<n>`. Out of line, a
/// stable breakpoint.
[[noreturn]] void fatalArena(const char *kind, const std::string &msg,
                             uint32_t node = NodeId::kNone);

} // namespace arena
} // namespace expr
