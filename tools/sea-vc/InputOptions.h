// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- InputOptions.h - sea-vc's input options ------------------*- C++ -*-===//
//
// What sea-vc reads: the input file, the program in it, the side files linked
// into it, and the config files. The cl::opt objects of the help pages
// `solve`, `uf` and `config`: they register themselves, so --help and
// --help-page list them.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_INPUTOPTIONS_H
#define SEA_VC_TOOL_INPUTOPTIONS_H

#include "sea/Support/HelpPages.h"

#include "llvm/Support/CommandLine.h"

#include <string>

namespace sea::vcrun {

struct InputOptions {
  /// the help categories (and pages) of the options below
  llvm::cl::OptionCategory &category;
  llvm::cl::OptionCategory &ufCategory;
  llvm::cl::OptionCategory &configCategory;

  llvm::cl::opt<std::string> file{llvm::cl::Positional,
                                  llvm::cl::desc("<input .mlir>"),
                                  llvm::cl::init("-")};

  llvm::cl::opt<std::string> program{
      "program",
      llvm::cl::desc(
          "Program to check; default: the only one (several: an error)"),
      llvm::cl::value_desc("name"), sea::helpMain, llvm::cl::cat(category)};

  llvm::cl::list<std::string> link{
      "link",
      llvm::cl::desc(
          "Side file of sea.func macros to link (repeatable); default none"),
      llvm::cl::value_desc("file"), sea::helpMain, llvm::cl::cat(category)};

  llvm::cl::opt<bool> linkOverrideUf{
      "link-override-uf",
      llvm::cl::desc(
          "With --link: a definition replaces a sea.uf declaration of its "
          "name (warning link.uf-overridden); axioms over it are "
          "proved as lemmas against the body (sea-vc); default off: "
          "link.uf-defined"),
      sea::helpPageOnly, llvm::cl::cat(ufCategory)};

  /// read before the command line is parsed (expandConfigs, sea-vc.cpp)
  llvm::cl::list<std::string> config{
      "config",
      llvm::cl::desc("Read options from a config file or profile name "
                     "(repeatable); default none"),
      llvm::cl::value_desc("file|name"), sea::helpMain,
      llvm::cl::cat(configCategory)};
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_INPUTOPTIONS_H
