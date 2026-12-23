// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- UnrollOptions.h - sea-vc's unroll options ----------------*- C++ -*-===//
//
// Loops: unrolling, the check of its cuts, summaries. The cl::opt objects of
// the help page `unroll`: they register themselves, so --help and --help-page
// list them.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_UNROLLOPTIONS_H
#define SEA_VC_TOOL_UNROLLOPTIONS_H

#include "OptionFiles.h"
#include "sea/Support/HelpPages.h"

#include "llvm/Support/CommandLine.h"

#include <string>

namespace sea::vcrun {

struct UnrollOptions {
  /// the help category (and page) of the options below
  llvm::cl::OptionCategory &category;

  llvm::cl::opt<unsigned> bound{
      "unroll",
      llvm::cl::desc("With --lower: unroll loops to k head executions "
                     "(loops need it); default none"),
      llvm::cl::value_desc("k"),
      llvm::cl::init(0),
      sea::helpMain,
      llvm::cl::cat(category)};

  llvm::cl::list<std::string> at{
      "unroll-at",
      llvm::cl::desc("With --unroll: bound of one loop, <head id>=<k> "
                     "(repeatable); default none"),
      llvm::cl::value_desc("head=k"), llvm::cl::cat(category)};

  llvm::cl::opt<std::string> boundsFile{
      "unroll-bounds",
      llvm::cl::desc(
          "With --unroll: per-loop bounds from a loops file; default none"),
      llvm::cl::value_desc("file"), llvm::cl::cat(category), readsFile};

  llvm::cl::opt<std::string> loopsOut{
      "unroll-loops-out",
      llvm::cl::desc("Write the loops file (heads, bounds; reached cuts "
                     "after a cut check); default none"),
      llvm::cl::value_desc("file"), llvm::cl::cat(category), writesFile};

  llvm::cl::opt<bool> checkCuts{
      "unroll-check-cuts",
      llvm::cl::desc("With --unroll: after unsat, is a cut reachable? "
                     "(exit 9 if so); default off"),
      llvm::cl::init(false), llvm::cl::cat(category)};

  llvm::cl::opt<bool> summarizeLoops{
      "summarize-loops",
      llvm::cl::desc("With --lower: summarized loops become their "
                     "obligations; default off"),
      llvm::cl::init(false), llvm::cl::cat(category)};

  llvm::cl::list<std::string> cutQueryArgs{
      "x-cut-query-arg", llvm::cl::Hidden,
      llvm::cl::desc("Test only: an option for the cut query's job only"),
      llvm::cl::cat(category)};

  llvm::cl::opt<unsigned> cutQueryFromRound{
      "x-cut-query-from-round", llvm::cl::Hidden,
      llvm::cl::desc("Test only: --x-cut-query-arg from this round; "
                     "default 0 (every round)"),
      llvm::cl::init(0), llvm::cl::cat(category)};

  llvm::cl::opt<std::string> diagKindPrefix{
      "x-diag-kind-prefix", llvm::cl::Hidden,
      llvm::cl::desc(
          "Internal: prefix every diagnostic kind (the cut query's job)"),
      llvm::cl::cat(category)};
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_UNROLLOPTIONS_H
