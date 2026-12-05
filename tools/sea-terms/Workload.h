// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#pragma once
// Workloads of solve-eqs (docs/design/SolveEqs.md, "Workloads"): a term
// transformer that names the intermediate nodes of a query, so that the
// original query is the ground truth of what an elimination should
// recover. A test and benchmark generator only.
//  - W1, full naming: every internal node n below the root's conjuncts
//    becomes a fresh atom v with a root conjunct v = n' (n over the names
//    of its arguments); Boolean nodes with iff.
//  - W3, adversarial: W1 with each definition written in a form drawn
//    from the seed: v = n', n' = v, and for a sum v = a + b + ... also
//    v - a = b + ..., for a difference v = a - b also v + b = a; with
//    probability cycles% a redundant definition of a named summand
//    through v (u = v - rest for v = u + rest: a cyclic pair); with
//    probability odd% a sum written as 3 * v = 3 * a + 3 * b + ... (a unit
//    the first BV instance does not take, T4); the root conjuncts shuffled.
#include "sea/Expr/Expr.hh"

#include <cstdint>
#include <string>

namespace sea_terms {

struct WorkloadOptions {
  enum class Kind { W1, W3 } kind = Kind::W1;
  uint64_t seed = 1;
  unsigned cycles = 20; ///< W3: percent of sums with a cyclic pair
  unsigned odd = 0;     ///< W3: percent of sums written with unit 3
};

struct WorkloadStats {
  uint64_t named = 0;    ///< fresh atoms (one definition each)
  uint64_t reversed = 0; ///< n' = v
  uint64_t moved = 0;    ///< v - a = rest, v + b = a
  uint64_t cyclic = 0;   ///< redundant definitions through v
  uint64_t odd = 0;      ///< 3 * v = ...
};

/// Transforms \p in (a Boolean term) into \p out. False with \p err on a
/// term the transformer cannot name (none in the Boolean / bit-vector
/// layer).
bool makeWorkload(expr::ExprFactory &efac, const expr::Expr &in,
                  const WorkloadOptions &o, expr::Expr &out,
                  WorkloadStats &stats, std::string &err);

} // namespace sea_terms
