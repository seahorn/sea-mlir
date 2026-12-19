// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- ArraysStage.cpp - sea-terms --arrays-stage -------------------------===//
//
// Stage 1 of sea-qfabv (ArraysStage.h; docs/design/QfabvDriver.md).
//
//===----------------------------------------------------------------------===//

// boost hash templates are only forward-declared by Expr.hh
#include "ArraysStage.h"

#include "sea/Expr/Arena/RewriteLog.hh"
#include "sea/Expr/Arena/TermsIO.hh"
#include "sea/Expr/BaseRegistry.hh"
#include "sea/Expr/FlatArrayAckermann.hh"
#include "sea/Expr/RewriteBench.hh"
#include "sea/Expr/SeaMRules.hh"
#include "sea/Expr/TypeChecker.hh"
#include "sea/Support/Timer.h"
#include <boost/functional/hash.hpp>

#include "llvm/ADT/StringMap.h"

#include <map>
#include <sstream>
#include <unordered_set>

using namespace expr;

namespace sea_terms {

namespace {

/// The refusal reasons, in priority order (the first found is the kind).
enum Reason {
  Quantifier,
  Uf,
  ArrayNested,
  ArrayBoolElem,
  ArraySort,
  ArrayOp,
  NotBv,
  NoSort,
  NumReasons
};
const char *const kReasonName[NumReasons] = {
    "quantifier", "uf",       "array-nested", "array-bool-elem",
    "array-sort", "array-op", "not-bv",       "sort"};

/// The reason of sort \p ty, or NumReasons when it is in the fragment.
Reason sortReason(const Expr &ty) {
  if (isOpX<BOOL_TY>(ty) || isOpX<op::BVSORT>(ty))
    return NumReasons;
  if (isOpX<ARRAY_TY>(ty)) {
    Expr idx = op::sort::arrayIndexTy(ty), val = op::sort::arrayValTy(ty);
    if (isOpX<ARRAY_TY>(idx) || isOpX<ARRAY_TY>(val))
      return ArrayNested;
    if (!isOpX<op::BVSORT>(idx))
      return ArraySort;
    if (isOpX<op::BVSORT>(val))
      return NumReasons;
    return isOpX<BOOL_TY>(val) ? ArrayBoolElem : ArraySort;
  }
  if (isOpX<ERROR_TY>(ty))
    return NoSort;
  return NotBv;
}

std::string printedOneLine(const Expr &e) {
  std::ostringstream os;
  os << *e;
  std::string out;
  for (char c : os.str())
    if (!std::isspace((unsigned char)c))
      out += c;
    else if (!out.empty() && out.back() != ' ')
      out += ' ';
  return out;
}

/// Does \p e (the stage's output) hold an equation of two arrays?
bool hasArrayEquation(const Expr &e) {
  TypeChecker tc;
  std::unordered_set<ENode *> seen;
  std::vector<ENode *> stack{e.get()};
  while (!stack.empty()) {
    ENode *n = stack.back();
    stack.pop_back();
    if (!seen.insert(n).second)
      continue;
    if ((isOpX<EQ>(n) || isOpX<NEQ>(n)) && n->arity() == 2 &&
        isOpX<ARRAY_TY>(tc.typeOf(Expr(n->arg(0)))))
      return true;
    if (isOpX<FAPP>(n))
      continue;
    for (size_t i = 0; i < n->arity(); ++i)
      stack.push_back(n->arg(i));
  }
  return false;
}

uint64_t dagNodes(const Expr &e) { return rwbench::opCounts(e).total; }

} // namespace

bool arraysGate(const std::vector<Expr> &roots, ArraysRefusal &why) {
  TypeChecker tc;
  std::unordered_set<ENode *> seen;
  std::vector<ENode *> stack;
  for (const Expr &r : roots)
    stack.push_back(r.get());
  // per reason: what was met (printed), with counts
  std::map<std::string, uint64_t> found[NumReasons];
  auto note = [&](Reason r, const std::string &what) { ++found[r][what]; };
  while (!stack.empty()) {
    ENode *n = stack.back();
    stack.pop_back();
    if (!seen.insert(n).second)
      continue;
    const Expr e(n);
    switch (n->op().getFamilyId()) {
    case OpFamilyId::Terminal:
    case OpFamilyId::SimpleTypeOp:
    case OpFamilyId::TerminalTypeOp:
      // sort operands (const-array's domain) and parameters (numerals,
      // extract bounds): no term
      continue;
    case OpFamilyId::BinderOp:
      note(Quantifier, n->op().name());
      continue;
    case OpFamilyId::BindOp:
      // a bit-vector numeral is a BIND of its value and sort
      if (op::bv::is_bvnum(e))
        continue;
      if (isOpX<FAPP>(n)) {
        if (n->arity() > 1) {
          note(Uf, printedOneLine(Expr(n->arg(0))));
          continue;
        }
        if (bind::IsConst()(e)) {
          Expr ty = bind::declaredSort(e);
          Reason r = sortReason(ty);
          if (r != NumReasons)
            note(r, "constant " + printedOneLine(bind::fname(bind::fname(e))) +
                        " of sort " + printedOneLine(ty));
          continue;
        }
      }
      note(NotBv, n->op().name());
      continue;
    case OpFamilyId::ArrayOp:
      if (!isOpX<SELECT>(n) && !isOpX<STORE>(n) && !isOpX<CONST_ARRAY>(n)) {
        note(ArrayOp, n->op().name());
        continue;
      }
      break;
    case OpFamilyId::StructOp:
    case OpFamilyId::FiniteMapOp:
    case OpFamilyId::VariantOp:
    case OpFamilyId::MutModelOp:
    case OpFamilyId::PtrOp:
    case OpFamilyId::FpOp:
    case OpFamilyId::GateOp:
      note(NotBv, n->op().name());
      continue;
    default:
      break;
    }
    // z3's reader conjoins the asserts, one of them too: a unary and, which
    // the type checker refuses (arity); its argument is checked on its own
    if ((isOpX<AND>(n) || isOpX<OR>(n)) && n->arity() < 2) {
      for (size_t i = 0; i < n->arity(); ++i)
        stack.push_back(n->arg(i));
      continue;
    }
    TypeChecker::Result res = tc.check(e);
    if (!res) {
      note(NoSort,
           printedOneLine(res.culprit ? res.culprit : e) + ": " + res.why);
      continue;
    }
    Reason r = sortReason(res.sort);
    if (r != NumReasons)
      note(r, std::string(n->op().name()) + " of sort " +
                  printedOneLine(res.sort));
    for (size_t i = 0; i < n->arity(); ++i)
      stack.push_back(n->arg(i));
  }
  std::string list;
  int first = -1;
  for (int r = 0; r < NumReasons; ++r)
    for (const auto &[w, k] : found[r]) {
      if (first < 0)
        first = r;
      list += (list.empty() ? "" : "; ") + std::string(kReasonName[r]) + ": " +
              w + " x" + std::to_string(k);
    }
  if (first < 0)
    return true;
  why.kind = std::string("terms.") + kReasonName[first];
  why.msg = "outside the fragment of --arrays-stage (one-dimensional arrays "
            "of bit-vectors indexed by bit-vectors, Booleans, bit-vectors): " +
            list;
  return false;
}

bool runArraysStage(ExprFactory &efac, const std::vector<Expr> &roots,
                    const std::string &prefix, ArraysStageStats &st,
                    ArraysRefusal &why) {
  if (!arraysGate(roots, why))
    return false;
  // the operators: every one of the term format's bit-vector layer or of
  // its arrays layer (an Expr operator without a row, such as z3's
  // bvumul_noovfl, is refused here, before any work, as sea-terms
  // --bv-only refuses it)
  {
    arena::TermsError te;
    llvm::raw_null_ostream null;
    if (!arena::writeExprTerms(null, efac, roots, /*pureBv=*/true, te, nullptr,
                               /*arrays=*/true)) {
      why = {te.kind, "--arrays-stage: " + te.msg};
      return false;
    }
  }
  const Expr root = roots.empty() ? mk<TRUE>(efac)
                    : roots.size() == 1
                        ? roots.front()
                        : mknary<AND>(roots.begin(), roots.end());
  st.nodesBefore = dagNodes(root);
  // the rewriter of sea-vc --simplify --simplify-arrays (SeaOpSem builds its
  // options the same way)
  SeaMOptions opts = plainSimplifyOptions(SeaMOptions());
  opts.flatArrays = true;
  RewriteOptions ropts;
  BaseRegistry bases;
  arena::RewriteLog log(efac);
  log.setArrays(true);
  log.setPlainOutput(true);
  std::string err;
  if (!log.start({root}, prefix, err)) {
    why = {"terms.write", "--arrays-stage: " + err};
    return false;
  }
  Expr out;
  {
    SeaMRewriter rw(efac, bases, opts, ropts);
    rw.stats().listener = &log;
    sea::Stopwatch t;
    out = rw.simplify(root);
    st.rewriteSeconds = t.seconds();
    rw.stats().listener = nullptr;
  }
  sea::Stopwatch t;
  flatarr::AckermannReduction red(efac);
  Expr reduced = red.reduce(out);
  st.ackSeconds = t.seconds();
  const auto &as = red.stats();
  if (as.arrays != as.reduced) {
    if (hasArrayEquation(out))
      why = {"terms.array-ext",
             "--arrays-stage: an equation of arrays is left after the array "
             "rules (extensionality is not supported)"};
    else
      why = {"terms.array-kept",
             "--arrays-stage: " + std::to_string(as.arrays - as.reduced) +
                 " array(s) used other than by a read after the array rules"};
    return false;
  }
  // the fresh cells must not take a name of the input
  {
    ExprSet consts;
    filter(reduced, bind::IsConst(), std::inserter(consts, consts.begin()));
    llvm::StringMap<Expr> byName;
    for (const Expr &c : consts) {
      std::ostringstream os;
      os << *bind::fname(bind::fname(c));
      auto [it, fresh] = byName.try_emplace(os.str(), c);
      if (!fresh && it->second != c) {
        why = {"terms.name-clash",
               "--arrays-stage: two constants are named '" + os.str() + "'"};
        return false;
      }
    }
  }
  if (reduced != out) {
    std::vector<arena::RewriteLog::AckRead> reads;
    ExprVector arrays;
    for (const auto &arr : red.arrays()) {
      arrays.push_back(arr.array);
      for (const auto &r : arr.reads)
        reads.push_back({r.select, arr.cells[r.cell].value, r.index});
    }
    if (!log.ackermann(out, reduced, red.body(), arrays, reads, red.lemmas(),
                       err)) {
      why = {"terms.write", "--arrays-stage: " + err};
      return false;
    }
  }
  // what goes to stage 2 is pure Boolean / bit-vector
  {
    arena::TermsError te;
    llvm::raw_null_ostream null;
    if (!arena::writeExprTerms(null, efac, {reduced}, /*pureBv=*/true, te)) {
      why = {"terms.not-bv", "--arrays-stage: the output: " + te.msg};
      return false;
    }
  }
  if (log.stats().nested) {
    why = {"terms.write", "--arrays-stage: rule calls inside a rule call (" +
                              std::to_string(log.stats().nested) +
                              "): their cached results are not in the log"};
    return false;
  }
  if (!log.finish({reduced}, err)) {
    why = {"terms.write", "--arrays-stage: " + err};
    return false;
  }
  st.nodesAfter = dagNodes(reduced);
  st.firings = log.stats().firings;
  st.steps = log.stats().steps;
  st.unclassed = log.stats().unclassed;
  st.arrays = as.reduced;
  st.cells = as.cells;
  st.selects = as.selects;
  st.pairs = as.pairs;
  st.lemmas = as.lemmas;
  return true;
}

} // namespace sea_terms
