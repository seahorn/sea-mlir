// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#pragma once
// The writer of the arena term format (docs/design/ArenaFormat.md): a query
// as a line-based DAG, one node per line, every sort explicit.
//
//   sea-terms 1
//   0 atom bv8 "x"
//   1 num bv8 4
//   2 bvadd bv8 0 1
//   3 extract bv4 7 4 2
//   4 app bv8 "select" 5 6
//   9 = bool 2 7
//   assert 9
//
// Ids are the arena's node ids, so a log can name the nodes of a file it
// does not repeat (the input by reference). The reader is the checker's
// (utils/arena-check.py); the C++ converters to and from Expr are TermsIO.hh.
#include "sea/Expr/Arena/Arena.hh"
#include "sea/Expr/Arena/ArenaLog.hh"

#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/raw_ostream.h"

#include <functional>
#include <string>
#include <vector>

namespace expr {
namespace arena {

/// The header line's version (ArenaFormat.md, "Versions and layers"):
/// version 1 is the bit-vector core alone (`sea-terms 1`); a file with a
/// layer beyond it is version 2 and lists its layers, the log's layers
/// (`sea-terms 2 bv ptr-erasure arrays`).
constexpr unsigned kTermFormatVersion = 1;
constexpr unsigned kTermFormatVersionLayers = 2;

/// \p name as a quoted name of the format: printable ASCII but `"` and `\`
/// as is, `\"`, `\\`, every other byte `\xHH`.
void writeTermName(llvm::raw_ostream &os, llvm::StringRef name);

/// True if \p name is a pointer operator of the layer ptr-erasure
/// (ArenaFormat.md, "Versions and layers"): ptr-index, ptr-index-nusw,
/// ptr-index-nuw, offset, ptr-diff, ptr-eq, overlap, addr, ptr-to-int,
/// ptr-from-int, ptr-to-bits, ptr-from-bits, ptr-segment. A term file with
/// an `app` of one lists the layer in its header.
bool isPtrOpName(llvm::StringRef name);

/// A layer of the format above the core (ArenaFormat.md, "Versions and
/// layers"), as the writer applies it: the words the header names after
/// the version, and per node the line's overrides. The arena keeps the
/// layer's nodes as foreign (`app`, sort `other`); the layer writes them
/// with its own operator and sort words.
struct TermLayer {
  /// the layer names after `bv` in a version 2 header
  std::vector<std::string> words;
  /// Node \p n's overrides: \p sort (empty: the core's), \p op (empty:
  /// the core's operator, parameters and arguments) and then \p args, the
  /// arguments written. False with \p err: the node cannot be written.
  std::function<bool(NodeId n, std::string &sort, std::string &op,
                     std::vector<NodeId> &args, std::string &err)>
      line;
};

/// Writes the cone of \p roots through the current arguments: the header,
/// one line per node in post order (arguments first), one `assert` line per
/// root, in order. \p sortOf answers for a node whose arena sort is unknown
/// (ExprBridge::peekSort; it must not change the arena). False, with \p err,
/// if a node still has no sort; nothing useful is written then. With \p
/// layer, the header names its words and its nodes are written as it says
/// (the cone is then the cone of the arguments it writes).
bool writeTerms(llvm::raw_ostream &os, const Arena &A,
                llvm::ArrayRef<NodeId> roots, const LogNames &names,
                llvm::function_ref<Sort(NodeId)> sortOf, std::string &err,
                const TermLayer *layer = nullptr);

/// The SHA-256 of \p text as the log header names it: `sha256:<hex>`.
std::string termsHash(llvm::StringRef text);

} // namespace arena
} // namespace expr
