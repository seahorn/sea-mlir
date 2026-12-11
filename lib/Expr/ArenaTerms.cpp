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

#include <unordered_map>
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

bool isPtrOpName(llvm::StringRef name) {
  static const char *const names[] = {
      "ptr-index",  "ptr-index-nusw", "ptr-index-nuw", "offset",
      "ptr-diff",   "ptr-eq",         "overlap",       "addr",
      "ptr-to-int", "ptr-from-int",   "ptr-to-bits",   "ptr-from-bits",
      "ptr-segment"};
  for (const char *n : names)
    if (name == n)
      return true;
  return false;
}

bool writeTerms(llvm::raw_ostream &os, const Arena &A,
                llvm::ArrayRef<NodeId> roots, const LogNames &names,
                llvm::function_ref<Sort(NodeId)> sortOf, std::string &err,
                const TermLayer *layer) {
  // the core alone: version 1; with a layer: version 2 and the layers
  if (layer) {
    os << "sea-terms " << kTermFormatVersionLayers << " bv";
    for (const std::string &w : layer->words)
      os << ' ' << w;
  } else {
    os << "sea-terms " << kTermFormatVersion;
  }
  os << "\n";
  std::vector<uint8_t> state(A.size(), 0); // 1: open, 2: written
  // the layer's lines, by node: sort, operator and the arguments written
  struct Over {
    std::string sort, op;
    std::vector<NodeId> args;
  };
  std::unordered_map<uint32_t, Over> over;
  auto argsOf = [&](NodeId n, bool &ok) -> llvm::ArrayRef<NodeId> {
    ok = true;
    if (!layer)
      return A.args(n);
    auto it = over.find(n.v);
    if (it == over.end()) {
      Over o;
      if (!layer->line(n, o.sort, o.op, o.args, err)) {
        ok = false;
        return {};
      }
      it = over.emplace(n.v, std::move(o)).first;
    }
    return it->second.op.empty() ? A.args(n)
                                 : llvm::ArrayRef<NodeId>(it->second.args);
  };
  std::vector<std::pair<NodeId, unsigned>> stack;
  std::string text;
  for (NodeId r : roots) {
    stack.push_back({r, 0});
    while (!stack.empty()) {
      auto [n, next] = stack.back();
      if (next == 0 && state[n.v]) {
        stack.pop_back();
        continue;
      }
      state[n.v] = 1;
      bool ok;
      llvm::ArrayRef<NodeId> args = argsOf(n, ok);
      if (!ok)
        return false;
      if (next < args.size()) {
        NodeId a = args[next];
        ++stack.back().second;
        if (!state[a.v])
          stack.push_back({a, 0});
        continue;
      }
      const NodeId m = n;
      stack.pop_back();
      state[m.v] = 2;
      const Op op = A.op(m);
      const Over *ov = nullptr;
      if (layer) {
        auto it = over.find(m.v);
        if (it != over.end())
          ov = &it->second;
      }
      Sort s = A.sort(m);
      if (!s.known())
        s = sortOf(m);
      if (!s.known() && !(ov && !ov->sort.empty())) {
        err = "node " + std::to_string(m.v) + " (" +
              (op == Op::Opaque ? names.opaqueName(A.param(m))
                                : std::string(opInfo(op).name)) +
              ") has no known sort";
        return false;
      }
      const std::string sortWord = ov && !ov->sort.empty() ? ov->sort : s.str();
      if (ov && !ov->op.empty()) {
        // the layer's operator: no parameter
        os << m.v << ' ' << ov->op << ' ' << sortWord;
        for (NodeId a : args)
          os << ' ' << a.v;
        os << '\n';
        continue;
      }
      // a nullary application is a constant: the format spells it `atom`
      const bool nullaryApp = op == Op::Opaque && args.empty();
      os << m.v << ' '
         << (nullaryApp         ? "atom"
             : op == Op::Opaque ? "app"
                                : opInfo(op).name)
         << ' ' << sortWord;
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
