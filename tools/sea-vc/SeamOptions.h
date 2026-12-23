// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- SeamOptions.h - sea-vc's SeaM options --------------------*- C++ -*-===//
//
// SeaM: its premises, its rules and its boundary (its checks:
// SeamCheckOptions.h; its counters and logs: SeamReportOptions.h). The cl::opt
// objects of the help page `seam`: they register themselves, so --help and
// --help-page list them.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_SEAMOPTIONS_H
#define SEA_VC_TOOL_SEAMOPTIONS_H

#include "sea/Support/HelpPages.h"

#include "llvm/Support/CommandLine.h"

namespace sea::vcrun {

/// --seam-out-of-object: what a static out-of-object access (an access with no
/// alternative inside its object) does to a run with the premises
enum class OutOfObject { Report, Fallback };
/// --seam-box-set
enum class SeamBoxSet { Symbolic, All };
/// --seam-words
enum class WordsMode { Off, Auto, All };

struct SeamOptions {
  /// the help category (and page) of the options below
  llvm::cl::OptionCategory &category;

  llvm::cl::opt<bool> seam{
      "seam",
      llvm::cl::desc("SeaM: object-aware rewriting of loads and "
                     "stores (needs placed objects); default off"),
      llvm::cl::init(false), sea::helpMain, llvm::cl::cat(category)};

  llvm::cl::opt<bool> premises{
      "seam-premises",
      llvm::cl::desc("With --seam: assume A-SEP, A-NULL, A-NOWRAP; default on"),
      llvm::cl::init(true), llvm::cl::cat(category)};

  llvm::cl::opt<OutOfObject> outOfObject{
      "seam-out-of-object",
      llvm::cl::desc(
          "With --seam: static out-of-object access: report (default) or "
          "fallback"),
      llvm::cl::values(clEnumValN(OutOfObject::Report, "report",
                                  "report and keep the premises (default)"),
                       clEnumValN(OutOfObject::Fallback, "fallback",
                                  "report, then run without the premises")),
      llvm::cl::init(OutOfObject::Report), llvm::cl::cat(category)};

