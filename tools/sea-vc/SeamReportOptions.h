// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- SeamReportOptions.h - sea-vc's SeaM report options -------*- C++ -*-===//
//
// What SeaM and --simplify report: counters, the trail of rewrites, the
// rewrite log. The cl::opt objects of the help page `seam`: they register
// themselves, so --help and --help-page list them.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_SEAMREPORTOPTIONS_H
#define SEA_VC_TOOL_SEAMREPORTOPTIONS_H

#include "OptionFiles.h"
#include "sea/Support/HelpPages.h"

#include "llvm/Support/CommandLine.h"

#include <string>

namespace sea::vcrun {

struct SeamReportOptions {
  /// the help category (and page) of the options below
  llvm::cl::OptionCategory &category;

  llvm::cl::opt<bool> stats{
      "seam-stats",
      llvm::cl::desc("With --seam or --simplify: print the "
                     "rewriter's counters; default off"),
      llvm::cl::init(false), llvm::cl::cat(category)};

  llvm::cl::opt<std::string> trail{
      "seam-trail",
      llvm::cl::desc("With --seam or --simplify: write the rule trail to "
                     "this file; default none"),
      llvm::cl::value_desc("file"), llvm::cl::cat(category), writesFile};

  llvm::cl::opt<bool> trailText{
      "seam-trail-text",
      llvm::cl::desc(
          "With --seam-trail: also the lhs / rhs terms of each firing"),
      llvm::cl::init(false),
      llvm::cl::cat(category),
      sea::helpPageOnly,
      writesFile};

  llvm::cl::list<std::string> trace{
      "seam-trace",
      llvm::cl::desc(
          "With --seam or --simplify: print these rules' firings to stderr"),
      llvm::cl::CommaSeparated,
      llvm::cl::value_desc("rule,..."),
      llvm::cl::cat(category),
      sea::helpPageOnly};

  llvm::cl::opt<std::string> rewriteLog{
      "rewrite-log",
      llvm::cl::desc(
          "With --simplify (no --seam): write the rewrite of the final "
          "pass as an arena certificate log, <p>.in.terms, <p>.out.terms "
          "and <p>.log (docs/design/RewriteLog.md); default none"),
      llvm::cl::value_desc("prefix"),
      llvm::cl::cat(category),
      sea::helpPageOnly,
      writesFile};

  llvm::cl::opt<bool> rewriteLogArrays{
      "rewrite-log-arrays",
      llvm::cl::desc(
          "With --rewrite-log: select, store and const-array of "
          "bit-vector arrays in the arrays layer (log layer "
          "\"arrays\", docs/design/RewriteLog.md \"Arrays\"), not as "
          "foreign apps; default off"),
      llvm::cl::init(false),
      llvm::cl::cat(category),
      sea::helpPageOnly,
      writesFile};
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_SEAMREPORTOPTIONS_H
