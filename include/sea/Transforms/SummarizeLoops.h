// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- SummarizeLoops.h - sea-summarize-loops: loop -> summary --*- C++ -*-===//
//
// A sea.loop with a summary (`inv`, `post j`) replaced by the summary and
// its obligations (docs/design/PureLoops.md, "Formal semantics and
// summaries"; lib/Transforms/SummarizeLoops.cpp).
//
//===----------------------------------------------------------------------===//

#ifndef SEA_TRANSFORMS_SUMMARIZELOOPS_H
#define SEA_TRANSFORMS_SUMMARIZELOOPS_H

#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Transforms/LoopRules.h"

#include "mlir/Pass/Pass.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Support/JSON.h"

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace sea {

/// The number of loops sea-summarize-loops replaced, on the program (i64,
/// added up over runs; it survives a print / parse, so a dumped summarized
/// program keeps it): sea-vc reports a sat of such a program, or of one
/// with a site at a context with `*`, as unconfirmed, not a run of the
/// original (docs/design/PureLoops.md, D6).
inline constexpr llvm::StringLiteral kSummarizedAttr = "sea.summarized";

/// On the cut query sea-vc --unroll-check-cuts makes of a summarized
/// program (unit): a sat of it is a reached cut, reported as such, not an
/// unconfirmed counterexample.
inline constexpr llvm::StringLiteral kSummaryCutQueryAttr =
    "sea.summary_cut_query";

/// On a sea.func declaration sea-summarize-loops{generate} made: a
/// dictionary {program, head, role (inv | post), exit (post only)}.
inline constexpr llvm::StringLiteral kSummaryGeneratedAttr =
    "sea.summary.generated";

/// On a pair program (pair=): a dictionary {program = the iteration
/// program's name, asserts = the number of its asserts the pair program
/// assumes (i64; the manifest's rests_on `assumed`, one per location)}.
/// Its unsat holds only when those asserts hold: sea-vc reports it as
/// `assume.pair-iteration: program=<p> asserts=<n>`
/// (docs/design/LoopWriteRules.md, section 6).
inline constexpr llvm::StringLiteral kPairIterationAttr = "sea.pair_iteration";

/// What sea-summarize-loops did to a program.
struct SummarizeCounts {
  /// loops replaced by their summary
  uint64_t summarized = 0;
  /// loops with a summary that stay (a named refusal, warning
  /// summarize.<why>)
  uint64_t refused = 0;
  /// loops given generated summaries (SummarizeOptions::generate)
  uint64_t generated = 0;
  /// loops without a summary that generate refused (a warning each)
  uint64_t generateRefused = 0;
  /// state / input / exit components left out of the generated functions'
  /// signatures (neither integers nor floats), over all functions
  uint64_t omittedArgs = 0;
  /// loops the rules (footprint, distinct) were applied to
  uint64_t ruled = 0;
  /// rule refusals (errors): the program is left unsummarized and the
  /// caller fails after writing the manifest
  uint64_t ruleErrors = 0;
  /// pair programs added to the module (docs/design/LoopWriteRules.md,
  /// section 4.3)
  uint64_t pairPrograms = 0;
};

/// Generated summaries (docs/design/PureLoops.md, "Generated summary
/// functions"): a loop without a summary gets `inv` (and with InvPost a
/// `post j` per exit), each one call of a per-loop sea.func declaration
/// `@<program>.loop.<head>.inv` / `.post.<j>`, defined by a side file.
enum class GenerateSummaries { None, Inv, InvPost };

/// The version of the summary manifest this build writes
/// (docs/design/PureLoops.md, "Summaries in two stages").
inline constexpr int64_t kSummaryManifestVersion = 2;

/// How sea-summarize-loops runs on one program.
struct SummarizeOptions {
  /// drop the markers of a summarized program (kSummarizedAttr, the
  /// context entry `*` of every site): the output is a plain obligation
  /// program. The input must carry none (error
  /// summarize.strip-marked-input).
  bool stripMarkers = false;
  /// generate summaries for the loops without one (needs a module around
  /// the program: the declarations go there)
  GenerateSummaries generate = GenerateSummaries::None;
  /// the prefix of the names of the declarations generate and the rules
  /// add, `@<prefix>.loop.<name>.<role>`; empty: the program's name
  /// (sea-summarize-loops{side-prefix}, docs/design/PureLoops.md, "Loop
  /// names")
  std::string sidePrefix;
  /// when set: the program's manifest entries, one per sea.loop with a
  /// summary (summarized or refused), appended
  llvm::json::Array *manifestLoops = nullptr;
  /// the loop write rules by head id (docs/design/LoopWriteRules.md,
  /// sections 4 and 6): footprint, distinct. Needs manifestLoops and
  /// stripMarkers, or instrumentOnly (the pass checks it).
  llvm::StringMap<LoopRuleRequest> rules;
  /// the claimed memory of a loop, by head id (`<rule>=<head>@<k>`): the
  /// state index of the memory every rule on that loop is about, the other
  /// memory components being loop state (docs/design/LoopWriteRules.md,
  /// section 3, "The claimed memory"); for the loops of `rules`, `pairs`
  /// and `effects`
  llvm::StringMap<unsigned> claims;
  /// the pair rule over two loops, by head ids (L1, L2): `pair=<h1>+<h2>`
  /// (docs/design/LoopWriteRules.md, section 4.3, Theorem P2)
  std::vector<std::pair<std::string, std::string>> pairs;
  /// the effect over two loops, by head ids (L1, L2): `effect=<h1>+<h2>`
  /// (docs/design/LoopWriteRules.md, section 4.2, "Several loops")
  std::vector<std::pair<std::string, std::string>> effects;
  /// apply the rules and summarize nothing: the instrumented program P'
  /// for bounded runs
  bool instrumentOnly = false;
  /// when set: the head ids of `rules` that named a loop of the program,
  /// and the `<h1>+<h2>` of `pairs` and `effects` that named two
  llvm::StringSet<> *rulesMatched = nullptr;
  /// when set: the manifest entries of the programs the rules added (the
  /// pair programs, `kind: pair`), by program name, appended
  std::vector<std::pair<std::string, llvm::json::Object>> *manifestPrograms =
      nullptr;
};

/// Replaces every sea.loop of `program` that carries a summary by the
/// summary and its obligations; refuses (a warning per loop, the loop
/// kept with its summary) what the first slice does not handle. Failure
/// on a postcondition violation (sea-summarize-loops.postcondition) and
/// on a marked input with stripMarkers.
mlir::FailureOr<SummarizeCounts>
summarizeLoops(ProgramOp program, const SummarizeOptions &opts = {});

/// The manifest file: `{"format": "sea-summary-manifest", "version": 2,
/// "stripped": <bool>, "programs": {<name>: {"loops": [...]}}}`.
llvm::json::Value summaryManifest(llvm::json::Object programs, bool stripped);

/// The pass.
std::unique_ptr<mlir::Pass> createSummarizeLoopsPass();

/// How sea-summarize-loops{manifest=} learns that the driver writes
/// bytecode (which keeps locations): sea-opt sets a query of its parsed
/// --emit-bytecode value. Unset (other drivers): text.
void setBytecodeOutputQuery(std::function<bool()> query);

/// Whether the driver writes bytecode (setBytecodeOutputQuery's query;
/// false when unset). A pass that writes a manifest naming ops by their
/// locations needs the printed module to keep them: bytecode, or text
/// with --mlir-print-debuginfo.
bool bytecodeOutputRequested();

/// The location of an assert a loop pass adds for the op at `src`:
/// `NameLoc(name, src)`, where a `src` whose names end in the unknown
/// location (loc("w0"), loc("a"("w0"))) gets the position `w0:0:0`, its
/// innermost name as the file and no line (a text input has none: sea-opt
/// and sea-vc read a name with its op's position, sea::fillPositions; left
/// is bytecode written without the fill). sea-vc gives such a location
/// the position of its op in sea-vc's input (parseInputFile), which a
/// manifest written by the pass cannot know; with a position of its own,
/// the manifest's `at` and sea-vc's record name the assert alike, and the
/// asserts of writes with distinct names are distinct
/// (docs/design/LoopWriteRules.md, section 6). Any other `src` is kept.
mlir::Location obligationLoc(llvm::StringRef name, mlir::Location src);

/// The location fields of a manifest entry for `loc`, as sea-vc's jsonl
/// names an assert-op: `at`, `at_inlined`, `at_name`, each only when
/// present (the summary and the instances manifests).
void addManifestLocFields(llvm::json::Object &o, mlir::Location loc);

} // namespace sea

#endif // SEA_TRANSFORMS_SUMMARIZELOOPS_H
