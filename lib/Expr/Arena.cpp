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
#include "llvm/Support/xxhash.h"

#include <algorithm>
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

Arena::Arena() = default;
Arena::~Arena() = default;

//===----------------------------------------------------------------------===//
// structure
//===----------------------------------------------------------------------===//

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
  llvm::SmallVector<Sort, 8> ss;
  for (NodeId a : as)
    ss.push_back(sort(a));
  return inferSortOf(op, ss, param);
}

Sort Arena::inferSortOf(Op op, llvm::ArrayRef<Sort> as, uint64_t param) {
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
    return as[1].known() ? as[1] : as[2];
  case Shape::BvSame:
    for (Sort a : as)
      if (a.known())
        return a;
    return Sort::unknown();
  case Shape::Concat: {
    uint64_t w = 0;
    for (Sort a : as) {
      if (!a.isBv())
        return Sort::unknown();
      w += a.width();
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
  if (!s.known() && op != Op::Atom && op != Op::Opaque)
    fatalArena("sort", std::string("mk: ") + info.name + ": unknown sort");
  if (!m_paranoid && op != Op::Num && op != Op::True && op != Op::False)
    return; // sorts of arguments: paranoid only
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

namespace {
void checkExtract(const Arena &A, Sort s, uint64_t param,
                  llvm::ArrayRef<NodeId> as) {
  unsigned hi = unsigned(param >> 32), lo = unsigned(param);
  if (hi < lo || s != Sort::bv(hi - lo + 1))
    fatalArena("sort", "mk: extract: sort is not hi - lo + 1");
  if (as.size() == 1 && as[0].v < A.size() && A.sort(as[0]).known() &&
      (!A.sort(as[0]).isBv() || hi >= A.sort(as[0]).width()))
    fatalArena("sort", "mk: extract beyond the argument's width");
}
} // namespace

NodeId Arena::mk(Op op, Sort s, uint64_t param, llvm::ArrayRef<NodeId> as) {
  if (op == Op::Extract)
    checkExtract(*this, s, param, as);
  return mkRaw(op, s, param, 0, as);
}

NodeId Arena::mkShared(Op op, Sort s, uint64_t param,
                       llvm::ArrayRef<NodeId> as) {
  if (op == Op::Extract)
    checkExtract(*this, s, param, as);
  return mkSharedRaw(op, s, param, 0, as);
}

NodeId Arena::mkApp(Op op, llvm::ArrayRef<NodeId> as, uint64_t param) {
  Sort s = inferSort(op, as, param);
  if (!s.known())
    fatalArena("sort", std::string("mkApp: cannot infer the sort of ") +
                           opInfo(op).name);
  return mk(op, s, param, as);
}

NodeId Arena::mkAppShared(Op op, llvm::ArrayRef<NodeId> as, uint64_t param) {
  Sort s = inferSort(op, as, param);
  if (!s.known())
    fatalArena("sort", std::string("mkAppShared: cannot infer the sort of ") +
                           opInfo(op).name);
  return mkShared(op, s, param, as);
}

NodeId Arena::mkNum(const mpz_class &v, unsigned width) {
  return mkNumMode(v, width, /*shared=*/false);
}

NodeId Arena::mkNumShared(const mpz_class &v, unsigned width) {
  return mkNumMode(v, width, /*shared=*/true);
}

bool Arena::numKey(const mpz_class &v, bool intern, uint64_t &param,
                   uint8_t &flags) {
  flags = 0;
  if (v.sgn() >= 0 && mpz_fits_ulong_p(v.get_mpz_t())) {
    param = v.get_ui();
    return true;
  }
  size_t h = mpzHash(v);
  uint32_t idx = kNil;
  auto range = m_wideIndex.equal_range(h);
  for (auto it = range.first; it != range.second; ++it)
    if (m_wide[it->second] == v) {
      idx = it->second;
      break;
    }
  if (idx == kNil) {
    if (!intern)
      return false;
    idx = uint32_t(m_wide.size());
    m_wide.push_back(v);
    m_wideIndex.emplace(h, idx);
  }
  param = idx;
  flags = kWideNum;
  return true;
}

NodeId Arena::mkNumMode(const mpz_class &v, unsigned width, bool shared) {
  if (width == 0)
    fatalArena("sort", "mkNum: width 0");
  uint64_t param;
  uint8_t flags;
  numKey(v, /*intern=*/true, param, flags);
  return shared ? mkSharedRaw(Op::Num, Sort::bv(width), param, flags, {})
                : mkRaw(Op::Num, Sort::bv(width), param, flags, {});
}

NodeId Arena::lookupNum(const mpz_class &v, unsigned width) {
  if (width == 0)
    fatalArena("sort", "lookupNum: width 0");
  uint64_t param;
  uint8_t flags;
  if (!numKey(v, /*intern=*/false, param, flags))
    return NodeId(); // a wide value no numeral ever had
  return findShared(Op::Num, Sort::bv(width), param, flags, {});
}

NodeId Arena::lookupShared(Op op, Sort s, uint64_t param,
                           llvm::ArrayRef<NodeId> as) {
  return findShared(op, s, param, 0, as);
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
  m_firstUse.push_back(kNil);
  uint32_t rank = 0;
  for (NodeId a : as) {
    rank = std::max(rank, m_rank[a.v] + 1);
    uint32_t e = uint32_t(m_edgeTarget.size());
    m_edgeTarget.push_back(a);
    m_edgeUser.push_back(NodeId(n));
    m_useNext.push_back(kNil);
    m_usePrev.push_back(kNil);
    linkEdge(e, a.v);
    ++m_fanout[a.v];
    noteFanout(a.v);
  }
  m_rank.push_back(rank);
  m_termKey.push_back(0); // computed on demand
  m_coneDirty.push_back(1);
  if (m_spec) {
    m_flags[n] |= kTentative;
    m_spec->push_back(n);
  }
  if (LLVM_UNLIKELY(m_leavesBuilt) && as.empty())
    m_leaves[leafKey(op, s.raw, param, keyFlags)].push_back(n);
  if (m_indexBuilt) {
    m_structHash.push_back(
        as.empty() ? 0
                   : structHash(op, keySort(op, s.raw), param, keyFlags, as));
    if (!as.empty() && !(m_indexDrop & kIndexSiteMk))
      indexInsert(n, m_structHash[n]);
  }
  ++m_alive;
  ++m_stats.made;
  // a tentative node is logged when its speculation commits it (never if
  // the speculation drops it)
  if (LLVM_UNLIKELY(m_log != nullptr) && !m_spec)
    m_log->define(*this, NodeId(n));
  if (!m_spec)
    settleDying();
  return NodeId(n);
}

void Arena::buildLeafIndex() {
  // in id order: ties of the index are won by the smallest id
  // (a replaced node is not indexed: a replace made it stand for another)
  m_leaves.clear();
  for (uint32_t n = 0; n < size(); ++n) {
    if (m_arity[n] != 0 || !alive(NodeId(n)) || m_forward.count(n))
      continue;
    m_leaves[leafKey(m_op[n], m_sort[n], m_param[n], m_flags[n] & kKeyFlags)]
        .push_back(n);
  }
  m_leavesBuilt = true;
}

NodeId Arena::findShared(Op op, Sort s, uint64_t param, uint8_t keyFlags,
                         llvm::ArrayRef<NodeId> as) {
  const uint32_t ks = keySort(op, s.raw);
  if (as.empty()) {
    if (!m_leavesBuilt)
      buildLeafIndex();
    // the live member of the key with the smallest id (a member a
    // replace forwarded stands for its replacement: skipped unless that has
    // the key too)
    NodeId hit;
    auto it = m_leaves.find(leafKey(op, s.raw, param, keyFlags));
    if (it != m_leaves.end())
      for (uint32_t m : it->second) {
        NodeId h = find(NodeId(m));
        if (h.valid() && sameKey(h.v, op, ks, param, keyFlags, as) &&
            (m_spec || !tentative(h)) && (!hit.valid() || h.v < hit.v))
          hit = h;
      }
    return hit;
  }
  // the users of the argument of least fanout (arguments are checked by
  // mkRaw on a miss; a hit needs them live, which a use list implies)
  for (NodeId a : as)
    if (a.v >= size() || !alive(a))
      fatalArena("dead-arg",
                 std::string("mk: ") + opInfo(op).name +
                     " of a killed or unknown node",
                 a.v);
  if (!m_indexOn)
    return lookupByWalk(op, s, param, as);
  if (LLVM_UNLIKELY(!m_indexBuilt))
    buildStructIndex();
  const NodeId hit = indexFind(op, ks, param, keyFlags, as);
  if (LLVM_UNLIKELY(m_checkIndex)) {
    const NodeId walk = lookupByWalk(op, s, param, as);
    if (walk != hit)
      fatalArena("index",
                 std::string("the structural index finds ") +
                     (hit.valid() ? std::to_string(hit.v) : "none") +
                     ", the walk of the users " +
                     (walk.valid() ? std::to_string(walk.v) : "none") + " (" +
                     opInfo(op).name + ")",
                 as[0].v);
  }
  return hit;
}

NodeId Arena::lookupByWalk(Op op, Sort s, uint64_t param,
                           llvm::ArrayRef<NodeId> as) const {
  const uint32_t ks = keySort(op, s.raw);
  // keyFlags: only numerals have one, and a numeral has no arguments
  const uint8_t keyFlags = 0;
  NodeId pivot = as[0];
  for (NodeId a : as)
    if (m_fanout[a.v] < m_fanout[pivot.v])
      pivot = a;
  uint32_t best = kNil;
  for (auto [u, slot] : users(pivot)) {
    (void)slot;
    if (!sameKey(u.v, op, ks, param, keyFlags, as) || m_forward.count(u.v))
      continue; // a replaced node stands for another: not revived
    if (best == kNil || u.v < best)
      best = u.v;
  }
  return best != kNil ? NodeId(best) : NodeId();
}

//===----------------------------------------------------------------------===//
// the structural index (docs/design/Arena.md, "Structural index")
//===----------------------------------------------------------------------===//

namespace {
uint32_t fold32(uint64_t h) { return uint32_t(h ^ (h >> 32)); }
} // namespace

uint32_t Arena::argHash(uint32_t i, uint32_t a) {
  return fold32(mix(0x9e3779b97f4a7c15ULL * (uint64_t(i) + 1), a));
}

uint32_t Arena::structHash(Op op, uint32_t ks, uint64_t param, uint8_t keyFlags,
                           llvm::ArrayRef<NodeId> as) {
  // the shallow part, plus one term per argument slot: a patch of slot i
  // from a to b adds argHash(i, b) - argHash(i, a) (mod 2^32)
  uint32_t h =
      fold32(mix(mix(uint64_t(op) | (uint64_t(keyFlags) << 8), ks), param));
  for (uint32_t i = 0; i < as.size(); ++i)
    h += argHash(i, as[i].v);
  return h;
}

uint32_t Arena::structHashOf(uint32_t n) const {
  return structHash(m_op[n], keySort(m_op[n], m_sort[n]), m_param[n],
                    m_flags[n] & kKeyFlags, args(NodeId(n)));
}

void Arena::setStructIndex(bool on) {
  m_indexOn = on;
  if (!on) {
    std::vector<IndexSlot>().swap(m_index);
    std::vector<uint32_t>().swap(m_structHash);
    m_indexCount = 0;
    m_indexBuilt = false;
  }
}

void Arena::indexGrow(size_t slots) {
  std::vector<IndexSlot> old;
  old.swap(m_index);
  m_index.assign(slots, IndexSlot{kNil, 0});
  const size_t mask = slots - 1;
  for (const IndexSlot &e : old) {
    if (e.node == kNil)
      continue;
    size_t i = e.hash & mask;
    while (m_index[i].node != kNil)
      i = (i + 1) & mask;
    m_index[i] = e;
  }
}

void Arena::indexInsert(uint32_t n, uint32_t h) {
  // load at most kIndexLoadNum / kIndexLoadDen: a lookup that misses stops
  // at an empty slot
  if ((size_t(m_indexCount) + 1) * kIndexLoadDen >
      m_index.size() * kIndexLoadNum)
    indexGrow(std::max<size_t>(16, 2 * m_index.size()));
  const size_t mask = m_index.size() - 1;
  size_t i = h & mask;
  while (m_index[i].node != kNil)
    i = (i + 1) & mask;
  m_index[i] = IndexSlot{n, h};
  ++m_indexCount;
}

void Arena::indexErase(uint32_t n) {
  const size_t mask = m_index.size() - 1;
  size_t i = m_structHash[n] & mask;
  for (; m_index[i].node != n; i = (i + 1) & mask)
    if (m_index[i].node == kNil)
      fatalArena("index", "a node is missing from the structural index", n);
  // backward shift: move up every later member of the cluster whose home
  // slot is not in (i, j], so no lookup meets a gap before its entry
  for (size_t j = i;;) {
    j = (j + 1) & mask;
    if (m_index[j].node == kNil)
      break;
    const size_t k = m_index[j].hash & mask;
    if (i <= j ? (k <= i || k > j) : (k <= i && k > j)) {
      m_index[i] = m_index[j];
      i = j;
    }
  }
  m_index[i] = IndexSlot{kNil, 0};
  --m_indexCount;
}

void Arena::buildStructIndex() {
  uint32_t count = 0;
  for (uint32_t n = 0; n < size(); ++n)
    if (m_arity[n] != 0 && alive(NodeId(n)))
      ++count;
  // a load of at most a half: room for the rows a rewrite adds before the
  // first growth (untuned)
  size_t slots = 16;
  while (slots < 2 * size_t(count))
    slots *= 2;
  m_index.assign(slots, IndexSlot{kNil, 0});
  m_indexCount = 0;
  m_indexBuilt = true;
  m_structHash.assign(size(), 0);
  for (uint32_t n = 0; n < size(); ++n)
    if (m_arity[n] != 0 && alive(NodeId(n)))
      indexInsert(n, m_structHash[n] = structHashOf(n));
}

NodeId Arena::indexFind(Op op, uint32_t ks, uint64_t param, uint8_t keyFlags,
                        llvm::ArrayRef<NodeId> as) const {
  const uint32_t h = structHash(op, ks, param, keyFlags, as);
  const size_t mask = m_index.size() - 1;
  uint32_t best = kNil;
  // every live node of the structure, forwarded or not, is in the cluster
  // from h's home slot; the walk's answer is the smallest one no replace
  // forwarded
  for (size_t i = h & mask; m_index[i].node != kNil; i = (i + 1) & mask) {
    const IndexSlot e = m_index[i];
    if (e.hash == h && e.node < best &&
        sameKey(e.node, op, ks, param, keyFlags, as) &&
        !m_forward.count(e.node))
      best = e.node;
  }
  return best != kNil ? NodeId(best) : NodeId();
}

std::string Arena::verifyIndex() const {
  if (!m_indexBuilt)
    return "";
  if (m_structHash.size() != size())
    return "index: the structure hash column is not one per row";
  const size_t mask = m_index.size() - 1;
  std::vector<char> seen(size(), 0);
  uint32_t entries = 0;
  for (size_t i = 0; i < m_index.size(); ++i) {
    const IndexSlot e = m_index[i];
    if (e.node == kNil)
      continue;
    ++entries;
    const std::string at = " (node " + std::to_string(e.node) + ")";
    if (e.node >= size() || !alive(NodeId(e.node)) || m_arity[e.node] == 0)
      return "index: an entry is not a live node with arguments" + at;
    if (seen[e.node]++)
      return "index: a node has two entries" + at;
    if (e.hash != structHashOf(e.node) || e.hash != m_structHash[e.node])
      return "index: an entry's hash is not its node's structure" + at;
    for (size_t j = e.hash & mask; j != i; j = (j + 1) & mask)
      if (m_index[j].node == kNil)
        return "index: an entry is past an empty slot of its cluster" + at;
  }
  if (entries != m_indexCount)
    return "index: the entry count is wrong";
  for (uint32_t n = 0; n < size(); ++n)
    if (m_arity[n] != 0 && alive(NodeId(n)) && !seen[n])
      return "index: a live node with arguments is missing (node " +
             std::to_string(n) + ")";
  return "";
}

NodeId Arena::mkSharedRaw(Op op, Sort s, uint64_t param, uint8_t keyFlags,
                          llvm::ArrayRef<NodeId> as) {
  const NodeId hit = findShared(op, s, param, keyFlags, as);
  if (hit.valid()) {
    ++m_stats.shared;
    return hit;
  }
  return mkRaw(op, s, param, keyFlags, as);
}

//===----------------------------------------------------------------------===//
// roots, kill, replace
//===----------------------------------------------------------------------===//

void Arena::setSort(NodeId n, Sort s) {
  if (n.v >= size() || (op(n) != Op::Atom && op(n) != Op::Opaque) ||
      sort(n).known())
    fatalArena("sort", "setSort of a node whose sort is fixed", n.v);
  if (!s.known())
    return;
  // n equals every node on its forward chain (replaces, merges): one sort
  for (uint32_t x = n.v;;) {
    if (!sort(NodeId(x)).known())
      m_sort[x] = s.raw;
    else if (sort(NodeId(x)) != s)
      fatalArena("sort",
                 "setSort to " + s.str() + " of a node equal to one of sort " +
                     sort(NodeId(x)).str(),
                 n.v);
    auto it = m_forward.find(x);
    if (it == m_forward.end())
      break;
    x = it->second;
  }
}

unsigned Arena::addRoot(NodeId n) {
  if (n.v >= size() || !alive(n))
    fatalArena("dead-arg", "addRoot of a killed or unknown node", n.v);
  if (tentative(n))
    fatalArena("tentative-arg", "addRoot of a tentative node", n.v);
  m_rootSlots[n.v].push_back(uint32_t(m_roots.size()));
  m_roots.push_back(n);
  m_rootsAtStart.push_back(n);
  m_flags[n.v] |= kRoot;
  ++m_fanout[n.v];
  noteFanout(n.v);
  settleDying();
  return unsigned(m_roots.size() - 1);
}

void Arena::killRaw(uint32_t n, uint32_t into) {
  const uint32_t b = m_argBegin[n], k = m_arity[n];
  if (m_indexBuilt && k != 0 && !(m_indexDrop & kIndexSiteKill))
    indexErase(n); // under its current structure
  if (LLVM_UNLIKELY(m_flags[n] & kDying)) {
    for (uint32_t e = b; e < b + k; ++e)
      dyingUse(m_edgeTarget[e].v, -1);
    m_flags[n] &= uint8_t(~kDying);
    --m_numDying;
    m_dyingPinned.erase(n);
  }
  for (uint32_t e = b; e < b + k; ++e) {
    unlinkEdge(e);
    const uint32_t t = m_edgeTarget[e].v;
    --m_fanout[t];
    // The became-private event uses the search count (fanout) while a set is
    // dying; it equals m_fanout outside setDying.
    if (fanout(NodeId(t)) == m_watchAt && m_watch && !m_spec)
      m_watch->push_back(NodeId(t));
    noteFanout(t);
  }
  m_flags[n] |= kKilled;
  --m_alive;
  ++m_stats.kills;
  // a killed leaf leaves the leaf index (a stale entry used to make the
  // next lookup rebuild the whole index: quadratic when candidates make and
  // drop numerals in speculations)
  if (m_leavesBuilt && k == 0) {
    auto it = m_leaves.find(
        leafKey(m_op[n], m_sort[n], m_param[n], m_flags[n] & kKeyFlags));
    if (it != m_leaves.end()) {
      auto &v = it->second;
      v.erase(std::remove(v.begin(), v.end(), n), v.end());
      if (v.empty())
        m_leaves.erase(it);
    }
  }
  // a tentative node was never logged (see mkRaw)
  if (LLVM_UNLIKELY(m_log != nullptr) && !(m_flags[n] & kTentative))
    m_log->kill(NodeId(n), into == kNil ? NodeId() : NodeId(into));
}

void Arena::dyingUse(uint32_t t, int d) {
  uint32_t &c = m_dyingUses[t];
  c += d; // (wraps for -1)
  if (c == 0) {
    m_dyingUses.erase(t);
    m_flags[t] &= uint8_t(~kDyingUse);
  } else {
    m_flags[t] |= kDyingUse;
  }
}

void Arena::setDying(llvm::ArrayRef<NodeId> ns, std::vector<NodeId> *touched) {
  if (m_spec)
    fatalArena("dying-in-speculation", "setDying while a speculation is open",
               ns.empty() ? 0 : ns.front().v);
  if (m_numDying)
    fatalArena("dying", "setDying while another set is dying",
               ns.empty() ? 0 : ns.front().v);
  for (NodeId n : ns) {
    if (n.v >= size() || !alive(n) || tentative(n))
      fatalArena("dead-arg", "setDying of a killed, unknown or tentative node",
                 n.v);
    if (m_flags[n.v] & kDying)
      continue;
    m_flags[n.v] |= kDying;
    ++m_numDying;
    for (NodeId a : args(n))
      dyingUse(a.v, +1);
  }
  // pinned: in use by a node that is not dying (a conjunct of the root);
  // then the closure from ns and their arguments
  for (NodeId n : ns)
    if (fanout(n) != 0)
      m_dyingPinned.insert(n.v);
  for (NodeId n : ns) {
    m_dyingWork.push_back(n.v);
    for (NodeId a : args(n))
      m_dyingWork.push_back(a.v);
  }
  settleDying();
  if (touched) {
    const size_t from = touched->size();
    for (auto [t, c] : m_dyingUses)
      if (!(m_flags[t] & kDying))
        touched->push_back(NodeId(t));
    std::sort(touched->begin() + from, touched->end(),
              [](NodeId a, NodeId b) { return a.v < b.v; });
  }
}

void Arena::settleDyingSlow() {
  // (a node's state follows from its users': the fixpoint is one, whatever
  // the order of the work)
  while (!m_dyingWork.empty()) {
    const uint32_t t = m_dyingWork.back();
    m_dyingWork.pop_back();
    if (m_numDying == 0) {
      m_dyingWork.clear();
      break;
    }
    if (!alive(NodeId(t)) || (m_flags[t] & kTentative))
      continue;
    const bool isDying = m_flags[t] & kDying;
    const uint32_t f = fanout(NodeId(t));
    int d;
    if (!isDying && f == 0 && m_fanout[t] != 0) {
      m_flags[t] |= kDying;
      ++m_numDying;
      d = +1;
    } else if (isDying && f != 0 && !m_dyingPinned.count(t)) {
      m_flags[t] &= uint8_t(~kDying);
      --m_numDying;
      d = -1;
    } else {
      continue;
    }
    for (NodeId a : args(NodeId(t))) {
      dyingUse(a.v, d);
      if (d > 0 && fanout(a) == m_watchAt && m_watch)
        m_watch->push_back(a);
      noteFanout(a.v);
    }
  }
}

void Arena::clearDying() {
  m_dyingPinned.clear();
  m_dyingWork.clear();
  for (auto [t, c] : m_dyingUses)
    m_flags[t] &= uint8_t(~kDyingUse);
  m_dyingUses.clear();
  if (m_numDying)
    for (uint32_t n = 0; n < size(); ++n)
      m_flags[n] &= uint8_t(~kDying);
  m_numDying = 0;
}

void Arena::kill(NodeId n) {
  if (n.v >= size() || !alive(n))
    fatalArena("dead-arg", "kill of a killed or unknown node", n.v);
  if (m_spec && !tentative(n))
    fatalArena("kill-in-speculation",
               "kill of a node that existed before the speculation", n.v);
  if (m_fanout[n.v] != 0)
    fatalArena("kill-used",
               "kill of a node in use (fanout " +
                   std::to_string(m_fanout[n.v]) + ")",
               n.v);
  killRaw(n.v);
  if (!m_spec)
    settleDying();
}

void Arena::collect(NodeId n) {
  if (n.v >= size() || !alive(n))
    fatalArena("dead-arg", "collect of a killed or unknown node", n.v);
  if (m_spec && !tentative(n))
    fatalArena("kill-in-speculation",
               "collect of a node that existed before the speculation", n.v);
  if (m_fanout[n.v] != 0)
    return;
  // in a speculation only its own (tentative) nodes; outside one there are
  // no tentative nodes
  const bool inSpec = m_spec != nullptr;
  llvm::SmallVector<uint32_t, 16> work{n.v};
  while (!work.empty()) {
    uint32_t m = work.pop_back_val();
    if (!alive(NodeId(m)))
      continue; // pushed twice (a repeated argument)
    const uint32_t b = m_argBegin[m], k = m_arity[m];
    killRaw(m);
    for (uint32_t e = b; e < b + k; ++e) {
      uint32_t t = m_edgeTarget[e].v;
      if (m_fanout[t] == 0 && alive(NodeId(t)) &&
          (!inSpec || tentative(NodeId(t))))
        work.push_back(t);
    }
  }
  if (!inSpec)
    settleDying();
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

bool Arena::reachesByRank(uint32_t b, uint32_t a) const {
  // n reaches a only if rank(n) > rank(a) (ranks grow along edges): the walk
  // prunes every other node
  const uint32_t ra = m_rank[a];
  if (m_rank[b] <= ra)
    return b == a;
  llvm::DenseSet<uint32_t> seen;
  llvm::SmallVector<uint32_t, 32> work{b};
  while (!work.empty()) {
    uint32_t m = work.pop_back_val();
    if (m == a)
      return true;
    if (m_rank[m] <= ra || !seen.insert(m).second)
      continue;
    for (NodeId c : args(NodeId(m)))
      work.push_back(c.v);
  }
  return false;
}

void Arena::raiseRanks(llvm::SmallVectorImpl<uint32_t> &work) {
  while (!work.empty()) {
    uint32_t u = work.pop_back_val();
    if (!alive(NodeId(u)))
      continue;
    uint32_t r = 0;
    for (NodeId c : args(NodeId(u)))
      r = std::max(r, m_rank[c.v] + 1);
    if (r <= m_rank[u])
      continue;
    m_rank[u] = r;
    for (uint32_t e = m_firstUse[u]; e != kNil; e = m_useNext[e])
      if (m_rank[m_edgeUser[e].v] <= r)
        work.push_back(m_edgeUser[e].v);
  }
}

void Arena::redirect(uint32_t from, uint32_t to,
                     llvm::SmallVectorImpl<uint32_t> &raise) {
  ++m_epoch;
  bool noted = false; // from and to reported (a root with users: once)
  if (m_flags[from] & kRoot) {
    auto it = m_rootSlots.find(from);
    llvm::SmallVector<uint32_t, 1> slots = std::move(it->second);
    m_rootSlots.erase(it);
    m_flags[from] &= ~kRoot;
    const uint32_t k = uint32_t(slots.size());
    for (uint32_t i : slots)
      m_roots[i] = NodeId(to);
    auto &dst = m_rootSlots[to];
    dst.append(slots.begin(), slots.end());
    m_flags[to] |= kRoot;
    m_fanout[from] -= k;
    m_fanout[to] += k;
    noteFanout(from);
    noteFanout(to);
    m_stats.patches += k;
    noted = true;
  }
  const uint32_t rt = m_rank[to];
  // the users' structures change: out of the structural index under the
  // old one, back under the new one after the patches (a user with two
  // edges to from once)
  llvm::SmallVector<uint32_t, 16> reindex;
  if (m_indexBuilt) {
    for (uint32_t e = m_firstUse[from]; e != kNil; e = m_useNext[e]) {
      const uint32_t u = m_edgeUser[e].v;
      if (m_flags[u] & kReindex)
        continue;
      m_flags[u] |= kReindex;
      reindex.push_back(u);
      if (!(m_indexDrop & kIndexSitePatchOut))
        indexErase(u);
    }
  }
  if (m_firstUse[from] != kNil && !noted) {
    noteFanout(from);
    noteFanout(to);
  }
  for (uint32_t e = m_firstUse[from], next; e != kNil; e = next) {
    next = m_useNext[e];
    if (m_indexBuilt && !(m_indexDrop & kIndexSiteHash)) {
      // the user's structure hash follows the patch of slot i
      const uint32_t u = m_edgeUser[e].v, i = e - m_argBegin[u];
      m_structHash[u] += argHash(i, to) - argHash(i, from);
    }
    if (LLVM_UNLIKELY(m_flags[m_edgeUser[e].v] & kDying)) {
      dyingUse(from, -1);
      dyingUse(to, +1);
    }
    m_edgeTarget[e] = NodeId(to);
    linkEdge(e, to);
    --m_fanout[from];
    ++m_fanout[to];
    ++m_stats.patches;
    markStale(m_edgeUser[e].v);
    markConeDirty(m_edgeUser[e].v);
    if (m_rank[m_edgeUser[e].v] <= rt)
      raise.push_back(m_edgeUser[e].v);
  }
  m_firstUse[from] = kNil;
  for (uint32_t u : reindex) {
    m_flags[u] &= uint8_t(~kReindex);
    if (!(m_indexDrop & kIndexSitePatchIn))
      indexInsert(u, m_structHash[u]);
  }
}

void Arena::forward(uint32_t from, uint32_t to) {
  // to is a representative from now on: dropping its own forward keeps the
  // forwards acyclic (a chain from to could otherwise lead back to from)
  m_forward.erase(to);
  m_forward[from] = to;
}

void Arena::reserve(size_t nodes, size_t edges) {
  m_op.reserve(nodes);
  m_flags.reserve(nodes);
  m_sort.reserve(nodes);
  m_param.reserve(nodes);
  m_argBegin.reserve(nodes);
  m_arity.reserve(nodes);
  m_fanout.reserve(nodes);
  m_termKey.reserve(nodes);
  m_rank.reserve(nodes);
  m_coneDirty.reserve(nodes);
  m_firstUse.reserve(nodes);
  m_edgeTarget.reserve(edges);
  m_edgeUser.reserve(edges);
  m_useNext.reserve(edges);
  m_usePrev.reserve(edges);
}

NodeId Arena::findSlow(NodeId n) {
  if (n.v >= size())
    fatalArena("dead-arg", "find of an unknown node", n.v);
  uint32_t x = n.v;
  for (auto it = m_forward.find(x); it != m_forward.end();
       it = m_forward.find(x))
    x = it->second;
  // path compression: every node of the chain forwards to its end
  for (uint32_t y = n.v; y != x;) {
    auto it = m_forward.find(y);
    y = it->second;
    if (y != x)
      it->second = x;
  }
  return alive(NodeId(x)) ? NodeId(x) : NodeId();
}

void Arena::checkHints(llvm::ArrayRef<FactId> hints, uint32_t at) const {
  for (FactId h : hints)
    if (h.v >= m_nextFact)
      fatalArena("hint",
                 "a step with a hint that names no earlier fact (fact " +
                     std::to_string(h.v) + ")",
                 at);
}

void Arena::notePremises(llvm::ArrayRef<PremiseUse> p) {
  for (const PremiseUse &u : p)
    if (std::find(m_premises.begin(), m_premises.end(), u) == m_premises.end())
      m_premises.push_back(u);
}

FactId Arena::stateFact(const Lemma &l) {
  if (m_spec)
    fatalArena("replace-in-speculation",
               "a lemma stated while a speculation is open");
  if (l.kind >= FactKind::NumKinds || l.nodes.size() != factNodes(l.kind) ||
      l.ints.size() != factInts(l.kind))
    fatalArena("fact", "a malformed fact atom");
  for (uint32_t n : l.nodes)
    if (n >= size() || !alive(NodeId(n)) || (m_flags[n] & kTentative))
      fatalArena("dead-arg", "a fact over a killed, unknown or tentative node",
                 n);
  checkHints(l.rec.hints, l.nodes.empty() ? kNil : l.nodes[0]);
  if (!l.rec.lemmas.empty())
    fatalArena("fact", "a lemma with lemmas of its own not stated yet");
  FactId f(m_nextFact++);
  ++m_stats.facts;
  notePremises(l.rec.premises);
  if (LLVM_UNLIKELY(m_log != nullptr))
    m_log->fact(f, l);
  return f;
}

const char *factKindName(FactKind k) {
  switch (k) {
  case FactKind::Ne:
    return "ne";
  case FactKind::Diff:
    return "diff";
  case FactKind::Range:
    return "range";
  case FactKind::NumKinds:
    break;
  }
  return "?";
}
unsigned factNodes(FactKind k) { return k == FactKind::Range ? 1 : 2; }
unsigned factInts(FactKind k) {
  return k == FactKind::Ne ? 0 : k == FactKind::Diff ? 1 : 2;
}

FactId Arena::replace(NodeId a, NodeId b, const Reason &why) {
  if (a.v >= size() || b.v >= size() || !alive(a) || !alive(b))
    fatalArena("dead-arg", "replace of a killed or unknown node",
               (a.v < size() && alive(a)) ? b.v : a.v);
  if (a == b)
    fatalArena("replace-self", "replace of a node by itself", a.v);
  if (m_spec)
    fatalArena("replace-in-speculation",
               "replace while a speculation is open (commit it first)", a.v);
  if (sort(a).known() && sort(b).known() && sort(a) != sort(b))
    fatalArena(
        "sort",
        "replace across sorts: " + sort(a).str() + " by " + sort(b).str(), a.v);
  checkHints(why.hints(), a.v);
  if (const Firing *fr = why.firing()) {
    checkHints(fr->hints, a.v);
    if (!fr->lemmas.empty())
      fatalArena("hint", "replace with lemmas not stated yet", a.v);
  }
  if (reachesByRank(b.v, a.v) || (m_paranoid && reaches(b.v, a.v)))
    fatalArena("cycle", "replace by a term that contains the node", a.v);
  FactId f(m_nextFact++);
  ++m_stats.replaces;
  if (const Firing *fr = why.firing())
    notePremises(fr->premises);
  if (LLVM_UNLIKELY(m_log != nullptr))
    m_log->equal(f, a, b, why);
  // one sort for both (an Opaque / Atom side may not know its own yet)
  if (!sort(a).known() && sort(b).known())
    m_sort[a.v] = m_sort[b.v];
  else if (sort(a).known() && !sort(b).known())
    m_sort[b.v] = m_sort[a.v];
  llvm::SmallVector<uint32_t, 16> raise;
  redirect(a.v, b.v, raise);
  raiseRanks(raise);
  forward(a.v, b.v);
  settleDying();
  return f;
}

void Arena::weaken(NodeId a, NodeId b,
                   llvm::ArrayRef<std::pair<NodeId, NodeId>> defs,
                   const char *label) {
  if (a.v >= size() || b.v >= size() || !alive(a) || !alive(b) || a == b)
    fatalArena("dead-arg", "weaken of a killed or unknown node", a.v);
  if (m_spec)
    fatalArena("replace-in-speculation", "weaken while a speculation is open",
               a.v);
  auto it = m_rootSlots.find(a.v);
  if (!(m_flags[a.v] & kRoot) || it == m_rootSlots.end() ||
      m_fanout[a.v] != it->second.size())
    fatalArena("weaken", "weaken of a node that is not a root without users",
               a.v);
  if (LLVM_UNLIKELY(m_log != nullptr))
    m_log->weaken(a, b, defs, label);
  // the root slots move to b (the root-slot part of redirect)
  ++m_epoch;
  llvm::SmallVector<uint32_t, 1> slots = std::move(it->second);
  m_rootSlots.erase(it);
  m_flags[a.v] &= ~kRoot;
  const uint32_t n = uint32_t(slots.size());
  for (uint32_t i : slots)
    m_roots[i] = b;
  auto &dst = m_rootSlots[b.v];
  dst.append(slots.begin(), slots.end());
  m_flags[b.v] |= kRoot;
  m_fanout[a.v] -= n;
  m_fanout[b.v] += n;
  noteFanout(a.v);
  noteFanout(b.v);
  m_stats.patches += n;
  settleDying();
}

//===----------------------------------------------------------------------===//
// hashcons
//===----------------------------------------------------------------------===//

uint32_t Arena::hashcons(std::vector<NodeId> *survivors) {
  if (m_spec)
    fatalArena("hashcons-in-speculation",
               "hashcons while a speculation is open");
  ++m_stats.hashcons;
  const uint32_t N = size();
  // post-order of the live graph (arguments before users), the outer loop by
  // id, arguments left to right
  std::vector<uint32_t> post;
  post.reserve(m_alive);
  std::vector<uint32_t> cls(N, kNil); // also the visited mark: kNil - 1
  constexpr uint32_t kOnStack = kNil - 1;
  llvm::SmallVector<std::pair<uint32_t, uint32_t>, 64> stack;
  for (uint32_t r = 0; r < N; ++r) {
    if (!alive(NodeId(r)) || cls[r] != kNil)
      continue;
    stack.push_back({r, 0});
    cls[r] = kOnStack;
    while (!stack.empty()) {
      auto &[m, i] = stack.back();
      if (i < m_arity[m]) {
        uint32_t c = m_edgeTarget[m_argBegin[m] + i++].v;
        if (cls[c] == kNil) {
          cls[c] = kOnStack;
          stack.push_back({c, 0}); // invalidates m, i
        }
        continue;
      }
      post.push_back(m);
      stack.pop_back();
    }
  }
  // classes: a node's class is that of the first node of its structure over
  // the classes of its arguments; class ids grow along edges
  size_t cap = 16;
  while (cap < 2 * size_t(post.size()))
    cap *= 2;
  const size_t mask = cap - 1;
  std::vector<uint32_t> table(cap, kNil); // a class's first node
  std::vector<uint32_t> first;            // by class: its first node
  first.reserve(post.size());
  llvm::SmallVector<NodeId, 8> key;
  for (uint32_t u : post) {
    key.clear();
    uint64_t h =
        mix(uint64_t(m_op[u]) | (uint64_t(m_flags[u] & kKeyFlags) << 8),
            keySort(m_op[u], m_sort[u]));
    h = mix(h, m_param[u]);
    for (NodeId a : args(NodeId(u))) {
      key.push_back(NodeId(cls[a.v]));
      h = mix(h, cls[a.v]);
    }
    size_t i = size_t(h ^ (h >> 32)) & mask;
    uint32_t c = kNil;
    while (table[i] != kNil) {
      uint32_t v = table[i];
      bool same = m_op[v] == m_op[u] &&
                  keySort(m_op[v], m_sort[v]) == keySort(m_op[u], m_sort[u]) &&
                  m_param[v] == m_param[u] &&
                  (m_flags[v] & kKeyFlags) == (m_flags[u] & kKeyFlags) &&
                  m_arity[v] == m_arity[u];
      for (uint32_t j = 0; same && j < m_arity[u]; ++j)
        same = cls[m_edgeTarget[m_argBegin[v] + j].v] == key[j].v;
      if (same) {
        c = cls[v];
        break;
      }
      i = (i + 1) & mask;
    }
    if (c == kNil) {
      c = uint32_t(first.size());
      first.push_back(u);
      table[i] = u;
    }
    cls[u] = c;
  }
  table.clear();
  table.shrink_to_fit();
  // the survivor of each class: not forwarded first, then the smallest id
  // (the members are one term: the choice changes no term order and no
  // export)
  auto better = [&](uint32_t x, uint32_t y) {
    bool fx = m_forward.count(x), fy = m_forward.count(y);
    if (fx != fy)
      return !fx;
    return x < y;
  };
  std::vector<uint32_t> survivor(first);
  uint32_t absorbed = 0;
  for (uint32_t u : post) {
    uint32_t &s = survivor[cls[u]];
    if (u != s) {
      ++absorbed;
      if (better(u, s))
        s = u;
    }
  }
  if (absorbed == 0)
    return 0;
  // the absorbed nodes in class order (arguments' classes first), each in
  // post-order: the log's x steps come in this order, so a forward checker
  // sees every argument class merged before a user's
  std::vector<uint32_t> start(first.size() + 1, 0);
  for (uint32_t u : post)
    if (u != survivor[cls[u]])
      ++start[cls[u] + 1];
  for (size_t c = 0; c < first.size(); ++c)
    start[c + 1] += start[c];
  std::vector<uint32_t> victims(absorbed);
  for (uint32_t u : post)
    if (u != survivor[cls[u]])
      victims[start[cls[u]]++] = u;
  llvm::SmallVector<uint32_t, 16> raise;
  for (uint32_t u : victims) {
    uint32_t s = survivor[cls[u]];
    if (sort(NodeId(s)).known() && sort(NodeId(u)).known() &&
        sort(NodeId(s)) != sort(NodeId(u)))
      fatalArena("sort", "hashcons: congruent nodes of two sorts", u);
    if (!sort(NodeId(s)).known() && sort(NodeId(u)).known())
      m_sort[s] = m_sort[u]; // Atom / Opaque: the sort is not in the key
    redirect(u, s, raise);
    // an absorbed node that a replace forwarded keeps that forward (a fact,
    // and s may forward along a chain through u); otherwise it forwards to
    // s, which then is not forwarded either (survivors prefer that), so no
    // cycle forms
    m_forward.try_emplace(u, s);
  }
  for (uint32_t u : victims)
    killRaw(u, survivor[cls[u]]);
  if (survivors) {
    uint32_t last = kNil;
    for (uint32_t u : victims) // grouped by class
      if (survivor[cls[u]] != last)
        survivors->push_back(NodeId(last = survivor[cls[u]]));
  }
  raiseRanks(raise); // after the kills: users that are gone need no rank
  m_stats.merges += absorbed;
  settleDying();
  return absorbed;
}

//===----------------------------------------------------------------------===//
// term order
//===----------------------------------------------------------------------===//

std::string LogNames::leafIdentity(Op op, uint64_t key) const {
  if (op == Op::Opaque)
    return opaqueName(key);
  std::string s;
  llvm::raw_string_ostream os(s);
  atomText(key, os);
  return os.str();
}

uint32_t Arena::leafId(Op op, uint64_t key) const {
  auto [it, fresh] = m_leafIdIndex.try_emplace({uint64_t(op), key},
                                               uint32_t(m_leafIdText.size()));
  if (fresh) {
    std::string t = m_leafNames ? m_leafNames->leafIdentity(op, key)
                                : "#" + std::to_string(key);
    m_leafIdHash.push_back(llvm::xxh3_64bits(t));
    m_leafIdText.push_back(std::move(t));
    m_leafIdKey.push_back(key);
  }
  return it->second;
}

uint32_t Arena::leafRank(uint32_t id) const {
  if (m_leafIdRank.size() != m_leafIdText.size()) {
    std::vector<uint32_t> ids(m_leafIdText.size());
    for (uint32_t i = 0; i < ids.size(); ++i)
      ids[i] = i;
    std::sort(ids.begin(), ids.end(), [&](uint32_t x, uint32_t y) {
      if (int c = m_leafIdText[x].compare(m_leafIdText[y]))
        return c < 0;
      return m_leafIdKey[x] < m_leafIdKey[y];
    });
    m_leafIdRank.assign(ids.size(), 0);
    for (uint32_t r = 0; r < ids.size(); ++r)
      m_leafIdRank[ids[r]] = r;
  }
  return m_leafIdRank[id];
}

uint64_t Arena::nodeTermHash(uint32_t n) const {
  const Op op = m_op[n];
  uint64_t h = mix(0x7465726d6b657931ULL, uint64_t(op));
  switch (op) {
  case Op::Atom:
  case Op::Opaque:
    // the sort is not part of the term: the identity fixes it (Atom), or
    // the operator and the arguments do (Opaque); the bridge may resolve
    // it later (setSort)
    h = mix(h, m_leafIdHash[leafIdOfNode(n)]);
    break;
  case Op::Num:
    h = mix(h, m_sort[n]);
    h = mix(h, (m_flags[n] & kWideNum) ? uint64_t(mpzHash(m_wide[m_param[n]]))
                                       : m_param[n]);
    break;
  default:
    h = mix(h, m_sort[n]);
    h = mix(h, m_param[n]);
    break;
  }
  const uint32_t b = m_argBegin[n], k = m_arity[n];
  h = mix(h, k);
  for (uint32_t e = b; e < b + k; ++e)
    h = mix(h, m_termKey[m_edgeTarget[e].v]);
  return h ? h : 1; // 0 means stale
}

bool Arena::termKeyOfParts(Op op, Sort s, uint64_t param,
                           llvm::ArrayRef<uint64_t> argKeys, uint64_t &key) {
  if (op == Op::Atom || op == Op::Opaque || op == Op::Num)
    return false;
  // nodeTermHash's default case
  uint64_t h = mix(0x7465726d6b657931ULL, uint64_t(op));
  h = mix(h, s.raw);
  h = mix(h, param);
  h = mix(h, uint64_t(argKeys.size()));
  for (uint64_t k : argKeys)
    h = mix(h, k);
  key = h ? h : 1;
  return true;
}

int Arena::shallowCompareParts(Op op, Sort s, uint64_t param, uint32_t arity,
                               NodeId b) const {
  // shallowCompare's default case (op is not Atom, Opaque or Num)
  auto cmp = [](auto x, auto y) { return x < y ? -1 : x > y ? 1 : 0; };
  if (int c = cmp(uint8_t(op), uint8_t(m_op[b.v])))
    return c;
  if (int c = cmp(keySort(op, s.raw), keySort(op, m_sort[b.v])))
    return c;
  if (int c = cmp(param, m_param[b.v]))
    return c;
  return cmp(arity, m_arity[b.v]);
}

uint64_t Arena::computeTermKey(uint32_t n) const {
  // post-order over the stale part of n's cone: a cached key's arguments
  // are cached (markStale keeps that), so the walk stops at cached nodes
  llvm::SmallVector<std::pair<uint32_t, uint32_t>, 32> stack;
  stack.push_back({n, 0});
  while (!stack.empty()) {
    auto &[m, i] = stack.back();
    if (m_termKey[m] != 0) { // reached twice
      stack.pop_back();
      continue;
    }
    if (i < m_arity[m]) {
      const uint32_t c = m_edgeTarget[m_argBegin[m] + i++].v;
      if (m_termKey[c] == 0)
        stack.push_back({c, 0}); // invalidates m, i
      continue;
    }
    m_termKey[m] = nodeTermHash(m);
    stack.pop_back();
  }
  return m_termKey[n];
}

void Arena::forgetTermKeys(llvm::ArrayRef<NodeId> ns) const {
  for (NodeId n : ns)
    m_termKey[n.v] = 0;
#ifndef NDEBUG
  for (NodeId n : ns)
    for (uint32_t e = m_firstUse[n.v]; e != kNil; e = m_useNext[e])
      assert(m_termKey[m_edgeUser[e].v] == 0 &&
             "forgetTermKeys: a user of a forgotten key is still cached");
#endif
}

void Arena::markConeDirty(uint32_t u) {
  if (m_coneDirty[u])
    return;
  llvm::SmallVector<uint32_t, 32> work{u};
  m_coneDirty[u] = 1;
  while (!work.empty()) {
    const uint32_t m = work.pop_back_val();
    for (uint32_t e = m_firstUse[m]; e != kNil; e = m_useNext[e]) {
      const uint32_t x = m_edgeUser[e].v;
      if (!m_coneDirty[x]) {
        m_coneDirty[x] = 1;
        work.push_back(x);
      }
    }
  }
}

void Arena::cleanCone(NodeId n, llvm::SmallVectorImpl<NodeId> *cleaned) {
  if (!m_coneDirty[n.v])
    return;
  // post-order over the part that is not clean: a node is cleaned after its
  // arguments (the invariant markConeDirty's early stop relies on)
  llvm::SmallVector<std::pair<uint32_t, uint32_t>, 32> stack{{n.v, 0}};
  while (!stack.empty()) {
    auto &[m, i] = stack.back();
    if (i < m_arity[m]) {
      const uint32_t c = m_edgeTarget[m_argBegin[m] + i++].v;
      if (m_coneDirty[c])
        stack.push_back({c, 0}); // invalidates m, i
      continue;
    }
    m_coneDirty[m] = 0;
    if (cleaned)
      cleaned->push_back(NodeId(m));
    stack.pop_back();
  }
}

void Arena::markStale(uint32_t u) {
  if (m_termKey[u] == 0)
    return;
  llvm::SmallVector<uint32_t, 32> work{u};
  m_termKey[u] = 0;
  while (!work.empty()) {
    const uint32_t m = work.pop_back_val();
    if (m_staleWatch)
      m_staleWatch->push_back(NodeId(m));
    for (uint32_t e = m_firstUse[m]; e != kNil; e = m_useNext[e]) {
      const uint32_t x = m_edgeUser[e].v;
      if (m_termKey[x] != 0) {
        m_termKey[x] = 0;
        work.push_back(x);
      }
    }
  }
}

int Arena::shallowCompare(uint32_t a, uint32_t b) const {
  auto cmp = [](auto x, auto y) { return x < y ? -1 : x > y ? 1 : 0; };
  const Op op = m_op[a];
  if (int c = cmp(uint8_t(op), uint8_t(m_op[b])))
    return c;
  if (int c = cmp(keySort(op, m_sort[a]), keySort(op, m_sort[b])))
    return c;
  switch (op) {
  case Op::Atom:
  case Op::Opaque: {
    const uint32_t ia = leafIdOfNode(a), ib = leafIdOfNode(b);
    // by identity text; two client keys of one text: the client's
    // numbering decides (not a function of the term; the client's identity
    // should tell its leaves apart)
    if (ia != ib)
      return cmp(leafRank(ia), leafRank(ib));
    break;
  }
  case Op::Num:
    if ((m_flags[a] | m_flags[b]) & kWideNum) {
      if (int c = cmp(numValue(NodeId(a)), numValue(NodeId(b))))
        return c;
    } else if (int c = cmp(m_param[a], m_param[b])) {
      return c;
    }
    break;
  default:
    if (int c = cmp(m_param[a], m_param[b]))
      return c;
    break;
  }
  return cmp(m_arity[a], m_arity[b]);
}

int Arena::termCompare(NodeId a, NodeId b) const {
  if (a == b)
    return 0;
  if (termKey(a) == termKey(b) && hashCompare(a.v, b.v) == 0)
    return 0; // one term
  return lexCompare(a.v, b.v, kLexDepth);
}

int Arena::lexCompare(uint32_t a, uint32_t b, unsigned depth) const {
  if (a == b)
    return 0;
  if (int c = shallowCompare(a, b))
    return c;
  if (depth == 0)
    return hashCompare(a, b);
  for (uint32_t i = 0; i < m_arity[a]; ++i) {
    const uint32_t x = m_edgeTarget[m_argBegin[a] + i].v,
                   y = m_edgeTarget[m_argBegin[b] + i].v;
    if (x == y ||
        (termKey(NodeId(x)) == termKey(NodeId(y)) && hashCompare(x, y) == 0))
      continue; // one term
    if (int c = lexCompare(x, y, depth - 1))
      return c;
  }
  return 0;
}

int Arena::hashCompare(uint32_t a0, uint32_t b0) const {
  const NodeId a(a0), b(b0);
  if (a == b)
    return 0;
  {
    const uint64_t ka = termKey(a), kb = termKey(b);
    if (ka != kb)
      return ka < kb ? -1 : 1;
  }
  // equal keys: compare the terms, arguments in order (a pre-order walk of
  // the pairs is the lexicographic order); a pair met again was equal (a
  // pair cannot be inside its own walk)
  llvm::DenseSet<std::pair<uint32_t, uint32_t>> seen;
  llvm::SmallVector<std::pair<uint32_t, uint32_t>, 32> stack{{a.v, b.v}};
  while (!stack.empty()) {
    auto [x, y] = stack.pop_back_val();
    if (x == y || !seen.insert({x, y}).second)
      continue;
    const uint64_t kx = termKey(NodeId(x)), ky = termKey(NodeId(y));
    if (kx != ky)
      return kx < ky ? -1 : 1;
    if (int c = shallowCompare(x, y))
      return c;
    for (uint32_t i = m_arity[x]; i-- > 0;)
      stack.push_back({m_edgeTarget[m_argBegin[x] + i].v,
                       m_edgeTarget[m_argBegin[y] + i].v});
  }
  return 0;
}

//===----------------------------------------------------------------------===//
// speculation
//===----------------------------------------------------------------------===//

Arena::Speculation::Speculation(Arena &a)
    : A(a), m_rows(a.size()), m_edges(a.numEdges()),
      m_wide(uint32_t(a.m_wide.size())) {
  if (A.m_spec)
    fatalArena("nested-speculation", "a speculation is already open");
  A.m_spec = &m_nodes;
}

void Arena::keepReachable(llvm::ArrayRef<NodeId> roots) {
  // the tentative nodes reachable from the roots, through tentative nodes
  llvm::SmallVector<uint32_t, 32> stack;
  for (NodeId r : roots) {
    if (r.v >= size() || !alive(r))
      fatalArena("dead-arg", "commit of a killed or unknown node", r.v);
    if (tentative(r))
      stack.push_back(r.v);
  }
  while (!stack.empty()) {
    const uint32_t m = stack.pop_back_val();
    if (!tentative(NodeId(m))) // reached twice
      continue;
    m_flags[m] &= ~kTentative;
    for (NodeId c : args(NodeId(m)))
      if (tentative(c))
        stack.push_back(c.v);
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
    killRaw(n);
  }
  m_spec = nullptr;
}

void Arena::truncate(uint32_t rows, uint32_t edges, uint32_t wide) {
  const uint32_t N = size();
  if (rows > N || edges > numEdges() || (N > rows && m_argBegin[rows] != edges))
    fatalArena("truncate", "the rows to give back are not the table's end",
               rows);
  // users first (a node's users were made after it): every node here is a
  // speculation's; its edges leave the use lists of the nodes that stay
  for (uint32_t n = N; n-- > rows;) {
    if (!(m_flags[n] & kTentative))
      fatalArena("truncate", "a node to give back is not tentative", n);
    if (m_flags[n] & kKilled)
      continue; // killed in the speculation: unlinked then
    if (m_fanout[n] != 0)
      fatalArena("speculation", "a tentative node is still used", n);
    const uint32_t b = m_argBegin[n], k = m_arity[n];
    if (m_indexBuilt && k != 0 && !(m_truncDrop & kTruncIndex))
      indexErase(n);
    for (uint32_t e = b; e < b + k; ++e) {
      if (!(m_truncDrop & kTruncUses))
        unlinkEdge(e);
      if (!(m_truncDrop & kTruncFanouts))
        --m_fanout[m_edgeTarget[e].v];
    }
    if (m_leavesBuilt && k == 0 && !(m_truncDrop & kTruncLeaves)) {
      auto it = m_leaves.find(
          leafKey(m_op[n], m_sort[n], m_param[n], m_flags[n] & kKeyFlags));
      if (it != m_leaves.end()) {
        auto &v = it->second;
        v.erase(std::remove(v.begin(), v.end(), n), v.end());
        if (v.empty())
          m_leaves.erase(it);
      }
    }
    if (!(m_truncDrop & kTruncAlive))
      --m_alive;
  }
  // no node that stays reaches a row given back: every edge into one left
  // with its user, and a use list that stays starts below the edges given
  // back (cheap: the edges given back)
  if (!(m_truncDrop & (kTruncUses | kTruncEdges)))
    for (uint32_t e = edges; e < numEdges(); ++e) {
      const uint32_t t = m_edgeTarget[e].v;
      if (t < rows && m_firstUse[t] != kNil && m_firstUse[t] >= edges)
        fatalArena("truncate",
                   "a node that stays still uses an edge given back", t);
    }
  if (!(m_truncDrop & kTruncNodes)) {
    m_op.resize(rows);
    m_flags.resize(rows);
    m_sort.resize(rows);
    m_param.resize(rows);
    m_argBegin.resize(rows);
    m_arity.resize(rows);
    m_fanout.resize(rows);
    m_rank.resize(rows);
    m_firstUse.resize(rows);
  }
  if (!(m_truncDrop & kTruncKeys)) {
    m_termKey.resize(rows);
    m_coneDirty.resize(rows);
  }
  if (m_indexBuilt && !(m_truncDrop & kTruncIndex))
    m_structHash.resize(rows);
  if (m_leafIdOf.size() > rows && !(m_truncDrop & kTruncLeafIds))
    m_leafIdOf.resize(rows);
  if (!(m_truncDrop & kTruncEdges)) {
    m_edgeTarget.resize(edges);
    m_edgeUser.resize(edges);
    m_useNext.resize(edges);
    m_usePrev.resize(edges);
  }
  // wide numerals interned since (none of the nodes that stay has one)
  if (wide != kNil && !(m_truncDrop & kTruncWide)) {
    for (uint32_t i = uint32_t(m_wide.size()); i-- > wide;) {
      auto range = m_wideIndex.equal_range(mpzHash(m_wide[i]));
      for (auto it = range.first; it != range.second; ++it)
        if (it->second == i) {
          m_wideIndex.erase(it);
          break;
        }
    }
    m_wide.resize(wide);
  }
}

void Arena::Speculation::commit(llvm::ArrayRef<NodeId> roots) {
  if (!m_open)
    fatalArena("speculation", "commit of a closed speculation");
  A.keepReachable(roots);
  // the log defines the kept nodes now, in creation order (arguments
  // first); the dropped ones never show
  if (A.m_log)
    for (uint32_t n : m_nodes)
      if (A.alive(NodeId(n)) && !A.tentative(NodeId(n)))
        A.m_log->define(A, NodeId(n));
  // the dropped nodes after the last kept one give their rows back (the
  // others stay tombstones; the wide numerals stay: a kept node may have
  // one of them)
  if (A.m_truncateOn) {
    uint32_t cut = A.size();
    while (cut > m_rows && A.tentative(NodeId(cut - 1)))
      --cut;
    if (cut < A.size()) {
      std::vector<uint32_t> keep;
      for (uint32_t n : m_nodes)
        if (n < cut)
          keep.push_back(n);
      A.truncate(cut, A.m_argBegin[cut], kNil);
      m_nodes.swap(keep);
    }
  }
  A.endSpeculation(m_nodes);
  // the kept nodes' uses count from now on (made inside the speculation:
  // not reported then)
  for (uint32_t n : m_nodes)
    if (A.alive(NodeId(n)))
      for (NodeId a : A.args(NodeId(n)))
        A.noteFanout(a.v);
  A.settleDying();
  m_open = false;
}

void Arena::Speculation::reject() {
  if (!m_open)
    fatalArena("speculation", "reject of a closed speculation");
  if (A.m_truncateOn) {
    A.truncate(m_rows, m_edges, m_wide);
    m_nodes.clear();
  }
  A.endSpeculation(m_nodes);
  m_open = false;
}

//===----------------------------------------------------------------------===//
// log and checks
//===----------------------------------------------------------------------===//

void Arena::logQuery() {
  if (m_log)
    m_log->query(m_rootsAtStart, m_roots, m_premises);
}

std::string Arena::verify() const {
  std::string out;
  llvm::raw_string_ostream os(out);
  auto fail = [&](const char *what, uint32_t n) {
    os << what << " (node " << n << ")";
    return os.str();
  };
  const uint32_t N = size();
  // the table's columns are one entry per row, the edge pool one per
  // argument slot in row order, and nothing names a row or an edge beyond
  // them (a speculation that gave its rows back left no reference)
  const uint32_t E = numEdges();
  for (size_t c :
       {m_flags.size(), m_sort.size(), m_param.size(), m_argBegin.size(),
        m_arity.size(), m_fanout.size(), m_termKey.size(), m_rank.size(),
        m_coneDirty.size(), m_firstUse.size()})
    if (c != N)
      return fail("a node column is not one entry per row", uint32_t(c));
  if (m_edgeUser.size() != E || m_useNext.size() != E || m_usePrev.size() != E)
    return fail("an edge column is not one entry per edge", E);
  if (m_leafIdOf.size() > N)
    return fail("the leaf identity column is longer than the table",
                uint32_t(m_leafIdOf.size()));
  for (uint32_t n = 0, at = 0; n < N; at += m_arity[n], ++n) {
    if (m_argBegin[n] != at)
      return fail("the edge pool is not in row order", n);
    if (n + 1 == N && at + m_arity[n] != E)
      return fail("the edge pool is longer than the rows' arguments", n);
    if ((m_firstUse[n] != kNil && m_firstUse[n] >= E))
      return fail("a use list starts beyond the edge pool", n);
    if ((m_flags[n] & kWideNum) && m_param[n] >= m_wide.size())
      return fail("a wide numeral beyond the table of values", n);
  }
  if (N == 0 && E != 0)
    return fail("edges without rows", E);
  for (uint32_t e = 0; e < E; ++e)
    if ((m_useNext[e] != kNil && m_useNext[e] >= E) ||
        (m_usePrev[e] != kNil && m_usePrev[e] >= E) || m_edgeUser[e].v >= N)
      return fail("an edge links beyond the table", e);
  for (const auto &[k, ns] : m_leaves)
    for (uint32_t n : ns)
      if (n >= N || !alive(NodeId(n)))
        return fail("the index of leaves holds a killed or unknown node", n);
  std::vector<uint32_t> edgesIn(N, 0);
  uint32_t aliveCount = 0;
  for (uint32_t n = 0; n < N; ++n) {
    if (!alive(NodeId(n))) {
      if (m_fanout[n] != 0 || m_firstUse[n] != kNil)
        return fail("a killed node is still used", n);
      continue;
    }
    ++aliveCount;
    for (uint32_t e = m_argBegin[n]; e < m_argBegin[n] + m_arity[n]; ++e) {
      uint32_t t = m_edgeTarget[e].v;
      if (t >= N || !alive(NodeId(t)))
        return fail("an argument is killed", n);
      if (m_edgeUser[e].v != n)
        return fail("an edge names another user", n);
      if (m_rank[n] <= m_rank[t])
        return fail("a rank is not above its argument's", n);
      ++edgesIn[t];
    }
    if (!m_spec && tentative(NodeId(n)))
      return fail("a tentative node outside a speculation", n);
    // a cached term key is current (its arguments' are cached, and it is
    // the hash of the node over them)
    if (m_termKey[n] != 0) {
      for (NodeId a : args(NodeId(n)))
        if (m_termKey[a.v] == 0)
          return fail("a cached term key over a stale argument", n);
      if (m_termKey[n] != nodeTermHash(n))
        return fail("a cached term key is not current", n);
    }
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
    auto rr = m_rootSlots.find(n);
    if ((rr == m_rootSlots.end() ? 0 : rr->second.size()) != roots ||
        bool(m_flags[n] & kRoot) != (roots != 0))
      return fail("root references are wrong", n);
    if (m_fanout[n] != len + roots)
      return fail("fanout is not edges + roots", n);
  }
  for (auto &[n, slots] : m_rootSlots)
    for (uint32_t i : slots)
      if (i >= m_roots.size() || m_roots[i].v != n)
        return fail("a root slot names another node", n);
  // forwards end at a node without one (no cycle)
  for (auto [from, to] : m_forward) {
    if (from >= N || to >= N)
      return fail("a forward names an unknown node", from);
    uint32_t x = to, steps = 0;
    for (auto it = m_forward.find(x); it != m_forward.end();
         it = m_forward.find(x)) {
      x = it->second;
      if (++steps > m_forward.size())
        return fail("a cycle of forwards", from);
    }
  }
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
  // the dying set is closed (outside a speculation, between the passes of
  // setDying): a dying node that is not pinned has no use from a node not
  // dying, and a node not dying with uses has one
  if (!m_spec && m_numDying != 0 && m_dyingWork.empty())
    for (uint32_t n = 0; n < N; ++n) {
      if (!alive(NodeId(n)) || tentative(NodeId(n)))
        continue;
      if (m_flags[n] & kDying) {
        if (!m_dyingPinned.count(n) && fanout(NodeId(n)) != 0)
          return fail("the dying set is not closed", n);
      } else if (fanout(NodeId(n)) == 0 && m_fanout[n] != 0) {
        return fail("the dying set is not closed", n);
      }
    }
  return verifyIndex();
}

std::string Arena::state() const {
  std::string out;
  llvm::raw_string_ostream os(out);
  // (a column of another length than the table prints "?" where it ends:
  // a broken arena prints, it does not read out of bounds)
  auto at = [](const auto &col, size_t i) -> std::string {
    return i < col.size() ? std::to_string(uint64_t(col[i])) : "?";
  };
  os << "rows " << size() << " edges " << numEdges() << " alive " << m_alive
     << " facts " << m_nextFact << " epoch " << m_epoch << "\n";
  for (uint32_t n = 0; n < size(); ++n) {
    os << n << ": " << unsigned(m_op[n]) << " f" << at(m_flags, n) << " s"
       << at(m_sort, n) << " p" << at(m_param, n) << " a" << at(m_argBegin, n)
       << "+" << at(m_arity, n) << " o" << at(m_fanout, n) << " k"
       << at(m_termKey, n) << " r" << at(m_rank, n) << " c"
       << at(m_coneDirty, n) << " u";
    uint32_t e = n < m_firstUse.size() ? m_firstUse[n] : kNil;
    for (uint32_t k = 0; e != kNil && k <= numEdges(); ++k) {
      os << " " << e;
      e = e < m_useNext.size() ? m_useNext[e] : kNil;
    }
    if (m_indexBuilt)
      os << " h" << at(m_structHash, n);
    if (n < m_leafIdOf.size() && m_leafIdOf[n] != kNil)
      os << " l" << m_leafIdOf[n];
    os << "\n";
  }
  for (uint32_t e = 0; e < numEdges(); ++e)
    os << "e" << e << ": " << m_edgeTarget[e].v << " "
       << (e < m_edgeUser.size() ? std::to_string(m_edgeUser[e].v) : "?") << " "
       << at(m_useNext, e) << " " << at(m_usePrev, e) << "\n";
  os << "roots";
  for (size_t i = 0; i < m_roots.size(); ++i)
    os << " " << m_roots[i].v << "/" << m_rootsAtStart[i].v;
  os << "\n";
  auto sorted = [&](auto &&pairs, const char *what) {
    std::sort(pairs.begin(), pairs.end());
    os << what;
    for (auto &[a, b] : pairs)
      os << " " << a << ":" << b;
    os << "\n";
  };
  std::vector<std::pair<uint32_t, uint32_t>> ps;
  for (auto &[n, slots] : m_rootSlots)
    for (uint32_t i : slots)
      ps.push_back({n, i});
  sorted(ps, "root-slots");
  // forwards by the end of their chains (find compresses paths, also in a
  // speculation: the same answers)
  ps.clear();
  for (auto [from, to] : m_forward) {
    uint32_t x = to;
    for (auto it = m_forward.find(x); it != m_forward.end();
         it = m_forward.find(x))
      x = it->second;
    ps.push_back({from, x});
  }
  sorted(ps, "forwards");
  ps.clear();
  for (auto &[k, ns] : m_leaves)
    for (uint32_t n : ns)
      ps.push_back({n, uint32_t(k.first ^ k.second)});
  sorted(ps, m_leavesBuilt ? "leaves" : "leaves(not built)");
  ps.clear();
  for (const IndexSlot &e : m_index)
    if (e.node != kNil)
      ps.push_back({e.node, e.hash});
  sorted(ps, m_indexBuilt ? "index" : "index(not built)");
  os << "wide";
  for (const mpz_class &v : m_wide)
    os << " " << v.to_string(16);
  os << "\n";
  std::vector<std::pair<size_t, uint32_t>> wi(m_wideIndex.begin(),
                                              m_wideIndex.end());
  sorted(wi, "wide-index");
  return os.str();
}

//===----------------------------------------------------------------------===//
// ArenaLog
//===----------------------------------------------------------------------===//

ArenaLog::ArenaLog(llvm::raw_ostream &os, llvm::StringRef rulesHash,
                   llvm::StringRef inputFile, llvm::StringRef inputHash)
    : m_os(os) {
  llvm::json::OStream j(m_os);
  j.object([&] {
    j.attribute("t", "arena");
    j.attribute("version", 1);
    if (!rulesHash.empty())
      j.attribute("rules", rulesHash);
    if (!inputFile.empty()) {
      j.attribute("input", inputFile);
      j.attribute("input-hash", inputHash);
    }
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
    if (const Firing *f = why.firing()) {
      if (f->ruleId >= 0)
        j.attribute("rid", f->ruleId);
      if (f->cls)
        j.attribute("class", f->cls);
      j.attributeArray("bind", [&] {
        for (uint32_t b : f->bind)
          j.value(b);
      });
      j.attributeArray("adv", [&] {
        for (int64_t v : f->adv)
          j.value(v);
      });
    }
    j.attributeArray("hints", [&] {
      for (FactId h : why.hints())
        j.value(h.v);
      if (const Firing *f = why.firing())
        for (FactId h : f->hints)
          j.value(h.v);
    });
    if (const Firing *f = why.firing())
      premisesOut(j, f->premises);
  });
  m_os << "\n";
  ++m_steps;
}

void ArenaLog::premisesOut(llvm::json::OStream &j,
                           llvm::ArrayRef<PremiseUse> p) {
  for (bool oblige : {false, true}) {
    bool any = false;
    for (const PremiseUse &u : p)
      any = any || u.oblige == oblige;
    if (!any)
      continue;
    j.attributeArray(oblige ? "oblige" : "assume", [&] {
      for (const PremiseUse &u : p)
        if (u.oblige == oblige)
          j.array([&] {
            j.value(u.name);
            for (uint32_t n : u.nodes)
              j.value(n);
          });
    });
  }
}

void ArenaLog::fact(FactId f, const Lemma &l) {
  llvm::json::OStream j(m_os);
  j.object([&] {
    j.attribute("t", "f");
    j.attribute("id", f.v);
    j.attribute("atom", factKindName(l.kind));
    j.attributeArray("args", [&] {
      for (uint32_t n : l.nodes)
        j.value(n);
    });
    j.attributeArray("ints", [&] {
      for (const mpz_class &v : l.ints)
        j.value(v.to_string());
    });
    j.attribute("rule", l.label);
    if (l.rec.ruleId >= 0)
      j.attribute("rid", l.rec.ruleId);
    if (l.rec.cls)
      j.attribute("class", l.rec.cls);
    j.attributeArray("bind", [&] {
      for (uint32_t b : l.rec.bind)
        j.value(b);
    });
    j.attributeArray("adv", [&] {
      for (int64_t v : l.rec.adv)
        j.value(v);
    });
    j.attributeArray("hints", [&] {
      for (FactId h : l.rec.hints)
        j.value(h.v);
    });
    premisesOut(j, l.rec.premises);
  });
  m_os << "\n";
  ++m_steps;
}

void ArenaLog::weaken(NodeId a, NodeId b,
                      llvm::ArrayRef<std::pair<NodeId, NodeId>> defs,
                      const char *label) {
  llvm::json::OStream j(m_os);
  j.object([&] {
    j.attribute("t", "w");
    j.attribute("a", a.v);
    j.attribute("b", b.v);
    if (defs.size() == 1) {
      j.attribute("e", defs[0].first.v);
      j.attribute("var", defs[0].second.v);
    } else {
      j.attributeArray("defs", [&] {
        for (auto [e, x] : defs)
          j.array([&] {
            j.value(e.v);
            j.value(x.v);
          });
      });
    }
    j.attribute("rule", label);
  });
  m_os << "\n";
  ++m_steps;
}

void ArenaLog::kill(NodeId n, NodeId into) {
  llvm::json::OStream j(m_os);
  j.object([&] {
    j.attribute("t", "x");
    j.attribute("id", n.v);
    if (into.valid())
      j.attribute("into", into.v);
  });
  m_os << "\n";
  ++m_steps;
}

void ArenaLog::query(llvm::ArrayRef<NodeId> in, llvm::ArrayRef<NodeId> out,
                     llvm::ArrayRef<PremiseUse> premises) {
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
    premisesOut(j, premises);
  });
  m_os << "\n";
  m_os.flush();
  ++m_steps;
}

} // namespace arena
} // namespace expr
