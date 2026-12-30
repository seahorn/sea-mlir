// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- ArenaMachine.cpp - rule programs: interpreter, rule file, driver ---===//
//
// docs/design/Arena.md, "The BV slice". include/sea/Expr/Arena/Machine.hh
// has the instruction set; utils/arena-check.py runs the same programs in
// check mode.
//
//===----------------------------------------------------------------------===//

#include "sea/Expr/Arena/Machine.hh"

#include "llvm/ADT/DenseSet.h"
#include "llvm/Support/Format.h"
#include "llvm/Support/JSON.h"
#include "llvm/Support/raw_ostream.h"

#include <algorithm>
#include <cassert>
#include <cstring>
#include <set>
#include <unordered_map>

namespace expr {
namespace arena {
namespace rw {

namespace {
/// the low w bits of a word (w <= 64)
uint64_t lowMask(unsigned w) {
  return w >= 64 ? ~uint64_t(0) : (uint64_t(1) << w) - 1;
}
/// v mod 2^w for w <= 64, in a word
uint64_t modPow2Word(const mpz_class &v, unsigned w) {
  static_assert(sizeof(unsigned long) == 8,
                "mpz_get_ui reads 64 bits: LP64 is assumed");
  // mpz_get_ui: the low limb of |v| (64 bits on LP64)
  uint64_t u = mpz_get_ui(v.get_mpz_t());
  if (v.sgn() < 0)
    u = uint64_t(0) - u;
  return u & lowMask(w);
}
} // namespace

bool orderLess(const Arena &A, NodeId x, NodeId y) {
  const bool nx = A.op(x) == Op::Num, ny = A.op(y) == Op::Num;
  if (nx || ny)
    return !nx && ny;
  return A.termLess(x, y);
}

bool linearSwap(const Arena &A, llvm::ArrayRef<NodeId> P,
                llvm::ArrayRef<NodeId> N, const mpz_class &cp,
                const mpz_class &cn, unsigned w) {
  if (w <= 64) {
    // the same tests in words (values mod 2^w)
    const uint64_t mask = lowMask(w);
    const uint64_t p = modPow2Word(cp, w), n = modPow2Word(cn, w),
                   d = (p - n) & mask;
    if (d != 0) {
      if ((p == 0) != (n == 0))
        return p == 0;
      if (P.size() != N.size())
        return N.size() < P.size();
      const uint64_t nd = (uint64_t(0) - d) & mask;
      if (nd != d)
        return nd < d;
    }
    return std::lexicographical_compare(
        N.begin(), N.end(), P.begin(), P.end(),
        [&](NodeId x, NodeId y) { return orderLess(A, x, y); });
  }
  mpz_class m, p, n, d, nd;
  mpz_ui_pow_ui(m.get_mpz_t(), 2, w);
  auto mod = [&](mpz_class &r, const mpz_class &x) {
    mpz_fdiv_r(r.get_mpz_t(), x.get_mpz_t(), m.get_mpz_t());
  };
  mod(p, cp);
  mod(n, cn);
  mod(d, mpz_class(p - n));
  if (d != 0) {
    if ((p == 0) != (n == 0))
      return p == 0; // 2: the constant's side
    if (P.size() != N.size())
      return N.size() < P.size(); // 3: fewer terms take d
    mod(nd, mpz_class(m - d));
    if (nd != d)
      return nd < d; // 4: the smaller of d and -d
  }
  return std::lexicographical_compare(
      N.begin(), N.end(), P.begin(), P.end(),
      [&](NodeId x, NodeId y) { return orderLess(A, x, y); });
}

namespace {
struct CodeInfo {
  const char *name;
  unsigned regs; ///< register operands in x[]
  bool search;   ///< search-only
};
// in the order of Code
const CodeInfo kCodes[] = {
    {"op", 1, false},
    {"arity", 1, false},
    {"arg", 2, false},
    {"argi", 3, false},
    {"args", 2, false},
    {"width", 2, false},
    {"hi", 2, false},
    {"lo", 2, false},
    {"num", 2, false},
    {"same", 2, false},
    {"len", 2, false},
    {"sub", 4, false},
    {"elem", 3, false},
    {"pick", 2, false},
    {"iconst", 1, false},
    {"iadd", 3, false},
    {"isub", 3, false},
    {"imul", 3, false},
    {"ishl", 3, false},
    {"ishr", 3, false},
    {"ineg", 2, false},
    {"imod", 3, false},
    {"isext", 3, false},
    {"ieq", 2, false},
    {"ine", 2, false},
    {"ilt", 2, false},
    {"ile", 2, false},
    {"nsame", 2, true},
    {"notop", 1, true},
    {"opin2", 2, true},
    {"keylt", 2, true},
    {"mk", 1, false},
    {"mknum", 3, false},
    {"mkbool", 1, false},
    {"result", 1, false},
    // P3b
    {"lindiff", 4, false},
    {"fact.ne", 2, false},
    {"fact.diff", 3, false},
    {"fact.range", 3, false},
    {"assume", 0, false},
    {"oblige", 0, false},
    {"concl.ne", 2, false},
    {"concl.diff", 3, false},
    {"concl.range", 3, false},
};
static_assert(sizeof(kCodes) / sizeof(kCodes[0]) == size_t(Code::NumCodes),
              "kCodes follows Code");
static_assert(size_t(Op::NumOps) <= 64, "wake masks are 64-bit");

constexpr uint64_t bit(Op o) { return uint64_t(1) << unsigned(o); }

// the register kind of each operand: n a node, i an Int, l a list
const char *operandKinds(Code c) {
  switch (c) {
  case Code::Op:
  case Code::Arity:
    return "n";
  case Code::Arg:
    return "nn";
  case Code::ArgI:
    return "nin";
  case Code::Args:
    return "nl";
  case Code::Width:
  case Code::Hi:
  case Code::Lo:
  case Code::Num:
    return "ni";
  case Code::Same:
  case Code::NSame:
  case Code::KeyLt:
  case Code::OpIn2:
    return "nn";
  case Code::NotOp:
    return "n";
  case Code::Len:
    return "li";
  case Code::Sub:
    return "liil";
  case Code::Elem:
    return "lin";
  case Code::Pick:
    return "ni";
  case Code::IConst:
    return "i";
  case Code::IAdd:
  case Code::ISub:
  case Code::IMul:
  case Code::IShl:
  case Code::IShr:
  case Code::IMod:
  case Code::ISExt:
    return "iii";
  case Code::INeg:
  case Code::IEq:
  case Code::INe:
  case Code::ILt:
  case Code::ILe:
    return "ii";
  case Code::Mk:
  case Code::MkBool:
  case Code::Result:
    return "n";
  case Code::MkNum:
    return "nii";
  case Code::LinDiff:
    return "nnii";
  case Code::FactNe:
  case Code::ConclNe:
    return "nn";
  case Code::FactDiff:
  case Code::ConclDiff:
    return "nni";
  case Code::FactRange:
  case Code::ConclRange:
    return "nii";
  case Code::Assume:
  case Code::Oblige:
    return "";
  case Code::NumCodes:
    break;
  }
  return "";
}

bool isConcl(Code c) {
  return c == Code::ConclNe || c == Code::ConclDiff || c == Code::ConclRange;
}
FactKind conclKind(Code c) {
  return c == Code::ConclNe     ? FactKind::Ne
         : c == Code::ConclDiff ? FactKind::Diff
                                : FactKind::Range;
}
bool isRhs(Code c) {
  return c == Code::Mk || c == Code::MkNum || c == Code::MkBool ||
         c == Code::Result || isConcl(c);
}
// Int computations that never test anything (allowed beside the RHS)
bool isCompute(Code c) {
  switch (c) {
  case Code::IConst:
  case Code::IAdd:
  case Code::ISub:
  case Code::IMul:
  case Code::IShl:
  case Code::IShr:
  case Code::INeg:
  case Code::IMod:
  case Code::ISExt:
    return true;
  default:
    return false;
  }
}

mpz_class pow2(unsigned w) {
  mpz_class m;
  mpz_ui_pow_ui(m.get_mpz_t(), 2, w);
  return m;
}
mpz_class modPow2(const mpz_class &v, unsigned w) {
  mpz_class r;
  mpz_fdiv_r_2exp(r.get_mpz_t(), v.get_mpz_t(), w);
  return r;
}
// a small non-negative Int (an index, a width, a shift): false if not one
bool small(const mpz_class &v, uint64_t &out, uint64_t cap = 1u << 24) {
  if (v.sgn() < 0 || !mpz_fits_ulong_p(v.get_mpz_t()))
    return false;
  out = mpz_get_ui(v.get_mpz_t());
  return out <= cap;
}
} // namespace

const char *codeName(Code c) { return kCodes[unsigned(c)].name; }
const char *gateName(Gate g) {
  return g == Gate::NeverRaises ? "never-raises"
         : g == Gate::CostGated ? "cost-gated"
                                : "enabler-only";
}
const char *argPreName(ArgPre p) {
  return p == ArgPre::Any ? "any" : "kids-normal";
}
bool searchOnly(Code c) { return kCodes[unsigned(c)].search; }

//===----------------------------------------------------------------------===//
// RuleSet
//===----------------------------------------------------------------------===//

void applyObligations(RuleSet &rs);
/// the version of the instruction set's meaning: in the rule file and in
/// every obligation hash (a change invalidates every recorded status)
constexpr int kMachineVersion = 2;

void RuleSet::finish() {
  for (auto &v : byOp)
    v.clear();
  for (auto &v : byAtom)
    v.clear();
  for (unsigned id = 0; id < rules.size(); ++id) {
    RuleDef &r = rules[id];
    const bool lemma = r.lemma != FactKind::NumKinds;
    if (lemma && (r.builtin || r.group || r.usersGroup))
      fatalArena("rule", r.name + ": a lemma must be a program");
    if (r.group || r.usersGroup) { // multi-root: proposed by groups
      if (r.group && r.usersGroup)
        fatalArena("rule", r.name + ": a group rule both builtin-grouped and "
                                    "users-grouped");
      if (!r.code.empty() || r.builtin)
        fatalArena("rule", r.name + ": a group rule with a program");
      if (r.labels.empty())
        r.labels.push_back(r.name);
      r.nodeRegs = 1;
      continue;
    }
    if (lemma)
      byAtom[size_t(r.lemma)].push_back(id);
    else
      byOp[size_t(r.root)].push_back(id);
    if (r.builtin) {
      if (!r.code.empty())
        fatalArena("rule", r.name + ": a builtin with a program");
      if (r.labels.empty())
        r.labels.push_back(r.name);
      r.nodeRegs = 1;
      continue;
    }
    if (lemma ? (r.code.empty() || !isConcl(r.code.back().code) ||
                 conclKind(r.code.back().code) != r.lemma)
              : (r.code.empty() || r.code.back().code != Code::Result))
      fatalArena("rule", r.name + (lemma ? ": a lemma must end with its "
                                           "conclusion"
                                         : ": a program must end with result"));
    // a program's right-hand side is mk / mknum / mkbool / result only (the
    // strata check below): the interpreter's count mode estimates it
    if (!lemma)
      r.estimate = estimateProgram;
    // registers, strata, depth and wake entries
    int depth[Machine::kNodeRegs], ldepth[Machine::kListRegs];
    int parent[Machine::kNodeRegs], lsrc[Machine::kListRegs];
    Op opOf[Machine::kNodeRegs];
    std::fill(std::begin(depth), std::end(depth), -1);
    std::fill(std::begin(ldepth), std::end(ldepth), -1);
    std::fill(std::begin(parent), std::end(parent), -1);
    std::fill(std::begin(lsrc), std::end(lsrc), -1);
    std::fill(std::begin(opOf), std::end(opOf), Op::NumOps);
    depth[0] = 0;
    if (lemma && factNodes(r.lemma) > 1)
      depth[1] = 0; // a lemma's inputs are n0 (, n1)
    bool rhs = false;
    unsigned results = 0, maxN = lemma ? factNodes(r.lemma) : 0;
    r.rhsStart = r.code.size();
    auto noteRead = [&](unsigned d) { r.depth = std::max(r.depth, d); };
    // a test of node register n's operator (or numeral-ness) at its depth
    auto testAt = [&](uint8_t n, Op o) {
      int d = depth[n];
      if (d == 1)
        r.wake1 |= bit(o);
      else if (d == 2)
        r.wake2 |= parent[n] >= 0 && opOf[parent[n]] != Op::NumOps
                       ? bit(opOf[parent[n]])
                       : ~uint64_t(0);
      else if (d > 2)
        r.wakeAny = true;
    };
    for (const Instr &I : r.code) {
      const char *kinds = operandKinds(I.code);
      for (unsigned k = 0; kinds[k]; ++k) {
        unsigned lim = kinds[k] == 'n'   ? Machine::kNodeRegs
                       : kinds[k] == 'i' ? Machine::kIntRegs
                                         : Machine::kListRegs;
        if (I.x[k] >= lim)
          fatalArena("rule",
                     r.name + ": register out of range in " + codeName(I.code));
        if (kinds[k] == 'n' && !rhs && !isRhs(I.code))
          maxN = std::max<unsigned>(maxN, I.x[k] + 1);
      }
      for (const Ref &f : I.refs)
        if (f.r >= (f.list ? Machine::kListRegs : Machine::kNodeRegs))
          fatalArena("rule", r.name + ": mk operand out of range");
      if (isRhs(I.code)) {
        if (!rhs)
          r.rhsStart = size_t(&I - r.code.data());
        rhs = true;
      }
      if (rhs &&
          (I.code == Code::Mk || I.code == Code::MkNum ||
           I.code == Code::MkBool) &&
          I.x[0] < maxN)
        fatalArena("rule", r.name +
                               ": the right-hand side overwrites a register "
                               "of the match (bind)");
      if (rhs && !isRhs(I.code) && !isCompute(I.code))
        fatalArena("rule", r.name + ": " + codeName(I.code) +
                               " after the right-hand side began");
      if (I.code == Code::Result || isConcl(I.code))
        ++results;
      if (isRhs(I.code) && lemma != isConcl(I.code))
        fatalArena("rule", r.name + ": " + codeName(I.code) +
                               (lemma ? " in a lemma" : " in a rewrite rule"));
      if ((I.code == Code::Assume || I.code == Code::Oblige) &&
          (I.imm < 0 || size_t(I.imm) >= premises.size() ||
           premises[size_t(I.imm)].oblige != (I.code == Code::Oblige) ||
           premises[size_t(I.imm)].nodes != I.refs.size()))
        fatalArena("rule", r.name + ": " + codeName(I.code) +
                               " names no premise of that kind and arity");
      if (I.code == Code::FactNe || I.code == Code::FactDiff ||
          I.code == Code::FactRange)
        r.wakeAny = r.wakeStale =
            true; // a fact may become provable after any change
      const uint8_t *x = I.x;
      switch (I.code) {
      case Code::Arg:
      case Code::ArgI: {
        uint8_t d = I.code == Code::Arg ? x[1] : x[2];
        depth[d] = depth[x[0]] < 0 ? -1 : depth[x[0]] + 1;
        parent[d] = x[0];
        if (depth[d] > 0)
          noteRead(depth[d]);
        break;
      }
      case Code::Args:
        ldepth[x[1]] = depth[x[0]] < 0 ? -1 : depth[x[0]] + 1;
        lsrc[x[1]] = x[0];
        break;
      case Code::Sub:
        ldepth[x[3]] = ldepth[x[0]];
        lsrc[x[3]] = lsrc[x[0]];
        break;
      case Code::Elem:
        depth[x[2]] = ldepth[x[0]];
        parent[x[2]] = lsrc[x[0]];
        if (depth[x[2]] > 0)
          noteRead(depth[x[2]]);
        break;
      case Code::Op:
        opOf[x[0]] = I.op;
        testAt(x[0], I.op);
        break;
      case Code::Num:
        testAt(x[0], Op::Num);
        break;
      case Code::Same:
        r.needsHashcons = true;
        r.wakeAny = true;
        break;
      case Code::NSame:
      case Code::NotOp:
      case Code::OpIn2:
        // node identity and negative tests: any change may matter
        r.wakeAny = true;
        break;
      case Code::KeyLt: // the term order: also a key that changed below
        r.wakeAny = r.wakeStale = true;
        break;
      case Code::Mk:
      case Code::MkNum:
      case Code::MkBool:
        depth[x[0]] = -1;
        break;
      default:
        break;
      }
    }
    // the engine wakes two levels of users of a changed node; a program that
    // reads deeper (lindiff: the linear cone) learns of a change below by
    // the stale term keys
    const bool deep = r.depth > 2 || llvm::any_of(r.code, [](const Instr &I) {
                        return I.code == Code::LinDiff;
                      });
    if (r.wakeAny && deep)
      r.wakeStale = true;
    if (results != 1)
      fatalArena("rule", r.name + (lemma ? ": exactly one conclusion"
                                         : ": exactly one result"));
    r.nodeRegs = maxN;
  }
  // needsCancel says every proof of the lemma needs a difference that
  // cancels. Through a diff fact that holds only if every diff lemma does
  // (one mod 2^t, t below the width, proves pairs that do not cancel)
  for (const RuleDef &r : rules) {
    if (!r.needsCancel)
      continue;
    if (r.lemma == FactKind::NumKinds || factNodes(r.lemma) != 2)
      fatalArena("rule", r.name + ": needsCancel on a rule that is not a "
                                  "lemma over two nodes");
    if (llvm::none_of(r.code,
                      [](const Instr &I) { return I.code == Code::FactDiff; }))
      continue;
    for (unsigned id : byAtom[size_t(FactKind::Diff)])
      if (!rules[id].needsCancel)
        fatalArena("rule", r.name +
                               ": needsCancel, but it cites a diff fact "
                               "and the diff lemma " +
                               rules[id].name + " has no needsCancel");
  }
  for (RuleDef &r : rules)
    r.obligation = "";
  applyObligations(*this);
  // byOp is the port order: ids, but a rule with `before` goes right
  // before the first rule of that name at its operator
  for (unsigned id = 0; id < rules.size(); ++id) {
    const RuleDef &r = rules[id];
    if (r.before.empty())
      continue;
    auto &v = byOp[size_t(r.root)];
    auto named = [&](unsigned k) { return rules[k].name == r.before; };
    auto me = std::find(v.begin(), v.end(), id);
    if (me == v.end() || std::find_if(v.begin(), v.end(), named) == v.end())
      fatalArena("rule", r.name + ": before names no rule of its operator: " +
                             r.before);
    v.erase(me);
    v.insert(std::find_if(v.begin(), v.end(), named), id);
  }
  // lookahead: the follow-up rules by name (every single-root rule of the
  // name; a follow-up is tried in the port order of its target's operator)
  for (RuleDef &r : rules)
    for (Enable &e : r.enables) {
      e.ids.clear();
      for (const std::string &name : e.rules) {
        bool found = false;
        for (unsigned k = 0; k < rules.size(); ++k)
          if (rules[k].name == name && !rules[k].group &&
              !rules[k].usersGroup) {
            e.ids.push_back(k);
            found = true;
          }
        if (!found)
          fatalArena("rule", r.name + ": enables no rule named " + name);
      }
      std::sort(e.ids.begin(), e.ids.end());
      e.ids.erase(std::unique(e.ids.begin(), e.ids.end()), e.ids.end());
    }
  // per-rule costs (docs/design/Arena.md, "Per-rule costs"): the policy
  // compares the gains of a node's candidates, so the rules of an operator
  // share one cost; a joint step is costed with one cost, the run's
  for (unsigned o = 0; o < byOp.size(); ++o)
    for (unsigned id : byOp[o])
      if (rules[id].cost != rules[byOp[o].front()].cost)
        fatalArena("rule", rules[id].name + ": its cost is not that of " +
                               rules[byOp[o].front()].name +
                               ", a rule of the same operator");
  for (const RuleDef &r : rules) {
    if (r.cost && (r.group || r.usersGroup))
      fatalArena("rule", r.name + ": a group rule with a cost of its own");
    if (r.cost && !r.enables.empty())
      fatalArena("rule", r.name + ": a rule with a cost of its own enables "
                                  "follow-ups");
    for (const Enable &e : r.enables)
      for (unsigned k : e.ids)
        if (rules[k].cost)
          fatalArena("rule", r.name + ": enables " + rules[k].name +
                                 ", a rule with a cost of its own");
  }
}

namespace {
/// one instruction as JSON (the rule file's and the canonical text's form)
void instrJson(llvm::json::OStream &j, const Instr &I,
               const std::vector<PremiseDef> &premises) {
  j.object([&] {
    j.attribute("i", codeName(I.code));
    const unsigned k = kCodes[unsigned(I.code)].regs;
    j.attributeArray("x", [&] {
      for (unsigned q = 0; q < k; ++q)
        j.value(I.x[q]);
    });
    if (I.op != Op::NumOps)
      j.attribute("op", opInfo(I.op).name);
    if (I.code == Code::Arity || I.code == Code::Arg ||
        I.code == Code::IConst || I.code == Code::MkBool)
      j.attribute("imm", I.imm);
    if (I.code == Code::OpIn2)
      j.attributeArray("ops", [&] {
        for (unsigned o = 0; o < unsigned(Op::NumOps); ++o)
          if (I.mask & (uint64_t(1) << o))
            j.value(opInfo(Op(o)).name);
      });
    if (I.code == Code::Mk) {
      j.attributeArray("refs", [&] {
        for (const Ref &f : I.refs)
          j.arrayBegin(), j.value(f.list ? "l" : "n"), j.value(f.r),
              j.arrayEnd();
      });
      j.attributeArray("params", [&] {
        for (uint8_t p : I.params)
          j.value(p);
      });
      if (I.collapse)
        j.attribute("collapse", true);
    }
    if (I.code == Code::Assume || I.code == Code::Oblige) {
      j.attribute("premise", premises[size_t(I.imm)].name);
      j.attributeArray("refs", [&] {
        for (const Ref &f : I.refs)
          j.value(f.r);
      });
    }
    if (searchOnly(I.code))
      j.attribute("search", true);
  });
}

/// the premises a program names, in first-use order
std::vector<unsigned> premisesOf(const RuleDef &r) {
  std::vector<unsigned> out;
  for (const Instr &I : r.code)
    if ((I.code == Code::Assume || I.code == Code::Oblige) &&
        std::find(out.begin(), out.end(), unsigned(I.imm)) == out.end())
      out.push_back(unsigned(I.imm));
  return out;
}

void premiseJson(llvm::json::OStream &j, const PremiseDef &p) {
  j.object([&] {
    j.attribute("name", p.name);
    j.attribute("kind", p.oblige ? "oblige" : "assume");
    j.attribute("nodes", p.nodes);
    j.attribute("statement", p.statement);
    j.attribute("smt", p.smt);
  });
}

uint64_t fnv1a(llvm::StringRef bytes) {
  uint64_t h = 0xcbf29ce484222325ULL;
  for (unsigned char c : bytes) {
    h ^= c;
    h *= 0x100000001b3ULL;
  }
  return h;
}
std::string fnvName(uint64_t h) {
  std::string s;
  llvm::raw_string_ostream os(s);
  os << "fnv1a64:" << llvm::format_hex_no_prefix(h, 16);
  return s;
}
} // namespace

std::string RuleSet::json() const {
  std::string out;
  llvm::raw_string_ostream os(out);
  llvm::json::OStream j(os);
  j.object([&] {
    j.attribute("machine", kMachineVersion);
    j.attributeArray("premises", [&] {
      for (const PremiseDef &p : premises)
        premiseJson(j, p);
    });
    j.attributeArray("rules", [&] {
      for (unsigned id = 0; id < rules.size(); ++id) {
        const RuleDef &r = rules[id];
        j.object([&] {
          j.attribute("id", id);
          j.attribute("name", r.name);
          const bool lemma = r.lemma != FactKind::NumKinds;
          j.attribute("root", lemma ? "" : opInfo(r.root).name);
          j.attribute("class", r.cls);
          if (!r.option.empty())
            j.attribute("option", r.option);
          if (lemma) {
            j.attribute("kind", "lemma");
            j.attribute("atom", factKindName(r.lemma));
          } else {
            j.attribute("gate", gateName(r.gate));
            j.attribute("pre", argPreName(r.pre));
            j.attribute("measure", r.measure);
            j.attributeArray("after", [&] {
              for (const std::string &a : r.after)
                j.value(a);
            });
            if (!r.before.empty())
              j.attribute("before", r.before);
            j.attribute("hashcons", r.needsHashcons);
          }
          if (r.builtin || r.group || r.usersGroup) {
            // a group rule is checked as a builtin: its label, its root
            j.attribute("kind", "builtin");
            j.attribute("builtin", r.builtinName);
            j.attributeArray("labels", [&] {
              for (const std::string &l : r.labels)
                j.value(l);
            });
            return;
          }
          if (!lemma)
            j.attribute("kind", "program");
          j.attributeObject("obligation", [&] {
            j.attribute("status", r.obligation);
            j.attribute("hash", obligationHash(id));
          });
          j.attributeArray("code", [&] {
            for (const Instr &I : r.code)
              instrJson(j, I, premises);
          });
        });
      }
    });
  });
  os << "\n";
  return out;
}

std::string RuleSet::ruleCanon(unsigned id) const {
  // sorted keys, no spaces: the text utils/arena-obligations.py computes
  // from the rule file with json.dumps(sort_keys=True, separators=(",",
  // ":")); llvm::json prints an Object's keys sorted
  const RuleDef &r = rules[id];
  std::string body;
  {
    llvm::raw_string_ostream os(body);
    llvm::json::OStream j(os);
    j.array([&] {
      for (const Instr &I : r.code)
        instrJson(j, I, premises);
    });
  }
  std::string prem;
  {
    llvm::raw_string_ostream os(prem);
    llvm::json::OStream j(os);
    j.array([&] {
      for (unsigned k : premisesOf(r))
        premiseJson(j, premises[k]);
    });
  }
  llvm::json::Object o;
  o["machine"] = kMachineVersion;
  o["root"] = r.lemma != FactKind::NumKinds ? "" : opInfo(r.root).name;
  o["atom"] = r.lemma != FactKind::NumKinds ? factKindName(r.lemma) : "";
  o["code"] = llvm::cantFail(llvm::json::parse(body));
  o["premises"] = llvm::cantFail(llvm::json::parse(prem));
  std::string out;
  llvm::raw_string_ostream os(out);
  os << llvm::json::Value(std::move(o));
  return out;
}

std::string RuleSet::obligationHash(unsigned id) const {
  const RuleDef &r = rules[id];
  if (r.builtin || r.group || r.usersGroup)
    return "";
  return fnvName(fnv1a(ruleCanon(id)));
}

std::string RuleSet::hash() const {
  // FNV-1a, 64 bit, over the rule file's bytes
  return fnvName(fnv1a(json()));
}

namespace {
/// The recorded obligation statuses (utils/arena-obligations.py
/// --emit-table writes the file): name, obligation hash, status.
struct ObligationRow {
  const char *name, *hash, *status;
};
const ObligationRow kObligations[] = {
#include "ArenaObligations.def"
    {nullptr, nullptr, nullptr},
};
} // namespace

void applyObligations(RuleSet &rs) {
  for (unsigned id = 0; id < rs.rules.size(); ++id) {
    RuleDef &r = rs.rules[id];
    if (r.builtin || r.group || r.usersGroup)
      continue;
    const std::string h = rs.obligationHash(id);
    r.obligation = "unproved";
    for (const ObligationRow &row : kObligations)
      if (row.name && r.name == row.name && h == row.hash)
        r.obligation = row.status;
  }
}

//===----------------------------------------------------------------------===//
// Machine
//===----------------------------------------------------------------------===//

Sort Machine::sortOf(NodeId n) {
  if (planned(n))
    return planNode(n).sort;
  Sort s = m_A.sort(n);
  if (!s.known() && m_resolve)
    s = m_resolve(n);
  return s;
}

bool Machine::numVal64(NodeId n, uint64_t &v) {
  if (planned(n)) {
    const PlanNode &p = planNode(n);
    if (p.op != Op::Num || p.sort.width() > 64)
      return false;
    v = mpz_get_ui(p.num.get_mpz_t()); // reduced mod 2^w: fits
    return true;
  }
  if (m_A.op(n) != Op::Num)
    return false;
  const unsigned w = m_A.sort(n).width();
  if (w > 64 || !m_A.numSmall(n, v))
    return false;
  v &= lowMask(w);
  return true;
}

bool Machine::numVal(NodeId n, mpz_class &v) {
  uint64_t u;
  if (numVal64(n, u)) { // the common case, without the GMP arithmetic
    v = mpz_class((unsigned long)u);
    return true;
  }
  if (planned(n)) {
    if (planNode(n).op != Op::Num)
      return false;
    v = planNode(n).num;
    return true;
  }
  if (m_A.op(n) != Op::Num)
    return false;
  v = modPow2(m_A.numValue(n), m_A.sort(n).width());
  return true;
}

NodeId Machine::mk(Op op, llvm::ArrayRef<NodeId> args, uint64_t param,
                   unsigned width) {
  if (m_dry) {
    // the sort as the build infers it (unknown argument sorts resolved only
    // when the arguments' sorts as recorded do not decide, as below)
    PlanNode p;
    p.op = op;
    p.param = param;
    p.args.assign(args.begin(), args.end());
    bool anyPlanned = false;
    llvm::SmallVector<Sort, 8> ss;
    auto sorts = [&](bool resolve) {
      ss.clear();
      for (NodeId a : args)
        ss.push_back(planned(a) ? planNode(a).sort
                     : resolve  ? sortOf(a)
                                : m_A.sort(a));
    };
    for (NodeId a : args)
      anyPlanned |= planned(a);
    if (op == Op::ZExt || op == Op::SExt) {
      p.param = 0; // as the build (mkShared(op, bv(width), 0, args))
      p.sort = Sort::bv(width);
    } else {
      sorts(false);
      p.sort = Arena::inferSortOf(op, ss, param);
      if (!p.sort.known()) {
        sorts(true);
        p.sort = Arena::inferSortOf(op, ss, param);
      }
      if (!p.sort.known())
        dryGiveUp(); // the build stops with arena.sort
    }
    NodeId hit;
    if (!anyPlanned && p.sort.known()) {
      hit = m_A.lookupShared(op, p.sort, param, args);
      // whether it exists: looked up again to validate (a fanout does not
      // tell: a re-sort replaces a user of the arguments by another)
      if (m_reads)
        m_reads->apps.push_back({op, p.sort, param, p.args, hit});
    }
    return lookupOrPlan(std::move(p), hit);
  }
  if (op == Op::ZExt || op == Op::SExt)
    return m_A.mkShared(op, Sort::bv(width), 0, args);
  Sort s = m_A.inferSort(op, args, param);
  if (!s.known()) {
    for (NodeId a : args)
      (void)sortOf(a); // the resolver records it in the arena
    s = m_A.inferSort(op, args, param);
  }
  if (!s.known())
    fatalArena("sort", std::string("rule mk: no sort for ") + opInfo(op).name);
  return m_A.mkShared(op, s, param, args);
}

NodeId Machine::mkNum(const mpz_class &v, unsigned w) {
  if (m_dry) {
    PlanNode p;
    p.op = Op::Num;
    p.sort = Sort::bv(w);
    p.num = modPow2(v, w);
    const NodeId hit = m_A.lookupNum(p.num, w);
    if (m_reads)
      m_reads->leaves.push_back({Op::Num, w, p.num, hit});
    return lookupOrPlan(std::move(p), hit);
  }
  return m_A.mkNumShared(modPow2(v, w), w);
}

NodeId Machine::mkBool(bool b) {
  if (m_dry) {
    PlanNode p;
    p.op = b ? Op::True : Op::False;
    p.sort = Sort::boolean();
    const NodeId hit = m_A.lookupShared(p.op, p.sort, 0, {});
    if (m_reads)
      m_reads->leaves.push_back({p.op, 0, mpz_class(0L), hit});
    return lookupOrPlan(std::move(p), hit);
  }
  return m_A.mkBool(b);
}

NodeId Machine::lookupOrPlan(PlanNode &&p, NodeId hit) {
  if (hit.valid())
    return hit;
  // a node planned earlier in the run (the build's mkShared finds the
  // tentative node it made)
  for (size_t i = 0; i < m_plan.size(); ++i) {
    const PlanNode &q = m_plan[i];
    if (q.op == p.op && q.sort == p.sort && q.param == p.param &&
        q.args == p.args && (p.op != Op::Num || q.num == p.num))
      return NodeId(kPlanBase + uint32_t(i));
  }
  uint32_t rank = 0;
  for (NodeId a : p.args)
    rank = std::max(rank, rankOf(a) + 1);
  p.rank = rank;
  m_plan.push_back(std::move(p));
  return NodeId(kPlanBase + uint32_t(m_plan.size() - 1));
}

uint32_t Machine::fanoutOf(NodeId n) {
  uint32_t f = m_A.fanout(n);
  if (m_fanGuard)
    m_fanRead = true;
  if (m_fanShared)
    f = std::max<uint32_t>(f, 2);
  if (m_reads)
    m_reads->fanouts.push_back({n.v, f});
  return f;
}

bool Machine::keyDry(NodeId n, uint64_t &k) {
  if (!planned(n)) {
    k = m_A.termKey(n);
    return true;
  }
  if (planNode(n).key) {
    k = planNode(n).key;
    return true;
  }
  llvm::SmallVector<uint64_t, 4> ks;
  for (NodeId a : planNode(n).args) {
    uint64_t ka;
    if (!keyDry(a, ka))
      return false;
    ks.push_back(ka);
  }
  const PlanNode &p = planNode(n);
  if (!Arena::termKeyOfParts(p.op, p.sort, p.param, ks, k))
    return false;
  m_plan[n.v - kPlanBase].key = k;
  return true;
}

bool Machine::orderLessDry(NodeId x, NodeId y) {
  // termCompare's top level only: its lexicographic levels are not mirrored
  static_assert(Arena::kLexDepth == 0,
                "orderLessDry mirrors termCompare at kLexDepth 0 only");
  if (x == y)
    return false;
  const bool nx = opOf(x) == Op::Num, ny = opOf(y) == Op::Num;
  if (nx || ny)
    return !nx && ny;
  if (!planned(x) && !planned(y))
    return m_A.termLess(x, y);
  // termCompare's top level: the shallow parts, then the term keys (a
  // planned node is no Atom, Opaque or Num: termKeyOfParts says so)
  auto cmp = [](auto a, auto b) { return a < b ? -1 : a > b ? 1 : 0; };
  int c;
  if (planned(x) && planned(y)) {
    const PlanNode &p = planNode(x), &q = planNode(y);
    c = cmp(uint8_t(p.op), uint8_t(q.op));
    if (!c)
      c = cmp(p.sort.raw, q.sort.raw);
    if (!c)
      c = cmp(p.param, q.param);
    if (!c)
      c = cmp(p.args.size(), q.args.size());
  } else {
    const NodeId pn = planned(x) ? x : y, rn = planned(x) ? y : x;
    const PlanNode &p = planNode(pn);
    c = m_A.shallowCompareParts(p.op, p.sort, p.param, uint32_t(p.args.size()),
                                rn);
    if (pn != x)
      c = -c;
  }
  uint64_t kx = 0, ky = 0;
  if (!keyDry(x, kx) || !keyDry(y, ky)) {
    dryGiveUp();
    return false;
  }
  if (c)
    return c < 0;
  if (kx != ky)
    return kx < ky;
  dryGiveUp(); // termLess would compare the structure, or tie by id
  return false;
}

bool Machine::dryBuild(const RuleDef &r, Candidate &c, NodeId &out,
                       const char *&label, DryReads *reads, bool &unsupported) {
  unsupported = true;
  if (!r.estimate || m_A.size() >= kPlanBase)
    return false;
  label = r.name.c_str();
  m_dry = true;
  m_dryFail = false;
  m_plan.clear();
  m_failed.clear(); // prove's failures, per build (as build() and match())
  m_reads = reads;
  out = NodeId();
  const bool built = r.estimate(*this, r, c, out, label);
  m_dry = false;
  m_reads = nullptr;
  const bool failed = m_dryFail;
  m_dryFail = false;
  if (failed)
    return false;
  unsupported = false;
  return built;
}

bool estimateProgram(Machine &M, const RuleDef &r, Candidate &c, NodeId &out,
                     const char *&label) {
  label = r.name.c_str();
  for (unsigned k = 0; k < Machine::kNodeRegs; ++k)
    M.m_n[k] = NodeId();
  M.m_n[0] = c.root;
  M.m_rule = &r;
  M.m_f = &c.rec;
  M.m_top = &c.rec;
  M.m_build = true;
  M.m_lemma = false;
  M.m_advPos = 0;
  M.m_hintPos = 0; // a fact instruction reads the hints, as build()
  M.m_out = NodeId();
  if (!M.exec(0)) {
    if (M.dryFailed())
      return false;
    fatalArena("rule", r.name + ": a candidate does not replay its match");
  }
  out = M.m_out;
  return true;
}

bool estimateBuiltin(Machine &M, const RuleDef &r, Candidate &c, NodeId &out,
                     const char *&label) {
  return r.builtin(M, c.root, out, c.rec, label);
}

bool DryReads::valid(Arena &A) const {
  for (auto [n, f] : fanouts)
    if (!A.alive(NodeId(n)) || A.fanout(NodeId(n)) != f)
      return false;
  for (auto [n, fa] : zeroAll)
    if (A.fanoutAll(NodeId(n)) != fa)
      return false;
  for (const App &a : apps) {
    for (NodeId x : a.args)
      if (!A.alive(x)) // (lookupShared needs live arguments)
        return false;
    if (A.lookupShared(a.op, a.sort, a.param, a.args) != a.hit)
      return false;
  }
  for (const Leaf &l : leaves) {
    const NodeId hit = l.op == Op::Num
                           ? A.lookupNum(l.v, l.width)
                           : A.lookupShared(l.op, Sort::boolean(), 0, {});
    if (hit != l.hit)
      return false;
  }
  for (const auto &[n, us] : users) {
    if (!A.alive(NodeId(n)))
      return false;
    std::vector<uint32_t> now;
    for (auto [u, slot] : A.users(NodeId(n))) {
      (void)slot;
      now.push_back(u.v);
    }
    std::sort(now.begin(), now.end());
    if (now != us)
      return false;
  }
  return true;
}

bool Machine::match(const RuleDef &r, NodeId root, Candidate &c) {
  c.root = root;
  c.rec.cls = r.cls.c_str();
  m_failed.clear();
  // a rule of a machine option that is off proposes nothing (search only:
  // the checker replays it either way)
  if (!option(r.option))
    return false;
  if (r.builtin) {
    c.rec.bind.assign({root.v});
    return m_A.op(root) == r.root;
  }
  for (unsigned k = 0; k < kNodeRegs; ++k)
    m_n[k] = NodeId();
  m_n[0] = root;
  m_rule = &r;
  m_f = &c.rec;
  m_top = &c.rec;
  m_build = false;
  m_lemma = false;
  m_out = NodeId();
  if (!exec(0))
    return false;
  c.rec.bind.clear();
  for (unsigned k = 0; k < r.nodeRegs; ++k)
    c.rec.bind.push_back(m_n[k].v);
  return true;
}

bool Machine::build(const RuleDef &r, Candidate &c, NodeId &out,
                    const char *&label) {
  label = r.name.c_str();
  m_failed.clear();
  if (r.builtin) {
    m_top = &c.rec;
    return r.builtin(*this, c.root, out, c.rec, label);
  }
  for (unsigned k = 0; k < kNodeRegs; ++k)
    m_n[k] = NodeId();
  m_n[0] = c.root;
  m_rule = &r;
  m_f = &c.rec;
  m_top = &c.rec;
  m_build = true;
  m_lemma = false;
  m_advPos = 0;
  m_hintPos = 0;
  m_out = NodeId();
  if (!exec(0))
    fatalArena("rule", r.name + ": a candidate does not replay its match");
  out = m_out;
  return true;
}

bool Machine::exec(size_t pc) {
  const std::vector<Instr> &code = m_rule->code;
  for (; pc < code.size(); ++pc) {
    if (!m_build && !m_lemma && pc == m_rule->rhsStart)
      return true; // the match is complete; the builder runs at commit
    const Instr &I = code[pc];
    const uint8_t *x = I.x;
    switch (I.code) {
    case Code::Op:
      if (m_A.op(m_n[x[0]]) != I.op)
        return false;
      break;
    case Code::Arity:
      if (int64_t(m_A.arity(m_n[x[0]])) != I.imm)
        return false;
      break;
    case Code::Arg:
      if (I.imm < 0 || uint64_t(I.imm) >= m_A.arity(m_n[x[0]]))
        return false;
      m_n[x[1]] = m_A.arg(m_n[x[0]], unsigned(I.imm));
      break;
    case Code::ArgI: {
      uint64_t k;
      if (!small(m_i[x[1]], k) || k >= m_A.arity(m_n[x[0]]))
        return false;
      m_n[x[2]] = m_A.arg(m_n[x[0]], unsigned(k));
      break;
    }
    case Code::Args: {
      auto a = m_A.args(m_n[x[0]]);
      m_l[x[1]].assign(a.begin(), a.end());
      break;
    }
    case Code::Width: {
      unsigned w = widthOf(m_n[x[0]]);
      if (!w)
        return false;
      m_i[x[1]] = mpz_class(static_cast<unsigned long>(w));
      break;
    }
    case Code::Hi:
    case Code::Lo:
      if (m_A.op(m_n[x[0]]) != Op::Extract)
        return false;
      m_i[x[1]] = mpz_class(static_cast<unsigned long>(
          I.code == Code::Hi ? m_A.extractHi(m_n[x[0]])
                             : m_A.extractLo(m_n[x[0]])));
      break;
    case Code::Num:
      if (!numVal(m_n[x[0]], m_i[x[1]]))
        return false;
      break;
    case Code::Same:
      if (m_n[x[0]] != m_n[x[1]])
        return false;
      break;
    case Code::Len:
      m_i[x[1]] = mpz_class(static_cast<unsigned long>(m_l[x[0]].size()));
      break;
    case Code::Sub: {
      uint64_t a, b;
      const auto &l = m_l[x[0]];
      if (!small(m_i[x[1]], a) || !small(m_i[x[2]], b) || a > b || b > l.size())
        return false;
      llvm::SmallVector<NodeId, 8> s(l.begin() + a, l.begin() + b);
      m_l[x[3]] = std::move(s);
      break;
    }
    case Code::Elem: {
      uint64_t k;
      if (!small(m_i[x[1]], k) || k >= m_l[x[0]].size())
        return false;
      m_n[x[2]] = m_l[x[0]][k];
      break;
    }
    case Code::Pick: {
      const unsigned n = m_A.arity(m_n[x[0]]);
      if (m_build) { // replay: the index is the advice
        if (m_advPos >= m_f->adv.size() || m_f->adv[m_advPos] < 0 ||
            uint64_t(m_f->adv[m_advPos]) >= n)
          return false;
        m_i[x[1]] = mpz_class(static_cast<unsigned long>(m_f->adv[m_advPos++]));
        break;
      }
      const size_t mark = m_f->adv.size();
      for (unsigned k = 0; k < n; ++k) {
        m_i[x[1]] = mpz_class(static_cast<unsigned long>(k));
        m_f->adv.push_back(k);
        if (exec(pc + 1))
          return true;
        m_f->adv.resize(mark);
      }
      return false;
    }
    case Code::IConst:
      m_i[x[0]] = mpz_class(static_cast<long>(I.imm));
      break;
    case Code::IAdd:
      mpz_add(m_i[x[0]].get_mpz_t(), m_i[x[1]].get_mpz_t(),
              m_i[x[2]].get_mpz_t());
      break;
    case Code::ISub:
      mpz_sub(m_i[x[0]].get_mpz_t(), m_i[x[1]].get_mpz_t(),
              m_i[x[2]].get_mpz_t());
      break;
    case Code::IMul:
      mpz_mul(m_i[x[0]].get_mpz_t(), m_i[x[1]].get_mpz_t(),
              m_i[x[2]].get_mpz_t());
      break;
    case Code::IShl:
    case Code::IShr: {
      uint64_t k;
      if (!small(m_i[x[2]], k))
        return false;
      if (I.code == Code::IShl)
        mpz_mul_2exp(m_i[x[0]].get_mpz_t(), m_i[x[1]].get_mpz_t(), k);
      else
        mpz_fdiv_q_2exp(m_i[x[0]].get_mpz_t(), m_i[x[1]].get_mpz_t(), k);
      break;
    }
    case Code::INeg:
      mpz_neg(m_i[x[0]].get_mpz_t(), m_i[x[1]].get_mpz_t());
      break;
    case Code::IMod:
    case Code::ISExt: {
      uint64_t w;
      if (!small(m_i[x[2]], w) || (I.code == Code::ISExt && w == 0))
        return false;
      mpz_class v = modPow2(m_i[x[1]], unsigned(w));
      if (I.code == Code::ISExt && v >= pow2(unsigned(w - 1)))
        v = v - pow2(unsigned(w));
      m_i[x[0]] = v;
      break;
    }
    case Code::IEq:
      if (m_i[x[0]] != m_i[x[1]])
        return false;
      break;
    case Code::INe:
      if (m_i[x[0]] == m_i[x[1]])
        return false;
      break;
    case Code::ILt:
      if (!(m_i[x[0]] < m_i[x[1]]))
        return false;
      break;
    case Code::ILe:
      if (!(m_i[x[0]] <= m_i[x[1]]))
        return false;
      break;
    case Code::NSame:
      if (m_n[x[0]] == m_n[x[1]])
        return false;
      break;
    case Code::NotOp:
      if (m_A.op(m_n[x[0]]) == I.op)
        return false;
      break;
    case Code::OpIn2:
      if (!(I.mask & (bit(m_A.op(m_n[x[0]])) | bit(m_A.op(m_n[x[1]])))))
        return false;
      break;
    case Code::KeyLt:
      if (!m_A.termLess(m_n[x[0]], m_n[x[1]]))
        return false;
      break;
    case Code::Mk: {
      llvm::SmallVector<NodeId, 8> args;
      for (const Ref &f : I.refs) {
        if (f.list)
          args.append(m_l[f.r].begin(), m_l[f.r].end());
        else
          args.push_back(m_n[f.r]);
      }
      if (args.empty())
        fatalArena("rule", "mk with no argument");
      if (I.collapse && args.size() == 1) {
        m_n[x[0]] = args[0];
        break;
      }
      // a binary AC node in the order the AC builtins give (the term order,
      // a numeral last), so a right-hand side meets the normal form of its
      // AC node when one exists; the checker's mk finds either order
      if (opInfo(I.op).ac && args.size() == 2 &&
          (m_dry ? orderLessDry(args[1], args[0])
                 : orderLess(m_A, args[1], args[0])))
        std::swap(args[0], args[1]);
      if (m_dry && m_dryFail)
        return false;
      uint64_t param = 0, hi = 0, lo = 0, w = 0;
      if (I.op == Op::Extract) {
        if (I.params.size() != 2 || !small(m_i[I.params[0]], hi) ||
            !small(m_i[I.params[1]], lo))
          fatalArena("rule", "mk extract: bad bounds");
        param = (hi << 32) | lo;
      } else if (I.op == Op::ZExt || I.op == Op::SExt) {
        if (I.params.size() != 1 || !small(m_i[I.params[0]], w))
          fatalArena("rule", "mk extension: bad width");
      }
      m_n[x[0]] = mk(I.op, args, param, unsigned(w));
      break;
    }
    case Code::MkNum: {
      uint64_t w;
      if (!small(m_i[x[2]], w) || w == 0)
        fatalArena("rule", "mknum: bad width");
      m_n[x[0]] = mkNum(m_i[x[1]], unsigned(w));
      break;
    }
    case Code::MkBool:
      m_n[x[0]] = mkBool(I.imm != 0);
      break;
    case Code::Result:
      m_out = m_n[x[0]];
      break;
    case Code::LinDiff: {
      mpz_class t, c;
      if (!linDiff(m_n[x[0]], m_n[x[1]], t, c))
        return false;
      m_i[x[2]] = t;
      m_i[x[3]] = c;
      break;
    }
    case Code::FactNe:
    case Code::FactDiff:
    case Code::FactRange:
    case Code::Assume:
    case Code::Oblige:
      if (!execFact(I))
        return false;
      break;
    case Code::ConclNe:
    case Code::ConclDiff:
    case Code::ConclRange: {
      // the conclusion must be the atom asked for: its nodes are the inputs
      Lemma &l = *m_concl;
      const FactKind k = conclKind(I.code);
      if (k != l.kind || l.nodes[0] != m_n[x[0]].v ||
          (k != FactKind::Range && l.nodes[1] != m_n[x[1]].v))
        return false;
      l.ints.clear();
      if (k == FactKind::Diff)
        l.ints.push_back(modPow2(m_i[x[2]], widthOf(m_n[x[0]])));
      else if (k == FactKind::Range)
        l.ints.append({m_i[x[1]], m_i[x[2]]});
      m_out = m_n[x[0]];
      break;
    }
    case Code::NumCodes:
      fatalArena("rule", "bad instruction");
    }
  }
  return m_out.valid();
}

//===----------------------------------------------------------------------===//
// Facts (P3b)
//===----------------------------------------------------------------------===//

void Machine::setOption(const std::string &name, bool on) {
  auto it = std::find(m_options.begin(), m_options.end(), name);
  if (on && it == m_options.end())
    m_options.push_back(name);
  else if (!on && it != m_options.end())
    m_options.erase(it);
}
bool Machine::option(const std::string &name) const {
  return name.empty() ||
         std::find(m_options.begin(), m_options.end(), name) != m_options.end();
}

namespace {
/// the leaves of the nested sum \p s by a walk (Machine::sumLeaves without
/// the memo): false when there are more than \p cap
bool walkSumLeaves(const Arena &A, NodeId s, size_t cap,
                   llvm::SmallDenseSet<uint32_t, 32> &out) {
  llvm::SmallVector<NodeId, 16> stack{s};
  llvm::SmallDenseSet<uint32_t, 16> seen;
  while (!stack.empty()) {
    const NodeId x = stack.pop_back_val();
    if (!seen.insert(x.v).second)
      continue;
    if (A.op(x) == Op::BAdd) {
      for (NodeId y : A.args(x))
        stack.push_back(y);
    } else if (A.op(x) != Op::Num) {
      out.insert(x.v);
      if (out.size() > cap)
        return false;
    }
  }
  return true;
}
} // namespace

bool Machine::sumLeaves(NodeId s, size_t cap, llvm::ArrayRef<uint32_t> &out) {
  assert(m_A.op(s) == Op::BAdd && "sumLeaves of a node that is not a sum");
  SumLeafMemo &m = m_sumLeaves;
  if (m_A.tentative(s)) {
    llvm::SmallDenseSet<uint32_t, 32> leaves;
    if (!walkSumLeaves(m_A, s, cap, leaves))
      return false;
    m.walked.assign(leaves.begin(), leaves.end());
    out = m.walked;
    return true;
  }
  if (m.epoch != m_A.epoch() || m.cap != cap) {
    m.entries.clear();
    m.pool.clear();
    m.epoch = m_A.epoch();
    m.cap = cap;
  }
  // the sums below s first (an explicit stack: nested sums can be deep); a
  // frame unions its arguments' leaves in order and stops over the cap
  struct Frame {
    explicit Frame(NodeId n) : x(n) {}
    NodeId x;
    uint32_t next = 0;
    bool over = false;
    llvm::SmallDenseSet<uint32_t, 32> leaves;
  };
  llvm::SmallVector<Frame, 8> frames;
  if (!m.entries.count(s.v))
    frames.emplace_back(s);
  while (!frames.empty()) {
    Frame &f = frames.back();
    const auto xs = m_A.args(f.x);
    if (!f.over && f.next < xs.size()) {
      const NodeId y = xs[f.next];
      if (m_A.op(y) == Op::BAdd) {
        auto it = m.entries.find(y.v);
        if (it == m.entries.end()) {
          frames.emplace_back(y); // f is not used again before y is done
          continue;
        }
        const SumLeafMemo::Entry e = it->second;
        f.over = e.over;
        for (uint32_t i = 0; i < e.size && !f.over; ++i) {
          f.leaves.insert(m.pool[e.begin + i]);
          f.over = f.leaves.size() > cap;
        }
      } else if (m_A.op(y) != Op::Num) {
        f.leaves.insert(y.v);
        f.over = f.leaves.size() > cap;
      }
      ++f.next;
      continue;
    }
    SumLeafMemo::Entry e;
    e.over = f.over;
    if (!f.over) {
      e.begin = uint32_t(m.pool.size());
      e.size = uint32_t(f.leaves.size());
      m.pool.insert(m.pool.end(), f.leaves.begin(), f.leaves.end());
    }
    m.entries[f.x.v] = e;
    frames.pop_back();
  }
  const SumLeafMemo::Entry e = m.entries.lookup(s.v);
  if (m_check) {
    llvm::SmallDenseSet<uint32_t, 32> leaves;
    const bool within = walkSumLeaves(m_A, s, cap, leaves);
    bool same = within == !e.over && (e.over || leaves.size() == e.size);
    for (uint32_t i = 0; same && i < e.size; ++i)
      same = leaves.count(m.pool[e.begin + i]);
    if (!same)
      fatalArena("sum-leaves", "the memo of a sum's leaves is not its walk",
                 s.v);
  }
  if (e.over)
    return false;
  out = llvm::ArrayRef<uint32_t>(m.pool).slice(e.begin, e.size);
  return true;
}

namespace {
// the coefficients of linDiff: words for widths up to 64 (mod 2^64, so mod
// 2^w), GMP values above
void setVal(uint64_t &k, uint64_t v) { k = v; }
// (mpz_class(unsigned long) spelled out: an assignment from unsigned long goes
// through the signed constructor)
void setVal(mpz_class &k, uint64_t v) { k = mpz_class((unsigned long)v); }
bool numOf(Machine &M, NodeId n, mpz_class &v) { return M.numVal(n, v); }
bool numOf(Machine &M, NodeId n, uint64_t &v) {
  if (M.numVal64(n, v))
    return true;
  mpz_class z; // written as a value outside [0, 2^64)
  if (!M.numVal(n, z))
    return false;
  v = mpz_get_ui(z.get_mpz_t()); // reduced mod 2^w, w <= 64: fits
  return true;
}
/// min(w, tz(k mod 2^w))
unsigned lowZeros(uint64_t k, unsigned w) {
  return k ? std::min<unsigned>(w, llvm::countr_zero(k)) : w;
}
unsigned lowZeros(const mpz_class &k, unsigned w) {
  return k != 0 ? std::min<unsigned>(w, mpz_scan1(k.get_mpz_t(), 0)) : w;
}

/// Machine::linDiff over coefficients K: \p tz and \p c (not reduced). Stops
/// with tz < \p atLeast at the first leaf whose coefficient shows it.
template <class K>
void linWalk(Machine &M, NodeId a, NodeId b, unsigned w, unsigned atLeast,
             unsigned &tz, K &c) {
  const Arena &A = M.arena();
  // multipliers pushed down the linear cone of a and b, popped in decreasing
  // rank (a user ranks above its arguments): when a node is popped all its
  // multipliers are there, next to each other, and are added up. So a
  // shared sum is opened once, and a leaf's coefficient is final.
  struct Item {
    uint32_t rank, id;
    K k;
  };
  llvm::SmallVector<Item, 16> heap;
  auto below = [](const Item &x, const Item &y) {
    return x.rank != y.rank ? x.rank < y.rank : x.id > y.id;
  };
  auto push = [&](NodeId n, K k) {
    heap.push_back({A.rank(n), n.v, std::move(k)});
    std::push_heap(heap.begin(), heap.end(), below);
  };
  auto pop = [&] {
    std::pop_heap(heap.begin(), heap.end(), below);
    return heap.pop_back_val();
  };
  K one, zero, v;
  setVal(one, 1), setVal(zero, 0);
  c = zero;
  tz = w;
  push(a, one);
  push(b, K(zero - one));
  while (!heap.empty()) {
    Item it = pop();
    const NodeId n(it.id);
    while (!heap.empty() && heap.front().id == n.v)
      it.k = it.k + pop().k;
    const K &k = it.k;
    if (k == zero)
      continue;
    if (numOf(M, n, v)) {
      c = c + k * v;
      continue;
    }
    if (M.widthOf(n) == w) {
      const Op op = A.op(n);
      if (op == Op::BAdd) {
        for (NodeId y : A.args(n))
          push(y, k);
        continue;
      }
      if (op == Op::BSub && A.arity(n) == 2) {
        push(A.arg(n, 0), k);
        push(A.arg(n, 1), K(zero - k));
        continue;
      }
      if (op == Op::BNeg && A.arity(n) == 1) {
        push(A.arg(n, 0), K(zero - k));
        continue;
      }
      if (op == Op::BMul) {
        K p = one;
        NodeId var;
        unsigned vars = 0;
        for (NodeId y : A.args(n)) {
          if (numOf(M, y, v))
            p = p * v;
          else
            var = y, ++vars;
        }
        if (vars == 0) {
          c = c + k * p;
          continue;
        }
        if (vars == 1) {
          push(var, K(k * p));
          continue;
        }
      }
    }
    tz = std::min(tz, lowZeros(k, w));
    if (tz < atLeast)
      return;
  }
}
} // namespace

bool Machine::linDiff(NodeId a, NodeId b, mpz_class &t, mpz_class &c) {
  const unsigned w = widthOf(a);
  if (!w || widthOf(b) != w)
    return false;
  unsigned tz;
  if (w <= 64) {
    uint64_t c64;
    linWalk(*this, a, b, w, 0, tz, c64);
    c = mpz_class((unsigned long)(c64 & lowMask(w)));
  } else {
    linWalk(*this, a, b, w, 0, tz, c);
    c = modPow2(c, w);
  }
  t = mpz_class(static_cast<unsigned long>(tz));
  return true;
}

bool Machine::linCancels(NodeId a, NodeId b) {
  const unsigned w = widthOf(a);
  if (!w || widthOf(b) != w)
    return false;
  unsigned tz;
  if (w <= 64) {
    uint64_t c;
    linWalk(*this, a, b, w, w, tz, c);
  } else {
    mpz_class c;
    linWalk(*this, a, b, w, w, tz, c);
  }
  return tz == w;
}

const Lemma *Machine::atomOf(FactId id) const {
  if (id.v & Firing::kPendingFact) {
    const size_t k = id.v & ~Firing::kPendingFact;
    return m_top && k < m_top->lemmas.size() ? &m_top->lemmas[k] : nullptr;
  }
  auto it = m_byId.find(id.v);
  return it == m_byId.end() ? nullptr : &it->second;
}

bool Machine::execFact(const Instr &I) {
  const uint8_t *x = I.x;
  if (I.code == Code::Assume || I.code == Code::Oblige) {
    PremiseUse u;
    u.name = m_rules->premises[size_t(I.imm)].name.c_str();
    u.oblige = I.code == Code::Oblige;
    for (const Ref &f : I.refs)
      u.nodes.push_back(m_n[f.r].v);
    // replay (build) records them again: keep each use once
    if (std::find(m_f->premises.begin(), m_f->premises.end(), u) ==
        m_f->premises.end())
      m_f->premises.push_back(u);
    return true;
  }
  const FactKind k = I.code == Code::FactNe     ? FactKind::Ne
                     : I.code == Code::FactDiff ? FactKind::Diff
                                                : FactKind::Range;
  llvm::SmallVector<NodeId, 2> nodes{m_n[x[0]]};
  if (k != FactKind::Range)
    nodes.push_back(m_n[x[1]]);
  const Lemma *atom = nullptr;
  if (m_build) { // replay: the fact is the next hint
    if (m_hintPos >= m_f->hints.size())
      return false;
    atom = atomOf(m_f->hints[m_hintPos++]);
    if (!atom || atom->kind != k)
      return false;
    for (size_t q = 0; q < nodes.size(); ++q)
      if (atom->nodes[q] != nodes[q].v)
        return false;
  } else {
    FactId id(0);
    llvm::SmallVector<mpz_class, 2> ints;
    if (!prove(*m_top, k, nodes, id, ints))
      return false;
    m_f->hints.push_back(id);
    atom = atomOf(id);
  }
  if (k == FactKind::Diff)
    m_i[x[2]] = atom->ints[0];
  else if (k == FactKind::Range)
    m_i[x[1]] = atom->ints[0], m_i[x[2]] = atom->ints[1];
  return true;
}

bool Machine::prove(Firing &top, FactKind k, llvm::ArrayRef<NodeId> nodes,
                    FactId &id, llvm::SmallVectorImpl<mpz_class> &ints) {
  if (!m_rules || nodes.size() != factNodes(k))
    return false;
  // a dry run's planned node is not in the arena: the lemma programs read
  // it there; the candidate is built instead
  for (NodeId n : nodes)
    if (planned(n)) {
      dryGiveUp();
      return false;
    }
  const auto key = std::make_tuple(uint8_t(k), nodes[0].v,
                                   nodes.size() > 1 ? nodes[1].v : 0u);
  auto it = m_stated.find(key);
  if (it != m_stated.end()) {
    id = it->second.id;
    ints.assign(it->second.ints.begin(), it->second.ints.end());
    return true;
  }
  for (size_t q = 0; q < top.lemmas.size(); ++q) {
    const Lemma &l = top.lemmas[q];
    if (l.kind == k && l.nodes[0] == nodes[0].v &&
        (nodes.size() < 2 || l.nodes[1] == nodes[1].v)) {
      id = FactId(Firing::kPendingFact | uint32_t(q));
      ints.assign(l.ints.begin(), l.ints.end());
      return true;
    }
  }
  if (std::find(m_failed.begin(), m_failed.end(), key) != m_failed.end())
    return false;
  // a lemma's facts are proved by lemmas: bounded, against a cycle of
  // lemma programs that cite each other
  if (m_proveDepth >= 4)
    return false;
  // a lemma that needs the variables of the difference to cancel fails when
  // they do not: found without running it (check mode runs it, below)
  const bool cancels = nodes.size() < 2 || linCancels(nodes[0], nodes[1]);
  auto hopeless = [&](const RuleDef &r) { return r.needsCancel && !cancels; };
  const auto &programs = m_rules->byAtom[size_t(k)];
  if (!m_check && llvm::all_of(programs, [&](unsigned ri) {
        const RuleDef &r = m_rules->rules[ri];
        return !option(r.option) || hopeless(r);
      })) {
    m_failed.push_back(key);
    return false;
  }
  // run the lemma programs with the registers of the caller saved
  struct Saved {
    NodeId n[kNodeRegs];
    mpz_class i[kIntRegs];
    llvm::SmallVector<NodeId, 8> l[kListRegs];
    const RuleDef *rule;
    Firing *f, *top;
    NodeId out;
    bool build, lemma;
    size_t advPos, hintPos;
    Lemma *concl;
  } saved;
  std::copy(std::begin(m_n), std::end(m_n), std::begin(saved.n));
  std::copy(std::begin(m_i), std::end(m_i), std::begin(saved.i));
  std::copy(std::begin(m_l), std::end(m_l), std::begin(saved.l));
  saved.rule = m_rule, saved.f = m_f, saved.top = m_top, saved.out = m_out;
  saved.build = m_build, saved.lemma = m_lemma, saved.advPos = m_advPos;
  saved.hintPos = m_hintPos, saved.concl = m_concl;
  ++m_proveDepth;
  bool found = false;
  for (unsigned ri : programs) {
    const RuleDef &r = m_rules->rules[ri];
    if (!option(r.option) || (!m_check && hopeless(r)))
      continue;
    Lemma l;
    l.kind = k;
    for (NodeId n : nodes)
      l.nodes.push_back(n.v);
    l.label = r.name.c_str();
    l.rec.ruleId = int32_t(ri);
    l.rec.cls = r.cls.c_str();
    for (unsigned q = 0; q < kNodeRegs; ++q)
      m_n[q] = NodeId();
    for (size_t q = 0; q < nodes.size(); ++q)
      m_n[q] = nodes[q];
    m_rule = &r;
    m_f = &l.rec;
    m_top = &top;
    m_build = false;
    m_lemma = true;
    m_concl = &l;
    m_out = NodeId();
    const size_t before = top.lemmas.size();
    if (!exec(0)) {
      top.lemmas.resize(before); // the lemmas a failed run derived
      continue;
    }
    if (hopeless(r))
      fatalArena("lemma-filter",
                 r.name + " proves a pair whose difference does not cancel",
                 nodes[0].v);
    for (unsigned q = 0; q < r.nodeRegs; ++q)
      l.rec.bind.push_back(m_n[q].v);
    ints.assign(l.ints.begin(), l.ints.end());
    top.lemmas.push_back(std::move(l));
    id = FactId(Firing::kPendingFact | uint32_t(top.lemmas.size() - 1));
    found = true;
    break;
  }
  --m_proveDepth;
  std::copy(std::begin(saved.n), std::end(saved.n), std::begin(m_n));
  std::copy(std::begin(saved.i), std::end(saved.i), std::begin(m_i));
  std::copy(std::begin(saved.l), std::end(saved.l), std::begin(m_l));
  m_rule = saved.rule, m_f = saved.f, m_top = saved.top, m_out = saved.out;
  m_build = saved.build, m_lemma = saved.lemma, m_advPos = saved.advPos;
  m_hintPos = saved.hintPos, m_concl = saved.concl;
  if (!found)
    m_failed.push_back(key);
  return found;
}

void Machine::stateLemmas(Firing &rec) {
  if (rec.lemmas.empty())
    return;
  std::vector<FactId> stated;
  auto resolve = [&](FactId h) {
    if (!(h.v & Firing::kPendingFact))
      return h;
    const size_t k = h.v & ~Firing::kPendingFact;
    if (k >= stated.size())
      fatalArena("fact", "a lemma cites a lemma stated after it");
    return stated[k];
  };
  for (Lemma &l : rec.lemmas) {
    for (FactId &h : l.rec.hints)
      h = resolve(h);
    const FactId f = m_A.stateFact(l);
    stated.push_back(f);
    Stated st{f, {}};
    st.ints.assign(l.ints.begin(), l.ints.end());
    m_stated.emplace(std::make_tuple(uint8_t(l.kind), l.nodes[0],
                                     l.nodes.size() > 1 ? l.nodes[1] : 0u),
                     std::move(st));
    m_byId.emplace(f.v, l);
  }
  for (FactId &h : rec.hints)
    h = resolve(h);
  rec.lemmas.clear();
}

NodeId Machine::factBeyond(uint32_t rows) const {
  for (const auto &[id, l] : m_byId)
    for (uint32_t n : l.nodes)
      if (n >= rows)
        return NodeId(n);
  return NodeId();
}

//===----------------------------------------------------------------------===//
// Rewriter
//===----------------------------------------------------------------------===//

OpWake opWake(const RuleSet &rs) {
  OpWake w;
  for (const RuleDef &r : rs.rules) {
    if (r.lemma != FactKind::NumKinds)
      continue; // a lemma has no root: its user (a rule) wakes
    w.w1[size_t(r.root)] |= r.wake1;
    w.w2[size_t(r.root)] |= r.wake2;
    w.any[size_t(r.root)] |= r.wakeAny;
    w.stale[size_t(r.root)] |= r.wakeStale;
  }
  return w;
}

void Rewriter::wakeUsers(NodeId changed, llvm::ArrayRef<NodeId> users,
                         bool all) {
  const OpWake &w = m_wake;
  const uint64_t cb = bit(m_A.op(changed));
  auto wake = [&](NodeId u) {
    ++m_stats.woken;
    m_sched.woken(m_A, u);
  };
  for (NodeId u : users) {
    if (!m_A.alive(u))
      continue;
    const size_t ou = size_t(m_A.op(u));
    if (all || w.any[ou] || (w.w1[ou] & cb))
      wake(u);
    // u's arguments changed: rules two levels above may match now
    const uint64_t ub = bit(m_A.op(u));
    for (auto [v, slot] : m_A.users(u)) {
      (void)slot;
      const size_t ov = size_t(m_A.op(v));
      if (w.any[ov] || (w.w2[ov] & ub))
        wake(v);
    }
  }
}

void Rewriter::flushStaleEvents() {
  // a node's term key changed with its arguments' identities unchanged: the
  // users that order their arguments by the term order may be out of order
  // (checking the order here first was slower than waking: most such users
  // are AC nodes and equations whose rules are cheap to match)
  for (size_t i = 0; i < m_staleEvents.size(); ++i) {
    const NodeId x = m_staleEvents[i];
    if (!m_A.alive(x))
      continue;
    for (auto [u, slot] : m_A.users(x)) {
      (void)slot;
      if (m_A.alive(u) && m_wake.stale[size_t(m_A.op(u))]) {
        if (m_holding) {
          hold(u);
          continue;
        }
        ++m_stats.woken;
        m_sched.woken(m_A, u);
      }
    }
  }
  m_staleEvents.clear();
}

void Rewriter::flushFanoutEvents() {
  for (size_t i = 0; i < m_fanoutEvents.size(); ++i) {
    NodeId n = m_fanoutEvents[i];
    if (!m_A.alive(n))
      continue;
    ++m_stats.fanoutEvents;
    m_sched.fanoutDropped(m_A, n);
  }
  m_fanoutEvents.clear();
}

namespace {
std::string str(const PotentialDelta &d);
unsigned orderWidth(const Arena &A, NodeId n);

/// a hash of a node's structure as lookupShared matches it: operator, sort,
/// parameter and argument ids; a numeral by its value (Opaque and Atom:
/// lookupShared ignores the sort; a miss there only loses a wake)
uint64_t structHash(Op op, uint32_t sort, uint64_t param,
                    llvm::ArrayRef<NodeId> args, const mpz_class *num) {
  uint64_t h = 1469598103934665603ull;
  auto mix = [&](uint64_t x) {
    h ^= x;
    h *= 1099511628211ull;
    h ^= h >> 29;
  };
  mix(uint64_t(op));
  mix(sort);
  if (num) {
    // the value's limbs (a numeral's parameter is its value or an index)
    const mpz_srcptr z = num->get_mpz_t();
    mix(uint64_t(int64_t(z->_mp_size)));
    for (int i = 0; i < std::abs(z->_mp_size); ++i)
      mix(uint64_t(z->_mp_d[i]));
  } else {
    mix(param);
  }
  mix(args.size());
  for (NodeId a : args)
    mix(a.v);
  return h;
}

/// Nodes of more arguments are wide (untuned). A wide node is hashed in full
/// (structHash, every argument) only if its wideKey is among those of the
/// wide nodes waited for: a root `and` of 10^5 conjuncts, made at every
/// commit, is then looked up at the cost of a few arguments.
constexpr size_t kWideArity = 64;
/// arguments read by wideKey at each end of the list
constexpr size_t kWideEnds = 8;
bool isWide(llvm::ArrayRef<NodeId> args) { return args.size() > kWideArity; }
/// a cheap key of a wide node's structure: operator, sort, parameter, arity
/// and the first and last kWideEnds argument ids. A function of the
/// structure structHash reads, so a node waited for has its key in the
/// filter (Rewriter::m_wideKeys): a key not there means no wait matches.
uint64_t wideKey(Op op, uint32_t sort, uint64_t param,
                 llvm::ArrayRef<NodeId> args) {
  assert(isWide(args) && "wideKey of a node that is not wide");
  llvm::SmallVector<NodeId, 2 * kWideEnds> ends(args.begin(),
                                                args.begin() + kWideEnds);
  ends.append(args.end() - kWideEnds, args.end());
  return structHash(op, sort, param ^ args.size(), ends, nullptr);
}
} // namespace

void Rewriter::collectFrontier(NodeId out) {
  // a node of the candidate whose arguments all exist: once it exists, the
  // candidate's costing changes (it is found, not made); deeper new nodes
  // can only come after it
  auto isNew = [&](NodeId x) {
    return m_M.planned(x) || (m_A.inSpeculation() && m_A.tentative(x));
  };
  if (!isNew(out))
    return;
  llvm::SmallVector<NodeId, 8> stack{out};
  llvm::SmallDenseSet<uint32_t, 8> seen;
  while (!stack.empty()) {
    const NodeId x = stack.pop_back_val();
    if (!seen.insert(x.v).second)
      continue;
    bool leaf = true;
    for (NodeId a : m_M.argsOf(x))
      if (isNew(a)) {
        leaf = false;
        stack.push_back(a);
      }
    if (!leaf)
      continue;
    if (m_M.planned(x)) {
      const PlanNode &p = m_M.planNode(x);
      m_frontier->push_back(structHash(p.op, p.sort.raw, p.param, p.args,
                                       p.op == Op::Num ? &p.num : nullptr));
      if (isWide(p.args))
        m_wideKeys.insert(wideKey(p.op, p.sort.raw, p.param, p.args));
    } else {
      const mpz_class v = m_A.op(x) == Op::Num ? m_A.numValue(x) : mpz_class();
      m_frontier->push_back(structHash(m_A.op(x), m_A.sort(x).raw, m_A.param(x),
                                       m_A.args(x),
                                       m_A.op(x) == Op::Num ? &v : nullptr));
      if (isWide(m_A.args(x)))
        m_wideKeys.insert(
            wideKey(m_A.op(x), m_A.sort(x).raw, m_A.param(x), m_A.args(x)));
    }
  }
}

void Rewriter::exists(NodeId x) {
  if (m_waits.empty() || !m_A.alive(x))
    return;
  const bool filtered = isWide(m_A.args(x)) &&
                        !m_wideKeys.count(wideKey(m_A.op(x), m_A.sort(x).raw,
                                                  m_A.param(x), m_A.args(x)));
  if (filtered && !m_M.check())
    return;
  const mpz_class v = m_A.op(x) == Op::Num ? m_A.numValue(x) : mpz_class();
  auto it = m_waits.find(structHash(m_A.op(x), m_A.sort(x).raw, m_A.param(x),
                                    m_A.args(x),
                                    m_A.op(x) == Op::Num ? &v : nullptr));
  if (it == m_waits.end())
    return;
  // check mode: the filter skipped no waited-for structure
  if (filtered)
    fatalArena("wide-key",
               "a wide node is waited for but its key is not in the filter",
               x.v);
  // a waiter whose node was tried again since registered other waits then
  for (auto [w, no] : it->second)
    if (w != x.v && m_A.alive(NodeId(w)) && m_tryNo[w] == no) {
      ++m_stats.revisits;
      m_sched.woken(m_A, NodeId(w));
    }
  m_waits.erase(it);
}

void Rewriter::flushFanoutWaits() {
  for (size_t i = 0; i < m_fanChanged.size(); ++i) {
    const NodeId x = m_fanChanged[i];
    auto it = m_fanWaits.find(x.v);
    if (it == m_fanWaits.end())
      continue; // reported twice, or its waits are gone
    const uint32_t f = m_A.alive(x) ? m_A.fanout(x) : 0;
    auto &ws = it->second;
    ws.erase(std::remove_if(ws.begin(), ws.end(),
                            [&](const FanWait &w) {
                              if (!m_A.alive(NodeId(w.node)) ||
                                  m_tryNo[w.node] != w.tryNo)
                                return true; // no wake would count
                              if (m_A.alive(x) && f >= w.lo && f <= w.hi)
                                return false;
                              ++m_stats.fanoutRevisits;
                              m_sched.woken(m_A, NodeId(w.node));
                              return true;
                            }),
             ws.end());
    if (ws.empty()) {
      m_fanWaits.erase(it);
      if (m_A.alive(x))
        m_A.unwatchFanout(x);
    }
  }
  m_fanChanged.clear();
}

void Rewriter::pruneWaits() {
  auto stale = [&](uint32_t node, uint32_t no) {
    return !m_A.alive(NodeId(node)) || m_tryNo[node] != no;
  };
  for (auto it = m_waits.begin(); it != m_waits.end();) {
    auto &ws = it->second;
    ws.erase(std::remove_if(ws.begin(), ws.end(),
                            [&](std::pair<uint32_t, uint32_t> w) {
                              return stale(w.first, w.second);
                            }),
             ws.end());
    it = ws.empty() ? m_waits.erase(it) : std::next(it);
  }
  for (auto it = m_fanWaits.begin(); it != m_fanWaits.end();) {
    auto &ws = it->second;
    ws.erase(std::remove_if(
                 ws.begin(), ws.end(),
                 [&](const FanWait &w) { return stale(w.node, w.tryNo); }),
             ws.end());
    const NodeId x(it->first);
    if (ws.empty() || !m_A.alive(x)) {
      if (m_A.alive(x))
        m_A.unwatchFanout(x);
      it = m_fanWaits.erase(it);
    } else {
      it = std::next(it);
    }
  }
}

void Rewriter::commitStep(Arena::Speculation &spec, llvm::ArrayRef<NodeId> as,
                          llvm::ArrayRef<NodeId> outs,
                          llvm::ArrayRef<Firing> recs,
                          llvm::ArrayRef<const char *> labels, uint32_t before,
                          const CandidateView *v) {
  // what the checks below name: a group by its rule, a step by its label
  const char *label =
      v && v->roots > 1 ? m_rules.rules[v->rule].name.c_str() : labels.front();
  const int64_t gain = v ? v->gain : 0;
  const bool check = m_checkGain && v;
  // the cost the step was judged by (a group's rule has none of its own)
  const NodeCost cost = v ? costOf(v->rule) : m_cost;
  Potential pBefore;
  if (check)
    pBefore = potentialOf(m_A, cost);
  // the termination premise of per-rule costs (docs/design/Arena.md,
  // "Per-rule costs"): the root's comparator width, if it is an order
  const unsigned rootOrderWidth = check ? orderWidth(m_A, as.front()) : 0;
  spec.commit(outs);
  // the lemmas the firings derived are stated first (P3b); the records are
  // copied only then (stating rewrites their pending hints)
  llvm::SmallVector<Firing, 0> stated;
  if (std::any_of(recs.begin(), recs.end(),
                  [](const Firing &f) { return !f.lemmas.empty(); })) {
    stated.assign(recs.begin(), recs.end());
    for (Firing &rec : stated)
      m_M.stateLemmas(rec);
    recs = stated;
  }
  // the users the commit patches and the nodes it made: their structures
  // exist from now on (rejected candidates may wait for them)
  llvm::SmallVector<NodeId, 16> nowExist;
  for (size_t i = 0; i < as.size(); ++i) {
    const NodeId n = as[i], out = outs[i];
    // unreachable: a group's roots are not in each other's cones, so no
    // earlier replace and collect of the commit frees a later root
    if (!m_A.alive(n))
      fatalArena("group", std::string(label) + ": root " + std::to_string(n.v) +
                              " is no longer alive when its turn comes in "
                              "the commit");
    llvm::SmallVector<NodeId, 8> users;
    for (auto [u, slot] : m_A.users(n)) {
      (void)slot;
      if (users.empty() || users.back() != u)
        users.push_back(u);
    }
    m_sched.replacing(m_A, n, out);
    m_A.replace(n, out, Reason(Rule(labels[i]), recs[i]));
    if (m_revisit)
      nowExist.append(users.begin(), users.end());
    ++m_stats.fired;
    ++m_counts.fired[labels[i]];
    m_A.collect(n);
    if (i + 1 == as.size()) {
      // the engine queues what the commit made (no RW_n): the new nodes in
      // creation order, then the replacements
      for (uint32_t id = before; id < m_A.size(); ++id)
        if (m_A.alive(NodeId(id))) {
          m_sched.added(m_A, NodeId(id));
          if (m_revisit)
            nowExist.push_back(NodeId(id));
        }
      for (NodeId o : outs)
        m_sched.added(m_A, o);
    }
    wakeUsers(out, users, /*all=*/false);
  }
  flushStaleEvents();
  for (NodeId x : nowExist)
    exists(x);
  m_stats.gainTotal += gain;
  if (check) {
    m_stats.gainChecks += as.size(); // a group: one recount, its roots
    const Potential pAfter = potentialOf(m_A, cost);
    const int64_t recount = int64_t(pBefore.cost) - int64_t(pAfter.cost);
    if (recount != gain)
      fatalArena("gain",
                 std::string(label) + ": the shadow build's gain " +
                     std::to_string(gain) + " is not the whole recount's " +
                     std::to_string(recount),
                 as.front().v);
    const PotentialDelta d = pAfter.minus(pBefore);
    if (!d.sameScalars(v->delta))
      fatalArena("potential",
                 std::string(label) +
                     ": the shadow build's change of the potential " +
                     str(v->delta) + " is not the whole recount's " + str(d),
                 as.front().v);
    // a step of a joint step (lookahead) need not lower it alone: the
    // joint step must (commitChain)
    if (m_sched.costs() && !m_inChain && d.sign() >= 0)
      fatalArena("potential",
                 std::string(label) + ": a costed step did not lower the "
                                      "potential",
                 as.front().v);
    // per-rule costs: only a step judged by a cost of its own makes an
    // order comparison, and only narrower than its root (the measure that
    // the run's cost never raises and such a step lowers). Only when the
    // table has a cost other than the run's: else Phi alone decides
    const bool own = costOf(v->rule) != m_cost;
    for (uint32_t id = before; m_mixedCosts && id < m_A.size(); ++id) {
      const unsigned w = orderWidth(m_A, NodeId(id));
      if (w && (!own || w >= rootOrderWidth))
        fatalArena("potential",
                   std::string(label) + ": made an order comparison of width " +
                       std::to_string(w) +
                       (own ? " not narrower than its root's"
                            : " under the run's cost"),
                   id);
    }
  }
  flushFanoutEvents();
  flushFanoutWaits();
  if (m_limit && m_stats.fired > m_limit)
    fatalArena("rw-limit", "the rules fired " + std::to_string(m_stats.fired) +
                               " times: not terminating?");
}

namespace {
std::string str(const PotentialDelta &d) {
  return "(" + std::to_string(d.elim) + " " + std::to_string(d.cost) + " " +
         std::to_string(d.ops) + " " + std::to_string(d.sharedRefs) + " " +
         (d.ranksKnown ? std::to_string(d.ranks) : std::string("?")) + " " +
         std::to_string(d.nest) + " " + std::to_string(d.negRefs) + " " +
         std::to_string(d.leaves) + " " + std::to_string(d.order) + ")";
}

/// the comparator width of a live order comparison (its operands'), else 0
unsigned orderWidth(const Arena &A, NodeId n) {
  if (!A.alive(n) || A.arity(n) != 2)
    return 0;
  switch (A.op(n)) {
  case Op::BUlt:
  case Op::BUle:
  case Op::BUgt:
  case Op::BUge:
  case Op::BSlt:
  case Op::BSle:
  case Op::BSgt:
  case Op::BSge: {
    const Sort s = A.sort(A.arg(n, 0));
    return s.isBv() ? s.width() : 0;
  }
  default:
    return 0;
  }
}

/// operators no rule makes: a step that removes one lowers the potential
bool elimOp(Op op) {
  return op == Op::Neq || op == Op::BSub || op == Op::Implies;
}

/// a node's part of the potential's nest component
uint64_t nestOf(const Arena &A, NodeId v) {
  const Op op = A.op(v);
  if (!opInfo(op).ac && op != Op::Concat)
    return 0;
  uint64_t k = 0;
  for (NodeId a : A.args(v))
    k += A.op(a) == op;
  return k;
}

/// accessors of the order component over arena nodes
struct ArenaAcc {
  const Arena &A;
  Op op(NodeId x) const { return A.op(x); }
  llvm::ArrayRef<NodeId> args(NodeId x) const { return A.args(x); }
  mpz_class numValue(NodeId x) const { return A.numValue(x); }
  Sort sort(NodeId x) const { return A.sort(x); }
  bool less(NodeId x, NodeId y) { return orderLess(A, x, y); }
  bool swap(llvm::ArrayRef<NodeId> l, llvm::ArrayRef<NodeId> r,
            const mpz_class &cl, const mpz_class &cr, unsigned w) {
    return linearSwap(A, l, r, cl, cr, w);
  }
  bool failed() const { return false; }
};
/// ... over arena and planned nodes (a dry run's plan): fails on the term
/// order of a planned node
struct DryAcc {
  Machine &M;
  bool fail = false;
  Op op(NodeId x) const { return M.opOf(x); }
  llvm::ArrayRef<NodeId> args(NodeId x) const { return M.argsOf(x); }
  mpz_class numValue(NodeId x) const {
    return M.planned(x) ? M.planNode(x).num : M.arena().numValue(x);
  }
  Sort sort(NodeId x) const { return M.sortOf(x); }
  bool less(NodeId x, NodeId y) {
    if (!M.planned(x) && !M.planned(y))
      return orderLess(M.arena(), x, y);
    const bool r = M.orderLessDry(x, y);
    if (M.dryFailed())
      fail = true;
    return r;
  }
  bool swap(llvm::ArrayRef<NodeId> l, llvm::ArrayRef<NodeId> r,
            const mpz_class &cl, const mpz_class &cr, unsigned w) {
    for (llvm::ArrayRef<NodeId> t : {l, r})
      for (NodeId x : t)
        if (M.planned(x)) {
          fail = true;
          return false;
        }
    return linearSwap(M.arena(), l, r, cl, cr, w);
  }
  bool failed() const { return fail; }
};

/// a node's part of the potential's order component (\p A's failed(): it
/// needs the term order of a planned node)
template <class Acc>
uint64_t orderOfT(Acc &A, NodeId v) {
  const Op op = A.op(v);
  uint64_t m = 0;
  auto less = [&](NodeId x, NodeId y) { return A.less(x, y); };
  if (opInfo(op).ac) {
    auto as = A.args(v);
    for (size_t i = 1; i < as.size(); ++i)
      if (less(as[i], as[i - 1]))
        ++m;
  } else if (op == Op::Eq && A.args(v).size() == 2) {
    // bv.eq.order puts the side that comes first in the order on the left;
    // bv.eq.linear, with terms on both sides, puts the constant on the left
    // and orients by linearSwap (a constant on the left only: in order),
    // else puts the terms on the left
    auto terms = [&](NodeId x, llvm::SmallVectorImpl<NodeId> &t, mpz_class &c) {
      if (A.op(x) == Op::BAdd) {
        for (NodeId y : A.args(x))
          if (A.op(y) != Op::Num)
            t.push_back(y);
          else
            c = c + A.numValue(y);
      } else if (A.op(x) == Op::Num) {
        c = c + A.numValue(x);
      } else {
        t.push_back(x);
      }
      sortByRuns(t, less);
    };
    const NodeId a = A.args(v)[0], b = A.args(v)[1];
    const Sort s = A.sort(a);
    const bool linear = A.op(a) == Op::BAdd || A.op(b) == Op::BAdd ||
                        A.op(a) == Op::Num || A.op(b) == Op::Num;
    llvm::SmallVector<NodeId, 8> l, r;
    mpz_class cl(0L), cr(0L);
    terms(a, l, cl);
    terms(b, r, cr);
    if (linear && s.isBv() && !l.empty() && !r.empty())
      m += A.swap(l, r, cl, cr, s.width()) || cr != 0;
    else if (!linear || r.empty() != l.empty())
      m += l.empty() || (!linear && less(b, a));
  }
  return m;
}

/// a node's part of the potential's order component
uint64_t orderOf(const Arena &A, NodeId v) {
  ArenaAcc acc{A};
  return orderOfT(acc, v);
}

/// the potential's part of one node, but the fanout components
void scalarsOf(const Arena &A, NodeId v, int64_t sign, PotentialDelta &d) {
  d.elim += sign * elimOp(A.op(v));
  if (A.arity(v))
    d.ops += sign;
  else
    d.leaves += sign;
  d.nest += sign * int64_t(nestOf(A, v));
}

/// the fanout components' part of a node of operator \p op and fanout \p k
int64_t sharedRefsOf(Op op, int64_t k) {
  return op == Op::BAdd && k > 1 ? k : 0;
}
int64_t negRefsOf(Op op, int64_t k) { return op == Op::Not ? k : 0; }
int64_t sharedRefsOf(const Arena &A, NodeId v, int64_t k) {
  return sharedRefsOf(A.op(v), k);
}
int64_t negRefsOf(const Arena &A, NodeId v, int64_t k) {
  return negRefsOf(A.op(v), k);
}
} // namespace

PotentialDelta Potential::minus(const Potential &b) const {
  PotentialDelta d;
  d.elim = int64_t(elim) - int64_t(b.elim);
  d.cost = int64_t(cost) - int64_t(b.cost);
  d.ops = int64_t(ops) - int64_t(b.ops);
  d.sharedRefs = int64_t(sharedRefs) - int64_t(b.sharedRefs);
  d.ranks = int64_t(ranks) - int64_t(b.ranks);
  d.nest = int64_t(nest) - int64_t(b.nest);
  d.negRefs = int64_t(negRefs) - int64_t(b.negRefs);
  d.leaves = int64_t(leaves) - int64_t(b.leaves);
  const size_t n = std::max(order.size(), b.order.size());
  for (size_t r = 0; r < n && !d.order; ++r) {
    const uint64_t x = r < order.size() ? order[r] : 0;
    const uint64_t y = r < b.order.size() ? b.order[r] : 0;
    if (x != y)
      d.order = x < y ? -1 : 1;
  }
  return d;
}

namespace {
/// The new nodes of a costed step, for Rewriter::shadowOver: the tentative
/// nodes of an open speculation (a shadow build). An arena node's fanout
/// counts the uses by every tentative node (CostSlot::tentIn, set by
/// Rewriter::shadow).
struct SpecNew {
  Arena &A;
  NodeCost cost;
  ArenaAcc acc{A};
  static constexpr bool kTentative = true;
  bool isNew(NodeId x) const { return A.tentative(x); }
  Op op(NodeId x) const { return A.op(x); }
  llvm::ArrayRef<NodeId> args(NodeId x) const { return A.args(x); }
  uint32_t rank(NodeId x) const { return A.rank(x); }
  uint64_t newCost(NodeId x) const { return cost(A, x); }
  ArenaAcc &order() { return acc; }
};
/// ... the planned nodes of a dry run (Machine::dryBuild): no arena node
/// counts them
struct PlanNew {
  Machine &M;
  ShapeCost cost;
  DryAcc acc{M};
  static constexpr bool kTentative = false;
  bool isNew(NodeId x) const { return M.planned(x); }
  Op op(NodeId x) const { return M.opOf(x); }
  llvm::ArrayRef<NodeId> args(NodeId x) const { return M.argsOf(x); }
  uint32_t rank(NodeId x) const { return M.rankOf(x); }
  uint64_t newCost(NodeId x) const {
    const PlanNode &p = M.planNode(x);
    return cost(p.op, p.sort, unsigned(p.args.size()),
                p.args.empty()         ? Sort()
                : M.planned(p.args[0]) ? M.planNode(p.args[0]).sort
                                       : M.arena().sort(p.args[0]));
  }
  DryAcc &order() { return acc; }
};
} // namespace

namespace {
/// The range of fanouts \p k (before a step) of a sum on which its part of
/// sharedRefs, sharedRefsOf(k + delta) - sharedRefsOf(k), is the one at
/// \p fb: the part is delta from k >= max(2, 2 - delta) on, so the walks
/// below are bounded by that.
std::array<uint32_t, 3> sharedRefsRange(int64_t fb, int64_t delta,
                                        uint32_t node) {
  auto part = [&](int64_t k) {
    return sharedRefsOf(Op::BAdd, k + delta) - sharedRefsOf(Op::BAdd, k);
  };
  const int64_t stable = std::max<int64_t>(2, 2 - delta);
  const int64_t floor = std::max<int64_t>(0, -delta); // a fanout after >= 0
  const int64_t p = part(fb);
  int64_t lo = std::min(fb, stable);
  if (part(lo) != p)
    lo = fb;
  while (lo > floor && part(lo - 1) == p)
    --lo;
  int64_t hi = fb;
  while (hi < stable && part(hi + 1) == p)
    ++hi;
  const uint32_t top = hi >= stable ? ~0u : uint32_t(hi);
  return {node, uint32_t(lo), top};
}
} // namespace

void Rewriter::beginCosting() {
  if (++m_costEpoch == 0) { // wrapped: old records could look current
    m_costArena.clear();
    m_costPlan.clear();
    m_costEpoch = 1;
  }
  m_costArena.cover(m_A.size());
  m_costPlan.cover(m_M.planSize());
}

template <class New>
bool Rewriter::shadowOver(New &nn, NodeCost cost, llvm::ArrayRef<NodeId> as,
                          llvm::ArrayRef<NodeId> outs, int rule,
                          CandidateView &v, llvm::ArrayRef<NodeId> probes,
                          llvm::SmallVectorImpl<int64_t> *probeAfter,
                          DryReads *reads) {
  v = CandidateView();
  PotentialDelta &d = v.delta;
  // the uses of an arena node by the new nodes (a plan's are not counted
  // in the arena's fanouts)
  auto newUses = [&](NodeId x) -> int64_t {
    return New::kTentative ? costSlot(x).tentIn : 0;
  };
  auto has = [&](NodeId x, uint32_t bit) { return costSlot(x).bits & bit; };
  // sets a bit; true if it was not set
  auto mark = [&](NodeId x, uint32_t bit) {
    CostSlot &c = costSlot(x);
    const bool first = !(c.bits & bit);
    c.bits |= bit;
    return first;
  };
  // an arena node's fanout before the step (its arena fanout less the new
  // nodes' uses), recorded for the probe cache
  auto fanBefore = [&](NodeId x) -> int64_t {
    const uint32_t f = m_A.fanout(x);
    if (reads) {
      reads->fanouts.push_back({x.v, f});
      if (f == 0)
        reads->zeroAll.push_back({x.v, m_A.fanoutAll(x)});
    }
    return int64_t(f) - newUses(x);
  };
  // the new cone: the new nodes reachable from the replacements (the ones a
  // commit keeps)
  std::vector<NodeId> &keptList = m_costKept, &stack = m_costStack;
  keptList.clear();
  stack.clear();
  auto pop = [&] {
    const NodeId x = stack.back();
    stack.pop_back();
    return x;
  };
  for (NodeId o : outs)
    if (nn.isNew(o))
      stack.push_back(o);
  while (!stack.empty()) {
    const NodeId x = pop();
    if (!mark(x, CostSlot::Kept))
      continue;
    keptList.push_back(x);
    const Op o = nn.op(x);
    v.newCost += nn.newCost(x);
    d.elim += elimOp(o);
    if (!nn.args(x).empty())
      ++d.ops;
    else
      ++d.leaves;
    if (opInfo(o).ac || o == Op::Concat)
      for (NodeId a : nn.args(x))
        d.nest += nn.op(a) == o;
    d.ranks += nn.rank(x);
    for (NodeId a : nn.args(x))
      if (nn.isNew(a))
        stack.push_back(a);
  }
  // the kept nodes' uses of every node
  for (NodeId x : keptList)
    for (NodeId a : nn.args(x))
      ++costSlot(a).keptIn;
  // fanout after the commit of an arena node: before, plus the kept uses,
  // less the uses of the nodes the step frees
  auto effOf = [&](NodeId x) -> int32_t & {
    CostSlot &c = costSlot(x);
    if (!(c.bits & CostSlot::HasEff)) {
      c.bits |= CostSlot::HasEff;
      c.eff = int32_t(fanBefore(x)) + c.keptIn;
    }
    return c.eff;
  };
  // the dying view (Arena::setDying): an arena node of fanout 0 is gone for
  // the search (not in the roots' cone through nodes that are not dying;
  // the trial dereference below frees a node when its last counted use
  // goes, and a commit makes a freed node that dying nodes still hold
  // dying). A step that uses it again, a hit of hash-consing, makes it
  // anew: its cost counts as new; if it is dying (not pinned), the commit
  // ends that, its argument edges count again (uses the trial dereference
  // sees), and the arguments that were gone come back too, to any depth.
  // So freeing a set and building it again cost the same. Free reuse let
  // add.extract rebuild a sum that add.normalize had freed, without end
  // (docs/design/Arena.md, "The size phase before drop-def")
  llvm::SmallVector<NodeId, 8> revivedList;
  if (LLVM_UNLIKELY(m_A.numDying() != 0)) {
    auto gone = [&](NodeId x) {
      return !nn.isNew(x) && !has(x, CostSlot::Revived) && fanBefore(x) == 0;
    };
    for (NodeId x : keptList)
      for (NodeId a : nn.args(x))
        if (gone(a))
          stack.push_back(a);
    for (NodeId o : outs)
      if (gone(o))
        stack.push_back(o);
    while (!stack.empty()) {
      const NodeId x = pop();
      if (!mark(x, CostSlot::Revived))
        continue;
      revivedList.push_back(x);
      v.newCost += cost(m_A, x);
      scalarsOf(m_A, x, +1, d);
      d.ranks += m_A.rank(x);
      if (!m_A.dying(x) || m_A.dyingPinned(x))
        continue;
      for (NodeId a : m_A.args(x)) {
        ++effOf(a);
        if (gone(a))
          stack.push_back(a);
      }
    }
  }
  // trial dereference from the replaced nodes: the MFFC less what the new
  // cone (or a replacement itself) still uses
  std::vector<NodeId> &freedList = m_costFreed;
  freedList.clear();
  for (NodeId o : outs)
    mark(o, CostSlot::Keep);
  for (NodeId a : as)
    if (mark(a, CostSlot::Freed))
      stack.push_back(a);
  while (!stack.empty()) {
    const NodeId x = pop();
    freedList.push_back(x);
    v.freedCost += cost(m_A, x);
    scalarsOf(m_A, x, -1, d);
    d.ranks -= m_A.rank(x);
    // a dying node's argument edges are not in fanout() (Arena::setDying)
    if (LLVM_UNLIKELY(m_A.dying(x)))
      continue;
    for (NodeId a : m_A.args(x)) {
      if (nn.isNew(a)) // (an arena node has no new argument)
        continue;
      const int32_t f = --effOf(a);
      if (f == 0 && !has(a, CostSlot::Keep) && mark(a, CostSlot::Freed))
        stack.push_back(a);
    }
  }
  // revisits: the view reads the fanout of every arena node an edge from a
  // freed node reaches; such a node that stays is freed too once its fanout
  // drops to the uses the step removes (a gain only a later drop shows)
  if (m_fanRange)
    for (NodeId x : freedList)
      for (NodeId a : m_A.dying(x) ? llvm::ArrayRef<NodeId>() : m_A.args(x)) {
        if (nn.isNew(a) || has(a, CostSlot::Freed | CostSlot::Keep))
          continue;
        const int64_t fb = int64_t(m_A.fanout(a)) - newUses(a);
        const int64_t at = fb - effOf(a); // freed at a fanout <= at
        if (at >= 0)
          m_fanRange->push_back({a.v, uint32_t(at + 1), ~0u});
      }
  v.gain = int64_t(v.freedCost) - int64_t(v.newCost);
  d.cost = -v.gain;
  v.rank = m_A.rank(as.front());
  v.termKey = m_A.termKey(as.front());
  v.roots = unsigned(as.size());
  const bool bound =
      rule >= 0 && m_sched.rejectsByGain(m_rules, unsigned(rule), v.gain);
  if (!bound) {
    // the fanout components: a root's uses move to its replacement
    for (size_t i = 0; i < as.size(); ++i) {
      const int32_t f = effOf(as[i]);
      costSlot(outs[i]).moved += f;
    }
    if (probeAfter)
      for (NodeId p : probes)
        probeAfter->push_back(
            has(p, CostSlot::Freed) ? 0 : effOf(p) + costSlot(p).moved);
    std::vector<NodeId> &touched = m_costTouched;
    touched.clear();
    auto touch = [&](NodeId x) {
      if (mark(x, CostSlot::Touched))
        touched.push_back(x);
    };
    for (NodeId x : keptList) {
      touch(x);
      for (NodeId a : nn.args(x))
        touch(a);
    }
    for (NodeId x : freedList) {
      touch(x);
      for (NodeId a : m_A.args(x))
        touch(a);
    }
    for (NodeId o : outs)
      touch(o);
    // the nodes a step brings back and their arguments (dying view)
    for (NodeId x : revivedList) {
      touch(x);
      for (NodeId a : m_A.args(x))
        touch(a);
    }
    for (NodeId x : touched) {
      const bool isNew = nn.isNew(x);
      const CostSlot &c = costSlot(x);
      if (isNew && !(c.bits & CostSlot::Kept))
        continue;
      const int64_t fb = isNew ? 0 : fanBefore(x);
      const Op o = nn.op(x);
      if (o != Op::BAdd && o != Op::Not)
        continue; // no fanout component (sharedRefsOf, negRefsOf)
      const bool freed = c.bits & CostSlot::Freed;
      const int64_t fa = freed   ? 0
                         : isNew ? int64_t(c.keptIn) + c.moved
                                 : int64_t(effOf(x)) + c.moved;
      d.sharedRefs += sharedRefsOf(o, fa) - sharedRefsOf(o, fb);
      d.negRefs += negRefsOf(o, fa) - negRefsOf(o, fb);
      // revisits: an arena sum that stays; its part of sharedRefs is a
      // function of its fanout before the step (the step's change of it,
      // fa - fb, fixed): the range of fanouts with the same part
      if (m_fanRange && !isNew && o == Op::BAdd && !freed)
        m_fanRange->push_back(sharedRefsRange(fb, fa - fb, x.v));
    }
    // ... and a root's fanout moves to its replacement: a sum's part of
    // sharedRefs (and the nest of the root's users) reads it
    if (m_fanRange)
      for (size_t i = 0; i < as.size(); ++i)
        if (nn.op(outs[i]) == Op::BAdd) {
          const uint32_t f =
              uint32_t(int64_t(m_A.fanout(as[i])) - newUses(as[i]));
          m_fanRange->push_back({as[i].v, f, f});
        }
    // nest of the users of a root (arena users, and the kept new nodes over
    // it): their argument becomes the replacement
    for (size_t i = 0; i < as.size(); ++i) {
      const Op oa = m_A.op(as[i]), oo = nn.op(outs[i]);
      if (oa == oo)
        continue;
      auto count = [&](Op ou) {
        if (opInfo(ou).ac || ou == Op::Concat)
          d.nest += int64_t(oo == ou) - int64_t(oa == ou);
      };
      std::vector<uint32_t> us;
      for (auto [u, slot] : m_A.users(as[i])) {
        (void)slot;
        if (nn.isNew(u))
          continue; // counted below if kept
        us.push_back(u.v);
        if (!has(u, CostSlot::Freed))
          count(m_A.op(u));
      }
      for (NodeId x : keptList)
        for (NodeId a : nn.args(x))
          if (a == as[i])
            count(nn.op(x));
      if (reads) {
        std::sort(us.begin(), us.end());
        reads->users.push_back({as[i].v, std::move(us)});
      }
    }
  }
  // the order component, for a single root whose replacement is not ranked
  // above it: no rank changes, the users of the root (whose order may
  // change) rank above every freed and kept node, so the lowest changed
  // rank among those decides. The term order is a function of the terms: a
  // node's place in it changes only if the node's cone holds a root, and
  // such a node ranks above the root, so the kept nodes are compared by
  // their own terms and the other nodes up to the root's rank keep theirs.
  // ranks: no rank changes if no replacement ranks above its root (a
  // root's users rank above it, and replace raises only a user ranked no
  // higher than its new argument). A bound view computes the kept nodes'
  // part too and drops it: it reads the term keys the full view reads.
  for (size_t i = 0; i < as.size(); ++i)
    if (nn.rank(outs[i]) > m_A.rank(as[i]))
      d.ranksKnown = false;
  if (as.size() == 1 && d.ranksKnown) {
    llvm::SmallVector<std::pair<uint32_t, int64_t>, 8> byRank;
    auto add = [&](uint32_t rank, int64_t k) {
      if (k)
        byRank.push_back({rank, k});
    };
    for (NodeId x : keptList) {
      add(nn.rank(x), int64_t(orderOfT(nn.order(), x)));
      if (nn.order().failed())
        return false;
    }
    // a bound view reads the kept nodes' keys as the full view does; the
    // freed nodes' keys lie in the root's cone, which tryRules made current
    // (the only caller that allows a bound view), so reading them changes
    // no stale event and is skipped
    if (!bound)
      for (NodeId x : freedList)
        add(m_A.rank(x), -int64_t(orderOf(m_A, x)));
    llvm::sort(byRank);
    for (size_t i = 0; i < byRank.size();) {
      const uint32_t r = byRank[i].first;
      int64_t k = 0;
      for (; i < byRank.size() && byRank[i].first == r; ++i)
        k += byRank[i].second;
      if (k) {
        d.order = k < 0 ? -1 : 1;
        break;
      }
    }
  }
  if (bound) {
    // the policy never takes it at this gain: only the gain is kept
    v.bound = true;
    v.freedCost = v.newCost = 0;
    d = PotentialDelta();
    d.cost = -v.gain;
  }
  return true;
}

CandidateView Rewriter::shadow(NodeCost cost, llvm::ArrayRef<NodeId> as,
                               llvm::ArrayRef<NodeId> outs, uint32_t before,
                               llvm::ArrayRef<NodeId> probes,
                               llvm::SmallVectorImpl<int64_t> *probeAfter) {
  beginCosting();
  for (uint32_t id = before; id < m_A.size(); ++id)
    if (m_A.alive(NodeId(id)) && m_A.tentative(NodeId(id)))
      for (NodeId x : m_A.args(NodeId(id)))
        ++costSlot(x).tentIn;
  SpecNew nn{m_A, cost};
  CandidateView v;
  shadowOver(nn, cost, as, outs, -1, v, probes, probeAfter, nullptr);
  return v;
}

bool Rewriter::dryShadow(NodeCost cost, ShapeCost shape,
                         llvm::ArrayRef<NodeId> as, llvm::ArrayRef<NodeId> outs,
                         int rule, CandidateView &v,
                         llvm::ArrayRef<NodeId> probes,
                         llvm::SmallVectorImpl<int64_t> *probeAfter,
                         DryReads *reads) {
  beginCosting();
  PlanNew nn{m_M, shape};
  return shadowOver(nn, cost, as, outs, rule, v, probes, probeAfter, reads);
}

namespace {
bool sameView(const CandidateView &a, const CandidateView &b) {
  return a.gain == b.gain && a.freedCost == b.freedCost &&
         a.newCost == b.newCost && a.delta.sameScalars(b.delta) &&
         a.delta.ranksKnown == b.delta.ranksKnown &&
         a.delta.ranks == b.delta.ranks && a.delta.order == b.delta.order;
}
} // namespace

namespace {
/// the facts two runs of one builder cited and derived (P3b): the dry run
/// proves what the build proves, in the same order
bool sameFacts(const Firing &a, const Firing &b) {
  if (a.hints != b.hints || a.premises != b.premises ||
      a.lemmas.size() != b.lemmas.size())
    return false;
  for (size_t i = 0; i < a.lemmas.size(); ++i) {
    const Lemma &x = a.lemmas[i], &y = b.lemmas[i];
    if (x.kind != y.kind || x.nodes != y.nodes || x.ints != y.ints ||
        std::strcmp(x.label, y.label) != 0 || x.rec.hints != y.rec.hints ||
        x.rec.premises != y.rec.premises || x.rec.bind != y.rec.bind)
      return false;
  }
  return true;
}
} // namespace

bool Rewriter::costCandidate(unsigned ri, Candidate &c, NodeId n, bool bound,
                             CandidateView &v, const char *&label,
                             llvm::ArrayRef<NodeId> probes,
                             llvm::SmallVectorImpl<int64_t> *probeAfter,
                             DryReads *reads, bool *estimated) {
  const RuleDef &r = m_rules.rules[ri];
  if (estimated)
    *estimated = false;
  const NodeId as[] = {n};
  // the shadow build: in a speculation, rejected
  auto build = [&](Candidate &cb, CandidateView &vb, const char *&lb,
                   llvm::SmallVectorImpl<int64_t> *after, bool frontier) {
    NodeId out;
    const uint32_t before = m_A.size();
    Arena::Speculation spec(m_A);
    const bool built = m_M.build(r, cb, out, lb);
    if (!built || !out.valid() || out == n) {
      spec.reject();
      return false;
    }
    const NodeId outs[] = {out};
    vb = shadow(costOf(ri), as, outs, before, probes, after);
    vb.rule = ri;
    if (frontier && m_frontier)
      collectFrontier(out);
    spec.reject();
    return true;
  };
  if (m_estimates && shapeCostOfRule(ri) && r.estimate) {
    Candidate dc = c; // a builtin appends its witness
    NodeId out;
    bool unsupported = true;
    const bool built = m_M.dryBuild(r, dc, out, label, reads, unsupported);
    const size_t mark = probeAfter ? probeAfter->size() : 0;
    bool ok = !unsupported;
    const bool idle = ok && (!built || !out.valid() || out == n);
    if (ok && !idle) {
      const NodeId outs[] = {out};
      ok = dryShadow(costOf(ri), shapeCostOfRule(ri), as, outs,
                     bound ? int(ri) : -1, v, probes, probeAfter, reads);
      v.rule = ri;
      if (ok && m_frontier)
        collectFrontier(out);
    }
    if (ok) {
      if (estimated)
        *estimated = true;
      if (!idle)
        ++(v.bound ? m_counts.bound : m_counts.estimated)[r.name.c_str()];
      if (m_checkGain) {
        // the estimate against the shadow build
        ++m_stats.estimateChecks;
        Candidate cc = c;
        CandidateView x;
        const char *lx = nullptr;
        llvm::SmallVector<int64_t, 4> after;
        // no fanout waits from the check: normal mode registers none here
        auto *const savedFan = m_fanRange;
        m_fanRange = nullptr;
        const bool bx =
            build(cc, x, lx, probeAfter ? &after : nullptr, /*frontier=*/false);
        m_fanRange = savedFan;
        std::string why;
        if (bx == idle)
          why = idle ? "dry run idle, the build is not" : "build idle";
        else if (!idle && std::strcmp(label, lx) != 0)
          why = std::string("label ") + label + " vs " + lx;
        else if (!idle && dc.rec.adv != cc.rec.adv)
          why = "witness";
        else if (!idle && !sameFacts(dc.rec, cc.rec))
          why = "facts";
        else if (!idle && v.bound &&
                 (x.gain != v.gain ||
                  !m_sched.rejectsByGain(m_rules, ri, x.gain)))
          why = "bound gain " + std::to_string(v.gain) + " vs " +
                std::to_string(x.gain);
        else if (!idle && !v.bound && !sameView(v, x))
          why = "view (gain " + std::to_string(v.gain) + " vs " +
                std::to_string(x.gain) + ") " + str(v.delta) + " vs " +
                str(x.delta);
        else if (!idle && probeAfter &&
                 !std::equal(after.begin(), after.end(),
                             probeAfter->begin() + mark, probeAfter->end()))
          why = "probe fanouts";
        if (!why.empty())
          fatalArena(
              "estimate",
              r.name + ": the estimate is not the shadow build's: " + why, n.v);
      }
      return !idle;
    }
    if (probeAfter)
      probeAfter->resize(mark);
  }
  // no estimator, or the dry run gave up: build it
  const bool built = build(c, v, label, probeAfter, /*frontier=*/true);
  if (built)
    ++m_counts.fallback[r.name.c_str()];
  return built;
}

namespace {
/// one round of splitmix64: spreads a key over the word before a sum
uint64_t spread(uint64_t x) {
  x += 0x9e3779b97f4a7c15ull;
  x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
  x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
  return x ^ (x >> 31);
}

/// the unit of an AC operator, low 64 bits
uint64_t unitOf(Op op, uint64_t mask) {
  return op == Op::And || op == Op::BAnd ? mask : op == Op::BMul ? 1 : 0;
}

/// two folded numerals of an AC operator
uint64_t foldNum(Op op, uint64_t a, uint64_t b, uint64_t mask) {
  switch (op) {
  case Op::And:
  case Op::BAnd:
    return a & b;
  case Op::Or:
  case Op::BOr:
    return a | b;
  case Op::BAdd:
    return (a + b) & mask;
  case Op::BMul:
    return (a * b) & mask;
  default:
    return a ^ b;
  }
}
} // namespace

Rewriter::ChainPrint Rewriter::chainPrint(NodeId root) {
  const Op op = m_A.op(root);
  const unsigned w = m_M.widthOf(root); // 0: Bool
  const uint64_t mask = w ? lowMask(std::min(w, 64u)) : 1;
  const bool isXor = op == Op::Xor || op == Op::BXor;
  const bool idempotent = op == Op::And || op == Op::Or || op == Op::BAnd ||
                          op == Op::BOr; // x | x = x
  auto known = [&](NodeId n) {
    auto it = m_prints.find(n.v);
    return it != m_prints.end() && it->second.key == m_A.termKey(n);
  };
  if (m_termSets.full())
    collectTermSets();
  // the nodes of op below root whose print is missing, arguments first
  llvm::SmallVector<NodeId, 8> stack{root};
  while (!stack.empty()) {
    const NodeId n = stack.back();
    const size_t mark = stack.size();
    if (!known(n))
      for (NodeId a : m_A.args(n))
        if (m_A.op(a) == op && !known(a))
          stack.push_back(a);
    if (stack.size() != mark)
      continue;
    stack.pop_back();
    if (known(n))
      continue;
    ChainPrint p;
    p.key = m_A.termKey(n);
    p.num = unitOf(op, mask);
    for (NodeId a : m_A.args(n)) {
      uint64_t t = 0, k = unitOf(op, mask);
      mpz_class z;
      if (m_A.op(a) == op) {
        const ChainPrint &q = m_prints.find(a.v)->second;
        t = q.terms, k = q.num;
      } else if (m_A.op(a) == Op::True || m_A.op(a) == Op::False) {
        k = m_A.op(a) == Op::True;
      } else if (m_A.op(a) != Op::Num) {
        t = spread(m_A.termKey(a));
      } else if (!m_M.numVal64(a, k)) {
        m_M.numVal(a, z);
        k = mpz_get_ui(z.get_mpz_t());
      }
      p.terms = isXor ? p.terms ^ t : p.terms + t; // x ^ x cancels
      p.num = foldNum(op, p.num, k, mask);
    }
    // a node that is not in a chain and over none is tried now, and sorting it
    // drops its repeated terms: the sum over its arguments will do
    if (idempotent &&
        (inOwnChain(n) || llvm::any_of(m_A.args(n), [&](NodeId a) {
           return m_A.op(a) == op;
         }))) {
      makeTermSets(n, p);
      p.terms = m_termSets.sum(p.set);
    }
    m_prints[n.v] = p;
  }
  return m_prints.find(root.v)->second;
}

uint32_t Rewriter::TermSets::make(uint32_t l, uint32_t r) {
  m_rows.push_back({sum(l) + sum(r), l, r});
  return uint32_t(m_rows.size() - 1);
}

uint32_t Rewriter::TermSets::of(llvm::MutableArrayRef<uint64_t> keys,
                                unsigned bit) {
  if (keys.empty())
    return 0;
  if (llvm::all_equal(keys)) {
    m_rows.push_back({keys[0], 0, 0});
    return uint32_t(m_rows.size() - 1);
  }
  const size_t k = std::partition(keys.begin(), keys.end(),
                                  [&](uint64_t x) { return !(x >> bit & 1); }) -
                   keys.begin();
  const uint32_t l = of(keys.take_front(k), bit - 1);
  return make(l, of(keys.drop_front(k), bit - 1));
}

uint32_t Rewriter::TermSets::join(uint32_t a, uint32_t b, unsigned bit) {
  if (!b || a == b || (a && sum(a) == sum(b)))
    return a;
  if (!a)
    return b;
  auto halves = [&](uint32_t x) -> std::pair<uint32_t, uint32_t> {
    const Row &r = m_rows[x];
    if (r.l || r.r)
      return {r.l, r.r};
    return r.sum >> bit & 1 ? std::pair(0u, x) : std::pair(x, 0u);
  };
  const auto [al, ar] = halves(a);
  const auto [bl, br] = halves(b);
  const uint32_t l = join(al, bl, bit - 1), r = join(ar, br, bit - 1);
  // no new row for a set that contains the other
  if (l == al && r == ar)
    return a;
  if (l == bl && r == br)
    return b;
  return make(l, r);
}

bool Rewriter::TermSets::list(uint32_t s, llvm::SmallVectorImpl<uint64_t> &keys,
                              size_t most) const {
  if (!s)
    return true;
  const Row &r = m_rows[s];
  if (r.l || r.r)
    return list(r.l, keys, most) && list(r.r, keys, most);
  if (keys.size() >= most)
    return false;
  keys.push_back(r.sum);
  return true;
}

void Rewriter::TermSets::keep(llvm::ArrayRef<uint32_t *> sets) {
  // the parts of a row were made before it
  std::vector<uint32_t> to(m_rows.size(), 0);
  for (const uint32_t *s : sets)
    to[*s] = 1;
  for (size_t i = to.size(); i-- > 1;)
    if (to[i])
      to[m_rows[i].l] = to[m_rows[i].r] = 1;
  to[0] = 0;
  uint32_t n = 1;
  for (size_t i = 1; i < to.size(); ++i)
    if (to[i]) {
      m_rows[n] = {m_rows[i].sum, to[m_rows[i].l], to[m_rows[i].r]};
      to[i] = n++;
    }
  m_rows.resize(n);
  m_rows.shrink_to_fit();
  for (uint32_t *s : sets)
    *s = to[*s];
  m_limit = std::max({kMinLimit, 2 * m_rows.size(), sets.size()});
}

void Rewriter::collectTermSets() {
  ++m_termSetCollections;
  std::vector<uint32_t> dead;
  for (const auto &[n, p] : m_prints)
    if (n >= m_A.size() || !m_A.alive(NodeId(n)))
      dead.push_back(n);
  for (uint32_t n : dead)
    m_prints.erase(n);
  std::vector<uint32_t *> sets; // after the erasures, which move prints
  for (auto &[n, p] : m_prints)
    sets.insert(sets.end(), {&p.set, &p.own});
  m_termSets.keep(sets);
  if (m_checkGain)
    checkTermSets();
}

void Rewriter::checkTermSets() const {
  for (const auto &[n, p] : m_prints) {
    if (!p.hasSets)
      continue;
    if (!m_termSets.has(p.set) || !m_termSets.has(p.own))
      fatalArena("stale-id", "a print's term set is not in the table", n);
    if (n < m_A.size() && m_A.alive(NodeId(n)) &&
        p.key == m_A.termKey(NodeId(n)) &&
        llvm::any_of(
            m_A.args(NodeId(n)),
            [&](NodeId a) { return m_A.op(a) == m_A.op(NodeId(n)); }) &&
        m_termSets.sum(p.set) != p.terms)
      fatalArena("stale-id", "a print has the term set of another node", n);
  }
}

void Rewriter::makeTermSets(NodeId n, ChainPrint &p) {
  const Op op = m_A.op(n);
  TermSets &T = m_termSets;
  llvm::SmallVector<uint64_t, 16> keys, shared; // terms; shared nodes of op
  llvm::SmallVector<uint64_t, 16> below;        // the terms of the small ones
  uint32_t set = 0, own = 0;
  for (NodeId a : m_A.args(n)) {
    const Op o = m_A.op(a);
    if (o != op) {
      if (o != Op::Num && o != Op::True && o != Op::False)
        keys.push_back(spread(m_A.termKey(a)));
      continue;
    }
    ChainPrint &q = m_prints.find(a.v)->second; // known: made before n's
    if (!q.hasSets)
      makeTermSets(a, q); // no argument of op, else it had its sets
    if (m_A.fanout(a) > 1) {
      shared.push_back(spread(~m_A.termKey(a)));
      // one by one, each join would copy the path to every term
      const size_t old = below.size();
      if (!T.list(q.own, below, old + 8)) {
        below.resize(old);
        set = T.join(q.own, set);
      }
    } else {
      const bool same = set == own && q.set == q.own;
      set = T.join(q.set, set);
      own = same ? set : T.join(q.own, own);
    }
  }
  const bool same = set == own && shared.empty();
  below.append(keys.begin(), keys.end());
  p.set = T.join(set, T.of(below));
  if (!same) {
    keys.append(shared.begin(), shared.end());
    own = T.join(own, T.of(keys));
  }
  p.own = same ? p.set : own;
  p.hasSets = true;
}

uint64_t Rewriter::chainClassOf(NodeId n) {
  const ChainPrint p = chainPrint(n);
  const uint64_t h =
      spread(p.terms + spread(p.num + spread(uint64_t(m_A.sort(n).raw) << 8 |
                                             uint64_t(m_A.op(n)))));
  return h >> 1; // not a key DenseMap reserves
}

bool Rewriter::chainRepeats(NodeId n) {
  const uint64_t h = chainClassOf(n);
  ChainClass &c = m_chains[h];
  if (c.several || c.node == n)
    return c.several;
  const NodeId x = c.node;
  // a level that adds nothing new (x | (x | y)) is not a second term
  if (x.valid() && m_A.alive(x)) {
    if (inOwnChain(x) && llvm::is_contained(m_A.args(n), x)) {
      c.node = n;
      return false;
    }
    if (inOwnChain(n) && llvm::is_contained(m_A.args(x), n))
      return false;
  }
  if (!x.valid() || !m_A.alive(x) || m_A.dying(x) || m_A.op(x) != m_A.op(n) ||
      chainClassOf(x) != h) {
    c.node = n;
    return false;
  }
  c.several = true;
  if (inOwnChain(x)) // deferred: to be sorted as n is
    m_sched.woken(m_A, x);
  return true;
}

bool Rewriter::inOwnChain(NodeId n) const {
  if (m_A.fanout(n) != 1)
    return false;
  for (auto [u, slot] : m_A.users(n)) {
    (void)slot;
    if (!m_A.dying(u))
      return m_A.op(u) == m_A.op(n);
  }
  return false; // the one use is a root slot
}

bool Rewriter::defers(NodeId n) {
  const Op op = m_A.op(n);
  if (!opInfo(op).ac || !m_M.deepOpen(op))
    return false;
  const bool repeats = chainRepeats(n); // also notes an n not deferred
  // over a shared argument of the operator n is tried: its step lets go of
  // that argument, whose other users would else be costed with the use still
  // there
  return !repeats && inOwnChain(n) &&
         !(n.v < m_noDefer.size() && m_noDefer[n.v]) &&
         llvm::none_of(m_A.args(n), [&](NodeId a) {
           return m_A.op(a) == op && m_A.fanout(a) > 1;
         });
}

bool Rewriter::flushDeferred() {
  bool any = false;
  for (NodeId n : m_deferred) {
    if (!m_A.alive(n))
      continue;
    if (n.v >= m_noDefer.size())
      m_noDefer.resize(m_A.size(), 0);
    if (m_noDefer[n.v])
      continue;
    m_noDefer[n.v] = 1;
    m_sched.woken(m_A, n);
    any = true;
  }
  m_deferred.clear();
  return any;
}

namespace {
/// the operators that wait for the group phases (setGroupFixpoint): the
/// Boolean layer above the comparisons; its nodes use no sum, so no group has
/// one as a root
bool waitsForGroups(Op op) {
  return op == Op::Not || op == Op::And || op == Op::Or || op == Op::Implies;
}
} // namespace

void Rewriter::hold(NodeId n) {
  if (n.v >= m_holdState.size())
    m_holdState.resize(m_A.size(), Hold::None);
  Hold &h = m_holdState[n.v];
  if (h == Hold::None) {
    m_held.push_back(n);
    ++m_stats.held;
  }
  h = Hold::Pending;
}

bool Rewriter::releaseHeld() {
  bool any = false;
  for (NodeId n : m_held) {
    const bool pending = m_holdState[n.v] == Hold::Pending;
    m_holdState[n.v] = Hold::None;
    if (!pending || !m_A.alive(n))
      continue;
    ++m_stats.heldWoken;
    m_sched.woken(m_A, n);
    any = true;
  }
  m_held.clear();
  return any;
}

void Rewriter::tryRules(NodeId n) {
  if (m_holding && waitsForGroups(m_A.op(n))) {
    // out of the queue as a tried node is, so that woken() queues it again
    m_sched.normal(m_A, n);
    hold(n);
    return;
  }
  // this try reads the node as it is now: what it was held for is settled
  if (n.v < m_holdState.size() && m_holdState[n.v] == Hold::Pending)
    m_holdState[n.v] = Hold::Settled;
  if (m_defer && defers(n)) {
    m_deferred.push_back(n);
    m_sched.normal(m_A, n);
    return;
  }
  // the term keys of n's cone are current from here on: a later patch below
  // n makes a key on the way stale and wakes n (flushStaleEvents), also when
  // n's rules read the order two levels down
  (void)m_A.termKey(n);
  llvm::SmallVector<unsigned, 16> cands;
  m_sched.candidates(m_A, m_rules, n, cands);
  if (m_sched.costs())
    return tryRulesCosted(n, cands);
  for (unsigned ri : cands) {
    if (ri >= m_rules.rules.size())
      fatalArena("scheduler", "candidate rule " + std::to_string(ri) +
                                  " is not in the rule set");
    const RuleDef &r = m_rules.rules[ri];
    ++m_stats.calls;
    Candidate c;
    c.rule = ri;
    c.rec.ruleId = int32_t(ri);
    if (!m_M.match(r, n, c))
      continue;
    // build in a speculation: a candidate that changes nothing, or that the
    // scheduler rejects, leaves no trace (nodes, keys, log)
    NodeId out;
    const char *label = nullptr;
    const uint32_t before = m_A.size();
    Arena::Speculation spec(m_A);
    const bool built = m_M.build(r, c, out, label);
    if (!built || !out.valid() || out == n) {
      ++m_stats.idle;
      spec.reject();
      continue;
    }
    if (!m_sched.accept(m_A, r, c, out)) {
      ++m_stats.rejected;
      spec.reject();
      continue;
    }
    const NodeId as[] = {n}, outs[] = {out};
    if (m_checkGain) {
      CandidateView v = shadow(costOf(ri), as, outs, before);
      v.rule = ri;
      commitStep(spec, as, outs, c.rec, label, before, &v);
    } else {
      commitStep(spec, as, outs, c.rec, label, before, nullptr);
    }
    return;
  }
  m_sched.normal(m_A, n);
}

namespace {
/// the scalars of two changes of the potential, one after the other
void addScalars(PotentialDelta &a, const PotentialDelta &b) {
  a.elim += b.elim;
  a.cost += b.cost;
  a.ops += b.ops;
  a.sharedRefs += b.sharedRefs;
  a.ranks += b.ranks;
  a.nest += b.nest;
  a.negRefs += b.negRefs;
  a.leaves += b.leaves;
  a.ranksKnown &= b.ranksKnown;
}
} // namespace

bool Rewriter::followUp(const RuleDef &r, EnableAt at, NodeId target,
                        unsigned &rule, NodeId &out) {
  const Op op = m_A.op(target);
  for (const Enable &e : r.enables) {
    if (e.at != at)
      continue;
    // the port order of the target's operator, restricted to the enabled
    // rules: the first that changes the target fires
    for (unsigned ri : m_rules.byOp[size_t(op)]) {
      if (!std::binary_search(e.ids.begin(), e.ids.end(), ri))
        continue;
      const RuleDef &f = m_rules.rules[ri];
      Candidate c;
      c.rule = ri;
      c.rec.ruleId = int32_t(ri);
      if (!m_M.match(f, target, c))
        continue;
      NodeId o;
      const char *label = nullptr;
      m_M.setFanoutGuard(true);
      const bool built = m_M.build(f, c, o, label);
      const bool fan = m_M.fanoutRead();
      m_M.setFanoutGuard(false);
      if (fan) {
        ++m_stats.lookaheadFanout;
        continue;
      }
      if (!built || !o.valid() || o == target)
        continue;
      rule = ri;
      out = o;
      return true;
    }
  }
  return false;
}

bool Rewriter::lookahead(unsigned ri, const Candidate &c0, NodeId n,
                         CandidateView &v, Chain &ch) {
  const RuleDef &r = m_rules.rules[ri];
  ++m_stats.lookaheadRan;
  ch.steps.clear();
  const uint32_t before = m_A.size();
  Arena::Speculation spec(m_A);
  Candidate c = c0;
  NodeId out;
  const char *label = nullptr;
  if (!m_M.build(r, c, out, label) || !out.valid() || out == n)
    return false;
  ch.steps.push_back({Chain::kRoot, ri, NodeId(), {}});
  unsigned budget = m_budgets.lookaheadSteps;
  // a step whose replacement ranks above its target raises ranks at its
  // commit that a later step does not lower: the joint view's ranks (and
  // order) do not decide then, as for that step alone
  bool raises = m_A.rank(out) > m_A.rank(n);
  // the follow-ups at the results, from step k (rule rk, result x): the
  // last result. A result that existed before is not followed: its rules
  // ran, and its other users would see its replacement too.
  auto follow = [&](size_t k, unsigned rk, NodeId x) {
    while (budget && x.v >= before) {
      unsigned next = 0;
      NodeId y;
      if (!followUp(m_rules.rules[rk], EnableAt::Result, x, next, y))
        break;
      --budget;
      raises |= m_A.rank(y) > m_A.rank(x);
      ch.steps.push_back({int(k), next, NodeId(), {}});
      k = ch.steps.size() - 1;
      rk = next;
      x = y;
    }
    return x;
  };
  const NodeId fin = follow(0, ri, out);
  if (fin == n)
    return false;
  ch.rootLast = ch.steps.size() - 1;
  llvm::SmallVector<NodeId, 8> roots{n}, outs{fin};
  bool users = false;
  for (const Enable &e : r.enables)
    users |= e.at == EnableAt::Users;
  if (users && budget) {
    llvm::SmallVector<NodeId, 8> us;
    for (auto [u, slot] : m_A.users(n)) {
      (void)slot;
      if (!m_A.tentative(u) && !m_A.dying(u) &&
          std::find(us.begin(), us.end(), u) == us.end())
        us.push_back(u);
    }
    if (us.size() > m_budgets.lookaheadUsers) {
      ++m_stats.overBudget;
      us.clear();
    }
    const uint32_t rn = m_A.rank(n);
    for (NodeId u : us) {
      if (!budget)
        break;
      // n occurs in u's cone only as u's argument: then u patched by the
      // commit of n's replacement is u's operator over the replaced
      // arguments, and nothing else in its cone changes (a node with n in
      // its cone ranks above n)
      bool direct = true;
      unsigned walked = 0;
      llvm::SmallVector<NodeId, 16> stack;
      llvm::DenseSet<uint32_t> seen;
      for (NodeId a : m_A.args(u))
        if (a != n)
          stack.push_back(a);
      while (direct && !stack.empty()) {
        const NodeId x = stack.pop_back_val();
        if (x == n) {
          direct = false;
          break;
        }
        if (m_A.rank(x) <= rn || !seen.insert(x.v).second)
          continue;
        if (++walked > m_budgets.lookaheadWalk) {
          ++m_stats.overBudget;
          direct = false;
          break;
        }
        for (NodeId a : m_A.args(x))
          stack.push_back(a);
      }
      if (!direct)
        continue;
      llvm::SmallVector<NodeId, 4> args, recorded;
      for (NodeId a : m_A.args(u)) {
        args.push_back(a == n ? fin : a);
        // the commit makes another node of fin's structure
        recorded.push_back(a == n ? NodeId() : a);
      }
      const NodeId up =
          m_A.mkShared(m_A.op(u), m_A.sort(u), m_A.param(u), args);
      // an existing node: the patched u is a duplicate (a later hashcons
      // merge), which the joint view would not see
      if (up.v < before)
        continue;
      unsigned r2 = 0;
      NodeId o2;
      if (!followUp(r, EnableAt::Users, up, r2, o2))
        continue;
      --budget;
      const bool raisesBefore = raises;
      // (the commit's target is u, of u's rank)
      raises |= m_A.rank(o2) > m_A.rank(u);
      const size_t mark = ch.steps.size();
      ch.steps.push_back({Chain::kUser, r2, u, recorded});
      const NodeId f2 = follow(mark, r2, o2);
      // the user's last result: not the root, nor an existing node over
      // it (it is patched by the root's replacement, and the joint view
      // would cost its old arguments)
      bool overRoot = f2 == n || f2 == u;
      if (!overRoot && f2.v < before)
        for (NodeId a : m_A.args(f2))
          overRoot |= a == n;
      if (overRoot) {
        raises = raisesBefore;
        budget += unsigned(ch.steps.size() - mark);
        ch.steps.resize(mark);
        continue;
      }
      roots.push_back(u);
      outs.push_back(f2);
    }
  }
  if (ch.steps.size() == 1)
    return false;
  // revisits: the joint view's fanout ranges (shadow) and the new nodes of
  // its frontier wait as a candidate's do, if every view at the node is
  // rejected ("Revisiting rejected candidates")
  v = jointShadow(n, roots, outs, before);
  if (m_frontier)
    for (NodeId o : outs)
      collectFrontier(o);
  v.rule = ri;
  v.followUps = unsigned(ch.steps.size() - 1);
  if (raises) {
    v.delta.ranksKnown = false;
    v.delta.order = 0;
  }
  return true;
}

CandidateView Rewriter::jointShadow(NodeId n,
                                    llvm::SmallVectorImpl<NodeId> &roots,
                                    llvm::SmallVectorImpl<NodeId> &outs,
                                    uint32_t before) {
  // every use of n is by a user the joint step rewrites: n's replacement
  // gets those uses at the commit and loses them to the users' steps, so
  // it is not kept (the shadow keeps every replacement), and n dies with
  // its users
  int64_t rest = m_A.fanout(n);
  for (auto [u, slot] : m_A.users(n)) {
    (void)slot;
    if (m_A.tentative(u) ||
        std::find(roots.begin() + 1, roots.end(), u) != roots.end())
      --rest;
  }
  if (rest == 0) {
    roots.erase(roots.begin());
    outs.erase(outs.begin());
  }
  // the run's cost: no rule with a cost of its own takes part
  return shadow(m_cost, roots, outs, before);
}

bool Rewriter::replayChain(NodeId n, const Candidate &c0, const Chain &ch,
                           const CandidateView &jv, const char *&why) {
  // The joint view was costed over one speculation in which every node that
  // existed before stays as it was. The commit runs the steps one after the
  // other, and each commit changes what the next step's build finds:
  //  - a replaced target (n, a rewritten user) is forwarded, so a lookup of
  //    its structure makes a new node;
  //  - collect kills the nodes only the replaced targets used: a lookup of
  //    one makes a new node of the same structure, whose rank may be below
  //    the killed node's (ranks are upper bounds after patches);
  //  - the surviving users of a replaced target are patched to its
  //    replacement: a lookup of their new structure finds them;
  //  - a user's step is built at the user itself, not at its rebuilt form.
  // The replay builds the chain again in the commit's order in a
  // speculation and checks that no build depends on one of these
  // differences; then the commit makes the nodes the replay made (or new
  // copies of them, with their costs, ranks and fanouts) and its steps add
  // up to the replay's joint view, which must be jv.
  const uint32_t before = m_A.size();
  // the targets that exist now (n, the rewritten users): forwarded by the
  // commit of their step; and the nodes the commit may kill with them,
  // their MFFC over the nodes that exist now (fanouts read before the
  // speculation; the uses the new nodes add are left out, so an upper
  // bound): node -> the step whose commit forwards or may kill it
  llvm::DenseMap<uint32_t, size_t> forwardedAt, mayDieAt;
  {
    llvm::DenseMap<uint32_t, uint32_t> deadUses;
    for (size_t k = 0; k < ch.steps.size(); ++k) {
      const Chain::Step &st = ch.steps[k];
      if (k != 0 && st.from != Chain::kUser)
        continue;
      const NodeId t = k == 0 ? n : st.user;
      forwardedAt.try_emplace(t.v, k);
      llvm::SmallVector<uint32_t, 16> stack{t.v};
      while (!stack.empty()) {
        const uint32_t x = stack.pop_back_val();
        if (!mayDieAt.try_emplace(x, k).second)
          continue;
        for (NodeId a : m_A.args(NodeId(x)))
          if (!mayDieAt.count(a.v) && ++deadUses[a.v] == m_A.fanout(a))
            stack.push_back(a.v);
      }
    }
  }
  auto stampedBy = [](const llvm::DenseMap<uint32_t, size_t> &m, uint32_t x,
                      size_t k, bool orAt) {
    auto it = m.find(x);
    return it != m.end() && (it->second < k || (orAt && it->second == k));
  };
  // the current end of each forwarded target's chain (its surviving users
  // are patched to it)
  llvm::DenseMap<uint32_t, uint32_t> endOf, ownerOfEnd;
  bool raises = false;
  std::vector<NodeId> res(ch.steps.size());
  std::vector<uint32_t> owner(ch.steps.size()); // the existing target
  Arena::Speculation spec(m_A);
  auto fail = [&](const char *w) {
    why = w;
    return false;
  };
  for (size_t k = 0; k < ch.steps.size(); ++k) {
    const Chain::Step &st = ch.steps[k];
    const RuleDef &r = m_rules.rules[st.rule];
    NodeId t, up;
    if (st.from == Chain::kRoot) {
      t = n;
      owner[k] = n.v;
    } else if (st.from == Chain::kUser) {
      // the user as the commit sees it: its arguments with n replaced by
      // the end of n's chain (the commit checks they are these)
      llvm::SmallVector<NodeId, 4> args;
      for (NodeId a : st.args)
        args.push_back(a.valid() ? a : res[ch.rootLast]);
      up = m_A.mkShared(m_A.op(st.user), m_A.sort(st.user), m_A.param(st.user),
                        args);
      if (up.v < before)
        return fail("user-exists");
      t = up;
      owner[k] = st.user.v;
    } else {
      t = res[size_t(st.from)];
      owner[k] = owner[size_t(st.from)];
    }
    Candidate c;
    if (k == 0) {
      c = c0;
    } else {
      c.rule = st.rule;
      c.rec.ruleId = int32_t(st.rule);
      if (!m_M.match(r, t, c))
        return fail("no-match");
    }
    NodeId out;
    const char *label = nullptr;
    m_M.setFanoutGuard(k > 0);
    const bool built = m_M.build(r, c, out, label);
    const bool fan = m_M.fanoutRead();
    m_M.setFanoutGuard(false);
    if (!built || !out.valid() || out == t)
      return fail("no-build");
    if (fan)
      return fail("fanout");
    const uint32_t rankT =
        st.from == Chain::kUser ? m_A.rank(st.user) : m_A.rank(t);
    raises |= m_A.rank(out) > rankT;
    // the step's new cone, as its commit keeps it: the tentative nodes
    // reachable from out, and the existing nodes they reach
    llvm::SmallVector<NodeId, 16> stack{out};
    llvm::DenseSet<uint32_t> seen;
    while (!stack.empty()) {
      const NodeId x = stack.pop_back_val();
      if (!seen.insert(x.v).second)
        continue;
      if (x == up)
        return fail("user-reused"); // the commit's result would hold u
      if (!m_A.tentative(x)) {
        // a target forwarded by now (or this step's own: a cycle)
        if (stampedBy(forwardedAt, x.v, k, /*orAt=*/true))
          return fail("forwarded");
        // a killed node made again: the same structure, but its rank is
        // that of a new node
        if (jv.delta.ranksKnown && stampedBy(mayDieAt, x.v, k, false) &&
            m_A.arity(x)) {
          uint32_t fresh = 0;
          for (NodeId a : m_A.args(x))
            fresh = std::max(fresh, m_A.rank(a) + 1);
          if (fresh != m_A.rank(x))
            return fail("rank");
        }
        continue;
      }
      // a new node over the end of a replaced target's chain: the
      // target's surviving users are patched to that end, and one of the
      // same structure is found instead of made
      for (NodeId a : m_A.args(x)) {
        auto oe = ownerOfEnd.find(a.v);
        if (oe == ownerOfEnd.end())
          continue;
        const NodeId tt(oe->second);
        for (auto [w, slot] : m_A.users(tt)) {
          (void)slot;
          if (m_A.tentative(w) || stampedBy(forwardedAt, w.v, k, false) ||
              m_A.op(w) != m_A.op(x) || m_A.param(w) != m_A.param(x) ||
              m_A.arity(w) != m_A.arity(x) ||
              (m_A.op(w) != Op::Opaque && m_A.sort(w) != m_A.sort(x)))
            continue;
          bool same = true;
          for (uint32_t i = 0; same && i < m_A.arity(w); ++i) {
            NodeId b = m_A.arg(w, i);
            if (auto e = endOf.find(b.v); e != endOf.end())
              b = NodeId(e->second);
            same = b == m_A.arg(x, i);
          }
          if (same)
            return fail("patched-user");
        }
      }
      for (NodeId a : m_A.args(x))
        stack.push_back(a);
    }
    res[k] = out;
    // the commit: the users of the existing target (and of every target of
    // its chain) are patched to out
    const NodeId ow(owner[k]);
    if (auto e = endOf.find(ow.v); e != endOf.end())
      ownerOfEnd.erase(e->second);
    endOf[ow.v] = out.v;
    ownerOfEnd[out.v] = ow.v;
  }
  // the replay's joint view: the roots and replacements of lookahead
  llvm::SmallVector<NodeId, 8> roots{n}, outs{res[ch.rootLast]};
  for (size_t k = 0; k < ch.steps.size(); ++k)
    if (ch.steps[k].from == Chain::kUser) {
      // the end of the user's chain
      size_t last = k;
      for (size_t j = k + 1; j < ch.steps.size(); ++j)
        if (ch.steps[j].from >= 0 && owner[j] == owner[k])
          last = j;
      roots.push_back(ch.steps[k].user);
      outs.push_back(res[last]);
    }
  CandidateView v = jointShadow(n, roots, outs, before);
  if (raises) {
    v.delta.ranksKnown = false;
    v.delta.order = 0;
  }
  if (v.gain != jv.gain || !v.delta.sameScalars(jv.delta) ||
      v.delta.ranksKnown != jv.delta.ranksKnown)
    return fail("view");
  return true;
}

void Rewriter::commitChain(NodeId n, Candidate &c0, const Chain &ch,
                           const CandidateView &jv) {
  const char *first = m_rules.rules[ch.steps.front().rule].name.c_str();
  Potential pBefore;
  if (m_checkGain)
    pBefore = potentialOf(m_A, m_cost);
  PotentialDelta sum;
  int64_t gain = 0;
  std::vector<NodeId> res(ch.steps.size());
  m_inChain = true;
  for (size_t k = 0; k < ch.steps.size(); ++k) {
    const Chain::Step &st = ch.steps[k];
    const RuleDef &r = m_rules.rules[st.rule];
    const NodeId t = st.from == Chain::kRoot   ? n
                     : st.from == Chain::kUser ? st.user
                                               : res[size_t(st.from)];
    auto stop = [&](const std::string &why) {
      fatalArena("lookahead",
                 std::string(first) + ": follow-up " + std::to_string(k) +
                     " (" + r.name + "): " + why,
                 t.v);
    };
    if (!m_A.alive(t))
      stop("its target is no longer alive");
    if (st.from == Chain::kUser) {
      auto as = m_A.args(t);
      bool same = as.size() == st.args.size();
      for (size_t i = 0; same && i < as.size(); ++i)
        same = as[i] == (st.args[i].valid() ? st.args[i] : res[ch.rootLast]);
      if (!same)
        stop("the user's arguments are not the predicted ones");
    }
    Candidate c;
    if (k == 0) {
      c = c0;
    } else {
      c.rule = st.rule;
      c.rec.ruleId = int32_t(st.rule);
      if (!m_M.match(r, t, c))
        stop("it does not match again");
    }
    NodeId out;
    const char *label = nullptr;
    const uint32_t before = m_A.size();
    Arena::Speculation spec(m_A);
    if (!m_M.build(r, c, out, label) || !out.valid() || out == t)
      stop("it does not build again");
    const NodeId as[] = {t}, outs[] = {out};
    CandidateView v = shadow(m_cost, as, outs, before);
    v.rule = st.rule;
    addScalars(sum, v.delta);
    gain += v.gain;
    res[k] = out;
    commitStep(spec, as, outs, c.rec, label, before, &v);
  }
  m_inChain = false;
  // the steps' changes, each exact, add up to the change of the whole
  // query: it must be the joint view's (which the policy admitted)
  if (gain != jv.gain || !sum.sameScalars(jv.delta) ||
      sum.ranksKnown != jv.delta.ranksKnown)
    fatalArena("lookahead",
               std::string(first) + ": the steps' changes (gain " +
                   std::to_string(gain) + ", " + str(sum) +
                   ") are not the joint view's (gain " +
                   std::to_string(jv.gain) + ", " + str(jv.delta) + ")",
               n.v);
  ++m_stats.lookaheadChosen;
  m_stats.lookaheadFollowUps += ch.steps.size() - 1;
  ++m_stats.perRuleLookahead[first];
  if (m_checkGain) {
    const Potential pAfter = potentialOf(m_A, m_cost);
    if (int64_t(pBefore.cost) - int64_t(pAfter.cost) != jv.gain)
      fatalArena("gain",
                 std::string(first) + ": a joint step's gain is not the "
                                      "whole recount's",
                 n.v);
    if (pAfter.minus(pBefore).sign() >= 0)
      fatalArena("potential",
                 std::string(first) + ": a joint step did not lower the "
                                      "potential",
                 n.v);
  }
}

void Rewriter::tryRulesCosted(NodeId n, llvm::ArrayRef<unsigned> cands) {
  // each candidate is costed: estimated by a dry run of its rule (no node
  // made), else built in a speculation, shadow-costed and rejected; the
  // policy chooses by index; only the winner is built (again, if it was
  // built: deterministic) and committed, and its costing is checked against
  // that build. The term order is a function of the terms, so exploration
  // order does not show in the result.
  llvm::SmallVector<Candidate, 4> cs;
  llvm::SmallVector<CandidateView, 4> views;
  llvm::SmallVector<const char *, 4> labels;
  llvm::SmallVector<uint8_t, 4> estimated;
  // lookahead: the joint steps that replaced a candidate's view (chainOf:
  // the index of a candidate's joint step, -1 for none)
  std::vector<Chain> chains;
  llvm::SmallVector<int, 4> chainOf;
  // ... and the candidate's own view, in case its joint step's replay does
  // not agree (replayChain)
  llvm::SmallVector<CandidateView, 4> alone;
  // the new nodes the candidates would make whose arguments exist: if every
  // candidate is rejected, the node waits for them (a candidate's gain
  // changes when a node it would make exists, made by a later commit)
  std::vector<uint64_t> frontier;
  // ... and the fanout ranges in which the candidates' views stay the same
  std::vector<std::array<uint32_t, 3>> ranges;
  if (m_revisit) {
    if (m_tryNo.size() <= n.v)
      m_tryNo.resize(m_A.size(), 0);
    ++m_tryNo[n.v];
    m_frontier = &frontier;
    if (m_fanoutRevisit)
      m_fanRange = &ranges;
  }
  for (unsigned ri : cands) {
    if (ri >= m_rules.rules.size())
      fatalArena("scheduler", "candidate rule " + std::to_string(ri) +
                                  " is not in the rule set");
    const RuleDef &r = m_rules.rules[ri];
    ++m_stats.calls;
    Candidate c;
    c.rule = ri;
    c.rec.ruleId = int32_t(ri);
    if (!m_M.match(r, n, c))
      continue;
    if (views.size() >= m_budgets.candidatesPerNode) {
      ++m_stats.overBudget;
      break;
    }
    Candidate fresh = c; // a builtin appends its witness while building
    const char *label = nullptr;
    CandidateView v;
    bool est = false;
    if (!costCandidate(ri, c, n, /*bound=*/true, v, label, {}, nullptr, nullptr,
                       &est)) {
      ++m_stats.idle;
      continue;
    }
    ++m_stats.costed;
    if (!v.bound && !v.drops())
      ++m_counts.noDrop[label];
    // lookahead: a step the policy rejects alone, costed with the follow-ups
    // its rule enables; admitted, the joint step takes the step's place
    int chain = -1;
    alone.push_back(v);
    if (m_lookahead && !r.enables.empty() && !m_sched.admit(m_A, m_rules, v)) {
      CandidateView jv;
      Chain ch;
      if (lookahead(ri, fresh, n, jv, ch) && m_sched.admit(m_A, m_rules, jv)) {
        ++m_stats.lookaheadAdmitted;
        v = jv;
        chains.push_back(std::move(ch));
        chain = int(chains.size() - 1);
      }
    }
    chainOf.push_back(chain);
    cs.push_back(fresh);
    views.push_back(v);
    labels.push_back(label);
    estimated.push_back(est);
    if (m_sched.enough(m_A, m_rules, views))
      break;
  }
  m_frontier = nullptr;
  m_fanRange = nullptr;
  int pick = views.empty() ? -1 : m_sched.choose(m_A, m_rules, views);
  // a joint step is replayed in the order of its commit first; if the
  // replay does not agree with its view, the candidate's own view takes its
  // place and the policy chooses again (docs/design/Arena.md, "Commit, log
  // and termination")
  while (pick >= 0 && size_t(pick) < views.size() && chainOf[pick] >= 0) {
    const char *why = "";
    if (replayChain(n, cs[pick], chains[size_t(chainOf[pick])], views[pick],
                    why))
      break;
    ++m_stats.lookaheadFallback;
    ++m_stats.perReasonLookaheadFallback[why];
    views[pick] = alone[pick];
    chainOf[pick] = -1;
    pick = m_sched.choose(m_A, m_rules, views);
  }
  if (pick < 0 && !frontier.empty()) {
    std::sort(frontier.begin(), frontier.end());
    frontier.erase(std::unique(frontier.begin(), frontier.end()),
                   frontier.end());
    for (uint64_t h : frontier)
      m_waits[h].push_back({n.v, m_tryNo[n.v]});
  }
  if (pick < 0 && !ranges.empty()) {
    // one range per watched node: the intersection (every view stays the
    // same in it)
    std::sort(ranges.begin(), ranges.end());
    for (size_t i = 0; i < ranges.size();) {
      const uint32_t x = ranges[i][0];
      uint32_t lo = 0, hi = ~0u;
      for (; i < ranges.size() && ranges[i][0] == x; ++i) {
        lo = std::max(lo, ranges[i][1]);
        hi = std::min(hi, ranges[i][2]);
      }
      // a node of a candidate's speculation would be a row given back
      if (x >= m_A.size())
        fatalArena("stale-id", "a fanout wait on a node given back", x);
      if (!m_A.alive(NodeId(x)))
        continue;
      m_fanWaits[x].push_back({n.v, m_tryNo[n.v], lo, hi});
      m_A.watchFanout(NodeId(x));
    }
  }
  if (pick < -1 || (pick >= 0 && size_t(pick) >= views.size()))
    fatalArena("scheduler", "choose returned candidate " +
                                std::to_string(pick) + " out of range");
  for (size_t i = 0; i < views.size(); ++i)
    if (int(i) != pick) {
      ++m_stats.rejected;
      ++m_counts.rejected[labels[i]];
    }
  if (pick < 0) {
    m_sched.normal(m_A, n);
    return;
  }
  if (views[pick].bound)
    fatalArena("scheduler",
               std::string(labels[pick]) +
                   ": choose returned a step it rejects by its gain "
                   "(rejectsByGain)",
               n.v);
  if (!views[pick].drops())
    fatalArena("scheduler",
               std::string(labels[pick]) +
                   ": choose returned a step that does not lower the "
                   "potential",
               n.v);
  Candidate &c = cs[pick];
  if (chainOf[pick] >= 0)
    return commitChain(n, c, chains[size_t(chainOf[pick])], views[pick]);
  const RuleDef &r = m_rules.rules[c.rule];
  NodeId out;
  const char *label = nullptr;
  const uint32_t before = m_A.size();
  Arena::Speculation spec(m_A);
  if (!m_M.build(r, c, out, label) || !out.valid() || out == n)
    fatalArena("rule", r.name + ": a chosen candidate does not build again",
               n.v);
  const NodeId as[] = {n}, outs[] = {out};
  // the winner's estimate (or first build) against its build: always, not
  // only in check mode
  CandidateView v = shadow(costOf(c.rule), as, outs, before);
  v.rule = c.rule;
  if (!sameView(v, views[pick]))
    fatalArena(estimated[pick] ? "estimate" : "gain",
               r.name + ": a candidate's gain or potential changed between "
                        "its costing and its build",
               n.v);
  if (r.gate == Gate::CostGated && v.gain == 0)
    ++m_counts.tie[label];
  if (r.gate == Gate::NeverRaises && v.gain < 0)
    ++m_counts.negative[label];
  commitStep(spec, as, outs, c.rec, label, before, &v);
}

void Rewriter::computeProbes(NodeId u, ProbeEntry &e) {
  ++m_stats.probesComputed;
  e.ps.clear();
  e.reads = DryReads();
  e.cacheable = true;
  // u's shared-sum arguments (their fanouts are read: recorded)
  llvm::SmallVector<NodeId, 4> sargs;
  for (NodeId a : m_A.args(u)) {
    if (m_A.op(a) != Op::BAdd)
      continue;
    const uint32_t f = m_A.fanout(a);
    e.reads.fanouts.push_back({a.v, f});
    if (f > 1 && std::find(sargs.begin(), sargs.end(), a) == sargs.end())
      sargs.push_back(a);
  }
  llvm::SmallVector<unsigned, 16> cands;
  m_sched.candidates(m_A, m_rules, u, cands);
  unsigned costed = 0;
  for (unsigned ri : cands) {
    if (ri >= m_rules.rules.size())
      fatalArena("scheduler", "candidate rule " + std::to_string(ri) +
                                  " is not in the rule set");
    const RuleDef &r = m_rules.rules[ri];
    // a group is judged by the run's cost: a rule with a cost of its own
    // takes no part (RuleDef::cost)
    if (costOf(ri) != m_cost)
      continue;
    ++m_stats.calls;
    Candidate c;
    c.rule = ri;
    c.rec.ruleId = int32_t(ri);
    if (!m_M.match(r, u, c))
      continue;
    if (costed >= m_budgets.candidatesPerNode) {
      ++m_stats.overBudget;
      break;
    }
    Candidate fresh = c;
    const char *label = nullptr;
    CandidateView v;
    llvm::SmallVector<int64_t, 4> after;
    bool est = false;
    const bool built = costCandidate(ri, c, u, /*bound=*/false, v, label, sargs,
                                     &after, &e.reads, &est);
    // a candidate costed by a build read what no record holds
    e.cacheable &= est;
    if (!built) {
      ++m_stats.idle;
      continue;
    }
    ++m_stats.costed;
    ++costed;
    Probe p{fresh, v.gain, {}};
    for (size_t k = 0; k < sargs.size(); ++k)
      p.after.push_back({sargs[k].v, after[k]});
    e.ps.push_back(std::move(p));
  }
  // nothing in u's cone changes until the next patch, which marks it. A
  // node below u that this cleans was patched since its own probe, if it
  // has one: that probe is stale, and the clean flag no longer shows it
  llvm::SmallVector<NodeId, 16> cleaned;
  m_A.cleanCone(u, &cleaned);
  for (NodeId c : cleaned)
    if (c != u) {
      auto it = m_probes.find(c.v);
      if (it != m_probes.end())
        it->second.cacheable = false;
    }
}

void Rewriter::WaitCarry::triggered(const Arena &A, uint32_t mark,
                                    std::vector<NodeId> &out,
                                    bool check) const {
  for (const Fan &f : fans) {
    const NodeId x(f.x);
    if (!A.alive(NodeId(f.node)))
      continue;
    if (!A.alive(x) || A.fanout(x) < f.lo || A.fanout(x) > f.hi)
      out.push_back(NodeId(f.node));
  }
  if (structs.empty())
    return;
  for (uint32_t id = mark; id < A.size(); ++id) {
    const NodeId x(id);
    if (!A.alive(x) || A.tentative(x))
      continue;
    const bool filtered =
        isWide(A.args(x)) &&
        !wideKeys.count(wideKey(A.op(x), A.sort(x).raw, A.param(x), A.args(x)));
    if (filtered && !check)
      continue;
    const mpz_class v = A.op(x) == Op::Num ? A.numValue(x) : mpz_class();
    auto it =
        structs.find(structHash(A.op(x), A.sort(x).raw, A.param(x), A.args(x),
                                A.op(x) == Op::Num ? &v : nullptr));
    if (it == structs.end())
      continue;
    // check mode: the filter skipped no waited-for structure
    if (filtered)
      fatalArena("wide-key",
                 "a wide node is waited for but its key is not in the filter",
                 x.v);
    for (uint32_t w : it->second)
      if (w != id && A.alive(NodeId(w)))
        out.push_back(NodeId(w));
  }
}

std::unique_ptr<Rewriter::ProbeStore> Rewriter::takeProbes() {
  auto s = std::make_unique<ProbeStore>();
  s->map.swap(m_store->map);
  return s;
}

void Rewriter::giveProbes(std::unique_ptr<ProbeStore> s) {
  if (s)
    m_store->map.swap(s->map);
}

void Rewriter::proposeUsers(std::vector<GroupCandidate> &out) {
  // a shared sum: the node the group frees
  auto shared = [&](NodeId n) {
    return m_A.op(n) == Op::BAdd && m_A.fanout(n) > 1;
  };
  // the shared sums of the roots' cones, by term key (deterministic)
  std::vector<uint8_t> seen(m_A.size(), 0);
  std::vector<NodeId> stack, sums;
  for (unsigned i = 0; i < m_A.numRoots(); ++i)
    stack.push_back(m_A.root(i));
  while (!stack.empty()) {
    NodeId n = stack.back();
    stack.pop_back();
    if (seen[n.v] || m_A.dying(n))
      continue;
    seen[n.v] = 1;
    if (shared(n))
      sums.push_back(n);
    for (NodeId a : m_A.args(n))
      stack.push_back(a);
  }
  std::sort(sums.begin(), sums.end(), [&](NodeId a, NodeId b) {
    const uint64_t ka = m_A.termKey(a), kb = m_A.termKey(b);
    return ka != kb ? ka < kb : m_A.termLess(a, b);
  });
  // drop the probes of users that died since the last phase
  for (auto it = m_probes.begin(); it != m_probes.end();)
    it = m_A.alive(NodeId(it->first)) ? std::next(it) : m_probes.erase(it);
  // the costed candidates of a user, each one's gain alone and the fanout
  // its commit leaves to the user's shared-sum arguments: computed once and
  // reused across group phases while valid (computeProbes)
  auto probesOf = [&](NodeId u) -> const std::vector<Probe> & {
    auto it = m_probes.find(u.v);
    if (m_estimates && it != m_probes.end() && it->second.cacheable &&
        m_A.coneClean(u) && it->second.reads.valid(m_A)) {
      ++m_stats.probesReused;
      if (m_checkGain) {
        // the cache's validity argument, checked: recompute and compare
        ProbeEntry e;
        computeProbes(u, e);
        const auto &ps = it->second.ps;
        bool same = ps.size() == e.ps.size();
        for (size_t i = 0; same && i < ps.size(); ++i)
          same = ps[i].c.rule == e.ps[i].c.rule &&
                 ps[i].c.rec.bind == e.ps[i].c.rec.bind &&
                 ps[i].c.rec.adv == e.ps[i].c.rec.adv &&
                 sameFacts(ps[i].c.rec, e.ps[i].c.rec) &&
                 ps[i].gain == e.ps[i].gain && ps[i].after == e.ps[i].after;
        if (!same)
          fatalArena("probe-cache",
                     "a reused mffc.users probe is not the recomputed one",
                     u.v);
      }
      return it->second.ps;
    }
    ProbeEntry &e = m_probes[u.v];
    computeProbes(u, e);
    return e.ps;
  };
  // the users of s, deduplicated
  auto usersOf = [&](NodeId s, llvm::SmallVectorImpl<NodeId> &us) {
    for (auto [u, slot] : m_A.users(s)) {
      (void)slot;
      // a dying user is gone for the search (Arena::setDying)
      if (!m_A.dying(u) && std::find(us.begin(), us.end(), u) == us.end())
        us.push_back(u);
    }
  };
  // the candidate of highest gain alone (ties: rule priority) among those
  // of u that leave s fewer uses
  auto bestFor = [&](NodeId u, NodeId s) -> const Probe * {
    const int64_t fs = m_A.fanout(s);
    const Probe *best = nullptr;
    for (const Probe &p : probesOf(u)) {
      int64_t after = fs;
      for (auto [x, f] : p.after)
        if (x == s.v)
          after = f;
      if (after < fs && (!best || p.gain > best->gain))
        best = &p;
    }
    return best;
  };
  // proposes g unless a root is in the cone of another root (the other's
  // replacement is built over it: that root stays out), fewer than two
  // roots remain (one user alone is the per-node choice, already made) or
  // the same roots were proposed already
  std::set<std::vector<uint32_t>> proposed;
  auto finish = [&](const GroupCandidate &g) {
    llvm::DenseSet<uint32_t> inGroup;
    for (NodeId u : g.roots)
      inGroup.insert(u.v);
    GroupCandidate h;
    h.bind = g.bind;
    // the roots that lie in the cone of another root: a walk from each
    // root's arguments over the nodes ranked above the lowest root
    uint32_t low = UINT32_MAX;
    for (NodeId u : g.roots)
      low = std::min(low, m_A.rank(u));
    llvm::DenseSet<uint32_t> nestedRoots, visited;
    llvm::SmallVector<NodeId, 16> dfs;
    for (NodeId u : g.roots)
      for (NodeId a : m_A.args(u))
        dfs.push_back(a);
    while (!dfs.empty()) {
      const NodeId x = dfs.pop_back_val();
      if (m_A.rank(x) < low || !visited.insert(x.v).second)
        continue;
      if (inGroup.count(x.v))
        nestedRoots.insert(x.v);
      for (NodeId a : m_A.args(x))
        dfs.push_back(a);
    }
    for (size_t i = 0; i < g.roots.size(); ++i) {
      if (nestedRoots.count(g.roots[i].v))
        continue;
      h.roots.push_back(g.roots[i]);
      h.steps.push_back(g.steps[i]);
      auto as = m_A.args(g.roots[i]);
      h.snapshot.emplace_back(as.begin(), as.end());
    }
    if (h.roots.size() < 2)
      return;
    std::vector<uint32_t> key;
    for (NodeId u : h.roots)
      key.push_back(u.v);
    std::sort(key.begin(), key.end());
    if (!proposed.insert(key).second)
      return;
    out.push_back(std::move(h));
  };
  for (NodeId s : sums) {
    if (m_A.fanout(s) > m_budgets.groupUsers) {
      ++m_stats.overBudget;
      continue;
    }
    // the users of s, each by its best candidate that drops a use of s: s
    // dies if all of them go (the shadow build credits s only then)
    GroupCandidate g;
    g.bind = {s};
    llvm::SmallVector<NodeId, 8> us;
    usersOf(s, us);
    for (NodeId u : us)
      if (const Probe *p = bestFor(u, s)) {
        g.roots.push_back(u);
        g.steps.push_back(p->c);
      }
    finish(g);
  }
}

bool Rewriter::buildGroup(GroupCandidate &g, uint32_t before,
                          llvm::SmallVectorImpl<NodeId> &outs,
                          llvm::SmallVectorImpl<Firing> &recs,
                          llvm::SmallVectorImpl<const char *> &labels,
                          bool rematch) {
  const RuleDef &r = m_rules.rules[g.rule];
  if (!r.usersGroup) {
    if (!r.group->build(m_M, g, outs))
      return false;
    for (NodeId x : g.roots) {
      Firing f;
      f.ruleId = int32_t(g.rule);
      f.cls = r.cls.c_str();
      f.bind.push_back(x.v);
      recs.push_back(std::move(f));
      labels.push_back(r.name.c_str());
    }
    return true;
  }
  for (size_t i = 0; i < g.roots.size(); ++i) {
    const NodeId u = g.roots[i];
    const RuleDef &ri = m_rules.rules[g.steps[i].rule];
    Candidate c = g.steps[i];
    if (rematch) {
      // an earlier commit may have changed what the match read below u:
      // match again (search mode) before replaying
      Candidate m;
      m.rule = c.rule;
      m.rec.ruleId = c.rec.ruleId;
      if (!m_M.match(ri, u, m))
        return false;
      c = m;
    }
    NodeId o;
    const char *label = nullptr;
    if (!m_M.build(ri, c, o, label) || !o.valid() || o == u)
      return false;
    outs.push_back(o);
    recs.push_back(c.rec);
    labels.push_back(label);
  }
  if (m_A.size() - before > m_budgets.groupNodes) {
    ++m_stats.overBudget;
    return false;
  }
  // replace patches the users of a root: no replacement may be a root, and
  // no new (tentative) node may have a root as an argument (its step would
  // be logged over a node patched later). Existing nodes that a
  // replacement uses (found by mkShared) may be over a root: the commit
  // patches them in place.
  llvm::DenseSet<uint32_t> roots;
  for (NodeId u : g.roots)
    roots.insert(u.v);
  for (NodeId o : outs)
    if (roots.count(o.v))
      return false;
  for (uint32_t id = before; id < m_A.size(); ++id) {
    const NodeId x(id);
    if (!m_A.alive(x) || !m_A.tentative(x))
      continue;
    for (NodeId a : m_A.args(x))
      if (roots.count(a.v))
        return false;
  }
  return true;
}

unsigned Rewriter::groupPhase() {
  ++m_stats.groupPhases;
  std::vector<GroupCandidate> gs;
  for (unsigned ri = 0; ri < m_rules.rules.size(); ++ri) {
    const RuleDef &r = m_rules.rules[ri];
    if (!r.group && !r.usersGroup)
      continue;
    const size_t first = gs.size();
    uint64_t over = 0;
    if (r.usersGroup)
      proposeUsers(gs);
    else
      r.group->propose(m_M, m_budgets, gs, over);
    m_stats.overBudget += over;
    for (size_t i = first; i < gs.size(); ++i) {
      gs[i].rule = ri;
      // a dying node is gone for the search (Arena::setDying): no group
      // rewrites it (its shadow gain would count a node the potential
      // does not)
      for (NodeId x : gs[i].roots)
        if (m_A.dying(x))
          fatalArena("group", r.name + ": proposed the dying node " +
                                  std::to_string(x.v) + " as a root");
    }
  }
  m_stats.groupsProposed += gs.size();
  if (gs.empty())
    return 0;
  if (gs.size() > m_budgets.groupCandidates) {
    m_stats.overBudget += gs.size() - m_budgets.groupCandidates;
    gs.resize(m_budgets.groupCandidates);
  }
  // cost each group in a speculation of its own
  std::vector<CandidateView> views;
  std::vector<unsigned> idx; // views[k] is gs[idx[k]]
  for (unsigned gi = 0; gi < gs.size(); ++gi) {
    GroupCandidate &g = gs[gi];
    llvm::SmallVector<NodeId, 4> outs;
    llvm::SmallVector<Firing, 4> recs;
    llvm::SmallVector<const char *, 4> labels;
    const uint32_t before = m_A.size();
    Arena::Speculation spec(m_A);
    if (!buildGroup(g, before, outs, recs, labels, /*rematch=*/false)) {
      ++m_stats.idle;
      spec.reject();
      continue;
    }
    CandidateView v = shadow(m_cost, g.roots, outs, before);
    v.rule = g.rule;
    spec.reject();
    ++m_stats.costed;
    if (!v.drops())
      ++m_counts.noDrop[m_rules.rules[g.rule].name.c_str()];
    views.push_back(v);
    idx.push_back(gi);
  }
  llvm::SmallVector<unsigned, 16> order;
  m_sched.chooseGroups(m_A, m_rules, views, order);
  llvm::DenseSet<uint32_t> chosen;
  for (unsigned k : order) {
    if (k >= views.size())
      fatalArena("scheduler", "chooseGroups returned group " +
                                  std::to_string(k) + " out of range");
    chosen.insert(k);
  }
  for (unsigned k = 0; k < views.size(); ++k)
    if (!chosen.count(k)) {
      ++m_stats.rejected;
      ++m_counts.rejected[m_rules.rules[views[k].rule].name.c_str()];
    }
  unsigned fired = 0;
  llvm::DenseSet<uint32_t> touched;
  for (unsigned k : order) {
    GroupCandidate &g = gs[idx[k]];
    const RuleDef &r = m_rules.rules[g.rule];
    bool stale = false;
    for (size_t i = 0; i < g.roots.size() && !stale; ++i) {
      const NodeId x = g.roots[i];
      stale = touched.count(x.v) || !m_A.alive(x) ||
              m_A.args(x) != llvm::ArrayRef<NodeId>(g.snapshot[i]);
    }
    if (stale) {
      ++m_stats.rejected;
      ++m_counts.rejected[r.name.c_str()];
      continue;
    }
    llvm::SmallVector<NodeId, 4> outs;
    llvm::SmallVector<Firing, 4> recs;
    llvm::SmallVector<const char *, 4> labels;
    const uint32_t before = m_A.size();
    Arena::Speculation spec(m_A);
    if (!buildGroup(g, before, outs, recs, labels, /*rematch=*/true)) {
      ++m_stats.idle;
      spec.reject();
      continue;
    }
    CandidateView v = shadow(m_cost, g.roots, outs, before);
    v.rule = g.rule;
    if (!m_sched.admit(m_A, m_rules, v)) {
      ++m_stats.rejected;
      ++m_counts.rejected[r.name.c_str()];
      spec.reject();
      continue;
    }
    if (!v.drops())
      fatalArena("scheduler",
                 r.name + ": admit() took a group that does not lower the "
                          "potential",
                 g.roots.front().v);
    for (NodeId x : g.roots)
      touched.insert(x.v);
    // users of a root are touched too: their arguments change
    for (NodeId x : g.roots)
      for (auto [u, slot] : m_A.users(x)) {
        (void)slot;
        touched.insert(u.v);
      }
    if (v.gain == 0)
      ++m_counts.tie[r.name.c_str()];
    commitStep(spec, g.roots, outs, recs, labels, before, &v);
    ++m_stats.groupsFired;
    ++m_stats.perGroup[r.name];
    ++fired;
  }
  return fired;
}

void Rewriter::checkIds() const {
  // the engine's per-node state names only rows of the table (a node a
  // rejected speculation made gives its row back; docs/design/Arena.md,
  // "Speculation")
  const uint32_t N = m_A.size();
  auto bad = [&](const char *what, uint32_t x) {
    fatalArena("stale-id", std::string(what) + " names a row given back", x);
  };
  if (m_tryNo.size() > N)
    bad("the try counts", uint32_t(m_tryNo.size()));
  for (const auto &[h, ws] : m_waits)
    for (auto [w, no] : ws)
      if (w >= N)
        bad("a wait for a node", w);
  for (const auto &[x, ws] : m_fanWaits) {
    if (x >= N)
      bad("a fanout wait", x);
    for (const FanWait &w : ws)
      if (w.node >= N)
        bad("a fanout wait's waiter", w.node);
  }
  for (const auto &[u, e] : m_probes)
    if (u >= N)
      bad("a probe", u);
  for (NodeId n : m_deferred)
    if (n.v >= N)
      bad("a deferred node", n.v);
  for (const auto &[h, c] : m_chains)
    if (c.node.v >= N)
      bad("a chain's print", c.node.v);
  if (m_noDefer.size() > N)
    bad("the flags of nodes tried after a deferral",
        uint32_t(m_noDefer.size()));
  for (NodeId n : m_held)
    if (n.v >= N)
      bad("a held node", n.v);
  if (m_holdState.size() > N)
    bad("the states of the held nodes", uint32_t(m_holdState.size()));
  if (auto [what, x] = m_sched.staleId(N); what)
    bad(what, x);
  // the memo of stated facts (P3b): a fact names committed nodes only
  if (const NodeId x = m_M.factBeyond(N); x.valid())
    bad("a stated fact", x.v);
}

void Rewriter::run() {
  std::vector<NodeId> surv;
  m_A.setFanoutWatch(1, &m_fanoutEvents);
  m_A.setStaleWatch(&m_staleEvents);
  m_A.setFanoutChangeWatch(&m_fanChanged);
  m_stats.merged += m_A.hashcons(&surv); // a check on hash-consed input
  m_fanoutEvents.clear();
  m_fanChanged.clear();
  m_staleEvents.clear();
  m_sched.start(m_A);
  if (m_hasCarry) {
    // the previous run's open waits (giveWaits), with this run's try numbers
    if (m_tryNo.size() < m_A.size())
      m_tryNo.resize(m_A.size(), 0);
    for (const WaitCarry::Fan &f : m_carry.fans) {
      const NodeId x(f.x), w(f.node);
      if (!m_A.alive(w) || !m_A.alive(x) || m_A.fanout(x) < f.lo ||
          m_A.fanout(x) > f.hi)
        continue; // fired before the run: queued by the caller
      m_fanWaits[f.x].push_back({f.node, m_tryNo[f.node], f.lo, f.hi});
      m_A.watchFanout(x);
    }
    for (const auto &[h, ws] : m_carry.structs)
      for (uint32_t w : ws)
        if (m_A.alive(NodeId(w)))
          m_waits[h].push_back({w, m_tryNo[w]});
    m_wideKeys.insert(m_carry.wideKeys.begin(), m_carry.wideKeys.end());
    m_carry = WaitCarry();
    m_hasCarry = false;
  }
  m_mixedCosts =
      std::any_of(m_rules.rules.begin(), m_rules.rules.end(),
                  [&](const RuleDef &r) { return r.cost && r.cost != m_cost; });
  for (;;) {
    for (NodeId n = m_sched.next(m_A); n.valid(); n = m_sched.next(m_A)) {
      if (!m_A.alive(n))
        fatalArena("scheduler",
                   "next() returned dead node " + std::to_string(n.v));
      // a dying node is gone for the search (Arena::setDying): no rule
      // rewrites it
      if (m_A.dying(n))
        continue;
      tryRules(n);
    }
    if (m_defer && flushDeferred())
      continue;
    if (m_sched.wantsGroups()) {
      const bool fired = groupPhase() > 0;
      m_holding = fired && m_groupFixpoint;
      if (fired)
        continue; // normalize what the groups made, then look again
      if (releaseHeld())
        continue; // normalize what waited for the groups, then look again
    }
    surv.clear();
    const bool check = m_checkGain && m_sched.costs();
    Potential pBefore;
    if (check)
      pBefore = potentialOf(m_A, m_cost);
    const uint32_t k = m_A.hashcons(&surv);
    ++m_stats.rounds;
    m_stats.merged += k;
    if (check && k && potentialOf(m_A, m_cost).minus(pBefore).sign() >= 0)
      fatalArena("potential", "a hashcons round that merged " +
                                  std::to_string(k) +
                                  " nodes did not lower the potential");
    if (m_checkGain)
      checkIds();
    if (k == 0)
      break;
    // the merges' fanout changes, then the waits of nodes that died or
    // were tried again (no wake would count)
    flushFanoutWaits();
    pruneWaits();
    for (NodeId s : surv) {
      llvm::SmallVector<NodeId, 8> users;
      for (auto [u, slot] : m_A.users(s)) {
        (void)slot;
        users.push_back(u);
      }
      wakeUsers(s, users, /*all=*/true);
      if (m_revisit)
        for (NodeId u : users)
          exists(u);
    }
    flushStaleEvents();
    flushFanoutEvents();
  }
  // the loop above ends only with an empty queue: a node woken after the
  // queue ran dry and not tried is a fixpoint missed
  for (NodeId n = m_sched.next(m_A); n.valid(); n = m_sched.next(m_A))
    if (!m_A.dying(n))
      fatalArena("queue", "the run ends with a queued node", n.v);
  if (m_holding || !m_held.empty())
    fatalArena("held", "the run ends with nodes held back for the groups",
               m_held.empty() ? 0 : m_held.front().v);
  m_A.setFanoutWatch(1, nullptr);
  m_A.setStaleWatch(nullptr);
  m_A.setFanoutChangeWatch(nullptr);
  m_leftWaits = WaitCarry();
  for (auto &[x, ws] : m_fanWaits) {
    if (m_A.alive(NodeId(x)))
      m_A.unwatchFanout(NodeId(x));
    for (const FanWait &w : ws)
      if (m_A.alive(NodeId(w.node)) && m_tryNo[w.node] == w.tryNo)
        m_leftWaits.fans.push_back({x, w.lo, w.hi, w.node});
  }
  for (auto &[h, ws] : m_waits)
    for (auto [w, no] : ws)
      if (m_A.alive(NodeId(w)) && m_tryNo[w] == no)
        m_leftWaits.structs[h].push_back(w);
  if (!m_leftWaits.structs.empty())
    m_leftWaits.wideKeys = m_wideKeys;
  m_fanWaits.clear();
  m_stats.overBudget += m_M.takeOverBudget();
  auto flush = [](LabelCounts &c, std::map<std::string, uint64_t> &out) {
    for (auto &[label, k] : c)
      out[label] += k;
    c.clear();
  };
  flush(m_counts.fired, m_stats.perRule);
  flush(m_counts.rejected, m_stats.perRuleRejected);
  flush(m_counts.tie, m_stats.perRuleTie);
  flush(m_counts.negative, m_stats.perRuleNegative);
  flush(m_counts.noDrop, m_stats.perRuleNoDrop);
  flush(m_counts.estimated, m_stats.perRuleEstimated);
  flush(m_counts.bound, m_stats.perRuleBound);
  flush(m_counts.fallback, m_stats.perRuleFallback);
}

//===----------------------------------------------------------------------===//
// PortScheduler
//===----------------------------------------------------------------------===//

void PortScheduler::RankSet::insert(uint32_t r) {
  for (size_t l = 0;; ++l, r >>= 6) {
    if (l == m_levels.size()) // a new top level over the old one's word 0
      m_levels.push_back(
          std::vector<uint64_t>(1, l && m_levels[l - 1][0] ? 1 : 0));
    std::vector<uint64_t> &words = m_levels[l];
    const size_t i = r >> 6;
    if (i >= words.size())
      words.resize(i + 1, 0);
    ++m_visits;
    const bool had = words[i] != 0;
    words[i] |= uint64_t(1) << (r & 63);
    if (had || (l + 1 == m_levels.size() && words.size() == 1))
      return; // the levels above say so already, or there are none
  }
}

void PortScheduler::RankSet::erase(uint32_t r) {
  for (std::vector<uint64_t> &words : m_levels) {
    ++m_visits;
    uint64_t &w = words[r >> 6];
    w &= ~(uint64_t(1) << (r & 63));
    if (w)
      return;
    r >>= 6;
  }
}

uint32_t PortScheduler::RankSet::first() {
  if (m_levels.empty() || !m_levels.back()[0])
    return kNone;
  uint32_t r = 0;
  for (size_t l = m_levels.size(); l-- > 0;) {
    ++m_visits;
    r = (r << 6) | uint32_t(llvm::countr_zero(m_levels[l][r]));
  }
  return r;
}

void PortScheduler::push(const Arena &A, NodeId n) {
  // a speculation's node is not queued: its id is given back when the
  // speculation is rejected (docs/design/Arena.md, "Speculation")
  if (n.v >= A.size() || A.tentative(n))
    fatalArena("scheduler", "a node of a speculation queued", n.v);
  if (!A.alive(n) || done(n))
    return;
  uint32_t key = n.v;
  if (m_ties == Ties::Walk) {
    if (walkPos(n) == kNoPos) { // made, and no replacing() reached it
      if (n.v >= m_pos.size())
        m_pos.resize(n.v + 1, kNoPos);
      m_pos[n.v] = m_lastPos;
    }
    key = m_pos[n.v];
  }
  if (m_ties == Ties::Id) {
    const uint32_t r = A.rank(n);
    if (r >= m_ranks.size())
      m_ranks.resize(std::max<size_t>(r + 1, 2 * m_ranks.size()));
    m_ranks[r].push(n.v);
    m_queued.insert(r);
    return;
  }
  m_heap.push_back({A.rank(n), key, n.v});
  std::push_heap(m_heap.begin(), m_heap.end(), std::greater<Item>());
}

void PortScheduler::startWalk(const Arena &A) {
  // post-order of the roots' cones: roots in the term order, each node's
  // arguments in the term order, a node at its first finish
  m_pos.assign(A.size(), kNoPos);
  // the keys the walk computes are forgotten after it (the cache is as
  // with ties by id): cached keys above the frontier would make every
  // patch below report its whole cone stale, and wake its users
  std::vector<NodeId> uncached;
  for (uint32_t i = 0; i < A.size(); ++i)
    if (A.alive(NodeId(i)) && !A.termKeyCached(NodeId(i)))
      uncached.push_back(NodeId(i));
  llvm::SmallVector<NodeId, 16> roots;
  for (unsigned i = 0; i < A.numRoots(); ++i)
    roots.push_back(A.root(i));
  auto less = [&](NodeId x, NodeId y) { return A.termLess(x, y); };
  std::sort(roots.begin(), roots.end(), less);
  std::vector<uint8_t> entered(A.size(), 0);
  // (node, its arguments sorted, the next one to enter)
  struct Frame {
    NodeId n;
    llvm::SmallVector<NodeId, 4> args;
    size_t next = 0;
  };
  std::vector<Frame> stack;
  uint32_t pos = 0;
  auto enter = [&](NodeId n) {
    if (entered[n.v])
      return;
    entered[n.v] = 1;
    Frame f{n, {}, 0};
    f.args.append(A.args(n).begin(), A.args(n).end());
    std::sort(f.args.begin(), f.args.end(), less);
    stack.push_back(std::move(f));
  };
  for (NodeId r : roots) {
    enter(r);
    while (!stack.empty()) {
      Frame &f = stack.back();
      if (f.next < f.args.size()) {
        enter(f.args[f.next++]); // may move f
        continue;
      }
      m_pos[f.n.v] = pos++;
      stack.pop_back();
    }
  }
  A.forgetTermKeys(uncached);
}

void PortScheduler::replacing(const Arena &A, NodeId n, NodeId out) {
  if (m_ties != Ties::Walk)
    return;
  // the nodes the commit made below out (no position yet) take n's
  const uint32_t p = walkPos(n);
  if (p == kNoPos)
    return;
  llvm::SmallVector<NodeId, 16> stack{out};
  while (!stack.empty()) {
    const NodeId x = stack.pop_back_val();
    if (!A.alive(x) || walkPos(x) != kNoPos)
      continue;
    // as push(): the commit kept x, so its row is not given back
    if (A.tentative(x))
      fatalArena("scheduler", "a node of a speculation positioned", x.v);
    if (x.v >= m_pos.size())
      m_pos.resize(x.v + 1, kNoPos);
    m_pos[x.v] = p;
    for (NodeId a : A.args(x))
      stack.push_back(a);
  }
}

std::pair<const char *, uint32_t> PortScheduler::staleId(uint32_t rows) const {
  // the state grows only for nodes that exist outside a speculation (made
  // nodes are positioned, queued and tried after their commit), so none of
  // it reaches a row given back
  if (m_done.size() > rows)
    return {"the scheduler's tried flags", uint32_t(m_done.size() - 1)};
  if (m_pos.size() > rows)
    return {"the walk's positions", uint32_t(m_pos.size() - 1)};
  for (const RankQueue &q : m_ranks) {
    for (size_t i = q.pos; i < q.run.size(); ++i)
      if (q.run[i] >= rows)
        return {"a queued node", q.run[i]};
    for (uint32_t id : q.late)
      if (id >= rows)
        return {"a queued node", id};
  }
  for (const Item &it : m_heap)
    if (it.id >= rows)
      return {"a queued node", it.id};
  for (const auto &[rank, b] : m_batches)
    for (uint32_t id : b.ids)
      if (id >= rows)
        return {"a batch", id};
  return {nullptr, 0};
}

void PortScheduler::start(const Arena &A) {
  if (m_only && m_ties != Ties::Walk) {
    // an incremental phase: the nodes a change made or touched
    for (NodeId n : *m_only)
      if (n.v < A.size() && A.alive(n) && !A.tentative(n) && A.fanout(n))
        push(A, n);
    for (unsigned i = 0; i < A.numRoots(); ++i)
      push(A, A.root(i));
    return;
  }
  if (m_ties == Ties::Walk)
    startWalk(A);
  // every live node of the roots' cones
  std::vector<uint8_t> seen(A.size(), 0);
  std::vector<NodeId> stack;
  for (unsigned i = 0; i < A.numRoots(); ++i)
    stack.push_back(A.root(i));
  while (!stack.empty()) {
    NodeId n = stack.back();
    stack.pop_back();
    if (seen[n.v])
      continue;
    seen[n.v] = 1;
    for (NodeId a : A.args(n))
      stack.push_back(a);
  }
  for (uint32_t id = 0; id < A.size(); ++id) // by id: sorted runs
    if (seen[id])
      push(A, NodeId(id));
}

NodeId PortScheduler::next(const Arena &A) {
  if (m_ties == Ties::Term)
    return nextByTerm(A);
  if (m_ties == Ties::Id) {
    for (uint32_t r; (r = m_queued.first()) != RankSet::kNone;) {
      const NodeId n(m_ranks[r].pop());
      if (m_ranks[r].empty())
        m_queued.erase(r);
      if (!A.alive(n) || done(n))
        continue;
      if (A.rank(n) == r)
        return n;
      push(A, n); // raised by a patch: queue at its rank
    }
    return NodeId();
  }
  while (!m_heap.empty()) {
    std::pop_heap(m_heap.begin(), m_heap.end(), std::greater<Item>());
    Item it = m_heap.back();
    m_heap.pop_back();
    NodeId n(it.id);
    if (!A.alive(n) || done(n))
      continue;
    if (A.rank(n) != it.rank) { // raised by a patch: queue at its rank
      push(A, n);
      continue;
    }
    if (m_ties == Ties::Walk)
      m_lastPos = m_pos[n.v];
    return n;
  }
  return NodeId();
}

NodeId PortScheduler::nextByTerm(const Arena &A) {
  for (;;) {
    const uint32_t hr = m_heap.empty() ? ~0u : m_heap.front().rank;
    // the lowest rank with work: a batch is taken to its end before the
    // nodes of its rank queued since (they wait in the heap); a lower rank
    // queued since comes first (a batch of its own)
    auto b = m_batches.begin();
    if (b != m_batches.end() && b->first <= hr) {
      const uint32_t r = b->first;
      const NodeId n(b->second.ids[b->second.pos++]);
      if (b->second.pos == b->second.ids.size())
        m_batches.erase(b);
      if (!A.alive(n) || done(n))
        continue;
      if (A.rank(n) != r) { // raised by a patch: queue at its rank
        push(A, n);
        continue;
      }
      return n;
    }
    if (m_heap.empty())
      return NodeId();
    // the heap's lowest rank becomes a batch, in the term order
    std::vector<uint32_t> ids;
    llvm::SmallVector<NodeId, 4> raised;
    while (!m_heap.empty() && m_heap.front().rank == hr) {
      std::pop_heap(m_heap.begin(), m_heap.end(), std::greater<Item>());
      const NodeId n(m_heap.back().id);
      m_heap.pop_back();
      if (!A.alive(n) || done(n))
        continue;
      if (A.rank(n) != hr)
        raised.push_back(n);
      else
        ids.push_back(n.v);
    }
    for (NodeId n : raised)
      push(A, n);
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    std::sort(ids.begin(), ids.end(), [&](uint32_t x, uint32_t y) {
      return A.termLess(NodeId(x), NodeId(y));
    });
    if (!ids.empty())
      m_batches[hr].ids = std::move(ids);
  }
}

void PortScheduler::candidates(const Arena &A, const RuleSet &rules, NodeId n,
                               llvm::SmallVectorImpl<unsigned> &out) {
  const auto &v = rules.byOp[size_t(A.op(n))];
  out.append(v.begin(), v.end());
}

void PortScheduler::normal(const Arena &A, NodeId n) {
  (void)A;
  setDone(n, true);
}

void PortScheduler::woken(const Arena &A, NodeId u) {
  if (!A.alive(u) || !done(u))
    return;
  setDone(u, false);
  push(A, u);
}

ConeCounters coneCounters(const Arena &A) {
  ConeCounters c;
  std::vector<uint8_t> seen(A.size(), 0);
  std::vector<NodeId> stack;
  for (unsigned i = 0; i < A.numRoots(); ++i)
    stack.push_back(A.root(i));
  while (!stack.empty()) {
    NodeId n = stack.back();
    stack.pop_back();
    if (seen[n.v])
      continue;
    seen[n.v] = 1;
    ++c.nodes;
    c.edges += A.arity(n);
    const Sort s = A.sort(n);
    const uint64_t w = s.isBv() ? s.width() : 0;
    c.cost += adderCost(A, n);
    if (A.op(n) == Op::BAdd) {
      c.maxArity = std::max<uint64_t>(c.maxArity, A.arity(n));
      c.adders += w * (A.arity(n) - 1);
      if (A.fanout(n) > 1)
        ++c.sharedSums;
    } else if (A.op(n) == Op::BSub) {
      c.adders += w;
    }
    for (NodeId a : A.args(n))
      stack.push_back(a);
  }
  return c;
}

uint64_t adderShapeCost(Op op, Sort s, unsigned k, Sort) {
  if (k == 0)
    return 0;
  const uint64_t w = s.isBv() ? s.width() : 1;
  return opInfo(op).ac ? w * (k - 1) : w;
}

uint64_t adderCost(const Arena &A, NodeId n) {
  return adderShapeCost(A.op(n), A.sort(n), A.arity(n));
}

uint64_t cmpShapeCost(Op op, Sort s, unsigned k, Sort arg) {
  switch (op) {
  case Op::BUlt:
  case Op::BUle:
  case Op::BUgt:
  case Op::BUge:
  case Op::BSlt:
  case Op::BSle:
  case Op::BSgt:
  case Op::BSge:
    if (k == 2 && arg.isBv())
      return arg.width();
    break;
  case Op::Extract:
    return 0;
  default:
    break;
  }
  return adderShapeCost(op, s, k);
}

uint64_t cmpCost(const Arena &A, NodeId n) {
  const unsigned k = A.arity(n);
  return cmpShapeCost(A.op(n), A.sort(n), k, k ? A.sort(A.arg(n, 0)) : Sort());
}

ShapeCost shapeCostOf(NodeCost c) {
  return c == adderCost ? adderShapeCost
         : c == cmpCost ? cmpShapeCost
                        : nullptr;
}

Potential potentialOf(const Arena &A, NodeCost cost) {
  Potential p;
  std::vector<uint8_t> seen(A.size(), 0);
  std::vector<NodeId> stack;
  for (unsigned i = 0; i < A.numRoots(); ++i)
    stack.push_back(A.root(i));
  while (!stack.empty()) {
    NodeId n = stack.back();
    stack.pop_back();
    if (seen[n.v])
      continue;
    seen[n.v] = 1;
    PotentialDelta s;
    scalarsOf(A, n, +1, s);
    p.ranks += A.rank(n);
    p.elim += uint64_t(s.elim);
    p.ops += uint64_t(s.ops);
    p.leaves += uint64_t(s.leaves);
    p.nest += uint64_t(s.nest);
    p.cost += cost(A, n);
    if (A.op(n) == Op::BAdd || A.op(n) == Op::Not) {
      // the uses outside an open speculation
      int64_t f = A.fanout(n);
      for (auto [u, slot] : A.users(n)) {
        (void)slot;
        f -= A.tentative(u);
      }
      p.sharedRefs += uint64_t(sharedRefsOf(A, n, f));
      p.negRefs += uint64_t(negRefsOf(A, n, f));
    }
    const uint32_t r = A.rank(n);
    if (p.order.size() <= r)
      p.order.resize(r + 1, 0);
    p.order[r] += orderOf(A, n);
    // the dying view (Arena::setDying): the cone through nodes that are not
    // dying, as the shadow build counts it (a node only dying nodes hold
    // is gone)
    if (LLVM_UNLIKELY(A.dying(n)))
      continue;
    for (NodeId a : A.args(n))
      stack.push_back(a);
  }
  return p;
}

uint64_t coneCost(const Arena &A, NodeCost cost) {
  uint64_t c = 0;
  std::vector<uint8_t> seen(A.size(), 0);
  std::vector<NodeId> stack;
  for (unsigned i = 0; i < A.numRoots(); ++i)
    stack.push_back(A.root(i));
  while (!stack.empty()) {
    NodeId n = stack.back();
    stack.pop_back();
    if (seen[n.v])
      continue;
    seen[n.v] = 1;
    c += cost(A, n);
    for (NodeId a : A.args(n))
      stack.push_back(a);
  }
  return c;
}

} // namespace rw
} // namespace arena
} // namespace expr
