// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- NarrowCheck.h - the proof of the narrowed indices --------*- C++ -*-===//
//
// --narrow-check (and --seam-check) on a run with --narrow-offsets. For each
// narrowed index i = base + S (the query's, before the lowering), the premise
// bound: under the layout and the A-INB of each of its read addresses a
// (inBounds(a, 1): what the executing load's A-INB gives for the byte it
// reads), S <u 2^k; `layout && inb && !(S <u 2^k)` must be unsat. That then
// i' = base + zext(low_k(S)) = i is the LowBits lemma (its unit test; proved
// in seam-lean), not checked per run. It proves inb => S < 2^k, never inb
// itself (the discharge of A-INB is a bounds check of the program).
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_NARROWCHECK_H
#define SEA_VC_TOOL_NARROWCHECK_H

#include "NarrowStep.h"
#include "sea/Expr/Ackermann.hh"
#include "sea/Expr/RewriteTrail.hh"
#include "sea/Expr/Smt/SolverFactory.h"
#include "sea/VC/OpSem.h"

#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Support/raw_ostream.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace sea::vcrun {

/// The counts of one check (the `narrow-check:` line).
struct NarrowCheck {
  uint64_t narrowed = 0, notNarrowed = 0;
  uint64_t valid = 0, invalid = 0, unknown = 0, unexpressible = 0;
  uint64_t syntactic = 0; ///< of valid: the bound is a premise conjunct
  /// false: a solver could not be made, so indices are left unchecked. The
  /// counts are of those before; the caller ends the run with an error.
  bool complete = true;
};

