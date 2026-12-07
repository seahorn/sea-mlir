// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- ArenaTerms.cpp - the writer of the arena term format ---------------===//
//
// docs/design/ArenaFormat.md; include/sea/Expr/Arena/TermFormat.hh has the
// contract.
//
//===----------------------------------------------------------------------===//

#include "sea/Expr/Arena/TermFormat.hh"

#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/Format.h"
#include "llvm/Support/SHA256.h"

#include <vector>

namespace expr {
namespace arena {

void writeTermName(llvm::raw_ostream &os, llvm::StringRef name) {
  os << '"';
  for (unsigned char c : name) {
    if (c == '"' || c == '\\')
      os << '\\' << char(c);
    else if (c >= 0x20 && c <= 0x7e)
      os << char(c);
    else
      os << "\\x" << llvm::format_hex_no_prefix(c, 2, /*Upper=*/false);
  }
  os << '"';
}

bool writeTerms(llvm::raw_ostream &os, const Arena &A,
                llvm::ArrayRef<NodeId> roots, const LogNames &names,
                llvm::function_ref<Sort(NodeId)> sortOf, std::string &err) {
  os << "sea-terms " << kTermFormatVersion << "\n";
  std::vector<uint8_t> state(A.size(), 0); // 1: open, 2: written
  std::vector<std::pair<NodeId, unsigned>> stack;
  std::string text;
  for (NodeId r : roots) {
    stack.push_back({r, 0});
    while (!stack.empty()) {
      auto &[n, next] = stack.back();
      if (next == 0 && state[n.v]) {
        stack.pop_back();
        continue;
      }
      state[n.v] = 1;
      llvm::ArrayRef<NodeId> args = A.args(n);
      if (next < args.size()) {
        NodeId a = args[next++];
        if (!state[a.v])
          stack.push_back({a, 0});
        continue;
      }
      const NodeId m = n;
      stack.pop_back();
      state[m.v] = 2;
      const Op op = A.op(m);
      Sort s = A.sort(m);
      if (!s.known())
        s = sortOf(m);
      if (!s.known()) {
        err = "node " + std::to_string(m.v) + " (" +
              (op == Op::Opaque ? names.opaqueName(A.param(m))
                                : std::string(opInfo(op).name)) +
              ") has no known sort";
        return false;
      }
      // a nullary application is a constant: the format spells it `atom`
      const bool nullaryApp = op == Op::Opaque && args.empty();
      os << m.v << ' '
         << (nullaryApp         ? "atom"
             : op == Op::Opaque ? "app"
                                : opInfo(op).name)
         << ' ' << s.str();
      switch (op) {
      case Op::Atom: {
        text.clear();
        llvm::raw_string_ostream ts(text);
        names.atomText(A.param(m), ts);
        os << ' ';
        writeTermName(os, ts.str());
        break;
      }
      case Op::Opaque:
        os << ' ';
        writeTermName(os, names.opaqueName(A.param(m)));
        break;
      case Op::Num: {
        // the value mod 2^w: one spelling per value
        mpz_class v = A.numValue(m), q, r;
        mpz_ui_pow_ui(q.get_mpz_t(), 2, s.width());
        mpz_fdiv_r(r.get_mpz_t(), v.get_mpz_t(), q.get_mpz_t());
        os << ' ' << r.to_string();
        break;
      }
      case Op::Extract:
        os << ' ' << A.extractHi(m) << ' ' << A.extractLo(m);
        break;
      default:
        break;
      }
      for (NodeId a : args)
        os << ' ' << a.v;
      os << '\n';
    }
  }
  for (NodeId r : roots)
    os << "assert " << r.v << "\n";
  return true;
}

std::string termsHash(llvm::StringRef text) {
  auto h = llvm::SHA256::hash(llvm::arrayRefFromStringRef(text));
  return "sha256:" + llvm::toHex(h, /*LowerCase=*/true);
}

} // namespace arena
} // namespace expr
