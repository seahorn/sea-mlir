// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- NarrowOptions.h - the options of --narrow-offsets --------*- C++ -*-===//
//
// What was given on the command line for --narrow-offsets and its check
// (--narrow-check): the cl::opt objects (they register themselves, so --help
// and --help-page list them) and the conditions on them, run once before any
// use. What they mean in one run: NarrowStep.h.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_NARROWOPTIONS_H
#define SEA_VC_TOOL_NARROWOPTIONS_H

#include "OptionChecks.h"
#include "sea/Support/HelpPages.h"

#include "llvm/Support/CommandLine.h"

#include <cstdint>
#include <optional>
#include <string>

namespace sea::vcrun {

struct NarrowOptions {
  /// the help category (and page) of the options below
  llvm::cl::OptionCategory &category;

  llvm::cl::opt<bool> offsets{
      "narrow-offsets",
      llvm::cl::desc("With --seam + Ackermann: compare in-object reads "
                     "at k bits (rests on A-INB); default off"),
      llvm::cl::init(false), llvm::cl::cat(category)};

  llvm::cl::opt<bool> check{
      "narrow-check",
      llvm::cl::desc("With --narrow-offsets: prove each narrowed index "
                     "(exit 7 if unproven); default off"),
      llvm::cl::init(false), llvm::cl::cat(category)};

  llvm::cl::opt<uint64_t> checkRlimit{
      "narrow-check-rlimit",
      llvm::cl::desc(
          "z3 rlimit per --narrow-check obligation; default 50000000"),
      llvm::cl::init(50000000), llvm::cl::cat(category), sea::helpPageOnly};

  // The violated condition of an option, as an error message. One function
  // per option, not one for the struct: sea-vc reports the first error only,
  // and it checks options of other features between these two.

  std::optional<std::string> violatedByCheck() const {
    return needs(check, offsets);
  }

  /// \p seamWords: --seam-words is not off.
  std::optional<std::string> violatedByOffsets(const llvm::cl::opt<bool> &seam,
                                               bool seamWords) const {
    if (auto violated = needs(offsets, seam,
                              "it rests on A-INB of the accesses SeaM records"))
      return violated;
    if (offsets && seamWords)
      return "--narrow-offsets does not support --seam-words (the words "
             "boundary records no read addresses)";
    return std::nullopt;
  }
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_NARROWOPTIONS_H
