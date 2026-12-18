// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- ArenaTermsIO.cpp - the term format to and from Expr ----------------===//
//
// docs/design/ArenaFormat.md ("Converters"); include/sea/Expr/Arena/
// TermsIO.hh has the contract.
//
//===----------------------------------------------------------------------===//

#include "sea/Expr/Arena/ArrayTerms.hh"
#include "sea/Expr/Arena/ExprBridge.hh"
#include "sea/Expr/Arena/TermFormat.hh"
#include "sea/Expr/Arena/TermsIO.hh"
#include "sea/Expr/ExprOpArray.hh"
#include "sea/Expr/TypeChecker.hh"
// boost hash templates are only forward-declared by Expr.hh: defined here,
// so a tool that links the term writer (the arena solver) needs no include
#include <boost/functional/hash.hpp>

#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringMap.h"

#include <cctype>
#include <map>
#include <sstream>
#include <unordered_map>

namespace expr {
namespace arena {

//===----------------------------------------------------------------------===//
// Expr -> term file
//===----------------------------------------------------------------------===//

bool writeExprTerms(llvm::raw_ostream &os, ExprFactory &efac,
                    llvm::ArrayRef<Expr> roots, bool pureBv, TermsError &err,
                    TermsWritten *written, bool arrays) {
  Arena A;
  ExprBridge B(A, efac);
  std::vector<NodeId> rs;
  for (const Expr &r : roots)
    rs.push_back(A.root(B.importRoot(r)));
  auto sortOf = [&](NodeId n) { return B.peekSort(n); };
  // the cone of the roots: every node a line would be written for
  std::vector<uint8_t> seen(A.size(), 0);
  std::vector<NodeId> stack(rs.begin(), rs.end()), cone;
  while (!stack.empty()) {
    NodeId n = stack.back();
    stack.pop_back();
    if (seen[n.v])
      continue;
    seen[n.v] = 1;
    cone.push_back(n);
    for (NodeId a : A.args(n))
      if (!seen[a.v])
        stack.push_back(a);
  }
  // the arrays layer, used when the cone has a node of it
  std::unique_ptr<ArrayTermLayer> arr;
  bool layered = false;
  if (arrays) {
    arr = std::make_unique<ArrayTermLayer>(A, B, /*ptrAsBv=*/false);
    for (NodeId n : cone)
      layered |= arr->isLayerOp(n) || !arr->arraySort(n).empty();
  }
  // the layer ptr-erasure, listed when the cone has a pointer operator, by
  // the kind of the Expr node it was imported from. A guard: no caller of
  // today reaches it (pureBv callers refuse such a cone, a term file read
  // back has apps only, without an origin), so a pointer operator is never
  // written without its layer.
  bool ptrOps = false;
  for (NodeId n : cone)
    if (Expr o = B.origin(n))
      if (o->op().getFamilyId() == OpFamilyId::PtrOp) {
        ptrOps = true;
        break;
      }
  if (pureBv) {
    // what is outside the Boolean / bit-vector layer, by kind, counted
    std::map<std::string, uint64_t> foreign;
    TypeChecker tc;
    for (NodeId n : cone) {
      const Op op = A.op(n);
      if (layered && (arr->isLayerOp(n) || !arr->arraySort(n).empty()))
        continue;
      const Sort s = sortOf(n);
      std::string what;
      if (op == Op::Opaque) {
        what = B.opaqueName(A.param(n));
        what += A.args(n).empty() ? " (a foreign constant)" : " (app)";
      } else if (!s.known() || !(s.isBool() || s.isBv())) {
        std::ostringstream ts;
        if (Expr o = B.origin(n)) {
          Expr ty = tc.typeOf(o);
          // a sort operand (a const-array's index sort): its user is listed
          if (isOp<op::TYPE_TY>(ty))
            continue;
          ts << *ty;
        }
        // the printed sort on one line
        std::string sortText;
        for (char c : ts.str())
          if (!std::isspace((unsigned char)c))
            sortText += c;
          else if (!sortText.empty() && sortText.back() != ' ')
            sortText += ' ';
        while (!sortText.empty() && sortText.back() == ' ')
          sortText.pop_back();
        if (op == Op::Atom) {
          std::string name;
          llvm::raw_string_ostream ns(name);
          B.atomText(A.param(n), ns);
          what = "atom " + ns.str() + " of sort " + sortText;
        } else {
          what = std::string(opInfo(op).name) + " of sort " + sortText;
        }
      }
      if (!what.empty())
        ++foreign[what];
    }
    if (!foreign.empty()) {
      std::string list;
      for (const auto &[w, k] : foreign)
        list += (list.empty() ? "" : "; ") + w + " x" + std::to_string(k);
      err = {"terms.not-bv",
             "the query is not pure bit-vector / Boolean: " + list};
      return false;
    }
  }
  std::string text, why;
  llvm::raw_string_ostream ts(text);
  TermLayer layer = makeTermLayer(layered ? arr.get() : nullptr, ptrOps);
  if (!writeTerms(ts, A, rs, B, sortOf, why,
                  layered || ptrOps ? &layer : nullptr)) {
    err = {"terms.sort", why};
    return false;
  }
  ts.flush();
  os << text;
  if (written) {
    written->nodes = cone.size();
    written->roots = rs.size();
  }
  return true;
}

//===----------------------------------------------------------------------===//
// term file -> Expr
//===----------------------------------------------------------------------===//

namespace {

bool isNatWord(llvm::StringRef s) {
  if (s.empty() || (s.size() > 1 && s[0] == '0'))
    return false;
  return llvm::all_of(s, [](char c) { return c >= '0' && c <= '9'; });
}

/// array<bvI,bvE>: I and E; false if \p w is not an array sort word.
bool parseArraySort(llvm::StringRef w, unsigned &iw, unsigned &ew) {
  if (!w.consume_front("array<bv") || !w.consume_back(">"))
    return false;
  auto [i, e] = w.split(",bv");
  uint64_t a, b;
  if (!isNatWord(i) || !isNatWord(e) || i.getAsInteger(10, a) ||
      e.getAsInteger(10, b) || !a || !b || a >= Sort::kOther ||
      b >= Sort::kOther)
    return false;
  iw = unsigned(a);
  ew = unsigned(b);
  return true;
}

struct Token {
  bool quoted = false;
  std::string text; ///< a word, or the decoded name
};

bool printable(unsigned char c) { return c >= 0x20 && c <= 0x7e; }
bool blank(char c) { return c == ' ' || c == '\t'; }
bool lowerHex(char c) {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
}

/// The tokens of \p line (utils/arena-check.py's _tokens); false with \p why.
bool tokenize(llvm::StringRef line, std::vector<Token> &out, std::string &why) {
  out.clear();
  size_t i = 0;
  const size_t n = line.size();
  while (i < n) {
    const char c = line[i];
    if (blank(c)) {
      ++i;
      continue;
    }
    const size_t start = i;
    Token t;
    if (c == '"') {
      t.quoted = true;
      ++i;
      bool closed = false;
      while (i < n) {
        char d = line[i];
        if (d == '"') {
          closed = true;
          ++i;
          break;
        }
        if (d == '\\') {
          if (i + 1 < n && (line[i + 1] == '"' || line[i + 1] == '\\')) {
            t.text += line[i + 1];
            i += 2;
            continue;
          }
          if (i + 3 < n && line[i + 1] == 'x' && lowerHex(line[i + 2]) &&
              lowerHex(line[i + 3])) {
            unsigned v = 0;
            llvm::StringRef(line.data() + i + 2, 2).getAsInteger(16, v);
            t.text += char(v);
            i += 4;
            continue;
          }
          why = "bad escape at column " + std::to_string(i + 1);
          return false;
        }
        if (!printable((unsigned char)d)) {
          why = "bad character at column " + std::to_string(i + 1);
          return false;
        }
        t.text += d;
        ++i;
      }
      if (!closed) {
        why = "unterminated name at column " + std::to_string(start + 1);
        return false;
      }
    } else if (printable((unsigned char)c)) {
      while (i < n && printable((unsigned char)line[i]) && line[i] != ' ' &&
             line[i] != '"')
        ++i;
      t.text = line.substr(start, i - start).str();
      if (t.text[0] == ';')
        return true; // a comment to the end of the line
    } else {
      why = "bad character at column " + std::to_string(i + 1);
      return false;
    }
    if (i < n && !blank(line[i])) {
      why = "no blank after the token at column " + std::to_string(start + 1);
      return false;
    }
    out.push_back(std::move(t));
  }
  return true;
}

bool isNat(llvm::StringRef s) {
  if (s.empty() || (s.size() > 1 && s[0] == '0'))
    return false;
  return llvm::all_of(s, [](char c) { return c >= '0' && c <= '9'; });
}

/// The format's sort word; false if it is none (\p s unchanged).
bool parseSort(llvm::StringRef w, Sort &s) {
  if (w == "bool") {
    s = Sort::boolean();
    return true;
  }
  if (w == "other") {
    s = Sort::other();
    return true;
  }
  if (!w.consume_front("bv") || !isNat(w) || w == "0")
    return false;
  uint64_t v;
  if (w.getAsInteger(10, v) || v >= Sort::kOther)
    return false;
  s = Sort::bv(uint32_t(v));
  return true;
}

/// The operator of a node line's word (not atom / app / opaque).
const std::unordered_map<std::string, Op> &opsByName() {
  static const std::unordered_map<std::string, Op> m = [] {
    std::unordered_map<std::string, Op> r;
    for (unsigned i = 0; i < unsigned(Op::NumOps); ++i) {
      Op op = Op(i);
      if (op != Op::Atom && op != Op::Opaque)
        r.emplace(opInfo(op).name, op);
    }
    return r;
  }();
  return m;
}

template <typename T>
Expr nary(ExprFactory &f, llvm::ArrayRef<Expr> k) {
  return f.mkNary(T(), k.begin(), k.end());
}

/// The Expr of op(args), as ExprBridge::rebuild builds it, except for the
/// shapes the format admits and the solver marshallers do not: an n-ary
/// operator of one argument is that argument, and xor of more than two
/// arguments is the left fold of binary xor (parity; Expr's XOR is binary
/// in ExprToZ). bvxor and the other bit-vector operators stay n-ary: the
/// marshallers chain them.
Expr build(ExprFactory &f, Op op, Sort s, uint64_t hi, uint64_t lo,
           llvm::ArrayRef<Expr> k) {
  switch (op) {
  case Op::And:
  case Op::Or:
  case Op::Xor:
  case Op::BAdd:
  case Op::BMul:
  case Op::BAnd:
  case Op::BOr:
  case Op::BXor:
  case Op::Concat:
    if (k.size() == 1)
      return k[0];
    break;
  default:
    break;
  }
  if (op == Op::Xor && k.size() > 2) {
    Expr acc = k[0];
    for (const Expr &x : k.drop_front())
      acc = f.mkBin(op::XOR(), acc, x);
    return acc;
  }
  switch (op) {
  case Op::True:
    return f.mkTerm(op::TRUE());
  case Op::False:
    return f.mkTerm(op::FALSE());
  case Op::Not:
    return nary<op::NEG>(f, k);
  case Op::And:
    return nary<op::AND>(f, k);
  case Op::Or:
    return nary<op::OR>(f, k);
  case Op::Xor:
    return nary<op::XOR>(f, k);
  case Op::Implies:
    return nary<op::IMPL>(f, k);
  case Op::Iff:
    return nary<op::IFF>(f, k);
  case Op::Ite:
    return nary<op::ITE>(f, k);
  case Op::Eq:
    return nary<op::EQ>(f, k);
  case Op::Neq:
    return nary<op::NEQ>(f, k);
  case Op::BNot:
    return nary<op::BNOT>(f, k);
  case Op::BNeg:
    return nary<op::BNEG>(f, k);
  case Op::BAdd:
    return nary<op::BADD>(f, k);
  case Op::BSub:
    return nary<op::BSUB>(f, k);
  case Op::BMul:
    return nary<op::BMUL>(f, k);
  case Op::BAnd:
    return nary<op::BAND>(f, k);
  case Op::BOr:
    return nary<op::BOR>(f, k);
  case Op::BXor:
    return nary<op::BXOR>(f, k);
  case Op::BUDiv:
    return nary<op::BUDIV>(f, k);
  case Op::BSDiv:
    return nary<op::BSDIV>(f, k);
  case Op::BURem:
    return nary<op::BUREM>(f, k);
  case Op::BSRem:
    return nary<op::BSREM>(f, k);
  case Op::BSMod:
    return nary<op::BSMOD>(f, k);
  case Op::BShl:
    return nary<op::BSHL>(f, k);
  case Op::BLshr:
    return nary<op::BLSHR>(f, k);
  case Op::BAshr:
    return nary<op::BASHR>(f, k);
  case Op::Concat:
    return nary<op::BCONCAT>(f, k);
  case Op::Extract:
    return op::bv::extract(unsigned(hi), unsigned(lo), k[0]);
  case Op::ZExt:
    return op::bv::zext(k[0], s.width());
  case Op::SExt:
    return op::bv::sext(k[0], s.width());
  case Op::BUlt:
    return nary<op::BULT>(f, k);
  case Op::BUle:
    return nary<op::BULE>(f, k);
  case Op::BUgt:
    return nary<op::BUGT>(f, k);
  case Op::BUge:
    return nary<op::BUGE>(f, k);
  case Op::BSlt:
    return nary<op::BSLT>(f, k);
  case Op::BSle:
    return nary<op::BSLE>(f, k);
  case Op::BSgt:
    return nary<op::BSGT>(f, k);
  case Op::BSge:
    return nary<op::BSGE>(f, k);
  default:
    return Expr();
  }
}

/// The sort rules of the format's tables for op of sort \p s over \p as;
/// empty if they hold, else why not.
std::string checkSorts(Op op, Sort s, llvm::ArrayRef<Sort> as, uint64_t hi,
                       uint64_t lo) {
  auto allBool = [&] {
    return llvm::all_of(as, [](Sort a) { return a.isBool(); });
  };
  switch (op) {
  case Op::True:
  case Op::False:
    return s.isBool() ? "" : "the constant is bool";
  case Op::Not:
  case Op::And:
  case Op::Or:
  case Op::Xor:
  case Op::Implies:
  case Op::Iff:
    return s.isBool() && allBool() ? "" : "arguments and result must be bool";
  case Op::Ite:
    if (!as[0].isBool())
      return "the condition must be bool";
    return as[1] == s && as[2] == s ? "" : "a branch differs from the sort";
  case Op::Eq:
  case Op::Neq:
    if (!s.isBool())
      return "the result must be bool";
    return as[0] == as[1] ? "" : "arguments of different sorts";
  case Op::BUlt:
  case Op::BUle:
  case Op::BUgt:
  case Op::BUge:
  case Op::BSlt:
  case Op::BSle:
  case Op::BSgt:
  case Op::BSge:
    if (!s.isBool())
      return "the result must be bool";
    return as[0].isBv() && as[0] == as[1]
               ? ""
               : "arguments must be bit-vectors of one width";
  case Op::Concat: {
    uint64_t w = 0;
    for (Sort a : as) {
      if (!a.isBv())
        return "arguments must be bit-vectors";
      w += a.width();
    }
    return s.isBv() && s.width() == w ? ""
                                      : "the sort is not the sum of the widths";
  }
  case Op::Extract:
    if (!as[0].isBv())
      return "the argument must be a bit-vector";
    if (lo > hi || hi >= as[0].width())
      return "needs lo <= hi < the argument's width";
    return s.isBv() && s.width() == hi - lo + 1 ? ""
                                                : "the sort is not bv<hi-lo+1>";
  case Op::ZExt:
  case Op::SExt:
    return as[0].isBv() && s.isBv() && s.width() >= as[0].width()
               ? ""
               : "needs bit-vectors, the sort at least the argument's width";
  default: // the operators of one width
    if (!s.isBv())
      return "the result must be a bit-vector";
    for (Sort a : as)
      if (a != s)
        return "arguments and result must be bit-vectors of one width";
    return "";
  }
}

} // namespace

bool looksLikeTerms(llvm::StringRef text) {
  while (!text.empty()) {
    auto [line, rest] = text.split('\n');
    text = rest;
    line = line.ltrim(" \t");
    if (line.empty() || line.starts_with(";"))
      continue;
    return line == "sea-terms" || line.starts_with("sea-terms ") ||
           line.starts_with("sea-terms\t");
  }
  return false;
}

bool readTerms(llvm::StringRef text, llvm::StringRef src, ExprFactory &efac,
               std::vector<Expr> &roots, TermsError &err) {
  roots.clear();
  unsigned lineno = 0;
  auto fail = [&](const std::string &kind, const std::string &msg) {
    err = {kind, (src + ":" + llvm::Twine(lineno) + ": " + msg).str()};
    return false;
  };
  for (unsigned char c : text)
    if (c >= 0x80)
      return err = {"terms.format", (src + ": not ASCII").str()}, false;
  struct Node {
    Expr e;
    Sort s;
    std::string arr; ///< the sort word of an array (s is then other)
  };
  std::unordered_map<uint64_t, Node> nodes;
  // the sort of each atom name: Expr names a constant by its name, so one
  // name of two sorts would be two constants that print alike (refused)
  std::unordered_map<std::string, Sort> atomSorts;
  std::unordered_map<std::string, std::string> arrayAtoms; // name -> sort
  bool header = false, arrays = false;
  std::vector<Token> t;
  std::string why;
  auto nat = [&](const Token &tok, uint64_t &v) {
    return !tok.quoted && isNat(tok.text) &&
           !llvm::StringRef(tok.text).getAsInteger(10, v);
  };
  llvm::StringRef rest = text;
  while (!rest.empty()) {
    auto [line, next] = rest.split('\n');
    rest = next;
    ++lineno;
    if (!tokenize(line, t, why))
      return fail("terms.format", why);
    if (t.empty())
      continue;
    if (!header) {
      if (t.size() < 2 || t[0].quoted || t[1].quoted ||
          t[0].text != "sea-terms")
        return fail("terms.format", "no header 'sea-terms <version>'");
      const std::string v1 = std::to_string(kTermFormatVersion),
                        v2 = std::to_string(kTermFormatVersionLayers);
      if (t[1].text == v1) {
        if (t.size() != 2)
          return fail("terms.format",
                      "a version " + v1 +
                          " header has no layers (they need version " + v2 +
                          ")");
      } else if (t[1].text == v2) {
        // the layers: bv (required), ptr-erasure (its operators are apps
        // here) and arrays
        bool bv = false, ptrEr = false;
        for (size_t i = 2; i < t.size(); ++i) {
          bool &seen = t[i].text == "bv"       ? bv
                       : t[i].text == "arrays" ? arrays
                                               : ptrEr;
          if (t[i].quoted || (t[i].text != "bv" && t[i].text != "arrays" &&
                              t[i].text != "ptr-erasure"))
            return fail("terms.layer", "'" + t[i].text +
                                           "' is not a layer this reader "
                                           "supports (bv, ptr-erasure, "
                                           "arrays)");
          if (seen)
            return fail("terms.layer", "layer '" + t[i].text + "' twice");
          seen = true;
        }
        if (!bv)
          return fail("terms.layer",
                      "a version " + v2 + " header lists the layer bv");
      } else {
        return fail("terms.format", "version '" + t[1].text +
                                        "': this reader reads " + v1 + " and " +
                                        v2);
      }
      header = true;
      continue;
    }
    if (!t[0].quoted && t[0].text == "assert") {
      uint64_t r;
      if (t.size() != 2)
        return fail("terms.format", "assert takes one id");
      if (!nat(t[1], r))
        return fail("terms.format",
                    "'" + t[1].text + "' is not a natural number");
      auto it = nodes.find(r);
      if (it == nodes.end() || !it->second.s.isBool())
        return fail("terms.format", "assert " + std::to_string(r) +
                                        ": not a defined node of sort bool");
      roots.push_back(it->second.e);
      continue;
    }
    if (t.size() < 3 || t[1].quoted || t[2].quoted)
      return fail("terms.format",
                  "a node line is: id op sort parameters arguments");
    uint64_t id;
    if (!nat(t[0], id))
      return fail("terms.format",
                  "'" + t[0].text + "' is not a natural number");
    if (nodes.count(id))
      return fail("terms.format",
                  "id " + std::to_string(id) + " is defined twice");
    const std::string &opw = t[1].text;
    Sort s;
    unsigned aiw = 0, aew = 0;
    const bool arrSort = arrays && parseArraySort(t[2].text, aiw, aew);
    if (arrSort)
      s = Sort::other();
    else if (!parseSort(t[2].text, s))
      return fail("terms.format", "'" + t[2].text + "' is not a sort");
    size_t pos = 3;
    if (arrSort && opw == "app")
      return fail("terms.not-bv",
                  "app of sort " + t[2].text +
                      ": a foreign operator on arrays (this reader converts "
                      "the arrays layer's select, store and const-array "
                      "only)");
    if (arrays && (arrSort || opw == "select" || opw == "store" ||
                   opw == "const-array" || opw == "ite" || opw == "=")) {
      // the arrays layer, and ite / = whose arguments may be arrays
      llvm::SmallVector<const Node *, 3> as;
      for (size_t i = pos; i < t.size() && opw != "atom"; ++i) {
        uint64_t a;
        if (!nat(t[i], a))
          return fail("terms.format",
                      "'" + t[i].text + "' is not a natural number");
        auto ai = nodes.find(a);
        if (ai == nodes.end())
          return fail("terms.format", "argument " + std::to_string(a) +
                                          " is not defined by an earlier line");
        as.push_back(&ai->second);
      }
      auto bvw = [](const Node *n, unsigned w) {
        return n->arr.empty() && n->s.isBv() && n->s.width() == w;
      };
      auto arrOf = [&](const Node *n, unsigned &i, unsigned &e) {
        return parseArraySort(n->arr, i, e);
      };
      Expr e;
      unsigned i0 = 0, e0 = 0;
      if (opw == "atom" && arrSort) {
        if (t.size() != 4 || !t[3].quoted)
          return fail("terms.format",
                      "atom needs a quoted name and no argument");
        auto [it, fresh] = arrayAtoms.emplace(t[3].text, t[2].text);
        if ((!fresh && it->second != t[2].text) || atomSorts.count(t[3].text))
          return fail("terms.format", "atom '" + t[3].text +
                                          "' with two sorts (this reader "
                                          "needs one sort per name)");
        e = bind::mkConst(mkTerm<std::string>(t[3].text, efac),
                          sort::arrayTy(op::bv::bvsort(aiw, efac),
                                        op::bv::bvsort(aew, efac)));
      } else if (opw == "select") {
        if (as.size() != 2 || !arrOf(as[0], i0, e0) || !bvw(as[1], i0) ||
            arrSort || !s.isBv() || s.width() != e0)
          return fail("terms.format",
                      "select of sort " + t[2].text +
                          ": needs an array, an index of its index sort, "
                          "and its element sort");
        e = op::array::select(as[0]->e, as[1]->e);
      } else if (opw == "store") {
        if (as.size() != 3 || !arrSort || as[0]->arr != t[2].text ||
            !bvw(as[1], aiw) || !bvw(as[2], aew))
          return fail("terms.format",
                      "store of sort " + t[2].text +
                          ": needs an array of the sort, an index and a "
                          "value of its index and element sorts");
        e = op::array::store(as[0]->e, as[1]->e, as[2]->e);
      } else if (opw == "const-array") {
        if (as.size() != 1 || !arrSort || !bvw(as[0], aew))
          return fail("terms.format",
                      "const-array of sort " + t[2].text +
                          ": needs an array sort and a value of its "
                          "element sort");
        e = op::array::constArray(op::bv::bvsort(aiw, efac), as[0]->e);
      } else if (opw == "ite" &&
                 (arrSort || (as.size() == 3 && !as[1]->arr.empty()))) {
        if (as.size() != 3 || !as[0]->arr.empty() || !as[0]->s.isBool() ||
            as[1]->arr != t[2].text || as[2]->arr != t[2].text)
          return fail("terms.format", "ite of sort " + t[2].text +
                                          ": needs a bool and two arms of "
                                          "the sort");
        e = mk<ITE>(as[0]->e, as[1]->e, as[2]->e);
      } else if (opw == "=" && as.size() == 2 && !as[0]->arr.empty()) {
        if (!s.isBool() || as[1]->arr != as[0]->arr)
          return fail("terms.format",
                      "= of arrays: needs two arrays of one sort, sort bool");
        e = mk<EQ>(as[0]->e, as[1]->e);
      } else if (arrSort) {
        return fail("terms.format", opw + " of sort " + t[2].text +
                                        ": not an operator of the arrays "
                                        "layer");
      }
      if (e) {
        nodes.emplace(id, Node{e, s, arrSort ? t[2].text : std::string()});
        continue;
      }
    }
    if (opw == "app")
      return fail("terms.not-bv",
                  "app is outside the bit-vector layer (this reader converts "
                  "Boolean and bit-vector terms only)");
    if (s == Sort::other())
      return fail("terms.not-bv",
                  "the sort other is outside the bit-vector layer (this "
                  "reader converts Boolean and bit-vector terms only)");
    if (opw == "atom") {
      if (t.size() != 4 || !t[3].quoted)
        return fail("terms.format", "atom needs a quoted name and no argument");
      auto [as, fresh] = atomSorts.emplace(t[3].text, s);
      if ((!fresh && as->second != s) || arrayAtoms.count(t[3].text))
        return fail("terms.format", "atom '" + t[3].text +
                                        "' with two sorts (this reader "
                                        "needs one sort per name)");
      Expr name = mkTerm<std::string>(t[3].text, efac);
      Expr e =
          s.isBool() ? bind::boolConst(name) : op::bv::bvConst(name, s.width());
      nodes.emplace(id, Node{e, s, {}});
      continue;
    }
    auto it = opsByName().find(opw);
    if (it == opsByName().end())
      return fail("terms.format", "unknown operator '" + opw + "'");
    const Op op = it->second;
    uint64_t hi = 0, lo = 0;
    if (op == Op::Num) {
      if (t.size() != 4)
        return fail("terms.format", "num needs a value and no argument");
      if (t[3].quoted || !isNat(t[3].text))
        return fail("terms.format",
                    "'" + t[3].text + "' is not a natural number");
      if (!s.isBv())
        return fail("terms.format", "num of sort " + t[2].text);
      mpz_class v(t[3].text, 10), m;
      mpz_ui_pow_ui(m.get_mpz_t(), 2, s.width());
      if (v >= m)
        return fail("terms.format", t[3].text + " does not fit " + t[2].text);
      nodes.emplace(id, Node{op::bv::bvnum(v, s.width(), efac), s, {}});
      continue;
    }
    if (op == Op::Extract) {
      if (t.size() < 5)
        return fail("terms.format", "extract needs hi and lo");
      if (!nat(t[3], hi) || !nat(t[4], lo))
        return fail("terms.format", "extract: hi and lo are natural numbers");
      pos = 5;
    }
    llvm::SmallVector<Expr, 4> kids;
    llvm::SmallVector<Sort, 4> sorts;
    for (size_t i = pos; i < t.size(); ++i) {
      uint64_t a;
      if (!nat(t[i], a))
        return fail("terms.format",
                    "'" + t[i].text + "' is not a natural number");
      auto ai = nodes.find(a);
      if (ai == nodes.end())
        return fail("terms.format", "argument " + std::to_string(a) +
                                        " is not defined by an earlier line");
      if (!ai->second.arr.empty())
        return fail("terms.format",
                    opw + ": argument " + std::to_string(a) + " is an array");
      kids.push_back(ai->second.e);
      sorts.push_back(ai->second.s);
    }
    const OpInfo &info = opInfo(op);
    if (kids.size() < info.minArity ||
        (info.maxArity != OpInfo::kVariadic && kids.size() > info.maxArity))
      return fail("terms.format",
                  opw + " with " + std::to_string(kids.size()) + " arguments");
    std::string bad = checkSorts(op, s, sorts, hi, lo);
    if (!bad.empty())
      return fail("terms.format", opw + " of sort " + t[2].text + ": " + bad);
    nodes.emplace(id, Node{build(efac, op, s, hi, lo, kids), s, {}});
  }
  if (!header)
    return err = {"terms.format", (src + ": empty file").str()}, false;
  return true;
}

} // namespace arena
} // namespace expr
