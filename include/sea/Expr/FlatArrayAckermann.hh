// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#pragma once
// The Ackermann reduction of `sea-vc --simplify-ackermann`
// (docs/design/ArrayAckermann.md): after the flat array rules
// (FlatArrayRules.hh) the only array terms left are reads select(M, i) of
// base arrays M. Each such M is replaced by its reads: every read becomes a
// fresh constant V of the cell sort, and for each pair of cells whose
// indices the index decision does not tell apart, the consistency lemma
//
//     not(J_c = J_d) or V_c = V_d
//
// is conjoined (J the index with the reads below it replaced). The result
// is equisatisfiable with the input: exists M . a  <=>  exists V . b. It is
// one step of the rewrite log (RewriteLog::ackermann, the step `ack`).
//
// Decisions are FlatArrayRules::decide, the arena checker's own index test
// (utils/arena_arrays.py decide): a pair decided equal shares one constant,
// a pair decided distinct gets no lemma, every other pair gets one. No
// premise, no layout value: what the checker cannot decide stays a lemma.
//
// An array is reduced when it is a constant of sort (Array I E), I a
// bit-vector or pointer sort, E a bit-vector sort, and every occurrence is
// the array operand of a select; any other array is kept (counted, with
// the reason).
#include "sea/Expr/Expr.hh"
#include "sea/Expr/ExprOpArray.hh"
#include "sea/Expr/ExprOpBv.hh"
#include "sea/Expr/ExprOpPtr.hh"
#include "sea/Expr/FlatArrayRules.hh"
#include "sea/Expr/Smt/Model.hh"
#include "sea/Expr/TypeChecker.hh"

