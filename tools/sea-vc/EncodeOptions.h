// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- EncodeOptions.h - sea-vc's encode options ----------------*- C++ -*-===//
//
// The shape of the VC, and its simplification without SeaM. The cl::opt
// objects of the help page `encode`: they register themselves, so --help and
// --help-page list them.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_ENCODEOPTIONS_H
#define SEA_VC_TOOL_ENCODEOPTIONS_H

#include "OptionFiles.h"
#include "sea/Expr/CanonicalSums.hh"
#include "sea/Expr/Smt/SolverFactory.h"
#include "sea/Support/HelpPages.h"
#include "sea/VC/FoldTopEqs.h"
#include "sea/VC/VCGen.h"

#include "llvm/Support/CommandLine.h"

#include <string>

namespace sea::vcrun {

/// --vc-defs
enum class VcDefs { Inline, Nest, Eq, Hidden };
/// --vc-canonical-sums-neg
enum class CanonNeg { Bvnot, Sub, Auto };

struct EncodeOptions {
  /// the help category (and page) of the options below
  llvm::cl::OptionCategory &category;

  llvm::cl::opt<sea::JoinEncoding> join{
      "vc-join",
      llvm::cl::desc("How joins define block arguments; default ite"),
      llvm::cl::values(clEnumValN(sea::JoinEncoding::Ite, "ite",
                                  "ite over the incoming edges (default)"),
                       clEnumValN(sea::JoinEncoding::Eq, "eq",
                                  "fresh constant, guarded equality per edge")),
      llvm::cl::init(sea::JoinEncoding::Ite),
      llvm::cl::cat(category),
      sea::helpPageOnly};

