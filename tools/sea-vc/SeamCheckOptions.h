// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- SeamCheckOptions.h - sea-vc's SeaM check options ---------*- C++ -*-===//
//
// The checks of SeaM's work inside the run: --seam-check (each rewrite),
// --words-check (the words boundary), --eq-audit (the equalities left). The
// cl::opt objects of the help page `seam`: they register themselves, so --help
// and --help-page list them.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_SEAMCHECKOPTIONS_H
#define SEA_VC_TOOL_SEAMCHECKOPTIONS_H

#include "sea/Support/HelpPages.h"

#include "llvm/ADT/StringRef.h"
#include "llvm/Support/CommandLine.h"

#include <cstdint>
#include <string>

namespace sea::vcrun {

struct SeamCheckOptions {
  /// the help category (and page) of the options below
  llvm::cl::OptionCategory &category;

  llvm::cl::opt<std::string> check{
      "seam-check",
      llvm::cl::desc("Check every (or N) rewrite firing; exit 5 if one is "
                     "invalid; default off"),
      llvm::cl::ValueOptional, llvm::cl::value_desc("N"),
      llvm::cl::cat(category)};

  llvm::cl::opt<unsigned> timeout{
      "seam-check-timeout",
      llvm::cl::desc("Seconds per --seam-check query; default 10"),
      llvm::cl::init(10), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<uint64_t> rlimit{
      "seam-check-rlimit",
      llvm::cl::desc("z3 rlimit per --seam-check query; 0 (default): none"),
      llvm::cl::init(0),
      llvm::cl::value_desc("n"),
      llvm::cl::cat(category),
      sea::helpPageOnly};

  llvm::cl::opt<bool> cost{
      "seam-check-cost",
      llvm::cl::desc("--seam-check: a cost line per checked firing"),
      llvm::cl::init(false), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<std::string> plantBug{
      "seam-plant-bug",
      llvm::cl::desc(
          "Test only: make one rule wrong (sub.const, row.store-hit)"),
      llvm::cl::Hidden, llvm::cl::cat(category)};

  llvm::cl::opt<unsigned> ruleLimit{
      "seam-rule-limit",
      llvm::cl::desc(
          "Test only: stop each rewrite after this many rule calls; 0: none"),
      llvm::cl::init(0), llvm::cl::Hidden, llvm::cl::cat(category)};

  llvm::cl::opt<bool> wordsCheck{
      "words-check",
      llvm::cl::desc("With --seam-words: check word vs byte query (exit 2 "
                     "if they differ); default off"),
      llvm::cl::init(false), llvm::cl::cat(category)};

  llvm::cl::opt<unsigned> wordsTimeout{
      "words-check-timeout",
      llvm::cl::desc("Seconds for --words-check; default 60"),
      llvm::cl::init(60), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<uint64_t> wordsRlimit{
      "words-check-rlimit",
      llvm::cl::desc("z3 rlimit for --words-check; 0 (default): none"),
      llvm::cl::init(0),
      llvm::cl::value_desc("n"),
      llvm::cl::cat(category),
      sea::helpPageOnly};

  llvm::cl::opt<std::string> eqAudit{
      "eq-audit",
      llvm::cl::desc("With --seam: classify undecided equalities (N per "
                     "source); default off"),
      llvm::cl::ValueOptional, llvm::cl::value_desc("N"),
      llvm::cl::cat(category)};

  llvm::cl::opt<unsigned> eqAuditTimeout{
      "eq-audit-timeout",
      llvm::cl::desc("Seconds per --eq-audit check; default 5"),
      llvm::cl::init(5), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<uint64_t> eqAuditRlimit{
      "eq-audit-rlimit",
      llvm::cl::desc("z3 rlimit per --eq-audit check; 0 (default): none"),
      llvm::cl::init(0),
      llvm::cl::value_desc("n"),
      llvm::cl::cat(category),
      sea::helpPageOnly};

  llvm::cl::opt<unsigned> eqAuditShapes{
      "eq-audit-shapes",
      llvm::cl::desc("--eq-audit: shapes printed per level; default 8"),
      llvm::cl::init(8), llvm::cl::cat(category), sea::helpPageOnly};

  bool checkOn() const { return check.getNumOccurrences() > 0; }
  bool auditOn() const { return eqAudit.getNumOccurrences() > 0; }
  /// N of --seam-check=N or --eq-audit=N in \p sample, which keeps its value
  /// without one; false if it is not a number.
  static bool parseSample(const llvm::cl::opt<std::string> &option,
                          unsigned &sample) {
    return option.empty() || !llvm::StringRef(option).getAsInteger(10, sample);
  }
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_SEAMCHECKOPTIONS_H