#include "llvm/ADT/SmallVector.h"

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace expr {
namespace flatarr {

class AckermannReduction {
public:
  struct Stats {
    uint64_t arrays = 0;  ///< array constants in the query
    uint64_t reduced = 0; ///< of them, reduced
    /// kept: used other than as a read's array, or a sort the reduction
    /// does not take, or under a binder
    uint64_t keptUse = 0, keptSort = 0, keptBinder = 0;
    uint64_t selects = 0;   ///< distinct select nodes of reduced arrays
    uint64_t cells = 0;     ///< fresh constants
    uint64_t shared = 0;    ///< selects that share a cell (index decided equal)
    uint64_t nested = 0;    ///< selects whose index holds a reduced read
    uint64_t pairs = 0;     ///< pairs of cells of one array
    uint64_t distinct = 0;  ///< of them, decided distinct (no lemma)
    uint64_t lemmas = 0;    ///< of them, undecided (a lemma each)
    uint64_t maxCells = 0;  ///< the most cells of one array
    uint64_t maxLemmas = 0; ///< the most lemmas of one array
  };

  /// One cell: its fresh constant and the index of its first read, in terms
  /// of the cells below it.
  struct Cell {
    Expr value, index;
  };
  struct Read {
    Expr select; ///< the read in the input
    size_t cell; ///< its cell (of the array's cells)
    Expr index;  ///< its index with the reads below replaced
  };
  struct Array {
    Expr array;
    std::vector<Cell> cells;
    std::vector<Read> reads;
  };

  explicit AckermannReduction(ExprFactory &efac) : m_efac(efac) {}

  /// \p root with every read of a reduced array replaced by its cell and
  /// the lemmas conjoined: and(body, lemmas...), or body without lemmas.
  Expr reduce(const Expr &root) {
    analyze(root);
    if (m_arrays.empty()) {
      m_body = root;
      return root;
    }
    m_body = substitute(root);
    for (Array &arr : m_arrays) {
      m_stats.maxCells = std::max<uint64_t>(m_stats.maxCells, arr.cells.size());
      uint64_t own = 0;
      for (size_t c = 0; c < arr.cells.size(); ++c)
        for (size_t d = c + 1; d < arr.cells.size(); ++d) {
          ++m_stats.pairs;
          std::optional<bool> dec = decideCells(arr, c, d);
          if (dec && !*dec) {
            ++m_stats.distinct;
            continue;
          }
          // decided equal cells were merged; only undecided pairs remain
          const Cell &x = arr.cells[c], &y = arr.cells[d];
          m_lemmas.push_back(mk<OR>(mk<NEG>(indexEq(x.index, y.index)),
                                    mk<EQ>(x.value, y.value)));
          ++own;
        }
      m_stats.lemmas += own;
      m_stats.maxLemmas = std::max(m_stats.maxLemmas, own);
    }
    if (m_lemmas.empty())
      return m_body;
    ExprVector conj{m_body};
    conj.insert(conj.end(), m_lemmas.begin(), m_lemmas.end());
    return m_efac.mkNary(op::AND(), conj.begin(), conj.end());
  }

  const Stats &stats() const { return m_stats; }
  const std::vector<Array> &arrays() const { return m_arrays; }
  /// reduce()'s body (the input with the reads replaced) and lemmas
  const Expr &body() const { return m_body; }
  const ExprVector &lemmas() const { return m_lemmas; }

private:
  void analyze(const Expr &root) {
    std::unordered_set<ENode *> seen, bad;
    std::vector<ENode *> consts;
    std::vector<ENode *> stack{root.get()};
    bool binder = false;
    while (!stack.empty()) {
      ENode *n = stack.back();
      stack.pop_back();
      if (!seen.insert(n).second)
        continue;
      if (op::bind::isArrayConst(Expr(n))) {
        consts.push_back(n);
        continue;
      }
      if (isOpX<FORALL>(n) || isOpX<EXISTS>(n) || isOpX<LAMBDA>(n))
        binder = true;
      for (size_t i = 0; i < n->arity(); ++i) {
        ENode *k = n->arg(i);
        if (op::bind::isArrayConst(Expr(k)) && !(isOpX<SELECT>(n) && i == 0))
          bad.insert(k);
        stack.push_back(k);
      }
    }
    if (op::bind::isArrayConst(root))
      bad.insert(root.get());
    m_stats.arrays = consts.size();
    for (ENode *a : consts) {
      Expr sort = op::bind::declaredSort(Expr(a));
      Expr is = sort::arrayIndexTy(sort), vs = sort::arrayValTy(sort);
      if (binder) {
        ++m_stats.keptBinder;
        continue;
      }
      if (!(isOpX<BVSORT>(is) || isOpX<PTRSORT>(is)) || !isOpX<BVSORT>(vs)) {
        ++m_stats.keptSort;
        continue;
      }
      if (bad.count(a)) {
        ++m_stats.keptUse;
        continue;
      }
      ++m_stats.reduced;
      m_index.emplace(a, m_arrays.size());
      m_arrays.push_back(Array{Expr(a), {}, {}});
    }
  }

  /// the input with each read of a reduced array replaced by its cell,
  /// bottom up (an index is rewritten before its read is looked at)
  Expr substitute(const Expr &root) {
    std::unordered_map<ENode *, Expr> memo;
    std::vector<std::pair<ENode *, bool>> stack{{root.get(), false}};
    while (!stack.empty()) {
      auto [n, expanded] = stack.back();
      if (memo.count(n)) {
        stack.pop_back();
        continue;
      }
      if (!expanded && n->arity() && !isOpX<BIND>(n) && !isOpX<FDECL>(n)) {
        stack.back().second = true;
        for (size_t i = n->arity(); i-- > 0;)
          if (!memo.count(n->arg(i)))
            stack.push_back({n->arg(i), false});
        continue;
      }
      stack.pop_back();
      if (!n->arity() || isOpX<BIND>(n) || isOpX<FDECL>(n)) {
        memo.emplace(n, Expr(n));
        continue;
      }
      llvm::SmallVector<Expr, 4> kids;
      bool changed = false;
      for (size_t i = 0; i < n->arity(); ++i) {
        kids.push_back(memo.find(n->arg(i))->second);
        changed |= kids.back().get() != n->arg(i);
      }
      auto it = isOpX<SELECT>(n) ? m_index.find(n->arg(0)) : m_index.end();
      if (it != m_index.end()) {
        memo.emplace(n, read(m_arrays[it->second], Expr(n), kids[1], changed));
        continue;
      }
      memo.emplace(n, changed ? m_efac.mkNary(n->op(), kids.begin(), kids.end())
                              : Expr(n));
    }
    return memo.find(root.get())->second;
  }

  /// the cell of a read: an existing cell whose index is decided equal, else
  /// a fresh one
  Expr read(Array &arr, const Expr &sel, const Expr &idx, bool nested) {
    ++m_stats.selects;
    if (nested)
      ++m_stats.nested;
    size_t c = arr.cells.size();
    for (size_t k = 0; k < arr.cells.size(); ++k) {
      std::optional<bool> d = m_rules.decide(arr.cells[k].index, idx);
      if (d && *d) {
        c = k;
        break;
      }
    }
    if (c == arr.cells.size()) {
      arr.cells.push_back(Cell{fresh(arr), idx});
      ++m_stats.cells;
    } else {
      ++m_stats.shared;
    }
    arr.reads.push_back(Read{sel, c, idx});
    return arr.cells[c].value;
  }

  std::optional<bool> decideCells(Array &arr, size_t c, size_t d) {
    return m_rules.decide(arr.cells[c].index, arr.cells[d].index);
  }

  Expr fresh(const Array &arr) {
    std::string name;
    llvm::raw_string_ostream os(name);
    os << "ack." << *op::bind::fname(arr.array->first()) << "."
       << arr.cells.size();
    Expr sort = sort::arrayValTy(op::bind::declaredSort(arr.array));
    return op::bind::mkConst(mkTerm<std::string>(os.str(), m_efac), sort);
  }

  /// i = j: PTR_EQ for pointers (an address compare), EQ otherwise
  Expr indexEq(const Expr &i, const Expr &j) {
    if (isOpX<PTRSORT>(m_tc.typeOf(i)))
      return mk<PTR_EQ>(i, j);
    return mk<EQ>(i, j);
  }

  ExprFactory &m_efac;
  RewriteStats m_ruleStats;
  FlatArrayRules m_rules{m_efac, m_ruleStats};
  TypeChecker m_tc;
  Stats m_stats;
  std::unordered_map<ENode *, size_t> m_index;
  std::vector<Array> m_arrays;
  Expr m_body;
  ExprVector m_lemmas;
};

/// The arrays of a reduction rebuilt on a model of its output: each reduced
/// array is the store chain of its cells (index value -> cell value) over a
/// constant 0 array; every other term is evaluated by the inner model. The
/// model sees solver terms: \p toSolver maps a term of the reduction (an
/// index, an array) to its solver form (sea-vc: the boundary,
/// SeaOpSem::solverTerm).
class AckermannReductionModel : public sea::solver::Model {
public:
  AckermannReductionModel(sea::solver::Model &inner,
                          const AckermannReduction &red,
                          std::function<Expr(const Expr &)> toSolver)
      : m_inner(inner), m_red(red), m_toSolver(std::move(toSolver)) {}

  Expr eval(Expr e, bool complete) override {
    if (m_red.arrays().empty())
      return m_inner.eval(e, complete);
    build();
    if (m_broken)
      return Expr();
    return m_inner.eval(replace(e), complete);
  }

  bool defaultCell(Expr arr, Expr idx) override {
    for (size_t a = 0; a < m_red.arrays().size(); ++a)
      if (m_keys.size() > a ? m_keys[a] == arr
                            : m_toSolver(m_red.arrays()[a].array) == arr) {
        build();
        if (m_broken || !idx || !op::bv::is_bvnum(idx))
          return false;
        return !m_cells[a].count(op::bv::toMpz(idx));
      }
    return m_inner.defaultCell(arr, idx);
  }

  void print(llvm::raw_ostream &o) const override {
    m_inner.print(o);
    for (size_t a = 0; a < m_red.arrays().size(); ++a) {
      o << "; ackermann reduction "
        << *op::bind::fname(m_red.arrays()[a].array->first()) << ":";
      if (a < m_cells.size())
        for (const auto &[i, v] : m_cells[a])
          o << " " << i.to_string() << "->" << *v;
      o << " else 0\n";
    }
  }

  /// cells of one array with equal index values and different cell values
  /// in the model: 0 unless the lemmas were not given to the solver (builds
  /// the arrays)
  uint64_t inconsistent() {
    build();
    return m_inconsistent;
  }

private:
  void build() {
    if (m_built)
      return;
    m_built = true;
    for (const AckermannReduction::Array &arr : m_red.arrays()) {
      std::map<mpz_class, Expr> f;
      Expr key = m_toSolver(arr.array);
      m_keys.push_back(key);
      for (const AckermannReduction::Cell &c : arr.cells) {
        Expr ci = m_toSolver(c.index);
        Expr i = ci ? m_inner.eval(ci, true) : Expr();
        Expr v = m_inner.eval(c.value, true);
        if (!i || !v || !op::bv::is_bvnum(i)) {
          m_broken = true;
          return;
        }
        auto [it, fresh] = f.emplace(op::bv::toMpz(i), v);
        if (!fresh && it->second != v)
          ++m_inconsistent;
      }
      if (!key || !op::bind::isArrayConst(key)) {
        m_broken = true;
        return;
      }
      Expr sort = op::bind::declaredSort(key);
      Expr isort = sort::arrayIndexTy(sort), vsort = sort::arrayValTy(sort);
      if (!isOpX<BVSORT>(isort)) {
        m_broken = true;
        return;
      }
      unsigned iw = op::bv::width(isort);
      Expr res = op::array::constArray(
          isort, op::bv::bvnum(mpz_class(0UL), op::bv::width(vsort),
                               arr.array->efac()));
      for (const auto &[i, v] : f)
        res = op::array::store(res, op::bv::bvnum(i, iw, arr.array->efac()), v);
      m_cells.push_back(std::move(f));
      m_subst.emplace(key.get(), res);
    }
  }

  Expr replace(const Expr &e) {
    std::unordered_map<ENode *, Expr> memo;
    std::vector<std::pair<ENode *, bool>> stack{{e.get(), false}};
    while (!stack.empty()) {
      auto [n, expanded] = stack.back();
      if (memo.count(n)) {
        stack.pop_back();
        continue;
      }
      auto s = m_subst.find(n);
      if (s != m_subst.end()) {
        stack.pop_back();
        memo.emplace(n, s->second);
        continue;
      }
      if (!n->arity() || isOpX<BIND>(n) || isOpX<FDECL>(n)) {
        stack.pop_back();
        memo.emplace(n, Expr(n));
        continue;
      }
      if (!expanded) {
        stack.back().second = true;
        for (size_t i = n->arity(); i-- > 0;)
          if (!memo.count(n->arg(i)))
            stack.push_back({n->arg(i), false});
        continue;
      }
      stack.pop_back();
      llvm::SmallVector<Expr, 4> kids;
      bool changed = false;
      for (size_t i = 0; i < n->arity(); ++i) {
        kids.push_back(memo.find(n->arg(i))->second);
        changed |= kids.back().get() != n->arg(i);
      }
      memo.emplace(
          n, changed ? n->getFactory().mkNary(n->op(), kids.begin(), kids.end())
                     : Expr(n));
    }
    return memo.find(e.get())->second;
  }

  sea::solver::Model &m_inner;
  const AckermannReduction &m_red;
  std::function<Expr(const Expr &)> m_toSolver;
  std::vector<Expr> m_keys; ///< the solver form of each reduced array
  bool m_built = false, m_broken = false;
  uint64_t m_inconsistent = 0;
  std::vector<std::map<mpz_class, Expr>> m_cells;
  std::unordered_map<ENode *, Expr> m_subst;
};

} // namespace flatarr
} // namespace expr
