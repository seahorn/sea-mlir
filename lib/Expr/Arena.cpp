// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- Arena.cpp - the arena core and its log -----------------------------===//
//
// docs/design/Arena.md, "Arena core". Include/sea/Expr/Arena/Arena.hh has
// the contract of each primitive.
//
//===----------------------------------------------------------------------===//

#include "sea/Expr/Arena/Arena.hh"
#include "sea/Expr/Arena/ArenaLog.hh"

#include "llvm/ADT/DenseSet.h"
#include "llvm/Support/JSON.h"
#include "llvm/Support/raw_ostream.h"

#include <cstdlib>

namespace expr {
namespace arena {

namespace {
constexpr uint32_t V = OpInfo::kVariadic;
// in the order of Op
const OpInfo kOps[] = {
    {"atom", 0, 0, false},        {"num", 0, 0, false},
    {"true", 0, 0, false},        {"false", 0, 0, false},
    {"opaque", 0, V, false},      {"not", 1, 1, false},
    {"and", 1, V, true},          {"or", 1, V, true},
    {"xor", 1, V, true},          {"=>", 2, 2, false},
    {"iff", 2, 2, false},         {"ite", 3, 3, false},
    {"=", 2, 2, false},           {"distinct", 2, 2, false},
    {"bvnot", 1, 1, false},       {"bvneg", 1, 1, false},
    {"bvadd", 1, V, true},        {"bvsub", 2, 2, false},
    {"bvmul", 1, V, true},        {"bvand", 1, V, true},
    {"bvor", 1, V, true},         {"bvxor", 1, V, true},
    {"bvudiv", 2, 2, false},      {"bvsdiv", 2, 2, false},
    {"bvurem", 2, 2, false},      {"bvsrem", 2, 2, false},
    {"bvsmod", 2, 2, false},      {"bvshl", 2, 2, false},
    {"bvlshr", 2, 2, false},      {"bvashr", 2, 2, false},
    {"concat", 1, V, false},      {"extract", 1, 1, false},
    {"zero_extend", 1, 1, false}, {"sign_extend", 1, 1, false},
    {"bvult", 2, 2, false},       {"bvule", 2, 2, false},
    {"bvugt", 2, 2, false},       {"bvuge", 2, 2, false},
    {"bvslt", 2, 2, false},       {"bvsle", 2, 2, false},
    {"bvsgt", 2, 2, false},       {"bvsge", 2, 2, false},
};
static_assert(sizeof(kOps) / sizeof(kOps[0]) == size_t(Op::NumOps),
              "kOps must list every Op in order");

enum class Shape {
  Leaf,    // Atom, Num, True, False
  Foreign, // Opaque
  BoolOp,  // Bool -> Bool
  Ite,
  Equality,
  BvSame, // bv(w)^n -> bv(w)
  BvCmp,  // bv(w)^2 -> Bool
  Concat,
  Extract,
  Ext,
};

Shape shapeOf(Op op) {
  switch (op) {
  case Op::Atom:
  case Op::Num:
  case Op::True:
  case Op::False:
    return Shape::Leaf;
  case Op::Opaque:
    return Shape::Foreign;
  case Op::Not:
  case Op::And:
  case Op::Or:
  case Op::Xor:
  case Op::Implies:
  case Op::Iff:
    return Shape::BoolOp;
  case Op::Ite:
    return Shape::Ite;
  case Op::Eq:
  case Op::Neq:
    return Shape::Equality;
  case Op::Concat:
    return Shape::Concat;
  case Op::Extract:
    return Shape::Extract;
  case Op::ZExt:
  case Op::SExt:
    return Shape::Ext;
  case Op::BUlt:
  case Op::BUle:
  case Op::BUgt:
  case Op::BUge:
  case Op::BSlt:
  case Op::BSle:
  case Op::BSgt:
  case Op::BSge:
    return Shape::BvCmp;
  default:
    return Shape::BvSame;
  }
}

inline uint64_t mix(uint64_t h, uint64_t v) {
  h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
  h *= 0xff51afd7ed558ccdULL;
  return h ^ (h >> 33);
}

size_t mpzHash(const mpz_class &v) {
  mpz_srcptr z = v.get_mpz_t();
  uint64_t h = uint64_t(mpz_sgn(z) + 1);
  for (size_t i = 0, n = mpz_size(z); i < n; ++i)
    h = mix(h, mpz_getlimbn(z, i));
  return size_t(h);
}
} // namespace

const OpInfo &opInfo(Op op) { return kOps[size_t(op)]; }

std::string Sort::str() const {
  if (isBool())
    return "bool";
  if (raw == kOther)
    return "other";
  if (raw == kUnknown)
    return "?";
  return "bv" + std::to_string(raw);
}

void fatalArena(const char *kind, const std::string &msg, uint32_t node) {
  llvm::errs() << "error: [arena." << kind << "] " << msg;
  if (node != NodeId::kNone)
    llvm::errs() << " node=" << node;
  llvm::errs() << "\n";
  llvm::errs().flush();
  std::abort();
}

Arena::Arena() { m_table.assign(64, kEmpty); }
Arena::~Arena() = default;

//===----------------------------------------------------------------------===//
// hashing
//===----------------------------------------------------------------------===//

uint32_t Arena::hashOf(Op op, uint32_t sort, uint64_t param, uint8_t keyFlags,
                       llvm::ArrayRef<NodeId> args) const {
  uint64_t h = mix(uint64_t(op) | (uint64_t(keyFlags) << 8), sort);
  h = mix(h, param);
  for (NodeId a : args)
    h = mix(h, a.v);
  return uint32_t(h ^ (h >> 32));
}

uint32_t Arena::hashNode(uint32_t n) const {
  return hashOf(m_op[n], keySort(m_op[n], m_sort[n]), m_param[n],
                m_flags[n] & kKeyFlags, args(NodeId(n)));
}

bool Arena::sameKey(uint32_t n, Op op, uint32_t sort, uint64_t param,
                    uint8_t keyFlags, llvm::ArrayRef<NodeId> as) const {
  if (m_op[n] != op || keySort(m_op[n], m_sort[n]) != sort ||
      m_param[n] != param || (m_flags[n] & kKeyFlags) != keyFlags ||
      m_arity[n] != as.size())
    return false;
  const NodeId *mine = m_edgeTarget.data() + m_argBegin[n];
  for (size_t i = 0; i < as.size(); ++i)
    if (mine[i] != as[i])
      return false;
  return true;
}

uint32_t Arena::tableFind(uint32_t h, Op op, uint32_t sort, uint64_t param,
                          uint8_t keyFlags, llvm::ArrayRef<NodeId> as,
                          uint32_t &slot) const {
  const uint32_t mask = uint32_t(m_table.size()) - 1;
  uint32_t i = h & mask, tomb = kNil;
  while (true) {
    uint32_t s = m_table[i];
    if (s == kEmpty) {
      slot = tomb != kNil ? tomb : i;
      return kNil;
    }
    if (s == kTomb) {
      if (tomb == kNil)
        tomb = i;
    } else if (m_hash[s] == h && sameKey(s, op, sort, param, keyFlags, as)) {
      slot = i;
      return s;
    }
    i = (i + 1) & mask;
  }
}

void Arena::tableInsertAt(uint32_t slot, uint32_t n) {
  if (m_table[slot] == kEmpty)
    ++m_tableUsed;
  m_table[slot] = n;
}

void Arena::tableRemove(uint32_t n) {
  const uint32_t mask = uint32_t(m_table.size()) - 1;
  uint32_t i = m_hash[n] & mask;
  while (m_table[i] != n) {
    if (m_table[i] == kEmpty)
      fatalArena("table", "a live node is missing from the hash table", n);
    i = (i + 1) & mask;
  }
  m_table[i] = kTomb;
}

void Arena::tableGrow() {
  uint32_t live = 0;
  for (uint32_t s : m_table)
    if (s != kEmpty && s != kTomb)
      ++live;
  size_t cap = m_table.size();
  while (size_t(live) * 4 >= cap)
    cap *= 2;
  std::vector<uint32_t> old(cap, kEmpty);
  old.swap(m_table);
  const uint32_t mask = uint32_t(cap) - 1;
  for (uint32_t s : old) {
    if (s == kEmpty || s == kTomb)
      continue;
    uint32_t i = m_hash[s] & mask;
    while (m_table[i] != kEmpty)
      i = (i + 1) & mask;
    m_table[i] = s;
  }
  m_tableUsed = live;
}

//===----------------------------------------------------------------------===//
// use lists
//===----------------------------------------------------------------------===//

void Arena::linkEdge(uint32_t e, uint32_t t) {
  m_usePrev[e] = kNil;
  m_useNext[e] = m_firstUse[t];
  if (m_firstUse[t] != kNil)
    m_usePrev[m_firstUse[t]] = e;
  m_firstUse[t] = e;
}

void Arena::unlinkEdge(uint32_t e) {
  uint32_t t = m_edgeTarget[e].v, p = m_usePrev[e], nx = m_useNext[e];
  if (p != kNil)
    m_useNext[p] = nx;
  else
    m_firstUse[t] = nx;
  if (nx != kNil)
    m_usePrev[nx] = p;
}

//===----------------------------------------------------------------------===//
// sorts
//===----------------------------------------------------------------------===//

Sort Arena::inferSort(Op op, llvm::ArrayRef<NodeId> as, uint64_t param) const {
  switch (shapeOf(op)) {
  case Shape::Leaf:
    if (op == Op::True || op == Op::False)
      return Sort::boolean();
    return Sort::unknown();
  case Shape::Foreign:
  case Shape::Ext:
    return Sort::unknown();
  case Shape::BoolOp:
  case Shape::Equality:
  case Shape::BvCmp:
    return Sort::boolean();
  case Shape::Ite:
    if (as.size() != 3)
      return Sort::unknown();
    return sort(as[1]).known() ? sort(as[1]) : sort(as[2]);
  case Shape::BvSame:
    for (NodeId a : as)
      if (sort(a).known())
        return sort(a);
    return Sort::unknown();
  case Shape::Concat: {
    uint64_t w = 0;
    for (NodeId a : as) {
      if (!sort(a).isBv())
        return Sort::unknown();
      w += sort(a).width();
    }
    return w && w < Sort::kOther ? Sort::bv(uint32_t(w)) : Sort::unknown();
  }
  case Shape::Extract: {
    unsigned hi = unsigned(param >> 32), lo = unsigned(param);
    return hi >= lo ? Sort::bv(hi - lo + 1) : Sort::unknown();
  }
  }
  return Sort::unknown();
}

void Arena::checkMk(Op op, Sort s, llvm::ArrayRef<NodeId> as) const {
  if (op >= Op::NumOps)
    fatalArena("op", "mk: not an operator");
  const OpInfo &info = opInfo(op);
  if (as.size() < info.minArity ||
      (info.maxArity != OpInfo::kVariadic && as.size() > info.maxArity))
    fatalArena("arity", std::string("mk: ") + info.name + " with " +
                            std::to_string(as.size()) + " arguments");
  for (NodeId a : as) {
    if (a.v >= size() || !alive(a))
      fatalArena("dead-arg",
                 std::string("mk: ") + info.name +
                     " of a killed or unknown node",
                 a.v);
    if (!m_spec && tentative(a))
      fatalArena("tentative-arg",
                 "mk: a tentative node outside its speculation", a.v);
  }
  auto bad = [&](const char *why) {
    fatalArena("sort", std::string("mk: ") + info.name + ": " + why);
  };
  auto isBoolOrUnknown = [&](NodeId a) {
    return !sort(a).known() || sort(a).isBool();
  };
  auto fits = [&](NodeId a, Sort want) {
    return !sort(a).known() || sort(a) == want;
  };
  switch (shapeOf(op)) {
  case Shape::Leaf:
    if (op == Op::Num && !s.isBv())
      bad("a numeral needs a bit-vector sort");
    if ((op == Op::True || op == Op::False) && !s.isBool())
      bad("not Boolean");
    return;
  case Shape::Foreign:
    return;
  case Shape::BoolOp:
    if (!s.isBool())
      bad("not Boolean");
    for (NodeId a : as)
      if (!isBoolOrUnknown(a))
        bad("a non-Boolean argument");
    return;
  case Shape::Ite:
    if (!s.known())
      bad("unknown sort");
    if (!isBoolOrUnknown(as[0]))
      bad("a non-Boolean condition");
    if (!fits(as[1], s) || !fits(as[2], s))
      bad("a branch of another sort");
    return;
  case Shape::Equality:
    if (!s.isBool())
      bad("not Boolean");
    if (sort(as[0]).known() && sort(as[1]).known() &&
        sort(as[0]) != sort(as[1]))
      bad("arguments of two sorts");
    return;
  case Shape::BvSame:
    if (!s.isBv())
      bad("not a bit-vector");
    for (NodeId a : as)
      if (!fits(a, s))
        bad("an argument of another sort");
    return;
  case Shape::BvCmp:
    if (!s.isBool())
      bad("not Boolean");
    for (NodeId a : as)
      if (sort(a).known() && !sort(a).isBv())
        bad("a non-bit-vector argument");
    if (sort(as[0]).known() && sort(as[1]).known() &&
        sort(as[0]) != sort(as[1]))
      bad("arguments of two widths");
    return;
  case Shape::Concat: {
    if (!s.isBv())
      bad("not a bit-vector");
    Sort w = inferSort(op, as, 0);
    if (w.known() && w != s)
      bad("width is not the sum of the parts");
    for (NodeId a : as)
      if (sort(a).known() && !sort(a).isBv())
        bad("a non-bit-vector part");
    return;
  }
  case Shape::Extract:
    return; // mk checks against the parameter (mkRaw)
  case Shape::Ext:
    if (!s.isBv())
      bad("not a bit-vector");
    if (sort(as[0]).known() &&
        (!sort(as[0]).isBv() || sort(as[0]).width() > s.width()))
      bad("an extension to a smaller width");
    return;
  }
}

//===----------------------------------------------------------------------===//
// mk
//===----------------------------------------------------------------------===//

NodeId Arena::mk(Op op, Sort s, uint64_t param, llvm::ArrayRef<NodeId> as) {
  if (op == Op::Extract) {
    unsigned hi = unsigned(param >> 32), lo = unsigned(param);
    if (hi < lo || s != Sort::bv(hi - lo + 1))
      fatalArena("sort", "mk: extract: sort is not hi - lo + 1");
    if (as.size() == 1 && as[0].v < size() && sort(as[0]).known() &&
        (!sort(as[0]).isBv() || hi >= sort(as[0]).width()))
      fatalArena("sort", "mk: extract beyond the argument's width");
  }
  return mkRaw(op, s, param, 0, as);
}

NodeId Arena::mkApp(Op op, llvm::ArrayRef<NodeId> as, uint64_t param) {
  Sort s = inferSort(op, as, param);
  if (!s.known())
    fatalArena("sort", std::string("mkApp: cannot infer the sort of ") +
                           opInfo(op).name);
  return mk(op, s, param, as);
}

NodeId Arena::mkNum(const mpz_class &v, unsigned width) {
  if (width == 0)
    fatalArena("sort", "mkNum: width 0");
  if (v.sgn() >= 0 && mpz_fits_ulong_p(v.get_mpz_t()))
    return mkRaw(Op::Num, Sort::bv(width), v.get_ui(), 0, {});
  size_t h = mpzHash(v);
  uint32_t idx = kNil;
  auto range = m_wideIndex.equal_range(h);
  for (auto it = range.first; it != range.second; ++it)
    if (m_wide[it->second] == v) {
      idx = it->second;
      break;
    }
  if (idx == kNil) {
    idx = uint32_t(m_wide.size());
    m_wide.push_back(v);
    m_wideIndex.emplace(h, idx);
  }
  return mkRaw(Op::Num, Sort::bv(width), idx, kWideNum, {});
}

mpz_class Arena::numValue(NodeId n) const {
  if (m_flags[n.v] & kWideNum)
    return m_wide[m_param[n.v]];
  return mpz_class((unsigned long)m_param[n.v]);
}

NodeId Arena::mkRaw(Op op, Sort s, uint64_t param, uint8_t keyFlags,
                    llvm::ArrayRef<NodeId> argsIn) {
  checkMk(op, s, argsIn);
  // the arguments may point into the edge pool, which grows below
  llvm::SmallVector<NodeId, 8> as(argsIn.begin(), argsIn.end());
  if ((uint64_t(m_tableUsed) + 1) * 2 > m_table.size())
    tableGrow();
  const uint32_t ks = keySort(op, s.raw);
  const uint32_t h = hashOf(op, ks, param, keyFlags, as);
  uint32_t slot;
  uint32_t hit = tableFind(h, op, ks, param, keyFlags, as, slot);
  if (hit != kNil) {
    ++m_stats.hits;
    return NodeId(hit);
  }
  if (m_op.size() >= NodeId::kNone - 1 ||
      m_edgeTarget.size() + as.size() >= uint64_t(kNil) - 1)
    fatalArena("ids-exhausted", "the arena is full");
  const uint32_t n = uint32_t(m_op.size());
  m_op.push_back(op);
  m_flags.push_back(keyFlags);
  m_sort.push_back(s.raw);
  m_param.push_back(param);
  m_argBegin.push_back(uint32_t(m_edgeTarget.size()));
  m_arity.push_back(uint32_t(as.size()));
  m_fanout.push_back(0);
  m_hash.push_back(h);
  m_firstUse.push_back(kNil);
  for (NodeId a : as) {
    uint32_t e = uint32_t(m_edgeTarget.size());
    m_edgeTarget.push_back(a);
    m_edgeUser.push_back(NodeId(n));
    m_useNext.push_back(kNil);
    m_usePrev.push_back(kNil);
    linkEdge(e, a.v);
    ++m_fanout[a.v];
  }
  if (m_spec) {
    m_flags[n] |= kTentative;
    m_orderKey.push_back(kNoKey);
    m_spec->push_back(n);
  } else {
    m_orderKey.push_back(m_nextKey++);
  }
  tableInsertAt(slot, n);
  ++m_alive;
  ++m_stats.made;
  if (LLVM_UNLIKELY(m_log != nullptr))
    m_log->define(*this, NodeId(n));
  return NodeId(n);
}

//===----------------------------------------------------------------------===//
// roots, kill, replace
//===----------------------------------------------------------------------===//

void Arena::setSort(NodeId n, Sort s) {
  if (n.v >= size() || (op(n) != Op::Atom && op(n) != Op::Opaque) ||
      sort(n).known())
    fatalArena("sort", "setSort of a node whose sort is fixed", n.v);
  m_sort[n.v] = s.raw;
}

unsigned Arena::addRoot(NodeId n) {
  if (n.v >= size() || !alive(n))
    fatalArena("dead-arg", "addRoot of a killed or unknown node", n.v);
  if (tentative(n))
    fatalArena("tentative-arg", "addRoot of a tentative node", n.v);
  m_roots.push_back(n);
  m_rootsAtStart.push_back(n);
  ++m_rootRefs[n.v];
  m_flags[n.v] |= kRoot;
  ++m_fanout[n.v];
  return unsigned(m_roots.size() - 1);
}

void Arena::killRaw(uint32_t n, bool inTable) {
  const uint32_t b = m_argBegin[n], k = m_arity[n];
  for (uint32_t e = b; e < b + k; ++e) {
    unlinkEdge(e);
    --m_fanout[m_edgeTarget[e].v];
  }
  if (inTable)
    tableRemove(n);
  m_flags[n] |= kKilled;
  --m_alive;
  ++m_stats.kills;
  if (LLVM_UNLIKELY(m_log != nullptr))
    m_log->kill(NodeId(n));
}

void Arena::kill(NodeId n) {
  if (n.v >= size() || !alive(n))
    fatalArena("dead-arg", "kill of a killed or unknown node", n.v);
  if (m_fanout[n.v] != 0)
    fatalArena("kill-used",
               "kill of a node in use (fanout " +
                   std::to_string(m_fanout[n.v]) + ")",
               n.v);
  killRaw(n.v, true);
}

void Arena::collect(NodeId n) {
  if (n.v >= size() || !alive(n))
    fatalArena("dead-arg", "collect of a killed or unknown node", n.v);
  if (m_fanout[n.v] != 0)
    return;
  llvm::SmallVector<uint32_t, 16> work{n.v};
  while (!work.empty()) {
    uint32_t m = work.pop_back_val();
    const uint32_t b = m_argBegin[m], k = m_arity[m];
    killRaw(m, true);
    for (uint32_t e = b; e < b + k; ++e) {
      uint32_t t = m_edgeTarget[e].v;
      if (m_fanout[t] == 0 && alive(NodeId(t)) && !tentative(NodeId(t)))
        work.push_back(t);
    }
  }
}

bool Arena::reaches(uint32_t from, uint32_t target) const {
  llvm::DenseSet<uint32_t> seen;
  llvm::SmallVector<uint32_t, 32> work{from};
  while (!work.empty()) {
    uint32_t m = work.pop_back_val();
    if (m == target)
      return true;
    if (!seen.insert(m).second)
      continue;
    for (NodeId a : args(NodeId(m)))
      work.push_back(a.v);
  }
  return false;
}

void Arena::redirect(uint32_t from, uint32_t to,
                     std::vector<uint32_t> &pending) {
  if (m_flags[from] & kRoot) {
    auto it = m_rootRefs.find(from);
    uint32_t k = it->second;
    m_rootRefs.erase(it);
    m_flags[from] &= ~kRoot;
    for (NodeId &r : m_roots)
      if (r.v == from)
        r = NodeId(to);
    m_rootRefs[to] += k;
    m_flags[to] |= kRoot;
    m_fanout[from] -= k;
    m_fanout[to] += k;
    m_stats.patches += k;
  }
  for (uint32_t e = m_firstUse[from], next; e != kNil; e = next) {
    next = m_useNext[e];
    uint32_t u = m_edgeUser[e].v;
    if (!(m_flags[u] & kPending)) {
      tableRemove(u);
      m_flags[u] |= kPending;
      pending.push_back(u);
    }
    m_edgeTarget[e] = NodeId(to);
    linkEdge(e, to);
    --m_fanout[from];
    ++m_fanout[to];
    ++m_stats.patches;
  }
  m_firstUse[from] = kNil;
}

FactId Arena::replace(NodeId a, NodeId b, const Reason &why) {
  if (a.v >= size() || b.v >= size() || !alive(a) || !alive(b))
    fatalArena("dead-arg", "replace of a killed or unknown node",
               alive(a) ? b.v : a.v);
  if (a == b)
    fatalArena("replace-self", "replace of a node by itself", a.v);
  if (m_spec)
    fatalArena("replace-in-speculation",
               "replace while a speculation is open (commit it first)", a.v);
  if (sort(a).known() && sort(b).known() && sort(a) != sort(b))
    fatalArena(
        "sort",
        "replace across sorts: " + sort(a).str() + " by " + sort(b).str(), a.v);
  if (m_paranoid && reaches(b.v, a.v))
    fatalArena("cycle", "replace by a term that contains the node", a.v);
  FactId f(m_nextFact++);
  ++m_stats.replaces;
  if (LLVM_UNLIKELY(m_log != nullptr))
    m_log->equal(f, a, b, why);
  // a's users leave the table; each is re-hashed in FIFO order and merged
  // into the live node it now equals, which queues its users in turn
  std::vector<uint32_t> pending;
  redirect(a.v, b.v, pending);
  for (size_t i = 0; i < pending.size(); ++i) {
    uint32_t u = pending[i];
    m_flags[u] &= ~kPending;
    uint32_t h = hashNode(u);
    m_hash[u] = h;
    if ((uint64_t(m_tableUsed) + 1) * 2 > m_table.size())
      tableGrow();
    uint32_t slot;
    uint32_t v = tableFind(h, m_op[u], keySort(m_op[u], m_sort[u]), m_param[u],
                           m_flags[u] & kKeyFlags, args(NodeId(u)), slot);
    if (v == kNil) {
      tableInsertAt(slot, u);
      continue;
    }
    ++m_stats.merges;
    redirect(u, v, pending);
    killRaw(u, /*inTable=*/false);
  }
  return f;
}

//===----------------------------------------------------------------------===//
// speculation
//===----------------------------------------------------------------------===//

Arena::Speculation::Speculation(Arena &a) : A(a) {
  if (A.m_spec)
    fatalArena("nested-speculation", "a speculation is already open");
  A.m_spec = &m_nodes;
}

void Arena::assignKeys(llvm::ArrayRef<NodeId> roots) {
  // post-order from the roots, arguments left to right, through tentative
  // nodes only: the keys depend on the committed structure alone
  llvm::SmallVector<std::pair<uint32_t, uint32_t>, 32> stack;
  for (NodeId r : roots) {
    if (r.v >= size() || !alive(r))
      fatalArena("dead-arg", "commit of a killed or unknown node", r.v);
    if (!tentative(r))
      continue;
    stack.push_back({r.v, 0});
    while (!stack.empty()) {
      auto &[m, i] = stack.back();
      if (!tentative(NodeId(m))) { // reached twice
        stack.pop_back();
        continue;
      }
      if (i < m_arity[m]) {
        uint32_t c = m_edgeTarget[m_argBegin[m] + i++].v;
        if (tentative(NodeId(c)))
          stack.push_back({c, 0});
        continue;
      }
      m_orderKey[m] = m_nextKey++;
      m_flags[m] &= ~kTentative;
      stack.pop_back();
    }
  }
}

void Arena::endSpeculation(std::vector<uint32_t> &nodes) {
  // users were made after their arguments: reverse order kills users first
  for (size_t i = nodes.size(); i-- > 0;) {
    uint32_t n = nodes[i];
    if (!alive(NodeId(n)) || !tentative(NodeId(n)))
      continue;
    if (m_fanout[n] != 0)
      fatalArena("speculation", "a tentative node is still used", n);
    killRaw(n, true);
  }
  m_spec = nullptr;
}

void Arena::Speculation::commit(llvm::ArrayRef<NodeId> roots) {
  if (!m_open)
    fatalArena("speculation", "commit of a closed speculation");
  A.assignKeys(roots);
  A.endSpeculation(m_nodes);
  m_open = false;
}

void Arena::Speculation::reject() {
  if (!m_open)
    fatalArena("speculation", "reject of a closed speculation");
  A.endSpeculation(m_nodes);
  m_open = false;
}

//===----------------------------------------------------------------------===//
// log and checks
//===----------------------------------------------------------------------===//

void Arena::logQuery() {
  if (m_log)
    m_log->query(m_rootsAtStart, m_roots);
}

std::string Arena::verify() const {
  std::string out;
  llvm::raw_string_ostream os(out);
  auto fail = [&](const char *what, uint32_t n) {
    os << what << " (node " << n << ")";
    return os.str();
  };
  const uint32_t N = size();
  std::vector<uint32_t> edgesIn(N, 0);
  uint32_t aliveCount = 0;
  for (uint32_t n = 0; n < N; ++n) {
    if (!alive(NodeId(n))) {
      if (m_fanout[n] != 0 || m_firstUse[n] != kNil)
        return fail("a killed node is still used", n);
      continue;
    }
    ++aliveCount;
    if (m_flags[n] & kPending)
      return fail("a node left pending", n);
    if (m_hash[n] != hashNode(n))
      return fail("stored hash differs from the structure", n);
    uint32_t slot;
    uint32_t found =
        tableFind(m_hash[n], m_op[n], keySort(m_op[n], m_sort[n]), m_param[n],
                  m_flags[n] & kKeyFlags, args(NodeId(n)), slot);
    if (found != n)
      return fail(found == kNil ? "a live node is not in the hash table"
                                : "two live nodes have one structure",
                  n);
    for (uint32_t e = m_argBegin[n]; e < m_argBegin[n] + m_arity[n]; ++e) {
      uint32_t t = m_edgeTarget[e].v;
      if (t >= N || !alive(NodeId(t)))
        return fail("an argument is killed", n);
      if (m_edgeUser[e].v != n)
        return fail("an edge names another user", n);
      ++edgesIn[t];
    }
    if (tentative(NodeId(n)) != (m_orderKey[n] == kNoKey))
      return fail("order key and tentative flag disagree", n);
  }
  if (aliveCount != m_alive)
    return fail("the live count is wrong", aliveCount);
  // use lists against edges; fanout = edges + root slots
  llvm::DenseMap<uint32_t, uint32_t> rootCount;
  for (NodeId r : m_roots) {
    if (r.v >= N || !alive(r))
      return fail("a root is killed", r.v);
    ++rootCount[r.v];
  }
  for (uint32_t n = 0; n < N; ++n) {
    if (!alive(NodeId(n)))
      continue;
    uint32_t len = 0, prev = kNil;
    for (uint32_t e = m_firstUse[n]; e != kNil; e = m_useNext[e]) {
      if (m_edgeTarget[e].v != n)
        return fail("a use list holds an edge to another node", n);
      if (m_usePrev[e] != prev)
        return fail("a use list's back link is wrong", n);
      if (!alive(m_edgeUser[e]))
        return fail("a use list holds a killed user", n);
      prev = e;
      if (++len > edgesIn[n])
        return fail("a use list is longer than the edges in", n);
    }
    if (len != edgesIn[n])
      return fail("a use list misses edges", n);
    auto rc = rootCount.find(n);
    uint32_t roots = rc == rootCount.end() ? 0 : rc->second;
    auto rr = m_rootRefs.find(n);
    if ((rr == m_rootRefs.end() ? 0 : rr->second) != roots ||
        bool(m_flags[n] & kRoot) != (roots != 0))
      return fail("root references are wrong", n);
    if (m_fanout[n] != len + roots)
      return fail("fanout is not edges + roots", n);
  }
  // the table holds live nodes only, once each
  uint32_t entries = 0;
  for (uint32_t s : m_table) {
    if (s == kEmpty || s == kTomb)
      continue;
    if (s >= N || !alive(NodeId(s)))
      return fail("the hash table holds a killed node", s);
    ++entries;
  }
  if (entries != m_alive)
    return fail("the hash table and the live nodes differ in number", entries);
  // committed order keys are distinct
  llvm::DenseSet<uint32_t> keys;
  for (uint32_t n = 0; n < N; ++n)
    if (alive(NodeId(n)) && !tentative(NodeId(n)) &&
        !keys.insert(m_orderKey[n]).second)
      return fail("two nodes share an order key", n);
  // acyclic: iterative DFS, colors 0 new, 1 on stack, 2 done
  std::vector<uint8_t> color(N, 0);
  llvm::SmallVector<std::pair<uint32_t, uint32_t>, 64> stack;
  for (uint32_t r = 0; r < N; ++r) {
    if (!alive(NodeId(r)) || color[r])
      continue;
    stack.push_back({r, 0});
    color[r] = 1;
    while (!stack.empty()) {
      auto &[m, i] = stack.back();
      if (i < m_arity[m]) {
        uint32_t c = m_edgeTarget[m_argBegin[m] + i++].v;
        if (color[c] == 1)
          return fail("a cycle", c);
        if (color[c] == 0) {
          color[c] = 1;
          stack.push_back({c, 0});
        }
        continue;
      }
      color[m] = 2;
      stack.pop_back();
    }
  }
  return "";
}

//===----------------------------------------------------------------------===//
// ArenaLog
//===----------------------------------------------------------------------===//

ArenaLog::ArenaLog(llvm::raw_ostream &os) : m_os(os) {
  llvm::json::OStream j(m_os);
  j.object([&] {
    j.attribute("t", "arena");
    j.attribute("version", 1);
  });
  m_os << "\n";
}

void ArenaLog::define(const Arena &A, NodeId n) {
  const Op op = A.op(n);
  llvm::json::OStream j(m_os);
  j.object([&] {
    j.attribute("t", "d");
    j.attribute("id", n.v);
    if (op == Op::Opaque) {
      j.attribute("op", m_names ? m_names->opaqueName(A.param(n))
                                : "opaque#" + std::to_string(A.param(n)));
      j.attribute("opaque", true);
    } else {
      j.attribute("op", opInfo(op).name);
    }
    j.attribute("sort", A.sort(n).str());
    if (op == Op::Extract) {
      j.attribute("hi", A.extractHi(n));
      j.attribute("lo", A.extractLo(n));
    } else if (op == Op::Num) {
      j.attribute("val", A.numValue(n).to_string());
    } else if (op == Op::Atom) {
      std::string text;
      llvm::raw_string_ostream ts(text);
      if (m_names)
        m_names->atomText(A.param(n), ts);
      else
        ts << "atom#" << A.param(n);
      j.attribute("text", ts.str());
    }
    j.attributeArray("args", [&] {
      for (NodeId a : A.args(n))
        j.value(a.v);
    });
  });
  m_os << "\n";
  ++m_steps;
}

void ArenaLog::equal(FactId f, NodeId a, NodeId b, const Reason &why) {
  llvm::json::OStream j(m_os);
  j.object([&] {
    j.attribute("t", "e");
    j.attribute("id", f.v);
    j.attribute("a", a.v);
    j.attribute("b", b.v);
    j.attribute("rule", why.rule().name());
    j.attributeArray("hints", [&] {
      for (FactId h : why.hints())
        j.value(h.v);
    });
  });
  m_os << "\n";
  ++m_steps;
}

void ArenaLog::kill(NodeId n) {
  llvm::json::OStream j(m_os);
  j.object([&] {
    j.attribute("t", "x");
    j.attribute("id", n.v);
  });
  m_os << "\n";
  ++m_steps;
}

void ArenaLog::query(llvm::ArrayRef<NodeId> in, llvm::ArrayRef<NodeId> out) {
  llvm::json::OStream j(m_os);
  j.object([&] {
    j.attribute("t", "q");
    j.attributeArray("in", [&] {
      for (NodeId a : in)
        j.value(a.v);
    });
    j.attributeArray("out", [&] {
      for (NodeId a : out)
        j.value(a.v);
    });
  });
  m_os << "\n";
  m_os.flush();
  ++m_steps;
}

} // namespace arena
} // namespace expr
