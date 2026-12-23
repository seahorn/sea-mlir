// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- Smt2Options.h - sea-vc's query output options ------------*- C++ -*-===//
//
// The jobs that print the query, or stop before the solver. The cl::opt
// objects of the help page `smt2`: they register themselves, so --help and
// --help-page list them.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_SMT2OPTIONS_H
#define SEA_VC_TOOL_SMT2OPTIONS_H

#include "sea/Expr/Smt/SolverFactory.h"
#include "sea/Support/HelpPages.h"

#include "llvm/Support/CommandLine.h"

namespace sea::vcrun {

struct Smt2Options {
  /// the help category (and page) of the options below
  llvm::cl::OptionCategory &category;

  llvm::cl::opt<bool> smt2{
      "smt2",
      llvm::cl::desc(
          "Print the query as SMT-LIB and exit (no solver); default off"),
      llvm::cl::init(false), sea::helpMain, llvm::cl::cat(category)};

  llvm::cl::opt<bool> terms{
      "terms",
      llvm::cl::desc("Print the query in the arena term format and exit; "
                     "default off"),
      llvm::cl::cat(category), llvm::cl::init(false)};

  llvm::cl::opt<bool> termsArrays{
      "terms-arrays",
      llvm::cl::desc(
          "With --terms: select, store and const-array of bit-vector "
          "arrays in the arrays layer (`sea-terms 2 bv arrays`, "
          "docs/design/ArenaFormat.md); default off"),
      llvm::cl::cat(category), llvm::cl::init(false), sea::helpPageOnly};

  llvm::cl::opt<sea::solver::Smt2Dialect> dialect{
      "smt2-dialect",
      llvm::cl::desc(
          "SMT-LIB of --smt2 / --split-smt2 / --ack-relax-smt2; default z3"),
      llvm::cl::init(sea::solver::Smt2Dialect::Native),
      llvm::cl::values(
          clEnumValN(
              sea::solver::Smt2Dialect::Native, "z3",
              "z3's query and names (default); non-portable constructs warned"),
          clEnumValN(
              sea::solver::Smt2Dialect::Portable, "portable",
              "z3-only predicates expanded exactly (z3, Yices, Bitwuzla)")),
      llvm::cl::cat(category)};

  llvm::cl::opt<bool> vcgenOnly{
      "vcgen-only",
      llvm::cl::desc("Generate and check the VC, print statistics; no "
                     "solver; default off"),
      llvm::cl::init(false), sea::helpMain, llvm::cl::cat(category)};

  /// --smt2 or --terms: stdout is the query, the statistics go to stderr
  bool queryOut() const { return smt2 || terms; }

  /// --smt2-dialect is that of the files of --split-smt2 or --ack-relax-smt2,
  /// not of the query on stdout.
  bool dialectOfFiles() const {
    return dialect.getNumOccurrences() > 0 && !smt2;
  }
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_SMT2OPTIONS_H