  llvm::cl::opt<bool> checkInbPremise{
      "seam-check-inb-premise",
      llvm::cl::desc("With --seam: check cross-object decisions' "
                     "addresses in their objects; default off"),
      llvm::cl::init(false), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<bool> simplify{
      "seam-simplify",
      llvm::cl::desc("With --seam: the --simplify rules; default on"),
      llvm::cl::init(true), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<SeamBoxSet> boxSet{
      "seam-box-set",
      llvm::cl::desc(
          "With --seam: sea.box.set ops kept as mgen terms; default all"),
      llvm::cl::values(clEnumValN(SeamBoxSet::Symbolic, "symbolic",
                                  "those of a count that is not a constant (a "
                                  "constant count is expanded)"),
                       clEnumValN(SeamBoxSet::All, "all",
                                  "every one, constant counts too (default)")),
      llvm::cl::init(SeamBoxSet::All),
      llvm::cl::cat(category),
      sea::helpPageOnly};

  llvm::cl::opt<WordsMode> words{
      "seam-words",
      llvm::cl::desc(
          "With --seam: initial byte memories as 8-byte word arrays; "
          "default off"),
      llvm::cl::values(
          clEnumValN(WordsMode::Off, "off", "never (default)"),
          clEnumValN(WordsMode::Auto, "auto",
                     "arrays whose aligned 8-byte reads cover the other reads"),
          clEnumValN(WordsMode::All, "all", "every eligible array")),
      llvm::cl::init(WordsMode::Off), llvm::cl::cat(category)};

  llvm::cl::opt<bool> wide{
      "seam-wide",
      llvm::cl::desc("With --seam: one width term per wide access; "
                     "experimental; default off"),
      llvm::cl::init(false), llvm::cl::cat(category)};

  llvm::cl::opt<bool> wideIteOpen{
      "seam-wide-ite-open",
      llvm::cl::desc(
          "With --seam-wide: W-ITE with undecided leaf pairs too; default off"),
      llvm::cl::init(false), llvm::cl::cat(category), sea::helpPageOnly};

  // the rules

  llvm::cl::opt<bool> stride{
      "seam-stride",
      llvm::cl::desc("With --seam: R-STRIDE, skip store-map entries by GEP "
                     "promises; default off"),
      llvm::cl::init(false), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<bool> pruneSize0{
      "seam-prune-size0",
      llvm::cl::desc("With --seam: drop address leaves into size-0 "
                     "objects (A-NULL); default on"),
      llvm::cl::init(true), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<bool> layout{
      "seam-layout",
      llvm::cl::desc("With --seam, no premises: decide compares by placed "
                     "numerals; default on"),
      llvm::cl::init(true), llvm::cl::cat(category)};

  llvm::cl::opt<bool> arm{
      "seam-arm",
      llvm::cl::desc("With --seam: ARM address range maps; default on"),
      llvm::cl::init(true), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<bool> storeMap{
      "seam-store-map",
      llvm::cl::desc(
          "With --seam: Store-Map compression of writes; default on"),
      llvm::cl::init(true), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<bool> rowExpand{
      "seam-row-expand",
      llvm::cl::desc("With --seam: expand undecided read-over-write into "
                     "an ite; default on"),
      llvm::cl::init(true), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<bool> rowGroup{
      "seam-row-group",
      llvm::cl::desc(
          "With --seam: one ite over grouped undecided writes; default on"),
      llvm::cl::init(true), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<bool> cancelNeg{
      "seam-cancel-neg",
      llvm::cl::desc("With --seam: cancel x + (0 - x); default on"),
      llvm::cl::init(true), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<bool> shadowIndex{
      "seam-shadow-index",
      llvm::cl::desc("With --seam: shadow reads skip other objects' "
                     "writes at once; default on"),
      llvm::cl::init(true), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<bool> shadowKeyIn{
      "seam-shadow-key-in",
      llvm::cl::desc(
          "With --seam: shadow pair-key reads compare offsets; default on"),
      llvm::cl::init(true), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<bool> shadowKeyAligned{
      "seam-shadow-key-aligned",
      llvm::cl::desc(
          "With --seam: box.set reads over pair keys test alignment on "
          "offsets; default on"),
      llvm::cl::init(true), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<bool> shadowKeyCopy{
      "seam-shadow-key-copy",
      llvm::cl::desc("With --seam: shadow reads through memmove use "
                     "source keys; default on"),
      llvm::cl::init(true), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<bool> pullIndex{
      "seam-pull-index",
      llvm::cl::desc(
          "With --seam: pull pointer nodes through any ite; default off"),
      llvm::cl::init(false), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<unsigned> pullConcat{
      "seam-pull-concat",
      llvm::cl::desc("With --seam: pull ite conditions out of split "
                     "pointer loads, <= N; default 0"),
      llvm::cl::init(0), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<unsigned> resolveIteNodes{
      "seam-resolve-ite-nodes",
      llvm::cl::desc("With --seam: resolve loaded pointers through "
                     "<= N ite nodes; default 0"),
      llvm::cl::init(0), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<bool> congruence{
      "seam-congruence",
      llvm::cl::desc(
          "With --seam: decide addresses apart by divisibility; default on"),
      llvm::cl::init(true), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<unsigned> offsetLeaves{
      "seam-offset-leaves",
      llvm::cl::desc("With --seam: push byte offsets into ite leaves "
                     "of <= N leaves; default 8"),
      llvm::cl::init(8), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<bool> leafSplit{
      "seam-leaf-split",
      llvm::cl::desc("With --seam: R-LEAVES on ite addresses; default on"),
      llvm::cl::init(true), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<bool> leafSplitPartial{
      "seam-leaf-split-partial",
      llvm::cl::desc(
          "With --seam: R-LEAVES with undecided leaves too; default off"),
      llvm::cl::init(false), llvm::cl::cat(category), sea::helpPageOnly};
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_SEAMOPTIONS_H
