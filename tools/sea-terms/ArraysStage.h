// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- ArraysStage.h - sea-terms --arrays-stage ---------------------------===//
//
// Stage 1 of sea-qfabv (docs/design/QfbvDriver.md, "QF_ABV"): the query's
// arrays removed by logged, checkable steps. The fragment is one-dimensional
// arrays indexed by bit-vectors with bit-vector elements; anything else is
// refused before any work (arraysGate). Then the rewriter of `sea-vc
// --simplify --simplify-arrays` (the bit-vector rules and the flat array
// rules, FlatArrayRules.hh) and the Ackermann reduction of the base arrays
// (FlatArrayAckermann.hh), with the rewrite log of `sea-vc
// --rewrite-log-arrays` (RewriteLog.hh). The output must be pure Boolean /
// bit-vector; an array the steps leave is refused (array-ext for an
// equation of arrays, array-kept otherwise).
//
//===----------------------------------------------------------------------===//

#ifndef SEA_TOOLS_SEA_TERMS_ARRAYSSTAGE_H
#define SEA_TOOLS_SEA_TERMS_ARRAYSSTAGE_H

#include "sea/Expr/Expr.hh"

#include <string>
#include <vector>

namespace sea_terms {

/// A refusal: the error kind (`terms.<reason>`) and the message.
struct ArraysRefusal {
  std::string kind, msg;
};

/// The front check of the fragment, before any work: every term is Boolean,
/// a bit-vector, or an array (_ BitVec I) -> (_ BitVec E); no quantifier, no
/// uninterpreted function. False with the first refusal by priority:
/// terms.quantifier, terms.uf, terms.array-nested (an array index or element
/// that is an array), terms.array-bool-elem (Bool elements),
/// terms.array-sort (another index or element sort), terms.array-op (an
/// array operator other than select, store, const-array), terms.not-bv
/// (another sort: Int, Real, an uninterpreted sort) or terms.sort (no sort).
/// The message counts every kind found.
bool arraysGate(const std::vector<expr::Expr> &roots, ArraysRefusal &why);

/// What runArraysStage did.
struct ArraysStageStats {
  uint64_t nodesBefore = 0, nodesAfter = 0;
  uint64_t firings = 0, steps = 0, unclassed = 0;
  /// e steps of the reader's form (readerForm in ArraysStage.cpp)
  uint64_t readerSteps = 0;
  uint64_t arrays = 0, cells = 0, selects = 0, pairs = 0, lemmas = 0;
  double rewriteSeconds = 0, ackSeconds = 0;
};

/// Runs the stage on the conjunction of \p roots and writes
/// <prefix>.log, <prefix>.in.terms and <prefix>.out.terms (the output file
/// in the plain form, RewriteLog::setPlainOutput). False with \p why when
/// the gate refuses, an array is left, or a file cannot be written.
bool runArraysStage(expr::ExprFactory &efac,
                    const std::vector<expr::Expr> &roots,
                    const std::string &prefix, ArraysStageStats &st,
                    ArraysRefusal &why);

} // namespace sea_terms

#endif // SEA_TOOLS_SEA_TERMS_ARRAYSSTAGE_H
