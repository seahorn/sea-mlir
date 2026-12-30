// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- SlowOptions.h - sea-vc's query report options ------------*- C++ -*-===//
//
// Reports on the size and shape of the query, and the experiments with the
// arena rewriter (--x-arena-*). The cl::opt objects of the help page `slow`:
// they register themselves, so --help and --help-page list them.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_SLOWOPTIONS_H
#define SEA_VC_TOOL_SLOWOPTIONS_H

#include "OptionFiles.h"
#include "sea/Expr/Arena/DagScheduler.hh"
#include "sea/Support/HelpPages.h"

#include "llvm/Support/CommandLine.h"

#include <string>

namespace sea::vcrun {

struct SlowOptions {
  /// the help category (and page) of the options below
  llvm::cl::OptionCategory &category;

  llvm::cl::opt<bool> dagStats{
      "dag-stats",
      llvm::cl::desc(
          "Print the query's DAG size and nodes per operator; default off"),
      llvm::cl::init(false), llvm::cl::cat(category)};

  llvm::cl::opt<bool> arithStats{
      "arith-stats",
      llvm::cl::desc("Print mul / div / rem of the query by operator, "
                     "width, location; default off"),
      llvm::cl::init(false), llvm::cl::cat(category)};

  llvm::cl::opt<bool> iteStats{
      "ite-stats",
      llvm::cl::desc("Report ite-tree values and non-ground "
                     "loads per location; default off"),
      llvm::cl::init(false), llvm::cl::cat(category)};

  llvm::cl::opt<unsigned> iteStatsMax{
      "ite-stats-max",
      llvm::cl::desc("--ite-stats: lines per kind; default 40 (0: all)"),
      llvm::cl::init(40), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<unsigned> rewriteBench{
      "x-rewrite-bench", llvm::cl::Hidden,
      llvm::cl::desc("Measurement only: rewrite the query N times with "
                     "the --simplify rules (rwbench.*)"),
      llvm::cl::cat(category), llvm::cl::init(0)};

  llvm::cl::opt<bool> arenaCompare{
      "x-arena-compare", llvm::cl::Hidden,
      llvm::cl::desc("Measurement only: the arena BV slice against the "
                     "--simplify rewriter (arena.*)"),
      llvm::cl::cat(category), llvm::cl::init(false)};

  llvm::cl::opt<std::string> arenaPolicy{
      "x-arena-policy", llvm::cl::Hidden,
      llvm::cl::desc(
          "With --x-arena-compare: policy port (default), dag or reject"),
      llvm::cl::cat(category), llvm::cl::init("port")};

  llvm::cl::opt<bool> arenaNoRevisit{
      "x-arena-no-revisit", llvm::cl::Hidden,
      llvm::cl::desc("With --x-arena-compare: no wake of rejected candidates "
                     "on new nodes"),
      llvm::cl::cat(category), llvm::cl::init(false)};

  llvm::cl::opt<bool> arenaNoFanoutRevisit{
      "x-arena-no-fanout-revisit", llvm::cl::Hidden,
      llvm::cl::desc("With --x-arena-compare: no wake of rejected "
                     "candidates on fanout changes"),
      llvm::cl::cat(category), llvm::cl::init(false)};

  llvm::cl::opt<bool> arenaNoLookahead{
      "x-arena-no-lookahead", llvm::cl::Hidden,
      llvm::cl::desc("With --x-arena-compare: cost every step alone"),
      llvm::cl::cat(category), llvm::cl::init(false)};

  llvm::cl::opt<bool> arenaNoGroupFixpoint{
      "x-arena-no-group-fixpoint", llvm::cl::Hidden,
      llvm::cl::desc("With --x-arena-compare: normalize everything after each "
                     "group phase, not only after the last"),
      llvm::cl::cat(category), llvm::cl::init(false)};

  llvm::cl::opt<unsigned> arenaDefer{
      "x-arena-defer", llvm::cl::Hidden,
      llvm::cl::desc("With --x-arena-compare: AC chains flattened at their "
                     "top, 0 off, 1 and / or, 2 all (dag's default)"),
      llvm::cl::cat(category), llvm::cl::init(expr::arena::rw::kDefaultDefer)};

  llvm::cl::opt<std::string> arenaTies{
      "x-arena-ties", llvm::cl::Hidden,
      llvm::cl::desc("With --x-arena-policy=dag: tie order id, term or walk"),
      llvm::cl::cat(category),
      llvm::cl::init(expr::arena::rw::tiesName(expr::arena::rw::kDefaultTies))};

  llvm::cl::opt<std::string> arenaLog{
      "x-arena-log",
      llvm::cl::Hidden,
      llvm::cl::desc(
          "With --x-arena-compare: write the certificate log (<prefix>.*)"),
      llvm::cl::value_desc("prefix"),
      llvm::cl::cat(category),
      llvm::cl::init(""),
      writesFile};

  llvm::cl::opt<std::string> arenaDumps{
      "x-arena-dumps",
      llvm::cl::Hidden,
      llvm::cl::desc(
          "With --x-arena-log: query files, terms (default) and / or smt2"),
      llvm::cl::cat(category),
      llvm::cl::init("terms"),
      writesFile};

  llvm::cl::opt<bool> arenaLogInputRef{
      "x-arena-log-input-ref",
      llvm::cl::Hidden,
      llvm::cl::desc("With --x-arena-log: name the input terms file instead of "
                     "defining it"),
      llvm::cl::cat(category),
      llvm::cl::init(false),
      writesFile};
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_SLOWOPTIONS_H
