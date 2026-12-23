// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- ReachOptions.h - sea-vc's reach options ------------------*- C++ -*-===//
//
// --reach (lib/VC/Reach.cpp): reachability of check sites or blocks, not the
// safety query. The cl::opt objects of the help page `reach`: they register
// themselves, so --help and --help-page list them.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_REACHOPTIONS_H
#define SEA_VC_TOOL_REACHOPTIONS_H

#include "OptionFiles.h"
#include "sea/Interp/ReachTargets.h"
#include "sea/Support/HelpPages.h"
#include "sea/VC/Reach.h"

#include "llvm/Support/CommandLine.h"

#include <cstdint>
#include <string>

namespace sea::vcrun {

struct ReachOptions {
  /// the help category (and page) of the options below
  llvm::cl::OptionCategory &category;

  llvm::cl::opt<std::string> reach{
      "reach",
      llvm::cl::desc(
          "Is each target reached, earlier assumes holding? Kinds: "
          "checks, blocks, failures, covers, all (alone: checks,covers); "
          "default off"),
      llvm::cl::init(""),
      llvm::cl::ValueOptional,
      llvm::cl::value_desc("kinds"),
      sea::helpMain,
      llvm::cl::cat(category)};

  llvm::cl::opt<bool> failures{
      "reach-failures",
      llvm::cl::desc("With --reach: each tagged assert's failure is a "
                     "target too; default off"),
      llvm::cl::init(false), llvm::cl::cat(category)};

  llvm::cl::list<std::string> only{
      "reach-only",
      llvm::cl::desc("With --reach: only the targets a selector matches "
                     "(repeatable; name=, at=, inlined-at=, site=, id=)"),
      llvm::cl::value_desc("selector"), llvm::cl::cat(category)};

  llvm::cl::opt<uint64_t> rlimit{
      "reach-rlimit",
      llvm::cl::desc("z3 rlimit per reach query; 0 (default): none"),
      llvm::cl::init(0), llvm::cl::value_desc("n"), llvm::cl::cat(category)};

  llvm::cl::opt<bool> query{
      "reach-query",
      llvm::cl::desc("=false: no reach query (runs only); default true"),
      llvm::cl::init(true), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<bool> incremental{
      "reach-incremental",
      llvm::cl::desc(
          "One solver for all reach queries; default on unless corpus / fuzz"),
      llvm::cl::init(true), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<sea::ReachOrder> order{
      "reach-order",
      llvm::cl::desc("Order of reach queries: deepest (default) or program"),
      llvm::cl::init(sea::ReachOrder::Deepest),
      llvm::cl::values(
          clEnumValN(sea::ReachOrder::Program, "program", "program order"),
          clEnumValN(sea::ReachOrder::Deepest, "deepest",
                     "reverse program order (default): a model's run "
                     "passes through the targets before its own")),
      llvm::cl::cat(category),
      sea::helpPageOnly};

  llvm::cl::opt<bool> modelRuns{
      "reach-model-runs",
      llvm::cl::desc("A reachable target's replay decides the targets "
                     "it reaches; default on"),
      llvm::cl::init(true), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<std::string> witness{
      "reach-witness",
      llvm::cl::desc("Write each reachable target's inputs to "
                     "<dir>/reach-<k>.txt; default none"),
      llvm::cl::value_desc("dir"), llvm::cl::cat(category), writesFile};

  // concrete runs first (lib/VC/Reach.cpp, runReachRuns): the targets runs
  // reach are not queried
  llvm::cl::list<std::string> corpus{
      "reach-corpus",
      llvm::cl::desc(
          "Run these input files before the reach queries; default none"),
      llvm::cl::value_desc("dir|file"),
      llvm::cl::CommaSeparated,
      llvm::cl::cat(category),
      readsFile};

  llvm::cl::opt<uint64_t> fuzz{
      "reach-fuzz",
      llvm::cl::desc("N fuzz trials before the reach queries; default 0"),
      llvm::cl::init(0), llvm::cl::value_desc("N"), llvm::cl::cat(category)};

  llvm::cl::opt<uint64_t> seed{
      "reach-seed",
      llvm::cl::desc("Seed of --reach-fuzz; default 0"),
      llvm::cl::init(0),
      llvm::cl::value_desc("n"),
      llvm::cl::cat(category),
      sea::helpPageOnly};

  llvm::cl::opt<std::string> programs{
      "reach-programs",
      llvm::cl::desc("Write R_T per target to <dir>/reach-<k>.mlir and exit; "
                     "default none"),
      llvm::cl::value_desc("dir"), llvm::cl::cat(category), writesFile};

  llvm::cl::opt<bool> keepSites{
      "reach-keep-sites",
      llvm::cl::desc("With --reach: keep checks of constant true as targets"),
      llvm::cl::init(false), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<bool> foldFacts{
      "reach-fold-facts",
      llvm::cl::desc(
          "With --reach --lower: run assume-fold and prune-edges; default off"),
      llvm::cl::init(false), llvm::cl::cat(category)};

  // TEST ONLY: plant a fault to exercise --reach's checks of its answers
  // (skip-assumes: the reach query without the assume facts; block-last: the
  // last target's guard forced false; mismatch: one mismatch per replay)
  llvm::cl::opt<std::string> plant{
      "x-reach-plant", llvm::cl::Hidden, llvm::cl::init(""),
      llvm::cl::desc("Test only: plant a fault in --reach (skip-assumes, "
                     "block-last, mismatch)"),
      llvm::cl::cat(category)};

  /// a reach run: --reach is given, and not off
  bool on() const { return reach.getNumOccurrences() && reach != "off"; }
  /// The kinds of a reach run (none when it is off), with --reach-failures;
  /// false, and \p error, if --reach names something else.
  bool parseKinds(sea::ReachKinds &kinds, std::string &error) const {
    kinds = {};
    if (!on())
      return true;
    if (reach.empty())
      kinds.checks = kinds.covers = true;
    else if (!sea::parseReachKinds(reach, kinds, error))
      return false;
    kinds.failures |= failures;
    return true;
  }
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_REACHOPTIONS_H
