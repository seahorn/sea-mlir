// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- ConfigOptions.h - sea-vc's configuration options ---------*- C++ -*-===//
//
// Reading options from a file, showing them, and recording them for a replay
// (ConfigRecord.h). The cl::opt objects of the help category `config`: they
// register themselves, so --help lists them.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_CONFIGOPTIONS_H
#define SEA_VC_TOOL_CONFIGOPTIONS_H

#include "sea/Support/HelpPages.h"

#include "llvm/Support/CommandLine.h"

#include <string>

namespace sea::vcrun {

struct ConfigOptions {
  /// the help category of the options below
  llvm::cl::OptionCategory &category;

  /// read before the command line is parsed (expandConfigs, sea-vc.cpp)
  llvm::cl::list<std::string> config{
      "config",
      llvm::cl::desc("Read options from a config file or profile name "
                     "(repeatable); default none"),
      llvm::cl::value_desc("file|name"), sea::helpMain,
      llvm::cl::cat(category)};

  llvm::cl::opt<std::string> show{
      "show-config",
      llvm::cl::desc("Print the options given (=all: also the defaults) and "
                     "exit; default none"),
      llvm::cl::ValueOptional,
      llvm::cl::value_desc("all"),
      sea::helpMain,
      llvm::cl::cat(category)};

  llvm::cl::opt<std::string> out{
      "config-out",
      llvm::cl::desc("Write the options to a file that --config reads, to "
                     "replay the run; default none"),
      llvm::cl::value_desc("file"), sea::helpMain, llvm::cl::cat(category)};

  /// --show-config is given.
  bool shows() const { return show.getNumOccurrences() > 0; }
  /// --config-out names a file (not stdout: the record is written again as
  /// the run makes its choices).
  bool records() const { return !out.empty() && out != "-"; }
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_CONFIGOPTIONS_H
