// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- LowerOptions.h - sea-vc's lower options ------------------*- C++ -*-===//
//
// The lowering of the program to the form the VC takes. The cl::opt objects of
// the help page `lower`: they register themselves, so --help and --help-page
// list them.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_LOWEROPTIONS_H
#define SEA_VC_TOOL_LOWEROPTIONS_H

#include "OptionFiles.h"
#include "sea/Support/HelpPages.h"
#include "sea/Transforms/Passes.h"
#include "sea/Transforms/RangeFold.h"

#include "llvm/ADT/StringRef.h"
#include "llvm/ADT/StringSwitch.h"
#include "llvm/Support/CommandLine.h"

#include <cstdint>
#include <string>

namespace sea::vcrun {

/// --memhavoc-null
enum class MemhavocNull { Noop, Error };

struct LowerOptions {
  /// the help category (and page) of the options below
  llvm::cl::OptionCategory &category;

  llvm::cl::opt<bool> lower{
      "lower",
      llvm::cl::desc(
          "Run the VC lowering first (sea-opt --sea-vc-lower); default off"),
      llvm::cl::init(false), sea::helpMain, llvm::cl::cat(category)};

  llvm::cl::opt<bool> opt{
      "lower-opt",
      llvm::cl::desc("With --lower: cse / canonicalize; default on"),
      llvm::cl::init(true), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::list<std::string> disable{
      "lower-disable",
      llvm::cl::desc("With --lower: leave out passes (sccp,cse,"
                     "canonicalize,assume-fold,prune-edges,"
                     "normalize-bool)"),
      llvm::cl::value_desc("pass,..."),
      llvm::cl::CommaSeparated,
      llvm::cl::cat(category),
      sea::helpPageOnly};

  llvm::cl::opt<std::string> printLowered{
      "print-lowered",
      llvm::cl::desc("Write the program the VC encodes (VC names) to this "
                     "file; default none"),
      llvm::cl::value_desc("file"),
      sea::helpMain,
      llvm::cl::cat(category),
      writesFile};

  llvm::cl::opt<sea::RangeFoldMode> rangeFold{
      "range-fold",
      llvm::cl::desc("With --lower: fold conditions settled by integer ranges; "
                     "default off"),
      llvm::cl::values(
          clEnumValN(sea::RangeFoldMode::Off, "off", "not run (default)"),
          clEnumValN(sea::RangeFoldMode::Fold, "on", "fold"),
          clEnumValN(sea::RangeFoldMode::Check, "check",
                     "the paranoid job: assert every fold, drop the asserts")),
      llvm::cl::init(sea::RangeFoldMode::Off), llvm::cl::cat(category)};

  llvm::cl::opt<unsigned> expandMemMove{
      "expand-memmove",
      llvm::cl::desc("With --lower: memmove of constant length <= K "
                     "as loads + stores; default 0"),
      llvm::cl::value_desc("K"), llvm::cl::init(0), llvm::cl::cat(category)};

  llvm::cl::opt<unsigned> boxAllExpand{
      "box-all-expand",
      llvm::cl::desc("With --lower: expand a constant sea.box.all of "
                     "<= K indices; default 16"),
      llvm::cl::value_desc("K"),
      llvm::cl::init(sea::kBoxAllExpandDefault),
      llvm::cl::cat(category),
      sea::helpPageOnly};

  llvm::cl::opt<bool> mergeWitnesses{
      "merge-witnesses",
      llvm::cl::desc("With --lower: box.all indices share one nondet; sets "
                     "--box-all-expand=0 unless given; default off"),
      llvm::cl::init(false), llvm::cl::cat(category)};

  llvm::cl::opt<bool> sinkAssumes{
      "sink-assumes",
      llvm::cl::desc("One assume of the path's assumes before the assert "
                     "(exact); default off"),
      llvm::cl::init(false), llvm::cl::cat(category)};

  llvm::cl::opt<bool> ptrIntIdiom{
      "ptr-int-idiom",
      llvm::cl::desc("Rewrite pointer-or-null integer idioms (assume "
                     "ptrint-provenance); default off"),
      llvm::cl::init(false), llvm::cl::cat(category), sea::helpPageOnly};

  // the placement of the objects

  llvm::cl::opt<std::string> placeOut{
      "place-out",
      llvm::cl::desc(
          "With --lower: write the placement of the objects to this file"),
      llvm::cl::value_desc("file"),
      llvm::cl::cat(category),
      sea::helpPageOnly,
      writesFile};

  llvm::cl::opt<std::string> placeIn{
      "place-in",
      llvm::cl::desc("With --lower: place the objects at this file's bases"),
      llvm::cl::value_desc("file"),
      llvm::cl::cat(category),
      sea::helpPageOnly,
      readsFile};

  llvm::cl::opt<std::string> placeSlots{
      "place-slots",
      llvm::cl::desc(
          "With --lower: object placement aligned (default) or none (packed)"),
      llvm::cl::value_desc("aligned|none"),
      llvm::cl::init("aligned"),
      llvm::cl::cat(category),
      sea::helpPageOnly};

  llvm::cl::opt<uint64_t> placeRedzone{
      "place-redzone",
      llvm::cl::desc("With --lower: free units after every object; default 1 "
                     "(at least 1)"),
      llvm::cl::value_desc("units"),
      llvm::cl::init(sea::kPlaceRedzoneDefault),
      llvm::cl::cat(category),
      sea::helpPageOnly};

  llvm::cl::opt<std::string> symbolicSize{
      "symbolic-size",
      llvm::cl::desc("With --lower: symbolic-size room: assume "
                     "(default), assert, refuse"),
      llvm::cl::value_desc("mode"), llvm::cl::init("assume"),
      llvm::cl::cat(category)};

  llvm::cl::opt<uint64_t> maxSymbolicSize{
      "max-symbolic-size",
      llvm::cl::desc("With --lower: room of a symbolic-size "
                     "allocation, units; default 4096"),
      llvm::cl::value_desc("N"),
      llvm::cl::init(sea::kPlaceMaxSymbolicSize),
      llvm::cl::cat(category),
      sea::helpPageOnly};

  llvm::cl::opt<bool> addr0IsNull{
      "addr0-is-null",
      llvm::cl::desc(
          "In replays: address 0 is null (named assumption); default on"),
      llvm::cl::init(true), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<MemhavocNull> memhavocNull{
      "memhavoc-null",
      llvm::cl::desc("sea.memhavoc of null: noop (default) or error"),
      llvm::cl::values(
          clEnumValN(MemhavocNull::Noop, "noop", "a no-op"),
          clEnumValN(MemhavocNull::Error, "error", "a memory-safety error")),
      llvm::cl::init(MemhavocNull::Noop),
      llvm::cl::cat(category),
      sea::helpPageOnly};

  llvm::cl::opt<unsigned> widenMemory{
      "widen-memory",
      llvm::cl::desc("With --lower: byte memories -> aligned words of <= k "
                     "bytes; 0 (default): off"),
      llvm::cl::init(0), llvm::cl::cat(category)};

  llvm::cl::opt<bool> widenMemoryPerClass{
      "widen-memory-per-class",
      llvm::cl::desc("With --widen-memory: word size per memory; "
                     "default true (false: k only)"),
      llvm::cl::init(true), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<bool> widenMemoryReport{
      "widen-memory-report",
      llvm::cl::desc(
          "With --widen-memory: a remark per memory, widened or not and why"),
      llvm::cl::init(false), llvm::cl::cat(category), sea::helpPageOnly};

  /// The sea::LowerDisable bit of a pass --lower-disable takes; 0 for another
  /// name.
  static unsigned disableBit(llvm::StringRef pass) {
    return llvm::StringSwitch<unsigned>(pass)
        .Case("sccp", sea::LowerDisableSccp)
        .Case("cse", sea::LowerDisableCse)
        .Case("canonicalize", sea::LowerDisableCanonicalize)
        .Case("assume-fold", sea::LowerDisableAssumeFold)
        .Case("prune-edges", sea::LowerDisablePruneEdges)
        .Case("normalize-bool", sea::LowerDisableNormalizeBool)
        .Default(0);
  }
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_LOWEROPTIONS_H
