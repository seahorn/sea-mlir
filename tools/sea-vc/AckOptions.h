// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- AckOptions.h - sea-vc's Ackermann options ----------------*- C++ -*-===//
//
// The options of the Ackermann lowering, as given on the command line: the
// cl::opt objects of the help page `ackermann` (they register themselves, so
// --help and --help-page list them). The conditions on them: OptionRules.h.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_ACKOPTIONS_H
#define SEA_VC_TOOL_ACKOPTIONS_H

#include "OptionFiles.h"
#include "sea/Expr/AckRelax.hh"
#include "sea/Support/HelpPages.h"

#include "llvm/Support/CommandLine.h"

#include <optional>
#include <string>

namespace sea::vcrun {

/// --ackermannize
enum class AckMode { Auto, On, Off };
/// --ack-relax-mode
enum class AckRelaxMode { Fresh, Incremental };
/// --ro-arrays
enum class RoArrays { Array, Uf };

struct AckOptions {
  /// the help category (and page) of the options below
  llvm::cl::OptionCategory &category;

  llvm::cl::opt<AckMode> lower{
      "ackermannize",
      llvm::cl::desc("Lower read-only array reads to constants; default auto"),
      llvm::cl::values(
          clEnumValN(
              AckMode::Auto, "auto",
              "on when the query has no store, not with bitwuzla (default)"),
          clEnumValN(AckMode::On, "on",
                     "always (arrays used other than by select are kept)"),
          clEnumValN(AckMode::Off, "off", "never")),
      llvm::cl::init(AckMode::Auto),
      sea::helpMain,
      llvm::cl::cat(category)};

  llvm::cl::opt<RoArrays> roArrays{
      "ro-arrays",
      llvm::cl::desc("Read-only arrays not lowered: array (default) or uf"),
      llvm::cl::values(
          clEnumValN(RoArrays::Array, "array", "arrays (default)"),
          clEnumValN(RoArrays::Uf, "uf", "uninterpreted functions")),
      llvm::cl::init(RoArrays::Array),
      llvm::cl::cat(category),
      sea::helpPageOnly};

  // which pairs of reads get no constraint

  llvm::cl::opt<bool> decider{
      "ack-decider",
      llvm::cl::desc("Ackermann difference decider (exact); default on"),
      llvm::cl::init(true), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<unsigned> deciderLeaves{
      "ack-decider-leaves",
      llvm::cl::desc("--ack-decider: leaves per index node; default 256"),
      llvm::cl::init(256), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<unsigned> deciderLeafPairs{
      "ack-decider-leaf-pairs",
      llvm::cl::desc("--ack-decider: leaf pairs per read pair; default 16384"),
      llvm::cl::init(16384), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<bool> stride{
      "ack-stride",
      llvm::cl::desc("With --seam: Ackermann stride rule "
                     "(trusted GEP promises); default on"),
      llvm::cl::init(true), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<bool> own{
      "ack-own",
      llvm::cl::desc("With --seam: Ackermann ownership drop "
                     "(sat rests on A-INB); default off"),
      llvm::cl::init(false), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<bool> arm{
      "ack-arm",
      llvm::cl::desc("With --seam: Ackermann ARM separation; default off"),
      llvm::cl::init(false), llvm::cl::cat(category), sea::helpPageOnly};

  // --ack-relax: the constraints are added in rounds

  llvm::cl::opt<std::string> relax{
      "ack-relax",
      llvm::cl::desc("Lazy Ackermann constraints (diagnosis), selector (e.g. "
                     "all); default off"),
      llvm::cl::value_desc("selector"), llvm::cl::init(""),
      llvm::cl::cat(category)};

  llvm::cl::opt<unsigned> relaxRounds{
      "ack-relax-rounds",
      llvm::cl::desc(
          "--ack-relax: relaxed solves before the whole query; default 50"),
      llvm::cl::init(50), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<unsigned> relaxTestExpire{
      "ack-relax-test-expire",
      llvm::cl::desc(
          "Test only: --ack-relax budget gone after this many solves"),
      llvm::cl::init(0), llvm::cl::Hidden, llvm::cl::cat(category)};

  llvm::cl::opt<AckRelaxMode> relaxMode{
      "ack-relax-mode",
      llvm::cl::desc("--ack-relax: fresh (default) or incremental solver"),
      llvm::cl::values(
          clEnumValN(AckRelaxMode::Fresh, "fresh", "a new solver per round"),
          clEnumValN(AckRelaxMode::Incremental, "incremental",
                     "one solver; broken candidates are asserted "
                     "into it")),
      llvm::cl::init(AckRelaxMode::Fresh),
      llvm::cl::cat(category),
      sea::helpPageOnly};

  llvm::cl::opt<std::string> relaxSmt2{
      "ack-relax-smt2",
      llvm::cl::desc("--ack-relax: write the last solve's query to this file; "
                     "default none"),
      llvm::cl::value_desc("file"),
      llvm::cl::init(""),
      llvm::cl::cat(category),
      writesFile};

  // reports

  llvm::cl::opt<bool> cellsPlan{
      "ack-cells-plan",
      llvm::cl::desc("With --seam: count what cell representatives would "
                     "change; default off"),
      llvm::cl::init(false), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<std::string> dumpPairs{
      "ack-dump-pairs",
      llvm::cl::desc("With Ackermann on: write lowered reads and "
                     "constrained pairs to a file; default none"),
      llvm::cl::value_desc("file"), llvm::cl::cat(category), writesFile};

  /// --ack-relax is given (its empty value is an unknown selector).
  bool relaxGiven() const { return relax.getNumOccurrences() > 0; }
  /// The selector of --ack-relax; none, and \p error, if it is not one.
  std::optional<expr::AckRelaxSelector>
  relaxSelector(std::string &error) const {
    return expr::AckRelaxSelector::parse(relax, error);
  }
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_ACKOPTIONS_H
