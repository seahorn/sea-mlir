// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- OutputOptions.h - sea-vc's output options ----------------*- C++ -*-===//
//
// The output format, and the options that print a guide or a help page and
// exit. The cl::opt objects of the help page `output`: they register
// themselves, so --help and --help-page list them.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_OUTPUTOPTIONS_H
#define SEA_VC_TOOL_OUTPUTOPTIONS_H

#include "sea/Support/HelpPages.h"
#include "sea/Support/Output.h"

#include "llvm/Support/CommandLine.h"

#include <string>

namespace sea::vcrun {

struct OutputOptions {
  /// the help category (and page) of the options below
  llvm::cl::OptionCategory &category;

  /// also read before the command line is parsed (sea::diag::formatOption)
  llvm::cl::opt<sea::out::Format> format{
      "format",
      llvm::cl::desc("stdout format: text (default) or jsonl"),
      llvm::cl::init(sea::out::Format::Text),
      llvm::cl::values(
          clEnumValN(sea::out::Format::Text, "text",
                     "`key: value` lines (default)"),
          clEnumValN(
              sea::out::Format::Jsonl, "jsonl",
              "one JSON object per line (docs/reference/output-formats.md)")),
      sea::helpMain,
      llvm::cl::cat(category)};

  llvm::cl::opt<bool> brunchStats{
      "brunch-stats",
      llvm::cl::desc("Also print BRUNCH_STAT <key> <value> lines; default off"),
      llvm::cl::init(false), llvm::cl::cat(category)};

  // --agent: the router; --agent=<topic>: one workflow topic; --agent=all:
  // everything (tools/sea-vc/AgentGuideText.h)
  llvm::cl::opt<std::string> agent{
      "agent",
      llvm::cl::desc(
          "Print the agent guide (=<topic>: one topic) and exit; default none"),
      llvm::cl::ValueOptional,
      llvm::cl::value_desc("topic"),
      sea::helpMain,
      llvm::cl::cat(category)};

  // --help-page: the list of pages; --help-page=<page>: a category's options,
  // with those --help leaves out (sea/Support/HelpPages.h)
  llvm::cl::opt<std::string> helpPage{
      "help-page",
      llvm::cl::desc("List the help pages (=<page>: print one) and "
                     "exit; default none"),
      llvm::cl::ValueOptional,
      llvm::cl::value_desc("page"),
      sea::helpMain,
      llvm::cl::cat(category)};
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_OUTPUTOPTIONS_H