  llvm::cl::opt<bool> joinCases{
      "vc-join-cases",
      llvm::cl::desc("Experimental: build ite joins as cases terms (same "
                     "query); default off"),
      llvm::cl::init(false), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<bool> casesReorder{
      "vc-cases-reorder",
      llvm::cl::desc("Experimental, needs --vc-join-cases: merge "
                     "equal-value pairs; default off"),
      llvm::cl::init(false), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<bool> casesDropDefault{
      "vc-cases-drop-default",
      llvm::cl::desc("Experimental, needs --vc-join-cases: drop "
                     "default-value pairs; default off"),
      llvm::cl::init(false), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<VcDefs> defs{
      "vc-defs",
      llvm::cl::desc(
          "Named address sums after Ackermann; default inline (no names)"),
      llvm::cl::values(
          clEnumValN(VcDefs::Inline, "inline",
                     "no names: the flat sums (default; not tuned)"),
          clEnumValN(VcDefs::Nest, "nest",
                     "no names: each shared sum is one node, its "
                     "parent's sum plus the rest (z3's simplifier "
                     "flattens it again)"),
          clEnumValN(VcDefs::Eq, "eq",
                     "names defined by top-level equations (a solver's "
                     "variable elimination may substitute them back)"),
          clEnumValN(VcDefs::Hidden, "hidden",
                     "names defined by two bvule atoms each, no "
                     "top-level equation")),
      llvm::cl::init(VcDefs::Inline),
      llvm::cl::cat(category),
      sea::helpPageOnly};

  llvm::cl::opt<bool> typecheck{
      "vc-typecheck",
      llvm::cl::desc("Type-check the query before the solver (error "
                     "vc.ill-typed); default on"),
      llvm::cl::init(true), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<bool> typecheckPlant{
      "vc-typecheck-plant", llvm::cl::Hidden,
      llvm::cl::desc("Test only: conjoin an ill-typed term to the query"),
      llvm::cl::init(false), llvm::cl::cat(category)};

  llvm::cl::opt<bool> simplify{
      "simplify",
      llvm::cl::desc(
          "Normalize every VC term (BvRules); default off, on under --seam"),
      llvm::cl::init(false), sea::helpMain, llvm::cl::cat(category)};

  llvm::cl::opt<bool> simplifyArrays{
      "simplify-arrays",
      llvm::cl::desc(
          "With --simplify (no --seam): the flat array rules, select / "
          "store / const-array as the SMT-LIB array theory, premise-free: "
          "every read walked down to a read of a base array "
          "(docs/design/RewriteLog.md \"Arrays\"); default off"),
      llvm::cl::init(false), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<bool> simplifyAckermann{
      "simplify-ackermann",
      llvm::cl::desc(
          "With --simplify-arrays: after the pass, replace every base "
          "array that is only read by its reads, one fresh constant per "
          "cell and a consistency lemma per pair of cells the index "
          "decision leaves open (equisatisfiable; the step `ack` of "
          "--rewrite-log, docs/design/ArrayAckermann.md); default off"),
      llvm::cl::init(false), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<bool> simplifyFixpointCheck{
      "simplify-fixpoint-check",
      llvm::cl::desc(
          "With --simplify: rewrite the simplified query again with a "
          "fresh rewriter and report whether it is a fixpoint "
          "(simplify.fixpoint, simplify.fixpoint-firings: the rule calls "
          "that changed a term; simplify.fixpoint-counters: the second "
          "pass's nonzero counters); needs --simplify; default off"),
      llvm::cl::init(false), llvm::cl::cat(category), llvm::cl::Hidden};

  llvm::cl::opt<bool> foldTopEqs{
      "vc-fold-top-eqs",
      llvm::cl::desc("Fold top-level facts; default on with --simplify "
                     "(and --seam)"),
      llvm::cl::init(false), llvm::cl::cat(category)};

  llvm::cl::opt<bool> foldTopEqsNoBaseSkip{
      "x-fold-top-eqs-no-base-skip", llvm::cl::Hidden,
      llvm::cl::desc(
          "Test only: the fold also substitutes facts that mention an object"),
      llvm::cl::init(false), llvm::cl::cat(category)};

  llvm::cl::opt<sea::ConcatIte> foldConcatIte{
      "vc-fold-concat-ite",
      llvm::cl::desc("With the fold: concat-ite hoist; default numeral"),
      llvm::cl::values(
          clEnumValN(sea::ConcatIte::Off, "off", "no hoist"),
          clEnumValN(sea::ConcatIte::Numeral, "numeral",
                     "only when every leaf is a concat of numerals and "
                     "it makes no more ites than the parts have "
                     "(default)"),
          clEnumValN(sea::ConcatIte::All, "all",
                     "wherever it applies (leaves of any kind)")),
      llvm::cl::init(sea::ConcatIte::Numeral),
      llvm::cl::cat(category),
      sea::helpPageOnly};

  llvm::cl::opt<bool> canonicalSums{
      "vc-canonical-sums",
      llvm::cl::desc("Canonical linear forms of the query sums; "
                     "default off; not with --vc-defs"),
      llvm::cl::init(false), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<CanonNeg> canonicalSumsNeg{
      "vc-canonical-sums-neg",
      llvm::cl::desc(
          "With --vc-canonical-sums: negative leaves; default bvnot"),
      llvm::cl::values(
          clEnumValN(CanonNeg::Bvnot, "bvnot",
                     "(P + ~N) + (c+1): one adder chain (default; not "
                     "tuned)"),
          clEnumValN(CanonNeg::Sub, "sub",
                     "(P + c) - N: the subtraction kept, for a "
                     "solver's polynomial view of sums"),
          clEnumValN(CanonNeg::Auto, "auto",
                     "by the solver the query goes to (--solver; also "
                     "for --smt2): sub for Yices, bvnot for z3 and "
                     "Bitwuzla")),
      llvm::cl::init(CanonNeg::Bvnot),
      llvm::cl::cat(category),
      sea::helpPageOnly};

  llvm::cl::opt<expr::CanonicalSums::EqForm> canonicalSumsEq{
      "vc-canonical-sums-eq",
      llvm::cl::desc(
          "With --vc-canonical-sums: balanced equalities; default balance"),
      llvm::cl::values(
          clEnumValN(expr::CanonicalSums::EqForm::Balance, "balance",
                     "every one (default; not tuned)"),
          clEnumValN(expr::CanonicalSums::EqForm::Unshared, "unshared",
                     "only one with a side that is a sum used once in "
                     "the query (no other use): an equality of shared "
                     "sums keeps its canonical sides"),
          clEnumValN(expr::CanonicalSums::EqForm::Keep, "keep",
                     "none: each side's sum canonical on its own")),
      llvm::cl::init(expr::CanonicalSums::EqForm::Balance),
      llvm::cl::cat(category),
      sea::helpPageOnly};

  llvm::cl::opt<expr::CanonicalSums::InnerForm> canonicalSumsInner{
      "vc-canonical-sums-inner",
      llvm::cl::desc("With --vc-canonical-sums: inner sums; default flatten"),
      llvm::cl::values(
          clEnumValN(expr::CanonicalSums::InnerForm::Flatten, "flatten",
                     "merged into its parent's form: one flat form per "
                     "maximal sum (default; not tuned)"),
          clEnumValN(expr::CanonicalSums::InnerForm::SharedLeaf, "shared-leaf",
                     "a sum used more than once in the query is "
                     "canonical on its own, one node, and a leaf of "
                     "its parents")),
      llvm::cl::init(expr::CanonicalSums::InnerForm::Flatten),
      llvm::cl::cat(category),
      sea::helpPageOnly};

  llvm::cl::opt<bool> solverNarySums{
      "solver-nary-sums",
      llvm::cl::desc(
          "Give the solvers n-ary add/mul/and/or/xor terms; default off"),
      llvm::cl::init(false), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<std::string> modelTrailOut{
      "model-trail-out",
      llvm::cl::desc(
          "With the fold: write the model trail (JSON lines) to this file"),
      llvm::cl::value_desc("file"),
      llvm::cl::cat(category),
      sea::helpPageOnly,
      writesFile};

  llvm::cl::opt<bool> modelTrailPlantSkip{
      "x-model-trail-plant-skip", llvm::cl::Hidden,
      llvm::cl::desc(
          "Test only: the model is not extended by the fold's trail"),
      llvm::cl::init(false), llvm::cl::cat(category)};

  /// --vc-canonical-sums-neg, auto resolved by \p backend, the solver of the
  /// query
  expr::CanonicalSums::NegForm negForm(solver::Backend backend) const {
    using NF = expr::CanonicalSums::NegForm;
    switch (canonicalSumsNeg) {
    case CanonNeg::Sub:
      return NF::Sub;
    case CanonNeg::Auto:
      return backend == solver::Backend::Yices ? NF::Sub : NF::Bvnot;
    case CanonNeg::Bvnot:
      break;
    }
    return NF::Bvnot;
  }
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_ENCODEOPTIONS_H
