// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- PtrEraseTest.cpp - pointer terms and their boundary erasure --------===//
//
// Plain-main driver, run by test/Expr/ptr-defs-check.test. Usage:
//
//   sea-ptr-erase-test [--split] <cases> <prefix>
//
// <cases> has one pointer term per line (`#` starts a comment), an
// s-expression over the Expr pointer operators (include/sea/Expr/
// ExprOpPtr.hh), its arguments in Expr order:
//   (<op> <arg>...)   op: ptr-index, ptr-index-nusw, ptr-index-nuw, offset,
//                     ptr-diff, ptr-eq, overlap, addr, ptr-to-int,
//                     ptr-from-int, ptr-to-bits, ptr-from-bits
//   p:<w>:<name>      a pointer constant of ptr(w)
//   x:<w>:<name>      a bit-vector constant of bv(w)
//   n:<w>:<value>     a bit-vector numeral (decimal)
//   <integer>         an integer argument (stride, constant, K, overlap
//                     width), a decimal with an optional sign
// For case i the driver makes the root R_i (the term if it is Boolean,
// else t = r<i>, r<i> a constant of t's sort) and two erasures of it:
//   F_i  SeaMRewriter::expandPtrIndex (Rules::eraser(), a PtrIndexExpander
//        whose arithmetic is Rules::flat): the boundary of a `sea-vc
//        --rewrite-log` run, the only writer of the layer ptr-erasure.
//        --rewrite-log needs --simplify (sea-vc.cpp), so SeaOpSem makes a
//        SeaMRewriter with plainSimplifyOptions (lib/VC/OpSem.cpp), and
//        SeaOpSem::solverTerm is SeaMRewriter::solverTerm, which ends in
//        expandPtrIndex (no store-map, width or memory-operation term here).
//        The driver's base registry is empty: sea-vc's lists the objects,
//        which flat orders first in a sum (the order, not the value).
//   E_i  PtrIndexExpander::expand with its own arithmetic (arith()): the
//        boundary of SeaOpSem without a rewriter (no --simplify).
// It writes the roots R_1, F_1, E_1, R_2, ... with the rewrite log's writer
// (RewriteLog: pointer sorts as bv(w), the integer arguments as atoms of
// sort other) to <prefix>.in.terms (and the same roots to
// <prefix>.out.terms, an empty <prefix>.log). --split: one file set per
// case, <prefix>.<i>. A term the type checker refuses or an erasure that
// leaves a pointer operator is an error (exit status 1).
//
//===----------------------------------------------------------------------===//

#include "sea/Expr/Arena/RewriteLog.hh"
#include "sea/Expr/BaseRegistry.hh"
#include "sea/Expr/Expr.hh"
#include "sea/Expr/ExprOpPtr.hh"
#include "sea/Expr/SeaMRules.hh"
#include "sea/Expr/TypeChecker.hh"
#include <boost/functional/hash.hpp>

#include "llvm/ADT/StringRef.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/raw_ostream.h"

#include <cctype>
#include <string>
#include <vector>

using namespace expr;
using namespace expr::op;

namespace {

struct Parser {
  ExprFactory &ef;
  std::vector<std::string> toks;
  size_t pos = 0;
  std::string err;

  Parser(ExprFactory &ef, llvm::StringRef line) : ef(ef) {
    std::string cur;
    auto flush = [&] {
      if (!cur.empty())
        toks.push_back(cur);
      cur.clear();
    };
    for (char c : line) {
      if (c == '(' || c == ')') {
        flush();
        toks.push_back(std::string(1, c));
      } else if (std::isspace(static_cast<unsigned char>(c))) {
        flush();
      } else {
        cur += c;
      }
    }
    flush();
  }

  static bool isInt(const std::string &t) {
    size_t i = t.size() > 1 && t[0] == '-' ? 1 : 0;
    if (i == t.size())
      return false;
    for (; i < t.size(); ++i)
      if (!std::isdigit(static_cast<unsigned char>(t[i])))
        return false;
    return true;
  }

  Expr leaf(const std::string &t) {
    if (isInt(t))
      return mkTerm<mpz_class>(mpz_class(t, 10), ef);
    size_t a = t.find(':'), b = a == std::string::npos ? a : t.find(':', a + 1);
    if (b == std::string::npos || a != 1) {
      err = "bad leaf '" + t + "'";
      return Expr();
    }
    std::string ws = t.substr(2, b - 2), rest = t.substr(b + 1);
    if (!isInt(ws) || ws[0] == '-' || rest.empty()) {
      err = "bad leaf '" + t + "'";
      return Expr();
    }
    unsigned w = std::stoul(ws);
    switch (t[0]) {
    case 'p':
      return ptr::ptrConst(mkTerm<std::string>(rest, ef), w);
    case 'x':
      return bv::bvConst(mkTerm<std::string>(rest, ef), w);
    case 'n':
      if (!isInt(rest)) {
        err = "bad numeral '" + t + "'";
        return Expr();
      }
      return bv::bvnum(mpz_class(rest, 10), w, ef);
    default:
      err = "bad leaf '" + t + "'";
      return Expr();
    }
  }

