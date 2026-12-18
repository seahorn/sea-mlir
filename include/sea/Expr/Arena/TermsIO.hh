// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#pragma once
// The arena term format (docs/design/ArenaFormat.md) to and from Expr: the
// untrusted converters around the format, used by `sea-vc --terms` and
// `sea-terms`.
//
//   writeExprTerms  Expr -> a term file: the roots imported into a fresh
//                   arena (ExprBridge), one arena root each, and written by
//                   writeTerms (TermFormat.hh). The ids are the import's:
//                   0, 1, ... in post order, as the writer visits them, so
//                   a file read back and written again is byte-identical.
//   readTerms       a term file -> Expr: the Boolean and bit-vector layer
//                   only. An atom becomes the Expr constant of its name and
//                   sort (two atom lines of one name and one sort are one
//                   constant); every other node the Expr operator the
//                   bridge imports to it (ExprBridge::rebuild's table).
//                   `app` and the sort `other` have no Expr reading here (a
//                   foreign operator is only a name): rejected, kind
//                   terms.not-bv.
//
// The reader checks what the format's tables state for each line: the
// header and version, the tokens, ids defined once and before use, the
// operator's arity, parameters and sorts, numerals below 2^w. A violation
// is kind terms.format, "<src>:<line>: <what>". It checks no more than the
// format: it is not the checker's reader (utils/arena-check.py), and a file
// it accepts is not thereby certified.
#include "sea/Expr/Expr.hh"

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/raw_ostream.h"

#include <cstdint>
#include <string>
#include <vector>

namespace expr {
namespace arena {

/// A term file that cannot be read or written: the diag kind and the text.
struct TermsError {
  std::string kind; ///< terms.format, terms.not-bv, terms.sort
  std::string msg;
};

/// What writeExprTerms wrote.
struct TermsWritten {
  uint64_t nodes = 0; ///< node lines
  uint64_t roots = 0; ///< assert lines
};

/// Writes \p roots (each Boolean) as a term file to \p os. With \p pureBv,
/// a node outside the Boolean / bit-vector layer (an `app`, a node of sort
/// `other`) is refused: false, nothing written, \p err of kind
/// terms.not-bv listing the foreign operators and atoms (each with its
/// count). A node whose sort the type checker does not know is terms.sort.
/// With \p arrays, select / store / const-array of bit-vector arrays, the
/// atoms and ites of such arrays, are written in the arrays layer
/// (ArenaFormat.md, "Versions and layers"; header `sea-terms 2 bv [ptr-erasure]
/// arrays` when the cone has one) and are not refused by \p pureBv.
bool writeExprTerms(llvm::raw_ostream &os, ExprFactory &efac,
                    llvm::ArrayRef<Expr> roots, bool pureBv, TermsError &err,
                    TermsWritten *written = nullptr, bool arrays = false);

/// Reads the term file \p text (named \p src in messages) into \p roots, the
/// asserted roots in order. A file with the arrays layer (`sea-terms 2 bv
/// arrays`) has array sorts and select / store / const-array, read as Expr
/// arrays. Version 1 and 2 headers are read; another version is
/// terms.format, a layer other than bv / arrays terms.layer. False with \p
/// err (kind terms.format, terms.layer or terms.not-bv); \p roots is then
/// unspecified.
bool readTerms(llvm::StringRef text, llvm::StringRef src, ExprFactory &efac,
               std::vector<Expr> &roots, TermsError &err);

/// True if \p text starts like a term file: its first line that is not
/// empty or a comment begins with the word `sea-terms` (any version: the
/// reader rejects one it does not know).
bool looksLikeTerms(llvm::StringRef text);

} // namespace arena
} // namespace expr
