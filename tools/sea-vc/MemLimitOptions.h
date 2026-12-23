// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- MemLimitOptions.h - sea-vc's --mem-limit options ---------*- C++ -*-===//
//
// --mem-limit, and the planted failures that test its handlers. The cl::opt
// objects of the help pages `solve` and `slow`: they register themselves, so
// --help and --help-page list them.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_MEMLIMITOPTIONS_H
#define SEA_VC_TOOL_MEMLIMITOPTIONS_H

#include "sea/Support/HelpPages.h"

#include "llvm/Support/CommandLine.h"

#include <cstdint>
#include <string>

namespace sea::vcrun {

struct MemLimitOptions {
  /// the help categories (and pages) of the options below
  llvm::cl::OptionCategory &category;
  llvm::cl::OptionCategory &slowCategory;

  llvm::cl::opt<unsigned> limit{
      "mem-limit",
      llvm::cl::desc(
          "Memory limit, GB (RLIMIT_AS + solver limits); 0 (default): none"),
      llvm::cl::init(0),
      llvm::cl::value_desc("GB"),
      sea::helpMain,
      llvm::cl::cat(category)};

  llvm::cl::opt<uint64_t> plant{
      "mem-limit-plant",
      llvm::cl::desc(
          "Test only: fail allocation before encode op <n>; 0 (default): off"),
      llvm::cl::init(0),
      llvm::cl::value_desc("n"),
      llvm::cl::Hidden,
      llvm::cl::cat(category)};

  llvm::cl::opt<bool> plantLlvm{
      "mem-limit-plant-llvm",
      llvm::cl::desc(
          "Test only: --mem-limit-plant through LLVM's bad-alloc path"),
      llvm::cl::init(false), llvm::cl::Hidden, llvm::cl::cat(category)};

  llvm::cl::opt<std::string> plantPhase{
      "mem-limit-plant-phase",
      llvm::cl::desc("Test only: fail allocation as phase <name> starts"),
      llvm::cl::init(""),
      llvm::cl::value_desc("name"),
      llvm::cl::Hidden,
      llvm::cl::cat(category)};

  llvm::cl::opt<bool> plantFault{
      "mem-limit-plant-fault",
      llvm::cl::desc("Test only: the planted failure is a null write after the "
                     "address space is used up"),
      llvm::cl::init(false), llvm::cl::Hidden, llvm::cl::cat(category)};

  llvm::cl::opt<unsigned> plantFaultLeft{
      "mem-limit-plant-fault-left",
      llvm::cl::desc(
          "Test only: --mem-limit-plant-fault leaves this much address "
          "space, MiB; default 0"),
      llvm::cl::init(0),
      llvm::cl::value_desc("MiB"),
      llvm::cl::Hidden,
      llvm::cl::cat(category)};

  llvm::cl::opt<bool> plantYices{
      "mem-limit-plant-yices",
      llvm::cl::desc(
          "Test only: the planted failure is a Yices allocation after the "
          "address space is used up"),
      llvm::cl::init(false), llvm::cl::Hidden, llvm::cl::cat(category)};

  llvm::cl::opt<bool> plantCrash{
      "mem-limit-plant-crash",
      llvm::cl::desc(
          "Test only: the planted failure is a null write with address "
          "space left (a crash)"),
      llvm::cl::init(false), llvm::cl::Hidden, llvm::cl::cat(category)};

  llvm::cl::opt<bool> plantHitFault{
      "mem-limit-plant-hit-fault",
      llvm::cl::desc(
          "Test only: with --mem-limit-plant-yices, the --mem-limit report "
          "faults (a null write) after its phase line"),
      llvm::cl::init(false), llvm::cl::Hidden, llvm::cl::cat(category)};

  llvm::cl::opt<bool> plantReplay{
      "x-mem-limit-plant-replay", llvm::cl::Hidden,
      llvm::cl::desc(
          "Test only: the replay hits the memory limit as it starts"),
      llvm::cl::init(false), llvm::cl::cat(slowCategory)};
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_MEMLIMITOPTIONS_H