  static Expr build(const std::string &op, const ExprVector &a) {
#define SEA_PTR_OP(NAME, OP)                                                   \
  if (op == NAME)                                                              \
    return mknary<OP>(a.begin(), a.end());
    SEA_PTR_OP("ptr-index", PTR_INDEX)
    SEA_PTR_OP("ptr-index-nusw", PTR_INDEX_NUSW)
    SEA_PTR_OP("ptr-index-nuw", PTR_INDEX_NUW)
    SEA_PTR_OP("offset", OFFSET)
    SEA_PTR_OP("ptr-diff", PTR_DIFF)
    SEA_PTR_OP("ptr-eq", PTR_EQ)
    SEA_PTR_OP("overlap", IS_OVERLAP)
    SEA_PTR_OP("addr", ADDR)
    SEA_PTR_OP("ptr-to-int", PTR_TO_INT)
    SEA_PTR_OP("ptr-from-int", PTR_FROM_INT)
    SEA_PTR_OP("ptr-to-bits", PTR_TO_BITS)
    SEA_PTR_OP("ptr-from-bits", PTR_FROM_BITS)
#undef SEA_PTR_OP
    return Expr();
  }

  Expr term() {
    if (pos >= toks.size()) {
      err = "unexpected end";
      return Expr();
    }
    std::string t = toks[pos++];
    if (t == ")") {
      err = "unexpected ')'";
      return Expr();
    }
    if (t != "(")
      return leaf(t);
    if (pos >= toks.size()) {
      err = "unexpected end";
      return Expr();
    }
    std::string op = toks[pos++];
    ExprVector args;
    while (pos < toks.size() && toks[pos] != ")") {
      Expr a = term();
      if (!a)
        return Expr();
      args.push_back(a);
    }
    if (pos >= toks.size()) {
      err = "missing ')'";
      return Expr();
    }
    ++pos;
    if (args.empty()) {
      err = "'" + op + "' without arguments";
      return Expr();
    }
    Expr e = build(op, args);
    if (!e)
      err = "unknown operator '" + op + "'";
    return e;
  }
};

bool writeLog(ExprFactory &ef, const std::vector<Expr> &roots,
              const std::string &prefix) {
  arena::RewriteLog log(ef);
  std::string err;
  if (!log.start(roots, prefix, err) || !log.finish(roots, err)) {
    llvm::errs() << "error: " << prefix << ": " << err << "\n";
    return false;
  }
  return true;
}

} // namespace

int main(int argc, char **argv) {
  bool split = false;
  std::vector<std::string> pos;
  for (int i = 1; i < argc; ++i) {
    if (llvm::StringRef(argv[i]) == "--split")
      split = true;
    else
      pos.push_back(argv[i]);
  }
  if (pos.size() != 2) {
    llvm::errs() << "usage: sea-ptr-erase-test [--split] <cases> <prefix>\n";
    return 2;
  }
  auto buf = llvm::MemoryBuffer::getFile(pos[0]);
  if (!buf) {
    llvm::errs() << "error: cannot read " << pos[0] << "\n";
    return 1;
  }
  ExprFactory ef;
  TypeChecker tc;
  // one eraser of each kind for the run, as SeaOpSem keeps one (memo shared)
  PtrIndexExpander eraser;
  BaseRegistry bases;
  RewriteOptions ro;
  SeaMRewriter seam(ef, bases, plainSimplifyOptions(SeaMOptions()), ro);
  std::vector<Expr> roots;
  llvm::SmallVector<llvm::StringRef, 0> lines;
  (*buf)->getBuffer().split(lines, '\n');
  unsigned cases = 0, lineNo = 0;
  for (llvm::StringRef line : lines) {
    ++lineNo;
    line = line.split('#').first.trim();
    if (line.empty())
      continue;
    Parser p(ef, line);
    Expr t = p.term();
    if (t && p.pos != p.toks.size())
      p.err = "text after the term";
    if (!t || !p.err.empty()) {
      llvm::errs() << "error: " << pos[0] << ":" << lineNo << ": " << p.err
                   << "\n";
      return 1;
    }
    Expr ty = tc.typeOf(t);
    if (isOpX<ERROR_TY>(ty)) {
      llvm::errs() << "error: " << pos[0] << ":" << lineNo
                   << ": the type checker refuses the term\n";
      return 1;
    }
    Expr r = t;
    if (!isOpX<BOOL_TY>(ty)) {
      Expr name = mkTerm<std::string>("r" + std::to_string(cases), ef);
      Expr c = ptr::isPtrSort(ty) ? ptr::ptrConst(name, ptr::width(ty))
                                  : bv::bvConst(name, bv::width(ty));
      r = mk<EQ>(t, c);
    }
    Expr f = seam.expandPtrIndex(r);
    Expr e = eraser.expand(r);
    if (eraser.has(f) || eraser.has(e)) {
      llvm::errs() << "error: " << pos[0] << ":" << lineNo
                   << ": the erasure left a pointer operator or sort\n";
      return 1;
    }
    if (split) {
      if (!writeLog(ef, {r, f, e}, pos[1] + "." + std::to_string(cases)))
        return 1;
    } else {
      roots.push_back(r);
      roots.push_back(f);
      roots.push_back(e);
    }
    ++cases;
  }
  if (!split && !writeLog(ef, roots, pos[1]))
    return 1;
  llvm::outs() << "cases: " << cases << "\n";
  return 0;
}
