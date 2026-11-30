// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- ArenaMachine.cpp - rule programs: interpreter, rule file, driver ---===//
//
// docs/design/Arena.md, "P3: BV slice". include/sea/Expr/Arena/Machine.hh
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
#include <set>
#include <unordered_map>

namespace expr {
namespace arena {
namespace rw {

bool orderLess(const Arena &A, NodeId x, NodeId y) {
  const bool nx = A.op(x) == Op::Num, ny = A.op(y) == Op::Num;
  if (nx || ny)
    return !nx && ny;
  return A.termLess(x, y);
}

bool linearSwap(const Arena &A, llvm::ArrayRef<NodeId> P,
                llvm::ArrayRef<NodeId> N, const mpz_class &cp,
                const mpz_class &cn, unsigned w) {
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
    {"op", 1, false},     {"arity", 1, false},  {"arg", 2, false},
    {"argi", 3, false},   {"args", 2, false},   {"width", 2, false},
    {"hi", 2, false},     {"lo", 2, false},     {"num", 2, false},
    {"same", 2, false},   {"len", 2, false},    {"sub", 4, false},
    {"elem", 3, false},   {"pick", 2, false},   {"iconst", 1, false},
    {"iadd", 3, false},   {"isub", 3, false},   {"imul", 3, false},
    {"ishl", 3, false},   {"ishr", 3, false},   {"ineg", 2, false},
    {"imod", 3, false},   {"isext", 3, false},  {"ieq", 2, false},
    {"ine", 2, false},    {"ilt", 2, false},    {"ile", 2, false},
    {"nsame", 2, true},   {"notop", 1, true},   {"opin2", 2, true},
    {"keylt", 2, true},   {"mk", 1, false},     {"mknum", 3, false},
    {"mkbool", 1, false}, {"result", 1, false},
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
  case Code::NumCodes:
    break;
  }
  return "";
}

bool isRhs(Code c) {
  return c == Code::Mk || c == Code::MkNum || c == Code::MkBool ||
         c == Code::Result;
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
  mpz_class m = pow2(w);
  mpz_fdiv_r(r.get_mpz_t(), v.get_mpz_t(), m.get_mpz_t());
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

void RuleSet::finish() {
  for (auto &v : byOp)
    v.clear();
  for (unsigned id = 0; id < rules.size(); ++id) {
    RuleDef &r = rules[id];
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
    byOp[size_t(r.root)].push_back(id);
    if (r.builtin) {
      if (!r.code.empty())
        fatalArena("rule", r.name + ": a builtin with a program");
      if (r.labels.empty())
        r.labels.push_back(r.name);
      r.nodeRegs = 1;
      continue;
    }
    if (r.code.empty() || r.code.back().code != Code::Result)
      fatalArena("rule", r.name + ": a program must end with result");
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
    bool rhs = false;
    unsigned results = 0, maxN = 0;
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
      if (I.code == Code::Result)
        ++results;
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
      case Code::KeyLt:
        // node identity, negative and order tests: any change may matter
        r.wakeAny = true;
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
    if (results != 1)
      fatalArena("rule", r.name + ": exactly one result");
    r.nodeRegs = maxN;
  }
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
}

std::string RuleSet::json() const {
  std::string out;
  llvm::raw_string_ostream os(out);
  llvm::json::OStream j(os);
  j.object([&] {
    j.attribute("machine", 1);
    j.attributeArray("rules", [&] {
      for (unsigned id = 0; id < rules.size(); ++id) {
        const RuleDef &r = rules[id];
        j.object([&] {
          j.attribute("id", id);
          j.attribute("name", r.name);
          j.attribute("root", opInfo(r.root).name);
          j.attribute("class", r.cls);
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
          j.attribute("kind", "program");
          j.attributeArray("code", [&] {
            for (const Instr &I : r.code) {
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
                if (searchOnly(I.code))
                  j.attribute("search", true);
              });
            }
          });
        });
      }
    });
  });
  os << "\n";
  return out;
}

std::string RuleSet::hash() const {
  // FNV-1a, 64 bit, over the rule file's bytes
  uint64_t h = 0xcbf29ce484222325ULL;
  for (unsigned char c : json()) {
    h ^= c;
    h *= 0x100000001b3ULL;
  }
  std::string s;
  llvm::raw_string_ostream os(s);
  os << "fnv1a64:" << llvm::format_hex_no_prefix(h, 16);
  return s;
}

//===----------------------------------------------------------------------===//
// Machine
//===----------------------------------------------------------------------===//

Sort Machine::sortOf(NodeId n) {
  Sort s = m_A.sort(n);
  if (!s.known() && m_resolve)
    s = m_resolve(n);
  return s;
}

bool Machine::numVal(NodeId n, mpz_class &v) {
  if (m_A.op(n) != Op::Num)
    return false;
  v = modPow2(m_A.numValue(n), m_A.sort(n).width());
  return true;
}

NodeId Machine::mk(Op op, llvm::ArrayRef<NodeId> args, uint64_t param,
                   unsigned width) {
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
  return m_A.mkNumShared(modPow2(v, w), w);
}

bool Machine::match(const RuleDef &r, NodeId root, Candidate &c) {
  c.root = root;
  c.rec.cls = r.cls.c_str();
  if (r.builtin) {
    c.rec.bind.assign({root.v});
    return m_A.op(root) == r.root;
  }
  for (unsigned k = 0; k < kNodeRegs; ++k)
    m_n[k] = NodeId();
  m_n[0] = root;
  m_rule = &r;
  m_f = &c.rec;
  m_build = false;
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
  if (r.builtin)
    return r.builtin(*this, c.root, out, c.rec, label);
  for (unsigned k = 0; k < kNodeRegs; ++k)
    m_n[k] = NodeId();
  m_n[0] = c.root;
  m_rule = &r;
  m_f = &c.rec;
  m_build = true;
  m_advPos = 0;
  m_out = NodeId();
  if (!exec(0))
    fatalArena("rule", r.name + ": a candidate does not replay its match");
  out = m_out;
  return true;
}

bool Machine::exec(size_t pc) {
  const std::vector<Instr> &code = m_rule->code;
  for (; pc < code.size(); ++pc) {
    if (!m_build && pc == m_rule->rhsStart)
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
          orderLess(m_A, args[1], args[0]))
        std::swap(args[0], args[1]);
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
      m_n[x[0]] = m_A.mkBool(I.imm != 0);
      break;
    case Code::Result:
      m_out = m_n[x[0]];
      break;
    case Code::NumCodes:
      fatalArena("rule", "bad instruction");
    }
  }
  return m_out.valid();
}

