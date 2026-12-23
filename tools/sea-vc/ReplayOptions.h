// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- ReplayOptions.h - sea-vc's replay options ----------------*- C++ -*-===//
//
// The replay of a sat model in the interpreter, and the prints it shows. The
// cl::opt objects of the help page `replay`: they register themselves, so
// --help and --help-page list them.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_REPLAYOPTIONS_H
#define SEA_VC_TOOL_REPLAYOPTIONS_H

#include "sea/Support/HelpPages.h"
#include "sea/Transforms/Passes.h"
#include "sea/VC/Replay.h"

#include "llvm/Support/CommandLine.h"

#include <cstdint>
#include <string>

namespace sea::vcrun {

struct ReplayOptions {
  /// the help category (and page) of the options below
  llvm::cl::OptionCategory &category;

  llvm::cl::opt<bool> original{
      "replay-original",
      llvm::cl::desc("On sat: also replay the input program "
                     "(exit 6 if it differs); default off"),
      llvm::cl::init(false), llvm::cl::cat(category)};

  llvm::cl::opt<sea::PrintMode> print{
      "print",
      llvm::cl::desc("Print ops in a sat replay: lines (default), tree, off"),
      llvm::cl::init(sea::PrintMode::Lines),
      llvm::cl::values(
          clEnumValN(sea::PrintMode::Lines, "lines",
                     "one `print:` line each, scopes as dotted paths "
                     "(default)"),
          clEnumValN(sea::PrintMode::Tree, "tree", "indented by scope"),
          clEnumValN(sea::PrintMode::Off, "off", "none")),
      llvm::cl::cat(category)};

  llvm::cl::opt<uint64_t> printLimit{
      "print-limit",
      llvm::cl::desc("At most this many print lines; default 1000 (0: none)"),
      llvm::cl::init(1000), llvm::cl::cat(category)};

  llvm::cl::opt<bool> printLocs{
      "print-locs",
      llvm::cl::desc("Append at=<file:line:col> to print lines; default off"),
      llvm::cl::init(false), llvm::cl::cat(category)};

  llvm::cl::opt<sea::PrintRefs> printRefs{
      "print-refs",
      llvm::cl::desc(
          "Convert prints before the lowering: asis (default), weak, strong"),
      llvm::cl::init(sea::PrintRefs::AsIs),
      llvm::cl::values(
          clEnumValN(sea::PrintRefs::AsIs, "asis", "as written (default)"),
          clEnumValN(sea::PrintRefs::Weak, "weak",
                     "by name: a value optimized away prints <dangling>"),
          clEnumValN(sea::PrintRefs::Strong, "strong",
                     "SSA operands: values kept through the lowering")),
      llvm::cl::cat(category)};

  llvm::cl::opt<std::string> perturb{
      "x-replay-perturb",
      llvm::cl::Hidden,
      llvm::cl::desc(
          "Test only: the replay's validation flips the low bit of the "
          "model's value of every result of ops of this name"),
      llvm::cl::value_desc("op"),
      llvm::cl::init(""),
      llvm::cl::cat(category)};
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_REPLAYOPTIONS_H
