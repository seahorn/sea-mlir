// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#pragma once
// Linear equations as canonical differences: a whole-query phase
// (docs/design/Arena.md, "Linear equations"). Prototype.
//
// A bit-vector equation l = r with a linear side (bvadd, bvsub, bvneg, bvmul
// by a numeral) is read as linear forms over its bases (any other node, by
// node identity; bvmul by a numeral is distributed) and becomes D = c: D the
// form of l - r without its constant, its leading term (by the chain order)
// with a coefficient at most 2^(w-1), emitted as P - N (or, Form::Bal,
// P + c' = N), each chain a left-associated binary sum so that prefixes
// hash-cons across equations. One e step per site, labels lin.eq-diff (two
// or more bases), lin.eq-num (one base: k * T = c) and lin.eq-const (no
// base: true / false); class lin, which accepts an equation whose l - r has
// the form of the input's up to sign, so no new checker code.
//
// The gate: an AIG estimate of the whole query (LinEqCost), before and
// after a set of sites is rewritten, by reference counts over the DAG with
// the sites as switches; nodes that exist and stay are free. Gate::Global
// starts from every site rewritten and takes back each site whose return
// lowers the estimate (passes to a fixpoint), Gate::Site starts from none
// and keeps each site that lowers it; Gate::Global takes the better
// of the two. Every constant here is untuned.
#include "sea/Expr/Arena/Arena.hh"

#include <cstdint>

namespace expr {
namespace arena {

/// The AIG estimate (AND gates) of the gate. e: the effective width of a
/// node (the bits that are not constant: a sum of zero-extended leaves has
/// max leaf width + ceil(log2 terms)); a numeral has its bit length.
struct LinEqCost {
  unsigned eqBit = 4;    ///< = of two non-numeral sides: per bit of e
  unsigned eqNumBit = 1; ///< = against a numeral: per bit of e
  unsigned adderBit = 7; ///< one adder of two terms: per bit of e
  /// bvsub: per bit of e (Std's blaster negates, then adds: an adder and
  /// an incrementer, measured 10)
  unsigned subBit = 10;
  /// an adder with a numeral operand: per bit of e (measured 3.4)
  unsigned addConstBit = 4;
};

struct LinEqOptions {
  /// D = c with D = P - N (Diff), or P + c' = N (Bal), or per site the
  /// one the gate prefers (Best); untuned
  enum class Form { Diff, Bal, Best };
  Form form = Form::Bal;
  /// None: every site; Site: greedy from none; Global: the better of Site
  /// and greedy return from all
  enum class Gate { None, Site, Global };
  Gate gate = Gate::Global;
  /// the chain order of D's terms: by term key (Key), or by the number of
  /// sites a base occurs in, most first, ties by term key (Freq), so that
  /// the bases shared by a family of equations form a common prefix
  enum class Order { Key, Freq };
  Order order = Order::Freq;
  LinEqCost cost;
  /// bases of one site (l - r); more: the site is skipped (counted)
  unsigned maxBases = 64;
};

struct LinEqStats {
  uint64_t phases = 0;
  uint64_t sites = 0;      ///< equations with a linear side that change
  uint64_t idle = 0;       ///< equations with a linear side already canonical
  uint64_t overBudget = 0; ///< more than maxBases bases
  uint64_t diff = 0, num = 0, konst = 0; ///< fired, by label
  uint64_t gated = 0;                    ///< sites the gate kept as they are
  uint64_t bal = 0;                      ///< fired in the form P + c' = N
  /// forms not offered: another candidate's equation node (hash-consed)
  uint64_t aliased = 0;
  /// the estimate (LinEqCost) of the query before and after the phases
  /// (the first phase's before, the last one's after; summed deltas)
  int64_t costBefore = 0, costDelta = 0;
};

/// One phase on \p A (not in a speculation). Returns the e steps made.
uint64_t linEqPhase(Arena &A, const LinEqOptions &o, LinEqStats &s);

} // namespace arena
} // namespace expr