/// Checks the indices of \p sites that \p ack narrowed and writes the
/// narrow-check* lines to \p os. \p makeSolver: a fresh solver for one
/// obligation, bounded by z3's resource limit (deterministic), not by time;
/// null (after its error) ends the check there, not complete. \p limitHit:
/// whether an unknown is that limit.
inline NarrowCheck
checkNarrowed(const std::vector<NarrowStep::Site> &sites,
              expr::Ackermannizer &ack, SeaOpSem &sem,
              llvm::function_ref<std::unique_ptr<solver::Solver>()> makeSolver,
              llvm::function_ref<bool(solver::Solver &)> limitHit,
              llvm::raw_ostream &os) {
  NarrowCheck r;
  expr::Expr layout = sem.layoutFacts();
  std::unordered_map<expr::ENode *, expr::Expr> narrowFree;
  // the indices the lowering narrowed (an eligible index it did not:
  // vc.narrow-skip-shape, or an array it kept)
  std::unordered_set<expr::ENode *> narrowedKeys;
  for (const auto &kv : ack.narrowedSelects())
    narrowedKeys.insert(kv.second.select->arg(1));
  for (const NarrowStep::Site &site : sites) {
    if (!narrowedKeys.count(site.key.get())) {
      ++r.notNarrowed;
      os << "narrow-check-not-narrowed: index="
         << expr::RewriteTrail::text(site.key, 300) << "\n";
      continue;
    }
    ++r.narrowed;
    unsigned w = ack.lowBits().width(site.key);
    expr::Expr rest;
    if (!w || !expr::Ackermannizer::splitBase(site.key, site.base, w, rest)) {
      ++r.unexpressible;
      os << "narrow-check-unexpressible: index="
         << expr::RewriteTrail::text(site.key, 300) << " why=shape\n";
      continue;
    }
    // the premise bound only: S = i - base below 2^k. That i' =
    // base + zext(low_k(S)) equals i for such S is the LowBits lemma
    // (low_k rebuilt = extract(k-1, 0, S)), checked by its unit test,
    // not per run
    expr::Expr bound =
        expr::op::bv::bvnum(expr::mpz_class(1UL) << site.k, w, sem.efac());
    expr::ExprVector conj{layout};
    std::string why;
    bool expressible = true;
    for (const expr::Expr &a : site.addrs) {
      bool violated = false;
      expr::Expr c = sem.seamRewriter()->rules().inBounds(a, 1, violated);
      c = c ? sem.solverTerm(c, why) : c;
      if (!c || violated) {
        expressible = false;
        break;
      }
      conj.push_back(c);
    }
    if (!expressible) {
      ++r.unexpressible;
      os << "narrow-check-unexpressible: index="
         << expr::RewriteTrail::text(site.key, 300) << " why=premise\n";
      continue;
    }
    conj.push_back(expr::mk<expr::NEG>(expr::mk<expr::BULT>(rest, bound)));
    std::unique_ptr<solver::Solver> cs = makeSolver();
    if (!cs) {
      r.complete = false;
      return r;
    }
    // first with the reads as free constants: valid for every value
    // of them is valid for the arrays' values (no array reasoning: the
    // obligation is about the offset arithmetic); a model of that one
    // may break the arrays' congruence, so it is checked again with
    // the reads (sat there: invalid)
    expr::Expr concrete = expr::mknary<expr::AND>(conj.begin(), conj.end());
    expr::Expr ob = concrete;
    {
      std::unordered_map<expr::ENode *, expr::Expr> memo;
      std::vector<expr::Expr> keep;
      ob = expr::ackermann_detail::rewriteDag(
          ob, memo, keep, [](expr::ENode *n) { return expr::Expr(n); },
          [&](expr::ENode *n, llvm::SmallVectorImpl<expr::Expr> &kids) {
            // a sum's summands in one order (by node id): the offset
            // of the premise and of the index are then one node
            if (expr::isOpX<expr::BADD>(n)) {
              std::sort(kids.begin(), kids.end(),
                        [](const expr::Expr &a, const expr::Expr &b) {
                          return a->getId() < b->getId();
                        });
              return sem.efac().mkNary(n->op(), kids.begin(), kids.end());
            }
            if (!expr::isOpX<expr::SELECT>(n))
              return expr::ackermann_detail::withKids(n, kids);
            unsigned wv = ack.lowBits().width(expr::Expr(n));
            auto it = narrowFree.find(n);
            if (it == narrowFree.end())
              it =
                  narrowFree
                      .emplace(n, expr::op::bv::bvConst(
                                      expr::mkTerm<std::string>(
                                          "narrow.read." +
                                              std::to_string(narrowFree.size()),
                                          sem.efac()),
                                      wv))
                      .first;
            return it->second;
          });
    }
    // syntactic first: a premise conjunct bvule(S, c) with c < 2^k over
    // the same (canonical) S is the bound itself (the in-bounds
    // condition of a load at base + S, A-INB's `off <= size - units`);
    // z3's incremental solver bit-blasts S instead of seeing it
    // (through ites of one condition on both sides: a pointer phi's
    // offset under the ite of its leaves' conditions)
    expr::mpz_class kmax = (expr::mpz_class(1UL) << site.k);
    std::function<bool(expr::ENode *, expr::ENode *)> bounds =
        [&](expr::ENode *sv, expr::ENode *pv) -> bool {
      if (expr::isOpX<expr::AND>(pv)) {
        for (size_t q = 0; q < pv->arity(); ++q)
          if (bounds(sv, pv->arg(q)))
            return true;
        return false;
      }
      if (expr::isOpX<expr::BULE>(pv) && pv->arg(0) == sv &&
          expr::op::bv::isBvNum(expr::Expr(pv->arg(1))))
        return expr::ackermann_detail::reducedValue(expr::Expr(pv->arg(1))) <
               kmax;
      if (expr::isOpX<expr::ITE>(sv) && expr::isOpX<expr::ITE>(pv) &&
          sv->arg(0) == pv->arg(0))
        return bounds(sv->arg(1), pv->arg(1)) && bounds(sv->arg(2), pv->arg(2));
      return false;
    };
    bool syntactic = false;
    if (expr::isOpX<expr::AND>(ob) && ob->arity() >= 2) {
      expr::Expr last(ob->arg(ob->arity() - 1)); // !(S <u 2^k)
      if (expr::isOpX<expr::NEG>(last) && expr::isOpX<expr::BULT>(last->arg(0)))
        for (size_t q = 0; q + 1 < ob->arity() && !syntactic; ++q)
          syntactic = bounds(last->arg(0)->arg(0), ob->arg(q));
    }
    if (syntactic) {
      ++r.valid;
      ++r.syntactic;
      continue;
    }
    bool added = cs->add(ob);
    solver::SolverResult res =
        added ? cs->check() : solver::SolverResult::UNKNOWN;
    bool rlimitHit =
        added && res == solver::SolverResult::UNKNOWN && limitHit(*cs);
    if (res == solver::SolverResult::SAT) {
      std::unique_ptr<solver::Solver> cc = makeSolver();
      if (!cc) {
        // the obligation has a model with free reads: not known valid
        r.complete = false;
        return r;
      }
      bool cadded = cc->add(concrete);
      res = cadded ? cc->check() : solver::SolverResult::UNKNOWN;
      rlimitHit =
          cadded && res == solver::SolverResult::UNKNOWN && limitHit(*cc);
    }
    if (res == solver::SolverResult::UNSAT) {
      ++r.valid;
    } else if (res == solver::SolverResult::SAT) {
      ++r.invalid;
      os << "narrow-check-invalid: index="
         << expr::RewriteTrail::text(site.key, 300) << " k=" << site.k << "\n";
    } else {
      ++r.unknown;
      os << "narrow-check-unknown: index="
         << expr::RewriteTrail::text(site.key, 300)
         << (rlimitHit ? " reason=rlimit" : "") << "\n";
    }
  }
  os << "narrow-check: indices=" << r.narrowed
     << " checked=" << (r.valid + r.invalid + r.unknown) << " valid=" << r.valid
     << " invalid=" << r.invalid << " unknown=" << r.unknown
     << " unexpressible=" << r.unexpressible
     << " not-narrowed=" << r.notNarrowed << " syntactic=" << r.syntactic
     << "\n";
  return r;
}

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_NARROWCHECK_H