//===----------------------------------------------------------------------===//
// Rewriter
//===----------------------------------------------------------------------===//

OpWake opWake(const RuleSet &rs) {
  OpWake w;
  for (const RuleDef &r : rs.rules) {
    w.w1[size_t(r.root)] |= r.wake1;
    w.w2[size_t(r.root)] |= r.wake2;
    w.any[size_t(r.root)] |= r.wakeAny;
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
      if (m_A.alive(u) && m_wake.any[size_t(m_A.op(u))]) {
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
} // namespace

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
  Potential pBefore;
  if (check)
    pBefore = potentialOf(m_A, m_cost);
  spec.commit(outs);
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
    m_A.replace(n, out, Reason(Rule(labels[i]), recs[i]));
    ++m_stats.fired;
    ++m_stats.perRule[labels[i]];
    m_A.collect(n);
    if (i + 1 == as.size()) {
      // the engine queues what the commit made (no RW_n): the new nodes in
      // creation order, then the replacements
      for (uint32_t id = before; id < m_A.size(); ++id)
        if (m_A.alive(NodeId(id)))
          m_sched.added(m_A, NodeId(id));
      for (NodeId o : outs)
        m_sched.added(m_A, o);
    }
    wakeUsers(out, users, /*all=*/false);
  }
  flushStaleEvents();
  m_stats.gainTotal += gain;
  if (check) {
    m_stats.gainChecks += as.size(); // a group: one recount, its roots
    const Potential pAfter = potentialOf(m_A, m_cost);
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
    if (m_sched.costs() && d.sign() >= 0)
      fatalArena("potential",
                 std::string(label) + ": a costed step did not lower the "
                                      "potential",
                 as.front().v);
  }
  flushFanoutEvents();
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

/// a node's part of the potential's order component
uint64_t orderOf(const Arena &A, NodeId v) {
  const Op op = A.op(v);
  uint64_t m = 0;
  auto less = [&](NodeId x, NodeId y) { return orderLess(A, x, y); };
  if (opInfo(op).ac) {
    auto as = A.args(v);
    for (size_t i = 1; i < as.size(); ++i)
      if (less(as[i], as[i - 1]))
        ++m;
  } else if (op == Op::Eq && A.arity(v) == 2) {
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
    const NodeId a = A.arg(v, 0), b = A.arg(v, 1);
    const Sort s = A.sort(a);
    const bool linear = A.op(a) == Op::BAdd || A.op(b) == Op::BAdd ||
                        A.op(a) == Op::Num || A.op(b) == Op::Num;
    llvm::SmallVector<NodeId, 8> l, r;
    mpz_class cl(0L), cr(0L);
    terms(a, l, cl);
    terms(b, r, cr);
    if (linear && s.isBv() && !l.empty() && !r.empty())
      m += linearSwap(A, l, r, cl, cr, s.width()) || cr != 0;
    else if (!linear || r.empty() != l.empty())
      m += l.empty() || (!linear && less(b, a));
  }
  return m;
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

/// the fanout components' part of a node of fanout \p k
int64_t sharedRefsOf(const Arena &A, NodeId v, int64_t k) {
  return A.op(v) == Op::BAdd && k > 1 ? k : 0;
}
int64_t negRefsOf(const Arena &A, NodeId v, int64_t k) {
  return A.op(v) == Op::Not ? k : 0;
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

CandidateView Rewriter::shadow(llvm::ArrayRef<NodeId> as,
                               llvm::ArrayRef<NodeId> outs, uint32_t before,
                               llvm::ArrayRef<NodeId> probes,
                               llvm::SmallVectorImpl<int64_t> *probeAfter) {
  CandidateView v;
  PotentialDelta &d = v.delta;
  // the new cone: the tentative nodes reachable from the replacements (the
  // ones a commit keeps)
  llvm::DenseSet<uint32_t> kept;
  llvm::SmallVector<NodeId, 16> stack;
  for (NodeId o : outs)
    if (m_A.tentative(o))
      stack.push_back(o);
  while (!stack.empty()) {
    NodeId x = stack.pop_back_val();
    if (!kept.insert(x.v).second)
      continue;
    v.newCost += m_cost(m_A, x);
    scalarsOf(m_A, x, +1, d);
    d.ranks += m_A.rank(x);
    for (NodeId a : m_A.args(x))
      if (m_A.tentative(a))
        stack.push_back(a);
  }
  // the tentative nodes' uses of every node, and the uses of the tentative
  // nodes the commit drops
  llvm::DenseMap<uint32_t, int64_t> tentIn, dropIn;
  for (uint32_t id = before; id < m_A.size(); ++id) {
    NodeId x(id);
    if (!m_A.alive(x) || !m_A.tentative(x))
      continue;
    const bool k = kept.count(id);
    for (NodeId a : m_A.args(x)) {
      ++tentIn[a.v];
      if (!k)
        ++dropIn[a.v];
    }
  }
  auto lookup = [](const llvm::DenseMap<uint32_t, int64_t> &m, NodeId x) {
    auto it = m.find(x.v);
    return it == m.end() ? int64_t(0) : it->second;
  };
  // fanout after the commit of a node that existed before: less the uses of
  // the tentative nodes it drops and of the nodes it frees
  llvm::DenseMap<uint32_t, int64_t> eff;
  auto effOf = [&](NodeId x) -> int64_t & {
    auto it = eff.find(x.v);
    if (it == eff.end())
      it = eff.insert({x.v, int64_t(m_A.fanout(x)) - lookup(dropIn, x)}).first;
    return it->second;
  };
  // trial dereference from the replaced nodes: the MFFC less what the new
  // cone (or a replacement itself) still uses
  llvm::DenseSet<uint32_t> freed, keep;
  for (NodeId o : outs)
    keep.insert(o.v);
  for (NodeId a : as)
    if (freed.insert(a.v).second)
      stack.push_back(a);
  while (!stack.empty()) {
    NodeId x = stack.pop_back_val();
    v.freedCost += m_cost(m_A, x);
    scalarsOf(m_A, x, -1, d);
    d.ranks -= m_A.rank(x);
    for (NodeId a : m_A.args(x)) {
      if (m_A.tentative(a))
        continue;
      int64_t &f = --effOf(a);
      if (f == 0 && !keep.count(a.v) && freed.insert(a.v).second)
        stack.push_back(a);
    }
  }
  // the fanout components: a root's uses move to its replacement
  llvm::DenseMap<uint32_t, int64_t> moved;
  for (size_t i = 0; i < as.size(); ++i)
    moved[outs[i].v] += effOf(as[i]);
  if (probeAfter)
    for (NodeId p : probes)
      probeAfter->push_back(freed.count(p.v) ? 0 : effOf(p) + lookup(moved, p));
  llvm::DenseSet<uint32_t> touched;
  auto touch = [&](uint32_t x) { touched.insert(x); };
  for (uint32_t x : kept) {
    touch(x);
    for (NodeId a : m_A.args(NodeId(x)))
      touch(a.v);
  }
  for (uint32_t x : freed) {
    touch(x);
    for (NodeId a : m_A.args(NodeId(x)))
      touch(a.v);
  }
  for (NodeId o : outs)
    touch(o.v);
  for (uint32_t id : touched) {
    const NodeId x(id);
    const bool tent = m_A.tentative(x);
    if (tent && !kept.count(id))
      continue;
    const int64_t fb = tent ? 0 : int64_t(m_A.fanout(x)) - lookup(tentIn, x);
    const int64_t fa =
        freed.count(id) ? 0
        : tent ? int64_t(m_A.fanout(x)) - lookup(dropIn, x) + lookup(moved, x)
               : effOf(x) + lookup(moved, x);
    d.sharedRefs += sharedRefsOf(m_A, x, fa) - sharedRefsOf(m_A, x, fb);
    d.negRefs += negRefsOf(m_A, x, fa) - negRefsOf(m_A, x, fb);
  }
  // nest of the users of a root: their argument becomes the replacement
  for (size_t i = 0; i < as.size(); ++i) {
    const Op oa = m_A.op(as[i]), oo = m_A.op(outs[i]);
    if (oa == oo)
      continue;
    for (auto [u, slot] : m_A.users(as[i])) {
      (void)slot;
      if (freed.count(u.v) || (m_A.tentative(u) && !kept.count(u.v)))
        continue;
      const Op ou = m_A.op(u);
      if (opInfo(ou).ac || ou == Op::Concat)
        d.nest += int64_t(oo == ou) - int64_t(oa == ou);
    }
  }
  v.gain = int64_t(v.freedCost) - int64_t(v.newCost);
  d.cost = -v.gain;
  // the order component, for a single root whose replacement is not ranked
  // above it: no rank changes, the users of the root (whose order may
  // change) rank above every freed and kept node, so the lowest changed
  // rank among those decides. The term order is a function of the terms: a
  // node's place in it changes only if the node's cone holds a root, and
  // such a node ranks above the root, so the kept nodes are compared by
  // their own terms and the other nodes up to the root's rank keep theirs.
  // ranks: no rank changes if no replacement ranks above its root (a
  // root's users rank above it, and replace raises only a user ranked no
  // higher than its new argument)
  for (size_t i = 0; i < as.size(); ++i)
    if (m_A.rank(outs[i]) > m_A.rank(as[i]))
      d.ranksKnown = false;
  if (as.size() == 1 && d.ranksKnown) {
    std::map<uint32_t, int64_t> byRank;
    for (uint32_t x : kept)
      byRank[m_A.rank(NodeId(x))] += int64_t(orderOf(m_A, NodeId(x)));
    for (uint32_t x : freed)
      byRank[m_A.rank(NodeId(x))] -= int64_t(orderOf(m_A, NodeId(x)));
    for (auto [r, k] : byRank) {
      (void)r;
      if (k) {
        d.order = k < 0 ? -1 : 1;
        break;
      }
    }
  }
  v.rank = m_A.rank(as.front());
  v.termKey = m_A.termKey(as.front());
  v.roots = unsigned(as.size());
  return v;
}

void Rewriter::tryRules(NodeId n) {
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
      const CandidateView v = shadow(as, outs, before);
      commitStep(spec, as, outs, c.rec, label, before, &v);
    } else {
      commitStep(spec, as, outs, c.rec, label, before, nullptr);
    }
    return;
  }
  m_sched.normal(m_A, n);
}

void Rewriter::tryRulesCosted(NodeId n, llvm::ArrayRef<unsigned> cands) {
  // each candidate is built in a speculation, costed and rejected; the
  // policy chooses by index; the winner is built again (deterministic) and
  // committed. The term order is a function of the terms, so exploration
  // order does not show in the result.
  llvm::SmallVector<Candidate, 4> cs;
  llvm::SmallVector<CandidateView, 4> views;
  llvm::SmallVector<const char *, 4> labels;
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
    const NodeId as[] = {n}, outs[] = {out};
    CandidateView v = shadow(as, outs, before);
    v.rule = ri;
    spec.reject();
    ++m_stats.costed;
    if (!v.drops())
      ++m_stats.perRuleNoDrop[label];
    cs.push_back(fresh);
    views.push_back(v);
    labels.push_back(label);
    if (m_sched.enough(m_A, m_rules, views))
      break;
  }
  const int pick = views.empty() ? -1 : m_sched.choose(m_A, m_rules, views);
  if (pick < -1 || (pick >= 0 && size_t(pick) >= views.size()))
    fatalArena("scheduler", "choose returned candidate " +
                                std::to_string(pick) + " out of range");
  for (size_t i = 0; i < views.size(); ++i)
    if (int(i) != pick) {
      ++m_stats.rejected;
      ++m_stats.perRuleRejected[labels[i]];
    }
  if (pick < 0) {
    m_sched.normal(m_A, n);
    return;
  }
  if (!views[pick].drops())
    fatalArena("scheduler",
               std::string(labels[pick]) +
                   ": choose returned a step that does not lower the "
                   "potential",
               n.v);
  Candidate &c = cs[pick];
  const RuleDef &r = m_rules.rules[c.rule];
  NodeId out;
  const char *label = nullptr;
  const uint32_t before = m_A.size();
  Arena::Speculation spec(m_A);
  if (!m_M.build(r, c, out, label) || !out.valid() || out == n)
    fatalArena("rule", r.name + ": a chosen candidate does not build again",
               n.v);
  const NodeId as[] = {n}, outs[] = {out};
  CandidateView v = shadow(as, outs, before);
  v.rule = c.rule;
  if (v.gain != views[pick].gain || !v.delta.sameScalars(views[pick].delta) ||
      v.delta.order != views[pick].delta.order)
    fatalArena("gain",
               r.name + ": a candidate's gain or potential changed between "
                        "builds",
               n.v);
  if (r.gate == Gate::CostGated && v.gain == 0)
    ++m_stats.perRuleTie[label];
  if (r.gate == Gate::NeverRaises && v.gain < 0)
    ++m_stats.perRuleNegative[label];
  commitStep(spec, as, outs, c.rec, label, before, &v);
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
    if (seen[n.v])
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
  // the costed candidates of a user, built once per phase: each one's gain
  // alone and the fanout its commit leaves to the user's shared-sum
  // arguments
  struct Probe {
    Candidate c;
    int64_t gain;
    llvm::SmallVector<std::pair<uint32_t, int64_t>, 2> after;
  };
  // node-stable: probesOf returns references across later insertions
  std::unordered_map<uint32_t, std::vector<Probe>> probes;
  auto probesOf = [&](NodeId u) -> const std::vector<Probe> & {
    auto it = probes.find(u.v);
    if (it != probes.end())
      return it->second;
    std::vector<Probe> ps;
    llvm::SmallVector<NodeId, 4> sargs; // u's shared arguments
    for (NodeId a : m_A.args(u))
      if (shared(a) && std::find(sargs.begin(), sargs.end(), a) == sargs.end())
        sargs.push_back(a);
    llvm::SmallVector<unsigned, 16> cands;
    m_sched.candidates(m_A, m_rules, u, cands);
    unsigned costed = 0;
    for (unsigned ri : cands) {
      if (ri >= m_rules.rules.size())
        fatalArena("scheduler", "candidate rule " + std::to_string(ri) +
                                    " is not in the rule set");
      const RuleDef &r = m_rules.rules[ri];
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
      NodeId o;
      const char *label = nullptr;
      const uint32_t before = m_A.size();
      Arena::Speculation spec(m_A);
      if (!m_M.build(r, c, o, label) || !o.valid() || o == u) {
        ++m_stats.idle;
        spec.reject();
        continue;
      }
      const NodeId as[] = {u}, os[] = {o};
      llvm::SmallVector<int64_t, 4> after;
      const CandidateView v = shadow(as, os, before, sargs, &after);
      spec.reject();
      ++m_stats.costed;
      ++costed;
      Probe p{fresh, v.gain, {}};
      for (size_t k = 0; k < sargs.size(); ++k)
        p.after.push_back({sargs[k].v, after[k]});
      ps.push_back(std::move(p));
    }
    return probes.emplace(u.v, std::move(ps)).first->second;
  };
  // the users of s, deduplicated
  auto usersOf = [&](NodeId s, llvm::SmallVectorImpl<NodeId> &us) {
    for (auto [u, slot] : m_A.users(s)) {
      (void)slot;
      if (std::find(us.begin(), us.end(), u) == us.end())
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
    for (size_t i = first; i < gs.size(); ++i)
      gs[i].rule = ri;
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
    CandidateView v = shadow(g.roots, outs, before);
    v.rule = g.rule;
    spec.reject();
    ++m_stats.costed;
    if (!v.drops())
      ++m_stats.perRuleNoDrop[m_rules.rules[g.rule].name];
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
      ++m_stats.perRuleRejected[m_rules.rules[views[k].rule].name];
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
      ++m_stats.perRuleRejected[r.name];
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
    CandidateView v = shadow(g.roots, outs, before);
    v.rule = g.rule;
    if (!m_sched.admit(m_A, m_rules, v)) {
      ++m_stats.rejected;
      ++m_stats.perRuleRejected[r.name];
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
      ++m_stats.perRuleTie[r.name];
    commitStep(spec, g.roots, outs, recs, labels, before, &v);
    ++m_stats.groupsFired;
    ++m_stats.perGroup[r.name];
    ++fired;
  }
  return fired;
}

void Rewriter::run() {
  std::vector<NodeId> surv;
  m_A.setFanoutWatch(1, &m_fanoutEvents);
  m_A.setStaleWatch(&m_staleEvents);
  m_stats.merged += m_A.hashcons(&surv); // a check on hash-consed input
  m_fanoutEvents.clear();
  m_staleEvents.clear();
  m_sched.start(m_A);
  for (;;) {
    for (NodeId n = m_sched.next(m_A); n.valid(); n = m_sched.next(m_A)) {
      if (!m_A.alive(n))
        fatalArena("scheduler",
                   "next() returned dead node " + std::to_string(n.v));
      tryRules(n);
    }
    if (m_sched.wantsGroups() && groupPhase() > 0)
      continue; // normalize what the groups made, then look again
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
    if (k == 0)
      break;
    for (NodeId s : surv) {
      llvm::SmallVector<NodeId, 8> users;
      for (auto [u, slot] : m_A.users(s)) {
        (void)slot;
        users.push_back(u);
      }
      wakeUsers(s, users, /*all=*/true);
    }
    flushStaleEvents();
    flushFanoutEvents();
  }
  m_A.setFanoutWatch(1, nullptr);
  m_A.setStaleWatch(nullptr);
  m_stats.overBudget += m_M.takeOverBudget();
}

//===----------------------------------------------------------------------===//
// PortScheduler
//===----------------------------------------------------------------------===//

void PortScheduler::push(const Arena &A, NodeId n) {
  if (!A.alive(n) || done(n))
    return;
  m_heap.push_back({A.rank(n), n.v});
  std::push_heap(m_heap.begin(), m_heap.end(), std::greater<Item>());
}

void PortScheduler::start(const Arena &A) {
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
    push(A, n);
    for (NodeId a : A.args(n))
      stack.push_back(a);
  }
}

NodeId PortScheduler::next(const Arena &A) {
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
    return n;
  }
  return NodeId();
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

uint64_t adderCost(const Arena &A, NodeId n) {
  const uint32_t k = A.arity(n);
  if (k == 0)
    return 0;
  const Sort s = A.sort(n);
  const uint64_t w = s.isBv() ? s.width() : 1;
  return opInfo(A.op(n)).ac ? w * (k - 1) : w;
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
