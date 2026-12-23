// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- WatchOptions.h - sea-vc's log and budget options ---------*- C++ -*-===//
//
// The logs of a run in progress and the node and memory budgets (MemWatch.h).
// --mem-trace and --progress act while they are parsed: they select a log. The
// cl::opt objects of the help page `slow`: they register themselves, so --help
// and --help-page list them.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_WATCHOPTIONS_H
#define SEA_VC_TOOL_WATCHOPTIONS_H

#include "sea/Support/HelpPages.h"
#include "sea/Support/Log.h"

#include "llvm/Support/CommandLine.h"

#include <cstdint>
#include <string>

namespace sea::vcrun {

struct WatchOptions {
  /// the help category (and page) of the options below
  llvm::cl::OptionCategory &category;

  llvm::cl::opt<bool> trace{
      "mem-trace",
      llvm::cl::desc(
          "Memory heartbeat on stderr (alias of --log=vc.mem); default off"),
      llvm::cl::init(false), llvm::cl::cb<void, bool>([](bool on) {
        sea::log::select(on ? "vc.mem" : "vc.mem:0", "--mem-trace");
      }),
      llvm::cl::cat(category)};

  llvm::cl::opt<double> traceInterval{
      "mem-trace-interval",
      llvm::cl::desc("Seconds between vc.mem beats; default 10"),
      llvm::cl::init(10.0),
      llvm::cl::value_desc("seconds"),
      llvm::cl::cat(category),
      sea::helpPageOnly};

  llvm::cl::opt<unsigned> top{
      "mem-top",
      llvm::cl::desc(
          "Length of the top lists of vc.mem and a budget census; default 8"),
      llvm::cl::init(8),
      llvm::cl::value_desc("n"),
      llvm::cl::cat(category),
      sea::helpPageOnly};

  llvm::cl::opt<unsigned> step{
      "mem-watch-step",
      llvm::cl::desc("Test only: memory checks every <n> nodes; default 4096"),
      llvm::cl::init(4096),
      llvm::cl::value_desc("n"),
      llvm::cl::Hidden,
      llvm::cl::cat(category)};

  llvm::cl::opt<std::string> testHit{
      "budget-test-hit",
      llvm::cl::desc("Test only: report a budget hit at the end of this phase"),
      llvm::cl::init(""),
      llvm::cl::value_desc("phase"),
      llvm::cl::Hidden,
      llvm::cl::cat(category)};

  llvm::cl::opt<uint64_t> maxNodes{
      "max-nodes",
      llvm::cl::desc(
          "Budget of live Expr nodes; 0 (default): none; hit: exit 8"),
      llvm::cl::init(0), llvm::cl::value_desc("n"), llvm::cl::cat(category)};

  llvm::cl::opt<uint64_t> maxRss{
      "max-rss",
      llvm::cl::desc(
          "Budget of resident memory, MiB; 0 (default): none; hit: exit 8"),
      llvm::cl::init(0), llvm::cl::value_desc("MiB"), llvm::cl::cat(category)};

  llvm::cl::opt<bool> progress{
      "progress",
      llvm::cl::desc("Log each phase's start and end (alias "
                     "of --log=vc.phase); default off"),
      llvm::cl::init(false), llvm::cl::cb<void, bool>([](bool on) {
        sea::log::select(on ? "vc.phase" : "vc.phase:0", "--progress");
      }),
      llvm::cl::cat(category)};

  llvm::cl::opt<double> progressInterval{
      "progress-interval",
      llvm::cl::desc("vc.phase progress lines inside encode, s; default 10"),
      llvm::cl::init(10.0),
      llvm::cl::value_desc("seconds"),
      llvm::cl::cat(category),
      sea::helpPageOnly};
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_WATCHOPTIONS_H
