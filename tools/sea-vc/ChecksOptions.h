// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- ChecksOptions.h - sea-vc's check options -----------------*- C++ -*-===//
//
// The jobs and self-checks that discharge assumptions: --check-inb,
// --split-asserts, and the checks added to one query. The cl::opt objects of
// the help page `checks`: they register themselves, so --help and --help-page
// list them.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_CHECKSOPTIONS_H
#define SEA_VC_TOOL_CHECKSOPTIONS_H

#include "OptionFiles.h"
#include "sea/Support/HelpPages.h"
#include "sea/Transforms/RangeFold.h"

#include "llvm/Support/CommandLine.h"

#include <string>

namespace sea::vcrun {

struct ChecksOptions {
  /// the help category (and page) of the options below
  llvm::cl::OptionCategory &category;

  llvm::cl::opt<bool> inb{
      "check-inb",
      llvm::cl::desc("A-INB job: bounds-check every access (needs --lower "
                     "--seam --ackermannize=off); default off"),
      llvm::cl::init(false), sea::helpMain, llvm::cl::cat(category)};

  llvm::cl::opt<std::string> inbDir{
      "check-inb-dir",
      llvm::cl::desc("With --check-inb: keep parts and outputs in this "
                     "directory; default none"),
      llvm::cl::value_desc("dir"),
      llvm::cl::init(""),
      llvm::cl::cat(category),
      writesFile};

  llvm::cl::opt<bool> inbStatic{
      "check-inb-static",
      llvm::cl::desc(
          "With --check-inb: discharge constant checks statically; default on"),
      llvm::cl::init(true), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<bool> inbKeep{
      "check-inb-keep",
      llvm::cl::desc(
          "With --check-inb: keep the temporary job directory and print it"),
      llvm::cl::init(false), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<sea::RangeFoldMode> inbRangeFold{
      "check-inb-range-fold",
      llvm::cl::desc(
          "With --check-inb: sea-range-fold on the program with every "
          "check, before the split (the earlier checks are facts); "
          "default on"),
      llvm::cl::values(
          clEnumValN(sea::RangeFoldMode::Off, "off", "not run"),
          clEnumValN(sea::RangeFoldMode::Fold, "on", "fold (default)"),
          clEnumValN(sea::RangeFoldMode::Check, "check",
                     "the paranoid job: check every fold the job's range "
                     "fold makes, instead of the bounds")),
      llvm::cl::init(sea::RangeFoldMode::Fold),
      llvm::cl::cat(category),
      sea::helpPageOnly};

  llvm::cl::opt<unsigned> inbMaxTime{
      "check-inb-max-time",
      llvm::cl::desc(
          "With --check-inb: start no part after this many s (a part not "
          "started: result=skipped reason=max-time); 0 (default): none"),
      llvm::cl::value_desc("s"),
      llvm::cl::init(0),
      llvm::cl::cat(category),
      sea::helpPageOnly};

  llvm::cl::opt<bool> splitAsserts{
      "split-asserts",
      llvm::cl::desc(
          "With --lower: one part per assert, earlier asserts assumed; "
          "default off"),
      llvm::cl::init(false), sea::helpMain, llvm::cl::cat(category)};

  llvm::cl::opt<std::string> splitAssertsDir{
      "split-asserts-dir",
      llvm::cl::desc("With --split-asserts: keep parts and outputs in this "
                     "directory; default none"),
      llvm::cl::value_desc("dir"),
      llvm::cl::init(""),
      llvm::cl::cat(category),
      sea::helpPageOnly,
      writesFile};

  llvm::cl::opt<std::string> splitAssertsOnly{
      "split-asserts-only",
      llvm::cl::desc(
          "With --split-asserts: check only the assert selected by the "
          "fields of its part line (name=, at=, inlined-at=, conjunct=, "
          "ctx=, part=; a lone word is a name); default all"),
      llvm::cl::value_desc("selector"),
      llvm::cl::init(""),
      llvm::cl::cat(category),
      sea::helpPageOnly};

  llvm::cl::opt<unsigned> splitAssertsMaxTime{
      "split-asserts-max-time",
      llvm::cl::desc("With --split-asserts: start no part after this many s (a "
                     "part not started: result=skipped reason=max-time); 0 "
                     "(default): none"),
      llvm::cl::value_desc("s"),
      llvm::cl::init(0),
      llvm::cl::cat(category),
      sea::helpPageOnly};

  llvm::cl::opt<bool> splitAssertsLog{
      "split-asserts-log",
      llvm::cl::desc(
          "With --split-asserts: print the assumed asserts per part; "
          "default off"),
      llvm::cl::init(false), llvm::cl::cat(category)};

  llvm::cl::opt<std::string> abstractIn{
      "abstract-in",
      llvm::cl::desc(
          "A --split-asserts part: the abstract program its SeaM replay "
          "failure is classified on; set by the job"),
      llvm::cl::value_desc("file"),
      llvm::cl::init(""),
      llvm::cl::cat(category),
      llvm::cl::Hidden,
      readsFile};

  llvm::cl::opt<bool> recoverAsserts{
      "recover-asserts",
      llvm::cl::desc(
          "With --lower: one assert per sassert site of SeaHorn's error "
          "block; default off"),
      llvm::cl::init(false), sea::helpMain, llvm::cl::cat(category)};

  llvm::cl::opt<bool> recoverAssertsMarkers{
      "recover-asserts-markers",
      llvm::cl::desc(
          "With --recover-asserts: other asserts are markers (mode B); "
          "default off"),
      llvm::cl::init(false), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<bool> align{
      "check-align",
      llvm::cl::desc(
          "With --lower: A-ALIGN job, assert every align promise; default off"),
      llvm::cl::init(false), llvm::cl::cat(category)};

  llvm::cl::opt<bool> ptrIndex{
      "check-ptr-index",
      llvm::cl::desc(
          "With --lower: assert every used GEP no-wrap promise; default off"),
      llvm::cl::init(false), llvm::cl::cat(category)};

  llvm::cl::opt<bool> ptrIndexAssumeAsserts{
      "check-ptr-index-assume-asserts", sea::helpPageOnly,
      llvm::cl::desc(
          "Diagnostic for --check-ptr-index: asserts become assumes"),
      llvm::cl::init(false), llvm::cl::cat(category)};

  llvm::cl::opt<bool> shadowStart{
      "check-shadow-start",
      llvm::cl::desc("With --lower: assert that no range op of a pointer-keyed "
                     "shadow memory starts before its object; default off"),
      llvm::cl::init(false), llvm::cl::cat(category), sea::helpPageOnly};
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_CHECKSOPTIONS_H
