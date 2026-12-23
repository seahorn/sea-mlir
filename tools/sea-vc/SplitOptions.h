// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- SplitOptions.h - sea-vc's split options ------------------*- C++ -*-===//
//
// Case splitting of the VC (sea/VC/Split.h, docs/design/Split.md). The cl::opt
// objects of the help page `split`: they register themselves, so --help and
// --help-page list them.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_SPLITOPTIONS_H
#define SEA_VC_TOOL_SPLITOPTIONS_H

#include "OptionFiles.h"
#include "sea/Support/HelpPages.h"

#include "llvm/Support/CommandLine.h"

#include <cstdint>
#include <string>

namespace sea::vcrun {

struct SplitOptions {
  /// the help category (and page) of the options below
  llvm::cl::OptionCategory &category;

  llvm::cl::list<std::string> values{
      "split", llvm::cl::CommaSeparated,
      llvm::cl::desc("Split the VC on an i1 value or block guard (VC name or "
                     "@file:line); default none"),
      llvm::cl::value_desc("selector"), llvm::cl::cat(category)};

  llvm::cl::list<std::string> leaves{
      "split-leaves", llvm::cl::CommaSeparated,
      llvm::cl::desc("Split the VC on the leaves of an ite-valued address "
                     "or integer; default none"),
      llvm::cl::value_desc("selector"), llvm::cl::cat(category)};

  llvm::cl::opt<bool> pick{
      "split-auto",
      llvm::cl::desc("With --seam: pick the address to split on, then split "
                     "on its leaves; default off"),
      llvm::cl::init(false), llvm::cl::cat(category)};

  llvm::cl::opt<bool> candidates{
      "split-candidates",
      llvm::cl::desc(
          "With --seam: list split targets and exit (no solver); default off"),
      llvm::cl::init(false), llvm::cl::cat(category)};

  llvm::cl::opt<unsigned> candidatesMax{
      "split-candidates-max",
      llvm::cl::desc("--split-candidates: lines per list; default 20 (0: all)"),
      llvm::cl::init(20), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<unsigned> maxParts{
      "split-max-parts",
      llvm::cl::desc("Most parts of a split; default 64; more is an error"),
      llvm::cl::init(64), llvm::cl::cat(category)};

  llvm::cl::opt<unsigned> maxPaths{
      "split-max-paths",
      llvm::cl::desc("--split-leaves: most paths of an ite tree; default 1024"),
      llvm::cl::init(1024), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<bool> check{
      "split-check",
      llvm::cl::desc(
          "z3 check of each split level; default on (failed: exit 5)"),
      llvm::cl::init(true), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<uint64_t> checkRlimit{
      "split-check-rlimit",
      llvm::cl::desc("z3 rlimit per --split-check query; default 10000000"),
      llvm::cl::init(10000000), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<bool> stopOnSat{
      "split-stop-on-sat",
      llvm::cl::desc("Stop at the first sat part; default off"),
      llvm::cl::init(false), llvm::cl::cat(category)};

  llvm::cl::opt<std::string> plant{
      "x-split-plant", llvm::cl::Hidden,
      llvm::cl::desc("Test only: plant a split construction bug"),
      llvm::cl::cat(category)};

  llvm::cl::opt<std::string> smt2{
      "split-smt2",
      llvm::cl::desc(
          "Write part N's query to <prefix>.part<N>.smt2; default none"),
      llvm::cl::value_desc("prefix"), llvm::cl::cat(category), writesFile};

  /// --split, --split-leaves or --split-auto: the run solves parts
  bool parts() const { return !values.empty() || !leaves.empty() || pick; }
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_SPLITOPTIONS_H
