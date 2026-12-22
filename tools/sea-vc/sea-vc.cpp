// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- sea-vc.cpp - verify a sea program with a VC --------------*- C++ -*-===//
//
// Encodes a sea program (in BMC form) as a SeaHorn-style VC, solves it, and on
// sat replays the model in the interpreter with validation.
//
//===----------------------------------------------------------------------===//

#include "AgentGuideText.h"
#include "ArithStats.h"
#include "CheckInbJob.h"
#include "EqAudit.h"
#include "MemWatch.h"
#include "RunMode.h"
#include "sea/Dialect/Sea/FloatingPoint.h"
#include "sea/Dialect/Sea/FpOps.h"
#include "sea/Dialect/Sea/SeaDialect.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Dialect/Sea/Semantics.h"
#include "sea/Dialect/Sea/Uf.h"
#include "sea/Dialect/SeaImp/SeaImpDialect.h"
#include "sea/Expr/AckCellsPlan.hh"
#include "sea/Expr/AckRelax.hh"
#include "sea/Expr/Ackermann.hh"
#include "sea/Expr/Arena/ArenaCompare.hh"
#include "sea/Expr/Arena/RewriteLog.hh"
#include "sea/Expr/Arena/TermsIO.hh"
#include "sea/Expr/CanonicalSums.hh"
#include "sea/Expr/ExprAPInt.hh"
#include "sea/Expr/ExprMlir.hh"
#include "sea/Expr/FlatArrayAckermann.hh"
#include "sea/Expr/InitialWords.hh"
#include "sea/Expr/ReadCells.hh"
#include "sea/Expr/RewriteBench.hh"
#include "sea/Expr/ScopedMarks.hh"
#include "sea/Expr/SeaMRules.hh"
#include "sea/Expr/Smt/Yices2SolverImpl.hh"
#include "sea/Expr/SumNames.hh"
#include "sea/Expr/UfAckermann.hh"
#ifdef WITH_BITWUZLA
#include "sea/Expr/Smt/BitwuzlaSolverImpl.hh"
#endif
#include "sea/Expr/Smt/ArenaSolver.hh"
#include "sea/Expr/Smt/EZ3.hh"
#include "sea/Expr/Smt/LogicGuard.h"
#include "sea/Expr/Smt/SolverFactory.h"
#include "sea/Expr/Smt/Z3.hh"
#include "sea/Expr/Smt/Z3Error.h"
#include "sea/Interp/ParseInput.h"
#include "sea/Support/AgentGuide.h"
#include "sea/Support/Assume.h"
#include "sea/Support/Diag.h"
#include "sea/Support/ExpensiveChecks.h"
#include "sea/Support/HelpPages.h"
#include "sea/Support/InstallLayout.h"
#include "sea/Support/Log.h"
#include "sea/Support/Output.h"
#include "sea/Support/ProcMem.h"
#include "sea/Support/Stats.h"
#include "sea/Support/Timer.h"
#include "sea/Support/Version.h"
#include "sea/Support/WriteFile.h"
#include "sea/Transforms/AssumeFold.h"
#include "sea/Transforms/InlineCalls.h"
#include "sea/Transforms/InlineLoops.h"
#include "sea/Transforms/InlineProcs.h"
#include "sea/Transforms/Lcssa.h"
#include "sea/Transforms/Lemmas.h"
#include "sea/Transforms/Link.h"
#include "sea/Transforms/Passes.h"
#include "sea/Transforms/PruneEdges.h"
#include "sea/Transforms/RangeFold.h"
#include "sea/Transforms/SummarizeLoops.h"
#include "sea/Transforms/Unroll.h"
#include "sea/Transforms/UnrollLoops.h"

#include "mlir/Pass/PassManager.h"
#include "sea/VC/FoldTopEqs.h"
#include "sea/VC/Reach.h"
#include "sea/VC/Replay.h"
#include "sea/VC/Split.h"
#include "sea/VC/VCGen.h"

#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <map>
#include <new>
#include <set>
#include <sstream>
#include <sys/mman.h>
#include <sys/resource.h>
#include <unistd.h>

#ifdef WITH_YICES2
#include "yices.h"
#endif

#include "mlir/IR/AsmState.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/MLIRContext.h"
#include "mlir/IR/Matchers.h"
#include "mlir/Parser/Parser.h"
#include "mlir/Support/Timing.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/ADT/StringSwitch.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/ErrorHandling.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Format.h"
#include "llvm/Support/FormatVariadic.h"
#include "llvm/Support/InitLLVM.h"
#include "llvm/Support/JSON.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/StringSaver.h"
#include "llvm/Support/raw_ostream.h"

#include "CutCheck.h"

using namespace mlir;
using namespace llvm;
using sea::vcrun::Answer;
using sea::vcrun::CompanionMode;
using sea::vcrun::RetryReason;
using sea::vcrun::RunKind;
using sea::vcrun::RunMode;
using sea::vcrun::RunOutcome;
using sea::vcrun::Status;

// The --help categories: one per docs page docs/agents/sea-vc/<name>.md
// (the option details); --agent gives the workflows.
static cl::OptionCategory
    catSolve("solve: solvers and limits (docs/agents/sea-vc/solve.md)");
static cl::OptionCategory
    catSmt2("smt2: the query as SMT-LIB (docs/agents/sea-vc/smt2.md)");
static cl::OptionCategory
    catEncode("encode: shape of the VC (docs/agents/sea-vc/encode.md)");
static cl::OptionCategory
    catLower("lower: the lowering (docs/agents/sea-vc/lower.md)");
static cl::OptionCategory
    catUnroll("unroll: loops (docs/agents/sea-vc/unroll.md)");
static cl::OptionCategory catMemory(
    "memory: memory and pointer encodings (docs/agents/sea-vc/memory.md)");
static cl::OptionCategory catSeam("seam: SeaM (docs/agents/sea-vc/seam.md)");
static cl::OptionCategory catAckermann(
    "ackermann: the Ackermann lowering (docs/agents/sea-vc/ackermann.md)");
static cl::OptionCategory
    catChecks("checks: discharge jobs (docs/agents/sea-vc/checks.md)");
static cl::OptionCategory
    catSplit("split: case splitting (docs/agents/sea-vc/split.md)");
static cl::OptionCategory
    catReach("reach: reachability (docs/agents/sea-vc/reach.md)");
static cl::OptionCategory
    catReplay("replay: replay and prints (docs/agents/sea-vc/replay.md)");
static cl::OptionCategory
    catOutput("output: output and logs (docs/agents/sea-vc/output.md)");
static cl::OptionCategory
    catSlow("slow: slow runs and blowups (docs/agents/sea-vc/slow.md)");
static cl::OptionCategory
    catConfig("config: config files (docs/agents/sea-vc/config.md)");
static cl::OptionCategory catUf("uf: uninterpreted functions, axioms, FP math "
                                "ops (docs/agents/sea-vc/uf.md)");
// the help pages (sea-vc --help-page=<page>, sea/Support/HelpPages.h): every
// category above; --help lists the options marked sea::helpMain, a page the
// other visible ones of its category and those marked sea::helpPageOnly
static cl::OptionCategory *const helpPageCategories[] = {
    &catSolve,  &catSmt2,      &catEncode, &catLower, &catUnroll, &catMemory,
    &catSeam,   &catAckermann, &catChecks, &catSplit, &catReach,  &catReplay,
    &catOutput, &catSlow,      &catConfig, &catUf};
static cl::opt<std::string>
    inputFilename(cl::Positional, cl::desc("<input .mlir>"), cl::init("-"));

static cl::opt<std::string> programName(
    "program",
    cl::desc("Program to check; default: the only one (several: an error)"),
    cl::value_desc("name"), sea::helpMain, cl::cat(catSolve));

static cl::list<std::string> linkFiles(
    "link",
    cl::desc("Side file of sea.func macros to link (repeatable); default none"),
    cl::value_desc("file"), sea::helpMain, cl::cat(catSolve));

static cl::opt<bool> linkOverrideUf(
    "link-override-uf",
    cl::desc("With --link: a definition replaces a sea.uf declaration of its "
             "name (warning link.uf-overridden); axioms over it are "
             "proved as lemmas against the body (sea-vc); default off: "
             "link.uf-defined"),
    sea::helpPageOnly, cl::cat(catUf));

using sea::solver::Backend;
static cl::opt<Backend>
    backend("solver", cl::desc("Backend of the verdict; default z3"),
            cl::init(Backend::Z3),
            cl::values(clEnumValN(Backend::Z3, "z3", "z3 (default)"),
                       clEnumValN(Backend::Yices, "yices", "Yices 2"),
                       clEnumValN(Backend::Bitwuzla, "bitwuzla",
                                  "Bitwuzla (if built with BITWUZLA_ROOT)"),
                       clEnumValN(Backend::Arena, "arena",
                                  "arena rewrite, then z3 (experiment; "
                                  "docs/design/QfbvDriver.md)")),
            sea::helpMain, cl::cat(catSolve));

/// --solver=arena: the solver of the verdict and of the reach, --ack-relax
/// and --split part checks; z3 for the auxiliary checks
static cl::opt<std::string> arenaEffort(
    "arena-effort",
    cl::desc("With --solver=arena: rewrite effort, full (default) or fast"),
    cl::init("full"), cl::cat(catSolve), sea::helpPageOnly);

static cl::opt<bool> arenaDropDefs(
    "arena-drop-defs",
    cl::desc("With --solver=arena: drop unused definitions last; default off"),
    cl::init(false), cl::cat(catSolve), sea::helpPageOnly);

static cl::opt<std::string>
    arenaSolverLog("arena-log",
                   cl::desc("With --solver=arena: write each rewrite's "
                            "certificate log (<prefix>.*)"),
                   cl::value_desc("prefix"), cl::init(""), cl::cat(catSolve),
                   sea::helpPageOnly);

/// z3 or the arena backend (z3 behind the rewrite): the z3 limits and
/// settings apply
static bool z3Family() {
  return backend == Backend::Z3 || backend == Backend::Arena;
}

/// The backend of the auxiliary checks (--seam-check, --narrow-check, ...):
/// the verdict's, but z3 for --solver=arena
static Backend auxBackend() {
  return backend == Backend::Arena ? Backend::Z3 : backend;
}

static cl::opt<bool> smt2(
    "smt2",
    cl::desc("Print the query as SMT-LIB and exit (no solver); default off"),
    cl::init(false), sea::helpMain, cl::cat(catSmt2));

static cl::opt<bool>
    terms("terms",
          cl::desc("Print the query in the arena term format and exit; "
                   "default off"),
          cl::cat(catSmt2), cl::init(false));

static cl::opt<bool> termsArrays(
    "terms-arrays",
    cl::desc("With --terms: select, store and const-array of bit-vector "
             "arrays in the arrays layer (`sea-terms 2 bv arrays`, "
             "docs/design/ArenaFormat.md); default off"),
    cl::cat(catSmt2), cl::init(false), sea::helpPageOnly);

/// --smt2 or --terms: stdout is the query, the statistics go to stderr
static bool queryOut() { return smt2 || terms; }

static cl::opt<sea::solver::Smt2Dialect> smt2Dialect(
    "smt2-dialect",
    cl::desc("SMT-LIB of --smt2 / --split-smt2 / --ack-relax-smt2; default z3"),
    cl::init(sea::solver::Smt2Dialect::Native),
    cl::values(
        clEnumValN(
            sea::solver::Smt2Dialect::Native, "z3",
            "z3's query and names (default); non-portable constructs warned"),
        clEnumValN(
            sea::solver::Smt2Dialect::Portable, "portable",
            "z3-only predicates expanded exactly (z3, Yices, Bitwuzla)")),
    cl::cat(catSmt2));

static cl::opt<unsigned>
    unrollBound("unroll",
                cl::desc("With --lower: unroll loops to k head executions "
                         "(loops need it); default none"),
                cl::value_desc("k"), cl::init(0), sea::helpMain,
                cl::cat(catUnroll));

static cl::list<std::string>
    unrollAt("unroll-at",
             cl::desc("With --unroll: bound of one loop, <head id>=<k> "
                      "(repeatable); default none"),
             cl::value_desc("head=k"), cl::cat(catUnroll));

static cl::opt<std::string> unrollBoundsFile(
    "unroll-bounds",
    cl::desc("With --unroll: per-loop bounds from a loops file; default none"),
    cl::value_desc("file"), cl::cat(catUnroll));

static cl::opt<std::string>
    unrollLoopsOut("unroll-loops-out",
                   cl::desc("Write the loops file (heads, bounds; reached cuts "
                            "after a cut check); default none"),
                   cl::value_desc("file"), cl::cat(catUnroll));

static cl::list<std::string>
    cutQueryArgs("x-cut-query-arg", cl::Hidden,
                 cl::desc("Test only: an option for the cut query's job only"),
                 cl::cat(catUnroll));

static cl::opt<std::string> diagKindPrefix(
    "x-diag-kind-prefix", cl::Hidden,
    cl::desc("Internal: prefix every diagnostic kind (the cut query's job)"),
    cl::cat(catUnroll));

static cl::opt<unsigned>
    cutQueryFromRound("x-cut-query-from-round", cl::Hidden,
                      cl::desc("Test only: --x-cut-query-arg from this round; "
                               "default 0 (every round)"),
                      cl::init(0), cl::cat(catUnroll));

static cl::opt<bool>
    unrollCheckCuts("unroll-check-cuts",
                    cl::desc("With --unroll: after unsat, is a cut reachable? "
                             "(exit 9 if so); default off"),
                    cl::init(false), cl::cat(catUnroll));

static cl::opt<bool>
    summarizeLoopsOpt("summarize-loops",
                      cl::desc("With --lower: summarized loops become their "
                               "obligations; default off"),
                      cl::init(false), cl::cat(catUnroll));

static cl::opt<bool> lower(
    "lower",
    cl::desc("Run the VC lowering first (sea-opt --sea-vc-lower); default off"),
    cl::init(false), sea::helpMain, cl::cat(catLower));

static cl::opt<bool>
    lowerOpt("lower-opt",
             cl::desc("With --lower: cse / canonicalize; default on"),
             cl::init(true), cl::cat(catLower), sea::helpPageOnly);

static cl::opt<sea::RangeFoldMode> rangeFoldOpt(
    "range-fold",
    cl::desc(
        "With --lower: fold conditions settled by integer ranges; default off"),
    cl::values(
        clEnumValN(sea::RangeFoldMode::Off, "off", "not run (default)"),
        clEnumValN(sea::RangeFoldMode::Fold, "on", "fold"),
        clEnumValN(sea::RangeFoldMode::Check, "check",
                   "the paranoid job: assert every fold, drop the asserts")),
    cl::init(sea::RangeFoldMode::Off), cl::cat(catLower));

static cl::opt<unsigned>
    expandMemMoveOpt("expand-memmove",
                     cl::desc("With --lower: memmove of constant length <= K "
                              "as loads + stores; default 0"),
                     cl::value_desc("K"), cl::init(0), cl::cat(catLower));

static cl::opt<unsigned>
    boxAllExpandOpt("box-all-expand",
                    cl::desc("With --lower: expand a constant sea.box.all of "
                             "<= K indices; default 16"),
                    cl::value_desc("K"), cl::init(sea::kBoxAllExpandDefault),
                    cl::cat(catLower), sea::helpPageOnly);

static cl::opt<bool> mergeWitnessesOpt(
    "merge-witnesses",
    cl::desc("With --lower: box.all indices share one nondet; sets "
             "--box-all-expand=0 unless given; default off"),
    cl::init(false), cl::cat(catLower));

static cl::list<std::string>
    lowerDisable("lower-disable",
                 cl::desc("With --lower: leave out passes (sccp,cse,"
                          "canonicalize,assume-fold,prune-edges,"
                          "normalize-bool)"),
                 cl::value_desc("pass,..."), cl::CommaSeparated,
                 cl::cat(catLower), sea::helpPageOnly);

static cl::opt<std::string> placeOut(
    "place-out",
    cl::desc("With --lower: write the placement of the objects to this file"),
    cl::value_desc("file"), cl::cat(catLower), sea::helpPageOnly);

static cl::opt<std::string>
    printLowered("print-lowered",
                 cl::desc("Write the program the VC encodes (VC names) to this "
                          "file; default none"),
                 cl::value_desc("file"), sea::helpMain, cl::cat(catLower));

static cl::opt<std::string>
    placeIn("place-in",
            cl::desc("With --lower: place the objects at this file's bases"),
            cl::value_desc("file"), cl::cat(catLower), sea::helpPageOnly);

static cl::opt<std::string>
    symbolicSizeOpt("symbolic-size",
                    cl::desc("With --lower: symbolic-size room: assume "
                             "(default), assert, refuse"),
                    cl::value_desc("mode"), cl::init("assume"),
                    cl::cat(catLower));

static cl::opt<uint64_t>
    maxSymbolicSizeOpt("max-symbolic-size",
                       cl::desc("With --lower: room of a symbolic-size "
                                "allocation, units; default 4096"),
                       cl::value_desc("N"),
                       cl::init(sea::kPlaceMaxSymbolicSize), cl::cat(catLower),
                       sea::helpPageOnly);

static cl::opt<std::string> placeSlotsOpt(
    "place-slots",
    cl::desc(
        "With --lower: object placement aligned (default) or none (packed)"),
    cl::value_desc("aligned|none"), cl::init("aligned"), cl::cat(catLower),
    sea::helpPageOnly);

static cl::opt<uint64_t> placeRedzoneOpt(
    "place-redzone",
    cl::desc(
        "With --lower: free units after every object; default 1 (at least 1)"),
    cl::value_desc("units"), cl::init(sea::kPlaceRedzoneDefault),
    cl::cat(catLower), sea::helpPageOnly);

static cl::opt<sea::PtrMetaAddr> ptrMetaAddrOpt(
    "ptr-meta-addr",
    cl::desc(
        "With --lower: address companion of pointer metadata; default off"),
    cl::values(
        clEnumValN(sea::PtrMetaAddr::Off, "off",
                   "no address companion (default): the queries of a pointer "
                   "loaded from memory rest on the named assumption "
                   "ptr-meta-intact (the cell holds the bytes of the pointer "
                   "whose metadata it holds; an integer store or a partial "
                   "pointer store over a pointer leaves the old metadata, "
                   "with --ptr-meta-root=free a cell no pointer was stored "
                   "to has free metadata), "
                   "`assume.ptr-meta-intact: unchecked=<n> loads=<n>`, and "
                   "--check-inb lists it in under="),
        clEnumValN(sea::PtrMetaAddr::Check, "check",
                   "a third companion, the address the metadata belongs "
                   "to, stored and copied with the others; every bounds "
                   "check of --check-inb also requires that the pointer's "
                   "address is that one (a stale metadata fails the check); "
                   "the checks rest on ptr-int-copy-inb (pointer bytes that "
                   "reach another pointer's cell other than whole come from "
                   "pointers in their object or one past their end) when "
                   "the program has an integer load and an integer write of "
                   "a pointer-holding memory, or a pointer store / memmove "
                   "into one that may cover part of a stored pointer (no "
                   "align or align below the pointer's size, or a memmove "
                   "length that is not a constant multiple of it), "
                   "`assume.ptr-int-copy-inb: checked=<n> int-loads=<n> "
                   "partial-ptr-writes=<n>`")),
    cl::init(sea::PtrMetaAddr::Off), cl::cat(catMemory), sea::helpPageOnly);

static cl::opt<sea::PtrMetaRoot> ptrMetaRootOpt(
    "ptr-meta-root",
    cl::desc(
        "With --lower: metadata of never-written pointer cells; default zero"),
    cl::values(
        clEnumValN(sea::PtrMetaRoot::Zero, "zero",
                   "constant 0 (default), the metadata of a pointer made "
                   "from an integer: a pointer loaded from a never-written "
                   "cell has size 0 and is not dereferenceable (an assume "
                   "that it is blocks; warning fat.ptr-load-unwritten); "
                   "without integer writes and partial pointer writes into "
                   "a pointer-holding memory, the queries of loaded "
                   "pointers need no ptr-meta-intact"),
        clEnumValN(sea::PtrMetaRoot::Free, "free",
                   "unconstrained: the program's own assumes about such a "
                   "pointer constrain them, and the queries of loaded "
                   "pointers rest on ptr-meta-intact")),
    cl::init(sea::PtrMetaRoot::Zero), cl::cat(catMemory), sea::helpPageOnly);

static cl::opt<bool> addr0IsNull(
    "addr0-is-null",
    cl::desc("In replays: address 0 is null (named assumption); default on"),
    cl::init(true), cl::cat(catLower), sea::helpPageOnly);

enum class MemhavocNull { Noop, Error };
static cl::opt<MemhavocNull> memhavocNull(
    "memhavoc-null", cl::desc("sea.memhavoc of null: noop (default) or error"),
    cl::values(clEnumValN(MemhavocNull::Noop, "noop", "a no-op"),
               clEnumValN(MemhavocNull::Error, "error",
                          "a memory-safety error")),
    cl::init(MemhavocNull::Noop), cl::cat(catLower), sea::helpPageOnly);

static cl::opt<bool>
    replayOriginalOpt("replay-original",
                      cl::desc("On sat: also replay the input program "
                               "(exit 6 if it differs); default off"),
                      cl::init(false), cl::cat(catReplay));

static cl::opt<unsigned>
    widenMemory("widen-memory",
                cl::desc("With --lower: byte memories -> aligned words of <= k "
                         "bytes; 0 (default): off"),
                cl::init(0), cl::cat(catLower));

static cl::opt<bool>
    widenMemoryPerClass("widen-memory-per-class",
                        cl::desc("With --widen-memory: word size per memory; "
                                 "default true (false: k only)"),
                        cl::init(true), cl::cat(catLower), sea::helpPageOnly);

static cl::opt<sea::JoinEncoding> joinEncoding(
    "vc-join", cl::desc("How joins define block arguments; default ite"),
    cl::values(clEnumValN(sea::JoinEncoding::Ite, "ite",
                          "ite over the incoming edges (default)"),
               clEnumValN(sea::JoinEncoding::Eq, "eq",
                          "fresh constant, guarded equality per edge")),
    cl::init(sea::JoinEncoding::Ite), cl::cat(catEncode), sea::helpPageOnly);

static cl::opt<bool>
    vcJoinCases("vc-join-cases",
                cl::desc("Experimental: build ite joins as cases terms (same "
                         "query); default off"),
                cl::init(false), cl::cat(catEncode), sea::helpPageOnly);

static cl::opt<bool>
    vcCasesReorder("vc-cases-reorder",
                   cl::desc("Experimental, needs --vc-join-cases: merge "
                            "equal-value pairs; default off"),
                   cl::init(false), cl::cat(catEncode), sea::helpPageOnly);

static cl::opt<bool>
    vcCasesDropDefault("vc-cases-drop-default",
                       cl::desc("Experimental, needs --vc-join-cases: drop "
                                "default-value pairs; default off"),
                       cl::init(false), cl::cat(catEncode), sea::helpPageOnly);

static cl::opt<bool>
    seamWide("seam-wide",
             cl::desc("With --seam: one width term per wide access; "
                      "experimental; default off"),
             cl::init(false), cl::cat(catSeam));

enum class SeamBoxSet { Symbolic, All };
static cl::opt<SeamBoxSet> seamBoxSet(
    "seam-box-set",
    cl::desc("With --seam: sea.box.set ops kept as mgen terms; default all"),
    cl::values(clEnumValN(SeamBoxSet::Symbolic, "symbolic",
                          "those of a count that is not a constant (a "
                          "constant count is expanded)"),
               clEnumValN(SeamBoxSet::All, "all",
                          "every one, constant counts too (default)")),
    cl::init(SeamBoxSet::All), cl::cat(catSeam), sea::helpPageOnly);

enum class WordsMode { Off, Auto, All };
static cl::opt<WordsMode> seamWords(
    "seam-words",
    cl::desc("With --seam: initial byte memories as 8-byte word arrays; "
             "default off"),
    cl::values(
        clEnumValN(WordsMode::Off, "off", "never (default)"),
        clEnumValN(WordsMode::Auto, "auto",
                   "arrays whose aligned 8-byte reads cover the other reads"),
        clEnumValN(WordsMode::All, "all", "every eligible array")),
    cl::init(WordsMode::Off), cl::cat(catSeam));

static cl::opt<std::string>
    ackDumpPairs("ack-dump-pairs",
                 cl::desc("With Ackermann on: write lowered reads and "
                          "constrained pairs to a file; default none"),
                 cl::value_desc("file"), cl::cat(catAckermann));

static cl::opt<bool>
    wordsCheck("words-check",
               cl::desc("With --seam-words: check word vs byte query (exit 2 "
                        "if they differ); default off"),
               cl::init(false), cl::cat(catSeam));
static cl::opt<unsigned>
    wordsCheckTimeout("words-check-timeout",
                      cl::desc("Seconds for --words-check; default 60"),
                      cl::init(60), cl::cat(catSeam), sea::helpPageOnly);
static cl::opt<uint64_t>
    wordsCheckRlimit("words-check-rlimit",
                     cl::desc("z3 rlimit for --words-check; 0 (default): none"),
                     cl::init(0), cl::value_desc("n"), cl::cat(catSeam),
                     sea::helpPageOnly);

static cl::opt<bool> checkAlign(
    "check-align",
    cl::desc(
        "With --lower: A-ALIGN job, assert every align promise; default off"),
    cl::init(false), cl::cat(catChecks));

static cl::opt<bool>
    checkInb("check-inb",
             cl::desc("A-INB job: bounds-check every access (needs --lower "
                      "--seam --ackermannize=off); default off"),
             cl::init(false), sea::helpMain, cl::cat(catChecks));
static cl::opt<std::string>
    checkInbDir("check-inb-dir",
                cl::desc("With --check-inb: keep parts and outputs in this "
                         "directory; default none"),
                cl::value_desc("dir"), cl::init(""), cl::cat(catChecks));
static cl::opt<bool> checkInbStatic(
    "check-inb-static",
    cl::desc(
        "With --check-inb: discharge constant checks statically; default on"),
    cl::init(true), cl::cat(catChecks), sea::helpPageOnly);
static cl::opt<bool> checkInbKeep(
    "check-inb-keep",
    cl::desc("With --check-inb: keep the temporary job directory and print it"),
    cl::init(false), cl::cat(catChecks), sea::helpPageOnly);
static cl::opt<sea::RangeFoldMode> checkInbRangeFold(
    "check-inb-range-fold",
    cl::desc("With --check-inb: sea-range-fold on the program with every "
             "check, before the split (the earlier checks are facts); "
             "default on"),
    cl::values(clEnumValN(sea::RangeFoldMode::Off, "off", "not run"),
               clEnumValN(sea::RangeFoldMode::Fold, "on", "fold (default)"),
               clEnumValN(sea::RangeFoldMode::Check, "check",
                          "the paranoid job: check every fold the job's range "
                          "fold makes, instead of the bounds")),
    cl::init(sea::RangeFoldMode::Fold), cl::cat(catChecks), sea::helpPageOnly);
static cl::opt<unsigned> checkInbMaxTime(
    "check-inb-max-time",
    cl::desc("With --check-inb: start no part after this many s (a part not "
             "started: result=skipped reason=max-time); 0 (default): none"),
    cl::value_desc("s"), cl::init(0), cl::cat(catChecks), sea::helpPageOnly);

static cl::opt<bool> recoverAsserts(
    "recover-asserts",
    cl::desc("With --lower: one assert per sassert site of SeaHorn's error "
             "block; default off"),
    cl::init(false), sea::helpMain, cl::cat(catChecks));
static cl::opt<bool> recoverAssertsMarkers(
    "recover-asserts-markers",
    cl::desc("With --recover-asserts: other asserts are markers (mode B); "
             "default off"),
    cl::init(false), cl::cat(catChecks), sea::helpPageOnly);
static cl::opt<bool> splitAssertsOpt(
    "split-asserts",
    cl::desc("With --lower: one part per assert, earlier asserts assumed; "
             "default off"),
    cl::init(false), sea::helpMain, cl::cat(catChecks));
static cl::opt<std::string> splitAssertsDir(
    "split-asserts-dir",
    cl::desc("With --split-asserts: keep parts and outputs in this "
             "directory; default none"),
    cl::value_desc("dir"), cl::init(""), cl::cat(catChecks), sea::helpPageOnly);
static cl::opt<std::string> splitAssertsOnly(
    "split-asserts-only",
    cl::desc("With --split-asserts: check only the assert selected by the "
             "fields of its part line (name=, at=, inlined-at=, conjunct=, "
             "ctx=, part=; a lone word is a name); default all"),
    cl::value_desc("selector"), cl::init(""), cl::cat(catChecks),
    sea::helpPageOnly);
static cl::opt<unsigned> splitAssertsMaxTime(
    "split-asserts-max-time",
    cl::desc("With --split-asserts: start no part after this many s (a "
             "part not started: result=skipped reason=max-time); 0 "
             "(default): none"),
    cl::value_desc("s"), cl::init(0), cl::cat(catChecks), sea::helpPageOnly);
static cl::opt<std::string> abstractIn(
    "abstract-in",
    cl::desc("A --split-asserts part: the abstract program its SeaM replay "
             "failure is classified on; set by the job"),
    cl::value_desc("file"), cl::init(""), cl::cat(catChecks), cl::Hidden);
static cl::opt<bool> splitAssertsLog(
    "split-asserts-log",
    cl::desc("With --split-asserts: print the assumed asserts per part; "
             "default off"),
    cl::init(false), cl::cat(catChecks));

static cl::opt<bool> checkPtrIndex(
    "check-ptr-index",
    cl::desc(
        "With --lower: assert every used GEP no-wrap promise; default off"),
    cl::init(false), cl::cat(catChecks));

static cl::opt<bool> checkShadowStart(
    "check-shadow-start",
    cl::desc("With --lower: assert that no range op of a pointer-keyed "
             "shadow memory starts before its object; default off"),
    cl::init(false), cl::cat(catChecks), sea::helpPageOnly);

static cl::opt<bool>
    vcTypecheck("vc-typecheck",
                cl::desc("Type-check the query before the solver (error "
                         "vc.ill-typed); default on"),
                cl::init(true), cl::cat(catEncode), sea::helpPageOnly);

enum class PtrMode { Auto, Opaque, Address };
static cl::opt<PtrMode> ptrMode(
    "ptr-mode", cl::desc("Pointer model; default auto"),
    cl::values(
        clEnumValN(PtrMode::Auto, "auto",
                   "address mode iff the program has an int-to-ptr (default)"),
        clEnumValN(PtrMode::Opaque, "opaque",
                   "opaque pointers; an int-to-ptr is the error "
                   "vc.int-to-ptr"),
        clEnumValN(PtrMode::Address, "address", "address mode")),
    cl::init(PtrMode::Auto), cl::cat(catMemory));

static cl::opt<bool>
    ptrIntIdiom("ptr-int-idiom",
                cl::desc("Rewrite pointer-or-null integer idioms (assume "
                         "ptrint-provenance); default off"),
                cl::init(false), cl::cat(catLower), sea::helpPageOnly);

static cl::opt<bool> vcTypecheckPlant(
    "vc-typecheck-plant", cl::Hidden,
    cl::desc("Test only: conjoin an ill-typed term to the query"),
    cl::init(false), cl::cat(catEncode));

static cl::opt<bool> checkPtrIndexAssumeAsserts(
    "check-ptr-index-assume-asserts", sea::helpPageOnly,
    cl::desc("Diagnostic for --check-ptr-index: asserts become assumes"),
    cl::init(false), cl::cat(catChecks));

static cl::opt<bool> widenMemoryReport(
    "widen-memory-report",
    cl::desc(
        "With --widen-memory: a remark per memory, widened or not and why"),
    cl::init(false), cl::cat(catLower), sea::helpPageOnly);

static cl::opt<std::string> z3Tactic(
    "z3-tactic",
    cl::desc("z3 tactic of the verdict; default z3's own (--solver=arena: "
             "postblast)"),
    cl::init("default"), cl::cat(catSolve));

static cl::opt<std::string> z3Logic(
    "z3-logic",
    cl::desc(
        "z3 solver for this SMT-LIB logic (e.g. QF_BV); default: z3's probe"),
    cl::value_desc("logic"), cl::init(""), cl::cat(catSolve));

static cl::opt<bool> z3PlantError(
    "z3-plant-error",
    cl::desc("Test only: an invalid z3 API call when a z3 solver is made"),
    cl::init(false), cl::Hidden, cl::cat(catSolve));

static cl::list<std::string>
    z3Params("z3-param",
             cl::desc("Global z3 parameter key=value (repeatable or "
                      "comma-separated); default none"),
             cl::CommaSeparated, cl::value_desc("key=value"), sea::helpMain,
             cl::cat(catSolve));

static cl::opt<unsigned> z3AigMaxMemory(
    "z3-aig-max-memory",
    cl::desc("z3 tactic.qfbv.aig.max_memory, MB; default z3's 300"),
    cl::value_desc("MB"), cl::cat(catSolve));

static cl::opt<bool>
    sinkAssumes("sink-assumes",
                cl::desc("One assume of the path's assumes before the assert "
                         "(exact); default off"),
                cl::init(false), cl::cat(catLower));

static cl::list<std::string> yicesParams(
    "yices-param",
    cl::desc("With --solver=yices: search parameter key=value; default Yices'"),
    cl::CommaSeparated, cl::value_desc("key=value"), cl::cat(catSolve),
    sea::helpPageOnly);

static cl::list<std::string>
    yicesConfig("yices-config",
                cl::desc("With --solver=yices: context config key=value; "
                         "default general context"),
                cl::CommaSeparated, cl::value_desc("key=value"),
                cl::cat(catSolve), sea::helpPageOnly);

static cl::opt<std::string> yicesLogic(
    "yices-logic",
    cl::desc("With --solver=yices: context for this logic; default none"),
    cl::init(""), cl::cat(catSolve), sea::helpPageOnly);

enum class MemEncoding { Array, Lambda };
static cl::opt<MemEncoding> memEncoding(
    "mem", cl::desc("Memory encoding: array (default) or lambda"),
    cl::values(
        clEnumValN(MemEncoding::Array, "array",
                   "SMT arrays (default; --seam rewrites them)"),
        clEnumValN(
            MemEncoding::Lambda, "lambda",
            "SeaHorn's lambda encoding (z3 only; docs/design/Lambda.md)")),
    cl::init(MemEncoding::Array), cl::cat(catMemory));

enum class LambdaSimplify { Z3, None };
static cl::opt<LambdaSimplify> lambdaSimplify(
    "lambda-simplify",
    cl::desc("--mem=lambda: simplifier of written values; default z3"),
    cl::values(clEnumValN(LambdaSimplify::Z3, "z3",
                          "z3's simplifier, one cache per VC (SeaHorn's "
                          "--horn-bv2-simplify; default)"),
               clEnumValN(LambdaSimplify::None, "none", "none")),
    cl::init(LambdaSimplify::Z3), cl::cat(catMemory), sea::helpPageOnly);

static cl::opt<unsigned> lambdaSimplifyEvery(
    "lambda-simplify-every",
    cl::desc("--mem=lambda: simplify every k-th write; default 1"), cl::init(1),
    cl::cat(catMemory), sea::helpPageOnly);

static cl::opt<bool>
    lambdaCheckScopes("lambda-check-scopes",
                      cl::desc("--mem=lambda: check written values for free "
                               "bound variables; default off"),
                      cl::init(false), cl::cat(catMemory), cl::Hidden);

static cl::opt<bool> lambdaFinalSimplify(
    "lambda-final-simplify",
    cl::desc(
        "--mem=lambda: also simplify the whole query with z3; default off"),
    cl::init(false), cl::cat(catMemory), sea::helpPageOnly);

static cl::opt<bool>
    seam("seam",
         cl::desc("SeaM: object-aware rewriting of loads and "
                  "stores (needs placed objects); default off"),
         cl::init(false), sea::helpMain, cl::cat(catSeam));

static cl::opt<bool> simplifyOpt(
    "simplify",
    cl::desc("Normalize every VC term (BvRules); default off, on under --seam"),
    cl::init(false), sea::helpMain, cl::cat(catEncode));

static cl::opt<bool> simplifyArrays(
    "simplify-arrays",
    cl::desc("With --simplify (no --seam): the flat array rules, select / "
             "store / const-array as the SMT-LIB array theory, premise-free: "
             "every read walked down to a read of a base array "
             "(docs/design/RewriteLog.md \"Arrays\"); default off"),
    cl::init(false), cl::cat(catEncode), sea::helpPageOnly);

static cl::opt<bool> simplifyAckermann(
    "simplify-ackermann",
    cl::desc("With --simplify-arrays: after the pass, replace every base "
             "array that is only read by its reads, one fresh constant per "
             "cell and a consistency lemma per pair of cells the index "
             "decision leaves open (equisatisfiable; the step `ack` of "
             "--rewrite-log, docs/design/ArrayAckermann.md); default off"),
    cl::init(false), cl::cat(catEncode), sea::helpPageOnly);

static cl::opt<bool> simplifyFixpointCheck(
    "simplify-fixpoint-check",
    cl::desc("With --simplify: rewrite the simplified query again with a "
             "fresh rewriter and report whether it is a fixpoint "
             "(simplify.fixpoint, simplify.fixpoint-firings: the rule calls "
             "that changed a term; simplify.fixpoint-counters: the second "
             "pass's nonzero counters); needs --simplify; default off"),
    cl::init(false), cl::cat(catEncode), cl::Hidden);

static cl::opt<bool>
    seamSimplify("seam-simplify",
                 cl::desc("With --seam: the --simplify rules; default on"),
                 cl::init(true), cl::cat(catSeam), sea::helpPageOnly);

static cl::opt<bool> ackStride("ack-stride",
                               cl::desc("With --seam: Ackermann stride rule "
                                        "(trusted GEP promises); default on"),
                               cl::init(true), cl::cat(catAckermann),
                               sea::helpPageOnly);

static cl::opt<bool>
    ackDecider("ack-decider",
               cl::desc("Ackermann difference decider (exact); default on"),
               cl::init(true), cl::cat(catAckermann), sea::helpPageOnly);

static cl::opt<unsigned> ackDeciderLeaves(
    "ack-decider-leaves",
    cl::desc("--ack-decider: leaves per index node; default 256"),
    cl::init(256), cl::cat(catAckermann), sea::helpPageOnly);

static cl::opt<unsigned> ackDeciderLeafPairs(
    "ack-decider-leaf-pairs",
    cl::desc("--ack-decider: leaf pairs per read pair; default 16384"),
    cl::init(16384), cl::cat(catAckermann), sea::helpPageOnly);

static cl::opt<bool> ackOwn("ack-own",
                            cl::desc("With --seam: Ackermann ownership drop "
                                     "(sat rests on A-INB); default off"),
                            cl::init(false), cl::cat(catAckermann),
                            sea::helpPageOnly);

static cl::opt<bool>
    ackArm("ack-arm",
           cl::desc("With --seam: Ackermann ARM separation; default off"),
           cl::init(false), cl::cat(catAckermann), sea::helpPageOnly);

static cl::opt<bool>
    ackCellsPlan("ack-cells-plan",
                 cl::desc("With --seam: count what cell representatives would "
                          "change; default off"),
                 cl::init(false), cl::cat(catAckermann), sea::helpPageOnly);

// --ack-cells-plan: one event per (array, object) of the plan
static sea::log::Tag logCellsPlan(
    "vc.cells-plan", 2,
    "--ack-cells-plan: per group of objects: reads by source, unknown "
    "reads, cells, arms, keep, both costs and both modes");

static cl::opt<std::string>
    ackRelax("ack-relax",
             cl::desc("Lazy Ackermann constraints (diagnosis), selector (e.g. "
                      "all); default off"),
             cl::value_desc("selector"), cl::init(""), cl::cat(catAckermann));

static cl::opt<unsigned> ackRelaxRounds(
    "ack-relax-rounds",
    cl::desc("--ack-relax: relaxed solves before the whole query; default 50"),
    cl::init(50), cl::cat(catAckermann), sea::helpPageOnly);

static cl::opt<unsigned> ackRelaxTestExpire(
    "ack-relax-test-expire",
    cl::desc("Test only: --ack-relax budget gone after this many solves"),
    cl::init(0), cl::Hidden, cl::cat(catAckermann));

enum class AckRelaxMode { Fresh, Incremental };
static cl::opt<AckRelaxMode> ackRelaxMode(
    "ack-relax-mode",
    cl::desc("--ack-relax: fresh (default) or incremental solver"),
    cl::values(clEnumValN(AckRelaxMode::Fresh, "fresh",
                          "a new solver per round"),
               clEnumValN(AckRelaxMode::Incremental, "incremental",
                          "one solver; broken candidates are asserted into "
                          "it")),
    cl::init(AckRelaxMode::Fresh), cl::cat(catAckermann), sea::helpPageOnly);

static cl::opt<std::string> ackRelaxSmt2(
    "ack-relax-smt2",
    cl::desc(
        "--ack-relax: write the last solve's query to this file; default none"),
    cl::value_desc("file"), cl::init(""), cl::cat(catAckermann));

/// vc.ackermann-inconsistent when the pairs at fault are --ack-own drops
/// (or --ack-arm's premise classes)
static constexpr const char *ownBrokenMessage =
    "the model puts two reads of different objects whose constraint "
    "--ack-own or --ack-arm dropped at one index with different cells: it "
    "breaks A-INB or A-OWN (an access through one object reaches another "
    "object's cells), or a read that does not execute lands on another "
    "object; the answer is not built on it (run without --ack-own / "
    "--ack-arm)";

static cl::opt<bool>
    narrowOffsets("narrow-offsets",
                  cl::desc("With --seam + Ackermann: compare in-object reads "
                           "at k bits (rests on A-INB); default off"),
                  cl::init(false), cl::cat(catSeam));

static cl::opt<uint64_t> narrowCheckRlimit(
    "narrow-check-rlimit",
    cl::desc("z3 rlimit per --narrow-check obligation; default 50000000"),
    cl::init(50000000), cl::cat(catSeam), sea::helpPageOnly);

static cl::opt<bool>
    narrowCheck("narrow-check",
                cl::desc("With --narrow-offsets: prove each narrowed index "
                         "(exit 7 if unproven); default off"),
                cl::init(false), cl::cat(catSeam));

static cl::opt<bool>
    seamStride("seam-stride",
               cl::desc("With --seam: R-STRIDE, skip store-map entries by GEP "
                        "promises; default off"),
               cl::init(false), cl::cat(catSeam), sea::helpPageOnly);

enum class AckMode { Auto, On, Off };
static cl::opt<AckMode> ackermannize(
    "ackermannize",
    cl::desc("Lower read-only array reads to constants; default auto"),
    cl::values(
        clEnumValN(
            AckMode::Auto, "auto",
            "on when the query has no store, not with bitwuzla (default)"),
        clEnumValN(AckMode::On, "on",
                   "always (arrays used other than by select are kept)"),
        clEnumValN(AckMode::Off, "off", "never")),
    cl::init(AckMode::Auto), sea::helpMain, cl::cat(catAckermann));

// sea.fp.exp (docs/design/UninterpretedFunctions.md, section 5)
static cl::opt<unsigned> ufPairsWarn(
    "uf-pairs-warn",
    cl::desc("Warn vc.uf-pairs-large above this many functional-consistency "
             "constraints of uninterpreted functions; default 10000 "
             "(untuned)"),
    cl::init(10000), sea::helpPageOnly, cl::cat(catUf));
enum class FpMath { Refuse, Uf };
static cl::opt<FpMath>
    fpMath("fp-math",
           cl::desc("The sea.fp math ops without an exact encoding (exp, "
                    "log, rsqrt; sqrt / reciprocal with `ulp n`); default "
                    "refuse"),
           cl::values(clEnumValN(FpMath::Refuse, "refuse",
                                 "error vc.fp-op-unsupported (default)"),
                      clEnumValN(FpMath::Uf, "uf",
                                 "an uninterpreted function per (op, type, "
                                 "mode, n): bound and special values not "
                                 "encoded; a sat is replayed with the "
                                 "model's values and with run B (uf-cex:)")),
           cl::init(FpMath::Refuse), sea::helpMain, cl::cat(catUf));
// axioms over uninterpreted functions (UninterpretedFunctions.md, 9.6)
static cl::opt<bool> ufAxiomsConsistency(
    "uf-axioms-consistency",
    cl::desc("After an unsat with axiom instances: check the axioms "
             "satisfiable there (uf.axioms-vacuous); default on"),
    cl::init(true), sea::helpPageOnly, cl::cat(catUf));
// unary triggers (UninterpretedFunctions.md, 9.4): the instances of the
// axioms marked `trigger`, inserted before sea-lower-lemmas
enum class UfInstantiate { None, Unary };
static cl::opt<UfInstantiate> ufInstantiate(
    "uf-instantiate",
    cl::desc("Instances of axioms marked `trigger`: unary (default: one "
             "after each application of the trigger function) or none"),
    cl::values(clEnumValN(UfInstantiate::Unary, "unary",
                          "after each application (default)"),
               clEnumValN(UfInstantiate::None, "none", "manual only")),
    cl::init(UfInstantiate::Unary), sea::helpPageOnly, cl::cat(catUf));
static cl::opt<uint64_t> ufInstancesWarn(
    "uf-instances-warn",
    cl::desc("Warn uf.instances-large above this many triggered instances; "
             "0: never; default 1000 (untuned)"),
    cl::init(1000), sea::helpPageOnly, cl::cat(catUf));
static cl::opt<uint64_t> ufInstanceSizeWarn(
    "uf-instance-size-warn",
    cl::desc("Warn uf.instance-size-large for a triggered axiom with more "
             "ops in requires / when / ensures; 0: never; default 64 "
             "(untuned)"),
    cl::init(64), sea::helpPageOnly, cl::cat(catUf));

enum class RoArrays { Array, Uf };
static cl::opt<RoArrays> roArrays(
    "ro-arrays",
    cl::desc("Read-only arrays not lowered: array (default) or uf"),
    cl::values(clEnumValN(RoArrays::Array, "array", "arrays (default)"),
               clEnumValN(RoArrays::Uf, "uf", "uninterpreted functions")),
    cl::init(RoArrays::Array), cl::cat(catAckermann), sea::helpPageOnly);

static cl::opt<bool>
    vcFoldTopEqs("vc-fold-top-eqs",
                 cl::desc("Fold top-level facts; default on with --simplify "
                          "(and --seam)"),
                 cl::init(false), cl::cat(catEncode));

static cl::opt<sea::ConcatIte> vcFoldConcatIte(
    "vc-fold-concat-ite",
    cl::desc("With the fold: concat-ite hoist; default numeral"),
    cl::values(clEnumValN(sea::ConcatIte::Off, "off", "no hoist"),
               clEnumValN(sea::ConcatIte::Numeral, "numeral",
                          "only when every leaf is a concat of numerals and "
                          "it makes no more ites than the parts have "
                          "(default)"),
               clEnumValN(sea::ConcatIte::All, "all",
                          "wherever it applies (leaves of any kind)")),
    cl::init(sea::ConcatIte::Numeral), cl::cat(catEncode), sea::helpPageOnly);

static cl::opt<bool> foldNoBaseSkip(
    "x-fold-top-eqs-no-base-skip", cl::Hidden,
    cl::desc(
        "Test only: the fold also substitutes facts that mention an object"),
    cl::init(false), cl::cat(catEncode));

static cl::opt<bool> memLimitPlantReplay(
    "x-mem-limit-plant-replay", cl::Hidden,
    cl::desc("Test only: the replay hits the memory limit as it starts"),
    cl::init(false), cl::cat(catSlow));

static cl::opt<std::string> replayPerturb(
    "x-replay-perturb", cl::Hidden,
    cl::desc("Test only: the replay's validation flips the low bit of the "
             "model's value of every result of ops of this name"),
    cl::value_desc("op"), cl::init(""), cl::cat(catReplay));

static cl::opt<bool> modelTrailPlantSkip(
    "x-model-trail-plant-skip", cl::Hidden,
    cl::desc("Test only: the model is not extended by the fold's trail"),
    cl::init(false), cl::cat(catEncode));

static cl::opt<std::string> modelTrailOut(
    "model-trail-out",
    cl::desc("With the fold: write the model trail (JSON lines) to this file"),
    cl::value_desc("file"), cl::cat(catEncode), sea::helpPageOnly);

enum class VcDefs { Inline, Nest, Eq, Hidden };
static cl::opt<VcDefs> vcDefs(
    "vc-defs",
    cl::desc("Named address sums after Ackermann; default inline (no names)"),
    cl::values(clEnumValN(VcDefs::Inline, "inline",
                          "no names: the flat sums (default; not tuned)"),
               clEnumValN(VcDefs::Nest, "nest",
                          "no names: each shared sum is one node, its "
                          "parent's sum plus the rest (z3's simplifier "
                          "flattens it again)"),
               clEnumValN(VcDefs::Eq, "eq",
                          "names defined by top-level equations (a solver's "
                          "variable elimination may substitute them back)"),
               clEnumValN(VcDefs::Hidden, "hidden",
                          "names defined by two bvule atoms each, no "
                          "top-level equation")),
    cl::init(VcDefs::Inline), cl::cat(catEncode), sea::helpPageOnly);

static cl::opt<bool>
    vcCanonicalSums("vc-canonical-sums",
                    cl::desc("Canonical linear forms of the query sums; "
                             "default off; not with --vc-defs"),
                    cl::init(false), cl::cat(catEncode), sea::helpPageOnly);

static cl::opt<bool> solverNarySums(
    "solver-nary-sums",
    cl::desc("Give the solvers n-ary add/mul/and/or/xor terms; default off"),
    cl::init(false), cl::cat(catEncode), sea::helpPageOnly);

enum class CanonNeg { Bvnot, Sub, Auto };
static cl::opt<CanonNeg> vcCanonicalSumsNeg(
    "vc-canonical-sums-neg",
    cl::desc("With --vc-canonical-sums: negative leaves; default bvnot"),
    cl::values(clEnumValN(CanonNeg::Bvnot, "bvnot",
                          "(P + ~N) + (c+1): one adder chain (default; not "
                          "tuned)"),
               clEnumValN(CanonNeg::Sub, "sub",
                          "(P + c) - N: the subtraction kept, for a "
                          "solver's polynomial view of sums"),
               clEnumValN(CanonNeg::Auto, "auto",
                          "by the solver the query goes to (--solver; also "
                          "for --smt2): sub for Yices, bvnot for z3 and "
                          "Bitwuzla")),
    cl::init(CanonNeg::Bvnot), cl::cat(catEncode), sea::helpPageOnly);

/// --vc-canonical-sums-neg, auto resolved by the solver of the query
static expr::CanonicalSums::NegForm canonNegForm() {
  using NF = expr::CanonicalSums::NegForm;
  switch (vcCanonicalSumsNeg) {
  case CanonNeg::Sub:
    return NF::Sub;
  case CanonNeg::Auto:
    return backend == Backend::Yices ? NF::Sub : NF::Bvnot;
  case CanonNeg::Bvnot:
    break;
  }
  return NF::Bvnot;
}

static cl::opt<expr::CanonicalSums::EqForm> vcCanonicalSumsEq(
    "vc-canonical-sums-eq",
    cl::desc("With --vc-canonical-sums: balanced equalities; default balance"),
    cl::values(clEnumValN(expr::CanonicalSums::EqForm::Balance, "balance",
                          "every one (default; not tuned)"),
               clEnumValN(expr::CanonicalSums::EqForm::Unshared, "unshared",
                          "only one with a side that is a sum used once in "
                          "the query (no other use): an equality of shared "
                          "sums keeps its canonical sides"),
               clEnumValN(expr::CanonicalSums::EqForm::Keep, "keep",
                          "none: each side's sum canonical on its own")),
    cl::init(expr::CanonicalSums::EqForm::Balance), cl::cat(catEncode),
    sea::helpPageOnly);

static cl::opt<expr::CanonicalSums::InnerForm> vcCanonicalSumsInner(
    "vc-canonical-sums-inner",
    cl::desc("With --vc-canonical-sums: inner sums; default flatten"),
    cl::values(clEnumValN(expr::CanonicalSums::InnerForm::Flatten, "flatten",
                          "merged into its parent's form: one flat form per "
                          "maximal sum (default; not tuned)"),
               clEnumValN(expr::CanonicalSums::InnerForm::SharedLeaf,
                          "shared-leaf",
                          "a sum used more than once in the query is "
                          "canonical on its own, one node, and a leaf of "
                          "its parents")),
    cl::init(expr::CanonicalSums::InnerForm::Flatten), cl::cat(catEncode),
    sea::helpPageOnly);

static cl::opt<bool> dagStats(
    "dag-stats",
    cl::desc("Print the query's DAG size and nodes per operator; default off"),
    cl::init(false), cl::cat(catSlow));

static cl::opt<unsigned>
    rewriteBench("x-rewrite-bench", cl::Hidden,
                 cl::desc("Measurement only: rewrite the query N times with "
                          "the --simplify rules (rwbench.*)"),
                 cl::cat(catSlow), cl::init(0));

static cl::opt<bool>
    arenaCompare("x-arena-compare", cl::Hidden,
                 cl::desc("Measurement only: the arena BV slice against the "
                          "--simplify rewriter (arena.*)"),
                 cl::cat(catSlow), cl::init(false));

static cl::opt<std::string> arenaPolicy(
    "x-arena-policy", cl::Hidden,
    cl::desc("With --x-arena-compare: policy port (default), dag or reject"),
    cl::cat(catSlow), cl::init("port"));

static cl::opt<bool> arenaNoRevisit(
    "x-arena-no-revisit", cl::Hidden,
    cl::desc(
        "With --x-arena-compare: no wake of rejected candidates on new nodes"),
    cl::cat(catSlow), cl::init(false));

static cl::opt<bool>
    arenaNoFanoutRevisit("x-arena-no-fanout-revisit", cl::Hidden,
                         cl::desc("With --x-arena-compare: no wake of rejected "
                                  "candidates on fanout changes"),
                         cl::cat(catSlow), cl::init(false));

static cl::opt<bool>
    arenaNoLookahead("x-arena-no-lookahead", cl::Hidden,
                     cl::desc("With --x-arena-compare: cost every step alone"),
                     cl::cat(catSlow), cl::init(false));

static cl::opt<std::string> arenaTies(
    "x-arena-ties", cl::Hidden,
    cl::desc("With --x-arena-policy=dag: tie order id, term or walk"),
    cl::cat(catSlow),
    cl::init(expr::arena::rw::tiesName(expr::arena::rw::kDefaultTies)));

static cl::opt<std::string> arenaLog(
    "x-arena-log", cl::Hidden,
    cl::desc("With --x-arena-compare: write the certificate log (<prefix>.*)"),
    cl::cat(catSlow), cl::init(""));

static cl::opt<std::string> arenaDumps(
    "x-arena-dumps", cl::Hidden,
    cl::desc("With --x-arena-log: query files, terms (default) and / or smt2"),
    cl::cat(catSlow), cl::init("terms"));

static cl::opt<bool> arenaLogInputRef(
    "x-arena-log-input-ref", cl::Hidden,
    cl::desc(
        "With --x-arena-log: name the input terms file instead of defining it"),
    cl::cat(catSlow), cl::init(false));

static cl::opt<bool>
    arithStats("arith-stats",
               cl::desc("Print mul / div / rem of the query by operator, "
                        "width, location; default off"),
               cl::init(false), cl::cat(catSlow));
static cl::opt<bool> iteStats("ite-stats",
                              cl::desc("Report ite-tree values and non-ground "
                                       "loads per location; default off"),
                              cl::init(false), cl::cat(catSlow));
static cl::opt<unsigned>
    iteStatsMax("ite-stats-max",
                cl::desc("--ite-stats: lines per kind; default 40 (0: all)"),
                cl::init(40), cl::cat(catSlow), sea::helpPageOnly);

static cl::opt<bool> seamStats("seam-stats",
                               cl::desc("With --seam or --simplify: print the "
                                        "rewriter's counters; default off"),
                               cl::init(false), cl::cat(catSeam));

static cl::opt<bool> seamPremises(
    "seam-premises",
    cl::desc("With --seam: assume A-SEP, A-NULL, A-NOWRAP; default on"),
    cl::init(true), cl::cat(catSeam));

/// What a static out-of-object access (an access with no alternative inside
/// its object) does to a run with the premises.
enum class OutOfObject { Report, Fallback };
static cl::opt<OutOfObject> seamOutOfObject(
    "seam-out-of-object",
    cl::desc("With --seam: static out-of-object access: report (default) or "
             "fallback"),
    cl::values(clEnumValN(OutOfObject::Report, "report",
                          "report and keep the premises (default)"),
               clEnumValN(OutOfObject::Fallback, "fallback",
                          "report, then run without the premises")),
    cl::init(OutOfObject::Report), cl::cat(catSeam));

static cl::opt<bool>
    seamPruneSize0("seam-prune-size0",
                   cl::desc("With --seam: drop address leaves into size-0 "
                            "objects (A-NULL); default on"),
                   cl::init(true), cl::cat(catSeam), sea::helpPageOnly);

static cl::opt<bool>
    seamLayout("seam-layout",
               cl::desc("With --seam, no premises: decide compares by placed "
                        "numerals; default on"),
               cl::init(true), cl::cat(catSeam));

static cl::opt<bool>
    seamRowExpand("seam-row-expand",
                  cl::desc("With --seam: expand undecided read-over-write into "
                           "an ite; default on"),
                  cl::init(true), cl::cat(catSeam), sea::helpPageOnly);

static cl::opt<bool>
    seamCancelNeg("seam-cancel-neg",
                  cl::desc("With --seam: cancel x + (0 - x); default on"),
                  cl::init(true), cl::cat(catSeam), sea::helpPageOnly);

static cl::opt<bool> seamShadowKeyIn(
    "seam-shadow-key-in",
    cl::desc("With --seam: shadow pair-key reads compare offsets; default on"),
    cl::init(true), cl::cat(catSeam), sea::helpPageOnly);

static cl::opt<bool> seamShadowKeyAligned(
    "seam-shadow-key-aligned",
    cl::desc("With --seam: box.set reads over pair keys test alignment on "
             "offsets; default on"),
    cl::init(true), cl::cat(catSeam), sea::helpPageOnly);

static cl::opt<bool>
    seamShadowKeyCopy("seam-shadow-key-copy",
                      cl::desc("With --seam: shadow reads through memmove use "
                               "source keys; default on"),
                      cl::init(true), cl::cat(catSeam), sea::helpPageOnly);

static cl::opt<bool>
    seamShadowIndex("seam-shadow-index",
                    cl::desc("With --seam: shadow reads skip other objects' "
                             "writes at once; default on"),
                    cl::init(true), cl::cat(catSeam), sea::helpPageOnly);

static cl::opt<bool> seamRowGroup(
    "seam-row-group",
    cl::desc("With --seam: one ite over grouped undecided writes; default on"),
    cl::init(true), cl::cat(catSeam), sea::helpPageOnly);

static cl::opt<bool>
    seamCheckInbPremise("seam-check-inb-premise",
                        cl::desc("With --seam: check cross-object decisions' "
                                 "addresses in their objects; default off"),
                        cl::init(false), cl::cat(catSeam), sea::helpPageOnly);

static cl::opt<bool> seamPullIndex(
    "seam-pull-index",
    cl::desc("With --seam: pull pointer nodes through any ite; default off"),
    cl::init(false), cl::cat(catSeam), sea::helpPageOnly);

static cl::opt<unsigned>
    seamResolveIteNodes("seam-resolve-ite-nodes",
                        cl::desc("With --seam: resolve loaded pointers through "
                                 "<= N ite nodes; default 0"),
                        cl::init(0), cl::cat(catSeam), sea::helpPageOnly);

static cl::opt<unsigned>
    seamPullConcat("seam-pull-concat",
                   cl::desc("With --seam: pull ite conditions out of split "
                            "pointer loads, <= N; default 0"),
                   cl::init(0), cl::cat(catSeam), sea::helpPageOnly);

static cl::opt<bool> seamCongruence(
    "seam-congruence",
    cl::desc("With --seam: decide addresses apart by divisibility; default on"),
    cl::init(true), cl::cat(catSeam), sea::helpPageOnly);

static cl::opt<bool> seamWideIteOpen(
    "seam-wide-ite-open",
    cl::desc(
        "With --seam-wide: W-ITE with undecided leaf pairs too; default off"),
    cl::init(false), cl::cat(catSeam), sea::helpPageOnly);

static cl::opt<unsigned>
    seamOffsetLeaves("seam-offset-leaves",
                     cl::desc("With --seam: push byte offsets into ite leaves "
                              "of <= N leaves; default 8"),
                     cl::init(8), cl::cat(catSeam), sea::helpPageOnly);

static cl::opt<bool> seamLeafSplit(
    "seam-leaf-split",
    cl::desc("With --seam: R-LEAVES on ite addresses; default on"),
    cl::init(true), cl::cat(catSeam), sea::helpPageOnly);

static cl::opt<bool> seamLeafSplitPartial(
    "seam-leaf-split-partial",
    cl::desc("With --seam: R-LEAVES with undecided leaves too; default off"),
    cl::init(false), cl::cat(catSeam), sea::helpPageOnly);

static cl::opt<CompanionMode> ptrCompanion(
    "ptr-companion",
    cl::desc(
        "With --seam, opaque pointers: pointer companion memory; default off"),
    cl::values(
        clEnumValN(CompanionMode::Off, "off", "no companion (default)"),
        clEnumValN(CompanionMode::Exact, "exact",
                   "split pointer loads read the companion (value-exact)"),
        clEnumValN(CompanionMode::Check, "check",
                   "the discharge job of A-PTRINT"),
        clEnumValN(CompanionMode::Assume, "assume",
                   "assume A-PTRINT (reported as seam.ptrint)")),
    cl::init(CompanionMode::Off), cl::cat(catMemory));

static cl::opt<bool>
    seamArm("seam-arm",
            cl::desc("With --seam: ARM address range maps; default on"),
            cl::init(true), cl::cat(catSeam), sea::helpPageOnly);

static cl::opt<bool> seamStoreMap(
    "seam-store-map",
    cl::desc("With --seam: Store-Map compression of writes; default on"),
    cl::init(true), cl::cat(catSeam), sea::helpPageOnly);

static cl::opt<std::string>
    seamTrail("seam-trail",
              cl::desc("With --seam or --simplify: write the rule trail to "
                       "this file; default none"),
              cl::value_desc("file"), cl::cat(catSeam));

static cl::opt<std::string> rewriteLog(
    "rewrite-log",
    cl::desc("With --simplify (no --seam): write the rewrite of the final "
             "pass as an arena certificate log, <p>.in.terms, <p>.out.terms "
             "and <p>.log (docs/design/RewriteLog.md); default none"),
    cl::value_desc("prefix"), cl::cat(catSeam), sea::helpPageOnly);

static cl::opt<bool> rewriteLogArrays(
    "rewrite-log-arrays",
    cl::desc("With --rewrite-log: select, store and const-array of "
             "bit-vector arrays in the arrays layer (log layer "
             "\"arrays\", docs/design/RewriteLog.md \"Arrays\"), not as "
             "foreign apps; default off"),
    cl::init(false), cl::cat(catSeam), sea::helpPageOnly);

static cl::opt<bool> seamTrailText(
    "seam-trail-text",
    cl::desc("With --seam-trail: also the lhs / rhs terms of each firing"),
    cl::init(false), cl::cat(catSeam), sea::helpPageOnly);

static cl::list<std::string> seamTrace(
    "seam-trace",
    cl::desc("With --seam or --simplify: print these rules' firings to stderr"),
    cl::CommaSeparated, cl::value_desc("rule,..."), cl::cat(catSeam),
    sea::helpPageOnly);

static cl::opt<std::string>
    seamCheck("seam-check",
              cl::desc("Check every (or N) rewrite firing; exit 5 if one is "
                       "invalid; default off"),
              cl::ValueOptional, cl::value_desc("N"), cl::cat(catSeam));

static cl::opt<std::string>
    eqAudit("eq-audit",
            cl::desc("With --seam: classify undecided equalities (N per "
                     "source); default off"),
            cl::ValueOptional, cl::value_desc("N"), cl::cat(catSeam));

static cl::opt<unsigned>
    eqAuditTimeout("eq-audit-timeout",
                   cl::desc("Seconds per --eq-audit check; default 5"),
                   cl::init(5), cl::cat(catSeam), sea::helpPageOnly);
static cl::opt<uint64_t>
    eqAuditRlimit("eq-audit-rlimit",
                  cl::desc("z3 rlimit per --eq-audit check; 0 (default): none"),
                  cl::init(0), cl::value_desc("n"), cl::cat(catSeam),
                  sea::helpPageOnly);

static cl::opt<unsigned>
    eqAuditShapes("eq-audit-shapes",
                  cl::desc("--eq-audit: shapes printed per level; default 8"),
                  cl::init(8), cl::cat(catSeam), sea::helpPageOnly);

static cl::opt<unsigned>
    seamCheckTimeout("seam-check-timeout",
                     cl::desc("Seconds per --seam-check query; default 10"),
                     cl::init(10), cl::cat(catSeam), sea::helpPageOnly);
static cl::opt<uint64_t> seamCheckRlimit(
    "seam-check-rlimit",
    cl::desc("z3 rlimit per --seam-check query; 0 (default): none"),
    cl::init(0), cl::value_desc("n"), cl::cat(catSeam), sea::helpPageOnly);

static cl::opt<bool>
    seamCheckCost("seam-check-cost",
                  cl::desc("--seam-check: a cost line per checked firing"),
                  cl::init(false), cl::cat(catSeam), sea::helpPageOnly);

static cl::opt<std::string> seamPlantBug(
    "seam-plant-bug",
    cl::desc("Test only: make one rule wrong (sub.const, row.store-hit)"),
    cl::Hidden, cl::cat(catSeam));

static cl::opt<unsigned> seamRuleLimit(
    "seam-rule-limit",
    cl::desc(
        "Test only: stop each rewrite after this many rule calls; 0: none"),
    cl::init(0), cl::Hidden, cl::cat(catSeam));

/// Whether the last unknown of \p s, after a check of \p sec seconds, is z3's
/// resource limit: z3 says `max. resource limit exceeded`, but in an
/// incremental solver `canceled` (normalized: timeout) for both limits, so it
/// is the rlimit unless the check took the time of the timeout (\p timeoutSec,
/// 0: none)
static bool hitRlimit(sea::solver::Solver &s, uint64_t rlimit,
                      unsigned timeoutSec, double sec) {
  if (!rlimit)
    return false;
  std::string r = s.reason_unknown();
  return r.find("resource limit") != std::string::npos ||
         (r == "timeout" && !(timeoutSec && sec >= timeoutSec));
}

static cl::opt<sea::out::Format> outFormat(
    "format", cl::desc("stdout format: text (default) or jsonl"),
    cl::init(sea::out::Format::Text),
    cl::values(
        clEnumValN(sea::out::Format::Text, "text",
                   "`key: value` lines (default)"),
        clEnumValN(
            sea::out::Format::Jsonl, "jsonl",
            "one JSON object per line (docs/reference/output-formats.md)")),
    sea::helpMain, cl::cat(catOutput));

/// stdout: every line goes through it (sea/Support/Output.h); set in main
static sea::out::Emitter *gOut = nullptr;

/// The run's one `result:` line (docs/reference/output-formats.md): a
/// verdict `sat` / `unsat` only with exit status 0 and a confirmed answer;
/// every other ending of a run that reached a solver prints `unknown` (the
/// error lines and the status say why). It is printed when the answer is
/// settled: a sat after its replay; a sat / unsat that a failed
/// --seam-check (5) or an unproven --narrow-check (7) will turn into a
/// failure status (those checks run before the solve) prints `unknown`; a
/// run that reached a solver and ends without the line gets `unknown` at
/// its end (settleResult); the limit handlers print `result: unknown`
/// themselves when the line is not out yet.
static volatile bool gResultPrinted = false;
/// the status the run ends with once its result line is out (a limit hit
/// after it keeps it: `result: sat` never goes with status 3)
static volatile int gSettledStatus = 0;
/// a solver of the verdict answered (solver-answer:)
static bool gSolverReached = false;
/// a split run: its parts print their BRUNCH_STAT result, the split's own
/// `result:` has none
static bool gSplitRun = false;
/// text lines of stdout (stat records under --format=jsonl)
static raw_ostream &vout() { return gOut->lines(); }

static cl::opt<bool> brunchStats(
    "brunch-stats",
    cl::desc("Also print BRUNCH_STAT <key> <value> lines; default off"),
    cl::init(false), cl::cat(catOutput));

/// The lines \p add adds to a report, on \p os (BRUNCH_STAT lines with
/// --brunch-stats)
static void printStats(raw_ostream &os,
                       llvm::function_ref<void(sea::stats::Report &)> add) {
  sea::stats::Report r;
  add(r);
  r.print(os, brunchStats);
}
/// The same on vout(): the text lines, or the stat records of jsonl.
static void printStats(llvm::function_ref<void(sea::stats::Report &)> add) {
  printStats(vout(), add);
}

/// The BRUNCH_STAT line of a verdict \p v, alone (brunchOnly: it prints
/// under --brunch-stats only): the `result:` line is a record of its own
/// (emitResult), or a split part's `split.part-result:`
static void resultLine(sea::stats::Report &r, StringRef v) {
  r.line("result").value(v).brunch(sea::stats::Brunch::Value).brunchOnly();
}

/// Why an `unknown` verdict is one, when a field can say it (jsonl
/// `reason` of the `result` record; the text line is `result: unknown`):
/// `replay-impossible`, a sat the interpreter cannot replay
static std::string gResultReason;

/// The `result:` record now (and its BRUNCH_STAT line, but in a split)
static void printResultNow(StringRef v, int status) {
  sea::out::Record rec("result");
  rec.str("value", v);
  if (v == "unknown" && !gResultReason.empty())
    rec.str("reason", gResultReason);
  rec.text = ("result: " + v).str();
  gOut->emit(rec);
  if (!gSplitRun)
    printStats([&](sea::stats::Report &r) { resultLine(r, v); });
  gOut->flush();
  gSettledStatus = status;
  gResultPrinted = true;
}

/// The loops sea-summarize-loops replaced in the encoded program
/// (sea::kSummarizedAttr); a sat of that program is no run of the original
static uint64_t gSummarized = 0;
/// the encoded program is summarized: gSummarized, or a site at a
/// context with the summary entry `*`
static bool gSummaryProgram = false;
/// a confirmed sat was reported unconfirmed (exit status 10)
static bool gSummaryCex = false;
/// the sat's answer depends on the model's table of an uninterpreted
/// function: its `uf-cex:` line is `unconfirmed`, or has `model-only=` or
/// `table=` (the marking ` uf=model` of the job lines)
static bool gUfModelAnswer = false;

/// The run's settled answer \p v (sat / unsat: status 0; `none`: no
/// verdict; unknown). A sat of a summarized program is `unknown` with
/// status 10: its model reads fresh values at c·[*], or fails an
/// obligation, so it is not a run of the original until confirmed
/// (docs/design/PureLoops.md, D6). So is its uf-cex that run B does not
/// confirm (reason uf-unconfirmed, status 10 either way). Either line
/// ends with ` uf=model` when the sat depends on the model's table.
static void emitResultRecord(StringRef v) {
  if ((v == "sat" || (v == "unknown" && gResultReason == "uf-unconfirmed")) &&
      gSummaryProgram) {
    sea::out::Record rec("summary-cex");
    rec.str("value", "unconfirmed").num("loops", gSummarized);
    rec.text = "summary-cex: unconfirmed loops=" + std::to_string(gSummarized);
    if (gUfModelAnswer) {
      rec.str("uf", "model");
      rec.text += " uf=model";
    }
    gOut->emit(rec);
    gSummaryCex = true;
    printResultNow("unknown", 10);
    return;
  }
  printResultNow(v, v == "unknown" ? 3 : 0);
}

/// At the end of a run with status \p rc: `result: unknown` for a run that
/// reached a solver and printed no result (an error after the solve, a
/// split part that failed); nothing otherwise.
static void settleResult(int rc) {
  if (!gResultPrinted && gSolverReached)
    printResultNow("unknown", rc);
}

static cl::opt<unsigned>
    solveTimeout("timeout",
                 cl::desc("Solver check wall-clock limit, s (not VC "
                          "generation; expiry: unknown); 0 (default): none"),
                 cl::init(0), cl::value_desc("seconds"), sea::helpMain,
                 cl::cat(catSolve));

/// Warning vc.solve-timeout: the solve of the query ended at a limit
/// (\p limit, as text). Says the backend and the limit, the query's size and
/// arithmetic shape (\p shape: the census of --arith-stats, one walk of the
/// query after the solve) and where to look next: the --agent topics, and the
/// nla profile for nonlinear operations under z3 without int-blasting, and
/// --ackermannize=off when the Ackermann lowering (\p ackOn) made the query.
static void warnSolveLimit(const sea::ArithStats::Brief &shape,
                           const std::string &limit, bool ackOn) {
  using K = sea::ArithStats;
  const uint64_t nonconst = shape.byKind[K::NonConst];
  const uint64_t ite = shape.byKind[K::IteNum] + shape.byKind[K::IteSym];
  std::string msg = "the solve stopped at its limit: " +
                    std::string(sea::solver::backendName(backend)) + ", " +
                    limit + "; result unknown";
  msg += "\n  query: dag-size=" + std::to_string(shape.nodes) +
         "; mul/div/rem: ops=" + std::to_string(shape.ops);
  for (K::Kind k : {K::NonConst, K::IteSym, K::IteNum, K::Numeral})
    msg += std::string(" ") + K::kindName(k) + "=" +
           std::to_string(shape.byKind[k]);
  if (!shape.widths.empty()) {
    msg += " widths=";
    bool first = true;
    for (unsigned w : shape.widths) {
      msg += (first ? "" : ",") + std::to_string(w);
      first = false;
    }
  }
  msg += "\n  try: sea-vc --agent=slow (size or search; --arith-stats by "
         "source line)";
  const bool intBlast = llvm::any_of(z3Params, [](const std::string &kv) {
    auto [key, val] = StringRef(kv).split('=');
    // z3 reads the name case-insensitively
    return key.equals_insensitive("smt.bv.solver") && val == "2";
  });
  if (nonconst && backend == Backend::Z3 && !intBlast)
    msg += "\n  try: --config=nla (nonconst mul/div/rem: z3 int-blasting; "
           "docs/agents/profiles.md)";
  if (ite)
    msg += "\n  try: --agent=split (mul/div/rem of a path-merged value)";
  if (ackOn)
    msg += "\n  try: --ackermannize=off (the Ackermann lowering is on; the "
           "array form can solve faster or slower)";
  sea::diag::warn("vc.solve-timeout", msg);
}

static cl::opt<unsigned> memLimit(
    "mem-limit",
    cl::desc("Memory limit, GB (RLIMIT_AS + solver limits); 0 (default): none"),
    cl::init(0), cl::value_desc("GB"), sea::helpMain, cl::cat(catSolve));

static cl::opt<bool>
    vcgenOnly("vcgen-only",
              cl::desc("Generate and check the VC, print statistics; no "
                       "solver; default off"),
              cl::init(false), sea::helpMain, cl::cat(catSmt2));

// --reach (lib/VC/Reach.cpp): reachability of check sites or blocks, not
// the safety query
static cl::opt<std::string> reachOpt(
    "reach",
    cl::desc("Is each target reached, earlier assumes holding? Kinds: "
             "checks, blocks, failures, covers, all (alone: checks,covers); "
             "default off"),
    cl::init(""), cl::ValueOptional, cl::value_desc("kinds"), sea::helpMain,
    cl::cat(catReach));
// the kinds --reach selects (none: off), from reachOpt and --reach-failures
static sea::ReachKinds reachKinds;
static cl::list<std::string>
    reachOnly("reach-only",
              cl::desc("With --reach: only the targets a selector matches "
                       "(repeatable; name=, at=, inlined-at=, site=, id=)"),
              cl::value_desc("selector"), cl::cat(catReach));
static cl::opt<uint64_t>
    reachRlimit("reach-rlimit",
                cl::desc("z3 rlimit per reach query; 0 (default): none"),
                cl::init(0), cl::value_desc("n"), cl::cat(catReach));
static cl::opt<std::string>
    reachWitness("reach-witness",
                 cl::desc("Write each reachable target's inputs to "
                          "<dir>/reach-<k>.txt; default none"),
                 cl::value_desc("dir"), cl::cat(catReach));
// TEST ONLY: plant a fault to exercise --reach's checks of its answers
// (skip-assumes: the reach query without the assume facts; block-last: the
// last target's guard forced false; mismatch: one mismatch per replay)
static cl::opt<std::string>
    reachPlant("x-reach-plant", cl::Hidden, cl::init(""),
               cl::desc("Test only: plant a fault in --reach (skip-assumes, "
                        "block-last, mismatch)"),
               cl::cat(catReach));
// concrete runs first (lib/VC/Reach.cpp, runReachRuns): the targets runs
// reach are not queried
static cl::list<std::string> reachCorpus(
    "reach-corpus",
    cl::desc("Run these input files before the reach queries; default none"),
    cl::value_desc("dir|file"), cl::CommaSeparated, cl::cat(catReach));
static cl::opt<uint64_t>
    reachFuzz("reach-fuzz",
              cl::desc("N fuzz trials before the reach queries; default 0"),
              cl::init(0), cl::value_desc("N"), cl::cat(catReach));
static cl::opt<uint64_t> reachSeed("reach-seed",
                                   cl::desc("Seed of --reach-fuzz; default 0"),
                                   cl::init(0), cl::value_desc("n"),
                                   cl::cat(catReach), sea::helpPageOnly);
static cl::opt<std::string> reachPrograms(
    "reach-programs",
    cl::desc(
        "Write R_T per target to <dir>/reach-<k>.mlir and exit; default none"),
    cl::value_desc("dir"), cl::cat(catReach));
static cl::opt<bool> reachIncremental(
    "reach-incremental",
    cl::desc(
        "One solver for all reach queries; default on unless corpus / fuzz"),
    cl::init(true), cl::cat(catReach), sea::helpPageOnly);
static cl::opt<bool>
    reachModelRuns("reach-model-runs",
                   cl::desc("A reachable target's replay decides the targets "
                            "it reaches; default on"),
                   cl::init(true), cl::cat(catReach), sea::helpPageOnly);
static cl::opt<bool> reachKeepSites(
    "reach-keep-sites",
    cl::desc("With --reach: keep checks of constant true as targets"),
    cl::init(false), cl::cat(catReach), sea::helpPageOnly);
static cl::opt<bool> reachFoldFacts(
    "reach-fold-facts",
    cl::desc(
        "With --reach --lower: run assume-fold and prune-edges; default off"),
    cl::init(false), cl::cat(catReach));
static cl::opt<bool>
    reachFailures("reach-failures",
                  cl::desc("With --reach: each tagged assert's failure is a "
                           "target too; default off"),
                  cl::init(false), cl::cat(catReach));
static cl::opt<bool>
    reachQuery("reach-query",
               cl::desc("=false: no reach query (runs only); default true"),
               cl::init(true), cl::cat(catReach), sea::helpPageOnly);
static cl::opt<sea::ReachOrder> reachOrder(
    "reach-order",
    cl::desc("Order of reach queries: deepest (default) or program"),
    cl::init(sea::ReachOrder::Deepest),
    cl::values(clEnumValN(sea::ReachOrder::Program, "program", "program order"),
               clEnumValN(sea::ReachOrder::Deepest, "deepest",
                          "reverse program order (default): a model's run "
                          "passes through the targets before its own")),
    cl::cat(catReach), sea::helpPageOnly);

// Flow logs (docs/reference/logging.md). Every event is written whole and
// flushed, so the phase in progress is visible when a run is killed.
static sea::log::Tag logPhase(
    "vc.phase", 1,
    "the start and end of each sea-vc phase (lower, encode, simplify, "
    "solver-term, ackermann, solve, replay, replay-original, check-inb, "
    "split-asserts); the end with "
    "time, memory and sizes; progress inside encode");
static sea::log::Tag logSolve("vc.solve", 1,
                              "each solver call of the verdict: backend, "
                              "result, time, Expr nodes made so far");

static sea::log::Tag logMem(
    "vc.mem", 1,
    "a memory heartbeat (--mem-trace): every --mem-trace-interval seconds "
    "while Expr nodes are made, and at the end of each phase: memory, live "
    "nodes, the top operators, rules and sea ops (docs/agents/blowups.md)");

static cl::opt<bool> memTrace(
    "mem-trace",
    cl::desc("Memory heartbeat on stderr (alias of --log=vc.mem); default off"),
    cl::init(false), cl::cb<void, bool>([](bool on) {
      sea::log::select(on ? "vc.mem" : "vc.mem:0", "--mem-trace");
    }),
    cl::cat(catSlow));

static cl::opt<double>
    memTraceInterval("mem-trace-interval",
                     cl::desc("Seconds between vc.mem beats; default 10"),
                     cl::init(10.0), cl::value_desc("seconds"),
                     cl::cat(catSlow), sea::helpPageOnly);

static cl::opt<unsigned> memTop(
    "mem-top",
    cl::desc(
        "Length of the top lists of vc.mem and a budget census; default 8"),
    cl::init(8), cl::value_desc("n"), cl::cat(catSlow), sea::helpPageOnly);

static cl::opt<unsigned> memWatchStep(
    "mem-watch-step",
    cl::desc("Test only: memory checks every <n> nodes; default 4096"),
    cl::init(4096), cl::value_desc("n"), cl::Hidden, cl::cat(catSlow));

static cl::opt<std::string> budgetTestHit(
    "budget-test-hit",
    cl::desc("Test only: report a budget hit at the end of this phase"),
    cl::init(""), cl::value_desc("phase"), cl::Hidden, cl::cat(catSlow));

static cl::opt<uint64_t> maxNodes(
    "max-nodes",
    cl::desc("Budget of live Expr nodes; 0 (default): none; hit: exit 8"),
    cl::init(0), cl::value_desc("n"), cl::cat(catSlow));

static cl::opt<uint64_t> maxRss(
    "max-rss",
    cl::desc("Budget of resident memory, MiB; 0 (default): none; hit: exit 8"),
    cl::init(0), cl::value_desc("MiB"), cl::cat(catSlow));

static cl::opt<bool> progress("progress",
                              cl::desc("Log each phase's start and end (alias "
                                       "of --log=vc.phase); default off"),
                              cl::init(false), cl::cb<void, bool>([](bool on) {
                                sea::log::select(on ? "vc.phase" : "vc.phase:0",
                                                 "--progress");
                              }),
                              cl::cat(catSlow));

static cl::opt<double> progressInterval(
    "progress-interval",
    cl::desc("vc.phase progress lines inside encode, s; default 10"),
    cl::init(10.0), cl::value_desc("seconds"), cl::cat(catSlow),
    sea::helpPageOnly);

static cl::opt<uint64_t> memLimitPlant(
    "mem-limit-plant",
    cl::desc(
        "Test only: fail allocation before encode op <n>; 0 (default): off"),
    cl::init(0), cl::value_desc("n"), cl::Hidden, cl::cat(catSolve));

static cl::opt<bool> memLimitPlantLlvm(
    "mem-limit-plant-llvm",
    cl::desc("Test only: --mem-limit-plant through LLVM's bad-alloc path"),
    cl::init(false), cl::Hidden, cl::cat(catSolve));

static cl::opt<std::string> memLimitPlantPhase(
    "mem-limit-plant-phase",
    cl::desc("Test only: fail allocation as phase <name> starts"), cl::init(""),
    cl::value_desc("name"), cl::Hidden, cl::cat(catSolve));

static cl::opt<bool> memLimitPlantFault(
    "mem-limit-plant-fault",
    cl::desc("Test only: the planted failure is a null write after the "
             "address space is used up"),
    cl::init(false), cl::Hidden, cl::cat(catSolve));

static cl::opt<unsigned> memLimitPlantFaultLeft(
    "mem-limit-plant-fault-left",
    cl::desc("Test only: --mem-limit-plant-fault leaves this much address "
             "space, MiB; default 0"),
    cl::init(0), cl::value_desc("MiB"), cl::Hidden, cl::cat(catSolve));

static cl::opt<bool> memLimitPlantYices(
    "mem-limit-plant-yices",
    cl::desc("Test only: the planted failure is a Yices allocation after the "
             "address space is used up"),
    cl::init(false), cl::Hidden, cl::cat(catSolve));

static cl::opt<bool> memLimitPlantCrash(
    "mem-limit-plant-crash",
    cl::desc("Test only: the planted failure is a null write with address "
             "space left (a crash)"),
    cl::init(false), cl::Hidden, cl::cat(catSolve));

static cl::opt<bool> memLimitPlantHitFault(
    "mem-limit-plant-hit-fault",
    cl::desc("Test only: with --mem-limit-plant-yices, the --mem-limit report "
             "faults (a null write) after its phase line"),
    cl::init(false), cl::Hidden, cl::cat(catSolve));

namespace {
/// A line the --mem-limit handler writes as is (no allocation there):
/// formatted ahead, in the output format in effect, when its contents
/// change. Two slots: a reader sees a whole line unless set() runs twice while
/// it writes (the main thread is the only writer, and during encode the only
/// allocator).
class HandlerNote {
public:
  /// `textLine`: one `key: value k=v ...` line, no newline.
  void set(StringRef textLine) {
    std::string line = outFormat == sea::out::Format::Jsonl
                           ? sea::out::parseLine(textLine).json()
                           : textLine.str();
    line += '\n';
    const int slot = cur.load(std::memory_order_relaxed) == 0 ? 1 : 0;
    size_t n = line.size();
    if (n > sizeof(buf[slot])) { // never a cut line (invalid JSON)
      sea::diag::warn("vc.mem-limit-note-long",
                      "a --mem-limit note line does not fit its buffer: a "
                      "hit will not print it");
      n = 0;
    }
    std::memcpy(buf[slot], line.data(), n);
    len[slot] = n;
    cur.store(slot, std::memory_order_release);
  }
  void clear() { cur.store(-1, std::memory_order_release); }
  void write(int fd) const {
    const int slot = cur.load(std::memory_order_acquire);
    if (slot >= 0 && len[slot])
      (void)!::write(fd, buf[slot], len[slot]);
  }

private:
  char buf[2][4096];
  size_t len[2] = {0, 0};
  std::atomic<int> cur{-1};
};
} // namespace

/// The phase in progress (`mem-limit-phase:`) and the last encode progress
/// tick of it (`mem-limit-progress:`), for memLimitHit; set only under
/// --mem-limit.
static HandlerNote memPhaseNote, memProgressNote;

/// The op being encoded and its number in the encoding order (EncodeMeter,
/// under --mem-limit): `mem-limit-op:`, formatted by the handler itself.
static std::atomic<Operation *> memCurOp{nullptr};
static std::atomic<uint64_t> memCurOpIndex{0};

namespace {
/// A fixed buffer the handler formats into (no allocation). Text written
/// with putSafe keeps only printable ASCII other than `"` `\\` and space
/// (others become `?`), so the text line is one token per field and the
/// same bytes are valid inside a JSON string.
struct RawLine {
  char b[1024];
  size_t n = 0;
  void put(StringRef s) {
    for (char c : s)
      if (n < sizeof(b))
        b[n++] = c;
  }
  void putSafe(StringRef s) {
    for (char c : s)
      if (n < sizeof(b))
        b[n++] = (c > ' ' && c < 127 && c != '"' && c != '\\') ? c : '?';
  }
  void putNum(uint64_t v) {
    char d[24];
    int k = 0;
    do
      d[k++] = char('0' + v % 10);
    while ((v /= 10) && k < 24);
    while (k && n < sizeof(b))
      b[n++] = d[--k];
  }
};

/// The first source position (or else name) of `loc`, without allocating:
/// looks through names, call sites (the callee) and fused locations (the
/// first). fileLocOf's choice may differ for fused locations.
void rawLoc(RawLine &out, Location loc) {
  StringRef name;
  for (unsigned depth = 0; depth < 16; ++depth) {
    if (auto f = dyn_cast<FileLineColLoc>(loc)) {
      StringRef file = f.getFilename().getValue();
      if (file.size() > 160)
        file = file.take_back(160);
      out.putSafe(file);
      out.put(":");
      out.putNum(f.getLine());
      out.put(":");
      out.putNum(f.getColumn());
      return;
    }
    if (auto nl = dyn_cast<NameLoc>(loc)) {
      if (name.empty())
        name = nl.getName().getValue();
      loc = nl.getChildLoc();
    } else if (auto cs = dyn_cast<CallSiteLoc>(loc)) {
      loc = cs.getCallee();
    } else if (auto fl = dyn_cast<FusedLoc>(loc)) {
      if (fl.getLocations().empty())
        break;
      loc = fl.getLocations().front();
    } else {
      break;
    }
  }
  if (name.empty())
    out.put("-");
  else
    out.putSafe(name.take_front(160));
}
} // namespace

/// `mem-limit-op: <name> ops=<n> at=<where>`: the op in progress when the
/// limit hit (encode only), in the output format in effect.
static void writeMemCurOp(int fd) {
  Operation *op = memCurOp.load(std::memory_order_acquire);
  if (!op)
    return;
  RawLine t;
  t.put("mem-limit-op: ");
  t.putSafe(op->getName().getStringRef());
  t.put(" ops=");
  t.putNum(memCurOpIndex.load(std::memory_order_relaxed));
  t.put(" at=");
  rawLoc(t, op->getLoc());
  if (outFormat != sea::out::Format::Jsonl) {
    t.put("\n");
    (void)!::write(fd, t.b, t.n);
    return;
  }
  // the record parseLine makes of the text line (jsonl-check)
  RawLine j;
  j.put("{\"kind\":\"stat\",\"key\":\"mem-limit-op\",\"value\":\"");
  j.putSafe(op->getName().getStringRef());
  j.put("\",\"ops\":");
  j.putNum(memCurOpIndex.load(std::memory_order_relaxed));
  j.put(",\"at\":\"");
  rawLoc(j, op->getLoc());
  j.put("\",\"text\":\"");
  j.put(StringRef(t.b, t.n));
  j.put("\"}\n");
  (void)!::write(fd, j.b, j.n);
}

/// The memory fields (sea::memFields) of vc.phase end and progress
/// events, read now.
static sea::log::Event &withMem(sea::log::Event &e) {
  for (const auto &[k, v] : sea::memFields(sea::readProcMem()))
    e.kv(k, v);
  return e;
}

/// --mem-trace / --max-nodes / --max-rss (MemWatch.h): set in main when
/// one is on; the phases tell it where the run is
static sea::MemWatch *gMemWatch = nullptr;

/// MLIR's timing (--mlir-timing): the root scope of one report over every
/// PassManager and the phases (Phase); set in main when timing is on
static mlir::TimingScope *gTiming = nullptr;

/// --mem-limit-plant / --mem-limit-plant-phase: the planted failure
[[noreturn]] static void memLimitPlantNow();

namespace {
/// A phase of the run: the start event is written when it is made; the end
/// event is SEA_PHASE_END(phase) with the phase's sizes after it, which also
/// ends the phase (else its end of scope does).
/// \p run (encode only): the number of the VC run, 1, 2, ... (a fallback
/// or a retry starts the VC again). Timed (a sea::TimeScope) only when
/// vc.phase or --mlir-timing is on, so the clock is read only then; under
/// --mlir-timing the phase is a scope nested under the root (gTiming).
/// Under --mem-limit the phase is noted for the handler.
struct Phase {
  const char *name;
  sea::Timer timer;
  std::optional<sea::TimeScope> scope;
  explicit Phase(const char *name, unsigned run = 0) : name(name), timer(name) {
    if (memLimit) {
      std::string t = std::string("mem-limit-phase: ") + name;
      if (run)
        t += " run=" + std::to_string(run);
      memPhaseNote.set(t);
      memProgressNote.clear();
      if (memLimitPlantPhase == name)
        memLimitPlantNow();
    }
    if (gMemWatch)
      gMemWatch->phaseStart(name, run);
    if (gTiming || logPhase.on(sea::log::Flow))
      scope.emplace(timer, gTiming);
    if (!logPhase.on(sea::log::Flow))
      return;
    if (run)
      SEA_LOG(logPhase, sea::log::Flow)
          .msg("start")
          .kv("phase", name)
          .kv("run", run);
    else
      SEA_LOG(logPhase, sea::log::Flow).msg("start").kv("phase", name);
  }
  Phase(const Phase &) = delete;
  Phase &operator=(const Phase &) = delete;
  ~Phase() { end(); }
  /// Ends the phase (once; a later call does nothing).
  void end() {
    scope.reset();
    if (!ended && gMemWatch)
      gMemWatch->phaseEnd(name);
    ended = true;
  }
  bool ended = false;
  /// The time of the ended phase.
  double seconds() const { return timer.seconds(); }
  /// The --mlir-timing scope of what runs inside the phase (a pass
  /// manager's): the phase's own, else the root's (null: timing is off).
  mlir::TimingScope *timing() {
    return scope && scope->timing() ? &scope->timing() : gTiming;
  }
};
} // namespace

/// Ends phase P, then its end event: the time, the memory (withMem), then
/// the sizes the caller adds; the event is evaluated only when vc.phase is
/// on.
#define SEA_PHASE_END(P)                                                       \
  (P).end(), !logPhase.on(sea::log::Flow)                                      \
                 ? (void)0                                                     \
                 : ::sea::log::Voidify() &                                     \
                       withMem(::sea::log::Event(logPhase, sea::log::Flow)     \
                                   .msg("end")                                 \
                                   .kv("phase", (P).name)                      \
                                   .kv("time", (P).seconds()))

[[noreturn]] static void memLimitHit();

namespace {
/// Progress inside encode (VCGen::setProgress), on when vc.phase is on or
/// under --mem-limit: a `vc.phase progress` event (vc.phase on) and the
/// handler's progress note (--mem-limit) at each tick, every
/// --progress-interval seconds (0: after every block). Between ticks it
/// keeps the op that took the longest and the op that made the most Expr
/// nodes so far: one op (a load the SeaM rewriter reads through a long
/// store chain) can take most of the phase, and no tick fires inside it.
class EncodeMeter {
  using TimePoint = sea::SteadyClock::time_point;

public:
  EncodeMeter(expr::ExprFactory &efac, unsigned run)
      : efac(efac), run(run), t0(sea::wallNow()), lastTick(t0) {}

  ~EncodeMeter() { memCurOp.store(nullptr, std::memory_order_release); }

  void operator()(const sea::EncodeProgress &p) {
    if (gMemWatch)
      gMemWatch->opStart(p.op, efac.nodesMade());
    if (memLimit) {
      memCurOpIndex.store(p.ops, std::memory_order_relaxed);
      memCurOp.store(p.op, std::memory_order_release);
      if (memLimitPlant && p.op && p.ops == memLimitPlant)
        memLimitPlantNow();
    }
    // one clock read per op: the op's start, and the end of the one before
    const TimePoint now = sea::wallNow();
    const uint64_t nodes = efac.nodesMade();
    if (prevOp) {
      const double d = sea::secondsBetween(prevStart, now);
      if (d > slowest.amount)
        slowest = {d, prevOp};
      const uint64_t dn = nodes - prevNodes;
      if (double(dn) > biggest.amount)
        biggest = {double(dn), prevOp};
    }
    prevOp = p.op;
    prevStart = now;
    prevNodes = nodes;
    const bool due =
        progressInterval <= 0
            ? p.op == nullptr
            : sea::secondsBetween(lastTick, now) >= progressInterval;
    if (!due)
      return;
    lastTick = now;
    tick(p, sea::secondsBetween(t0, now), nodes);
  }

private:
  struct Top {
    double amount = 0;
    Operation *op = nullptr;
  };
  static std::string where(Operation *op) {
    // the source position, else the location's name (a SeaHorn export's
    // loc("sm460")), else -
    std::string t = "-";
    if (std::optional<FileLineColLoc> fl = sea::fileLocOf(op->getLoc()))
      t = sea::fileLocText(*fl);
    else if (std::optional<std::string> n = sea::locNameOf(op->getLoc()))
      t = *n;
    if (t.size() > 160) // the handler's note has a fixed size
      t = "..." + t.substr(t.size() - 157);
    return t;
  }

  void tick(const sea::EncodeProgress &p, double secs, uint64_t nodes) {
    const sea::ProcMem m = sea::readProcMem();
    std::string s;
    raw_string_ostream os(s);
    os << "time=" << format("%.3f", secs) << " blocks=" << p.blocks
       << " blocks-total=" << p.blocksTotal << " ops=" << p.ops
       << " ops-total=" << p.opsTotal << " nodes-made=" << nodes;
    for (const auto &[k, v] : sea::memFields(m))
      os << " " << k << "=" << v;
    if (slowest.op)
      os << " slowest-op=" << slowest.op->getName().getStringRef()
         << " slowest-op-time=" << format("%.3f", slowest.amount)
         << " slowest-op-at=" << sea::log::textValue(where(slowest.op));
    if (biggest.op)
      os << " biggest-op=" << biggest.op->getName().getStringRef()
         << " biggest-op-nodes=" << uint64_t(biggest.amount)
         << " biggest-op-at=" << sea::log::textValue(where(biggest.op));
    // the same fields, in the same order, in both
    if (logPhase.on(sea::log::Flow)) {
      sea::log::Event e(logPhase, sea::log::Flow);
      e.msg("progress")
          .kv("phase", "encode")
          .kv("run", run)
          .kv("time", secs)
          .kv("blocks", p.blocks)
          .kv("blocks-total", p.blocksTotal)
          .kv("ops", p.ops)
          .kv("ops-total", p.opsTotal)
          .kv("nodes-made", nodes);
      withMem(e);
      if (slowest.op)
        e.kv("slowest-op", slowest.op->getName().getStringRef())
            .kv("slowest-op-time", slowest.amount)
            .kv("slowest-op-at", where(slowest.op));
      if (biggest.op)
        e.kv("biggest-op", biggest.op->getName().getStringRef())
            .kv("biggest-op-nodes", uint64_t(biggest.amount))
            .kv("biggest-op-at", where(biggest.op));
    }
    if (memLimit) {
      memProgressNote.set("mem-limit-progress: " + s);
    }
  }

  expr::ExprFactory &efac;
  unsigned run;
  TimePoint t0, lastTick, prevStart;
  Operation *prevOp = nullptr;
  uint64_t prevNodes = 0;
  Top slowest, biggest;
};
} // namespace

static uint64_t countOps(Operation *op) {
  uint64_t n = 0;
  op->walk([&](Operation *) { ++n; });
  return n;
}

/// The fault that memLimitFaultHandler took for the memory limit (0: none).
static volatile sig_atomic_t gMemLimitFault = 0;
/// Yices ran out of memory (its out-of-memory callback: memLimitYices).
static volatile sig_atomic_t gMemLimitYices = 0;
/// The steps of memLimitHit started (0: none) and the status it ends with:
/// a fault inside it (a stack that cannot grow once the address space is
/// used up) enters it again through memLimitFaultHandler, which goes on
/// after the step that faulted. A step that faulted is not retried: its line
/// is dropped, never repeated (a real Yices out-of-memory with no stack room
/// left may lose `mem-limit-op:`; the status stays 3).
static volatile sig_atomic_t gMemLimitHitStep = 0;
static volatile sig_atomic_t gMemLimitHitStatus = 3;
/// Read through a volatile, so no compiler knows it is null; the planted
/// write is a volatile store, so it is never dropped.
static volatile int *volatile gPlantNull = nullptr;

/// --mem-limit: an allocation that fails (operator new; Bitwuzla, the VC)
/// ends the run as unknown (LLVM containers fail through
/// llvm::report_bad_alloc_error: memLimitHitLlvm; an unchecked malloc that
/// faults: memLimitFaultHandler). Writes without allocating. Each step runs
/// at most once: an entry after a fault in it skips the steps started.
[[noreturn]] static void memLimitHit() {
  // the step `k` starts now unless an earlier entry started it
  auto step = [](int k) {
    if (gMemLimitHitStep >= k)
      return false;
    gMemLimitHitStep = k;
    return true;
  };
  // a hit after the run's result line keeps its status (the answer is
  // settled; `result: sat` never goes with status 3)
  if (gMemLimitHitStep == 0)
    gMemLimitHitStatus = gResultPrinted ? gSettledStatus : 3;
  if (step(1))
    outs().flush();
  // the run's one `result:` line, unless its answer was settled before
  static const char res[] = "result: unknown\n";
  static const char jres[] = "{\"kind\":\"result\",\"value\":\"unknown\","
                             "\"text\":\"result: unknown\"}\n";
  static const char msg[] = "mem-limit: hit\n";
  static const char jmsg[] =
      "{\"kind\":\"stat\",\"key\":\"mem-limit\",\"value\":"
      "\"hit\",\"text\":\"mem-limit: hit\"}\n";
  static const char bres[] = "BRUNCH_STAT result unknown\n";
  static const char jbres[] =
      "{\"kind\":\"stat\",\"key\":\"result\",\"value\":\"unknown\","
      "\"brunch\":true,\"text\":\"BRUNCH_STAT result unknown\"}\n";
  const bool jsonl = outFormat == sea::out::Format::Jsonl;
  if (step(2) && !gResultPrinted) {
    gResultPrinted = true;
    if (jsonl)
      (void)!::write(1, jres, sizeof(jres) - 1);
    else
      (void)!::write(1, res, sizeof(res) - 1);
    if (brunchStats && !gSplitRun) {
      if (jsonl)
        (void)!::write(1, jbres, sizeof(jbres) - 1);
      else
        (void)!::write(1, bres, sizeof(bres) - 1);
    }
  }
  if (step(3)) {
    if (jsonl)
      (void)!::write(1, jmsg, sizeof(jmsg) - 1);
    else
      (void)!::write(1, msg, sizeof(msg) - 1);
  }
  // where: the phase in progress, and the last progress tick of encode
  if (step(4))
    memPhaseNote.write(1);
  if (step(5) && memLimitPlantHitFault)
    gPlantNull[1024] = 1;
  if (step(6))
    memProgressNote.write(1);
  if (step(7))
    writeMemCurOp(1);
  if (step(8) && gMemLimitFault) {
    static const char fault[] = "mem-limit-fault: SIGSEGV\n";
    static const char jfault[] =
        "{\"kind\":\"stat\",\"key\":\"mem-limit-fault\",\"value\":"
        "\"SIGSEGV\",\"text\":\"mem-limit-fault: SIGSEGV\"}\n";
    if (jsonl)
      (void)!::write(1, jfault, sizeof(jfault) - 1);
    else
      (void)!::write(1, fault, sizeof(fault) - 1);
  }
  if (step(9) && gMemLimitYices) {
    static const char ys[] = "mem-limit-solver: yices\n";
    static const char jys[] =
        "{\"kind\":\"stat\",\"key\":\"mem-limit-solver\",\"value\":"
        "\"yices\",\"text\":\"mem-limit-solver: yices\"}\n";
    if (jsonl)
      (void)!::write(1, jys, sizeof(jys) - 1);
    else
      (void)!::write(1, ys, sizeof(ys) - 1);
  }
  static const char err[] =
      "Error: memory limit (--mem-limit) hit [vc.mem-limit]\n";
  // jsonl: the diag record sea::diag::error would print
  static const char jerr[] =
      "{\"kind\":\"diag\",\"level\":\"error\",\"tag\":\"vc.mem-limit\","
      "\"message\":\"memory limit (--mem-limit) hit\",\"text\":\"Error: "
      "memory limit (--mem-limit) hit [vc.mem-limit]\"}\n";
  if (step(10)) {
    if (jsonl)
      (void)!::write(1, jerr, sizeof(jerr) - 1);
    else
      (void)!::write(2, err, sizeof(err) - 1);
  }
  // a check job's directories (JobDirCleanup.h)
  if (step(11))
    sea::jobdir::removeNow();
  ::_exit(gMemLimitHitStatus);
}

/// z3 ran out of memory outside a check (its memory_max_size, or an
/// allocation that failed): the outcome of a memory limit. Under --mem-limit
/// that is memLimitHit's; else unknown, with the reason a check gives
/// (memout). Writes without allocating.
[[noreturn]] static void z3MemoutHit() {
  if (memLimit)
    memLimitHit();
  outs().flush();
  static const char msg[] = "result: unknown\n";
  static const char jmsg[] = "{\"kind\":\"result\",\"value\":\"unknown\","
                             "\"text\":\"result: unknown\"}\n";
  const bool settled = gResultPrinted;
  if (!settled) {
    gResultPrinted = true;
    if (outFormat == sea::out::Format::Jsonl)
      (void)!::write(1, jmsg, sizeof(jmsg) - 1);
    else
      (void)!::write(1, msg, sizeof(msg) - 1);
  }
  static const char err[] =
      "Warning: the solver returned unknown (memout) [vc.unknown]\n";
  static const char jerr[] =
      "{\"kind\":\"diag\",\"level\":\"warning\",\"tag\":\"vc.unknown\","
      "\"message\":\"the solver returned unknown (memout)\",\"text\":"
      "\"Warning: the solver returned unknown (memout) [vc.unknown]\"}\n";
  if (outFormat == sea::out::Format::Jsonl)
    (void)!::write(1, jerr, sizeof(jerr) - 1);
  else
    (void)!::write(2, err, sizeof(err) - 1);
  // a check job's directories (JobDirCleanup.h)
  sea::jobdir::removeNow();
  ::_exit(settled ? gSettledStatus : 3);
}

/// The LLVM bad-alloc handler (llvm::safe_malloc, SmallVector growth, ...);
/// it must not return.
[[noreturn]] static void memLimitHitLlvm(void *, const char *, bool) {
  memLimitHit();
}

/// --mem-limit: a fault is the memory limit when the address space is used
/// up (rule 1) or a write through a null result is near it (rule 2). Not
/// tuned.
/// Rule 1: an mmap of this much fails with ENOMEM at the fault. glibc's
/// malloc returns null only after a fallback mmap of at least 1 MiB failed
/// (MMAP_AS_MORECORE_SIZE), and a stack that cannot grow has less than a
/// page left.
static constexpr size_t kMemLimitFaultProbe = size_t(1) << 20;
/// Rule 2: a failed malloc of more than kMemLimitFaultProbe can leave more
/// than that. The fault address is below kMemLimitNullRegion (a null result
/// plus a small offset) and the address space left (the RLIMIT_AS set, less
/// the process's size) is below kMemLimitNearMin or kMemLimitNearPercent of
/// the limit, the larger.
static constexpr uintptr_t kMemLimitNullRegion = uintptr_t(64) << 10;
static constexpr uint64_t kMemLimitNearMin = uint64_t(64) << 20;
static constexpr uint64_t kMemLimitNearPercent = 5;

/// The RLIMIT_AS --mem-limit set and the page size, for the fault handler
/// (read at setup: the handler calls neither getrlimit nor sysconf).
static uint64_t gMemLimitBytes = 0, gPageSize = 4096;

/// The SIGSEGV action before memLimitFaultHandler (LLVM's crash handler).
static struct sigaction gPrevSegv;

/// Rule 2's distance: the process's size (/proc/self/statm, first field,
/// pages) is within the margin of gMemLimitBytes. open / read / close only
/// (async-signal-safe, no allocation); false when it cannot be read.
static bool memLimitNear() {
  const int fd = ::open("/proc/self/statm", O_RDONLY | O_CLOEXEC);
  if (fd < 0)
    return false;
  char buf[128];
  const ssize_t n = ::read(fd, buf, sizeof(buf));
  ::close(fd);
  uint64_t pages = 0;
  ssize_t i = 0;
  for (; i < n && buf[i] >= '0' && buf[i] <= '9'; ++i)
    pages = pages * 10 + uint64_t(buf[i] - '0');
  if (i == 0 || !gMemLimitBytes)
    return false;
  const uint64_t size = pages * gPageSize;
  const uint64_t margin =
      std::max(kMemLimitNearMin, gMemLimitBytes / 100 * kMemLimitNearPercent);
  return size + margin > gMemLimitBytes;
}

/// --mem-limit: a SIGSEGV of the memory limit is a malloc that failed where
/// its caller does not check (MLIR's Operation::create and
/// OperandStorage::resize write through it), or a stack that cannot grow.
/// Only a fault the kernel raised counts (si_code > 0, not kill / raise),
/// by rule 1 or rule 2 above (RLIMIT_AS counts the PROT_NONE probe). Any
/// other SIGSEGV is a crash: LLVM's handler reports it.
static void memLimitFaultHandler(int sig, siginfo_t *info, void *ctx) {
  if (info && info->si_code > 0) {
    void *p = ::mmap(nullptr, kMemLimitFaultProbe, PROT_NONE,
                     MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    const bool usedUp = p == MAP_FAILED && errno == ENOMEM;
    if (p != MAP_FAILED)
      ::munmap(p, kMemLimitFaultProbe);
    if (usedUp ||
        (reinterpret_cast<uintptr_t>(info->si_addr) < kMemLimitNullRegion &&
         memLimitNear())) {
      gMemLimitFault = sig;
      memLimitHit();
    }
  }
  if (gPrevSegv.sa_flags & SA_SIGINFO) {
    gPrevSegv.sa_sigaction(sig, info, ctx);
    return;
  }
  if (gPrevSegv.sa_handler != SIG_DFL && gPrevSegv.sa_handler != SIG_IGN) {
    gPrevSegv.sa_handler(sig);
    return;
  }
  // no handler before: the default action, as the fault repeats
  ::sigaction(sig, &gPrevSegv, nullptr);
}

#ifdef WITH_YICES2
/// --mem-limit: Yices's out-of-memory callback (yices.h,
/// yices_set_out_of_mem_callback): without it Yices prints "Out of memory"
/// and exits with status 16. Yices may be left corrupted, so the callback
/// must not use it; memLimitHit does not return (Yices would exit after a
/// callback that returns).
static void memLimitYices() {
  gMemLimitYices = 1;
  memLimitHit();
}
#endif

/// --mem-limit-plant-fault: maps PROT_NONE address space until none is left
/// but --mem-limit-plant-fault-left MiB (no resident memory; RLIMIT_AS
/// counts it). The main stack grows first by kPlantStackRoom: the handler
/// may run on it (Yices's callback), and a real failed allocation leaves
/// room for that.
static constexpr size_t kPlantStackRoom = size_t(64) << 10;
[[gnu::noinline]] static void memLimitPlantGrowStack() {
  volatile char room[kPlantStackRoom];
  for (size_t i = 0; i < kPlantStackRoom; i += 1024)
    room[i] = 0;
}
static void memLimitExhaustAddressSpace() {
  memLimitPlantGrowStack();
  const size_t left = size_t(memLimitPlantFaultLeft) << 20;
  void *reserve = MAP_FAILED;
  if (left)
    reserve = ::mmap(nullptr, left, PROT_NONE,
                     MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  for (size_t n = size_t(1) << 40; n >= 4096;)
    if (::mmap(nullptr, n, PROT_NONE,
               MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1,
               0) == MAP_FAILED)
      n /= 2;
  if (reserve != MAP_FAILED)
    ::munmap(reserve, left);
}

[[noreturn]] static void memLimitPlantNow() {
#ifdef WITH_YICES2
  if (memLimitPlantYices) {
    // a Yices allocation of 32 MiB (the largest bit-vector constant's
    // buffer) fails; the small ones glibc may still serve from free chunks
    yices_init();
    memLimitExhaustAddressSpace();
    (void)yices_bvconst_zero(YICES_MAX_BVSIZE);
  }
#endif
  if (memLimitPlantFault || memLimitPlantCrash) {
    if (memLimitPlantFault)
      memLimitExhaustAddressSpace();
    // a null result plus an offset, as a field of a failed allocation
    gPlantNull[1024] = 1;
  }
  if (memLimitPlantLlvm)
    llvm::report_bad_alloc_error("planted", false);
  memLimitHit();
}

/// --max-nodes / --max-rss exceeded (MemWatch): `result: unknown`, the
/// `budget: hit` line and the census (budget.* lines), with --seam-stats the
/// rewriter's counters, BRUNCH_STAT result / budget / status; error
/// vc.node-budget / vc.rss-budget; exit 8 (a status of its own: not a verdict,
/// and not the unknown 3 of a timeout or --mem-limit). The
/// run is inside Expr construction: it ends here, without unwinding.
[[noreturn]] static void budgetHit(sea::MemWatch::Budget b, uint64_t limit,
                                   const sea::MemWatch::Census &c) {
  // the rewriter's counters of the moment, nested scratch counts included
  const expr::RewriteStats *rw = c.stats ? &*c.stats : nullptr;
  const bool nodes = b == sea::MemWatch::Budget::Nodes;
  const bool test = b == sea::MemWatch::Budget::Test;
  const char *resource = nodes ? "nodes" : test ? "test" : "rss";
  // the census's report below holds the BRUNCH_STAT result
  if (!gResultPrinted) {
    sea::out::Record res("result");
    res.str("value", "unknown");
    res.text = "result: unknown";
    gOut->emit(res);
    gResultPrinted = true;
  }
  raw_ostream &os = queryOut() && !gOut->jsonl() ? errs() : vout();
  printStats(os, [&](sea::stats::Report &r) {
    sea::stats::Line &l = r.line("budget")
                              .value("hit")
                              .kv("resource", resource)
                              .kv("limit", limit)
                              .kv("nodes-live", c.nodesLive)
                              .kv("nodes-made", c.nodesMade);
    for (const auto &[k, v] : sea::memFields(c.mem))
      l.kv(k, v);
    l.kv("phase", c.phase);
    if (c.run)
      l.kv("run", c.run);
    l.kv("time", sea::secondsText(c.time));
    if (c.cacheEntries >= 0)
      l.kv("rw-cache", uint64_t(c.cacheEntries));
    if (rw)
      l.kv("rule-calls", c.ruleCalls);
    if (!c.curOp.empty())
      r.line("budget.op-in-progress")
          .value(c.curOp)
          .kv("nodes", c.curOpNodes)
          .kv("at", sea::log::textValue(c.curOpAt));
    for (const auto &o : c.ops)
      r.line("budget.op").value(o.op).kv("live", o.live);
    std::vector<sea::MemWatch::RuleCount> rules = c.rules;
    std::sort(rules.begin(), rules.end(), [](const auto &x, const auto &y) {
      return x.total != y.total ? x.total > y.total : x.rule < y.rule;
    });
    if (rules.size() > memTop)
      rules.resize(memTop);
    for (const auto &ru : rules)
      r.line("budget.rule")
          .value(ru.rule)
          .kv("fired", ru.total)
          .kv("recent", ru.recent);
    for (const auto &st : c.sites)
      r.line("budget.site")
          .value(st.op)
          .kv("nodes", st.nodes)
          .kv("at", sea::log::textValue(st.where));
    if (seamStats && rw)
      rw->report(r, "seam.");
    resultLine(r, "unknown");
    r.line("budget")
        .value(resource)
        .brunch(sea::stats::Brunch::Value)
        .brunchOnly();
    r.line("status").value(8).brunch(sea::stats::Brunch::Value).brunchOnly();
  });
  gOut->flush();
  sea::diag::error(
      test    ? "vc.test-budget"
      : nodes ? "vc.node-budget"
              : "vc.rss-budget",
      test    ? "--budget-test-hit: a hit at the end of phase " + c.phase
      : nodes ? "more than " + std::to_string(limit) +
                    " live Expr nodes (--max-nodes) in phase " + c.phase +
                    ": stopped, the census is in the "
                    "budget.* lines"
              : "resident memory above " + std::to_string(limit) +
                    " MiB (--max-rss) in phase " + c.phase +
                    ": stopped, the census is in the budget.* "
                    "lines");
  sea::diag::printSummary();
  errs().flush();
  // a check job's directories (JobDirCleanup.h)
  sea::jobdir::removeNow();
  ::_exit(8);
}

static cl::list<std::string>
    configFiles("config",
                cl::desc("Read options from a config file or profile name "
                         "(repeatable); default none"),
                cl::value_desc("file|name"), sea::helpMain, cl::cat(catConfig));

/// The directories a bare --config name is looked up in, in order.
static std::vector<std::string> profileDirs(const char *argv0) {
  std::vector<std::string> dirs;
  if (const char *env = std::getenv("SEA_MLIR_PROFILE_PATH")) {
    SmallVector<StringRef> parts;
    StringRef(env).split(parts, ':', -1, /*KeepEmpty=*/false);
    for (StringRef p : parts)
      dirs.push_back(p.str());
  }
  // found from the executable's real path (sea/Support/InstallLayout.h):
  // the install's profiles, then the source tree of a build directory
  std::string exe = sea::mainExecutableRealPath(argv0);
  if (!exe.empty()) {
    dirs.push_back(sea::installShareDir(exe, "sea-mlir/profiles"));
    std::string src = sea::buildSourceTree(exe);
    if (!src.empty())
      dirs.push_back(std::string(sea::joinClean(src, "profiles")));
  }
  return dirs;
}

/// --config: takes the --config options out of \p argv and returns the
/// arguments to parse: argv[0], each config's options in order, then the
/// rest of the command line (cl::opt keeps the last value: later configs,
/// then the command line, win). \p loaded gets the resolved paths. False
/// (after a diagnostic) if a config cannot be found or read.
static bool expandConfigs(int argc, char **argv, StringSaver &saver,
                          BumpPtrAllocator &alloc,
                          SmallVectorImpl<const char *> &out,
                          std::vector<std::string> &loaded) {
  SmallVector<StringRef> names;
  SmallVector<const char *> rest;
  bool positional = false;
  for (int i = 1; i < argc; ++i) {
    StringRef a = argv[i];
    if (!positional && a == "--")
      positional = true;
    StringRef opt = a;
    if (!positional && (opt.consume_front("--") || opt.consume_front("-"))) {
      if (opt.consume_front("config=")) {
        names.push_back(opt);
        continue;
      }
      if (opt == "config" && i + 1 < argc) {
        names.push_back(argv[++i]);
        continue;
      }
    }
    rest.push_back(argv[i]);
  }
  out.push_back(argv[0]);
  std::vector<std::string> dirs;
  for (StringRef name : names) {
    SmallString<256> path;
    const bool bare = !name.contains('/') && sys::path::extension(name).empty();
    if (bare) {
      if (dirs.empty())
        dirs = profileDirs(argv[0]);
      for (const std::string &d : dirs) {
        SmallString<256> p(d);
        sys::path::append(p, name + ".cfg");
        if (sys::fs::is_regular_file(p)) {
          path = p;
          break;
        }
      }
    } else if (sys::fs::is_regular_file(name)) {
      path = name;
    }
    if (path.empty()) {
      std::string where;
      if (bare)
        for (const std::string &d : dirs)
          where += (where.empty() ? "" : ", ") + d;
      sea::diag::error("vc.config-not-found",
                       "--config=" + name + ": " +
                           (bare
                                ? "no " + name + ".cfg in " +
                                      (where.empty() ? "(no directory)" : where)
                                : "no such file"));
      return false;
    }
    sys::fs::make_absolute(path);
    sys::path::remove_dots(path, /*remove_dot_dot=*/true);
    // a --config inside a config is LLVM's: a path, or a file name (with
    // its extension) in the profile directories; not printed (use @file)
    if (dirs.empty())
      dirs = profileDirs(argv[0]);
    SmallVector<StringRef> searchDirs(dirs.begin(), dirs.end());
    cl::ExpansionContext ectx(alloc, cl::tokenizeConfigFile);
    ectx.setSearchDirs(searchDirs);
    if (Error e = ectx.readConfigFile(saver.save(path.str()), out)) {
      sea::diag::error("vc.config-read",
                       "--config=" + name + ": " + toString(std::move(e)));
      return false;
    }
    loaded.push_back(std::string(path));
    // a later error follows the last --format read so far: this config's
    // (and the earlier ones'), unless the command line has one
    SmallVector<const char *> known(std::next(out.begin()), out.end());
    known.append(rest.begin(), rest.end());
    if (std::optional<sea::out::Format> f = sea::diag::formatOption(known))
      sea::diag::setFormat(*f);
  }
  out.append(rest.begin(), rest.end());
  return true;
}

static cl::opt<sea::PrintMode> printMode(
    "print", cl::desc("Print ops in a sat replay: lines (default), tree, off"),
    cl::init(sea::PrintMode::Lines),
    cl::values(clEnumValN(sea::PrintMode::Lines, "lines",
                          "one `print:` line each, scopes as dotted paths "
                          "(default)"),
               clEnumValN(sea::PrintMode::Tree, "tree", "indented by scope"),
               clEnumValN(sea::PrintMode::Off, "off", "none")),
    cl::cat(catReplay));

static cl::opt<uint64_t> printLimit(
    "print-limit",
    cl::desc("At most this many print lines; default 1000 (0: none)"),
    cl::init(1000), cl::cat(catReplay));

static cl::opt<bool>
    printLocs("print-locs",
              cl::desc("Append at=<file:line:col> to print lines; default off"),
              cl::init(false), cl::cat(catReplay));

static cl::opt<sea::PrintRefs> printRefs(
    "print-refs",
    cl::desc(
        "Convert prints before the lowering: asis (default), weak, strong"),
    cl::init(sea::PrintRefs::AsIs),
    cl::values(clEnumValN(sea::PrintRefs::AsIs, "asis", "as written (default)"),
               clEnumValN(sea::PrintRefs::Weak, "weak",
                          "by name: a value optimized away prints <dangling>"),
               clEnumValN(sea::PrintRefs::Strong, "strong",
                          "SSA operands: values kept through the lowering")),
    cl::cat(catReplay));

// Case splitting of the VC (sea/VC/Split.h, docs/design/Split.md)
static cl::list<std::string>
    splitBool("split", cl::CommaSeparated,
              cl::desc("Split the VC on an i1 value or block guard (VC name or "
                       "@file:line); default none"),
              cl::value_desc("selector"), cl::cat(catSplit));
static cl::list<std::string>
    splitLeaves("split-leaves", cl::CommaSeparated,
                cl::desc("Split the VC on the leaves of an ite-valued address "
                         "or integer; default none"),
                cl::value_desc("selector"), cl::cat(catSplit));
static cl::opt<bool>
    splitAuto("split-auto",
              cl::desc("With --seam: pick the address to split on, then split "
                       "on its leaves; default off"),
              cl::init(false), cl::cat(catSplit));
static cl::opt<bool> splitCandidatesOpt(
    "split-candidates",
    cl::desc(
        "With --seam: list split targets and exit (no solver); default off"),
    cl::init(false), cl::cat(catSplit));
static cl::opt<unsigned> splitCandidatesMax(
    "split-candidates-max",
    cl::desc("--split-candidates: lines per list; default 20 (0: all)"),
    cl::init(20), cl::cat(catSplit), sea::helpPageOnly);
static cl::opt<unsigned> splitMaxParts(
    "split-max-parts",
    cl::desc("Most parts of a split; default 64; more is an error"),
    cl::init(64), cl::cat(catSplit));
static cl::opt<unsigned> splitMaxPaths(
    "split-max-paths",
    cl::desc("--split-leaves: most paths of an ite tree; default 1024"),
    cl::init(1024), cl::cat(catSplit), sea::helpPageOnly);
static cl::opt<bool> splitCheck(
    "split-check",
    cl::desc("z3 check of each split level; default on (failed: exit 5)"),
    cl::init(true), cl::cat(catSplit), sea::helpPageOnly);
static cl::opt<uint64_t> splitCheckRlimit(
    "split-check-rlimit",
    cl::desc("z3 rlimit per --split-check query; default 10000000"),
    cl::init(10000000), cl::cat(catSplit), sea::helpPageOnly);
static cl::opt<bool>
    splitStopOnSat("split-stop-on-sat",
                   cl::desc("Stop at the first sat part; default off"),
                   cl::init(false), cl::cat(catSplit));
static cl::opt<std::string>
    splitPlant("x-split-plant", cl::Hidden,
               cl::desc("Test only: plant a split construction bug"),
               cl::cat(catSplit));
static cl::opt<std::string> splitSmt2(
    "split-smt2",
    cl::desc("Write part N's query to <prefix>.part<N>.smt2; default none"),
    cl::value_desc("prefix"), cl::cat(catSplit));

// --agent: the router; --agent=<topic>: one workflow topic; --agent=all:
// everything (tools/sea-vc/AgentGuideText.h)
static cl::opt<std::string> agent(
    "agent",
    cl::desc(
        "Print the agent guide (=<topic>: one topic) and exit; default none"),
    cl::ValueOptional, cl::value_desc("topic"), sea::helpMain,
    cl::cat(catOutput));

// --help-page: the list of pages; --help-page=<page>: a category's options,
// with those --help leaves out (sea/Support/HelpPages.h)
static cl::opt<std::string>
    helpPage("help-page",
             cl::desc("List the help pages (=<page>: print one) and "
                      "exit; default none"),
             cl::ValueOptional, cl::value_desc("page"), sea::helpMain,
             cl::cat(catOutput));

// --help: the pointer to --agent first (the overview) and last; the
// overview's second line names the help pages (built in main, once every
// option is registered); the uf page ends with the syntax of UFs and axioms
// (AgentGuideText.h)
static const sea::HelpPageText helpPageTexts[] = {{&catUf, seavc::kUfHelpText}};
static const sea::HelpPages helpPages{"sea-vc", helpPageCategories,
                                      helpPageTexts};
static const std::string helpEpilogue =
    "\n" + sea::agentPointer("sea-vc") + "\n";
static cl::extrahelp helpMore(helpEpilogue.c_str());

/// --version: the solvers linked in (their library versions at run time)
static void printSolverVersions(raw_ostream &os) {
  unsigned ma, mi, bu, re;
  Z3_get_version(&ma, &mi, &bu, &re);
  os << "  z3 " << ma << "." << mi << "." << bu << "." << re << "\n";
#ifdef WITH_YICES2
  os << "  yices " << yices_version << "\n";
#else
  os << "  yices: not built (--solver=yices disabled)\n";
#endif
#ifdef WITH_BITWUZLA
  os << "  bitwuzla " << bitwuzla::version() << "\n";
#else
  os << "  bitwuzla: not built (--solver=bitwuzla disabled)\n";
#endif
}

static int fail(const Twine &msg) {
  sea::diag::toolError("sea-vc", msg);
  return 1;
}

static cl::list<std::string> solverUnbuilt(
    "x-solver-unbuilt", cl::Hidden, cl::CommaSeparated,
    cl::desc("Test only: the lemma engine check takes these solvers as not "
             "built (lemma.engine-unavailable)"),
    cl::cat(catSolve));

/// The engines and z3 parameters of the lemmas whose obligation asserts
/// (sea.lemma) are in \p program (docs/design/LemmaJobs.md, section 5),
/// before any pass. Under \p reach no assert is checked: nothing to do.
///  - lemma.engine-unavailable: an engine this sea-vc was built without;
///  - lemma.engine-mismatch: one query (no --split-asserts) with an
///    obligation whose engine is not the run's solver (D4: never another
///    solver in its place);
///  - the lemma's z3_params: applied to the one query when every assert of
///    the program belongs to one lemma (D10: the program of that lemma's
///    obligation), merged with --z3-param (the lemma's keys win); else
///    warnings lemma.z3-params-unused (one query) / lemma.z3-params-ignored
///    (--split-asserts, a part without engine under a solver not z3).
static LogicalResult lemmaEngines(sea::ProgramOp program, bool reach) {
  struct Use {
    std::string engine;
    std::vector<std::string> z3Params;
  };
  llvm::MapVector<StringRef, Use> uses;
  bool otherAssert = false;
  program.walk([&](sea::AssertOp a) {
    auto l = a->getAttrOfType<StringAttr>(sea::kLemmaAttr);
    if (!l) {
      otherAssert = true;
      return;
    }
    Use &u = uses[l.getValue()];
    if (auto e = a->getAttrOfType<StringAttr>(sea::kLemmaEngineAttr))
      u.engine = e.getValue().str();
    if (auto ps = a->getAttrOfType<ArrayAttr>(sea::kLemmaZ3ParamsAttr)) {
      u.z3Params.clear();
      for (Attribute p : ps)
        u.z3Params.push_back(cast<StringAttr>(p).getValue().str());
    }
  });
  if (uses.empty() || reach) {
    if (reach &&
        llvm::any_of(uses, [](auto &u) { return !u.second.z3Params.empty(); }))
      sea::diag::warn("lemma.z3-params-unused",
                      "a lemma has z3_params: they apply to its parts "
                      "under --split-asserts; --reach runs with the command "
                      "line's solver options");
    return success();
  }
  const std::string solver = sea::solver::backendName(backend);
  for (auto &[lemma, u] : uses) {
    if (u.engine.empty())
      continue;
    Backend b = u.engine == "yices"      ? Backend::Yices
                : u.engine == "bitwuzla" ? Backend::Bitwuzla
                                         : Backend::Z3;
    if (!sea::solver::available(b) ||
        llvm::is_contained(solverUnbuilt, u.engine)) {
      sea::diag::error(
          "lemma.engine-unavailable",
          "lemma @" + lemma + " has engine " + u.engine +
              ", which this sea-vc was built without (configure with " +
              (b == Backend::Yices
                   ? "-DSEA_ENABLE_YICES=ON -DYICES2_ROOT=<install>"
               : b == Backend::Bitwuzla ? "-DBITWUZLA_ROOT=<install>"
                                        : "-DZ3_ROOT=<install>") +
              "); no other solver proves its obligation");
      return failure();
    }
    if (!splitAssertsOpt && u.engine != solver) {
      sea::diag::error(
          "lemma.engine-mismatch",
          "lemma @" + lemma + " has engine " + u.engine +
              ", but this one query runs --solver=" + solver +
              ": run its obligation as parts of their own, --split-asserts "
              "(each part of the lemma runs " +
              u.engine +
              "), or sea-split-lemmas (a part per lemma), or with "
              "--solver=" +
              u.engine + " (docs/design/LemmaJobs.md)");
      return failure();
    }
  }
  const bool anyZ3Params =
      llvm::any_of(uses, [](auto &u) { return !u.second.z3Params.empty(); });
  if (!anyZ3Params)
    return success();
  // a part of --split-asserts is one query of the job that made it, which
  // warned for all its parts and passed the lemma's parameters on argv
  const bool isPart = program->hasAttr(sea::kSplitAssertAttr);
  if (splitAssertsOpt) {
    // the parts of a lemma with engine z3 run z3 whatever the job's solver
    if (!z3Family() && llvm::any_of(uses, [](auto &u) {
          return !u.second.z3Params.empty() && u.second.engine.empty();
        }))
      sea::diag::warn("lemma.z3-params-ignored",
                      "a lemma has z3_params, but the solver is not z3: "
                      "they have no effect on its parts");
    return success();
  }
  // one query: the lemma's own when it holds every assert (D10)
  if (otherAssert || uses.size() != 1) {
    if (!isPart)
      sea::diag::warn("lemma.z3-params-unused",
                      "a lemma has z3_params: they apply to its parts "
                      "under --split-asserts, or to a query whose asserts are "
                      "all its own; this one query runs with the command "
                      "line's solver options");
    return success();
  }
  const std::vector<std::string> &lemmaParams = uses.front().second.z3Params;
  if (!z3Family()) {
    if (!isPart)
      sea::diag::warn("lemma.z3-params-ignored",
                      "a lemma has z3_params, but the solver is not z3: "
                      "they have no effect on its query");
    return success();
  }
  // z3 reads a name case-insensitively, `-` as `_`
  auto key = [](StringRef kv) {
    std::string k = kv.split('=').first.trim().lower();
    llvm::replace(k, '-', '_');
    return k;
  };
  std::vector<std::string> merged;
  for (const std::string &kv : z3Params)
    if (llvm::none_of(lemmaParams,
                      [&](const std::string &l) { return key(l) == key(kv); }))
      merged.push_back(kv);
  for (const std::string &kv : lemmaParams) {
    auto [k, v] = StringRef(kv).split('=');
    std::string perr;
    if (!sea::z3SetGlobalParam(k.trim().str(), v.trim().str(), perr)) {
      sea::diag::error("smt.z3-param", "z3 rejects z3_params entry " + kv +
                                           " of lemma @" + uses.front().first +
                                           ": " + perr);
      return failure();
    }
    merged.push_back(kv);
  }
  z3Params.clear();
  for (std::string &kv : merged)
    z3Params.push_back(std::move(kv));
  return success();
}

static void printValue(raw_ostream &os, Value v) {
  if (Operation *op = v.getDefiningOp())
    os << op->getName() << " " << op->getLoc();
  else
    os << "block-arg " << v.getLoc();
}

/// A confirmed sat whose replay fails a premise assert (kPremiseAttr) \p pa
/// (the branch sea-merge-asserts made of it, or the assert): the
/// `premise.failed: <name> [size=<n> room=<r>] at=<where>` line and the
/// error vc.premise-failed. symbolic-size-bound (placement's
/// `assert(size ule room)`): the allocation's size in the counterexample
/// (the model's value of the icmp's left operand, which the replay
/// validated) and its room; `?` if the condition is not that icmp any more.
static void reportPremiseFailed(StringRef name, Operation &pa,
                                const sea::RunResult &run,
                                sea::solver::Model &model, sea::SeaOpSem &sem,
                                sea::OpSemContext &ctx) {
  Value cond;
  if (auto cbr = dyn_cast<sea::CondBrOp>(pa))
    cond = cbr.getCondition();
  else if (auto a = dyn_cast<sea::AssertOp>(pa))
    cond = a.getCond();
  else if (isa<sea::BrOp>(pa))
    cond = sea::prunedAssertCond(pa); // sea-prune-edges kept the failure
  std::optional<APInt> size, room;
  if (auto cmp = cond ? cond.getDefiningOp<sea::ICmpOp>() : sea::ICmpOp();
      cmp && cmp.getPredicate() == sea::ICmpPredicate::ule) {
    APInt k;
    if (matchPattern(cmp.getRhs(), m_ConstantInt(&k)))
      room = k;
    unsigned w = cmp.getLhs().getType().getIntOrFloatBitWidth();
    if (expr::Expr t = sem.solverTerm(sem.lookup(cmp.getLhs(), ctx)))
      size = sea::numeralToAPInt(model.eval(t, /*complete=*/true), w);
  }
  const bool sizeBound = name == "symbolic-size-bound";
  std::string at = run.assertLoc ? sea::formatLoc(*run.assertLoc) : "";
  if (at.empty())
    at = "-";
  sea::out::Record rec("premise");
  rec.str("status", "failed").str("name", name);
  raw_string_ostream os(rec.text);
  os << "premise.failed: " << name;
  auto field = [&](StringRef key, const std::optional<APInt> &v) {
    os << " " << key << "=";
    if (v) {
      v->print(os, /*isSigned=*/false);
      rec.integer(key, *v);
    } else {
      os << "?";
      rec.set(key, "null");
    }
  };
  if (sizeBound) {
    field("size", size);
    field("room", room);
  }
  os << " at=" << at;
  if (run.assertLoc)
    sea::addLocFields(rec, "at", *run.assertLoc);
  gOut->emit(rec);
  gOut->flush();
  std::string what = "sat, but the counterexample fails a premise assert (" +
                     name.str() +
                     "), not the property: the answer is "
                     "inconclusive";
  if (sizeBound) {
    what += "; an allocation of non-constant size exceeds the room "
            "placement reserved for it";
    if (size && room) {
      SmallString<24> n, r;
      size->toStringUnsigned(n);
      room->toStringUnsigned(r);
      what += " (size " + n.str().str() + ", room " + r.str().str() +
              "): bound the size in the harness, or rerun with "
              "--max-symbolic-size=" +
              n.str().str() +
              " or more if placement can give that much room (else "
              "place.out-of-space)";
    }
  }
  sea::diag::error("vc.premise-failed", what,
                   run.assertLoc ? std::optional<Location>(*run.assertLoc)
                                 : std::nullopt);
}

/// MLIR's pass-manager options (--mlir-print-ir-*, --mlir-pass-statistics,
/// crash reproducers) and --mlir-timing, on a PassManager sea-vc built;
/// \p timing: the scope its pass timers nest in (the phase that runs it;
/// default the root)
static LogicalResult configurePM(PassManager &pm,
                                 mlir::TimingScope *timing = gTiming) {
  if (failed(mlir::applyPassManagerCLOptions(pm)))
    return failure();
  sea::addPassLog(pm);
  if (timing)
    pm.enableTiming(*timing);
  return success();
}

/// --reach-programs: R_T (sea-reach-target) of each target of `program`,
/// on a copy of `module`, to <dir>/reach-<k>.mlir; a `reach.program` record
/// per target, then `reach.programs`. The status of the run.
static int writeReachPrograms(ModuleOp module, sea::ProgramOp program,
                              ArrayRef<sea::ReachTarget> targets) {
  if (std::error_code ec = sys::fs::create_directories(reachPrograms))
    return fail("cannot create '" + reachPrograms + "': " + ec.message());
  for (auto [k, t] : llvm::enumerate(targets)) {
    OwningOpRef<ModuleOp> copy = module.clone();
    sea::ProgramOp p;
    for (auto q : copy->getOps<sea::ProgramOp>())
      if (q.getSymName() == program.getSymName())
        p = q;
    // the same target on the copy, by its id (--reach-only may have
    // selected some)
    std::vector<sea::ReachTarget> ts = sea::collectReachTargets(p, reachKinds);
    const std::string &id = t.id;
    auto same = llvm::find_if(
        ts, [&](const sea::ReachTarget &u) { return u.id == id; });
    if (same == ts.end())
      return fail("--reach-programs: the targets of a copy of the program "
                  "differ (a bug)");
    if (failed(sea::buildReachTargetProgram(p, same->op, t.id)))
      return 1;
    SmallString<128> path(reachPrograms);
    sys::path::append(path, "reach-" + Twine(k) + ".mlir");
    // with the locations; R_T's own target has its id in sea.reach_target
    if (failed(sea::writeFileAtomic(
            path,
            [&](raw_ostream &os) {
              copy->print(os, OpPrintingFlags().enableDebugInfo(true, false));
              return success();
            },
            "vc.reach-programs", "--reach-programs")))
      return 1;
    std::string at = sea::formatLoc(t.loc);
    sea::out::Record rec("reach.program");
    rec.str("id", t.id).str("op", t.opName).str("file", path.str());
    rec.text = "reach.program: " + t.id + " op=" + t.opName +
               " file=" + path.str().str() + " at=" + (at.empty() ? "-" : at);
    sea::addLocFields(rec, "at", t.loc);
    if (t.site >= 0) {
      rec.num("site", uint64_t(t.site));
      rec.text += " site=" + std::to_string(t.site);
    }
    if (!t.of.empty()) {
      rec.str("of", t.of);
      rec.text += " of=" + t.of;
    }
    gOut->emit(rec);
  }
  vout() << "reach.programs: " << targets.size() << " dir=" << reachPrograms
         << "\n";
  gOut->flush();
  return 0;
}

// --ite-stats: the census of one encoding (sea::IteCensus), by kind and
// source location
// (toStderr: under --smt2 in text, where stdout is the query, the lines go
// to stderr, as the other statistics)
static void printIteStats(const sea::IteCensus &c, sea::ProgramOp program,
                          bool toStderr) {
  auto emit = [&](const sea::out::Record &rec) {
    if (toStderr)
      errs() << rec.text << "\n";
    else
      gOut->emit(rec);
  };
  sea::ValueNames vn(program);
  const size_t cap = iteStatsMax ? size_t(iteStatsMax) : SIZE_MAX;
  auto locOf = [](Value v) {
    std::string l = sea::formatLoc(v.getLoc());
    // a join's block argument without a position: its block's first op's
    if (l.empty())
      if (auto a = dyn_cast<BlockArgument>(v))
        if (!a.getOwner()->empty())
          l = sea::formatLoc(a.getOwner()->front().getLoc());
    return l.empty() ? std::string("-") : l;
  };
  struct Site {
    std::string loc, name;
    unsigned values = 0, leaves = 0, conds = 0, guardAtoms = 0, capped = 0;
  };
  for (const char *kind : {"mem", "addr", "int"}) {
    std::vector<Site> sites;
    std::map<std::string, size_t> at;
    unsigned n = 0, overGuards = 0, leavesMax = 0, capped = 0;
    for (const sea::IteCensus::Value &v : c.values) {
      if (StringRef(v.kind) != kind)
        continue;
      ++n;
      overGuards += v.guardAtoms > 0;
      capped += v.capped;
      leavesMax = std::max(leavesMax, v.leaves);
      std::string l = locOf(v.value);
      auto [it, fresh] = at.try_emplace(l, sites.size());
      if (fresh) {
        Site st;
        st.loc = l;
        st.name = vn.name(v.value).str();
        sites.push_back(st);
      }
      Site &st = sites[it->second];
      ++st.values;
      st.leaves = std::max(st.leaves, v.leaves);
      st.conds = std::max(st.conds, v.conds);
      st.guardAtoms = std::max(st.guardAtoms, v.guardAtoms);
      st.capped += v.capped;
    }
    std::stable_sort(sites.begin(), sites.end(),
                     [](const Site &a, const Site &b) {
                       return a.leaves != b.leaves ? a.leaves > b.leaves
                                                   : a.values > b.values;
                     });
    const size_t listed = std::min(sites.size(), cap);
    {
      sea::out::Record rec("ite-values");
      rec.str("value_kind", kind)
          .num("values", n)
          .num("over_guards", overGuards)
          .num("sites", sites.size())
          .num("listed", listed)
          .num("dropped", sites.size() - listed)
          .num("leaves_max", leavesMax)
          .num("capped", capped);
      rec.text = std::string("ite.values: kind=") + kind +
                 " values=" + std::to_string(n) +
                 " over-guards=" + std::to_string(overGuards) +
                 " sites=" + std::to_string(sites.size()) +
                 " listed=" + std::to_string(listed) +
                 " dropped=" + std::to_string(sites.size() - listed) +
                 " leaves-max=" + std::to_string(leavesMax) +
                 " capped=" + std::to_string(capped);
      emit(rec);
    }
    for (size_t i = 0; i < listed; ++i) {
      const Site &st = sites[i];
      sea::out::Record rec("ite-site");
      rec.str("value_kind", kind)
          .num("values", st.values)
          .num("leaves", st.leaves)
          .num("conds", st.conds)
          .num("guard_atoms", st.guardAtoms)
          .num("capped", st.capped)
          .str("name", st.name)
          .str("loc", st.loc);
      rec.text = std::string("ite.site: kind=") + kind +
                 " values=" + std::to_string(st.values) +
                 " leaves=" + std::to_string(st.leaves) +
                 " conds=" + std::to_string(st.conds) +
                 " guard-atoms=" + std::to_string(st.guardAtoms) +
                 " capped=" + std::to_string(st.capped) + " name=" + st.name +
                 " loc=" + st.loc;
      emit(rec);
    }
  }
  // the loads at non-ground addresses, by kind and location
  std::map<std::string, uint64_t> byKind;
  std::vector<std::tuple<std::string, std::string, uint64_t>> sites;
  std::map<std::pair<std::string, std::string>, size_t> at;
  for (const sea::IteCensus::Load &l : c.loads) {
    ++byKind[l.kind];
    std::string loc = sea::formatLoc(l.op->getLoc());
    if (loc.empty())
      loc = "-";
    auto [it, fresh] = at.try_emplace({l.kind, loc}, sites.size());
    if (fresh)
      sites.emplace_back(l.kind, loc, 0);
    ++std::get<2>(sites[it->second]);
  }
  std::stable_sort(sites.begin(), sites.end(),
                   [](const auto &a, const auto &b) {
                     return std::get<2>(a) > std::get<2>(b);
                   });
  const size_t listed = std::min(sites.size(), cap);
  {
    sea::out::Record rec("ite-loads");
    rec.num("loads", c.allLoads)
        .num("dynamic", c.loads.size())
        .num("ite", byKind["ite"])
        .num("ite_index", byKind["ite-index"])
        .num("from_bits", byKind["from-bits"])
        .num("symbolic", byKind["symbolic"])
        .num("sites", sites.size())
        .num("listed", listed)
        .num("dropped", sites.size() - listed);
    rec.text = "ite.loads: loads=" + std::to_string(c.allLoads) +
               " dynamic=" + std::to_string(c.loads.size()) +
               " ite=" + std::to_string(byKind["ite"]) +
               " ite-index=" + std::to_string(byKind["ite-index"]) +
               " from-bits=" + std::to_string(byKind["from-bits"]) +
               " symbolic=" + std::to_string(byKind["symbolic"]) +
               " sites=" + std::to_string(sites.size()) +
               " listed=" + std::to_string(listed) +
               " dropped=" + std::to_string(sites.size() - listed);
    emit(rec);
  }
  for (size_t i = 0; i < listed; ++i) {
    const auto &[kind, loc, k] = sites[i];
    sea::out::Record rec("ite-load-site");
    rec.str("addr_kind", kind).num("loads", k).str("loc", loc);
    rec.text = "ite.load-site: kind=" + kind + " loads=" + std::to_string(k) +
               " loc=" + loc;
    emit(rec);
  }
}

int main(int argc, char **argv) {
  // a part or a cut round starts with SIGINT / SIGTERM / SIGHUP blocked
  // (JobDirCleanup.h): unblocked first. Then, before InitLLVM's handlers,
  // the signals the job directories' cleanup leaves alone (ignored by the
  // parent, as under nohup)
  sea::jobdir::unblockOnStart();
  sea::jobdir::noteInherited();
  InitLLVM y(argc, argv);
  // SEA_LOG / SEA_LOG_FILE, before --log entries override them
  sea::log::init();
  mlir::registerPassManagerCLOptions();
  mlir::registerDefaultTimingManagerCLOptions();
  mlir::registerAsmPrinterCLOptions();
  // --mlir-disable-threading (and the diagnostic options): read by the
  // MLIRContext constructor
  mlir::registerMLIRContextCLOptions();
  // Repeated warnings are summarized at exit, whatever the exit path.
  struct Summary {
    ~Summary() { sea::diag::printSummary(); }
  } summary;
  // diagnostics follow --format from the start (jsonl: diag records): the
  // command line's, before the --config files are read, then the last one
  // of the options read so far (docs/reference/output-formats.md)
  sea::diag::setFormat(
      sea::diag::formatOption(ArrayRef<const char *>(argv + 1, argv + argc))
          .value_or(sea::out::Format::Text));
  // --config files: their options first, then the command line's
  BumpPtrAllocator configAlloc;
  StringSaver configSaver(configAlloc);
  SmallVector<const char *> args;
  std::vector<std::string> configsLoaded;
  if (!expandConfigs(argc, argv, configSaver, configAlloc, args, configsLoaded))
    return 1;
  sea::setVersionPrinter("sea-vc", printSolverVersions);
  // the library's options: --log / --log-file under output (--log with a
  // one-line description); MLIR's under a category of their own, in
  // --help-hidden only, except --mlir-timing (the slow topic recommends it);
  // LLVM's --color hidden (no behaviour changes)
  static cl::OptionCategory catMlir(
      "mlir: MLIR's pass-manager, printing and timing options "
      "(docs/agents/sea-vc/output.md)");
  for (auto &[name, opt] : cl::getRegisteredOptions()) {
    if (name == "log" || name == "log-file")
      opt->addCategory(catOutput);
    if (name == "log") // one line; the full text: docs/agents/sea-vc/output.md
      opt->setDescription("Select logs: <tag|prefix.*|*>[:level],... "
                          "(--log=help lists the tags); default none");
    else if (name == "log-file")
      opt->setDescription("Append log events to this file instead of "
                          "stderr (also SEA_LOG_FILE); default stderr");
    else if (name == "color")
      opt->setHiddenFlag(cl::Hidden);
    else if (name == "mlir-timing") { // the slow topic recommends it
      opt->addCategory(catSlow);
      opt->setDescription("Time each phase and pass (stderr, at exit); "
                          "default off");
    } else if (name.starts_with("mlir-")) {
      opt->addCategory(catMlir);
      opt->setHiddenFlag(cl::Hidden);
    }
  }
  sea::applyHelpPages(helpPages);
  const std::string helpOverview = "Verify a sea program with a VC\n\n" +
                                   sea::agentPointer("sea-vc") + "\n" +
                                   sea::helpPagesText(helpPages);
  // a usage error points to the guide as well
  if (!sea::diag::parseCommandLine(args.size(), args.data(), helpOverview,
                                   "sea-vc",
                                   "sea-vc: " + sea::agentPointer("sea-vc") +
                                       " Options: sea-vc --help."))
    return 1;
  // the parsed --format (the pre-scan's choice, unless it misread one)
  sea::diag::setFormat(outFormat);
  if (!diagKindPrefix.empty())
    sea::diag::setKindPrefix(diagKindPrefix);
  for (const std::string &kv :
       llvm::concat<std::string>(yicesParams, yicesConfig)) {
    auto [k, v] = StringRef(kv).split('=');
    if (k.empty() || v.empty()) {
      return fail("--yices-param / --yices-config wants key=value, got '" + kv +
                  "'");
    }
  }
  sea::setZ3ErrorHooks(
      [] {
        if (gOut)
          gOut->flush();
      },
      z3MemoutHit);
  for (const std::string &kv : z3Params) {
    auto [k, v] = StringRef(kv).split('=');
    if (k.empty() || v.empty()) {
      return fail("--z3-param wants key=value, got '" + kv + "'");
    }
    // z3 only warns about an unknown name or a bad value: report it
    std::string perr;
    if (!sea::z3SetGlobalParam(k.str(), v.str(), perr)) {
      sea::diag::error("smt.z3-param",
                       "z3 rejects --z3-param " + kv + ": " + perr);
      return 1;
    }
  }
  if (z3AigMaxMemory.getNumOccurrences()) {
    // z3 reads a name case-insensitively, `-` as `_`
    if (llvm::any_of(z3Params, [](const std::string &kv) {
          std::string k = StringRef(kv).split('=').first.lower();
          llvm::replace(k, '-', '_');
          return k == "tactic.qfbv.aig.max_memory";
        })) {
      sea::diag::error("smt.z3-param",
                       "--z3-aig-max-memory and --z3-param="
                       "tactic.qfbv.aig.max_memory set one parameter: give "
                       "one");
      return 1;
    }
    std::string perr;
    if (!sea::z3SetGlobalParam("tactic.qfbv.aig.max_memory",
                               std::to_string(z3AigMaxMemory), perr)) {
      sea::diag::error("smt.z3-param", "z3 rejects --z3-aig-max-memory=" +
                                           std::to_string(z3AigMaxMemory) +
                                           ": " + perr);
      return 1;
    }
  }
  if (helpPage.getNumOccurrences())
    return sea::runHelpPage(errs(), helpPages, helpPage);
  if (agent.getNumOccurrences()) {
    sea::AgentGuide guide{"sea-vc", seavc::kAgentRouter, seavc::kAgentTopics};
    return sea::runAgentGuide(outs(), errs(), guide, agent, argv[0]);
  }
  // --smt2 / --terms in text: stdout is the query, so every statistic and
  // info line of the emitter goes to stderr (the query is written to outs())
  sea::out::Emitter emitter(
      queryOut() && outFormat == sea::out::Format::Text ? errs() : outs(),
      outFormat);
  gOut = &emitter;
  sea::log::setFormat(outFormat);
  // --mlir-timing: reported on stderr when main returns
  mlir::DefaultTimingManager timing;
  mlir::applyDefaultTimingManagerCLOptions(timing);
  mlir::TimingScope timingRoot = timing.getRootScope();
  if (timing.isEnabled())
    gTiming = &timingRoot;
  // statistics: stderr under --smt2 (stdout is the query), unless jsonl
  // (the query is a record then)
  auto statOut = [&]() -> raw_ostream & {
    return queryOut() && !emitter.jsonl() ? errs() : vout();
  };
  // the version first, so that every output (and bug report) carries it
  statOut() << "tool.version: " << sea::versionString() << "\n";
  for (const std::string &p : configsLoaded)
    statOut() << "vc.config: " << p << "\n";
#ifndef WITH_YICES2
  // Yices is optional at build time (SEA_ENABLE_YICES); release binaries
  // from v0.5.0 link it (docs/Release.md)
  if (backend == Backend::Yices || !yicesParams.empty() ||
      !yicesConfig.empty() || !yicesLogic.empty() || memLimitPlantYices)
    return fail("this sea-vc was built without Yices: --solver=yices and "
                "--yices-* are unavailable (configure with "
                "-DSEA_ENABLE_YICES=ON -DYICES2_ROOT=<install>)");
#endif
  if (smt2Dialect.getNumOccurrences() && !z3Family())
    return fail("--smt2-dialect needs --solver=z3 or arena (z3's printer; "
                "Bitwuzla prints its own query)");
  if (vcgenOnly && queryOut())
    return fail("--vcgen-only runs no solver; --smt2 / --terms print the "
                "solver's query: use one");
  if (smt2 && terms)
    return fail("--smt2 and --terms both print the query: use one");
  if (reachOpt.getNumOccurrences() && reachOpt != "off") {
    std::string error;
    if (reachOpt.empty())
      reachKinds.checks = reachKinds.covers = true;
    else if (!sea::parseReachKinds(reachOpt, reachKinds, error))
      return fail("--reach: " + error);
  }
  // --reach-failures: the kind failures (an alias)
  if (reachKinds.any() && reachFailures)
    reachKinds.failures = true;
  const bool reach = reachKinds.any();
  if (!reach && !reachOnly.empty())
    return fail("--reach-only needs --reach");
  if (!reach &&
      (reachRlimit || !reachWitness.empty() ||
       reachIncremental.getNumOccurrences() || !reachCorpus.empty() ||
       reachModelRuns.getNumOccurrences() || reachOrder.getNumOccurrences() ||
       reachFuzz || reachSeed.getNumOccurrences() || !reachPrograms.empty() ||
       reachQuery.getNumOccurrences() || reachKeepSites || reachFailures ||
       reachFoldFacts))
    return fail("--reach-rlimit, --reach-witness, --reach-incremental, "
                "--reach-model-runs, --reach-order, --reach-corpus, "
                "--reach-fuzz, --reach-seed, --reach-programs, "
                "--reach-query, --reach-keep-sites, --reach-failures and "
                "--reach-fold-facts need --reach");
  if (reachFoldFacts && !lower)
    return fail("--reach-fold-facts needs --lower");
  if (!reachQuery && reachCorpus.empty() && !reachFuzz)
    return fail("--reach-query=false decides by runs only: give "
                "--reach-corpus or --reach-fuzz");
  unsigned lowerDisableMask = 0;
  for (const std::string &p : lowerDisable) {
    unsigned bit = llvm::StringSwitch<unsigned>(p)
                       .Case("sccp", sea::LowerDisableSccp)
                       .Case("cse", sea::LowerDisableCse)
                       .Case("canonicalize", sea::LowerDisableCanonicalize)
                       .Case("assume-fold", sea::LowerDisableAssumeFold)
                       .Case("prune-edges", sea::LowerDisablePruneEdges)
                       .Case("normalize-bool", sea::LowerDisableNormalizeBool)
                       .Default(0);
    if (p == "sea-drop-fresh-memhavoc")
      return fail("--lower-disable: sea-drop-fresh-memhavoc is a semantics "
                  "decision, not an optimization: it decides that a "
                  "memhavoc of a fresh object is no modification (tracking), "
                  "so the lowering without it means something else");
    if (!bit)
      return fail("--lower-disable: '" + p +
                  "' is not one of sccp, cse, canonicalize, assume-fold, "
                  "prune-edges, normalize-bool");
    lowerDisableMask |= bit;
  }
  if (!lowerDisable.empty() && !lower)
    return fail("--lower-disable needs --lower");
  // --reach: everything visible by default (vacuity-safe); the fold of
  // facts can erase checks and blocks, and sea-prune-edges removes the
  // prefixes of executions that block later (exact for the safety query
  // only), so both run only on request
  if (reach && !reachFoldFacts)
    lowerDisableMask |=
        sea::LowerDisableAssumeFold | sea::LowerDisablePruneEdges;
  if (rangeFoldOpt != sea::RangeFoldMode::Off && !lower)
    return fail("--range-fold needs --lower");
  // the --check-inb job's own options (--split-asserts refuses them below,
  // vc.split-asserts-job)
  if (!checkInb && !splitAssertsOpt)
    for (const cl::Option *opt : std::initializer_list<const cl::Option *>{
             &checkInbDir, &checkInbKeep, &checkInbStatic, &checkInbMaxTime,
             &checkInbRangeFold})
      if (opt->getNumOccurrences())
        return fail("--" + opt->ArgStr + " needs --check-inb");
  if (expandMemMoveOpt && !lower)
    return fail("--expand-memmove needs --lower");
  if (boxAllExpandOpt.getNumOccurrences() && !lower)
    return fail("--box-all-expand needs --lower");
  if (mergeWitnessesOpt && !lower)
    return fail("--merge-witnesses needs --lower");
  if (boxAllExpandOpt > sea::kMaxBoxAllExpand)
    return fail("--box-all-expand=" + Twine(boxAllExpandOpt) +
                " is above the limit (" + Twine(sea::kMaxBoxAllExpand) + ")");
  if (expandMemMoveOpt > sea::kMaxExpandMemMoveBytes)
    return fail("--expand-memmove=" + Twine(expandMemMoveOpt) +
                " is above the limit (" + Twine(sea::kMaxExpandMemMoveBytes) +
                ")");
  if ((!placeIn.empty() || !placeOut.empty()) && !lower)
    return fail("--place-in and --place-out need --lower");
  if (symbolicSizeOpt != "assume" && symbolicSizeOpt != "assert" &&
      symbolicSizeOpt != "refuse")
    return fail("--symbolic-size must be assume, assert or refuse");
  if ((symbolicSizeOpt.getNumOccurrences() ||
       maxSymbolicSizeOpt.getNumOccurrences()) &&
      !lower)
    return fail("--symbolic-size and --max-symbolic-size need --lower");
  if (placeSlotsOpt != "none" && placeSlotsOpt != "aligned")
    return fail("--place-slots must be none or aligned");
  if (placeSlotsOpt.getNumOccurrences() && !lower)
    return fail("--place-slots needs --lower");
  if (placeRedzoneOpt.getNumOccurrences() && !lower)
    return fail("--place-redzone needs --lower");
  if (placeRedzoneOpt == 0)
    return fail("--place-redzone must be at least 1");
  if (ptrMetaAddrOpt.getNumOccurrences() && !lower)
    return fail("--ptr-meta-addr needs --lower");
  if (ptrMetaRootOpt.getNumOccurrences() && !lower)
    return fail("--ptr-meta-root needs --lower");
  if (placeSlotsOpt.getNumOccurrences() && !placeIn.empty())
    return fail("--place-slots and --place-in exclude each other (the file "
                "gives the bases)");
  if (!placeIn.empty() && !placeOut.empty())
    return fail("--place-in and --place-out exclude each other");
  if (printLowered == "-")
    return fail("--print-lowered needs a file (stdout is the report)");
  if (modelTrailOut == "-")
    return fail("--model-trail-out needs a file (stdout is the report)");
  if (reachSeed.getNumOccurrences() && !reachFuzz)
    return fail("--reach-seed is the seed of --reach-fuzz");
  if (!reachPrograms.empty() &&
      (!reachCorpus.empty() || reachFuzz || !reachWitness.empty() ||
       reachRlimit || reachIncremental.getNumOccurrences() ||
       reachQuery.getNumOccurrences()))
    return fail("--reach-programs writes the R_T programs and exits: not "
                "with --reach-corpus, --reach-fuzz, --reach-witness, "
                "--reach-rlimit, --reach-incremental or --reach-query");
  // the corpus, read before any work
  std::vector<sea::CorpusEntryText> reachCorpusEntries;
  for (const std::string &c : reachCorpus) {
    std::string error;
    if (failed(sea::readCorpus(c, reachCorpusEntries, error)))
      return fail("--reach-corpus: " + error);
  }
  if (reach && (queryOut() || vcgenOnly))
    return fail("--reach runs its own queries: not with --smt2, --terms or "
                "--vcgen-only");
  if (vcFoldTopEqs && reach)
    return fail("--vc-fold-top-eqs: not with --reach (its targets are "
                "block guards the trail may eliminate)");
  if (vcCanonicalSumsNeg.getNumOccurrences() && !vcCanonicalSums)
    return fail("--vc-canonical-sums-neg needs --vc-canonical-sums");
  if (vcCanonicalSumsEq.getNumOccurrences() && !vcCanonicalSums)
    return fail("--vc-canonical-sums-eq needs --vc-canonical-sums");
  if (vcCanonicalSumsInner.getNumOccurrences() && !vcCanonicalSums)
    return fail("--vc-canonical-sums-inner needs --vc-canonical-sums");
  if (reach && sinkAssumes)
    return fail("--reach: --sink-assumes moves every assume before the "
                "assertion, which changes what reaches a target");
  if (reach && (ptrCompanion == CompanionMode::Assume ||
                ptrCompanion == CompanionMode::Check))
    return fail("--reach: --ptr-companion=assume|check is not supported "
                "(use exact or off)");
  if (reach && reachRlimit && !z3Family())
    return fail("--reach-rlimit is a z3 limit (--solver=z3 or arena)");
  if (backend != Backend::Arena &&
      (arenaEffort.getNumOccurrences() || arenaDropDefs.getNumOccurrences() ||
       !arenaSolverLog.empty()))
    return fail("--arena-effort, --arena-drop-defs and --arena-log need "
                "--solver=arena");
  if (arenaEffort != "full" && arenaEffort != "fast")
    return fail("--arena-effort: full or fast, not '" + arenaEffort + "'");
  if (memLimitPlant && !memLimit)
    return fail("--mem-limit-plant needs --mem-limit");
  if (!memLimitPlantPhase.empty() && !memLimit)
    return fail("--mem-limit-plant-phase needs --mem-limit");
  // the report is entered again through the fault handler only when it
  // runs outside it (Yices's callback): inside it SIGSEGV is blocked
  // (--mem-limit-plant-fault), and with address space left the fault is a
  // crash
  if (memLimitPlantHitFault && (!memLimit || !memLimitPlantYices))
    return fail("--mem-limit-plant-hit-fault needs --mem-limit and "
                "--mem-limit-plant-yices");
  // --mem-trace / --max-nodes / --max-rss: the watch of every VC run's
  // factory (MemWatch.h)
  std::optional<sea::MemWatch> memWatch;
  if (logMem.on(sea::log::Flow) || maxNodes || maxRss ||
      !budgetTestHit.empty()) {
    if (memTraceInterval < 0)
      return fail("--mem-trace-interval: a number of seconds >= 0");
    sea::MemWatchOptions mo;
    mo.interval = memTraceInterval;
    mo.top = memTop;
    mo.maxNodes = maxNodes;
    mo.maxRssMB = maxRss;
    mo.testHitPhase = budgetTestHit;
    if (maxRss && !sea::readProcMem().hasCurrent) {
      sea::diag::error("vc.rss-budget-unsupported",
                       "--max-rss needs the process's resident size "
                       "(/proc/self/statm), which cannot be read here");
      return 1;
    }
    if (memWatchStep == 0)
      return fail("--mem-watch-step: a number > 0");
    mo.step = memWatchStep;
    memWatch.emplace(
        logMem, mo,
        [](sea::MemWatch::Budget b, uint64_t limit,
           const sea::MemWatch::Census &c) { budgetHit(b, limit, c); });
    gMemWatch = &*memWatch;
  }
  struct ClearWatch {
    ~ClearWatch() { gMemWatch = nullptr; }
  } clearWatch;
  if (memLimit) {
    memPhaseNote.set("mem-limit-phase: none");
    rlim_t bytes = rlim_t(memLimit) << 30;
    struct rlimit rl;
    if (getrlimit(RLIMIT_AS, &rl) == 0 &&
        (rl.rlim_max == RLIM_INFINITY || bytes <= rl.rlim_max)) {
      rl.rlim_cur = bytes;
#ifdef __APPLE__
      // macOS (checked on 27, arm64) refuses any finite RLIMIT_AS
      // (setrlimit: EINVAL), so no process limit applies there: only the
      // solvers' own limits bound memory.
      (void)setrlimit(RLIMIT_AS, &rl);
      sea::diag::warn("vc.mem-limit-unenforced",
                      "--mem-limit: macOS has no address-space limit "
                      "(RLIMIT_AS); only z3's memory_max_size and Bitwuzla's "
                      "memory-limit apply");
#else
      if (setrlimit(RLIMIT_AS, &rl) != 0)
        return fail("--mem-limit: setrlimit(RLIMIT_AS) failed");
#endif
    } else {
      return fail("--mem-limit: above the hard limit of RLIMIT_AS");
    }
    // z3's own accounting (MB), before any z3 context exists; an explicit
    // --z3-param=memory_max_size=<MB> wins
    if (llvm::none_of(z3Params, [](const std::string &kv) {
          return StringRef(kv).starts_with("memory_max_size=");
        }))
      Z3_global_param_set("memory_max_size",
                          std::to_string(uint64_t(memLimit) * 1024).c_str());
    std::set_new_handler(memLimitHit);
    llvm::install_bad_alloc_error_handler(memLimitHitLlvm);
    // in front of LLVM's crash handler (InitLLVM), which it calls for a
    // SIGSEGV that is not the memory limit
    struct sigaction sa;
    std::memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = memLimitFaultHandler;
    gMemLimitBytes = uint64_t(bytes);
    if (long ps = ::sysconf(_SC_PAGESIZE); ps > 0)
      gPageSize = uint64_t(ps);
#ifdef WITH_YICES2
    yices_set_out_of_mem_callback(memLimitYices);
#endif
    // no SA_NODEFER: a nested fault in the handler takes the default action
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    if (::sigaction(SIGSEGV, &sa, &gPrevSegv) != 0)
      return fail("--mem-limit: sigaction(SIGSEGV) failed");
  }

  MLIRContext context;
  // remarks (sea-widen-memory's report) are printed only when asked for; the
  // other diagnostics go to the default handler
  // under --format=jsonl, the errors it prints are diag records
  sea::diag::handleMlirDiagnostics(context);
  if (widenMemoryReport)
    context.getDiagEngine().registerHandler([](Diagnostic &d) {
      if (d.getSeverity() != DiagnosticSeverity::Remark)
        return failure();
      std::string loc;
      raw_string_ostream(loc) << d.getLocation();
      sea::diag::remark(loc, d.str());
      return success();
    });
  context.getOrLoadDialect<sea::SeaDialect>();
  context.getOrLoadDialect<sea::imp::SeaImpDialect>();
  // the input's text names of the split selectors that name a value or a
  // block: an error for one the lowered program does not have says what it
  // named in the input (resolveSplitTargets)
  sea::InputNameQuery splitInputNames;
  for (const auto *sels : {&splitBool, &splitLeaves})
    for (const std::string &sel : *sels)
      if (!StringRef(sel).starts_with("@"))
        splitInputNames.names.push_back(sel);
  // with --link the input may call macros of a side file: verified once
  // linked (sea::linkFiles)
  OwningOpRef<ModuleOp> module = sea::parseInputFile(
      inputFilename, &context, &splitInputNames, linkFiles.empty());
  if (!module)
    return 1;
  // --link: the side files' macros, before the inlining (PureFunctions.md,
  // section 4)
  if (!linkFiles.empty()) {
    FailureOr<unsigned> funcs =
        sea::linkFiles(*module, linkFiles, linkOverrideUf);
    if (failed(funcs))
      return 1;
    gOut->lines() << "link: files=" << linkFiles.size() << " funcs=" << *funcs
                  << "\n";
  }
  // procedures: every seaimp.call inlined, the procedures dropped, before
  // the axioms, the lemmas, the macros and any copy kept for replay
  // (--replay-original runs the inlined program); the same function as
  // sea-run's, so the copies' sites are numbered alike
  // (docs/design/Procedures.md, section 3)
  if (failed(sea::inlineProcs(*module)))
    return 1;
  // covers (sea.cover): reach targets of kind covers, otherwise ignored by
  // the query; erased here, before any job or pass sees them, unless the
  // run is a reach run (erased after the reach sites are tagged, so that the
  // sites do not depend on the kinds)
  auto eraseCovers = [&]() -> LogicalResult {
    unsigned erased = 0;
    PassManager pm(&context);
    pm.addPass(sea::createEraseCoversPass(&erased));
    if (failed(pm.run(*module)))
      return failure();
    if (erased)
      gOut->lines() << "covers: ignored=" << erased << "\n";
    return success();
  };
  if (!reachKinds.any() && failed(eraseCovers()))
    return 1;
  // lemmas: lowered first, in every program, before the macro inlining
  // (calls in lemma regions are inlined with the program's) and before any
  // other pass or copy sees the program (docs/design/Lemmas.md): each
  // application -> assert requires / assume ensures, each lemma's
  // obligation a branch of the program, so the one verdict includes them.
  // The jobs that drop the program's asserts (--check-inb, --check-align,
  // --check-ptr-index) lower each application to assume (requires =>
  // ensures) instead, with no obligation branch: their answers rest on the
  // obligations (assume.lemma-obligations), which the program's own run
  // checks
  // whether this run lowered lemmas (a witness replays on the program
  // after sea-lower-lemmas; a program lowered before needs no such step)
  bool loweredLemmas = false;
  {
    // a program lowered before (sea-opt --sea-lower-lemmas, an R_T of
    // --reach-programs) carries the lemmas' names (kLemmasAttr); read
    // before this run's lowering, which sets it too
    const bool loweredBefore =
        llvm::any_of(module->getOps<sea::ProgramOp>(), [](sea::ProgramOp p) {
          return bool(p->getAttr(sea::kLemmasAttr));
        });
    const bool dropsAsserts =
        checkInb || checkAlign || checkPtrIndex || checkShadowStart;
    // an axiom instance is made by sea-lower-lemmas (here, or before: its
    // program lists the axiom, kAxiomsAttr); a hand-written sea.axiom
    // would make an assume a global fact (UninterpretedFunctions.md, 9.2)
    if (Operation *f = sea::forgedAxiomInstance(*module)) {
      sea::diag::error(
          "lemma.axiom-forged",
          "a sea.assume with sea.axiom = " +
              f->getAttrOfType<StringAttr>(sea::kAxiomInstanceAttr).getValue() +
              " that no lowering of lemmas made (its program does not list "
              "the axiom in sea.axioms): instances come from sea.apply of a "
              "declared axiom (docs/design/Lemmas.md, \"Axioms\")",
          f->getLoc());
      return 1;
    }
    // an assert's sea.lemma mark is made by the lowering that built that
    // lemma's obligation branch in its program (kLemmaObligationsAttr); a
    // mark on another assert would count the obligation as checked here
    // (assume.lemma-obligations) while no assert of it is left
    if (Operation *f = sea::forgedLemmaMark(*module)) {
      // an engine or z3_params without sea.lemma: the solver or parameters
      // of an obligation that is not one (its part would run with them)
      if (!f->hasAttr(sea::kLemmaAttr)) {
        StringRef attr = f->hasAttr(sea::kLemmaEngineAttr)
                             ? sea::kLemmaEngineAttr
                             : sea::kLemmaZ3ParamsAttr;
        sea::diag::error(
            "lemma.obligation-forged",
            "a sea.assert with " + attr +
                " but no sea.lemma: only the lowering of lemmas sets it, on "
                "the asserts of an obligation branch; remove the attribute "
                "(docs/design/Lemmas.md, \"Lowering\")",
            f->getLoc());
        return 1;
      }
      sea::diag::error(
          "lemma.obligation-forged",
          "a sea.assert with sea.lemma = " +
              f->getAttrOfType<StringAttr>(sea::kLemmaAttr).getValue() +
              " that no lowering of lemmas made (its program does not list "
              "the lemma in sea.lemma_obligations): remove the attribute; if "
              "the input was lowered or split by an older sea-opt, lower or "
              "split it again with this one; or give sea-vc the module with "
              "the sea.lemma ops (docs/design/Lemmas.md, \"Lowering\")",
          f->getLoc());
      return 1;
    }
    // unary triggers (UninterpretedFunctions.md, 9.4): a sea.apply of each
    // axiom marked `trigger` after each application of its function in a
    // program, one round, before the lowering of lemmas, so that the
    // instances are lowered (and unrolled, replayed) like manual ones; the
    // macros first, for the applications in their bodies (exact; the
    // inlining below finds no call left in a program)
    const bool hasTriggers =
        llvm::any_of(module->getOps<sea::LemmaOp>(),
                     [](sea::LemmaOp l) { return bool(l.getTrigger()); });
    if (hasTriggers && ufInstantiate == UfInstantiate::None)
      sea::diag::warn("uf.trigger-unused",
                      "axioms marked `trigger` and --uf-instantiate=none: "
                      "only their sea.apply instances are used");
    if (hasTriggers && ufInstantiate == UfInstantiate::Unary) {
      // the calls of a trigger function with a linked body (a sea.uf
      // declaration --link-override-uf replaced) stay until after the
      // lowering of lemmas: they are applications for the triggers, whose
      // instances are then applications of a theorem; every other macro,
      // linked bodies included, is inlined here
      // (UninterpretedFunctions.md, section 9, "Override")
      llvm::StringSet<> keep;
      for (sea::LemmaOp l : module->getOps<sea::LemmaOp>())
        if (l.getTrigger())
          if (std::optional<sea::UfApplication> t = sea::triggerOf(l);
              t && sea::ufOverriddenCallee(t->op))
            keep.insert(t->fn);
      if (failed(sea::inlineCalls(*module, [&](sea::FuncOp f) {
            return f->hasAttr(sea::kUfOverriddenAttrName) &&
                   keep.contains(f.getSymName());
          })))
        return 1;
      sea::AxiomInstantiateOptions io;
      io.maxInstances = ufInstancesWarn;
      io.maxSize = ufInstanceSizeWarn;
      FailureOr<sea::AxiomInstanceCounts> n =
          sea::instantiateAxioms(*module, io);
      if (failed(n))
        return 1;
      for (const auto &[l, k] : n->perAxiom)
        vout() << "uf.instances: lemma=" << l << " n=" << k
               << " scope=module\n";
    }
    // a theorem over an uninterpreted function (a math op under
    // --fp-math=uf, isFpMathUf; a sea.uf call) would have its obligation in the
    // program's query with the function uninterpreted
    // (UninterpretedFunctions.md, 9.1, 9.8): refused until the call-site
    // tag exists; an axiom has no obligation (its applications are
    // instances, 9.2)
    for (sea::LemmaOp lemma : module->getOps<sea::LemmaOp>())
      if (Operation *e = lemma.isAxiom() ? nullptr
                                         : sea::firstUfApplication(
                                               lemma, fpMath == FpMath::Uf)) {
        sea::diag::error("lemma.uf", sea::lemmaUfMessage(lemma.getSymName(), e),
                         e->getLoc());
        return 1;
      }
    FailureOr<sea::LemmaCounts> lc =
        sea::lowerLemmas(*module, dropsAsserts && !recoverAsserts
                                      ? sea::LemmaLowering::AssumeImplication
                                      : sea::LemmaLowering::Obligations);
    if (failed(lc))
      return 1;
    loweredLemmas = lc->lemmas > 0;
    // refused: --recover-asserts with lemmas, which reads SeaHorn's one
    // error block (a program with obligation branches does not have it,
    // and with applications lowered to implications the obligations would
    // go unchecked by the property job itself); and the jobs that drop the
    // program's asserts on a program lowered before, whose applications
    // are `assert requires; assume ensures`: the job would drop the
    // requires and keep the ensures. --reach runs: its targets include the
    // obligation branches, and its unreachable answers rest on the
    // obligations, reported as assume.lemma-obligations (the program's own
    // run discharges it)
    std::string job;
    if (recoverAsserts && (loweredLemmas || loweredBefore))
      job = "--recover-asserts";
    else if (dropsAsserts && loweredBefore)
      job = checkInb        ? "--check-inb"
            : checkAlign    ? "--check-align"
            : checkPtrIndex ? "--check-ptr-index"
                            : "--check-shadow-start";
    if (!job.empty()) {
      sea::diag::error(
          "lemma.job",
          job + " with lemmas: " +
              (job == "--recover-asserts"
                   ? std::string("the recovery takes a SeaHorn export with "
                                 "one error block; the lemmas' obligations "
                                 "are asserts of branches of their own")
                   : std::string("a program whose lemmas were lowered "
                                 "before (sea.lemmas): its applications "
                                 "assert requires and assume ensures, and "
                                 "the job drops the asserts; give it the "
                                 "module with its lemmas")) +
              " (docs/design/Lemmas.md)");
      return 1;
    }
    if (lc->lemmas) {
      // each obligation is a branch ending in its own sea.halt: only the
      // lowering gives the BMC form
      if (!lower && lc->axioms == lc->lemmas) {
        sea::diag::error("lemma.lower",
                         "the input has axioms: add --lower, which turns each "
                         "axiom application (a sea.apply, or a trigger's "
                         "instance) into an assumption of the program "
                         "(docs/design/UninterpretedFunctions.md, section 9)");
        return 1;
      }
      if (!lower) {
        sea::diag::error("lemma.lower",
                         "the input has lemmas: they need --lower (each "
                         "lemma's obligation is a branch of the program "
                         "with its own asserts and sea.halt, merged by the "
                         "lowering; docs/design/Lemmas.md)");
        return 1;
      }
      sea::out::Record rec("lemmas");
      rec.num("count", lc->lemmas).num("applies", lc->applies);
      rec.text = "lemmas: count=" + std::to_string(lc->lemmas) +
                 " applies=" + std::to_string(lc->applies);
      // axioms (UninterpretedFunctions.md, section 9): no obligation, each
      // application an instance
      if (lc->axioms) {
        rec.num("axioms", lc->axioms).num("instances", lc->instances);
        rec.str("scope", "module");
        rec.text += " axioms=" + std::to_string(lc->axioms) +
                    " instances=" + std::to_string(lc->instances) +
                    " scope=module";
      }
      gOut->emit(rec);
      // z3_params: warned about once the program is chosen (below), on
      // its obligation asserts
    }
  }
  // macro calls: inlined first, in every program, before any other pass
  // or copy sees the program (docs/design/PureFunctions.md, section 3);
  // exact, so the copies kept for --replay-original are inlined too
  if (failed(sea::inlineCalls(*module)))
    return 1;
  // --unroll: loop-closed form, then the unrolling, on each program in
  // module order, first, at the seaimp level (Unroll.md, "Where it runs"):
  // seaimp variables are not SSA values, so sea-lower-seaimp (Mem2Reg)
  // builds their joins on the loop-free result
  // --replay-original with --unroll: the original is the program with its
  // loops (the interpreter runs it with the contexts sea-unroll gives the
  // copies), its asserts tagged first so that the copies keep the ids
  OwningOpRef<ModuleOp> loopedOriginal;
  // --unroll-check-cuts: the cut query, its cuts, the job's options
  OwningOpRef<ModuleOp> cutModule;
  SmallVector<sea::UnrollCut> cutList;
  std::vector<std::string> cutArgs, cutLateArgs;
  bool cutCheckDue = false; // the query was unsat: run the cut check
  // --unroll-loops-out: the selected programs' loops, before the unrolling
  // (and, after the cut check, its answer); cutProgram: the program the
  // cut check runs on
  json::Object loopsPrograms;
  std::string cutProgram;
  sea::ReachedCuts cutAnswer;
  auto writeLoops = [&]() {
    json::Value file = sea::loopsFile(loopsPrograms);
    return sea::writeFileAtomic(
        unrollLoopsOut,
        [&](raw_ostream &os) {
          os << llvm::formatv("{0:2}", file) << "\n";
          return success();
        },
        "unroll.loops-out", "--unroll-loops-out");
  };
  // --unroll-loops-out after the cut check: the reached cuts, per loop;
  // the status \p rc, 1 if the file cannot be written
  auto writeReachedCuts = [&](int rc) {
    if (!unrollLoopsOut.empty())
      if (json::Object *o = loopsPrograms.getObject(cutProgram)) {
        sea::addReachedCuts(*o, cutAnswer);
        if (failed(writeLoops()) && !rc)
          rc = 1;
      }
    return rc;
  };
  // the cut check: the cut query job's rounds (CutCheck.h); \p printResult:
  // it prints the run's `result:` (not under --check-inb, which prints its
  // own after check-inb.discharges); \p assumes: the names of the cut
  // query's assume.* lines in effect
  auto runCutCheck = [&](bool printResult,
                         std::vector<std::string> *assumes = nullptr) {
    sea::cutcheck::Job job;
    job.self = llvm::sys::fs::getMainExecutable(
        argv[0], reinterpret_cast<void *>(&printSolverVersions));
    job.args = cutArgs;
    job.lateArgs = cutLateArgs;
    job.lateFrom = cutQueryFromRound;
    job.query = *cutModule;
    job.cuts = cutList;
    job.emitResult = [printResult](StringRef v, int status) {
      if (printResult)
        printResultNow(v, status);
    };
    job.answer = &cutAnswer;
    job.assumes = assumes;
    return writeReachedCuts(sea::cutcheck::run(job, *gOut));
  };
  // per-loop bounds: --unroll-bounds (by program), then --unroll-at
  std::map<std::string, sea::UnrollHeadBounds> fileBounds;
  sea::UnrollHeadBounds cliBounds;
  if (unrollBound.getNumOccurrences()) {
    if (!unrollBoundsFile.empty()) {
      if (failed(sea::readUnrollBounds(unrollBoundsFile, fileBounds)))
        return 1;
      for (const auto &[name, b] : fileBounds) {
        bool found = false;
        std::string known;
        for (auto p : module->getOps<sea::ProgramOp>()) {
          found |= p.getSymName() == name;
          known += (known.empty() ? "" : ", ") + p.getSymName().str();
        }
        if (!found) {
          sea::diag::error("unroll.bounds-file",
                           "--unroll-bounds '" + unrollBoundsFile +
                               "': no program '" + name +
                               "' in the input; its programs are: " + known);
          return 1;
        }
      }
    }
    for (const std::string &t : unrollAt)
      if (failed(sea::parseUnrollAt(t, "--unroll-at", cliBounds)))
        return 1;
  }
  // --recover-asserts: SeaHorn's error block -> one assert per edge into
  // it, on the program as exported, before every other pass
  // (docs/design/RecoverAsserts.md, "Where it runs")
  if (recoverAssertsMarkers && !recoverAsserts) {
    sea::diag::error("vc.recover-asserts-config",
                     "--recover-asserts-markers needs --recover-asserts");
    return 1;
  }
  if (recoverAsserts) {
    if (!lower)
      return fail("--recover-asserts needs --lower (the recovered program "
                  "has one assert per site, not the BMC form)");
    if (checkInb || checkAlign || checkPtrIndex || checkShadowStart) {
      sea::diag::error("vc.recover-asserts-job",
                       "--recover-asserts is not with --check-inb, "
                       "--check-align, --check-ptr-index or "
                       "--check-shadow-start: the job drops the program's "
                       "asserts");
      return 1;
    }
    // several programs recovered: each line names its program
    unsigned recovered = 0;
    for (auto p : module->getOps<sea::ProgramOp>())
      recovered += programName.empty() || p.getSymName() == programName;
    for (auto p : module->getOps<sea::ProgramOp>()) {
      if (!programName.empty() && p.getSymName() != programName)
        continue;
      PassManager pm(&context, sea::ProgramOp::getOperationName());
      pm.addPass(sea::createRecoverAssertsPass(recoverAssertsMarkers));
      if (failed(configurePM(pm)))
        return 1;
      if (failed(pm.run(p)))
        return 1;
      auto d = p->getAttrOfType<DictionaryAttr>("sea.recover_asserts");
      if (!d)
        continue;
      auto get = [&](StringRef k) -> int64_t {
        auto a = d.getAs<IntegerAttr>(k);
        return a ? a.getInt() : 0;
      };
      gOut->lines() << "vc.recover-asserts: edge=" << get("edge")
                    << " assume=" << get("assume")
                    << " residual=" << get("residual")
                    << " conjuncts=" << get("conjuncts")
                    << " trivial=" << get("trivial")
                    << " markers=" << get("markers")
                    << " matched=" << get("matched");
      if (recovered > 1)
        gOut->lines() << " program=" << p.getSymName();
      gOut->lines() << "\n";
    }
  }
  // --summarize-loops: summarized loops first, before the loops file and
  // the unrolling see them (docs/design/PureLoops.md); refused ones stay
  if (summarizeLoopsOpt) {
    if (!lower) {
      sea::diag::error("vc.summarize-loops-config",
                       "--summarize-loops needs --lower (the summarized "
                       "program is lowered like any other)");
      return 1;
    }
    // jobs whose sat or part answers mean something else, or that rerun
    // the original: not yet with summaries
    std::string with;
    if (replayOriginalOpt)
      with = "--replay-original";
    else if (checkInb)
      with = "--check-inb";
    else if (splitAssertsOpt)
      with = "--split-asserts";
    else if (reach)
      with = "--reach";
    if (!with.empty()) {
      sea::diag::error("vc.summarize-loops-job",
                       "--summarize-loops is not with " + with +
                           " (a counterexample of the summarized program "
                           "reads fresh values the original does not have)");
      return 1;
    }
    // an unsat under --seam rests on A-INB, discharged by --check-inb,
    // which has no job for a summarized program yet
    // (docs/design/PureLoops.md, "Summaries: first slice")
    if (seam) {
      sea::diag::error("summarize.seam",
                       "--summarize-loops with --seam: an unsat would rest "
                       "on A-INB, and --check-inb, its discharge, does not "
                       "run on a summarized program yet");
      return 1;
    }
    uint64_t summarized = 0, refused = 0;
    for (auto p : module->getOps<sea::ProgramOp>()) {
      if (!programName.empty() && p.getSymName() != programName)
        continue;
      FailureOr<sea::SummarizeCounts> n = sea::summarizeLoops(p);
      if (failed(n))
        return 1;
      summarized += n->summarized;
      refused += n->refused;
    }
    printStats([&](sea::stats::Report &r) {
      r.line("summarize").kv("loops", summarized).kv("refused", refused);
    });
  }
  if (!unrollLoopsOut.empty()) {
    for (auto p : module->getOps<sea::ProgramOp>())
      if ((programName.empty() || p.getSymName() == programName) &&
          !p.getBody().empty()) {
        sea::UnrollHeadBounds at = fileBounds[p.getSymName().str()];
        for (const auto &[h, k] : cliBounds)
          at[h] = k;
        std::optional<unsigned> k;
        if (unrollBound.getNumOccurrences())
          k = unrollBound;
        // a sea.loop counts as its CFG form (loopsOf inlines a copy)
        mlir::FailureOr<llvm::json::Object> loops = sea::loopsOf(p, k, at);
        if (failed(loops))
          return 1;
        loopsPrograms[p.getSymName()] = std::move(*loops);
      }
    if (failed(writeLoops()))
      return 1;
  }
  // the lowering runs over every program of the module: the programs
  // --program does not select get their sea.loop ops inlined (their CFG
  // loops stay, as those of a CFG program do; they are not verified), so
  // no pass of the lowering meets a sea.loop
  if (lower && !programName.empty())
    for (auto p : module->getOps<sea::ProgramOp>())
      if (p.getSymName() != programName && sea::findLoopOp(p) &&
          failed(sea::inlineLoops(p)))
        return 1;
  if (unrollBound.getNumOccurrences()) {
    if (!lower)
      return fail("--unroll needs --lower (the unrolled program is not in "
                  "BMC form)");
    if (replayOriginalOpt) {
      for (auto p : module->getOps<sea::ProgramOp>())
        sea::tagAsserts(p);
      loopedOriginal = module->clone();
    }
    // --unroll-check-cuts with a job (Unroll.md, "Composition with a
    // job"): the cut check asks whether an execution the job considers
    // reaches a cut. --check-inb: the cut query of its instrumented
    // program; --reach (=checks): the cuts are targets of the run. Every
    // other job is refused, with its reason.
    if (unrollCheckCuts) {
      std::string with, why;
      if (checkAlign || checkPtrIndex || checkShadowStart) {
        with = checkAlign      ? "--check-align"
               : checkPtrIndex ? "--check-ptr-index"
                               : "--check-shadow-start";
        why = "not composed: the job instruments the program inside the "
              "lowering, and no cut query is made there (no use yet)";
      }
      if (checkPtrIndexAssumeAsserts) {
        with = "--check-ptr-index-assume-asserts";
        why = "a diagnostic, never a discharge: no answer for the cut "
              "check to extend past the bound";
      }
      if (rangeFoldOpt == sea::RangeFoldMode::Check) {
        with = "--range-fold=check";
        why = "its answer is about the folds of the unrolled program's own "
              "lowering, not about executions past the bound: nothing rests "
              "on the bound";
      }
      if (ptrCompanion == CompanionMode::Check) {
        with = "--ptr-companion=check";
        why = "its property is in the encoding (the split pointer loads), "
              "not in a program a cut query can be made of";
      }
      if (reach && !reachKinds.checks) {
        with = "--reach=" + reachKinds.text();
        why = "a cut is a check target (its sea.unreachable), and the "
              "lowering merges a cut into a block with other ops; --reach "
              "with kind checks has every cut as a target";
      }
      if (reach && !reachOnly.empty()) {
        with = "--reach-only";
        why = "every cut must be a target of the run";
      }
      if (reach && reachFoldFacts) {
        with = "--reach-fold-facts";
        why = "sea-prune-edges turns the edge into a cut into an assume (a "
              "cut reaches no assert), so a reachable cut would leave the "
              "targets";
      }
      if (reach && !reachPrograms.empty()) {
        with = "--reach-programs";
        why = "it writes programs and answers no target";
      }
      if (vcgenOnly || smt2 || !splitBool.empty() || !splitLeaves.empty() ||
          splitAuto || splitCandidatesOpt) {
        with = vcgenOnly ? "--vcgen-only" : smt2 ? "--smt2" : "--split*";
        why = "no answer to check the cuts after";
      }
      if (!with.empty()) {
        sea::diag::error("unroll.cut-check-job",
                         "--unroll-check-cuts with " + with + ": " + why +
                             " (docs/design/Unroll.md, \"Composition with a "
                             "job\")");
        return 1;
      }
    }
    // --program: only the selected program (the others are not verified);
    // each program its own bounds: the file's, then the command line's
    for (auto p : module->getOps<sea::ProgramOp>()) {
      if (!programName.empty() && p.getSymName() != programName)
        continue;
      sea::UnrollHeadBounds at = fileBounds[p.getSymName().str()];
      for (const auto &[h, k] : cliBounds)
        at[h] = k;
      PassManager pm(&context, sea::ProgramOp::getOperationName());
      // sea.loop -> CFG loops first (docs/design/PureLoops.md, section 3)
      pm.addPass(sea::createInlineLoopsPass());
      pm.addPass(sea::createLcssaPass());
      pm.addPass(sea::createUnrollPass(unrollBound, at));
      if (failed(configurePM(pm)))
        return 1;
      if (failed(pm.run(p)))
        return 1;
    }
    // --unroll-check-cuts: the cut query of the selected program, made
    // now, from the program as sea-unroll left it (its cut blocks' names
    // do not survive the lowering; Unroll.md, "The cut")
    // --reach: only the list of cuts (they are targets of the run; no cut
    // query, no job; Unroll.md, "Composition with a job")
    if (unrollCheckCuts && reach) {
      if (!cutQueryArgs.empty() || cutQueryFromRound.getNumOccurrences())
        return fail("--x-cut-query-arg / --x-cut-query-from-round: under "
                    "--reach there is no cut query job");
      for (auto p : module->getOps<sea::ProgramOp>())
        if (programName.empty() || p.getSymName() == programName) {
          cutProgram = p.getSymName().str();
          FailureOr<SmallVector<sea::UnrollCut>> cs = sea::unrollCuts(p);
          if (failed(cs))
            return 1;
          cutList = std::move(*cs);
          break;
        }
    } else if (unrollCheckCuts) {
      cutModule = ModuleOp::create(module->getLoc());
      sea::copyFpEnv(*module, *cutModule);
      sea::copyUfDecls(*module, *cutModule);
      for (auto p : module->getOps<sea::ProgramOp>())
        if (programName.empty() || p.getSymName() == programName) {
          cutModule->push_back(p->clone());
          // the cut query's sat is a reached cut (of the summarized
          // program, an over-approximation: still a cut to report), not
          // an unconfirmed counterexample
          cutModule->getBody()->back().setAttr(sea::kSummaryCutQueryAttr,
                                               UnitAttr::get(&context));
          cutProgram = p.getSymName().str();
          break;
        }
      for (auto p : cutModule->getOps<sea::ProgramOp>()) {
        FailureOr<SmallVector<sea::UnrollCut>> cs = sea::makeCutQuery(p);
        if (failed(cs))
          return 1;
        cutList = std::move(*cs);
      }
      SmallVector<const char *> expanded(args.begin(), args.end());
      cl::ExpansionContext ectx(configAlloc, cl::TokenizeGNUCommandLine);
      if (Error e = ectx.expandResponseFiles(expanded)) {
        sea::diag::error("vc.config-read", toString(std::move(e)));
        return 1;
      }
      sea::cutcheck::jobArguments(ArrayRef<const char *>(expanded).drop_front(),
                                  cutArgs);
      cutLateArgs.assign(cutQueryArgs.begin(), cutQueryArgs.end());
      if (!cutQueryArgs.empty())
        sea::diag::warn("vc.test-hook", "--x-cut-query-arg: options passed to "
                                        "the cut query only (test hook)");
      // the cut query's job is a safety job: no job of its own (the test
      // hook must not bring one in: it would drop the cut asserts)
      for (StringRef t :
           llvm::concat<const std::string>(cutArgs, cutLateArgs)) {
        auto [name, value] = t.ltrim('-').split('=');
        if (name == "check-inb" || name == "check-align" ||
            name == "check-ptr-index" || name == "check-shadow-start" ||
            name == "check-ptr-index-assume-asserts" || name == "reach" ||
            ((name == "range-fold" || name == "ptr-companion") &&
             value == "check"))
          if (!(t.contains('=') &&
                (value == "false" || value == "0" || value == "off")))
            return fail("--unroll-check-cuts: the cut query's job is a "
                        "safety job; '" +
                        t + "' would replace its cut asserts");
      }
    }
  } else if (unrollCheckCuts) {
    return fail("--unroll-check-cuts needs --unroll");
  } else if (!unrollAt.empty() || !unrollBoundsFile.empty()) {
    return fail("--unroll-at and --unroll-bounds need --unroll (the bound of "
                "the loops they do not name; there is no default)");
  } else if (Operation *loop = [&]() -> Operation * {
               for (auto p : module->getOps<sea::ProgramOp>())
                 if (programName.empty() || p.getSymName() == programName)
                   if (Operation *l = sea::findLoopOp(p))
                     return l;
               return nullptr;
             }()) {
    // without --unroll a sea.loop is refused, as a CFG loop is (the VC
    // reads loop-free programs); early, before a lowering pass meets it
    sea::diag::error("vc.loop-unlowered",
                     "sea.loop needs --lower --unroll=k (sea-inline-loops "
                     "makes it a CFG loop, then sea-unroll unrolls it; "
                     "docs/design/PureLoops.md)",
                     loop->getLoc());
    return 1;
  }
  // seaimp has no runtime semantics: --lower lowers it first, before
  // anything reads the program (the copies kept for replay must be sea);
  // the lowering pipeline's own sea-lower-seaimp then finds nothing
  if (Operation *imp = sea::imp::findSeaImpOp(*module)) {
    if (!lower) {
      sea::diag::error("vc.seaimp",
                       "seaimp ops have meaning only through their lowering: "
                       "run with --lower, or sea-opt --sea-lower-seaimp first",
                       imp->getLoc());
      return 1;
    }
    // one program at a time, in module order: a nested pipeline would
    // lower the programs in parallel and interleave their lower.pass
    // events. Only this seaimp pre-pass is serialized, in module order; the
    // main lowering still runs per program, in parallel, so its lower.pass
    // log order across programs is not deterministic.
    PassManager pm(&context, sea::ProgramOp::getOperationName());
    pm.addPass(sea::createLowerSeaImpPass());
    if (failed(configurePM(pm)))
      return 1;
    for (auto p : module->getOps<sea::ProgramOp>())
      if (failed(pm.run(p)))
        return 1;
  }

  // `program` is held across every pipeline below. Each rewrites the
  // program in place (include/sea/Transforms/Passes.h, "IR handles across
  // passes"); the one step that consumes it, --check-inb's split, runs in
  // checkinb::runJob, after which main returns.
  sea::ProgramOp program;
  for (auto p : module->getOps<sea::ProgramOp>()) {
    if (!programName.empty() && p.getSymName() != programName)
      continue;
    if (program)
      return fail("several programs; pick one with --program");
    program = p;
  }
  // the lemmas whose obligations this run does not check
  // (assume.lemma-obligations): every lemma the program names under
  // --reach, whose queries check no assert; otherwise each one whose
  // obligation's asserts are gone (an R_T of --reach-programs keeps no
  // assert; a part of sea-split-lemmas keeps its own lemma's only), read
  // before any pass: one with no assert tagged with its name
  uint64_t lemmaObligationsAssumed = 0;
  if (program)
    if (auto ls = program->getAttrOfType<ArrayAttr>(sea::kLemmasAttr);
        ls && !ls.empty()) {
      llvm::StringSet<> checked;
      program.walk([&](sea::AssertOp a) {
        if (auto l = a->getAttrOfType<StringAttr>(sea::kLemmaAttr))
          checked.insert(l.getValue());
      });
      const auto missing = llvm::count_if(ls, [&](Attribute a) {
        auto n = dyn_cast<StringAttr>(a);
        return !n || !checked.contains(n.getValue());
      });
      lemmaObligationsAssumed = reach ? ls.size() : missing;
    }
  // the axiom instances of the program (assume.uf-axiom): sea.assume with
  // kAxiomInstanceAttr, per axiom in first-seen order, read before the
  // lowering (after --unroll: each copy counts; as the obligations above,
  // one a pass folds away is counted too)
  // (docs/design/UninterpretedFunctions.md, 9.6)
  std::vector<std::pair<std::string, uint64_t>> axiomInstances;
  uint64_t axiomInstanceCount = 0;
  if (program)
    program.walk([&](sea::AssumeOp a) {
      StringAttr l = sea::axiomInstanceOf(a);
      if (!l)
        return;
      ++axiomInstanceCount;
      auto it = llvm::find_if(axiomInstances,
                              [&](auto &e) { return e.first == l.getValue(); });
      if (it == axiomInstances.end())
        axiomInstances.emplace_back(l.getValue().str(), 1);
      else
        ++it->second;
    });
  // a pair program of sea-summarize-loops (pair=): the asserts of the
  // iteration program it assumes (assume.pair-iteration), read before any
  // pass: its unsat holds only when they hold (LoopWriteRules.md, 6)
  std::string pairIterationProgram;
  uint64_t pairIterationAsserts = 0;
  if (program)
    if (auto d =
            program->getAttrOfType<DictionaryAttr>(sea::kPairIterationAttr)) {
      auto p = d.getAs<StringAttr>("program");
      auto n = d.getAs<IntegerAttr>("asserts");
      if (!p || !n || n.getInt() < 0) {
        sea::diag::error("vc.pair-iteration-attr",
                         "the program's " + sea::kPairIterationAttr +
                             " is not {program = <name>, asserts = <n>}",
                         program.getLoc());
        return 1;
      }
      if (n.getInt() > 0) {
        pairIterationProgram = p.getValue().str();
        pairIterationAsserts = n.getInt();
      }
    }
  // engines and z3 parameters of lemmas (docs/design/LemmaJobs.md, section
  // 5), read on the obligation asserts (sea.lemma) of the program before
  // any pass: the same for a module, a file lowered by sea-lower-lemmas and a
  // part
  if (program && failed(lemmaEngines(program, reach)))
    return 1;
  if ((!seamPremises || seamOutOfObject.getNumOccurrences() || !seamRowExpand ||
       !seamRowGroup || !seamShadowIndex || !seamCancelNeg ||
       !seamShadowKeyIn || !seamShadowKeyAligned || !seamShadowKeyCopy ||
       seamCheckInbPremise || !seamLayout || !seamArm || !seamPruneSize0 ||
       seamWide || seamWideIteOpen || !seamLeafSplit || seamLeafSplitPartial ||
       seamPullIndex || seamOffsetLeaves.getNumOccurrences() ||
       seamResolveIteNodes || seamPullConcat ||
       seamCongruence.getNumOccurrences() ||
       ptrCompanion != CompanionMode::Off || !seamStoreMap || !seamSimplify) &&
      !seam)
    return fail("--seam-premises, --seam-out-of-object, --seam-row-expand, "
                "--seam-row-group, --seam-shadow-index, --seam-cancel-neg, "
                "--seam-shadow-key-in, --seam-shadow-key-aligned, "
                "--seam-shadow-key-copy, "
                "--seam-check-inb-premise, --seam-layout, --seam-prune-size0, "
                "--seam-wide, --seam-wide-ite-open, --seam-leaf-split, "
                "--seam-leaf-split-partial, --seam-offset-leaves, "
                "--seam-arm, --seam-pull-index, --seam-resolve-ite-nodes, "
                "--seam-pull-concat, --seam-congruence, --ptr-companion, "
                "--seam-store-map and "
                "--seam-simplify need "
                "--seam");
  if (seamWords != WordsMode::Off && !seam)
    return fail("--seam-words needs --seam");
  if (wordsCheck && seamWords == WordsMode::Off)
    return fail("--words-check needs --seam-words");
  if (narrowCheck && !narrowOffsets)
    return fail("--narrow-check needs --narrow-offsets");
  if (ackOwn && !seam)
    return fail("--ack-own needs --seam (it rests on A-INB and A-OWN of the "
                "accesses SeaM records)");
  if (ackArm && !seam)
    return fail("--ack-arm needs --seam (its maps are those of the accesses "
                "SeaM records)");
  if (ackCellsPlan && !seam)
    return fail("--ack-cells-plan needs --seam (its objects are those of "
                "the accesses SeaM records)");
  std::optional<expr::AckRelaxSelector> relaxSel;
  if (ackRelax.getNumOccurrences()) {
    std::string err;
    relaxSel = expr::AckRelaxSelector::parse(ackRelax, err);
    if (!relaxSel)
      return fail(err);
    if (queryOut() || vcgenOnly || reach)
      return fail(
          "--ack-relax solves the query in rounds: not with --smt2, "
          "--terms, --vcgen-only or --reach (--ack-relax-smt2 writes the last "
          "round's query)");
    // a context in one-shot mode takes no assertion after a check
    if (ackRelaxMode == AckRelaxMode::Incremental &&
        backend == Backend::Yices &&
        llvm::any_of(yicesConfig, [](const std::string &kv) {
          return kv == "mode=one-shot";
        }))
      return fail("--ack-relax-mode=incremental asserts after a check: not "
                  "with --yices-config mode=one-shot");
  } else if (ackRelaxRounds.getNumOccurrences() || !ackRelaxSmt2.empty() ||
             ackRelaxMode.getNumOccurrences()) {
    return fail("--ack-relax-rounds, --ack-relax-mode and --ack-relax-smt2 "
                "need --ack-relax");
  }
  if (!z3Logic.empty()) {
    if (backend != Backend::Z3)
      return fail("--z3-logic needs --solver=z3");
    // the names the logic guard has a table for (LogicGuard.h): any other
    // is refused, since the guard could not check the query against it
    std::string why;
    if (!sea::solver::parseLogic(z3Logic, why))
      return fail("--z3-logic: unknown logic '" + z3Logic + "': " + why);
  }
  if (narrowOffsets && !seam)
    return fail("--narrow-offsets needs --seam (it rests on A-INB of the "
                "accesses SeaM records)");
  if (narrowOffsets && seamWords != WordsMode::Off)
    return fail("--narrow-offsets does not support --seam-words (the words "
                "boundary records no read addresses)");
  if (vcJoinCases && joinEncoding != sea::JoinEncoding::Ite)
    return fail("--vc-join-cases builds the ite joins: needs --vc-join=ite");
  if ((vcCasesReorder || vcCasesDropDefault) && !vcJoinCases)
    return fail("--vc-cases-reorder and --vc-cases-drop-default rearrange "
                "cases joins: need --vc-join-cases");
  if (seamStats && !seam && !simplifyOpt)
    return fail("--seam-stats needs --seam or --simplify");
  // the rewriter normalizes under --simplify, and under --seam unless
  // --seam-simplify=0
  // (--simplify with --seam would be ignored: refuse it instead)
  if (seam && simplifyOpt.getNumOccurrences() > 0)
    return fail("--simplify is the normalization without SeaM; --seam has it "
                "on by default (--seam-simplify=0 turns it off)");
  const bool simplify = seam ? seamSimplify : simplifyOpt;
  if (simplifyArrays && (seam || !simplifyOpt))
    return fail("--simplify-arrays needs --simplify without --seam");
  if (simplifyAckermann && !simplifyArrays)
    return fail("--simplify-ackermann needs --simplify-arrays");
  if (simplifyAckermann && !rewriteLog.empty() && !rewriteLogArrays)
    return fail("--simplify-ackermann with --rewrite-log needs "
                "--rewrite-log-arrays (the step is of the arrays layer)");
  if (simplifyFixpointCheck && !simplify)
    return fail("--simplify-fixpoint-check needs --simplify (or --seam with "
                "its simplification)");
  const bool lambdaMem = memEncoding == MemEncoding::Lambda;
  // the sea.box.set ops the lowering keeps (docs/design/BoxSet.md)
  const sea::BoxSetKeep boxSetKeep =
      lambdaMem ? sea::BoxSetKeep::All
      : seam    ? (seamBoxSet == SeamBoxSet::All ? sea::BoxSetKeep::SeamAll
                                                 : sea::BoxSetKeep::SeamSymbolic)
                : sea::BoxSetKeep::None;
  if (lambdaMem && (seam || simplifyOpt))
    return fail("--mem=lambda is an alternative to --seam / --simplify "
                "(docs/design/Lambda.md): not with them");
  if (lambdaMem && joinEncoding != sea::JoinEncoding::Ite)
    return fail("vc.lambda-join: --mem=lambda needs --vc-join=ite (an "
                "equality of memories is not specified for lambdas)");
  if (lambdaMem && backend != Backend::Z3)
    return fail("vc.lambda-unsupported: --mem=lambda needs --solver=z3 "
                "(the Yices and Bitwuzla marshalers refuse lambdas; the "
                "arena takes bit-vectors only)");
  // case splitting (sea/VC/Split.h)
  const bool splitOn = !splitBool.empty() || !splitLeaves.empty() || splitAuto;
  gSplitRun = splitOn;
  if (splitCandidatesOpt) {
    if (splitOn)
      return fail("--split-candidates lists split targets without solving: "
                  "not with --split, --split-leaves or --split-auto");
    if (queryOut() || reach || lambdaMem)
      return fail("--split-candidates: not with --smt2, --terms, --reach or "
                  "--mem=lambda");
    if (!seam)
      return fail("--split-candidates ranks SeaM's open alias questions: "
                  "needs --seam");
    if (splitMaxParts.getNumOccurrences() || splitCheck.getNumOccurrences() ||
        splitCheckRlimit.getNumOccurrences() ||
        splitStopOnSat.getNumOccurrences() || !splitSmt2.empty())
      return fail("--split-candidates splits nothing: --split-max-parts, "
                  "--split-check, --split-check-rlimit, --split-stop-on-sat "
                  "and --split-smt2 need --split, --split-leaves or "
                  "--split-auto");
    // they run after a solve, which --split-candidates never reaches
    if (seamCheck.getNumOccurrences() || eqAudit.getNumOccurrences())
      return fail("--split-candidates solves nothing: not with --seam-check "
                  "or --eq-audit");
  } else if (splitCandidatesMax.getNumOccurrences()) {
    return fail("--split-candidates-max needs --split-candidates");
  }
  if (!splitOn && !splitCandidatesOpt &&
      (splitMaxParts.getNumOccurrences() || splitMaxPaths.getNumOccurrences() ||
       splitCheck.getNumOccurrences() || splitCheckRlimit.getNumOccurrences() ||
       splitStopOnSat.getNumOccurrences() || !splitSmt2.empty()))
    return fail("--split-max-parts, --split-max-paths, --split-check, "
                "--split-check-rlimit, --split-stop-on-sat and --split-smt2 "
                "need --split, --split-leaves or --split-auto "
                "(--split-max-paths: or --split-candidates)");
  if (iteStats && splitOn)
    return fail("--ite-stats reports one encoding: not with --split, "
                "--split-leaves or --split-auto (each part is an encoding)");
  if (!iteStats && iteStatsMax.getNumOccurrences())
    return fail("--ite-stats-max needs --ite-stats");
  if (vcFoldTopEqs && relaxSel)
    return fail("--vc-fold-top-eqs: not with --ack-relax (its rounds "
                "rebuild the lowered query)");
  if (vcFoldTopEqs && !simplify)
    return fail("--vc-fold-top-eqs needs --simplify (on under --seam): "
                "the substituted query is simplified again");
  // --vc-fold-top-eqs: on by default where it applies; an explicit =true
  // where it does not is an error above, =false turns it off. A written
  // query (--smt2, --split-smt2) is folded too: it is equisatisfiable
  // with the VC, not equivalent, and the model trail extends its models;
  // the query comparisons pass =false
  // (docs/design/FoldTopEqs.md, "Default")
  const char *foldTopEqsStatus = "on";
  if (vcFoldTopEqs.getNumOccurrences())
    foldTopEqsStatus = vcFoldTopEqs ? "on" : "off-flag";
  else if (reach)
    foldTopEqsStatus = "off-reach";
  else if (relaxSel)
    foldTopEqsStatus = "off-ack-relax";
  else if (!simplify)
    foldTopEqsStatus = "off-no-simplify";
  const bool foldTopEqs = StringRef(foldTopEqsStatus) == "on";
  if (!modelTrailOut.empty() && !foldTopEqs)
    return fail(std::string("--model-trail-out needs the fold of "
                            "--vc-fold-top-eqs (vc.fold-top-eqs-status: ") +
                foldTopEqsStatus + ")");
  if (vcFoldConcatIte.getNumOccurrences() && !foldTopEqs)
    return fail(std::string("--vc-fold-concat-ite needs the fold of "
                            "--vc-fold-top-eqs (vc.fold-top-eqs-status: ") +
                foldTopEqsStatus + ")");
  if ((splitOn || splitCandidatesOpt) && relaxSel)
    return fail("--ack-relax: not with --split, --split-leaves, --split-auto "
                "or --split-candidates");
  if (splitOn && (queryOut() || reach || lambdaMem))
    return fail("--split, --split-leaves and --split-auto: not with --smt2 "
                "(use --split-smt2), --reach or --mem=lambda (nor --terms)");
  if (!splitPlant.empty() && splitPlant != "drop-case" &&
      splitPlant != "wrong-value")
    return fail("--x-split-plant: drop-case or wrong-value");
  if (splitAuto && !seam)
    return fail("--split-auto ranks SeaM's open alias questions: needs --seam");
  if (splitOn && !splitMaxParts)
    return fail("--split-max-parts must be at least 1");
  // the per-part counters (alias.open.*, row.*) are part of a split's report
  if ((splitOn || splitCandidatesOpt) && seam)
    seamStats = true;
  const bool checkOn = seamCheck.getNumOccurrences() > 0;
  const bool auditOn = eqAudit.getNumOccurrences() > 0;
  unsigned auditSample = 200;
  if (auditOn && !eqAudit.empty() &&
      StringRef(eqAudit).getAsInteger(10, auditSample))
    return fail("--eq-audit=N needs a number");
  if (auditOn && !seam)
    return fail("--eq-audit needs --seam");
  const bool trailOn =
      !seamTrail.empty() || !seamTrace.empty() || checkOn || auditOn;
  if (trailOn && !seam && !simplifyOpt)
    return fail("--seam-trail, --seam-trace and --seam-check need --seam or "
                "--simplify");
  if (!rewriteLog.empty()) {
    if (seam || !simplifyOpt)
      return fail("--rewrite-log needs --simplify without --seam (SeaM's "
                  "rewriting keeps its own trail, --seam-trail)");
    if (reach || splitOn || splitCandidatesOpt || checkInb || unrollCheckCuts ||
        lambdaMem)
      return fail("--rewrite-log writes one log per process: not with "
                  "--reach, --split*, --check-inb, --unroll-check-cuts or "
                  "--mem=lambda");
  }
  if (seamTrailText && seamTrail.empty())
    return fail("--seam-trail-text needs --seam-trail");
  if (seamCheckCost && !checkOn)
    return fail("--seam-check-cost needs --seam-check");
  unsigned checkSample = 0; // 0: every firing
  if (checkOn && !seamCheck.empty() &&
      StringRef(seamCheck).getAsInteger(10, checkSample))
    return fail("--seam-check=N needs a number");
  expr::SeaMOptions::PlantBug plantBug = expr::SeaMOptions::PlantBug::None;
  if (seamPlantBug == "sub.const")
    plantBug = expr::SeaMOptions::PlantBug::SubConst;
  else if (seamPlantBug == "row.store-hit")
    plantBug = expr::SeaMOptions::PlantBug::RowStoreHit;
  else if (!seamPlantBug.empty())
    return fail("--seam-plant-bug: sub.const or row.store-hit");
  // the trail outlives the runs (a run without the premises may follow the
  // first)
  expr::RewriteTrail trail;
  std::unique_ptr<raw_fd_ostream> trailOs, termsOs;
  if (!seamTrail.empty()) {
    std::error_code ec;
    trailOs = std::make_unique<raw_fd_ostream>(seamTrail, ec);
    if (!ec)
      termsOs = std::make_unique<raw_fd_ostream>(seamTrail + ".terms", ec);
    if (ec)
      return fail("cannot write " + seamTrail + ": " + ec.message());
    trail.setOutput(trailOs.get(), termsOs.get());
    trail.setPrintText(seamTrailText);
  }
  if (!seamTrace.empty())
    trail.setTrace(std::vector<std::string>(seamTrace.begin(), seamTrace.end()),
                   &errs());
  trail.setKeep(checkOn || auditOn);
  // the report of --seam-check (printed after the verdict) and its verdict
  std::string checkReport;
  std::string auditReport;
  uint64_t checkInvalid = 0;
  // of checkInvalid: premise-false firings (--seam-check)
  uint64_t checkPremiseFalse = 0;
  // --narrow-check: narrowed indices whose obligation is not proven valid
  // (unknown, unexpressible)
  uint64_t narrowUnproven = 0;
  if (!program)
    return fail(programName.empty() ? "no sea.program in input"
                                    : "no program named '" + programName + "'");
  // memory updates without `inplace`: the VC is exact, but the interpreter
  // runs updates in place only, so no counterexample of this program
  // replays (a sat ends in the error vc.replay-impossible; the message
  // does not name it: utils/bench.py classifies by that name); said on
  // every run, whatever the verdict and the job (--check-inb, --reach)
  {
    unsigned notInplace = 0;
    Operation *first = nullptr;
    program.walk([&](Operation *op) {
      if (isa<sea::StoreOp, sea::MemSetOp, sea::MemMoveOp, sea::MemHavocOp,
              sea::MemFillOp, sea::BoxSetOp, sea::ResetModifiedOp>(op) &&
          !op->hasAttr("inplace")) {
        ++notInplace;
        if (!first)
          first = op;
      }
    });
    if (notInplace)
      sea::diag::warn(
          "vc.update-not-inplace",
          Twine(notInplace) + " memory update(s) without `inplace` (first: " +
              first->getName().getStringRef() +
              "): the interpreter runs updates in place only (a sat or a "
              "reach model then cannot be replayed: exit status 1); the VC "
              "is exact",
          first->getLoc());
  }
  bool abstract = sea::isAbstract(program);
  // --place-slots places objects: a placed program (its sea.segment ops
  // fix the bases) has none left; a program without pointers has nothing
  // to place either way
  if (placeSlotsOpt.getNumOccurrences() && !abstract &&
      program.walk([](sea::SegmentOp) { return WalkResult::interrupt(); })
          .wasInterrupted()) {
    sea::diag::error("vc.place-slots-placed",
                     "--place-slots needs an abstract program; this one is "
                     "placed already (its segments fix the bases)",
                     program.getLoc());
    return 1;
  }
  // --ptr-int-idiom: before everything else reads the program (the pointer
  // mode, the copies of the input, --check-inb's parts): the program
  // verified is the rewritten one, under ptrint-provenance
  if (ptrIntIdiom) {
    PassManager pm(&context);
    pm.nest<sea::ProgramOp>().addPass(sea::createPtrIntIdiomPass());
    if (failed(configurePM(pm)) || failed(pm.run(*module)))
      return 1;
  }
  // z3 and Bitwuzla have mul overflow predicates (Bitwuzla's bvumulo /
  // bvsmulo, checked against z3's by check-semantics.py --bitwuzla); Yices
  // gets the expansion (as do add / sub overflow for every solver: solvers
  // expand those eagerly anyway).
  // The arena backend gets the expansion too: its term layer has no
  // overflow predicate (a query with one would be arena-unsupported).
  bool nativeMulOverflow =
      backend != Backend::Yices && backend != Backend::Arena;
  // --check-inb: instrument, split, and run each part as a job of its own;
  // --split-asserts: split the program's own asserts, the same way
  // --split-asserts-only selects a part of --split-asserts (this is the
  // config check only: given empty, with --split-asserts, it is a syntax
  // error)
  if (splitAssertsOnly.getNumOccurrences() && !splitAssertsOpt) {
    sea::diag::error("vc.split-asserts-config",
                     "--split-asserts-only needs --split-asserts (it selects "
                     "one of its parts)");
    return 1;
  }
  if (splitAssertsOpt) {
    if (!program)
      return fail(programName.empty()
                      ? "no sea.program in input"
                      : "no program named '" + programName + "'");
    if (!lower) {
      sea::diag::error("vc.split-asserts-config",
                       "--split-asserts needs --lower (each part is "
                       "lowered, then checked as its own query)");
      return 1;
    }
    std::string with;
    if (checkInb)
      with = "--check-inb";
    else if (checkAlign)
      with = "--check-align";
    else if (checkPtrIndex)
      with = "--check-ptr-index";
    else if (checkShadowStart)
      with = "--check-shadow-start";
    else if (reach)
      with = "--reach";
    else if (rangeFoldOpt == sea::RangeFoldMode::Check)
      with = "--range-fold=check";
    else if (ptrCompanion == CompanionMode::Check)
      with = "--ptr-companion=check";
    else if (unrollCheckCuts)
      with = "--unroll-check-cuts";
    else if (replayOriginalOpt)
      with = "--replay-original";
    // the check-inb job's own options, which the split does not read
    else if (checkInbDir.getNumOccurrences())
      with = "--check-inb-dir";
    else if (checkInbKeep.getNumOccurrences())
      with = "--check-inb-keep";
    else if (checkInbStatic.getNumOccurrences())
      with = "--check-inb-static";
    else if (checkInbMaxTime.getNumOccurrences())
      with = "--check-inb-max-time";
    else if (checkInbRangeFold.getNumOccurrences())
      with = "--check-inb-range-fold";
    if (!with.empty()) {
      sea::diag::error("vc.split-asserts-job",
                       "--split-asserts is not with " + with +
                           ": a job of its own, whose property is not the "
                           "program's asserts, a check the parts do not "
                           "compose, or an option of the --check-inb job "
                           "(docs/design/RecoverAsserts.md)");
      return 1;
    }
  }
  // --merge-witnesses: exact for the safety query only; a job that turns
  // asserts into assumes (--split-asserts' parts), drops them for checks of
  // its own (--check-*, --range-fold=check, --ptr-companion=check), checks
  // the addresses of SeaM's decisions (--seam-check-inb-premise: a merged
  // load outside its box would fail it) or asks for reachability (--reach)
  // runs without (docs/design/WitnessMerge.md, "Assumed asserts and jobs")
  bool mergeWitnesses = mergeWitnessesOpt;
  if (mergeWitnessesOpt) {
    const char *job =
        splitAssertsOpt                             ? "--split-asserts"
        : checkInb                                  ? "--check-inb"
        : checkAlign                                ? "--check-align"
        : checkPtrIndex                             ? "--check-ptr-index"
        : checkShadowStart                          ? "--check-shadow-start"
        : rangeFoldOpt == sea::RangeFoldMode::Check ? "--range-fold=check"
        : ptrCompanion == CompanionMode::Check      ? "--ptr-companion=check"
        : seamCheckInbPremise                       ? "--seam-check-inb-premise"
        : reachKinds.any()                          ? "--reach"
                                                    : nullptr;
    if (job) {
      mergeWitnesses = false;
      sea::diag::warn("vc.merge-witnesses-job",
                      Twine("--merge-witnesses is not run with ") + job +
                          " (exact for the safety query only)");
    }
  }
  if (checkInb || splitAssertsOpt) {
    if (!program)
      return fail(programName.empty()
                      ? "no sea.program in input"
                      : "no program named '" + programName + "'");
    if (checkInb && (!lower || !seam || ackermannize != AckMode::Off)) {
      sea::diag::error("vc.check-inb-config",
                       "--check-inb runs with --lower --seam "
                       "--ackermannize=off (the premises of each check's "
                       "part are justified by the checks before it; the "
                       "Ackermann lowering uses A-INB itself)");
      return 1;
    }
    // --ptr-companion=check replaces the property of the query (every
    // split pointer load's guard, not the program's assertions): in a
    // part it would drop the part's bounds check
    if (checkInb && (checkAlign || checkPtrIndex || checkShadowStart || reach ||
                     rangeFoldOpt == sea::RangeFoldMode::Check ||
                     ptrCompanion == CompanionMode::Check)) {
      sea::diag::error("vc.check-jobs",
                       "--check-inb is a job of its own: not with "
                       "--check-align, --check-ptr-index, "
                       "--check-shadow-start, --reach, --range-fold=check "
                       "or --ptr-companion=check");
      return 1;
    }
    if (checkInb && !sea::isAbstract(program)) {
      sea::diag::error("vc.check-inb-config",
                       "--check-inb needs an abstract program (pointers "
                       "with their objects)",
                       program.getLoc());
      return 1;
    }
    sea::checkinb::JobOptions jo;
    if (splitAssertsOpt)
      jo.kind = sea::checkinb::JobOptions::Kind::SplitAsserts;
    const std::string jobName = jo.prefix().str();
    // --split / --split-leaves in the parts: each part numbers its values
    // and blocks itself (and uniques NameLoc names among its own values),
    // so a value or block name may select different values in two parts.
    // Refused; a position or a site means the same in every part
    for (const auto *sels : {&splitBool, &splitLeaves})
      for (const std::string &sel : *sels)
        if (StringRef(sel).starts_with("%") ||
            StringRef(sel).starts_with("^")) {
          sea::diag::error(
              "vc.split-job-name",
              "split selector '" + sel + "': under --" + jobName +
                  " each part numbers its values and blocks itself, so a "
                  "name may select different values in two parts; select "
                  "by @<file>:<line>[:<col>] or nd.<site>, which mean the "
                  "same in every part (docs/design/Split.md, \"Finding "
                  "targets\")");
          return 1;
        }
    jo.self = llvm::sys::fs::getMainExecutable(
        argv[0], reinterpret_cast<void *>(&printSolverVersions));
    jo.dir = splitAssertsOpt ? std::string(splitAssertsDir)
                             : std::string(checkInbDir);
    jo.staticDischarge = checkInbStatic;
    // --split-asserts: not run (its parts' queries stay as they were)
    jo.rangeFold = splitAssertsOpt ? sea::RangeFoldMode::Off
                                   : checkInbRangeFold.getValue();
    jo.memhavocNullNoop = memhavocNull == MemhavocNull::Noop;
    jo.maxSeconds = splitAssertsOpt ? splitAssertsMaxTime : checkInbMaxTime;
    jo.logAssumed = splitAssertsLog;
    if (splitAssertsOnly.getNumOccurrences()) {
      sea::checkinb::AssertSelector sel;
      std::string why;
      if (!sea::checkinb::parseAssertSelector(splitAssertsOnly, sel, why)) {
        sea::diag::error("vc.split-asserts-only-syntax",
                         "--split-asserts-only='" + splitAssertsOnly +
                             "': " + why);
        return 1;
      }
      jo.only = std::move(sel);
    }
    // --seam: a part's sat whose replay fails is classified on the abstract
    // program, as the one query's (vc.seam-inb-spurious): the job writes it
    // into its directory
    jo.writeAbstract =
        splitAssertsOpt && seam && seamPremises && sea::isAbstract(program);
    jo.boxAllExpand = boxAllExpandOpt;
    // the part's options and solver, before the lowering below: the
    // lowering follows the parts' solver (mul overflow). The EXPANDED command
    // line (--config files and response files read, every option one
    // `--name[=value]` token, paths absolute), without the input and the
    // options of the job itself, so a part runs the same from any directory and
    // with any profile path
    {
      SmallVector<const char *> expanded(args.begin(), args.end());
      cl::ExpansionContext ectx(configAlloc, cl::TokenizeGNUCommandLine);
      if (Error e = ectx.expandResponseFiles(expanded)) {
        sea::diag::error("vc.config-read", toString(std::move(e)));
        return 1;
      }
      std::string bad;
      if (!sea::checkinb::partArguments(
              ArrayRef<const char *>(expanded).drop_front(), jo.partArgs,
              bad)) {
        sea::diag::error(jobName + ".unsupported", "--" + jobName + ": " + bad);
        return 1;
      }
#ifdef WITH_YICES2
      constexpr bool haveYices = true;
#else
      constexpr bool haveYices = false;
#endif
      std::vector<std::string> ignored;
      std::string defaultsError;
      // --split-asserts: the parts run with the command line's solver and
      // options, as the one query would
      if (checkInb &&
          !sea::checkinb::partDefaults(jo.partArgs, haveYices, jo.solverName,
                                       jo.solverReason, jo.roArraysNote,
                                       ignored, defaultsError)) {
        sea::diag::error("check-inb.z3-logic", "--check-inb: " + defaultsError);
        return 1;
      }
      // once, at the job: z3-only options given with another solver
      if (!ignored.empty())
        sea::diag::warn("check-inb.z3-option-ignored",
                        "the parts' verdict solver is " + jo.solverName +
                            ", which ignores " + llvm::join(ignored, ", "));
    }
    // the lowering's options, as the --lower below would take them; the
    // job runs its stages (docs/design/CheckInb.md)
    jo.lower.abstract = checkInb || sea::isAbstract(program);
    // --split-asserts: the parts run the command line's solver, a part of
    // a lemma with an engine its engine (docs/design/LemmaJobs.md)
    if (splitAssertsOpt)
      jo.solverName = sea::solver::backendName(backend);
    // the parts' solver, not the job's: Yices gets the mul overflow
    // expansion (--split-asserts: the command line's). A lemma's part with
    // an engine that has the predicate keeps it through the job's
    // lowering; each part's own lowering tail expands it for a part whose
    // solver lacks it
    jo.lower.nativeMulOverflow =
        checkInb ? jo.solverName != "yices" : nativeMulOverflow;
    if (splitAssertsOpt && !nativeMulOverflow)
      program.walk([&](sea::AssertOp a) {
        if (auto e = a->getAttrOfType<StringAttr>(sea::kLemmaEngineAttr))
          if (e.getValue() != "yices")
            jo.lower.nativeMulOverflow = true;
      });
    jo.lower.fold = true;
    jo.lower.widenMemory = widenMemory;
    jo.lower.expandMemSet = !seam && !lambdaMem;
    jo.lower.widenReport = widenMemoryReport;
    jo.lower.keepByteWide = seam && seamWide;
    jo.lower.opt = lowerOpt;
    jo.lower.memhavocNullNoop = memhavocNull == MemhavocNull::Noop;
    jo.lower.disable = lowerDisableMask;
    jo.lower.place = sea::PlaceFiles{placeIn,         placeOut,
                                     symbolicSizeOpt, maxSymbolicSizeOpt,
                                     placeSlotsOpt,   placeRedzoneOpt};
    jo.lower.ptrMetaAddr = ptrMetaAddrOpt;
    jo.lower.ptrMetaRoot = ptrMetaRootOpt;
    jo.lower.rangeFold = rangeFoldOpt;
    jo.lower.expandMemMove = expandMemMoveOpt;
    jo.lower.ptrCompanion = ptrCompanion != CompanionMode::Off;
    jo.lower.boxAllExpand = boxAllExpandOpt;
    jo.lower.widenPerClass = widenMemoryPerClass;
    jo.lower.expandByteFills = !seam;
    jo.lower.keepBoxSet = boxSetKeep;
    // the pointer mode of the input (the parts are lowered programs)
    {
      bool intToPtr = false;
      program.walk([&](Operation *op) {
        intToPtr |= isa<sea::PtrFromIntOp, sea::AddrFromIntOp>(op);
      });
      if (ptrMode == PtrMode::Opaque && intToPtr) {
        sea::diag::error("vc.int-to-ptr",
                         "--ptr-mode=opaque: the program converts an integer "
                         "to a pointer (use --ptr-mode=address)");
        return 1;
      }
      jo.ptrMode =
          ptrMode == PtrMode::Address || (ptrMode == PtrMode::Auto && intToPtr)
              ? "address"
              : "opaque";
    }
    jo.splitBool = splitBool;
    jo.splitLeaves = splitLeaves;
    jo.sinkAssumes = sinkAssumes;
    jo.printRefs = printRefs;
    jo.keep = checkInb && checkInbKeep;
    // --vcgen-only: the parts and the manifest, no part run
    jo.prepareOnly = vcgenOnly;
    jo.lemmaObligations = lemmaObligationsAssumed;
    jo.ufAxiomLemmas = axiomInstances.size();
    jo.ufAxiomInstances = axiomInstanceCount;
    jo.pairIterationProgram = pairIterationProgram;
    jo.pairIterationAsserts = pairIterationAsserts;
    jo.source = inputFilename;
    for (int i = 1; i < argc; ++i)
      jo.jobArgs.push_back(argv[i]);
    jo.emitResult = [](llvm::StringRef v, int status) {
      printResultNow(v, status);
    };
    // --unroll-check-cuts (Unroll.md, "Composition with a job"): the cut
    // query of the instrumented program replaces the one made after
    // sea-unroll; the instrumentation keeps the cuts, so the list is the
    // same (checked)
    if (unrollCheckCuts && checkInb) {
      jo.cutQuery = [&](sea::ProgramOp p) -> LogicalResult {
        OwningOpRef<ModuleOp> q = ModuleOp::create(p.getLoc());
        sea::copyFpEnv(p, *q);
        sea::copyUfDecls(p, *q);
        q->push_back(p->clone());
        for (auto c : q->getOps<sea::ProgramOp>()) {
          FailureOr<SmallVector<sea::UnrollCut>> cs = sea::makeCutQuery(c);
          if (failed(cs))
            return failure();
          if (cs->size() != cutList.size() ||
              !llvm::all_of(llvm::zip(*cs, cutList), [](auto pr) {
                const auto &[x, y] = pr;
                return x.head == y.head && x.ctx == y.ctx;
              })) {
            sea::diag::error("unroll.cut-query",
                             "the --check-inb instrumentation changed the "
                             "cuts of the unrolled program (a bug)",
                             p.getLoc());
            return failure();
          }
        }
        cutModule = std::move(q);
        return success();
      };
      jo.cutCheck = [&](std::vector<std::string> &assumes) {
        return runCutCheck(/*printResult=*/false, &assumes);
      };
    }
    // the job's own work (instrument, split, write the parts): a parent's
    // --mem-limit hit names it; each part notes its own phases
    Phase jobPhase(jo.splitAsserts() ? "split-asserts" : "check-inb");
    const int jrc = sea::checkinb::runJob(*module, program, jo, *gOut);
    SEA_PHASE_END(jobPhase);
    settleResult(jrc);
    return jrc;
  }
  // With --seam the answer rests on the premises. A sat whose replay fails may
  // be an artifact of a program that leaves its objects; the abstract program
  // (every access checked against its object) tells, so keep a copy.
  // --reach: every check of the input gets its reach site, before any
  // pass and any copy: the targets of the lowered program are found in the
  // A-INB copy below by it (not by their location: inlined code repeats
  // one), and two lowerings of the input match their targets by it
  // (`site=`, utils/cover-diff.py)
  if (reach && failed(sea::tagReachSites(*module)))
    return 1;
  // --reach without kind covers: covers ignored (above); with it, the reach
  // site and location of each cover of the input, to name the covers the
  // lowering erases (dead code, --reach-fold-facts), which are no target
  std::map<std::string, std::vector<std::pair<int64_t, Location>>> inputCovers;
  if (reach && !reachKinds.covers && failed(eraseCovers()))
    return 1;
  if (reachKinds.covers)
    for (auto p : module->getOps<sea::ProgramOp>())
      p.walk([&](sea::CoverOp c) {
        auto site = c->getAttrOfType<IntegerAttr>(sea::kReachSiteAttr);
        inputCovers[p.getSymName().str()].push_back(
            {site ? site.getInt() : -1, c.getLoc()});
      });
  // --reach: every block gets its stable id too (kBlockIdsAttr; the passes
  // keep them): R_T keeps them, and its --smt2 query names the ids of each
  // block guard, from which utils/query-diff.py builds Skolem hints
  if (reach)
    sea::tagBlockIds(*module);
  // --reach-keep-sites: read by the canonicalizer (kKeepReachSitesAttr)
  for (auto p : module->getOps<sea::ProgramOp>()) {
    if (reachKeepSites)
      p->setAttr(sea::kKeepReachSitesAttr, UnitAttr::get(&context));
    if (reachKinds.failures)
      p->setAttr(sea::kReachFailuresAttr, UnitAttr::get(&context));
  }
  OwningOpRef<ModuleOp> abstractModule;
  // the program a SeaM replay failure is classified on: here the input's,
  // in a --split-asserts part the job's (--abstract-in; one program)
  sea::ProgramOp abstractProgram;
  if (seam && seamPremises && abstract && lower)
    abstractModule = module->clone();
  if (!abstractIn.empty()) {
    auto refuseAbstractIn = [&](const Twine &why) {
      sea::diag::error("vc.abstract-in", "--abstract-in: " + why);
      return 1;
    };
    if (lower)
      return refuseAbstractIn("for a --split-asserts part, a lowered "
                              "program (not with --lower)");
    // the classification it serves is --seam's with its premises
    if (!seam || !seamPremises)
      return refuseAbstractIn("only with --seam and its premises on (the "
                              "replay failure it classifies is theirs)");
    if (!llvm::sys::fs::exists(abstractIn))
      return refuseAbstractIn("no such file: " + abstractIn);
    abstractModule = sea::parseInputFile(abstractIn, &context);
    if (!abstractModule)
      return refuseAbstractIn("cannot parse " + abstractIn);
    auto ps = abstractModule->getOps<sea::ProgramOp>();
    if (std::distance(ps.begin(), ps.end()) != 1)
      return refuseAbstractIn(abstractIn +
                              " must hold exactly one sea.program");
    abstractProgram = *ps.begin();
    // the part of program @p is @p.assert<i> (sea-split-asserts)
    StringRef partName = program.getSymName();
    StringRef base = partName.rsplit(".assert").first;
    StringRef index = partName.rsplit(".assert").second;
    if (base == partName || index.empty() ||
        !llvm::all_of(index, llvm::isDigit) ||
        base != abstractProgram.getSymName())
      return refuseAbstractIn("the program of " + abstractIn + ", @" +
                              abstractProgram.getSymName() +
                              ", is not the one part @" + partName +
                              " was split from (@<name>.assert<i>)");
  } else if (abstractModule) {
    for (auto p : abstractModule->getOps<sea::ProgramOp>())
      if (p.getSymName() == program.getSymName())
        abstractProgram = p;
  }
  // The pointer mode (PtrSort S0), classified on
  // the input program, before the lowering: sea-split-wide-access makes
  // addr.from_int of its own for reassembled pointer loads (to become
  // addr.from_bits).
  unsigned intToPtr = 0;
  Operation *firstIntToPtr = nullptr;
  program.walk([&](Operation *op) {
    if (isa<sea::PtrFromIntOp, sea::AddrFromIntOp>(op)) {
      ++intToPtr;
      if (!firstIntToPtr)
        firstIntToPtr = op;
    }
  });
  if (ptrMode == PtrMode::Opaque && intToPtr) {
    sea::diag::error("vc.int-to-ptr",
                     "--ptr-mode=opaque: the program converts an integer to a "
                     "pointer (opaque pointers have no int-to-ptr; use "
                     "--ptr-mode=address)",
                     firstIntToPtr->getLoc());
    return 1;
  }
  const bool addressMode =
      ptrMode == PtrMode::Address || (ptrMode == PtrMode::Auto && intToPtr);
  if (!addr0IsNull)
    sea::diag::warn("vc.addr0-is-null-off",
                    "--addr0-is-null=false changes the replays only: the VC "
                    "still identifies null with address 0 (placement puts "
                    "the null object there; assume.addr0-is-null: vc)");
  if (rangeFoldOpt == sea::RangeFoldMode::Check &&
      (checkAlign || checkPtrIndex || checkShadowStart)) {
    sea::diag::error("vc.check-jobs",
                     "--range-fold=check is a job of its own (each check "
                     "job drops the program's asserts): run one at a time");
    return 1;
  }
  if (int(checkAlign) + int(checkPtrIndex) + int(checkShadowStart) > 1) {
    sea::diag::error("vc.check-jobs",
                     "--check-align, --check-ptr-index and "
                     "--check-shadow-start are separate jobs (each drops the "
                     "program's asserts): run one at a time");
    return 1;
  }
  if (checkShadowStart && !lower)
    return fail("--check-shadow-start needs --lower (the job instruments the "
                "program in the lowering)");
  if (checkShadowStart && !sea::isAbstract(program)) {
    sea::diag::error("vc.check-shadow-start-config",
                     "--check-shadow-start needs an abstract program "
                     "(pointers with their objects)",
                     program.getLoc());
    return 1;
  }
  // --replay-original: the input before any pass of sea-vc (with
  // --ptr-int-idiom: after sea-ptr-int-idiom, the input before it cannot run
  // abstractly)
  // (each assert tagged with its id first, in both copies: tagAsserts)
  OwningOpRef<ModuleOp> originalModule;
  if (replayOriginalOpt && loopedOriginal) {
    // the steps above that the interpreter needs, on the program with
    // loops: seaimp lowered (Mem2Reg builds the joins at the loop heads;
    // the nondet of a variable read before any set is in the entry block,
    // as in the unrolled program), and --ptr-int-idiom
    PassManager pm(&context);
    pm.nest<sea::ProgramOp>().addPass(sea::createLowerSeaImpPass());
    if (ptrIntIdiom)
      pm.nest<sea::ProgramOp>().addPass(sea::createPtrIntIdiomPass());
    if (failed(configurePM(pm)) || failed(pm.run(*loopedOriginal)))
      return 1;
    originalModule = std::move(loopedOriginal);
  } else if (replayOriginalOpt) {
    for (auto p : module->getOps<sea::ProgramOp>())
      sea::tagAsserts(p);
    originalModule = module->clone();
  }
  if (printRefs != sea::PrintRefs::AsIs) {
    PassManager pm(&context);
    sea::addPrintRefsPass(pm, printRefs);
    if (failed(configurePM(pm)) || failed(pm.run(*module)))
      return 1;
  }
  if (lower) {
    Phase lowerPhase("lower");
    const uint64_t opsBefore =
        logPhase.on(sea::log::Flow) ? countOps(*module) : 0;
    PassManager pm(&context);
    // with --seam, memset / memmove / memhavoc are terms (SeaM-memops.md):
    // no sea-expand-memset, symbolic lengths are exact; so are the fills of
    // byte memories (MemFill.md)
    sea::buildVCLoweringPipeline(
        pm, abstract, nativeMulOverflow,
        /*fold=*/true, widenMemory,
        /*expandMemSet=*/!seam && !lambdaMem, widenMemoryReport,
        /*keepByteWide=*/seam && seamWide, checkAlign,
        checkPtrIndex ? (checkPtrIndexAssumeAsserts ? 2u : 1u) : 0u, lowerOpt,
        memhavocNull == MemhavocNull::Noop, lowerDisableMask,
        sea::PlaceFiles{placeIn, placeOut, symbolicSizeOpt, maxSymbolicSizeOpt,
                        placeSlotsOpt, placeRedzoneOpt},
        rangeFoldOpt, expandMemMoveOpt, ptrCompanion != CompanionMode::Off,
        // --merge-witnesses: no expansion unless --box-all-expand is
        // given (an expanded claim leaves no witness to merge;
        // docs/design/WitnessMerge.md, "Default")
        mergeWitnesses && !boxAllExpandOpt.getNumOccurrences()
            ? 0u
            : unsigned(boxAllExpandOpt),
        widenMemoryPerClass, /*expandByteFills=*/!seam, ptrMetaAddrOpt,
        ptrMetaRootOpt, boxSetKeep, mergeWitnesses, checkShadowStart);
    // pm keeps a reference to the phase's scope; SEA_PHASE_END resets it after
    // pm.run, and the reference is not used after that
    if (failed(configurePM(pm, lowerPhase.timing())) || failed(pm.run(*module)))
      return 1;
    assert(llvm::is_contained(module->getOps<sea::ProgramOp>(), program) &&
           "the lowering rewrites the program in place");
    SEA_PHASE_END(lowerPhase)
        .kv("ops-before", opsBefore)
        .kv("ops-after", countOps(*module));
  } else if (abstract) {
    sea::diag::error("vc.abstract-program",
                     "the program uses abstract pointers; place it first "
                     "(sea-opt --sea-place-static, or sea-vc --lower)",
                     program.getLoc());
    return 1;
  }
  if (failed(sea::verifyBmcForm(program)))
    return 1;
  // FP terms (docs/design/FloatingPoint.md, 7.3): the arithmetic ops and the
  // conversions of the sea.fp family are FP nodes, which the z3 and
  // Bitwuzla marshallers and the type checker know (Bitwuzla: f64, f32 and f16;
  // bf16 is experimental there, O18); compares, classes, max / min and bitcasts
  // are bit-vector logic and run everywhere. Refused before encoding.
  // sea.fp.exp is sea-run only (D24): refused whatever the solver, unless
  // --fp-math=uf (an uninterpreted function, UninterpretedFunctions.md)
  {
    // the math ops without an exact encoding (exp, log, rsqrt; sqrt /
    // reciprocal with ulp): sea-run only unless --fp-math=uf
    // (docs/design/FpMath.md, 7.2)
    Operation *mathOp = nullptr;
    program.walk([&](Operation *op) {
      if (!sea::isFpMathUf(op))
        return WalkResult::advance();
      mathOp = op;
      return WalkResult::interrupt();
    });
    // a sea.uf call is an application, always (section 7)
    Operation *ufCall = nullptr;
    program.walk([&](sea::CallOp op) {
      if (!sea::ufCallee(op))
        return WalkResult::advance();
      ufCall = op;
      return WalkResult::interrupt();
    });
    if (ufCall) {
      const char *arena = terms                       ? "--terms"
                          : !rewriteLog.empty()       ? "--rewrite-log"
                          : backend == Backend::Arena ? "--solver=arena"
                                                      : nullptr;
      if (arena) {
        sea::diag::error(
            "vc.uf-arena",
            "a sea.call of @" + sea::ufNameOf(ufCall) +
                " (sea.uf) is an uninterpreted function application, "
                "which " +
                arena +
                " does not take (the arena term format has no functions; "
                "docs/design/UninterpretedFunctions.md, section 5)",
            ufCall->getLoc());
        return 1;
      }
    }
    if (mathOp && fpMath == FpMath::Uf) {
      // the arena paths take no function application
      const char *arena = terms                       ? "--terms"
                          : !rewriteLog.empty()       ? "--rewrite-log"
                          : backend == Backend::Arena ? "--solver=arena"
                                                      : nullptr;
      if (arena) {
        sea::diag::error(
            "vc.uf-arena",
            mathOp->getName().getStringRef().str() +
                " under --fp-math=uf is an uninterpreted function "
                "application, which " +
                arena +
                " does not take (the arena term format has no functions; "
                "docs/design/UninterpretedFunctions.md, section 5)",
            mathOp->getLoc());
        return 1;
      }
      mathOp = nullptr;
    }
    if (mathOp) {
      sea::diag::error("vc.fp-op-unsupported",
                       sea::fpOpUnsupportedMessage(mathOp), mathOp->getLoc());
      return 1;
    }
  }
  {
    Operation *fpOp = nullptr, *bf16Op = nullptr;
    auto isBf16 = [](Type t) { return isa<BFloat16Type>(t); };
    program.walk([&](Operation *op) {
      if (!sea::encodesFpTerms(op))
        return;
      if (!fpOp)
        fpOp = op;
      if (!bf16Op && (llvm::any_of(op->getOperandTypes(), isBf16) ||
                      llvm::any_of(op->getResultTypes(), isBf16)))
        bf16Op = op;
    });
    if (fpOp) {
      std::string name = fpOp->getName().getStringRef().str();
      if (terms || (backend != Backend::Z3 && backend != Backend::Bitwuzla)) {
        std::string who = terms                       ? "--terms"
                          : backend == Backend::Yices ? "--solver=yices"
                                                      : "--solver=arena";
        sea::diag::error(
            "vc.fp-solver",
            name + " is encoded with floating-point terms, which " + who +
                " does not take: only z3 and Bitwuzla encode them "
                "(sea.fp.cmp, sea.fp.class, the max / min ops and sea.bitcast "
                "need none; "
                "docs/design/FloatingPoint.md, D19)",
            fpOp->getLoc());
        return 1;
      }
      if (backend == Backend::Bitwuzla && bf16Op) {
        sea::diag::error(
            "vc.fp-solver",
            bf16Op->getName().getStringRef().str() +
                " is encoded with bf16 floating-point terms, which "
                "--solver=bitwuzla does not take: bf16 is an experimental "
                "format of Bitwuzla 0.11.1, enabled only by its build option "
                "--fpexp (f64, f32 and f16 need none; z3 takes bf16; "
                "docs/design/FloatingPoint.md, O18)",
            bf16Op->getLoc());
        return 1;
      }
      std::string why;
      if (!z3Logic.empty()) {
        std::optional<sea::solver::LogicTheories> L =
            sea::solver::parseLogic(z3Logic, why);
        if (L && !L->fp) {
          sea::diag::error("vc.fp-logic",
                           name +
                               " is encoded with floating-point terms: "
                               "--z3-logic=" +
                               z3Logic +
                               " has no FP theory (ALL, or a logic naming "
                               "FP: QF_FP, QF_BVFP, QF_ABVFP)",
                           fpOp->getLoc());
          return 1;
        }
      }
    }
  }
  // block ids (--reach, or an R_T that carries them): a reachable block
  // without them is a pass that lost them; its guard gets no Skolem hint
  {
    Operation *first = nullptr;
    if (unsigned n = sea::countBlocksWithoutIds(program, &first))
      sea::diag::warn("vc.block-ids-missing",
                      Twine(n) + " reachable block(s) without sea.block_ids "
                                 "(a pass lost them): their guards get no "
                                 "Skolem hint",
                      first->getLoc());
  }
  // folding (canonicalize) may leave no reachable assertion: reported; the
  // solver still answers (unsat)
  const bool staticallySafe = sea::isStaticallySafe(program);
  // the folds that decide a block's rest (sea canonicalizers; this run,
  // every program of the file)
  const unsigned foldAssumeFalse = sea::diag::count("fold.assume-false");
  const unsigned foldAssertFalse = sea::diag::count("fold.assert-false");
  auto foldLines = [&](sea::stats::Report &r) {
    if (foldAssumeFalse || foldAssertFalse)
      r.line("vc.fold")
          .kv("assume-false", foldAssumeFalse)
          .kv("assert-false", foldAssertFalse);
    if (staticallySafe)
      r.line("vc.statically-safe")
          .value("no reachable sea.halt")
          .note("every path is blocked; the assertion cannot fail");
  };
  // the uses of the null object's address 0 placement made
  uint64_t nullUses = 0;
  program.walk([&](sea::SegmentOp seg) {
    if (seg.getKind() == "null")
      nullUses += std::distance(seg->use_begin(), seg->use_end());
  });
  // the memhavocs whose pointer may be null that sea-guard-null-memhavoc
  // guarded or sea-drop-fresh-memhavoc dropped (memhavoc of null is a no-op
  // in the VC too)
  uint64_t nullGuards = 0;
  if (auto n =
          program->getAttrOfType<IntegerAttr>(sea::kMemhavocNullGuardsAttr))
    nullGuards = n.getInt();
  // the memhavocs sea-drop-fresh-memhavoc dropped under A-SEP
  // the counters of the lowering passes: sea-range-fold (--range-fold)
  sea::stats::Report lowerStats; // no BRUNCH_STAT lines
  // sea-unroll (--unroll=k): its copies and cuts (no line without the flag);
  // the cuts, as sea-unroll made them (before the lowering's folds), are
  // the assumption unroll-bound of the answer
  // read from the program (sea-unroll's attribute), not from the flag: a
  // dumped unrolled program run without --unroll rests on its cuts too
  // sea-summarize-loops (--summarize-loops): read from the program, as
  // the cuts below; a sat is then unconfirmed (emitResultRecord)
  if (auto a = program->getAttrOfType<IntegerAttr>(sea::kSummarizedAttr))
    gSummarized = a.getInt();
  // a site at a summary context marks a summarized program too (its
  // inputs are no inputs of the original), attribute or not
  program.walk([&](sea::NondetSiteOpInterface s) {
    if (!llvm::is_contained(sea::ctxEntries(s.getCtxAttr()),
                            sea::kSummaryCtxEntry))
      return WalkResult::advance();
    gSummaryProgram = true;
    return WalkResult::interrupt();
  });
  if (gSummarized)
    gSummaryProgram = true;
  if (program->hasAttr(sea::kSummaryCutQueryAttr))
    gSummaryProgram = false;
  uint64_t unrollCuts = 0, unrollK = 0;
  // per-loop bounds (--unroll-at): `<head>:<k>,...`, empty without
  std::string unrollAtText;
  if (std::optional<sea::UnrollBoundOf> u = sea::unrollBoundOf(program)) {
    unrollCuts = u->cuts;
    unrollK = u->bound;
    unrollAtText = sea::unrollAtText(u->at);
  }
  if (unrollBound.getNumOccurrences()) {
    sea::stats::Line &l =
        lowerStats.line("unroll").kv("bound", unrollBound.getValue());
    auto d = program->getAttrOfType<DictionaryAttr>(sea::kUnrollStatsAttr);
    for (StringRef key : {"copies", "cuts", "loops"}) {
      auto i = d ? d.getAs<IntegerAttr>(key) : IntegerAttr();
      l.kv(key, i ? i.getInt() : 0);
    }
    if (!unrollAtText.empty())
      l.kv("at", unrollAtText);
  }
  if (auto d =
          program->getAttrOfType<DictionaryAttr>(sea::kRangeFoldStatsAttr)) {
    sea::stats::Line &l =
        lowerStats.line("vc.range-fold")
            .kv("mode",
                rangeFoldOpt == sea::RangeFoldMode::Check ? "check" : "on");
    for (NamedAttribute a : d)
      if (auto i = dyn_cast<IntegerAttr>(a.getValue()))
        l.kv(a.getName().getValue(), i.getInt());
  }
  // sea-assume-fold's counters (on by default with --lower; the line only
  // when it folded a use)
  if (auto d =
          program->getAttrOfType<DictionaryAttr>(sea::kAssumeFoldStatsAttr)) {
    sea::stats::Line &l = lowerStats.line("vc.assume-fold");
    for (StringRef key :
         {"uses", "by-assume", "by-assert", "by-edge", "values", "branches",
          "selects", "asserts-held", "asserts-failed", "blocks", "int-uses",
          "int-values", "rounds"})
      if (auto i = d.getAs<IntegerAttr>(key))
        l.kv(key, i.getInt());
  }
  // sea-prune-edges' counters (on by default with --lower; the line only
  // when it pruned an edge)
  if (auto d =
          program->getAttrOfType<DictionaryAttr>(sea::kPruneEdgesStatsAttr)) {
    sea::stats::Line &l = lowerStats.line("vc.prune-edges");
    for (StringRef key :
         {"edges", "by-args", "dead-target", "falsified", "cond-br",
          "unreachable", "blocks", "rounds", "fold-uses"})
      if (auto i = d.getAs<IntegerAttr>(key))
        l.kv(key, i.getInt());
  }
  // the branches and selects on assumed i1 values the program still has
  // (the assume does not dominate them, sea-assume-fold is off, or the
  // program was not lowered): each one a --split candidate
  struct AssumedCandidate {
    Value value;
    bool truth;
    unsigned branches = 0, selects = 0;
  };
  std::vector<AssumedCandidate> assumedCandidates;
  {
    SmallVector<sea::BranchOnAssumed> left;
    sea::findBranchesOnAssumed(program, left);
    llvm::DenseMap<Value, unsigned> at;
    unsigned branches = 0, selects = 0;
    for (const sea::BranchOnAssumed &b : left) {
      auto [it, fresh] =
          at.try_emplace(b.fact.value, unsigned(assumedCandidates.size()));
      if (fresh)
        assumedCandidates.push_back({b.fact.value, b.fact.truth});
      bool br = isa<sea::CondBrOp>(b.op);
      ++(br ? assumedCandidates[it->second].branches
            : assumedCandidates[it->second].selects);
      ++(br ? branches : selects);
    }
    if (!left.empty())
      lowerStats.line("vc.assumed-branches")
          .kv("branches", branches)
          .kv("selects", selects)
          .kv("values", uint64_t(assumedCandidates.size()));
  }
  // sea-expand-small-memmove's counters (--expand-memmove)
  if (auto d = program->getAttrOfType<DictionaryAttr>(
          sea::kExpandMemMoveStatsAttr)) {
    sea::stats::Line &l = lowerStats.line("vc.expand-memmove");
    for (StringRef key :
         {"k", "expanded", "bytes", "kept-symbolic", "kept-over-k",
          "kept-word-layout", "kept-abstract", "kept-tracked",
          "kept-companion-mirror", "kept-ptr-companion"})
      if (auto i = d.getAs<IntegerAttr>(key))
        l.kv(key, i.getInt());
  }
  // sea-expand-mem-fill's counters (a program with a fill)
  if (auto d = program->getAttrOfType<DictionaryAttr>(
          sea::kExpandMemFillStatsAttr)) {
    sea::stats::Line &l = lowerStats.line("vc.expand-mem-fill");
    for (StringRef key : {"expanded", "cells", "kept", "expanded-word-layout",
                          "expanded-keyed", "expanded-other"})
      if (auto i = d.getAs<IntegerAttr>(key))
        l.kv(key, i.getInt());
  }
  // sea-widen-memory's counters (--widen-memory)
  if (auto d =
          program->getAttrOfType<DictionaryAttr>(sea::kWidenMemoryStatsAttr)) {
    sea::stats::Line &l = lowerStats.line("vc.widen-memory");
    for (NamedAttribute a : d)
      if (auto i = dyn_cast<IntegerAttr>(a.getValue()))
        l.kv(a.getName().getValue(), i.getInt());
  }
  // sea-place-static's placement (a program placed by this lowering):
  // the rule and the numbers the slots change (BRUNCH_STAT place.<key>
  // for the numbers)
  // (only when this run placed it: a printed lowered program keeps the
  // attribute)
  if (auto d = program->getAttrOfType<DictionaryAttr>(sea::kPlaceStatsAttr);
      d && lower && abstract) {
    using sea::stats::Brunch;
    // the rule is this run's option (the program records only numbers)
    std::string rule = !placeIn.empty() ? std::string("file")
                       : sea::diag::count("place.slots-fallback")
                           ? std::string("fallback")
                           : std::string(placeSlotsOpt);
    lowerStats.line("place.slots").value(rule);
    for (StringRef key :
         {"objects", "slot-bits-max", "span-up", "span-stack", "over-aligned"})
      if (auto i = d.getAs<IntegerAttr>(key))
        lowerStats.line(("place." + key).str())
            .value(uint64_t(i.getInt()))
            .brunch(Brunch::Value);
  }
  // sea-lower-box-all's counters (a program with sea.box.all ops)
  if (auto d = program->getAttrOfType<DictionaryAttr>(sea::kBoxAllStatsAttr)) {
    sea::stats::Line &l = lowerStats.line("vc.box-all");
    for (NamedAttribute a : d)
      if (auto i = dyn_cast<IntegerAttr>(a.getValue()))
        l.kv(a.getName().getValue(), i.getInt());
  }
  // sea-merge-witnesses' counters (--merge-witnesses)
  if (auto d = program->getAttrOfType<DictionaryAttr>(
          sea::kMergeWitnessesStatsAttr)) {
    sea::stats::Line &l = lowerStats.line("vc.merge-witnesses");
    for (NamedAttribute a : d)
      if (auto i = dyn_cast<IntegerAttr>(a.getValue()))
        l.kv(a.getName().getValue(), i.getInt());
  }
  // --ptr-meta-root=zero (default): the pointer loads no pointer store,
  // memset or fill reaches, each warned fat.ptr-load-unwritten (the loaded
  // pointer has size 0; an assume that it is dereferenceable blocks)
  if (lower)
    if (uint64_t n = sea::readPtrMetaCounts(program).unwrittenLoads)
      lowerStats.line("vc.ptr-load-unwritten").value(n);
  uint64_t dropFreshInb = 0;
  if (auto n = program->getAttrOfType<IntegerAttr>(sea::kDropFreshInbAttr))
    dropFreshInb = n.getInt();
  // the bounded expansions of symbolic memset / memmove lengths
  // (sea-expand-memset, without --seam): assume(n <= K), an
  // under-approximation the result rests on (assume.memset-bound), counted
  // where sea-expand-memset made them (the program's dictionary); a program
  // lowered by an older sea-mlir (sea-vc without --lower) marks each assume
  // with the i64 K instead: those count too
  uint64_t memsetBounds = 0, memsetBoundK = 0;
  if (auto d = program->getAttrOfType<DictionaryAttr>(sea::kMemSetBoundAttr)) {
    if (auto n = d.getAs<IntegerAttr>("count"))
      memsetBounds = n.getInt();
    if (auto k = d.getAs<IntegerAttr>("bound"))
      memsetBoundK = k.getInt();
  }
  program.walk([&](sea::AssumeOp a) {
    if (auto k = a->getAttrOfType<IntegerAttr>(sea::kMemSetBoundAttr)) {
      ++memsetBounds;
      memsetBoundK = std::max<uint64_t>(memsetBoundK, k.getInt());
    }
  });
  // placement's bounds of symbolic allocation sizes (--symbolic-size=
  // assume): assume(size <= room), counted where placement made them
  // (assume.symbolic-size-bound; may include bounds a later fold proved
  // redundant)
  uint64_t sizeBounds = 0, sizeBoundRoom = 0;
  if (auto d =
          program->getAttrOfType<DictionaryAttr>(sea::kSymbolicSizeBoundAttr)) {
    if (auto n = d.getAs<IntegerAttr>("allocs"))
      sizeBounds = n.getInt();
    if (auto r = d.getAs<IntegerAttr>("room"))
      sizeBoundRoom = r.getInt();
  }
  // --sink-assumes: the pass erases assumes; the ledger above was counted
  // where they were made
  unsigned sunkAssumes = 0;
  if (sinkAssumes) {
    // the chosen program only (a file may hold several)
    PassManager pm(&context, sea::ProgramOp::getOperationName());
    pm.addPass(sea::createSinkAssumesPass(&sunkAssumes));
    if (failed(configurePM(pm)) || failed(pm.run(program)))
      return 1;
  }

  // --reach: the targets of the program the VC encodes (after the lowering),
  // then a block right before each (sea-split-at-checks): its guard is the
  // target's reachability
  std::vector<sea::ReachTarget> reachTargets;
  unsigned reachSplits = 0;
  // --reach-only: the number of targets before the selection
  std::optional<size_t> reachAll;
  if (reach) {
    // --reach-failures: the failure of each tagged assert, a target of
    // its own (a block with its reach-site marker; the program means the
    // same)
    if (reachKinds.failures) {
      PassManager pm(&context, sea::ProgramOp::getOperationName());
      pm.addPass(sea::createSplitAssertFailuresPass());
      if (failed(configurePM(pm)) || failed(pm.run(program)))
        return 1;
    }
    // kind covers: each cover a branch on its condition to its marker
    if (reachKinds.covers) {
      PassManager pm(&context, sea::ProgramOp::getOperationName());
      pm.addPass(sea::createSplitCoversPass());
      if (failed(configurePM(pm)) || failed(pm.run(program)))
        return 1;
      // the covers the lowering erased: no target, said so
      llvm::DenseSet<int64_t> kept;
      program.walk([&](sea::PrintOp m) {
        if (sea::isCoverMarker(m))
          if (auto a = m->getAttrOfType<IntegerAttr>(sea::kReachSiteAttr))
            kept.insert(a.getInt());
      });
      for (auto &[site, loc] : inputCovers[program.getSymName().str()])
        if (site >= 0 && !kept.contains(site))
          sea::diag::warn("vc.reach-cover-erased",
                          "the lowering erased this sea.cover (site " +
                              std::to_string(site) +
                              "; dead code, or a fold of "
                              "--reach-fold-facts): it is no target",
                          loc);
    }
    reachTargets = sea::collectReachTargets(program, reachKinds);
    // --reach-only: the selected targets only (neither queried nor
    // reported otherwise)
    if (!reachOnly.empty()) {
      reachAll = reachTargets.size();
      std::vector<sea::checkinb::AssertSelector> sels;
      for (const std::string &text : reachOnly) {
        sea::checkinb::AssertSelector sel;
        std::string why;
        if (!sea::checkinb::parseAssertSelector(
                text, sel, why, sea::checkinb::SelectorKeys::Reach)) {
          sea::diag::error("vc.reach-only-syntax",
                           "--reach-only='" + text + "': " + why);
          return 1;
        }
        sels.push_back(std::move(sel));
      }
      std::vector<bool> keep(reachTargets.size(), false);
      for (const sea::checkinb::AssertSelector &sel : sels) {
        bool any = false;
        for (auto [i, t] : llvm::enumerate(reachTargets))
          if (sea::checkinb::matchesReachSelector(sel, t)) {
            keep[i] = any = true;
          }
        if (!any) {
          sea::diag::error(
              "vc.reach-only-none",
              "--reach-only='" + sel.text +
                  "' selects no target of --reach=" + reachKinds.text() +
                  " (run without --reach-only for the list)");
          return 1;
        }
      }
      std::vector<sea::ReachTarget> selected;
      for (auto [i, t] : llvm::enumerate(reachTargets))
        if (keep[i])
          selected.push_back(t);
      reachTargets = std::move(selected);
    }
    if (!reachPrograms.empty())
      return writeReachPrograms(*module, program, reachTargets);
    // blocks: each block split at its front first; then each check site
    // (of the checks, the failures and the covers) starts a block of its own
    PassManager pm(&context, sea::ProgramOp::getOperationName());
    if (reachKinds.blocks)
      pm.addPass(sea::createSplitAtChecksPass(true, &reachSplits));
    if (reachKinds.checks || reachKinds.failures || reachKinds.covers)
      pm.addPass(sea::createSplitAtChecksPass(false, &reachSplits));
    if (failed(configurePM(pm)) || failed(pm.run(program)))
      return 1;
  }
  // The IR invariant: from here, the start of VC encoding, until the last
  // runVc, nothing changes the module. The reach targets, the split targets,
  // the ValueNames and the Expr terms of every run hold its ops, Values and
  // Blocks (sea/Expr/ExprMlir.hh). Every transformation runs above this
  // line; the reach targets were collected before sea-split-at-checks, whose
  // contract keeps every op (it moves ops into new blocks, erases none).
  // With expensive checks (sea/Support/ExpensiveChecks.h) the module's
  // fingerprint, taken here, is compared before each runVc and on every
  // return.
  const llvm::hash_code irAtEncoding =
      sea::kExpensiveChecks ? sea::irFingerprint(*module) : llvm::hash_code(0);
  auto checkIrUnchanged = [&](const char *where) {
    if (sea::kExpensiveChecks && sea::irFingerprint(*module) != irAtEncoding)
      llvm::report_fatal_error(
          llvm::Twine("sea-vc: the IR changed after VC encoding started (") +
          where + "): a handle held by the encoding may dangle");
  };
  auto irUnchangedAtEnd =
      llvm::scope_exit([&] { checkIrUnchanged("at the end"); });
  // --reach-corpus / --reach-fuzz: concrete runs on the program the queries
  // are about, before any query (lib/VC/Reach.cpp)
  std::optional<sea::ReachRuns> reachRuns;
  if (reach && (!reachCorpusEntries.empty() || reachFuzz)) {
    sea::ReachRunOptions rro;
    rro.corpus = std::move(reachCorpusEntries);
    rro.fuzzTrials = reachFuzz;
    rro.seed = reachSeed;
    sea::ReachOptions ropts;
    ropts.witnessDir = reachWitness;
    ropts.programPath = inputFilename;
    ropts.linkFiles.assign(linkFiles.begin(), linkFiles.end());
    ropts.linkOverrideUf = linkOverrideUf;
    ropts.lowered = lower;
    ropts.lemmas = loweredLemmas;
    ropts.addr0IsNull = addr0IsNull;
    ropts.memhavocNullNoop = memhavocNull == MemhavocNull::Noop;
    if (seam && seamPremises && abstractModule)
      for (auto p : abstractModule->getOps<sea::ProgramOp>())
        if (p.getSymName() == program.getSymName())
          ropts.abstractProgram = p;
    Phase runsPhase("reach-runs");
    std::string error;
    FailureOr<sea::ReachRuns> rr =
        sea::runReachRuns(program, reachTargets, rro, ropts, error);
    if (failed(rr)) {
      sea::diag::error("vc.reach-runs", error);
      return 1;
    }
    SEA_PHASE_END(runsPhase)
        .kv("decided", rr->decided)
        .kv("trials", rr->trials);
    reachRuns = std::move(*rr);
  }

  // --print-lowered: the program the VC encodes, named as sea::ValueNames
  // names it (AsmState of the module, NameLocs as name prefixes)
  if (!printLowered.empty()) {
    auto body = [&](raw_ostream &os) {
      os << "// sea-vc --print-lowered: the program the VC encodes, named as "
            "the VC names it\n// (split selectors, split.* lines); a nondet "
            "result is nd.<site> in the VC.\n";
      // locations inline (no #loc aliases), so a grep for a name shows its
      // position
      module->print(os, OpPrintingFlags()
                            .enableDebugInfo(true, false)
                            .useLocalScope()
                            .printNameLocAsPrefix());
      os << "\n";
      return success();
    };
    if (failed(sea::writeFileAtomic(printLowered, body, "vc.print-lowered",
                                    "--print-lowered")))
      return 1;
  }
  // case splitting (sea/VC/Split.h): the targets, on the program the VC
  // encodes; the choices of the run's first levels; what a run reports
  std::vector<sea::SplitTarget> splitTargets;
  if (splitOn) {
    std::string error;
    if (failed(sea::resolveSplitTargets(
            program, splitBool, sea::SplitTarget::Kind::Bool, splitTargets,
            error, /*namesSelectable=*/true, &splitInputNames)) ||
        failed(sea::resolveSplitTargets(
            program, splitLeaves, sea::SplitTarget::Kind::Leaves, splitTargets,
            error, /*namesSelectable=*/true, &splitInputNames))) {
      sea::diag::error("vc.split-target", error);
      return 1;
    }
  }
  std::vector<unsigned> splitPrefix;
  unsigned splitPartId = 0;
  struct SplitPartInfo {
    // per level: case count, chosen case
    std::vector<std::pair<unsigned, unsigned>> levels;
    std::string choice = "-", result = "error";
    double vcSeconds = 0, solveSeconds = 0;
    uint64_t dag = 0, aliasOpen = 0, aliasOpenPairs = 0, memopOpen = 0,
             rows = 0, ackReads = 0, ackPairs = 0, ackConstraints = 0;
    bool ackOn = false;
    std::string check = "off";
    // levels whose (E) or (X) check was unknown or unexpressible
    unsigned checkUnknown = 0;
    // Leaves levels whose chosen value was checked structurally
    unsigned leafStructural = 0;
  } splitPart;
  // --split-auto: the pick run (no solver) and its ranking
  struct SplitCandidate {
    Value value;
    std::string name, loc;
    unsigned leaves = 0;
    uint64_t open = 0;
    // --split-candidates: questions attributed to no other candidate;
    // leaves without an object
    uint64_t own = 0, direct = 0;
    unsigned unknownLeaves = 0;
    // --split-candidates: array reads whose index holds its term
    uint64_t reads = 0;
  };
  std::vector<SplitCandidate> splitCandidates;
  // --split-candidates: the Boolean candidates behind an open question,
  // ranked; how many were recorded; the pick run's time
  struct SplitBoolCandidate {
    std::string name, loc;
    bool guard = false;
    uint64_t open = 0;
    unsigned addrs = 0;
    uint64_t reads = 0, condReads = 0;
    unsigned covers = 0;
    // the later candidates with the same term
    std::vector<std::string> same;
  };
  std::vector<SplitBoolCandidate> splitBoolCandidates;
  size_t splitBoolRecorded = 0;
  uint64_t splitOpenAliases = 0;
  // --split-candidates: the array reads of the query at the solver
  // boundary; the open questions the attribution does not take (the
  // same-object offset compares and the memory-operation in-tests that
  // seam.alias.open.* / seam.alias.open-memop.* count)
  uint64_t splitReads = 0, splitSameObjectOpen = 0, splitMemopOpen = 0;
  double splitPickSeconds = 0;
  // --split-candidates: the integer and Boolean candidates by the
  // arithmetic nodes they control (SplitCensus::attributeArith), ranked;
  // the arithmetic nodes of the query; the integer ite values recorded
  struct SplitArithCandidate {
    std::string name, loc, target;
    uint64_t arith = 0, mul = 0, div = 0, direct = 0;
    unsigned cases = 0, feeds = 0;
    bool leavesCapped = false;
    std::vector<std::string> same;
  };
  std::vector<SplitArithCandidate> splitArithCandidates;
  // --ite-stats: printed for the first encoding only (a retry encodes again)
  bool iteStatsDone = false;
  uint64_t splitArithNodes = 0;
  size_t splitIntRecorded = 0;
  // --replay-original: the confirmed counterexample of the lowered program,
  // run on the input program as it was before any pass (sea::replayOriginal).
  // It must fail the same assertion (its own location, stopLocOf): else the
  // lowering changed what the program does on these inputs (exit 6). A run
  // that went past a memory-safety violation (deferred) and fails elsewhere
  // has an error placement defines and the abstract program does not: exit 4.
  auto replayOnOriginal = [&](sea::solver::Model &replayModel,
                              sea::SeaOpSem &sem, sea::OpSemContext &ctx,
                              const sea::RunResult &lowRun,
                              bool ptrIntCheck) -> Status {
    const char *skip = nullptr;
    if (!lower && !sinkAssumes)
      skip = "no lowering: the same program";
    else if (checkAlign || checkPtrIndex || checkShadowStart)
      skip = "a check job: its assertions are not the program's";
    else if (ptrIntCheck)
      skip = "--ptr-companion=check: the property is A-PTRINT";
    if (skip) {
      sea::out::Record rec("replay-original");
      rec.str("status", "skipped").str("reason", skip);
      rec.text = std::string("replay.original: skipped (") + skip + ")";
      gOut->emit(rec);
      gOut->flush();
      return Status::Ok;
    }
    sea::ProgramOp orig;
    for (auto p : originalModule->getOps<sea::ProgramOp>())
      if (p.getSymName() == program.getSymName())
        orig = p;
    if (!orig) {
      sea::diag::error("vc.replay-original-impossible",
                       "no program named '" + program.getSymName().str() +
                           "' in the input");
      return Status::Error;
    }
    Phase phase("replay-original");
    sea::OriginalReplay o =
        sea::replayOriginal(orig, program, replayModel, sem, ctx, addr0IsNull,
                            memhavocNull == MemhavocNull::Noop);
    std::optional<Location> origLoc =
        o.run.status == sea::RunStatus::MemoryError &&
                o.run.reachedStatus == sea::RunStatus::AssertFailed
            ? sea::reachedLocOf(o.run)
        : o.run.status == sea::RunStatus::AssertFailed ? sea::stopLocOf(o.run)
                                                       : std::nullopt;
    std::optional<Location> lowLoc = sea::stopLocOf(lowRun);
    auto locText = [](std::optional<Location> l) {
      std::string t = l ? sea::formatLoc(*l) : "";
      return t.empty() ? std::string("-") : t;
    };
    auto posText = [](std::optional<Location> l) {
      std::optional<FileLineColLoc> f = l ? sea::fileLocOf(*l) : std::nullopt;
      return f ? sea::fileLocText(*f) : std::string("-");
    };
    // The same assert: by the id tagAsserts gave it (before the clone).
    // Without ids on both sides (a pass rebuilt the branch that carried
    // it), by
    // its location text only when no other assert of the original shares
    // it and it is not empty: else the assert cannot be told apart.
    std::optional<uint64_t> origId =
        origLoc ? sea::assertIdOf(o.run) : std::nullopt;
    std::optional<uint64_t> lowId =
        lowLoc ? sea::assertIdOf(lowRun) : std::nullopt;
    bool match = false, ambiguous = false;
    if (origId && lowId) {
      match = *origId == *lowId;
    } else if (origLoc && lowLoc) {
      std::string text = locText(lowLoc);
      unsigned same = 0;
      orig.walk([&](sea::AssertOp a) { same += locText(a.getLoc()) == text; });
      ambiguous = text == "-" || same != 1;
      match = !ambiguous && locText(origLoc) == text;
    }
    // Not a verdict on the lowering: the interpreter cannot run the original
    // program on these inputs (ptr.to_int before placement, a pointer load
    // of nondet cells, a limit), or the run read an earlier memory version
    // (the in-place interpreter is right only if the program's Mem-SSA
    // no-clobber claim holds; the lowered program's replay validates it,
    // this one has no model of the original to compare with).
    const char *undetermined = nullptr;
    if (ambiguous)
      undetermined = "the failing assert has no id and its location is empty "
                     "or shared with another assert";
    else if (!match && o.unmapped)
      undetermined = "inputs the lowered program has no site or object for "
                     "read as 0 (unmapped)";
    else if (!match && o.run.status == sea::RunStatus::Error &&
             !sea::isMemorySafetyKind(o.run.errorKind))
      undetermined = "the original program cannot be run on these inputs";
    else if (!match && o.run.status == sea::RunStatus::StepLimit)
      undetermined = "the original program's run reached the step limit "
                     "(e.g. a sea.box.all with a large box: the "
                     "interpreter runs every index)";
    else if (!match && !o.run.earlierVersionLoads.empty())
      undetermined = "the original program loads an earlier memory version "
                     "(a Mem-SSA no-clobber claim the in-place interpreter "
                     "cannot check)";
    else if (!match && (!o.run.earlierVersionMemmoves.empty() ||
                        !o.run.earlierVersionIsModified.empty()))
      undetermined = "the original program reads an earlier memory version "
                     "(memmove source or is_modified: a Mem-SSA no-clobber "
                     "claim the in-place interpreter cannot check)";
    // the original's first failing assert is a claim over a box
    // (sea.box.all in its condition): the lowered program checks each
    // claim at one index (shared by --merge-witnesses), the original
    // evaluates it whole and may fail it first, on the same inputs, while
    // the lowered program goes on to fail a later claim. That run is a
    // counterexample of the original too, of another assert
    // (docs/design/WitnessMerge.md, "Which assert fails"). Any other
    // mismatch stays a mismatch (a lowering bug's signal)
    bool otherAssert = false;
    if (!match && !undetermined && origId &&
        o.run.status == sea::RunStatus::AssertFailed && !o.run.deferredCount) {
      sea::AssertOp failed;
      orig.walk([&](sea::AssertOp a) {
        if (auto id = a->getAttrOfType<IntegerAttr>(sea::kAssertIdAttr);
            id && uint64_t(id.getInt()) == *origId)
          failed = a;
      });
      if (failed) {
        SmallVector<Value> work{failed.getCond()};
        llvm::DenseSet<Value> seen{failed.getCond()};
        while (!work.empty() && !otherAssert) {
          Operation *d = work.pop_back_val().getDefiningOp();
          if (!d)
            continue;
          if (isa<sea::BoxAllOp>(d)) {
            otherAssert = true;
            break;
          }
          for (Value v : d->getOperands())
            if (seen.insert(v).second)
              work.push_back(v);
        }
      }
    }
    const char *matchText = match          ? "yes"
                            : undetermined ? "undetermined"
                            : otherAssert  ? "other-assert"
                                           : "no";
    SEA_PHASE_END(phase)
        .kv("status", sea::stringifyRunStatus(o.run.status))
        .kv("match", matchText);
    {
      sea::out::Record rec("replay-original");
      rec.str("status", sea::stringifyRunStatus(o.run.status))
          .str("at", posText(origLoc))
          .str("match", matchText)
          .num("nondets", o.nondets)
          .num("cells", o.cells)
          .num("defaulted", o.defaulted)
          .num("unmapped", o.unmapped);
      raw_string_ostream os(rec.text);
      os << "replay.original: status=" << sea::stringifyRunStatus(o.run.status)
         << " at=" << posText(origLoc) << " match=" << matchText
         << " nondets=" << o.nondets << " cells=" << o.cells
         << " defaulted=" << o.defaulted << " unmapped=" << o.unmapped;
      // the first false index of a sea.box.all of the original (its
      // claim over the whole box; docs/design/BoxAll.md)
      if (o.run.boxAllFalse) {
        std::string idx = sea::boxAllFalseText(o.run);
        os << " box-all-false=" << idx;
        rec.str("box_all_false", idx);
      }
      if (!o.run.earlierVersionLoads.empty()) {
        os << " earlier-version-loads=" << o.run.earlierVersionLoads.size();
        rec.num("earlier_version_loads", o.run.earlierVersionLoads.size());
      }
      if (!o.run.earlierVersionMemmoves.empty()) {
        os << " earlier-version-memmoves="
           << o.run.earlierVersionMemmoves.size();
        rec.num("earlier_version_memmoves",
                o.run.earlierVersionMemmoves.size());
      }
      if (!o.run.earlierVersionIsModified.empty()) {
        os << " earlier-version-is-modified="
           << o.run.earlierVersionIsModified.size();
        rec.num("earlier_version_is_modified",
                o.run.earlierVersionIsModified.size());
      }
      // the context of the original's failing assert: the lowered
      // program has none (an unrolled copy's block context does not
      // survive the lowering)
      if (o.run.status == sea::RunStatus::AssertFailed &&
          !o.run.assertCtx.empty()) {
        std::string c = sea::ctxText(o.run.assertCtx);
        os << "\nreplay.original: assert-ctx: " << c;
        rec.str("assert_ctx", c);
      }
      if (!match) {
        auto withId = [&](std::optional<Location> l,
                          std::optional<uint64_t> id) {
          return locText(l) + (id ? " assert=" + std::to_string(*id) : "");
        };
        os << "\nreplay.original: expected: " << withId(lowLoc, lowId)
           << "\nreplay.original: got: " << withId(origLoc, origId);
        rec.str("expected", withId(lowLoc, lowId))
            .str("got", withId(origLoc, origId));
        if (!o.run.message.empty()) {
          os << "\nreplay.original: message: " << o.run.message;
          rec.str("message", o.run.message);
        }
      }
      gOut->emit(rec);
    }
    {
      // the assumptions the replay used: BRUNCH_STAT <key>-uses
      sea::assume::Ledger used;
      used.useRun(o.run);
      sea::stats::Report r(sea::stats::Brunch::Parts);
      used.report(r);
      r.printEach(vout(), brunchStats);
    }
    gOut->flush();
    if (match || otherAssert)
      return Status::Ok;
    if (undetermined) {
      sea::diag::warn("vc.replay-original-undetermined",
                      Twine("sat, but the replay on the original program "
                            "decides nothing: ") +
                          undetermined +
                          (o.run.message.empty() ? "" : ": " + o.run.message));
      return Status::Ok;
    }
    if (o.run.deferredCount) {
      sea::diag::error(
          "vc.replay-original-memory-error",
          "sat, but the original program makes a memory-safety violation on "
          "the model's inputs (" +
              o.run.deferredMessage +
              ") and then does not fail the same assertion: placement "
              "defines what the program does not; the answer is "
              "inconclusive and the program has a memory-safety error",
          o.run.deferredAt ? std::optional<Location>(o.run.deferredAt->getLoc())
                           : std::nullopt);
      return Status::PremiseBroken;
    }
    sea::diag::error(
        "vc.replay-original-mismatch",
        "sat, and the lowered program's replay confirms it, but the original "
        "program on the same inputs ends " +
            sea::stringifyRunStatus(o.run.status) + " at " + locText(origLoc) +
            ", not at the failing assertion " + locText(lowLoc) +
            ": the lowering changed what the program does (a bug in a pass, "
            "or a program whose behavior depends on where placement puts "
            "its objects, such as a pointer compare across objects)");
    return Status::OriginalMismatch;
  };
  unsigned vcRuns = 0; // vc.phase run=
  // one encoding and solver run in a mode (RunMode.h); runToEnd below makes
  // its retries
  auto runVc = [&](const RunMode &mode) -> RunOutcome {
    const bool inb = mode.premises;
    const bool strideOn = mode.stride;
    const bool pickRun = mode.kind == RunKind::SplitPick;
    const bool consistencyRun =
        mode.kind == RunKind::ConsWith || mode.kind == RunKind::ConsWithout;
    auto fail = [](const Twine &msg) -> RunOutcome {
      return sea::vcrun::statusOf(::fail(msg));
    };
    checkIrUnchanged("before a VC run");
    ++vcRuns;
    // vc-time: this run's (a retry or a split part starts from zero)
    sea::Stopwatch vcClock;
    // the phases of vc-time (--seam-stats: vc.<phase>-time, in lap order).
    // Each name is lapped at most once per run (the three solver-term laps
    // are exclusive branches): the group would merge a repeated name into
    // one line, where a list of laps printed it twice.
    sea::TimerGroup vcLaps("vc", vcClock.startTime());
    auto lap = [&](const char *name) {
      assert(!vcLaps.find(name) && "a vc lap name used twice in one run");
      vcLaps.lap(name);
    };
    expr::ExprFactory efac;
    sea::ValueNames names(program);
    expr::SeaMOptions seamOpts;
    seamOpts.assumePremises = inb;
    seamOpts.expandUnknownRow = seamRowExpand;
    seamOpts.groupSameValueRow = seamRowGroup;
    seamOpts.shadowIndex = seamShadowIndex;
    seamOpts.cancelNeg = seamCancelNeg;
    seamOpts.shadowKeyIn = seamShadowKeyIn;
    seamOpts.shadowKeyAligned = seamShadowKeyAligned;
    seamOpts.shadowKeyCopy = seamShadowKeyCopy;
    seamOpts.checkInbPremise = seamCheckInbPremise;
    // own reads with their loads' execution conditions: also for the
    // stride rule's model check (AckermannModel::strideBroken)
    seamOpts.trackOwnReads =
        narrowOffsets || ackOwn || ackStride || ackCellsPlan || ackArm;
    seamOpts.layoutDecide = seamLayout;
    seamOpts.pruneSize0 = seamPruneSize0;
    seamOpts.wideAccess = seamWide;
    seamOpts.strideRule = seamStride;
    seamOpts.arm = seamArm;
    seamOpts.pullIteIndex = seamPullIndex;
    seamOpts.resolveIteNodes = seamResolveIteNodes;
    seamOpts.pullConcatIte = seamPullConcat;
    seamOpts.congruence = seamCongruence;
    seamOpts.wideIteOpenLeaves = seamWideIteOpen;
    seamOpts.leafSplit = seamLeafSplit;
    seamOpts.leafSplitPartial = seamLeafSplitPartial;
    seamOpts.maxOffsetLeaves = seamOffsetLeaves;
    seamOpts.storeMap = seamStoreMap;
    seamOpts.simplify = simplify;
    seamOpts.flatArrays = simplifyArrays;
    seamOpts.plantBug = plantBug;
    seamOpts.maxRuleCalls = seamRuleLimit;
    // the sea op of each arithmetic node and select (--arith-stats,
    // --ack-dump-pairs; sea/VC/Origins.h), followed through the stages
    // below; declared before sem, which holds it
    sea::ExprOrigins origins;
    const bool originsOn = arithStats || !ackDumpPairs.empty();
    sea::SeaOpSem sem(efac, names, nativeMulOverflow, seam, &seamOpts);
    if (originsOn)
      sem.setOrigins(&origins);
    // --mem-trace / budgets: this run's factory and rewriter, until the end
    // of the run (declared after efac and sem: detached before they go)
    struct WatchRun {
      WatchRun(expr::ExprFactory &efac, sea::SeaOpSem &sem) {
        if (!gMemWatch)
          return;
        expr::SeaMRewriter *rw = sem.seamRewriter();
        gMemWatch->attach(efac,
                          sem.seamStats() ? sea::MemWatch::StatsFn([&sem] {
                            return sem.seamStatsTotal();
                          })
                                          : nullptr,
                          rw ? &rw->cache() : nullptr);
      }
      ~WatchRun() {
        if (gMemWatch)
          gMemWatch->detach();
      }
    } watchRun(efac, sem);
    sem.setAddressMode(addressMode);
    sem.setFpMathUf(fpMath == FpMath::Uf);
    sem.setUfCalls(program
                       .walk([](sea::CallOp c) {
                         return sea::ufCallee(c) ? WalkResult::interrupt()
                                                 : WalkResult::advance();
                       })
                       .wasInterrupted());
    sem.setPtrCompanion(mode.companion != CompanionMode::Off,
                        mode.companion == CompanionMode::Assume,
                        mode.companion == CompanionMode::Check);
    sem.setLambdaMemory(lambdaMem);
    // --mem=lambda: SeaHorn's per-write simplification (docs/design/Lambda.md):
    // one z3 context and simplifier cache for the VC, `:rewriter.flat false`;
    // every value written to a register, memories coerced back to functions
    struct LambdaStats {
      uint64_t writes = 0, memory = 0, scalar = 0, skipped = 0;
      // the per-write simplifications; the final one of the query
      sea::Timer simplify{"lambda.simplify"},
          finalSimplify{"lambda.final-simplify"};
      /// `<prefix>writes`, the simplifications by kind, their time; with
      /// \p final also the time of the final simplification; \p fpKept:
      /// the simplifications whose result had an FP subterm (kept as written)
      void report(sea::stats::Report &r, StringRef prefix, bool final,
                  uint64_t fpKept) const {
        r.line((prefix + "writes").str()).value(writes);
        r.line((prefix + "simplify.memory").str()).value(memory);
        r.line((prefix + "simplify.scalar").str()).value(scalar);
        r.line((prefix + "simplify.skipped").str()).value(skipped);
        r.line((prefix + "simplify.fp-kept").str()).value(fpKept);
        r.line((prefix + "simplify-time").str()).seconds(simplify.seconds());
        if (final)
          r.line((prefix + "final-simplify-time").str())
              .seconds(finalSimplify.seconds());
      }
    } lstats;
    std::unique_ptr<sea::EZ3> lz3;
    std::unique_ptr<sea::ZSimplifier<sea::EZ3>> lsimp;
    if (lambdaMem && lambdaSimplify == LambdaSimplify::Z3) {
      lz3 = std::make_unique<sea::EZ3>(efac);
      lsimp = std::make_unique<sea::ZSimplifier<sea::EZ3>>(*lz3);
      lsimp->params().set("ctrl_c", true);
      lsimp->params().set(":rewriter.flat", false);
    }
    // the trail of this run; its terms are dropped before efac
    struct TrailRun {
      expr::RewriteTrail *t;
      sea::SeaOpSem &sem;
      ~TrailRun() {
        if (!t)
          return;
        const expr::RewriteStats *st = sem.seamStats();
        t->endRun(st ? st->ruleCalls : 0, st ? st->cacheHits : 0);
      }
    } trailRun{trailOn ? &trail : nullptr, sem};
    if (trailOn) {
      trail.beginRun(inb);
      sem.setTrail(&trail);
    }
    sea::SymStore store(efac);
    expr::ExprVector side;
    sea::OpSemContext ctx(store, side);
    if (lambdaMem)
      ctx.writeHook = [&](expr::Expr reg, expr::Expr val) -> expr::Expr {
        ++lstats.writes;
        const bool mem = sea::SeaOpSem::isMemoryReg(reg);
        // a joined memory is one lambda before it is simplified (SeaHorn:
        // bind::lite at the phi, then write simplifies)
        if (mem && expr::isOpX<expr::ITE>(val))
          if (expr::Expr f = sem.coerceMemory(val, reg))
            val = f;
        if (lsimp) {
          unsigned k = std::max(1u, (unsigned)lambdaSimplifyEvery);
          if ((lstats.writes - 1) % k == 0) {
            {
              sea::TimeScope ts(lstats.simplify);
              val = lsimp->simplify(val);
            }
            ++(mem ? lstats.memory : lstats.scalar);
          } else {
            ++lstats.skipped;
          }
        }
        // well-scoped terms (Lambda.md): no free bound variable in a
        // written value
        if (lambdaCheckScopes && sea::SeaOpSem::hasFreeBoundVar(val)) {
          std::ostringstream os;
          os << *reg;
          sea::diag::error("vc.lambda-free-bvar",
                           "a value written to " + os.str() +
                               " has a free bound variable (write " +
                               std::to_string(lstats.writes) + ")");
        }
        if (mem) {
          expr::Expr f = sem.coerceMemory(val, reg);
          if (!f) {
            sea::diag::error("vc.lambda-unexpected",
                             "a memory value has no functional form");
            return val;
          }
          val = f;
        }
        return val;
      };
    // case splitting: the run's levels (--split / --split-leaves), or the
    // candidates of --split-auto's pick run (ite-valued addresses)
    std::unique_ptr<sea::SplitRun> splitRun;
    std::unique_ptr<sea::SplitCensus> census;
    if (pickRun) {
      // the Boolean candidates only for --split-candidates (--split-auto's
      // pick run installs no guard hook)
      census = std::make_unique<sea::SplitCensus>(splitCandidatesOpt);
      census->install(sem, ctx);
    } else if (!splitTargets.empty()) {
      splitRun = std::make_unique<sea::SplitRun>(splitTargets, splitPrefix,
                                                 splitMaxPaths);
      splitRun->install(sem, ctx);
      if (splitPlant == "drop-case")
        splitRun->setPlant(sea::SplitRun::Plant::DropCase);
      else if (splitPlant == "wrong-value")
        splitRun->setPlant(sea::SplitRun::Plant::WrongValue);
    }
    // --ite-stats: after the hooks above (it chains to them)
    std::unique_ptr<sea::IteCensus> iteCensus;
    if (iteStats && !iteStatsDone) {
      iteCensus = std::make_unique<sea::IteCensus>(program);
      iteCensus->install(sem, ctx);
    }
    sea::VCGen vcgen(sem, joinEncoding);
    vcgen.setReach(reach);
    vcgen.setJoinCases(vcJoinCases, {vcCasesReorder, vcCasesDropDefault});
    lap("setup");
    Phase encodePhase("encode", vcRuns);
    std::optional<EncodeMeter> meter;
    if (logPhase.on(sea::log::Flow) || memLimit || gMemWatch) {
      meter.emplace(efac, vcRuns);
      vcgen.setProgress(
          [&meter](const sea::EncodeProgress &p) { (*meter)(p); });
    }
    if (failed(vcgen.genVc(program, ctx)))
      return Status::Error;
    lap("encode");
    if (splitRun) {
      if (!splitRun->failure().empty()) {
        sea::diag::error(splitRun->unstable() ? "vc.split-unstable"
                                              : "vc.split-target",
                         "cannot split: " + splitRun->failure());
        return Status::Error;
      }
      splitPart.levels.clear();
      for (const sea::SplitLevel &l : splitRun->levels()) {
        splitPart.levels.emplace_back(l.cases.size(), l.chosen);
        if (l.cases.size() < 2)
          sea::diag::warn("vc.split-trivial",
                          splitTargets[l.target].name +
                              ": one case only (its ite tree has a single "
                              "distinct leaf); no split at this level");
      }
      splitPart.choice = splitRun->choiceText();
      splitPart.leafStructural = splitRun->leafStructural();
      if (splitRun->levels().empty())
        sea::diag::warn("vc.split-unmet",
                        "no split target was met by the encoding (each is "
                        "in a block no path reaches): the part is the "
                        "whole VC");
    }
    if (iteCensus) {
      printIteStats(*iteCensus, program, queryOut() && !gOut->jsonl());
      iteStatsDone = true;
    }
    SEA_PHASE_END(encodePhase)
        .kv("nodes-made", efac.nodesMade())
        .kv("sides", side.size())
        .kv("guarantees", ctx.guarantees().size());
    // the final normalization pass: every side condition
    // and guarantee, then the query, with the cache of the load and store
    // rewriting
    std::optional<Phase> simplifyPhase;
    if (sem.simplifies())
      simplifyPhase.emplace("simplify");
    // --rewrite-log: the input is the query as built without the pass
    // (docs/design/RewriteLog.md, "The log unit")
    std::unique_ptr<expr::arena::RewriteLog> rwLog;
    std::function<void(sea::stats::Report &)> rwLogLines, fixpointLines,
        ackReductionLines;
    // --simplify-ackermann: its table rebuilds the arrays on a model
    std::unique_ptr<expr::flatarr::AckermannReduction> ackReduction;
    expr::Expr rwRawQuery;
    expr::ExprVector rwRawSides, rwRawProps;
    // the rewriter's listener never outlives the log (an early return
    // destroys the guard before rwLog)
    llvm::scope_exit rwLogDetach([&] {
      if (rwLog && sem.seamRewriter())
        sem.seamRewriter()->stats().listener = nullptr;
    });
    if (!rewriteLog.empty()) {
      if (vcRuns > 1 || !sem.simplifies() || !sem.seamRewriter()) {
        sea::diag::error("vc.rewrite-log-runs",
                         "--rewrite-log: one VC run with --simplify per "
                         "process (this one makes another)");
        return Status::Error;
      }
      if (sem.seamRewriter()->cache().size()) {
        sea::diag::error("vc.rewrite-log-cache",
                         "--rewrite-log: the rewriter's cache is not empty "
                         "before the final pass (a cached result would not "
                         "be in the log)");
        return Status::Error;
      }
      rwRawQuery = sea::mkQuery(ctx);
      rwLog = std::make_unique<expr::arena::RewriteLog>(efac);
      rwLog->setArrays(rewriteLogArrays);
      std::string err;
      if (!rwLog->start({rwRawQuery}, rewriteLog, err)) {
        sea::diag::error("vc.rewrite-log", "--rewrite-log: " + err);
        return Status::Error;
      }
      rwRawSides.assign(side.begin(), side.end());
      rwRawProps.assign(ctx.guarantees().begin(), ctx.guarantees().end());
      sem.seamRewriter()->stats().listener = rwLog.get();
    }
    if (sem.simplifies()) {
      sem.setTrailContext("side");
      for (expr::Expr &e : side)
        e = sem.simplify(e);
      for (expr::Expr &e : ctx.guarantees())
        e = sem.simplify(e);
    }
    lap("simplify-sides");
    // the safety goal is decided before the solver (vc.goal-constant):
    // no guarantee is left (cause no-assert: no assert in a block a path
    // reaches), or each one is true by identity as encoded, after
    // --simplify when on (cause folded: the lowering's folds, which may
    // use the program's facts, or an identity such as x == x). The solver
    // then decides nothing; whether the answer is the intended claim is
    // the user's to check. Not under --reach, whose queries are about the
    // targets.
    const char *goalConstant = reach ? nullptr : sea::goalConstantCause(ctx);
    // the memory values may hold store-maps, which no solver knows: the
    // query goes through the boundary (StoreMap.hh)
    expr::Expr query = reach ? sea::mkReachQuery(ctx) : sea::mkQuery(ctx);
    // the consistency query of axiom instances: the side conditions without
    // the negated property, and without the instances (Without)
    if (consistencyRun) {
      const auto &ax = sem.axiomSidePositions();
      std::set<size_t> skip;
      if (mode.kind == RunKind::ConsWithout)
        skip.insert(ax.begin(), ax.end());
      expr::ExprVector kept;
      for (size_t x = 0; x < side.size(); ++x)
        if (!skip.count(x))
          kept.push_back(side[x]);
      // the program's own branch, the one with the instances: every
      // obligation selector false (kLemmaSelectorAttr; an obligation
      // branch has no instance and would make the query sat)
      program.walk([&](sea::NondetOp nd) {
        if (nd->hasAttr(sea::kLemmaSelectorAttr))
          kept.push_back(expr::op::boolop::lneg(
              sem.toBool(sem.lookup(nd.getResult(), ctx))));
      });
      query = expr::op::boolop::land(kept, efac);
    }
    // the part's condition (case splitting): VC[t := value] /\ condition
    if (splitRun)
      if (expr::Expr c = splitRun->partCondition(efac))
        query = expr::op::boolop::land(query, c);
    if (reach && reachPlant == "skip-assumes") {
      const auto &ap = sem.assumeSidePositions();
      std::set<size_t> skip(ap.begin(), ap.end());
      expr::ExprVector kept;
      for (size_t x = 0; x < side.size(); ++x)
        if (!skip.count(x))
          kept.push_back(side[x]);
      query = expr::op::boolop::land(kept, efac);
    }
    if (reach && reachPlant == "block-last" && !reachTargets.empty())
      if (Block *b = reachTargets.back().op->getBlock()->getSinglePredecessor())
        if (expr::Expr g = vcgen.guard(b))
          query = expr::mk<expr::AND>(query, expr::op::boolop::lneg(g));
    if (lambdaMem && lambdaFinalSimplify) {
      // the context's teardown is not counted
      lstats.finalSimplify.start();
      sea::EZ3 fz3(efac);
      query = sea::z3_simplify(fz3, query);
      lstats.finalSimplify.stop();
    }
    // names are checked on the query as encoded too: a constant the
    // normalization removes (x - x, x ^ x) still has its value evaluated on
    // replay, so a clash among those must not go unseen
    // also the boundary's name-clash guard (PtrSort): erasure maps a ptr(w)
    // constant to a bv(w) constant of the same name, so two distinct constants
    // with one name before erasure could become one term after it
    std::string clash;
    bool reservedName = false;
    if (failed(sea::verifyUniqueNames(query, clash, &reservedName))) {
      if (reservedName) {
        sea::diag::error(
            "vc.reserved-name",
            "a VC constant is named '" + clash +
                "': the prefix fn. is reserved for uninterpreted functions "
                "(docs/design/UninterpretedFunctions.md, D6); the VC makes "
                "every constant name, so this is a bug in the naming");
        return Status::Error;
      }
      sea::diag::error("vc.ptr-erase-name-clash",
                       "two distinct VC constants are both named '" + clash +
                           "' (after the pointer sort is erased they would "
                           "be one constant)");
      return Status::Error;
    }
    lap("mkquery");
    if (rwLog) {
      // the assembly of the query (docs/design/RewriteLog.md, "The query
      // assembly"): mkQuery's folds relate it to the plain conjunction
      // and(sides, not(and(guarantees))), which is congruent over the raw
      // and the rewritten parts
      auto plain = [&](const expr::ExprVector &sides,
                       const expr::ExprVector &props) {
        auto conj = [&](const expr::ExprVector &v) {
          return v.empty() ? expr::mk<expr::TRUE>(efac)
                           : efac.mkNary(expr::op::AND(), v.begin(), v.end());
        };
        expr::ExprVector all(sides);
        all.push_back(expr::mk<expr::NEG>(conj(props)));
        return conj(all);
      };
      const char *cls = expr::arena::rewriteRuleClass("vc.query-fold");
      rwLog->relate(rwRawQuery, plain(rwRawSides, rwRawProps), "vc.query-fold",
                    cls);
      rwLog->relate(plain(side, expr::ExprVector(ctx.guarantees().begin(),
                                                 ctx.guarantees().end())),
                    query, "vc.query-fold", cls);
    }
    sem.setTrailContext("query");
    query = sem.simplify(query);
    lap("simplify-query");
    // the simplifier's output: --simplify-fixpoint-check checks it, not the
    // Ackermann reduction's (whose lemmas the rules would normalize)
    const expr::Expr simplifiedQuery = query;
    // --simplify-ackermann: the base arrays replaced by their reads
    // (docs/design/ArrayAckermann.md), the last step of the log
    if (simplifyAckermann) {
      Phase ackRedPhase("ackermann-reduction");
      ackReduction = std::make_unique<expr::flatarr::AckermannReduction>(efac);
      expr::Expr reduced = ackReduction->reduce(query);
      std::string clash;
      if (failed(sea::verifyUniqueNames(reduced, clash))) {
        sea::diag::error("vc.ack-reduction-name-clash",
                         "--simplify-ackermann: a fresh constant's name '" +
                             clash + "' is taken");
        return Status::Error;
      }
      const auto &st = ackReduction->stats();
      if (st.arrays != st.reduced)
        sea::diag::warn(
            "vc.ack-reduction-kept",
            "--simplify-ackermann: " + std::to_string(st.arrays - st.reduced) +
                " array(s) kept (used other than by a read, a "
                "sort not taken, or under a binder): the query "
                "is not array-free");
      if (rwLog && reduced != query) {
        std::vector<expr::arena::RewriteLog::AckRead> reads;
        expr::ExprVector arrays;
        for (const auto &arr : ackReduction->arrays()) {
          arrays.push_back(arr.array);
          for (const auto &r : arr.reads)
            reads.push_back({r.select, arr.cells[r.cell].value, r.index});
        }
        std::string err;
        if (!rwLog->ackermann(query, reduced, ackReduction->body(), arrays,
                              reads, ackReduction->lemmas(), err)) {
          sea::diag::error("vc.rewrite-log", "--rewrite-log: " + err);
          return Status::Error;
        }
      }
      query = reduced;
      ackReductionLines = [st](sea::stats::Report &r) {
        r.line("ackred.arrays").value(st.arrays);
        r.line("ackred.reduced").value(st.reduced);
        r.line("ackred.kept")
            .value(st.keptUse + st.keptSort + st.keptBinder)
            .kv("use", st.keptUse)
            .kv("sort", st.keptSort)
            .kv("binder", st.keptBinder);
        r.line("ackred.selects").value(st.selects);
        r.line("ackred.cells").value(st.cells);
        r.line("ackred.shared").value(st.shared);
        r.line("ackred.nested").value(st.nested);
        r.line("ackred.pairs").value(st.pairs);
        r.line("ackred.distinct").value(st.distinct);
        r.line("ackred.lemmas").value(st.lemmas);
        r.line("ackred.max-cells").value(st.maxCells);
        r.line("ackred.max-lemmas").value(st.maxLemmas);
      };
      lap("ackermann-reduction");
    }
    if (rwLog) {
      sem.seamRewriter()->stats().listener = nullptr;
      const expr::arena::RewriteLogStats &st = rwLog->stats();
      // refused before finish(): no file is written
      if (st.nested) {
        sea::diag::error("vc.rewrite-log-nested",
                         "--rewrite-log: rule calls inside a rule call (" +
                             std::to_string(st.nested) +
                             "): their cached results are not in the log");
        return Status::Error;
      }
      std::string err;
      if (!rwLog->finish({query}, err)) {
        sea::diag::error("vc.rewrite-log", "--rewrite-log: " + err);
        return Status::Error;
      }
      rwLogLines = [st](sea::stats::Report &r) {
        r.line("rwlog.firings").value(st.firings);
        r.line("rwlog.steps").value(st.steps);
        r.line("rwlog.unclassed").value(st.unclassed);
        r.line("rwlog.copies").value(st.copies);
        r.line("rwlog.input-nodes").value(st.inputNodes);
        r.line("rwlog.defined").value(st.defined);
      };
      rwLog.reset();
    }
    // a second pass over the simplified query with a fresh rewriter: a
    // fixpoint fires no rule and changes nothing
    if (simplifyFixpointCheck && sem.simplifies() && sem.seamRewriter()) {
      expr::SeaMRewriter again(efac, sem.baseRegistry(),
                               sem.seamRewriter()->rules().options());
      const bool same = again.simplify(simplifiedQuery) == simplifiedQuery;
      const expr::RewriteStats &as = again.stats();
      std::string fired;
      // the second pass's counters: a counter can count a test that
      // changed nothing (bv.ac.mul), so these are not firings
      for (const auto &[name, k] : as.rules) {
        if (k == 0)
          continue;
        fired += (fired.empty() ? "" : " ") + std::string(name) + "=" +
                 std::to_string(k);
      }
      fixpointLines = [same, n = as.rulesFired, fired](sea::stats::Report &r) {
        r.line("simplify.fixpoint").value(same ? "yes" : "no");
        r.line("simplify.fixpoint-firings").value(n);
        r.line("simplify.fixpoint-counters").value(fired);
      };
    }
    // the origins of the simplified terms: the rewriter caches every term
    // with its normal form (simplify is on)
    if (originsOn && sem.simplifies() && sem.seamRewriter()) {
      const expr::RewriteCache &cache = sem.seamRewriter()->cache();
      origins = origins.through([&](const expr::Expr &n) {
        expr::Expr r = n;
        for (unsigned hop = 0; hop < 16; ++hop) {
          const expr::Expr *f = cache.find(r, 0);
          if (!f || f->get() == r.get())
            break;
          r = *f;
        }
        return r;
      });
    }
    // --vc-fold-top-eqs: the top-level facts substituted
    // (docs/design/FoldTopEqs.md)
    std::optional<sea::FoldTopEqsStats> foldTopEqsStats;
    // its second step, after the Ackermann lowering; the model trail
    sea::TopConstEliminator trailElim;
    if (foldTopEqs) {
      if (!sem.simplifies())
        return fail("--vc-fold-top-eqs needs --simplify (on under --seam): "
                    "the substituted query is simplified again");
      sem.setTrailContext("fold-top-eqs");
      if (foldNoBaseSkip)
        sea::diag::warn("vc.fold-top-eqs-no-base-skip",
                        "--x-fold-top-eqs-no-base-skip (testing only): the "
                        "fold also substitutes facts whose term mentions an "
                        "object");
      sea::TopEqFolder folder([&](expr::Expr e) { return sem.simplify(e); },
                              vcFoldConcatIte, /*maxRounds=*/64,
                              /*baseSkip=*/!foldNoBaseSkip);
      query = folder.fold(query);
      if (originsOn)
        origins = origins.through(
            [&](const expr::Expr &n) { return folder.image(n); });
      foldTopEqsStats = folder.stats();
      if (foldTopEqsStats->roundCap)
        sea::diag::warn("vc.fold-top-eqs-rounds",
                        "--vc-fold-top-eqs: stopped at its round bound, "
                        "before a fixpoint (exact; facts may be left)");
      lap("fold-top-eqs");
    }
    // the unknown hint counts its open alias questions (only then: a DAG
    // walk after the solver); a reference, the nodes are hash-consed
    expr::Expr hintQuery;
    if (!splitOn && !pickRun && !reach && sem.seamRewriter())
      hintQuery = query;
    if (simplifyPhase)
      SEA_PHASE_END(*simplifyPhase).kv("nodes-made", efac.nodesMade());
    // census (PtrSort S4): the loaded pointers no rule resolved, by what the
    // PTR_FROM_BITS holds (select: an undecided read; concat: a split load;
    // wselect / ite / other), before the boundary
    std::map<std::string, uint64_t> fromBitsLeft, aliasOpen;
    // the same-object alias questions overlap() reduced to offset
    // compares (Rules::aliasReduced), in their normal forms: the census
    // looks for those (a reduced term is normalized further after it is
    // recorded; one that normalizes to a constant was decided). The
    // rewriter's counters and trail are left as they were.
    std::unordered_set<expr::ENode *> sameObjectOpen;
    std::vector<expr::Expr> sameObjectKeep;
    uint64_t sameObjectReduced = 0;
    // the kind of an alias question by its leaf pairs (Rules::eqPairs: an
    // ite pointer is its leaves, not one pointer without a view): every pair
    // by what the views of its two pointers say; the question is the least
    // decided kind among its pairs (diff-object first: A-SEP decides such a
    // pair at an access, so one left open is the census's alarm), and
    // `many-leaves` when it has more pairs than the decisions look at
    std::map<std::string, uint64_t> aliasOpenPairs, memOpOpen;
    auto aliasKind = [&](const expr::Expr &p, const expr::Expr &q,
                         std::map<std::string, uint64_t> &pairs) {
      const auto &R = sem.seamRewriter()->rules();
      llvm::SmallVector<std::pair<expr::Expr, expr::Expr>, 8> lp;
      if (!R.eqPairs(p, q, lp, R.options().maxDecideLeaves))
        return "many-leaves";
      static const char *order[] = {"diff-object", "one-unknown",
                                    "both-unknown", "same-object"};
      unsigned worst = 3;
      for (const auto &[a, b] : lp) {
        auto va = R.view(a), vb = R.view(b);
        unsigned k = va && vb   ? (va->base == vb->base ? 3 : 0)
                     : va || vb ? 1
                                : 2;
        ++pairs[order[k]];
        ++pairs["all"];
        worst = std::min(worst, k);
      }
      return order[worst];
    };
    // the open in-tests of memory-operation reads (Rules::memOpOpen: one per
    // leaf pair, or one over whole ites), by their normal forms, each with
    // the kind of its read / destination pair
    std::unordered_map<expr::ENode *, expr::Expr> memOpOpenAt;
    std::vector<expr::Expr> memOpKeep;
    if (seamStats && sem.seamRewriter()) {
      auto &rw = *sem.seamRewriter();
      const expr::ExprSet red = rw.rules().aliasReduced();
      sameObjectReduced = red.size();
      expr::RewriteStats saved = rw.stats();
      rw.stats().trail = nullptr;
      for (const expr::Expr &t : red) {
        expr::Expr f = rw.simplify(t);
        if (!expr::isOpX<expr::TRUE>(f) && !expr::isOpX<expr::FALSE>(f)) {
          sameObjectKeep.push_back(f);
          sameObjectOpen.insert(f.get());
        }
      }
      for (const expr::Expr &t : rw.rules().memOpOpen()) {
        expr::Expr f = rw.simplify(t);
        if (!expr::isOpX<expr::TRUE>(f) && !expr::isOpX<expr::FALSE>(f)) {
          memOpKeep.push_back(f);
          memOpOpenAt.emplace(f.get(), t);
        }
      }
      rw.stats() = saved;
    }
    // the companion arrays the query still reads (S6: a guard that did not
    // fold), counted vc.ptr-companion-arrays
    uint64_t companionArrays = 0;
    if (sem.ptrCompanion()) {
      std::unordered_set<expr::ENode *> seen;
      std::vector<expr::ENode *> stack{query.get()};
      while (!stack.empty()) {
        expr::ENode *n = stack.back();
        stack.pop_back();
        if (!seen.insert(n).second)
          continue;
        if (expr::bind::IsConst()(expr::Expr(n))) {
          std::ostringstream os;
          os << *expr::bind::fname(expr::bind::fname(expr::Expr(n)));
          if (llvm::StringRef(os.str()).starts_with("ptrc."))
            ++companionArrays;
          continue;
        }
        for (size_t i = 0; i < n->arity(); ++i)
          stack.push_back(n->arg(i));
      }
    }
    auto companionLines = [&](sea::stats::Report &r) {
      if (sem.ptrCompanion()) {
        r.line("vc.ptr-companion")
            .kv("loads", sem.companionLoads())
            .kv("stores", sem.companionStores())
            .kv("copies", sem.companionCopies())
            .kv("fresh", sem.companionFresh());
        r.line("vc.ptr-companion-arrays").value(companionArrays);
      }
      if (sem.companionAssumed())
        r.line("seam.ptrint")
            .value("assumed")
            .kv("loads", sem.companionAssumed());
      if (sem.ptrIntChecking())
        r.line("seam.ptrint")
            .value("checked")
            .kv("loads", sem.companionChecked());
    };
    // the VC's lines before the objects: BRUNCH_STAT for vc.ptr-mode,
    // vc.int-to-ptr and vc.ptr-from-int-opaque only
    // a written query of an unrolled program with cuts rests on the bound
    // (assume.unroll-bound): a comment line first, `; sea.assume
    // unroll-bound cuts=<m> bound=<k>`
    auto unrollBoundComment = [&](raw_ostream &os) {
      if (unrollCuts)
        os << "; sea.assume unroll-bound cuts=" << unrollCuts
           << " bound=" << unrollK
           << (unrollAtText.empty() ? "" : " at=" + unrollAtText) << "\n";
    };
    auto vcLines = [&](sea::stats::Report &r) {
      using sea::stats::Brunch;
      r.line("vc.ptr-mode")
          .value(addressMode ? "address" : "opaque")
          .brunch(Brunch::Value);
      r.line("vc.int-to-ptr").value(intToPtr).brunch(Brunch::Value);
      r.line("vc.ptr-from-int-opaque")
          .value(sem.ptrFromIntOpaque())
          .brunch(Brunch::Value);
      if (sinkAssumes)
        r.line("vc.sink-assumes").value(sunkAssumes);
      r.append(lowerStats);
      if (rwLogLines)
        rwLogLines(r);
      if (fixpointLines)
        fixpointLines(r);
      if (ackReductionLines)
        ackReductionLines(r);
      foldLines(r);
      if (goalConstant)
        r.line("vc.goal-constant")
            .value("true")
            .kv("cause", goalConstant)
            .brunch(Brunch::Parts);
      companionLines(r);
      if (vcgen.joinCases())
        vcgen.joinCases()->report(r);
    };
    // --split-auto's pick run: the open alias questions
    std::vector<expr::ENode *> openOverlaps;
    if (seamStats && sem.seam()) {
      std::unordered_set<expr::ENode *> seen;
      std::vector<expr::ENode *> stack{query.get()};
      while (!stack.empty()) {
        expr::ENode *n = stack.back();
        stack.pop_back();
        if (!seen.insert(n).second)
          continue;
        // an alias question the rewriter left open (IS_OVERLAP, D13), by
        // what is known of its two pointers (Rules::view)
        if (sameObjectOpen.count(n)) {
          ++aliasOpen["same-object"];
          ++aliasOpen["all"];
          if (pickRun)
            ++splitSameObjectOpen;
        }
        if (expr::isOpX<expr::IS_OVERLAP>(n) && sem.seamRewriter()) {
          ++aliasOpen[aliasKind(expr::Expr(n->arg(0)), expr::Expr(n->arg(2)),
                                aliasOpenPairs)];
          ++aliasOpen["all"];
          if (pickRun)
            openOverlaps.push_back(n);
        }
        if (auto it = memOpOpenAt.find(n); it != memOpOpenAt.end()) {
          // the recorded (idx - d) <u n: its pointer difference
          const expr::Expr diff = it->second->arg(0);
          if (!expr::isOpX<expr::PTR_DIFF>(diff)) {
            // an exact numeral difference has one base
            ++memOpOpen["same-object"];
          } else {
            std::map<std::string, uint64_t> ignored;
            ++memOpOpen[aliasKind(diff->arg(0), diff->arg(1), ignored)];
          }
          ++memOpOpen["all"];
        }
        if (expr::isOpX<expr::PTR_FROM_BITS>(n)) {
          auto kind = [](expr::ENode *a) -> const char * {
            return expr::isOpX<expr::SELECT>(a)           ? "select"
                   : expr::isOpX<expr::BCONCAT>(a)        ? "concat"
                   : expr::isOpX<expr::W_SELECT>(a)       ? "wselect"
                   : expr::isOpX<expr::ITE>(a)            ? "ite"
                   : expr::isOpX<expr::PTR_TO_BITS>(a)    ? "to-bits"
                   : expr::op::bv::isBvNum(expr::Expr(a)) ? "numeral"
                                                          : "other";
          };
          expr::ENode *a = n->arg(0);
          ++fromBitsLeft[kind(a)];
          // an ite: its leaves, by kind
          if (expr::isOpX<expr::ITE>(a)) {
            std::vector<expr::ENode *> lv{a};
            while (!lv.empty()) {
              expr::ENode *l = lv.back();
              lv.pop_back();
              if (expr::isOpX<expr::ITE>(l)) {
                lv.push_back(l->arg(1));
                lv.push_back(l->arg(2));
              } else {
                ++fromBitsLeft[std::string("ite-leaf.") + kind(l)];
              }
            }
          }
        }
        for (size_t i = 0; i < n->arity(); ++i)
          stack.push_back(n->arg(i));
      }
    }
    // --split-auto's pick run: each candidate (an ite-valued address) by
    // the open alias questions whose pointers contain its term; no solver
    // (sea/VC/Split.h, SplitCensus)
    if (pickRun) {
      census->attribute(sem, openOverlaps, splitMaxPaths);
      // --split-candidates: the array reads of the query at the solver
      // boundary (Ackermann pairs their indices), by the candidates in
      // their indices
      if (splitCandidatesOpt) {
        expr::Expr solverQuery = sem.solverTerm(query);
        if (!solverQuery)
          return Status::Error; // vc.memop-term-at-boundary
        splitReads = census->attributeReads(sem, solverQuery);
        splitArithNodes =
            census->attributeArith(sem, solverQuery, splitMaxPaths);
        splitMemopOpen = memOpOpen["all"];
      }
      sea::ValueNames vn(program);
      for (const sea::SplitAddrCandidate &a : census->addrs) {
        SplitCandidate c;
        c.value = a.value;
        c.name = vn.name(c.value).str();
        c.loc = sea::formatLoc(c.value.getLoc());
        c.open = a.open;
        c.leaves = a.cases.size();
        c.own = a.own;
        c.direct = a.direct;
        c.unknownLeaves = a.unknownLeaves;
        c.reads = a.reads;
        splitCandidates.push_back(std::move(c));
      }
      std::stable_sort(splitCandidates.begin(), splitCandidates.end(),
                       [](const SplitCandidate &a, const SplitCandidate &b) {
                         // ties (one unknown leaf behind several ites):
                         // the most leaves
                         return a.open != b.open ? a.open > b.open
                                                 : a.leaves > b.leaves;
                       });
      splitBoolRecorded = census->boolCands.size();
      // a candidate with the term of another is listed with it (same=), not
      // on its own (sea::SplitBoolCandidate::sameAs)
      std::vector<int> listedAt(census->boolCands.size(), -1);
      auto boolName = [&](const sea::SplitBoolCandidate &b) {
        return b.block ? vn.name(b.block).str() : vn.name(b.value).str();
      };
      for (size_t i = 0; i < census->boolCands.size(); ++i) {
        const sea::SplitBoolCandidate &b = census->boolCands[i];
        if (!b.open && !b.reads)
          continue;
        if (b.sameAs >= 0)
          continue;
        SplitBoolCandidate c;
        c.guard = b.block != nullptr;
        c.name = boolName(b);
        if (b.block) {
          // a block has no location: its first op's
          if (!b.block->empty())
            c.loc = sea::formatLoc(b.block->front().getLoc());
        } else {
          c.loc = sea::formatLoc(b.value.getLoc());
        }
        c.open = b.open;
        c.addrs = b.addrs;
        c.reads = b.reads;
        c.condReads = b.condReads;
        c.covers = b.covers;
        listedAt[i] = splitBoolCandidates.size();
        splitBoolCandidates.push_back(std::move(c));
      }
      for (const sea::SplitBoolCandidate &b : census->boolCands)
        if (b.sameAs >= 0 && listedAt[b.sameAs] >= 0)
          splitBoolCandidates[listedAt[b.sameAs]].same.push_back(boolName(b));
      // by the open questions; ties: in more address terms, then encoding
      // order. Without open questions (a heuristic for an Ackermann
      // residue): by the read indices, then those where it is a whole ite
      // condition, then the other candidates in its term (an and before its
      // conjuncts), then the address terms, then encoding order.
      std::stable_sort(
          splitBoolCandidates.begin(), splitBoolCandidates.end(),
          [](const SplitBoolCandidate &a, const SplitBoolCandidate &b) {
            if (a.open != b.open)
              return a.open > b.open;
            if (a.open == 0) {
              if (a.reads != b.reads)
                return a.reads > b.reads;
              if (a.condReads != b.condReads)
                return a.condReads > b.condReads;
              if (a.covers != b.covers)
                return a.covers > b.covers;
            }
            return a.addrs > b.addrs;
          });
      // the arithmetic they control: integer candidates (one part per
      // leaf), then the Boolean ones (one line per term, as above); by the
      // arithmetic nodes, then integers before Booleans, then (integers)
      // the other integer candidates computed from it, then the nodes with
      // its term itself in an operand, then more cases, then encoding order
      // (untuned)
      splitIntRecorded = census->ints.size();
      std::vector<int> intAt(census->ints.size(), -1);
      for (size_t i = 0; i < census->ints.size(); ++i) {
        const sea::SplitIntCandidate &n = census->ints[i];
        if (!n.arith || n.sameAs >= 0)
          continue;
        intAt[i] = splitArithCandidates.size();
        SplitArithCandidate c;
        c.name = vn.name(n.value).str();
        c.loc = sea::formatLoc(n.value.getLoc());
        c.target = "int";
        c.arith = n.arith;
        c.mul = n.arithMul;
        c.div = n.arithDiv;
        c.direct = n.arithDirect;
        c.cases = n.leaves;
        c.feeds = n.feeds;
        c.leavesCapped = n.leavesCapped;
        splitArithCandidates.push_back(std::move(c));
      }
      for (const sea::SplitIntCandidate &n : census->ints)
        if (n.sameAs >= 0 && intAt[n.sameAs] >= 0)
          splitArithCandidates[intAt[n.sameAs]].same.push_back(
              vn.name(n.value).str());
      {
        std::vector<int> arithAt(census->boolCands.size(), -1);
        for (size_t i = 0; i < census->boolCands.size(); ++i) {
          const sea::SplitBoolCandidate &b = census->boolCands[i];
          if (!b.arith || b.sameAs >= 0)
            continue;
          SplitArithCandidate c;
          c.name = boolName(b);
          if (b.block) {
            if (!b.block->empty())
              c.loc = sea::formatLoc(b.block->front().getLoc());
          } else {
            c.loc = sea::formatLoc(b.value.getLoc());
          }
          c.target = b.block ? "guard" : "value";
          c.arith = b.arith;
          c.mul = b.arithMul;
          c.div = b.arithDiv;
          c.cases = 2;
          arithAt[i] = splitArithCandidates.size();
          splitArithCandidates.push_back(std::move(c));
        }
        for (const sea::SplitBoolCandidate &b : census->boolCands)
          if (b.sameAs >= 0 && arithAt[b.sameAs] >= 0)
            splitArithCandidates[arithAt[b.sameAs]].same.push_back(boolName(b));
      }
      std::stable_sort(
          splitArithCandidates.begin(), splitArithCandidates.end(),
          [](const SplitArithCandidate &a, const SplitArithCandidate &b) {
            if (a.arith != b.arith)
              return a.arith > b.arith;
            const bool ai = a.target == "int", bi = b.target == "int";
            if (ai != bi)
              return ai;
            if (a.feeds != b.feeds)
              return a.feeds > b.feeds;
            if (a.direct != b.direct)
              return a.direct > b.direct;
            return a.cases > b.cases;
          });
      splitOpenAliases = openOverlaps.size();
      splitPickSeconds = vcClock.seconds();
      if (!splitCandidatesOpt)
        printStats([&](sea::stats::Report &r) {
          r.line("split.auto")
              .kv("open-aliases", openOverlaps.size())
              .kv("candidates", splitCandidates.size())
              .kv("vc-time", sea::secondsText(splitPickSeconds));
        });
      return Answer::None;
    }
    // the layout (obj.k = <numeral>: unconditional conjuncts of the query,
    // stated at the boundary, SeaOpSem::withLayoutFacts), for pairs that are
    // never equal and for alignment proofs of initial words
    std::unordered_map<expr::ENode *, expr::mpz_class> layoutValues;
    for (const expr::ObjectBase &o : vcgen.baseRegistry().objects()) {
      expr::mpz_class v = expr::op::bv::toMpz(sem.numeral(o.base));
      layoutValues.emplace(o.term.get(), v);
      // the readers (InitialWords, Ackermann) see the erased query: the bv
      // twin of the segment (PtrSort S2e; the eraser pins it)
      if (sem.seamRewriter())
        layoutValues.emplace(sem.seamRewriter()->rules().erase(o.term).get(),
                             v);
    }
    std::unique_ptr<expr::InitialWords> words;
    // the stride rule's record (--ack-stride; the plain boundary only: the
    // words path expands the nodes first and record nothing)
    expr::AccessOrigins accessOrigins;
    // --narrow-offsets: with the premises only (A-INB implies them; a run
    // without them, such as the out-of-object fallback, narrows nothing)
    const bool narrowOn = narrowOffsets && inb && sem.seamRewriter();
    // --ack-own: the same premises
    const bool ownOn = ackOwn && inb && sem.seamRewriter();
    // --ack-arm: the exact class needs no premise; the others A-INB (inb).
    // Not on the words path (it records no access origins)
    const bool armOn =
        ackArm && sem.seamRewriter() && seamWords == WordsMode::Off;
    // a pair may be dropped on A-INB + A-OWN (the model's own-broken)
    const bool ownDropOn = ownOn || (armOn && inb);
    // --ack-cells-plan: the same premises (A-INB, A-SEP); not on the words
    // path (it records no access origins)
    const bool cellsPlanOn = ackCellsPlan && inb && sem.seamRewriter() &&
                             seamWords == WordsMode::Off;
    if (seamWords != WordsMode::Off)
      words = std::make_unique<expr::InitialWords>(
          8,
          seamWords == WordsMode::All ? expr::InitialWords::Mode::All
                                      : expr::InitialWords::Mode::Auto,
          &layoutValues);
    // the origins follow the boundary along the structure it keeps
    expr::Expr preBoundary = originsOn ? query : expr::Expr();
    Phase solverTermPhase("solver-term");
    if (seamWords != WordsMode::Off) {
      if (!sem.seamRewriter())
        return fail("--seam-words needs --seam");
      std::string why;
      expr::Expr before = query;
      words->recordReads(wordsCheck);
      query = sem.seamRewriter()->solverTermWords(query, *words, why);
      if (!query)
        return fail("--seam-words: " + why);
      lap("solver-term");
      if (wordsCheck) {
        // the byte meaning (solverTerm) against the word query, given the
        // defining equations of the words read: unsat iff they agree on
        // every model of the bytes (no alignment premise: A_w is the packing
        // at every index read; SeaM-initial-words.md rev 3, point 6)
        expr::Expr bytesQ = sem.solverTerm(before);
        if (!bytesQ)
          return Status::Error;
        expr::ExprVector defs;
        for (const expr::InitialWords::Census &c : words->census()) {
          if (!c.chosen)
            continue;
          for (const expr::Expr &idx : words->wordIndices(c.array.get())) {
            unsigned n = expr::op::bv::width(expr::op::sort::arrayIndexTy(
                expr::op::bind::declaredSort(c.array)));
            expr::Expr cat;
            for (unsigned k = 0; k < words->wordBytes(); ++k) {
              expr::Expr at =
                  k ? expr::mk<expr::BADD>(
                          idx, expr::op::bv::bvnum(
                                   expr::mpz_class((unsigned long)k), n, efac))
                    : idx;
              expr::Expr b = expr::op::array::select(c.array, at);
              cat = cat ? expr::op::bv::concat(b, cat) : b;
            }
            defs.push_back(
                expr::mk<expr::EQ>(expr::op::array::select(c.word, idx), cat));
          }
        }
        defs.push_back(expr::mk<expr::XOR>(bytesQ, query));
        sea::solver::Limits wl;
        wl.timeoutMs = wordsCheckTimeout * 1000;
        wl.rlimit = wordsCheckRlimit;
        auto z = sea::solver::makeSolver(efac, Backend::Z3, wl);
        bool added = true;
        for (const expr::Expr &d : defs)
          added = added && z->add(d);
        sea::Stopwatch wwatch;
        auto r = added ? z->check() : sea::solver::SolverResult::UNKNOWN;
        const bool wRlimit = r == sea::solver::SolverResult::UNKNOWN &&
                             hitRlimit(*z, wordsCheckRlimit, wordsCheckTimeout,
                                       wwatch.seconds());
        const char *verdict = r == sea::solver::SolverResult::UNSAT ? "ok"
                              : r == sea::solver::SolverResult::SAT ? "failed"
                                                                    : "unknown";
        vout() << "words.check: " << verdict << " defs=" << defs.size() - 1
               << (wRlimit ? " reason=rlimit" : "") << "\n";
        if (r == sea::solver::SolverResult::SAT) {
          // localize: the first read whose decoding differs from its bytes
          // (the original read's index translated too: equal under defs)
          for (const auto &[orig, dec] : words->reads()) {
            expr::Expr bytesR = orig;
            if (expr::isOpX<expr::W_SELECT>(orig)) {
              expr::WideExpander wx;
              bytesR = wx.expand(orig);
            }
            // no limit
            auto z1 = sea::solver::makeSolver(efac, Backend::Z3);
            bool ok1 = true;
            for (size_t d = 0; d + 1 < defs.size(); ++d)
              ok1 = ok1 && z1->add(defs[d]);
            ok1 = ok1 &&
                  z1->add(expr::mk<expr::NEG>(expr::mk<expr::EQ>(bytesR, dec)));
            if (ok1 && z1->check() == sea::solver::SolverResult::SAT) {
              vout() << "words.check-read: " << *orig << "\n";
              vout() << "words.check-decoded: " << *dec << "\n";
              break;
            }
          }
          sea::diag::error("vc.words-check-failed",
                           "the word query differs from the byte query: a "
                           "bug in the initial-words encoding");
          return Status::ReplayMismatch;
        }
        if (r != sea::solver::SolverResult::UNSAT)
          sea::diag::warn("vc.words-check-unknown",
                          wRlimit ? "--words-check: the solver reached "
                                    "--words-check-rlimit (reason=rlimit)"
                                  : "--words-check: the solver gave no answer");
        lap("words-check");
      }
    } else {
      // the stride rule's record: the address each read had before the
      // nodes were expanded (the query only); also --narrow-offsets'
      if ((strideOn || narrowOn || ownOn || cellsPlanOn || armOn) &&
          sem.seamRewriter())
        sem.seamRewriter()->recordAccesses(&accessOrigins);
      query = sem.solverTerm(query);
      if (sem.seamRewriter())
        sem.seamRewriter()->recordAccesses(nullptr);
      if (!query)
        return Status::Error; // vc.memop-term-at-boundary
      lap("solver-term");
    }
    if (originsOn) {
      origins = origins.along(preBoundary, query, [&](const expr::Expr &e) {
        return sem.erasedImage(e);
      });
      preBoundary = expr::Expr();
    }
    // the objects' addresses (obj.<k> = a over the erased twins): stated at
    // the boundary, not before it (docs/design/PtrSegment.md, step 1); after
    // the origins follow the boundary's structure (they have none)
    query = sem.withLayoutFacts(query);
    SEA_PHASE_END(solverTermPhase).kv("nodes-made", efac.nodesMade());
    if (failed(sea::verifyUniqueNames(query, clash)))
      return fail("two distinct VC constants are both named '" + clash + "'");
    lap("unique-names");
    // the pointer sort (PtrSort S2e, S2g) ends at the boundary: a ptr(w) term,
    // node, marker or PTR_EQ left in the query is a bug in a boundary path.
    // Before Ackermann, which keeps an array whose index sort is not bv(w)
    // without a word.
    auto ptrSortLeft = [&](const expr::Expr &q) {
      if (!sem.hasPtrTerms(q))
        return false;
      sea::diag::error("vc.ptr-sort-at-boundary",
                       "internal error: a pointer-sorted term (ptr(w), a "
                       "PTR_INDEX node, a marker, PTR_EQ) reached the "
                       "solver (docs/design/PtrSort.md)");
      return true;
    };
    if (ptrSortLeft(query))
      return Status::Error;
    // cross-object decisions whose A-INB premise names no recorded access
    // (seam::Rules::checkInbPremise)
    if (sem.seamRewriter()) {
      const auto &rules = sem.seamRewriter()->rules();
      auto it =
          sem.seamRewriter()->stats().rules.find("premise.inb-unrecorded");
      if (it != sem.seamRewriter()->stats().rules.end() && it->second) {
        std::string ex;
        for (const std::string &e : rules.inbUnrecorded())
          ex += "\n  " + e;
        sea::diag::warn("vc.inb-premise-unrecorded",
                        Twine(it->second) +
                            " address(es) of cross-object decisions lie in no "
                            "access whose A-INB condition the run recorded "
                            "(the rule's premise is not stated); first:" +
                            ex);
      }
    }
    // --narrow-offsets (docs/design/Ackermann.md, "Narrowed offsets"): the
    // read indices whose every select is an own read of a program load (at
    // the load's own address, Rules::noteOwnReads) into one object of size
    // N > 0, with that object's erased base and k (2^k >= N); the read
    // addresses for the check. --ack-own ("The ownership drop") takes the
    // indices whose every address is in one known object of size N > 0,
    // also those of selects the boundary made (a memory operation's reads,
    // store-map expansion, wide expansion: not own, or shared), in its own
    // table; shadow reads and indices with more than kMaxAddrs addresses are
    // in neither.
    expr::NarrowTable narrowTable, ownTable;
    uint64_t ownBoundaryIndices = 0;
    struct NarrowSite {
      expr::Expr key, base;
      unsigned k;
      std::vector<expr::Expr> addrs;
    };
    std::vector<NarrowSite> narrowSites;
    struct {
      uint64_t indices = 0, notOwn = 0, shared = 0, shadow = 0, noObject = 0,
               size = 0, many = 0;
    } narrowSkip;
    // the narrowed indices whose object's base is / is not a multiple of
    // 2^k (read from the placement's numeral, BaseRegistry::alignedTo):
    // bvadd(base, zext(low_k)) is carry-free in the first case
    uint64_t narrowBaseAligned = 0, narrowBaseUnaligned = 0;
    if (narrowOn || ownOn) {
      const auto &rules = sem.seamRewriter()->rules();
      const expr::BaseRegistry &reg = vcgen.baseRegistry();
      // in a deterministic order (the check's lines)
      std::vector<const expr::AccessOrigins::Entry *> entries;
      for (const auto &kv : accessOrigins.byIndex)
        entries.push_back(&kv.second);
      std::sort(entries.begin(), entries.end(),
                [](const auto *a, const auto *b) {
                  return a->key->getId() < b->key->getId();
                });
      for (const expr::AccessOrigins::Entry *e : entries) {
        ++narrowSkip.indices;
        if (e->many) {
          ++narrowSkip.many;
          continue;
        }
        if (e->shadow) {
          ++narrowSkip.shadow;
          continue;
        }
        // --narrow-offsets: a load's own reads only (its use lemma);
        // --ack-own also takes the selects the boundary made
        bool narrowOk = true;
        if (e->shared) {
          ++narrowSkip.shared;
          narrowOk = false;
        } else if (e->notOwn) {
          ++narrowSkip.notOwn;
          narrowOk = false;
        }
        if (!narrowOk && !ownOn)
          continue;
        expr::Expr base;
        const expr::ObjectBase *obj = nullptr;
        NarrowSite site;
        bool ok = !e->addrs.empty();
        for (const expr::Expr &a : e->addrs) {
          // the address, or each leaf of an ite of addresses (a pointer
          // phi), is in one object
          std::vector<expr::Expr> leaves, stack{a};
          while (!stack.empty() && ok) {
            expr::Expr x = stack.back();
            stack.pop_back();
            if (expr::isOpX<expr::ITE>(x)) {
              stack.push_back(expr::Expr(x->arg(1)));
              stack.push_back(expr::Expr(x->arg(2)));
              continue;
            }
            leaves.push_back(x);
            if (leaves.size() > expr::Ackermannizer::kMaxSplitLeaves)
              ok = false;
          }
          for (const expr::Expr &x : leaves) {
            if (!ok)
              break;
            std::optional<expr::seam::PtrView> v = rules.view(x);
            const expr::ObjectBase *o = v ? reg.lookup(v->base) : nullptr;
            if (!o || (base && base != v->base)) {
              ok = false;
              break;
            }
            base = v->base;
            obj = o;
          }
          if (!ok)
            break;
          site.addrs.push_back(a);
        }
        if (!ok) {
          narrowSkip.noObject += narrowOk;
          continue;
        }
        if (obj->size.isZero() || obj->size.getActiveBits() > 63) {
          narrowSkip.size += narrowOk;
          continue;
        }
        unsigned k = std::max(1u, (obj->size - 1).getActiveBits()); // 2^k >= N
        site.key = e->key;
        site.base = rules.erase(base);
        site.k = k;
        if (ownOn) {
          ownTable.byIndex.emplace(e->key.get(),
                                   expr::NarrowTable::Entry{site.base, k});
          ownBoundaryIndices += !narrowOk;
        }
        if (!narrowOn || !narrowOk)
          continue;
        narrowTable.byIndex.emplace(e->key.get(),
                                    expr::NarrowTable::Entry{site.base, k});
        ++(expr::BaseRegistry::alignedTo(*obj, k) ? narrowBaseAligned
                                                  : narrowBaseUnaligned);
        narrowSites.push_back(std::move(site));
      }
    }
    // ARM over the reads' addresses (--ack-arm, --ack-cells-plan): per read
    // index, the join of the ARM maps of the addresses its selects had
    // before the boundary, and whether one has a provenance no A-INB
    // condition names (Rules::armInbGap); none for an index with more than
    // kMaxAddrs addresses, a shadow read, or no address
    std::optional<expr::AddrRangeAnalysis> armAnalysis;
    if (armOn || cellsPlanOn)
      armAnalysis.emplace(vcgen.baseRegistry());
    auto armOfIndex = [&](const expr::AccessOrigins::Entry &e)
        -> std::optional<expr::ArmTable::Entry> {
      if (e.many || e.shadow || e.addrs.empty())
        return std::nullopt;
      const auto &rules = sem.seamRewriter()->rules();
      std::optional<expr::ArmTable::Entry> r;
      for (const expr::Expr &ad : e.addrs) {
        const expr::AddrRangeMap &x = armAnalysis->alpha(ad);
        if (!r)
          r = expr::ArmTable::Entry{x, false};
        else
          r->map = r->map.join(x);
        r->gap = r->gap || rules.armInbGap(ad, 1);
      }
      return r;
    };
    // --ack-arm's table (docs/design/Ackermann.md, "ARM separation")
    expr::ArmTable armTable;
    if (armOn) {
      const expr::BaseRegistry &reg = vcgen.baseRegistry();
      const auto &rules = sem.seamRewriter()->rules();
      for (const auto &kv : accessOrigins.byIndex)
        if (auto e = armOfIndex(kv.second))
          armTable.byIndex.emplace(kv.first, std::move(*e));
      for (const expr::ObjectBase &o : reg.objects())
        armTable.keyOf.emplace(rules.erase(o.term).get(), o.order);
      armTable.nonZero = [&reg](unsigned key) {
        return key < reg.size() && !reg.objects()[key].size.isZero();
      };
      armTable.premises = inb;
    }
    // uninterpreted functions (--fp-math=uf, sea.uf calls; docs/design/
    // UninterpretedFunctions.md, sections 5 and 7): every application
    // lowered eagerly, whatever --ackermannize says and for every solver
    // (D2), with the premise-free pair deciders only; before the arrays,
    // whose lowering then sees no application
    expr::UfAckermann ufAck;
    bool ufLowered = false;
    if (sem.ufAny()) {
      Phase ufPhase("uf-ackermann");
      expr::DiffDecider::Options ufDeciderOpt;
      ufDeciderOpt.maxLeaves = ackDeciderLeaves;
      ufDeciderOpt.maxLeafPairs = ackDeciderLeafPairs;
      ufAck.setDecider(ackDecider, ufDeciderOpt);
      ufAck.analyze(query);
      if (ufAck.applicationTerms() && ufAck.binders()) {
        sea::diag::error(
            "vc.uf-binder",
            "use the default memory encoding (--mem=array), or drop the "
            "uninterpreted functions: the query has uninterpreted function "
            "applications (math ops under --fp-math=uf, sea.uf calls) and a "
            "quantifier or lambda (--mem=lambda memories use them), and an "
            "application under a binder is not lowered "
            "(docs/design/UninterpretedFunctions.md, section 5)");
        return Status::Error;
      }
      query = ufAck.lower(query);
      ufLowered = ufAck.applicationTerms() > 0;
      if (!ufAck.nameClash().empty()) {
        sea::diag::error(
            "vc.uf-name-clash",
            "two uninterpreted functions' fresh constants are both named '" +
                ufAck.nameClash() +
                "' (a sea.uf symbol such as f.1.arg against f's names): "
                "rename the declaration "
                "(docs/design/UninterpretedFunctions.md, section 7)");
        return Status::Error;
      }
      if (ufLowered && originsOn)
        origins = origins.through(
            [&](const expr::Expr &n) { return ufAck.image(n); });
      // the array lowering's model check reads the execution conditions of
      // its reads on the solver's model: one with an application is taken
      // as executed (unknown), as an index without conditions
      if (ufLowered)
        for (auto &kv : accessOrigins.byIndex) {
          expr::AccessOrigins::Entry &e = kv.second;
          if (llvm::any_of(e.exec, [&](const expr::Expr &g) {
                return ufAck.mentions(g);
              })) {
            e.exec.clear();
            e.execAlways = true;
          }
        }
      const expr::UfAckermann::Stats t = ufAck.total();
      if (t.constraints > ufPairsWarn)
        sea::diag::warn(
            "vc.uf-pairs-large",
            Twine(t.constraints) +
                " functional-consistency constraints of uninterpreted "
                "functions (vc.ackermann-uf), above --uf-pairs-warn=" +
                Twine(unsigned(ufPairsWarn)) +
                " (--uf-pairs-warn): raise the option to silence this, or "
                "reduce the number of distinct arguments the functions are "
                "applied to (many distinct arguments make many pairs, each a "
                "w-bit equality and an implication)");
      lap("uf-ackermann");
      SEA_PHASE_END(ufPhase)
          .kv("apps", t.apps)
          .kv("pairs", t.pairs)
          .kv("constraints", t.constraints);
    }
    // Ackermann lowering of read-only arrays (an encoding step of the query,
    // docs/design/Ackermann.md); its table rebuilds the arrays on a model
    Phase ackPhase("ackermann");
    expr::Ackermannizer ack;
    ack.setValues(layoutValues);
    expr::DiffDecider::Options deciderOpt;
    deciderOpt.maxLeaves = ackDeciderLeaves;
    deciderOpt.maxLeafPairs = ackDeciderLeafPairs;
    ack.setDecider(ackDecider, deciderOpt);
    if (narrowOn)
      ack.setNarrow(&narrowTable);
    if (ownOn)
      ack.setOwn(&ownTable);
    if (armOn)
      ack.setArm(&armTable);
    if (strideOn && !accessOrigins.byIndex.empty()) {
      ack.setAccessOrigins(&accessOrigins);
      std::unordered_set<expr::ENode *> size0;
      for (const expr::ObjectBase &o : vcgen.baseRegistry().objects())
        if (o.size.isZero())
          size0.insert(o.term.get());
      ack.setSize0Bases(std::move(size0));
      ack.setAssumePremises(inb);
    }
    ack.analyze(query);
    // auto: not for Bitwuzla, whose own array handling (lemmas on demand)
    // beat the eager constraints on every measured query (Ackermann.md)
    const bool ackOn = (ackermannize == AckMode::On ||
                        (ackermannize == AckMode::Auto && !ack.hasStore() &&
                         backend != Backend::Bitwuzla));
    // --eq-audit: the constrained pairs (of the lowering itself, or of a
    // lowering made only for the audit when this run does not lower)
    std::unique_ptr<expr::Ackermannizer> auditAck;
    if (auditOn) {
      if (ackOn) {
        ack.recordPairs(true);
      } else if (!ack.hasStore()) {
        auditAck = std::make_unique<expr::Ackermannizer>();
        auditAck->setValues(layoutValues);
        auditAck->setDecider(ackDecider, deciderOpt);
        auditAck->recordPairs(true);
        (void)auditAck->lower(query);
      }
    }
    if (ackOn && !ackDumpPairs.empty())
      ack.recordPairs(true);
    if (ackOn && originsOn)
      ack.keepImages(true);
    // --ack-relax: the constraints are candidates, the rounds rebuild the
    // query from the body and the kept ones
    const bool relaxOn = relaxSel && ackOn;
    if (relaxSel && !relaxOn && !ackRelaxSmt2.empty())
      sea::diag::warn("vc.ack-relax-off",
                      "--ack-relax-smt2: no file written (the query is not "
                      "Ackermann-lowered)");
    if (relaxOn)
      ack.recordConstraints(true);
    // --ro-arrays=uf: the arrays the eager lowering would take, as
    // functions, when it does not run (with it on there are none left)
    const bool ufOn = roArrays == RoArrays::Uf && !ackOn;
    if (ufOn) {
      ack.setUf(true);
      if (originsOn)
        ack.keepImages(true);
    }
    // the lowering ran (eager or UF): the model rebuilds its arrays
    const bool lowered = ackOn || ufOn;
    // the origins of the lowering's input (the reads' selects)
    sea::ExprOrigins preAckOrigins;
    // --ack-cells-plan: the lowering's input, for the plan's own lowering
    expr::Expr preLowerQuery = cellsPlanOn && ackOn ? query : expr::Expr();
    if (lowered)
      query = ack.lower(query);
    // --ack-cells-plan: a lowering configured as the real one, recording
    // its constrained pairs and the selects of each read, made after the
    // real one (the query is built first and stays as it is) and discarded;
    // the reads' objects from ARM over their access addresses
    std::optional<expr::CellsPlan> cellsPlan;
    if (cellsPlanOn && ackOn && !ufOn) {
      expr::Ackermannizer dry;
      dry.setValues(layoutValues);
      dry.setDecider(ackDecider, deciderOpt);
      if (narrowOn)
        dry.setNarrow(&narrowTable);
      if (ownOn)
        dry.setOwn(&ownTable);
      if (armOn)
        dry.setArm(&armTable);
      if (strideOn && !accessOrigins.byIndex.empty()) {
        dry.setAccessOrigins(&accessOrigins);
        std::unordered_set<expr::ENode *> size0;
        for (const expr::ObjectBase &o : vcgen.baseRegistry().objects())
          if (o.size.isZero())
            size0.insert(o.term.get());
        dry.setSize0Bases(std::move(size0));
        dry.setAssumePremises(inb);
      }
      dry.recordPairs(true);
      dry.keepImages(true);
      (void)dry.lower(preLowerQuery);
      const expr::BaseRegistry &reg = vcgen.baseRegistry();
      const auto &rules = sem.seamRewriter()->rules();
      std::vector<expr::CellsObjectInfo> objs(reg.size());
      for (const expr::ObjectBase &o : reg.objects())
        if (o.order < objs.size())
          objs[o.order] = expr::CellsObjectInfo{
              rules.erase(o.term),
              o.size.getActiveBits() <= 63 ? o.size.getZExtValue() : UINT64_MAX,
              o.size.getActiveBits() <= 63, o.align, o.name};
      uint64_t inbGapReads = 0;
      // the join of the ARM maps of the access addresses of every select
      // merged into the read (armOfIndex); none if one has no usable record
      auto readMap = [&](size_t a,
                         size_t k) -> std::optional<expr::AddrRangeMap> {
        const auto &rd = dry.arrays()[a].reads[k];
        std::optional<expr::AddrRangeMap> m;
        for (const expr::Expr &sel : rd.selects) {
          auto it = accessOrigins.byIndex.find(sel->arg(1));
          if (it == accessOrigins.byIndex.end())
            return std::nullopt;
          std::optional<expr::ArmTable::Entry> e = armOfIndex(it->second);
          if (!e)
            return std::nullopt;
          // a provenance no A-INB condition names (Rules::armInbGap): the
          // rewriter refuses decisions on it; the read is unknown
          if (e->gap) {
            ++inbGapReads;
            return expr::AddrRangeMap::top();
          }
          m = m ? m->join(e->map) : e->map;
        }
        return m;
      };
      // the cells of an array: its memory value is the name of its
      // constant (the havoc's variant of the register of a sea value); an
      // aligned word memory has its cells at offsets 0 mod k (the pass that
      // chose the layout proved it), any other memory at every unit
      auto cellUnits = [&](size_t a) -> unsigned {
        expr::Expr n =
            expr::op::bind::fname(expr::op::bind::fname(dry.arrays()[a].array));
        for (unsigned i = 0; i < 8 && (expr::isOpX<expr::VARIANT>(n) ||
                                       expr::isOpX<expr::TAG>(n));
             ++i)
          n = n->right();
        if (!expr::isOpX<expr::MLIR_VALUE>(n))
          return 1;
        auto m = mlir::dyn_cast<sea::MemType>(
            expr::getTerm<sea::ValueRef>(n).value.getType());
        return m && m.getLayout() == sea::MemLayout::aligned ? m.getCellUnits()
                                                             : 1;
      };
      cellsPlan = expr::planCells(dry, readMap, objs, cellUnits);
      cellsPlan->readsInbGap = inbGapReads;
      for (const expr::CellsPlan::Group &g : cellsPlan->groups) {
        std::string names, sizes;
        for (unsigned b : g.objects) {
          names += (names.empty() ? "" : "+") + objs[b].name;
          sizes += (sizes.empty() ? "" : "+") + std::to_string(objs[b].size);
        }
        SEA_LOG(logCellsPlan, sea::log::Object)
            .msg("group")
            .kv("array",
                *expr::op::bind::fname(dry.arrays()[g.array].array->first()))
            .kv("obj", names)
            .kv("size", sizes)
            .kv("reads", g.reads)
            .kv("arm-interval", g.readsInterval)
            .kv("full-object", g.readsFull)
            .kv("unknown", g.unknown)
            .kv("indices", g.indices)
            .kv("cells", g.cells)
            .kv("cells-bound", g.cellsBound ? 1 : 0)
            .kv("arms", g.arms)
            .kv("keep", g.keep)
            .kv("other", g.other)
            .kv("cost", g.cost)
            .kv("keep-bits", g.keepBits)
            .kv("cost-bits", g.costBits)
            .kv("mode-count", g.convCount ? "cells" : "address")
            .kv("mode-bits", g.convBits ? "cells" : "address");
      }
    }
    if (lowered && originsOn) {
      preAckOrigins = origins;
      origins =
          origins.through([&](const expr::Expr &n) { return ack.image(n); });
    }
    if (ackOn && !ackDumpPairs.empty()) {
      auto body = [&](llvm::raw_ostream &os) {
        const auto &arrs = ack.arrays();
        for (size_t a = 0; a < arrs.size(); ++a) {
          os << "array " << a << " "
             << *expr::op::bind::fname(arrs[a].array->first()) << "\n";
          for (size_t k = 0; k < arrs[a].reads.size(); ++k) {
            // the index, then the loads the read came from (the distinct
            // locations of the selects merged into it; - for none)
            os << "read " << a << " " << k << " " << *arrs[a].reads[k].index
               << " loc=";
            std::vector<std::string> ls;
            for (const expr::Expr &sel : arrs[a].reads[k].selects)
              for (mlir::Location l : preAckOrigins.of(sel.get())) {
                std::string t = sea::formatLoc(l);
                if (t.empty())
                  t = "-";
                if (!llvm::is_contained(ls, t))
                  ls.push_back(t);
              }
            if (ls.empty())
              os << "-";
            llvm::interleave(ls, os, ";");
            os << "\n";
          }
        }
        for (const auto &p : ack.constrainedPairs())
          os << "pair " << p.array << " " << p.k << " " << p.l << "\n";
        return success();
      };
      if (!consistencyRun &&
          failed(sea::writeFileAtomic(ackDumpPairs, body, "vc.ack-dump-pairs",
                                      "--ack-dump-pairs")))
        return Status::Error;
    }
    lap("ackermannize");
    SEA_PHASE_END(ackPhase)
        .kv("on", ackOn)
        .kv("arrays", ack.stats().lowered)
        .kv("pairs", ack.stats().pairs)
        .kv("nodes-made", efac.nodesMade());
    // --vc-fold-top-eqs, second step: the top-level definitions x = c of
    // constants (the Ackermann reads of the facts among them) leave the
    // query for the model trail (docs/design/FoldTopEqs.md, "Model trail")
    uint64_t trailCells = 0, trailDefs = 0;
    if (foldTopEqs) {
      query = trailElim.eliminate(query);
      if (originsOn)
        origins = origins.through(
            [&](const expr::Expr &n) { return trailElim.image(n); });
      // the eliminated Ackermann reads: cells of their arrays
      std::unordered_map<expr::ENode *, std::pair<size_t, size_t>> readOf;
      if (lowered)
        for (size_t a = 0; a < ack.arrays().size(); ++a)
          for (size_t k = 0; k < ack.arrays()[a].reads.size(); ++k)
            readOf.emplace(ack.arrays()[a].reads[k].value.get(),
                           std::make_pair(a, k));
      for (const sea::TrailEntry &t : trailElim.trail())
        ++(readOf.count(t.var.get()) ? trailCells : trailDefs);
      if (!modelTrailOut.empty()) {
        auto body = [&](llvm::raw_ostream &os) {
          sea::EZ3 tz3(efac);
          auto smt = [&](const expr::Expr &e) {
            return sea::z3_to_smtlib(tz3, trailElim.image(e));
          };
          for (const sea::TrailEntry &t : trailElim.trail()) {
            llvm::json::Object o;
            auto it = readOf.find(t.var.get());
            o["kind"] = it != readOf.end() ? "cell" : "def";
            o["var"] = sea::z3_to_smtlib(tz3, t.var);
            if (it != readOf.end()) {
              const auto &arr = ack.arrays()[it->second.first];
              o["array"] = sea::z3_to_smtlib(tz3, arr.array);
              o["index"] = smt(arr.reads[it->second.second].index);
            }
            o["value"] = sea::z3_to_smtlib(tz3, t.value);
            os << llvm::json::Value(std::move(o)) << "\n";
          }
          return success();
        };
        const std::string trailPath =
            splitOn ? modelTrailOut + ".part" + std::to_string(splitPartId)
                    : modelTrailOut;
        if (!consistencyRun &&
            failed(sea::writeFileAtomic(trailPath, body, "vc.model-trail-out",
                                        "--model-trail-out")))
          return Status::Error;
      }
      lap("model-trail");
    }
    // --ack-relax: the parts of the solver's query (after --vc-defs) a
    // round's query is made of: the lowered body, each candidate's conjunct,
    // the definitions of named sums (all of them: the names are made once,
    // on the whole query)
    expr::AckRelaxQuery relaxQ;
    if (relaxOn)
      relaxQ = expr::AckRelaxQuery::of(ack, query);
    const expr::Expr relaxLowered = query;
    // named address sums (an encoding step of the query, after Ackermann,
    // which decides its pairs on the flat sums; docs/design/SumNames.md)
    std::optional<expr::SumNamer::Stats> defStats;
    if (vcDefs != VcDefs::Inline) {
      using Form = expr::SumNamer::DefForm;
      expr::SumNamer namer(vcDefs == VcDefs::Nest ? Form::Nest
                           : vcDefs == VcDefs::Eq ? Form::Eq
                                                  : Form::Hidden);
      // a narrowed read's index sum is its k-bit offset (the query
      // compares those); the names then form a k-bit prefix chain
      if (lowered)
        for (const auto &arr : ack.arrays())
          for (const auto &rd : arr.reads)
            namer.addIndex(rd.low ? rd.low : rd.index);
      // a VC constant of the prefix would be the same term as a name
      {
        expr::ExprSet consts;
        expr::filter(query, expr::op::bind::IsConst(),
                     std::inserter(consts, consts.begin()));
        for (const expr::Expr &c : consts) {
          std::ostringstream os;
          os << *expr::op::bind::fname(expr::op::bind::fname(c));
          if (llvm::StringRef(os.str()).starts_with("def."))
            return fail("--vc-defs: the VC constant '" + os.str() +
                        "' has the prefix of the names (def.)");
        }
      }
      query = namer.name(query);
      defStats = namer.stats();
      if (relaxOn &&
          !relaxQ.rename([&](const expr::Expr &n) { return namer.image(n); },
                         relaxLowered, query))
        return fail("--ack-relax: the query after --vc-defs is not the "
                    "named lowered query and its definitions (a bug)");
      if (originsOn)
        origins = origins.through(
            [&](const expr::Expr &n) { return namer.image(n); });
      if (failed(sea::verifyUniqueNames(query, clash)))
        return fail("--vc-defs: two distinct VC constants are both named '" +
                    clash + "'");
      lap("vc-defs");
    }
    // --x-rewrite-bench: the baseline of a rewriter at this point
    // (docs/design/Arena.md, "Measurement drivers"); the query is not changed
    if (rewriteBench) {
      raw_ostream &os = statOut();
      const expr::BaseRegistry &bases = vcgen.baseRegistry();
      size_t basesIn = 0;
      {
        expr::ScopedExprSet seen(query->efac(), "rwbench-bases");
        llvm::SmallVector<expr::ENode *> stack{query.get()};
        while (!stack.empty()) {
          expr::ENode *n = stack.pop_back_val();
          if (!seen.insert(n))
            continue;
          if (bases.isBase(expr::Expr(n)))
            ++basesIn;
          for (auto it = n->args_begin(), end = n->args_end(); it != end; ++it)
            stack.push_back(*it);
        }
      }
      os << "rwbench.bases: registered=" << bases.size()
         << " in-query=" << basesIn << "\n";
      expr::rwbench::print(
          os, expr::rwbench::run(efac, bases, query, rewriteBench, nullptr,
                                 expr::plainSimplifyOptions(seamOpts)));
    }
    // --x-arena-compare: the arena BV slice against the current rewriter at
    // the same point (docs/design/Arena.md, "The BV slice"); the query is
    // not changed
    expr::arena::rw::Policy policy;
    if (!expr::arena::rw::parsePolicy(arenaPolicy, policy))
      return fail("--x-arena-policy: unknown policy '" + arenaPolicy + "'");
    expr::arena::rw::SchedTuning arenaTune;
    arenaTune.revisit = !arenaNoRevisit;
    arenaTune.fanoutRevisit = !arenaNoFanoutRevisit;
    arenaTune.lookahead = !arenaNoLookahead;
    if (!expr::arena::rw::parseTies(arenaTies, arenaTune.ties))
      return fail("--x-arena-ties: unknown order '" + arenaTies + "'");
    expr::arena::LogFiles arenaFiles(arenaLog);
    if (!expr::arena::parseLogDumps(arenaDumps, arenaFiles))
      return fail("--x-arena-dumps: a list of terms and smt2, not '" +
                  arenaDumps + "'");
    arenaFiles.inputByRef = arenaLogInputRef;
    if (arenaLogInputRef && !arenaFiles.terms)
      return fail("--x-arena-log-input-ref needs --x-arena-dumps with terms");
    if ((arenaDumps.getNumOccurrences() || arenaLogInputRef) &&
        arenaLog.empty())
      return fail("--x-arena-dumps and --x-arena-log-input-ref need "
                  "--x-arena-log");
    if (arenaCompare) {
      expr::arena::Comparison cmp =
          expr::arena::compare(efac, vcgen.baseRegistry(), query,
                               expr::plainSimplifyOptions(seamOpts), arenaFiles,
                               policy, false, arenaTune);
      expr::arena::print(statOut(), cmp);
      if (cmp.verdict == "log-error")
        return fail("--x-arena-log: cannot write the files of " + arenaLog);
    } else if (!arenaLog.empty()) {
      return fail("--x-arena-log needs --x-arena-compare");
    } else if (arenaPolicy.getNumOccurrences()) {
      return fail("--x-arena-policy needs --x-arena-compare");
    } else if (arenaNoRevisit.getNumOccurrences() ||
               arenaNoFanoutRevisit.getNumOccurrences() ||
               arenaNoLookahead.getNumOccurrences() ||
               arenaTies.getNumOccurrences()) {
      return fail("--x-arena-no-revisit, --x-arena-no-fanout-revisit, "
                  "--x-arena-no-lookahead and --x-arena-ties need "
                  "--x-arena-compare");
    }
    // canonical linear forms (the last encoding step of the query; exact,
    // docs/design/CanonicalSums.md)
    std::optional<expr::CanonicalSums::Stats> canonStats;
    if (vcCanonicalSums) {
      if (vcDefs != VcDefs::Inline)
        return fail("--vc-canonical-sums is not combined with --vc-defs: "
                    "the canonical form flattens the nested and named sums "
                    "(docs/design/CanonicalSums.md)");
      expr::CanonicalSums canon(canonNegForm(), vcCanonicalSumsEq,
                                vcCanonicalSumsInner);
      const expr::Expr before = query;
      query = canon.rewrite(query);
      canonStats = canon.stats();
      if (relaxOn &&
          !relaxQ.rename([&](const expr::Expr &n) { return canon.image(n); },
                         before, query))
        return fail("--ack-relax: the query after --vc-canonical-sums is not "
                    "the image of the lowered query (a bug)");
      if (originsOn)
        origins = origins.through(
            [&](const expr::Expr &n) { return canon.image(n); });
      if (canonStats->opaque)
        sea::diag::warn("vc.canonical-sums-opaque",
                        Twine(canonStats->opaque) +
                            " bvsub / bvneg node(s) of an unexpected arity "
                            "are left as leaves (not canonical)");
      lap("canonical-sums");
    }
    // --ack-relax: with every candidate kept, a round's query is the whole
    // query (one node)
    if (relaxOn &&
        relaxQ.build(std::vector<bool>(relaxQ.facts.size(), true)) != query)
      return fail("--ack-relax: the query of all candidates is not the "
                  "whole query (a bug)");
    // the size of what the solver gets: distinct nodes (shared subterms
    // once), per operator
    if (dagStats) {
      raw_ostream &os = statOut();
      os << "vc.dag-size: " << expr::dagSize(query) << "\n";
      std::map<std::string, size_t> perOp;
      expr::ScopedExprSet seen(query->efac(), "dag-stats");
      llvm::SmallVector<expr::ENode *> stack{query.get()};
      while (!stack.empty()) {
        expr::ENode *n = stack.pop_back_val();
        if (!seen.insert(n))
          continue;
        ++perOp[n->op().name()];
        for (auto it = n->args_begin(), end = n->args_end(); it != end; ++it)
          stack.push_back(*it);
      }
      for (const auto &[op, n] : perOp)
        os << "vc.dag-op: " << op << " " << n << "\n";
    }
    // the multiplications, divisions and remainders of what the solver
    // gets, by operand shape and source location (tools/sea-vc/ArithStats.h)
    if (arithStats) {
      sea::ArithStats census(query, origins);
      census.emit([&](const sea::out::Record &rec) {
        // with --smt2 (text) the statistics go to stderr
        if (queryOut() && !gOut->jsonl())
          errs() << rec.text << "\n";
        else
          gOut->emit(rec);
      });
    }
    // the VC is generated: encoding, with --seam the rewriting of every load
    // and store, and the query
    double vcSeconds = vcClock.seconds();

    // the Yices configuration of every solver of the run (z3 and Bitwuzla
    // ignore it)
    sea::solver::SolverConfig solverConfig;
    solverConfig.kindPrefix = "vc.";
    solverConfig.yicesLogic = yicesLogic;
    solverConfig.yicesConfig = yicesConfig;
    solverConfig.yicesParams = yicesParams;
    solverConfig.z3PlantError = z3PlantError;
    solverConfig.naryBv = solverNarySums;
    // --solver=arena: the rewrite's switches, and its counts over every
    // check of the run (printed after the solve or the reach targets)
    solverConfig.arenaFast = arenaEffort == "fast";
    solverConfig.arenaDropDefs = arenaDropDefs;
    solverConfig.arenaLog = arenaSolverLog;
    if (backend == Backend::Arena)
      solverConfig.arenaStats = std::make_shared<sea::solver::ArenaStats>();
    auto printArenaStats = [&]() {
      if (!solverConfig.arenaStats)
        return;
      const sea::solver::ArenaStats &a = *solverConfig.arenaStats;
      sea::stats::Report r;
      r.line("arena.config")
          .kv("effort", arenaEffort.getValue())
          .kv("drop-defs", arenaDropDefs ? 1 : 0)
          .kv("tactic", a.tactic.empty() ? "none" : a.tactic);
      r.line("arena.checks").value(a.checks).brunch(sea::stats::Brunch::Value);
      r.line("arena.rewrite-time")
          .seconds(a.rewriteSeconds)
          .brunch(sea::stats::Brunch::Value);
      r.line("arena.solve-time")
          .seconds(a.solveSeconds)
          .brunch(sea::stats::Brunch::Value);
      r.line("arena.nodes-before")
          .value(a.nodesBefore)
          .brunch(sea::stats::Brunch::Value);
      r.line("arena.nodes-after")
          .value(a.nodesAfter)
          .brunch(sea::stats::Brunch::Value);
      r.line("arena.rewrite")
          .kv("rewrites", a.rewrites)
          .kv("solve-eqs-fired", a.solveEqsFired)
          .kv("dropped", a.dropped)
          .kv("rewrite-timeouts", a.rewriteTimeouts)
          .kv("bv-check-time", llvm::formatv("{0:f3}", a.bvCheckSeconds).str());
      r.print(vout(), brunchStats);
    };
    // Backend::Bitwuzla without the library is an error (null solver)
    // \p limits: --timeout / --mem-limit (the solver of the verdict only)
    // \p timeoutMs: instead of --timeout (--ack-relax: what is left of it)
    auto makeSolver = [&](bool limits = false,
                          unsigned timeoutMs =
                              0) -> std::unique_ptr<sea::solver::Solver> {
      sea::solver::Limits l;
      sea::solver::SolverConfig config = solverConfig;
      if (limits) {
        // --z3-tactic: the solver of the verdict only (SeaHorn's BmcEngine,
        // Bmc.cc:38-43, set it globally)
        config.z3Logic = z3Logic;
        // --smt2 prints the query and never checks it (the z3 dialect
        // declares ALL, LogicGuard.h's wrong sat is a check's): no guard
        config.z3LogicGuard = !smt2;
        // --solver=arena: the tactic of the solve after the rewrite (postblast:
        // z3's qfbv stage after the bit-blast; --z3-tactic replaces it,
        // aig / bitblast / default or an expression)
        if (backend == Backend::Arena)
          config.arenaTactic =
              z3Tactic.getNumOccurrences() ? z3Tactic.getValue() : "postblast";
        else if (z3Tactic != "default") {
          config.z3Tactic = z3Tactic;
          config.z3SatEuf =
              z3Tactic == "sat" || StringRef(z3Tactic).ends_with("sat)");
        }
        l.timeoutMs = timeoutMs ? timeoutMs : solveTimeout * 1000;
        // z3 and Yices: the process limit only (RLIMIT_AS; z3's global
        // memory_max_size, set at start-up)
        if (backend == Backend::Bitwuzla)
          l.memMB = uint64_t(memLimit) * 1024;
      }
      return sea::solver::makeSolver(efac, backend, l, config);
    };
    // The premises (A-SEP, A-NULL, A-NOWRAP) are assumed and reported, not
    // checked. A static out-of-object access (no alternative inside its
    // object: a numeral offset or a range wholly outside it, an object of
    // size 0 such as null) is reported with where it lands; the premises
    // fail only if it executes (the check is path-insensitive), so they
    // stay. --seam-out-of-object=fallback runs again without them.
    if (inb && sem.seam() && sem.inbStaticViolationCount()) {
      const bool dropPremises =
          seam && seamOutOfObject == OutOfObject::Fallback &&
          sea::vcrun::nextMode(mode, RetryReason::OutOfObject);
      using expr::seam::Landing;
      const unsigned inObj = sem.outOfObjectCount(Landing::Object);
      const unsigned shr = sem.outOfObjectCount(Landing::Shared);
      const unsigned unk = sem.outOfObjectCount(Landing::Unknown);
      const unsigned nul = sem.outOfObjectCount(Landing::Null);
      const unsigned gap = sem.outOfObjectCount(Landing::Gap);
      // the premises named whatever the landing: a leaf through an object
      // of size 0 (A-NULL), an address that wraps (A-NOWRAP)
      const unsigned nullLeaf = sem.outOfObjectNullCount();
      const unsigned wrap = sem.outOfObjectWrapCount();
      // what the verdict rests on, by class
      std::string what;
      if (dropPremises)
        what = "running without the premises (--seam-out-of-object=fallback)";
      else {
        what = "the premises stay";
        if (inObj + shr + unk)
          what += "; A-SEP may break if one that lands in another object "
                  "executes through that alternative and the cell is also "
                  "accessed through the other object, if both of a shared "
                  "pair execute through the address alternatives that meet, "
                  "or if one of unknown landing executes: an unsat holds "
                  "only for the executions that reach none of those";
        if (nullLeaf)
          what += "; A-NULL breaks if one executes through an address "
                  "alternative in null (an object of size 0), whatever its "
                  "landing: an unsat holds only for the executions that "
                  "reach none of those";
        if (wrap)
          what += "; A-NOWRAP breaks if one executes through an address "
                  "that wraps (base plus signed offset outside the address "
                  "space), whatever its landing: an unsat holds only for "
                  "the executions that reach none of those";
        if (gap)
          what += "; no other out-of-object access or address alternative "
                  "the check sees reaches the cells of the gap ones through "
                  "another provenance (best effort: it does not show that "
                  "A-SEP holds): the answer rests on the premises as "
                  "reported";
      }
      sea::diag::warn("vc.seam-out-of-object",
                      Twine(sem.inbStaticViolationCount()) +
                          " access(es) leave their object on every address "
                          "alternative (object=" +
                          Twine(inObj) + " shared=" + Twine(shr) +
                          " unknown=" + Twine(unk) + " null=" + Twine(nul) +
                          " gap=" + Twine(gap) + "); " + what);
      // name the accesses (the first few): where, which check failed, and
      // where the access lands
      raw_ostream &os = statOut();
      for (const std::string &n : sem.inbViolationNotes())
        os << "seam.out-of-object-at: " << n << "\n";
      os.flush();
      if (dropPremises)
        return RunOutcome::retry(RetryReason::OutOfObject);
    }
    // --split-check: the construction of each level, by z3 (rlimit), on the
    // solver's terms (the boundary of the query): its case conditions are
    // exhaustive, and the chosen case's condition implies term = value
    if (splitRun && splitCheck) {
      using SR = sea::solver::SolverResult;
      auto unsatOf = [&](expr::Expr f, std::string &why) -> SR {
        expr::Expr g = sem.solverTerm(f, why);
        if (!g)
          return SR::UNKNOWN;
        sea::solver::Limits sl;
        sl.rlimit = splitCheckRlimit;
        auto z = sea::solver::makeSolver(efac, Backend::Z3, sl);
        return z->add(g) ? z->check() : SR::UNKNOWN;
      };
      auto word = [](SR r) {
        return r == SR::UNSAT ? "ok" : r == SR::SAT ? "failed" : "unknown";
      };
      bool failedAny = false, unknownAny = false;
      unsigned nUnknownChecks = 0;
      const auto &lv = splitRun->levels();
      for (size_t i = 0; i < lv.size(); ++i) {
        const sea::SplitLevel &l = lv[i];
        expr::ExprVector conds;
        for (const sea::SplitCase &c : l.cases)
          conds.push_back(c.cond);
        std::string why1, why2;
        SR ex = unsatOf(
            expr::op::boolop::lneg(expr::op::boolop::lor(conds, efac)), why1);
        const sea::SplitCase &c = l.cases[l.chosen];
        expr::Expr eq =
            l.ptr ? expr::Expr(expr::mk<expr::PTR_EQ>(l.term, c.value))
                  : expr::Expr(expr::mk<expr::EQ>(l.term, c.value));
        SR exact = unsatOf(
            expr::op::boolop::land(c.cond, expr::op::boolop::lneg(eq)), why2);
        printStats([&](sea::stats::Report &r) {
          r.line("split.check")
              .kv("level", i)
              .kv("target", splitTargets[l.target].name)
              .kv("cases", l.cases.size())
              .kv("exhaustive", word(ex))
              .kv("exact", word(exact));
        });
        if (!why1.empty() || !why2.empty())
          sea::diag::warn("vc.split-check-unexpressible",
                          "--split-check: a check has no solver form: " + why1 +
                              why2);
        failedAny |= ex == SR::SAT || exact == SR::SAT;
        unknownAny |= ex == SR::UNKNOWN || exact == SR::UNKNOWN;
        if (ex == SR::UNKNOWN || exact == SR::UNKNOWN)
          ++nUnknownChecks;
      }
      splitPart.checkUnknown = nUnknownChecks;
      splitPart.check = failedAny ? "failed" : unknownAny ? "unknown" : "ok";
      if (failedAny) {
        sea::diag::error("vc.split-check-failed",
                         "a split level is not exhaustive or not exact (a "
                         "bug in the case split construction)");
        return Status::CheckFailed;
      }
      if (unknownAny)
        sea::diag::warn("vc.split-check-unknown",
                        "--split-check: z3 gave no answer within "
                        "--split-check-rlimit for a split level: its "
                        "construction is not checked");
    }
    // --vcgen-only: no solver at all
    std::unique_ptr<sea::solver::Solver> solver;
    // --terms: the query is written by the term writer, no solver
    if (!vcgenOnly && !terms) {
      solver = makeSolver(/*limits=*/true);
      if (!solver)
        return Status::Error;
    }
    if (vcTypecheckPlant)
      query = expr::mk<expr::AND>(
          query, expr::mk<expr::EQ>(
                     expr::op::bv::bvnum(expr::mpz_class(1UL), 8, efac),
                     expr::op::bv::bvnum(expr::mpz_class(1UL), 16, efac)));
    if (vcTypecheck) {
      sea::Stopwatch watch;
      expr::TypeChecker tc;
      expr::TypeChecker::Result chk = tc.check(query);
      double sec = watch.seconds();
      statOut() << "vc.typecheck-time: " << llvm::format("%.3f", sec) << "\n";
      if (!chk) {
        std::string t;
        llvm::raw_string_ostream os(t);
        if (chk.culprit)
          os << *chk.culprit << " (" << chk.why << ")";
        sea::diag::error("vc.ill-typed",
                         "the query is ill-typed (a bug in the VC): " +
                             os.str().substr(0, 400));
        return Status::Error;
      }
    }
    // no solver knows the pointer sort: every boundary erases it first;
    // checked again here (after the lowerings that rebuild the query)
    if (ptrSortLeft(query))
      return Status::Error;
    // add reports (through sea::diag) a query the backend cannot encode
    if (solver && !solver->add(query))
      return Status::Error;
    // --split-smt2: the part's query (the solver's SMT-LIB), also without a
    // solver of the verdict (--vcgen-only)
    if (!splitSmt2.empty()) {
      std::unique_ptr<sea::solver::Solver> printer;
      sea::solver::Solver *ps = solver.get();
      if (!ps) {
        printer = makeSolver();
        if (!printer || !printer->add(query))
          return Status::Error;
        ps = printer.get();
      }
      std::string path =
          splitSmt2 + ".part" + std::to_string(splitPartId) + ".smt2";
      if (failed(sea::writeFileAtomic(
              path,
              [&](llvm::raw_ostream &os) {
                unrollBoundComment(os);
                ps->to_smt_lib(os, smt2Dialect);
                return success();
              },
              "vc.split-smt2", "--split-smt2")))
        return Status::Error;
      printStats(
          [&](sea::stats::Report &r) { r.line("split.smt2").value(path); });
    }
    // the SeaM counters: with --smt2 stdout is the query, so they go to stderr
    auto seamReport = [&](sea::stats::Report &r) {
      r.line("vc-time").seconds(vcSeconds);
      if (lambdaMem)
        lstats.report(r, "lambda.", lambdaFinalSimplify,
                      lsimp ? lsimp->fpKept() : 0);
      if (words)
        words->report(r, "words.");
      // --vc-fold-top-eqs: whether the fold ran (and why not)
      r.line("vc.fold-top-eqs-status").value(foldTopEqsStatus);
      if (foldTopEqsStats) {
        const sea::FoldTopEqsStats &f = *foldTopEqsStats;
        r.line("vc.fold-top-eqs")
            .brunch(sea::stats::Brunch::Parts)
            .kv("facts", f.facts)
            .kv("term", f.termFacts)
            .kv("split", f.splitFacts)
            .kv("bool", f.boolFacts)
            .kv("uses", f.uses)
            .kv("rounds", f.rounds)
            .kv("concat-ite", f.hoisted)
            .kv("concat-ite-refused", f.hoistRefused)
            .kv("skipped-masked", f.skippedMasked)
            .kv("skipped-untyped", f.skippedUntyped)
            .kv("skipped-base", f.skippedBase)
            .kv("re-added", f.reAdded)
            .kv("re-added-const", f.reAddedConst);
        r.line("vc.model-trail")
            .brunch(sea::stats::Brunch::Parts)
            .kv("cells", trailCells)
            .kv("defs", trailDefs)
            .kv("rounds", trailElim.rounds());
      }
      {
        using Stride = expr::Ackermannizer::Stats::Stride;
        r.line("vc.ackermann").value(ackOn ? "on" : "off");
        if (ackOn)
          ack.stats().report(r, "vc.ackermann-",
                             strideOn    ? Stride::On
                             : ackStride ? Stride::Fallback
                                         : Stride::Off);
      }
      // --fp-math=uf: per uninterpreted function, its lowering's counters
      if (ufLowered)
        ufAck.report(r, "vc.ackermann-uf");
      // --ro-arrays=uf: the arrays stated as functions, the arrays kept
      // (used otherwise), or none because the eager lowering ran
      if (roArrays == RoArrays::Uf) {
        auto &l = r.line("vc.ro-arrays");
        if (ufOn)
          l.kv("uf", ack.stats().lowered)
              .kv("kept-array", ack.stats().kept)
              .kv("reads", ack.stats().reads);
        else
          l.value("off-ackermann");
      }
      // --ack-own: whether it ran (and why not); its counters are
      // vc.ackermann-own-*
      if (ackOwn) {
        r.line("vc.ack-own")
            .value(!ownOn   ? "off-no-premises"
                   : !ackOn ? "off-no-ackermann"
                            : "on");
        // the read indices in one known object, and of them those of
        // selects the boundary made (they rest on the A-INB of the memory
        // operation or expansion that made them)
        if (ownOn && ackOn) {
          r.line("vc.ack-own-indices").value(ownTable.byIndex.size());
          r.line("vc.ack-own-boundary-indices").value(ownBoundaryIndices);
        }
      }
      // --ack-arm: whether it ran, with the premise classes or the exact one
      // only (and why not); its counters are vc.ackermann-arm-*
      if (ackArm)
        r.line("vc.ack-arm")
            .value(seamWords != WordsMode::Off ? "off-seam-words"
                   : !armOn                    ? "off-no-seam"
                   : !ackOn                    ? "off-no-ackermann"
                   : !inb                      ? "exact-only"
                                               : "on");
      // --ack-cells-plan: whether it ran (and why not), its counters
      if (ackCellsPlan) {
        r.line("vc.cells-plan")
            .value(seamWords != WordsMode::Off ? "off-seam-words"
                   : !cellsPlanOn              ? "off-no-premises"
                   : !ackOn                    ? "off-no-ackermann"
                                               : "on");
        if (cellsPlan)
          cellsPlan->report(r, "vc.cells-plan-");
      }
      // --ack-relax: whether it runs, over how many candidates (the rounds
      // are reported after the solve)
      if (relaxSel) {
        r.line("vc.ack-relax")
            .value(ackOn ? relaxSel->str() : "off-no-ackermann");
        if (relaxOn)
          r.line("vc.ack-relax-candidates").value(relaxQ.facts.size());
      }
      // --narrow-offsets: whether it ran (and why not), what it narrowed
      if (narrowOffsets) {
        const auto &as = ack.stats();
        r.line("vc.narrow")
            .value(!narrowOn ? "off-no-premises"
                   : !ackOn  ? "off-no-ackermann"
                             : "on");
        if (narrowOn && ackOn) {
          r.line("vc.narrow-indices").value(narrowSkip.indices);
          r.line("vc.narrow-eligible").value(narrowSites.size());
          r.line("vc.narrow-base-aligned").value(narrowBaseAligned);
          r.line("vc.narrow-base-unaligned").value(narrowBaseUnaligned);
          r.line("vc.narrow-skip-not-own").value(narrowSkip.notOwn);
          r.line("vc.narrow-skip-shared-boundary").value(narrowSkip.shared);
          r.line("vc.narrow-skip-no-object").value(narrowSkip.noObject);
          r.line("vc.narrow-skip-shadow").value(narrowSkip.shadow);
          r.line("vc.narrow-skip-size").value(narrowSkip.size);
          r.line("vc.narrow-skip-many").value(narrowSkip.many);
          r.line("vc.narrow-skip-shape").value(as.narrowShape);
          r.line("vc.narrow-reads").value(as.narrowReads);
          r.line("vc.narrow-objects").value(as.narrowObjects);
          r.line("vc.narrow-k-max").value(as.narrowKMax);
          r.line("vc.narrow-pairs").value(as.narrowPairs);
          r.line("vc.narrow-pair-bits").value(as.narrowPairBits);
          r.line("vc.narrow-mixed").value(as.narrowMixed);
        }
      }
      r.line("vc.defs").value(vcDefs == VcDefs::Inline ? "inline"
                              : vcDefs == VcDefs::Nest ? "nest"
                              : vcDefs == VcDefs::Eq   ? "eq"
                                                       : "hidden");
      if (defStats) {
        r.line("vc.defs-sums").value(defStats->sums);
        r.line("vc.defs-index-sums").value(defStats->indexSums);
        r.line("vc.defs-names").value(defStats->names);
        r.line("vc.defs-atoms").value(defStats->atoms);
        r.line("vc.defs-rewritten").value(defStats->rewritten);
      }
      if (solverNarySums)
        r.line("vc.solver-nary-sums").value("on");
      if (canonStats) {
        r.line("vc.canonical-sums")
            .value("on")
            .kv("neg", canonNegForm() == expr::CanonicalSums::NegForm::Sub
                           ? "sub"
                           : "bvnot")
            .kv("neg-choice",
                vcCanonicalSumsNeg == CanonNeg::Auto ? "auto" : "flag")
            .kv("eq",
                vcCanonicalSumsEq == expr::CanonicalSums::EqForm::Keep ? "keep"
                : vcCanonicalSumsEq == expr::CanonicalSums::EqForm::Unshared
                    ? "unshared"
                    : "balance")
            .kv("inner", vcCanonicalSumsInner ==
                                 expr::CanonicalSums::InnerForm::SharedLeaf
                             ? "shared-leaf"
                             : "flatten");
        r.line("vc.canonical-sums-sums").value(canonStats->sums);
        r.line("vc.canonical-sums-changed").value(canonStats->sumsChanged);
        r.line("vc.canonical-sums-leaves").value(canonStats->leaves);
        r.line("vc.canonical-sums-eqs-balanced").value(canonStats->eqs);
        r.line("vc.canonical-sums-eqs-changed").value(canonStats->eqsChanged);
        r.line("vc.canonical-sums-eqs-kept-shared")
            .value(canonStats->eqsKeptShared);
        r.line("vc.canonical-sums-eqs-kept").value(canonStats->eqsKept);
        r.line("vc.canonical-sums-inner-shared").value(canonStats->innerShared);
      }
      // the named assumptions of the VC (BRUNCH_STAT <key>-<field>)
      sea::assume::Ledger vcAssumes;
      using sea::assume::Name;
      if (memsetBounds) {
        vcAssumes.site(Name::MemsetBound, "count", memsetBounds);
        vcAssumes.site(Name::MemsetBound, "bound", memsetBoundK);
      }
      if (sizeBounds) {
        vcAssumes.site(Name::SymbolicSizeBound, "allocs", sizeBounds);
        vcAssumes.site(Name::SymbolicSizeBound, "room", sizeBoundRoom);
      }
      // --unroll-check-cuts: the cut check discharges it (or the answer is
      // not unsat)
      if (unrollCuts && !unrollCheckCuts) {
        vcAssumes.site(Name::UnrollBound, "cuts", unrollCuts);
        vcAssumes.site(Name::UnrollBound, "bound", unrollK);
        if (!unrollAtText.empty())
          vcAssumes.site(Name::UnrollBound, "at", unrollAtText);
      }
      // the premises of --seam: the rewrites that rest on each (0: the
      // answer does not), always shown when they are on
      if (inb && sem.seam()) {
        const llvm::StringMap<uint64_t> &rc = sem.seamRewriter()->stats().rules;
        auto count = [&](llvm::StringRef k) -> uint64_t {
          auto it = rc.find(k);
          return it == rc.end() ? 0 : it->second;
        };
        vcAssumes.site(Name::ASep, "seam", count("premise.a-sep"));
        vcAssumes.site(Name::ANull, "seam", count("premise.a-null"));
        vcAssumes.site(Name::ANoWrap, "seam", count("premise.a-nowrap"));
      }
      // --narrow-offsets: every narrowed read rests on the A-INB of its
      // access; the k-bit pairs compare two of them
      if (narrowOn && ackOn) {
        vcAssumes.site(Name::AInb, "narrow-reads", ack.stats().narrowReads);
        vcAssumes.site(Name::AInb, "narrow-pairs", ack.stats().narrowPairs);
      }
      // A-SEP, also without --seam: the lowering dropped memhavocs that
      // are no-ops only if no access through another object touches their
      // object's cells
      if (dropFreshInb)
        vcAssumes.site(Name::ASep, "drop-fresh-memhavoc", dropFreshInb);
      // placement makes null address 0 (the segment "null"): every VC of a
      // lowered program identifies null with address 0 (a fact of the
      // target: no check discharges it)
      if (lower)
        vcAssumes.site(Name::Addr0IsNull, "null-uses", nullUses);
      // the open decision memhavoc(null) = no-op, in the VC: the memhavocs
      // whose pointer may be null run only when it is not
      if (nullGuards)
        vcAssumes.site(Name::MemhavocNullNoop, "sites", nullGuards);
      // --ptr-int-idiom: the pointer selects written through integers that
      // became pointer selects, each with p's object
      if (auto d = program->getAttrOfType<DictionaryAttr>(
              sea::kPtrIntIdiomStatsAttr))
        for (StringRef k : {"select", "mask"})
          if (auto i = d.getAs<IntegerAttr>(k))
            vcAssumes.site(Name::PtrintProvenance, k, i.getInt());
      // the fat-pointer lowering: metadata queries of loaded pointers
      // without an address check (--ptr-meta-addr=off, or the program's own
      // queries with check) rest on the loaded metadata being the cell's,
      // when an integer write can overwrite a stored pointer; the address
      // checks (check) rest on copied pointer bytes being in bounds, when
      // an integer load can copy them
      sea::PtrMetaCounts pm = sea::readPtrMetaCounts(program);
      if (pm.restsOnMetaIntact()) {
        vcAssumes.site(Name::PtrMetaIntact, "unchecked", pm.unchecked);
        vcAssumes.site(Name::PtrMetaIntact, "loads", pm.loads);
      }
      // --ptr-meta-root=zero: the queries of loaded pointers that need no
      // ptr-meta-intact (no integer write, no partial pointer write)
      if (pm.unchecked && pm.metaIntactBySyntax())
        r.line("vc.ptr-meta-root")
            .value("zero")
            .kv("intact", "syntax")
            .kv("unchecked", pm.unchecked)
            .kv("aligned-ptr-writes", pm.alignedPtrWrites);
      if (pm.restsOnIntCopyInb()) {
        vcAssumes.site(Name::PtrIntCopyInb, "checked", pm.checked);
        vcAssumes.site(Name::PtrIntCopyInb, "int-loads", pm.intLoads);
        vcAssumes.site(Name::PtrIntCopyInb, "partial-ptr-writes",
                       pm.partialPtrWrites);
      }
      // lemmas whose obligations this run does not check (--reach, an
      // R_T): an answer after an application holds only given its ensures
      // (Lemmas.md, "sea-vc")
      if (lemmaObligationsAssumed)
        vcAssumes.site(Name::LemmaObligations, "lemmas",
                       lemmaObligationsAssumed);
      // axiom instances: facts about the uninterpreted functions, trusted
      // (check=none: no exhaustive or sampled check of an axiom yet;
      // UninterpretedFunctions.md, 9.6)
      if (axiomInstanceCount) {
        vcAssumes.site(Name::UfAxiom, "lemmas", axiomInstances.size());
        vcAssumes.site(Name::UfAxiom, "instances", axiomInstanceCount);
        vcAssumes.site(Name::UfAxiom, "scope", llvm::StringRef("program"));
        for (const auto &[l, n] : axiomInstances)
          r.line("uf.axiom")
              .value(l)
              .kv("instances", n)
              .kv("check", "none")
              .kv("scope", "program")
              .brunch(sea::stats::Brunch::Off);
      }
      // a pair program: the iteration program's asserts it assumes
      if (pairIterationAsserts) {
        vcAssumes.site(Name::PairIteration, "program",
                       llvm::StringRef(pairIterationProgram));
        vcAssumes.site(Name::PairIteration, "asserts", pairIterationAsserts);
      }
      // the FP environment's over-definitions (FloatingPoint.md, 7.3): the
      // encoded ops whose result can be a NaN rest on its NaN bits, the
      // float-to-int conversions without `saturating` on their input being
      // in range (counts only: the discharge jobs are open, O16, O6)
      if (sem.fpNanOps())
        vcAssumes.site(Name::FpNanBits, "ops", sem.fpNanOps());
      if (sem.fpToIntOps())
        vcAssumes.site(Name::FpToIntInRange, "ops", sem.fpToIntOps());
      // sea.uf declarations: trusted to be functions (congruence)
      if (sem.ufCallOps()) {
        vcAssumes.site(Name::UfFunction, "funcs",
                       uint64_t(sem.ufCallFunctions().size()));
        vcAssumes.site(Name::UfFunction, "calls", uint64_t(sem.ufCallOps()));
        vcAssumes.site(Name::UfFunction, "names",
                       llvm::StringRef(llvm::join(sem.ufCallFunctions(), ",")));
      }
      // the environment the answer holds under, once the VC encodes an op
      // of the sea.fp family
      if (sem.fpOps())
        if (std::optional<sea::FpEnv> env = sea::fpEnvOf(program))
          r.line("fp.env")
              .kv("nan", env->nan)
              .kv("denormal", env->denormal)
              .kv("fp_to_int", env->fpToInt)
              .brunch(sea::stats::Brunch::Off);
      vcAssumes.report(r);
      if (sem.seam()) {
        // whether the premises are on, always visible: the accesses they
        // are about, and those whose in-bounds condition is not constant
        // (what a bounds check, which discharges A-INB and with it the
        // premises, would check)
        if (inb)
          r.line("seam.premises")
              .value("assumed")
              .kv("accesses", sem.inbAccessCount())
              .kv("conditions", sem.inbConditionCount());
        else {
          // note: the run's fallback note, " (...)" or empty
          sea::stats::Line &l =
              r.line("seam.premises").value("off").text(mode.note());
          // the lowering's drops rest on A-SEP all the same
          if (dropFreshInb)
            l.note("lowering: drop-fresh-memhavoc=" +
                   std::to_string(dropFreshInb) + " rests on A-SEP");
        }
        // the static out-of-object accesses, by where they land
        if (unsigned n = sem.inbStaticViolationCount()) {
          using expr::seam::Landing;
          r.line("seam.out-of-object")
              .kv("accesses", n)
              .kv("object", sem.outOfObjectCount(Landing::Object))
              .kv("shared", sem.outOfObjectCount(Landing::Shared))
              .kv("unknown", sem.outOfObjectCount(Landing::Unknown))
              .kv("null", sem.outOfObjectCount(Landing::Null))
              .kv("gap", sem.outOfObjectCount(Landing::Gap));
        }
      }
      for (const auto &[k, v] : fromBitsLeft)
        r.line("seam.ptr.from-bits-left." + k).value(v);
      for (const auto &[k, v] : aliasOpen)
        r.line("seam.alias.open." + k).value(v);
      for (const auto &[k, v] : aliasOpenPairs)
        r.line("seam.alias.open-pairs." + k).value(v);
      for (const auto &[k, v] : memOpOpen)
        r.line("seam.alias.open-memop." + k).value(v);
      if (sameObjectReduced)
        r.line("seam.alias.same-object-reduced").value(sameObjectReduced);
      if (seamStats && sem.seamStats()) {
        r.line("seam.rewrite-time").seconds(sem.seamRewriteSeconds());
        r.line("seam.simplify-time").seconds(sem.simplifySeconds());
        r.timers(vcLaps);
        r.line("vc.exec-time").seconds(vcgen.execSeconds());
        r.line("vc.join-time").seconds(vcgen.joinSeconds());
        sem.seamStats()->report(r, "seam.");
      }
    };
    // the SeaM counters, then (--brunch-stats) their BRUNCH_STAT lines
    auto printSeamStats = [&](raw_ostream &os) {
      sea::stats::Report r(sea::stats::Brunch::Derived);
      seamReport(r);
      r.print(os, brunchStats);
    };
    // --eq-audit (tools/sea-vc/EqAudit.h): sampled undecided equalities,
    // each by the lowest level of facts that decides it. z3, with a timeout.
    auto runEqAudit = [&]() {
      if (!auditOn)
        return;
      sea::Stopwatch watch;
      sea::solver::Limits al;
      al.timeoutMs = eqAuditTimeout * 1000;
      al.rlimit = eqAuditRlimit;
      auto z = sea::solver::makeSolver(efac, Backend::Z3, al);
      const expr::BaseRegistry &bases = vcgen.baseRegistry();
      sea::EqAudit audit(*z, bases);
      if (eqAuditRlimit)
        audit.setRlimitHit([&](double sec) {
          return hitRlimit(*z, eqAuditRlimit, eqAuditTimeout, sec);
        });
      expr::Expr layout = sem.layoutFacts();
      expr::SeaMRewriter *rw = sem.seamRewriter();
      auto pick = [&](size_t n, size_t k) {
        size_t m = std::min<size_t>(auditSample, n);
        return m == n ? k : k * n / m;
      };
      // Ackermann pairs
      const expr::Ackermannizer *aa =
          auditAck ? auditAck.get() : (ackOn ? &ack : nullptr);
      if (aa) {
        const auto &ps = aa->constrainedPairs();
        audit.noteTotal("ack", ps.size());
        size_t m = std::min<size_t>(auditSample, ps.size());
        for (size_t k = 0; k < m; ++k) {
          size_t at = pick(ps.size(), k);
          const auto &p = ps[at];
          const auto &rs = aa->arrays()[p.array].reads;
          expr::Expr a = rs[p.k].index, b = rs[p.l].index;
          bool v1 = false, v2 = false;
          expr::Expr inb =
              rw ? expr::mk<expr::AND>(rw->rules().inBounds(a, 1, v1),
                                       rw->rules().inBounds(b, 1, v2))
                 : expr::Expr();
          // the conditions hold markers (ADDR): to the solver's terms
          if (inb) {
            std::string why;
            inb = sem.solverTerm(inb, why);
          }
          audit.audit("ack", {a, b, layout, inb, uint64_t(at)});
        }
      }
      // reads the rules left undecided (the trail)
      std::vector<const expr::RewriteTrail::Firing *> stores, memops;
      for (const expr::RewriteTrail::Firing &f : trail.kept()) {
        std::string r = trail.rulesOf(f);
        if (r == "row.store")
          stores.push_back(&f);
        else if (r == "row.mcopy" || r == "row.mset" || r == "row.mhavoc")
          memops.push_back(&f);
      }
      auto run = [&](const char *src,
                     const std::vector<const expr::RewriteTrail::Firing *> &fs,
                     bool memop) {
        audit.noteTotal(src, fs.size());
        size_t m = std::min<size_t>(auditSample, fs.size());
        for (size_t k = 0; k < m; ++k) {
          const expr::RewriteTrail::Firing &f = *fs[pick(fs.size(), k)];
          std::string why;
          expr::Expr inb = sem.accessPremise(trail, f, why);
          if (inb)
            inb = sem.solverTerm(inb, why);
          const expr::Expr arr = f.lhs->arg(0), j = f.lhs->arg(1);
          expr::Expr a, b;
          if (memop) {
            a = expr::memOpIn(expr::mk<expr::BSUB>(j, expr::memOpDst(arr)),
                              expr::memOpLen(arr));
          } else {
            a = arr->arg(1);
            b = j;
          }
          a = a ? sem.solverTerm(a, why) : a;
          if (b)
            b = sem.solverTerm(b, why);
          if (!a || (!memop && !b))
            continue;
          audit.audit(src, {a, b, layout, inb, f.id});
        }
      };
      run("row-store", stores, false);
      run("row-memop", memops, true);
      sea::stats::Report r;
      audit.report(r, eqAuditShapes);
      // the pairs whose constraint the stride rule dropped are not audited
      // An audit under P3 is future work.
      if (ackOn && strideOn)
        r.line("eq-audit.ack-stride-dropped")
            .value(ack.stats().stridePairs)
            .note("not audited");
      // the counters: BRUNCH_STAT lines only, before the time
      audit.counters(r);
      r.line("eq-audit-time").seconds(watch.seconds());
      raw_string_ostream os(auditReport);
      r.printEach(os, brunchStats);
    };
    // every recorded firing (or a sample) as a validity query,
    // `premise => lhs = rhs`, on the solver of the run. Runs after the
    // counters are printed (the store-map expansion counts smap.expanded).
    auto runSeamCheck = [&]() {
      if (!checkOn)
        return;
      raw_string_ostream os(checkReport);
      const auto &fs = trail.kept();
      size_t n = fs.size();
      size_t m = (checkSample && checkSample < n) ? checkSample : n;
      uint64_t valid = 0, invalid = 0, unknown = 0, unexpr = 0;
      uint64_t unknownRlimit = 0;
      // premise-false: a firing whose premise no assignment satisfies.
      // Valid under its premise, so neither valid nor invalid: the pointer
      // premise the rule rests on is false (a provenance the rules got
      // wrong, an access out of its object, or a firing on a dead path:
      // not told apart, fail closed)
      uint64_t premiseFalse = 0;
      // row.mfill-expand (docs/design/MemFill.md, "The boundary"): checked
      // up to kFillExpandCheckCap bytes, where an unknown is a failure;
      // above it covered by its theorem, not checked
      uint64_t covered = 0, failed = 0;
      unsigned ms = seamCheckTimeout * 1000;
      // a fresh solver per query. Hypothesis (measured, not read in z3's
      // source): z3 decides its auto-configuration at the first push, before
      // anything is asserted, and keeps relevancy 2 for every later query on
      // that solver (leaf-split obligations: 11 s
      // instead of 0.06 s). The non-incremental path (no push) runs the
      // qfaufbv preprocessing chain, which blows up on row.store
      // obligations (24.8 s against 0.33 s pushed). So z3 gets relevancy 0
      // and one push, never popped: the solver is dropped after the query.
      // Yices runs its checks without a time limit (warned below)
      auto mkCheckSolver = [&]() -> std::unique_ptr<sea::solver::Solver> {
        sea::solver::Limits cl;
        if (backend != Backend::Yices)
          cl.timeoutMs = ms;
        cl.rlimit = seamCheckRlimit;
        sea::solver::SolverConfig cc = solverConfig;
        cc.z3Relevancy0Push = true;
        return sea::solver::makeSolver(efac, auxBackend(), cl, cc);
      };
      if (backend == Backend::Yices && ms)
        sea::diag::warn("seam.check-no-timeout",
                        "--seam-check-timeout is not supported for Yices: "
                        "its checks run without a time limit");
      if (!mkCheckSolver())
        return;
      for (size_t k = 0; k < m; ++k) {
        const expr::RewriteTrail::Firing &f = fs[m == n ? k : k * n / m];
        const expr::RewriteTrail::Context &c = trail.context(f.ctx);
        // the expansion of a fill: its bytes (0: not one)
        uint64_t fillBytes = 0;
        if (expr::isOpX<expr::SELECT>(f.lhs) &&
            expr::isOpX<expr::MEM_FILL>(f.lhs->arg(0)) &&
            StringRef(trail.rulesOf(f)).split(',').first == "row.mfill-expand")
          fillBytes = expr::op::array::fillBytes(f.lhs->arg(0)).size();
        if (fillBytes > expr::kFillExpandCheckCap) {
          ++covered;
          os << "seam-check-covered: id=" << f.id
             << " rules=" << trail.rulesOf(f) << " bytes=" << fillBytes
             << " theorem=RangeExpr.eval_mfill_eq_fillStores\n";
          continue;
        }
        std::string why;
        expr::Expr prem = sem.firingPremise(trail, f, why);
        if (!prem) {
          ++unexpr;
          sea::diag::warn("seam.check-unexpressible",
                          "--seam-check: the premise of firing " + Twine(f.id) +
                              " (" + trail.rulesOf(f) + ") cannot be stated: " +
                              why + "; not counted as valid");
          os << "seam-check-unexpressible: id=" << f.id
             << " rules=" << trail.rulesOf(f) << " why=" << why << "\n";
          continue;
        }
        // the premise goes through the same boundary as the two sides: a
        // range length or an address in it may read a memory-operation term
        // (a loaded length, --seam-row-expand=0)
        prem = sem.solverTerm(prem, why);
        if (!prem) {
          ++unexpr;
          sea::diag::warn("seam.check-unexpressible",
                          "--seam-check: the premise of firing " + Twine(f.id) +
                              " (" + trail.rulesOf(f) +
                              ") has no solver form: " + why +
                              "; not counted as valid");
          os << "seam-check-unexpressible: id=" << f.id
             << " rules=" << trail.rulesOf(f) << " why=" << why << "\n";
          continue;
        }
        // a premise no assignment satisfies would make every firing valid
        if (!expr::isOpX<expr::TRUE>(prem)) {
          std::unique_ptr<sea::solver::Solver> cs = mkCheckSolver();
          if (!cs)
            return;
          sea::Stopwatch pwatch;
          sea::solver::SolverResult pr =
              cs->add(prem) ? cs->check() : sea::solver::SolverResult::UNKNOWN;
          if (pr != sea::solver::SolverResult::SAT &&
              pr != sea::solver::SolverResult::UNSAT) {
            // the premise's satisfiability is undecided (rlimit, timeout,
            // a term the solver refused): the validity query would be
            // vacuous if the premise were unsat, so it is not run, and the
            // firing is never valid
            const bool viaRlimit =
                auxBackend() == Backend::Z3 &&
                hitRlimit(*cs, seamCheckRlimit, seamCheckTimeout,
                          pwatch.seconds());
            if (fillBytes) {
              ++failed;
              os << "seam-check-failed: id=" << f.id
                 << " rules=" << trail.rulesOf(f) << " bytes=" << fillBytes
                 << " reason=premise-unknown\n";
              continue;
            }
            ++unknown;
            if (viaRlimit)
              ++unknownRlimit;
            os << "seam-check-unknown: id=" << f.id
               << " rules=" << trail.rulesOf(f) << " reason=premise-unknown"
               << (viaRlimit ? " premise-reason=rlimit" : "") << "\n";
            continue;
          }
          if (pr == sea::solver::SolverResult::UNSAT) {
            // premise-false, fail closed: no dead-path filter (whether an
            // execution performs the firing's accesses would have to be
            // decided on terms the firing cannot have rewritten)
            ++premiseFalse;
            sea::diag::warn(
                "seam.check-premise-false",
                "--seam-check: the premise of firing " + Twine(f.id) + " (" +
                    trail.rulesOf(f) +
                    ") is false on every execution; not counted as valid");
            SmallVector<const char *, 2> pn;
            expr::RewriteTrail::premiseNames(f.premises, pn);
            os << "seam-check-premise-false: id=" << f.id
               << " rules=" << trail.rulesOf(f) << " premises=";
            if (pn.empty())
              os << "none";
            for (size_t i = 0; i < pn.size(); ++i)
              os << (i ? "," : "") << pn[i];
            os << " op=" << c.kind << " loc=" << (c.loc.empty() ? "-" : c.loc)
               << "\n";
            os << "seam-check-lhs: " << expr::RewriteTrail::text(f.lhs) << "\n";
            os << "seam-check-rhs: " << expr::RewriteTrail::text(f.rhs) << "\n";
            continue;
          }
        }
        // both sides through the boundary (semantics only); a side it
        // refuses (a memory-operation term not under a read) is
        // unexpressible, never valid
        expr::Expr diff = sem.firingObligation(f, why);
        if (!diff) {
          ++unexpr;
          sea::diag::warn(
              "seam.check-unexpressible",
              "--seam-check: firing " + Twine(f.id) + " (" + trail.rulesOf(f) +
                  ") has no solver form: " + why + "; not counted as valid");
          os << "seam-check-unexpressible: id=" << f.id
             << " rules=" << trail.rulesOf(f) << " why=" << why << "\n";
          continue;
        }
        expr::Expr q = expr::mk<expr::AND>(prem, diff);
        std::unique_ptr<sea::solver::Solver> cs = mkCheckSolver();
        if (!cs)
          return;
        sea::Stopwatch qwatch;
        sea::solver::SolverResult res =
            cs->add(q) ? cs->check() : sea::solver::SolverResult::UNKNOWN;
        if (seamCheckCost) {
          // the query's own solver (a fresh one): its count is the query's
          std::optional<uint64_t> rl = cs->rlimit_count();
          os << "seam-check-cost: id=" << f.id
             << " rlimit=" << (rl ? std::to_string(*rl) : std::string("-"))
             << " time=" << format("%.3f", qwatch.seconds()) << "\n";
        }
        if (res == sea::solver::SolverResult::UNSAT) {
          ++valid;
          continue;
        }
        if (res != sea::solver::SolverResult::SAT && fillBytes) {
          // an expansion within the cap must be proved
          ++failed;
          os << "seam-check-failed: id=" << f.id
             << " rules=" << trail.rulesOf(f) << " bytes=" << fillBytes
             << " reason=unknown\n";
          continue;
        }
        if (res != sea::solver::SolverResult::SAT) {
          ++unknown;
          const bool viaRlimit = auxBackend() == Backend::Z3 &&
                                 hitRlimit(*cs, seamCheckRlimit,
                                           seamCheckTimeout, qwatch.seconds());
          if (viaRlimit)
            ++unknownRlimit;
          os << "seam-check-unknown: id=" << f.id
             << " rules=" << trail.rulesOf(f)
             << (viaRlimit ? " reason=rlimit" : "") << "\n";
          continue;
        }
        ++invalid;
        SmallVector<const char *, 2> pn;
        expr::RewriteTrail::premiseNames(f.premises, pn);
        os << "seam-check-invalid: id=" << f.id << " rules=" << trail.rulesOf(f)
           << " premises=";
        if (pn.empty())
          os << "none";
        for (size_t i = 0; i < pn.size(); ++i)
          os << (i ? "," : "") << pn[i];
        os << " op=" << c.kind << " loc=" << (c.loc.empty() ? "-" : c.loc)
           << "\n";
        os << "seam-check-lhs: " << expr::RewriteTrail::text(f.lhs) << "\n";
        os << "seam-check-rhs: " << expr::RewriteTrail::text(f.rhs) << "\n";
        // the query as SMT-LIB (z3's printer, whatever the solver)
        auto printer = sea::solver::makeSolver(efac, Backend::Z3);
        printer->add(q);
        std::string smt;
        raw_string_ostream ss(smt);
        // (not a --smt2 query: no smt2.nonportable warnings)
        printer->to_smt_lib(ss, sea::solver::Smt2Dialect::Native,
                            /*warn=*/false);
        for (StringRef rest = ss.str(); !rest.empty();) {
          auto [line, tail] = rest.split('\n');
          rest = tail;
          os << "seam-check-smt: " << line << "\n";
        }
      }
      os << "seam-check: firings=" << n
         << " checked=" << (valid + invalid + unknown + failed)
         << " valid=" << valid << " invalid=" << invalid
         << " unknown=" << unknown << " unexpressible=" << unexpr
         << " covered=" << covered << " failed=" << failed;
      if (seamCheckRlimit)
        os << " unknown-rlimit=" << unknownRlimit;
      os << " premise-false=" << premiseFalse;
      os << "\n";
      checkInvalid += invalid + failed + premiseFalse;
      checkPremiseFalse += premiseFalse;
    };

    // --narrow-offsets: each narrowed index against its representative
    // (--seam-check or --narrow-check; no rule trail needed)
    auto runNarrowCheck = [&]() {
      // --narrow-offsets: for each narrowed index i = base + S (the query's,
      // before the lowering), the premise bound: under the layout and the
      // A-INB of each of its read addresses a (inBounds(a, 1): what the
      // executing load's A-INB gives for the byte it reads), S <u 2^k;
      // `layout && inb && !(S <u 2^k)` must be unsat. That then i' = base +
      // zext(low_k(S)) = i is the LowBits lemma (its unit test; proved in
      // seam-lean), not checked per run. It proves inb => S < 2^k, never
      // inb itself (the discharge of A-INB is a bounds check of the program).
      if ((!checkOn && !narrowCheck) || !narrowOn || !ackOn)
        return;
      raw_string_ostream os(checkReport);
      // a fresh solver per obligation (released after it), bounded by z3's
      // resource limit (deterministic), not by time
      auto mkCheckSolver = [&]() -> std::unique_ptr<sea::solver::Solver> {
        sea::solver::Limits cl;
        cl.rlimit = narrowCheckRlimit;
        sea::solver::SolverConfig cc = solverConfig;
        // the solver's default configuration (no push): the obligations are
        // bit-vector arithmetic that its preprocessing settles
        return sea::solver::makeSolver(efac, auxBackend(), cl, cc);
      };
      uint64_t nValid = 0, nInvalid = 0, nUnknown = 0, nUnexpr = 0;
      uint64_t nSyntactic = 0; // of nValid: the bound is a premise conjunct
      expr::Expr layout = sem.layoutFacts();
      std::unordered_map<expr::ENode *, expr::Expr> narrowFree;
      // the indices the lowering narrowed (an eligible index it did not:
      // vc.narrow-skip-shape, or an array it kept)
      std::unordered_set<expr::ENode *> narrowedKeys;
      for (const auto &kv : ack.narrowedSelects())
        narrowedKeys.insert(kv.second.select->arg(1));
      uint64_t nNarrowed = 0, nNotNarrowed = 0;
      for (const NarrowSite &site : narrowSites) {
        if (!narrowedKeys.count(site.key.get())) {
          ++nNotNarrowed;
          os << "narrow-check-not-narrowed: index="
             << expr::RewriteTrail::text(site.key, 300) << "\n";
          continue;
        }
        ++nNarrowed;
        unsigned w = ack.lowBits().width(site.key);
        expr::Expr rest;
        if (!w ||
            !expr::Ackermannizer::splitBase(site.key, site.base, w, rest)) {
          ++nUnexpr;
          os << "narrow-check-unexpressible: index="
             << expr::RewriteTrail::text(site.key, 300) << " why=shape\n";
          continue;
        }
        // the premise bound only: S = i - base below 2^k. That i' =
        // base + zext(low_k(S)) equals i for such S is the LowBits lemma
        // (low_k rebuilt = extract(k-1, 0, S)), checked by its unit test,
        // not per run
        expr::Expr bound =
            expr::op::bv::bvnum(expr::mpz_class(1UL) << site.k, w, efac);
        expr::ExprVector conj{layout};
        std::string why;
        bool expressible = true;
        for (const expr::Expr &a : site.addrs) {
          bool violated = false;
          expr::Expr c = sem.seamRewriter()->rules().inBounds(a, 1, violated);
          c = c ? sem.solverTerm(c, why) : c;
          if (!c || violated) {
            expressible = false;
            break;
          }
          conj.push_back(c);
        }
        if (!expressible) {
          ++nUnexpr;
          os << "narrow-check-unexpressible: index="
             << expr::RewriteTrail::text(site.key, 300) << " why=premise\n";
          continue;
        }
        conj.push_back(expr::mk<expr::NEG>(expr::mk<expr::BULT>(rest, bound)));
        std::unique_ptr<sea::solver::Solver> cs = mkCheckSolver();
        if (!cs)
          return;
        // first with the reads as free constants: valid for every value
        // of them is valid for the arrays' values (no array reasoning: the
        // obligation is about the offset arithmetic); a model of that one
        // may break the arrays' congruence, so it is checked again with
        // the reads (sat there: invalid)
        expr::Expr concrete = expr::mknary<expr::AND>(conj.begin(), conj.end());
        expr::Expr ob = concrete;
        {
          std::unordered_map<expr::ENode *, expr::Expr> memo;
          std::vector<expr::Expr> keep;
          ob = expr::ackermann_detail::rewriteDag(
              ob, memo, keep, [](expr::ENode *n) { return expr::Expr(n); },
              [&](expr::ENode *n, SmallVectorImpl<expr::Expr> &kids) {
                // a sum's summands in one order (by node id): the offset
                // of the premise and of the index are then one node
                if (expr::isOpX<expr::BADD>(n)) {
                  std::sort(kids.begin(), kids.end(),
                            [](const expr::Expr &a, const expr::Expr &b) {
                              return a->getId() < b->getId();
                            });
                  return efac.mkNary(n->op(), kids.begin(), kids.end());
                }
                if (!expr::isOpX<expr::SELECT>(n))
                  return expr::ackermann_detail::withKids(n, kids);
                unsigned wv = ack.lowBits().width(expr::Expr(n));
                auto it = narrowFree.find(n);
                if (it == narrowFree.end())
                  it = narrowFree
                           .emplace(
                               n, expr::op::bv::bvConst(
                                      expr::mkTerm<std::string>(
                                          "narrow.read." +
                                              std::to_string(narrowFree.size()),
                                          efac),
                                      wv))
                           .first;
                return it->second;
              });
        }
        // syntactic first: a premise conjunct bvule(S, c) with c < 2^k over
        // the same (canonical) S is the bound itself (the in-bounds
        // condition of a load at base + S, A-INB's `off <= size - units`);
        // z3's incremental solver bit-blasts S instead of seeing it
        // (through ites of one condition on both sides: a pointer phi's
        // offset under the ite of its leaves' conditions)
        expr::mpz_class kmax = (expr::mpz_class(1UL) << site.k);
        std::function<bool(expr::ENode *, expr::ENode *)> bounds =
            [&](expr::ENode *sv, expr::ENode *pv) -> bool {
          if (expr::isOpX<expr::AND>(pv)) {
            for (size_t q = 0; q < pv->arity(); ++q)
              if (bounds(sv, pv->arg(q)))
                return true;
            return false;
          }
          if (expr::isOpX<expr::BULE>(pv) && pv->arg(0) == sv &&
              expr::op::bv::isBvNum(expr::Expr(pv->arg(1))))
            return expr::ackermann_detail::reducedValue(
                       expr::Expr(pv->arg(1))) < kmax;
          if (expr::isOpX<expr::ITE>(sv) && expr::isOpX<expr::ITE>(pv) &&
              sv->arg(0) == pv->arg(0))
            return bounds(sv->arg(1), pv->arg(1)) &&
                   bounds(sv->arg(2), pv->arg(2));
          return false;
        };
        bool syntactic = false;
        if (expr::isOpX<expr::AND>(ob) && ob->arity() >= 2) {
          expr::Expr last(ob->arg(ob->arity() - 1)); // !(S <u 2^k)
          if (expr::isOpX<expr::NEG>(last) &&
              expr::isOpX<expr::BULT>(last->arg(0)))
            for (size_t q = 0; q + 1 < ob->arity() && !syntactic; ++q)
              syntactic = bounds(last->arg(0)->arg(0), ob->arg(q));
        }
        if (syntactic) {
          ++nValid;
          ++nSyntactic;
          continue;
        }
        bool added = cs->add(ob);
        sea::solver::SolverResult res =
            added ? cs->check() : sea::solver::SolverResult::UNKNOWN;
        // no timeout is set: a canceled check ran out of the rlimit
        bool rlimitHit = added && res == sea::solver::SolverResult::UNKNOWN &&
                         hitRlimit(*cs, narrowCheckRlimit, 0, 0);
        if (res == sea::solver::SolverResult::SAT) {
          std::unique_ptr<sea::solver::Solver> cc = mkCheckSolver();
          if (!cc)
            return;
          bool cadded = cc->add(concrete);
          res = cadded ? cc->check() : sea::solver::SolverResult::UNKNOWN;
          rlimitHit = cadded && res == sea::solver::SolverResult::UNKNOWN &&
                      hitRlimit(*cc, narrowCheckRlimit, 0, 0);
        }
        if (res == sea::solver::SolverResult::UNSAT) {
          ++nValid;
        } else if (res == sea::solver::SolverResult::SAT) {
          ++nInvalid;
          os << "narrow-check-invalid: index="
             << expr::RewriteTrail::text(site.key, 300) << " k=" << site.k
             << "\n";
        } else {
          ++nUnknown;
          os << "narrow-check-unknown: index="
             << expr::RewriteTrail::text(site.key, 300)
             << (rlimitHit ? " reason=rlimit" : "") << "\n";
        }
      }
      os << "narrow-check: indices=" << nNarrowed
         << " checked=" << (nValid + nInvalid + nUnknown) << " valid=" << nValid
         << " invalid=" << nInvalid << " unknown=" << nUnknown
         << " unexpressible=" << nUnexpr << " not-narrowed=" << nNotNarrowed
         << " syntactic=" << nSyntactic << "\n";
      checkInvalid += nInvalid;
      if (narrowCheck)
        narrowUnproven += nUnknown + nUnexpr;
    };
    if (terms) {
      // the query of the solver, in the arena term format
      // (docs/design/ArenaFormat.md): z3's predicates outside the format
      // (mul overflow, bvredor / bvredand) in their exact portable form
      // (Smt2Dialect.hh, as --smt2-dialect=portable); then the Boolean /
      // bit-vector layer only: an array, a lambda, an uninterpreted
      // function or another operator the format has no row for stops
      // with vc.terms-not-bv
      expr::ExprVector qs{query};
      sea::solver::Smt2Scan native =
          sea::solver::smt2Scan(qs, sea::solver::Smt2Dialect::Native);
      expr::ExprVector ps{query};
      sea::solver::smt2Scan(ps, sea::solver::Smt2Dialect::Portable);
      std::string text;
      raw_string_ostream ts(text);
      expr::arena::TermsError terr;
      expr::arena::TermsWritten tw;
      if (!expr::arena::writeExprTerms(ts, efac, {ps.front()}, true, terr, &tw,
                                       termsArrays)) {
        if (terr.kind == "terms.not-bv")
          sea::diag::error(
              "vc.terms-not-bv",
              terr.msg +
                  " (--terms needs a pure bit-vector query: memory as "
                  "arrays without --seam, --mem=lambda, a read SeaM leaves "
                  "to an array, uninterpreted functions are not; "
                  "--smt2 prints such a query)");
        else
          sea::diag::error("vc." + terr.kind, terr.msg);
        return Status::Error;
      }
      ts.flush();
      if (gOut->jsonl()) {
        sea::out::Record rec("terms");
        rec.text = text;
        if (StringRef(rec.text).ends_with("\n"))
          rec.text.pop_back();
        gOut->emit(rec);
      } else {
        outs() << text;
      }
      gOut->flush();
      {
        sea::stats::Report r;
        vcLines(r);
        r.line("terms.nodes").value(tw.nodes);
        // the constructs written in their portable form
        llvm::SmallVector<std::string, 4> expanded;
        sea::solver::Smt2Scan after =
            sea::solver::smt2Scan(ps, sea::solver::Smt2Dialect::Native);
        for (const sea::solver::Smt2Construct &c : native.left)
          if (llvm::none_of(after.left,
                            [&](const auto &a) { return a.name == c.name; }))
            r.line("terms.expanded").value(c.name);
        r.print(statOut(), false);
      }
      printSeamStats(statOut());
      runSeamCheck();
      runNarrowCheck();
      runEqAudit();
      return Answer::None;
    }
    if (smt2) {
      // the block ids of each guard (kBlockIdsAttr), as SMT-LIB comments:
      // `; sea.block-ids <guard> <id>,<id>...` (utils/query-diff.py's
      // Skolem hints); none for a program without them
      auto blockIdLines = [&](raw_ostream &os) {
        for (Block &bb : program.getBody()) {
          ArrayAttr ids = sea::blockIdsOf(&bb);
          expr::Expr g = ids ? vcgen.guard(&bb) : expr::Expr();
          if (!g)
            continue;
          std::ostringstream gs;
          gs << *g;
          os << "; sea.block-ids " << gs.str() << " ";
          llvm::interleave(
              ids, os,
              [&](Attribute a) { os << cast<StringAttr>(a).getValue(); }, ",");
          os << "\n";
        }
      };
      if (gOut->jsonl()) {
        // the query is one record
        sea::out::Record rec("smt2");
        raw_string_ostream qs(rec.text);
        unrollBoundComment(qs);
        solver->to_smt_lib(qs, smt2Dialect);
        blockIdLines(qs);
        if (StringRef(rec.text).ends_with("\n"))
          rec.text.pop_back();
        gOut->emit(rec);
      } else {
        unrollBoundComment(outs());
        solver->to_smt_lib(outs(), smt2Dialect);
        blockIdLines(outs());
      }
      gOut->flush();
      {
        // no BRUNCH_STAT lines with --smt2 (as before the port)
        sea::stats::Report r;
        vcLines(r);
        r.print(statOut(), false);
      }
      printSeamStats(statOut());
      runSeamCheck();
      runNarrowCheck();
      runEqAudit();
      return Answer::None;
    }

    auto emitResult = [&](StringRef v) {
      // a part's answer (the verdict of a split comes after its parts)
      if (splitOn) {
        splitPart.result = v.str();
        printStats([&](sea::stats::Report &r) {
          r.line("split.part-result").value(v);
          resultLine(r, v);
        });
        return;
      }
      // a failed --seam-check / unproven --narrow-check (run before the
      // solve) makes the status 5 / 7: no verdict
      if ((v == "sat" || v == "unsat") && (checkInvalid || narrowUnproven))
        v = "unknown";
      // --unroll-check-cuts: an unsat is settled by the cut check, at the
      // end of the run
      if (v == "unsat" && unrollCheckCuts) {
        cutCheckDue = true;
        return;
      }
      emitResultRecord(v);
    };
    {
      sea::out::Record rec("program");
      rec.str("name", program.getSymName());
      rec.text = ("program: @" + program.getSymName()).str();
      gOut->emit(rec);
    }
    {
      sea::stats::Report r;
      vcLines(r);
      r.print(vout(), brunchStats);
    }
    // the base registry (SeaM), in allocation order
    for (const expr::ObjectBase &o : vcgen.baseRegistry().objects()) {
      sea::out::Record rec("object");
      // id: the object's name in every record (print, memread); symbol:
      // the VC constant of its base
      rec.str("id", o.name)
          .str("symbol", "obj." + o.name)
          .num("order", o.order)
          .str("objkind", o.kind)
          .integer("base", o.base)
          .integer("size", o.size)
          .num("align", o.align);
      raw_string_ostream os(rec.text);
      os << "object: name=obj." << o.name << " order=" << o.order
         << " kind=" << o.kind << " base=";
      o.base.print(os, /*isSigned=*/false);
      os << " size=";
      o.size.print(os, /*isSigned=*/false);
      os << " align=" << o.align;
      gOut->emit(rec);
    }
    printSeamStats(vout());
    if (splitOn) {
      splitPart.vcSeconds = vcSeconds;
      auto get = [](const std::map<std::string, uint64_t> &m, const char *k) {
        auto it = m.find(k);
        return it == m.end() ? uint64_t(0) : it->second;
      };
      splitPart.aliasOpen = get(aliasOpen, "all");
      splitPart.aliasOpenPairs = get(aliasOpenPairs, "all");
      splitPart.memopOpen = get(memOpOpen, "all");
      splitPart.rows = 0;
      if (const expr::RewriteStats *st = sem.seamStats())
        for (const auto &kv : st->rules)
          if (kv.first().starts_with("row."))
            splitPart.rows += kv.second;
      splitPart.ackOn = ackOn;
      splitPart.ackReads = ack.stats().reads;
      splitPart.ackPairs = ack.stats().pairs;
      splitPart.ackConstraints = ack.stats().constraints;
      splitPart.dag = expr::dagSize(query);
    }
    if (vcgenOnly) {
      // the VC is generated and checked; no solver of the query (and none
      // of the check on the run's solver: --seam-check). --eq-audit runs:
      // its checks are its own z3 instance with their own timeout, on terms
      // of the VC only
      runEqAudit();
      runNarrowCheck();
      if (checkOn)
        sea::diag::warn("vc.vcgen-only-check-skipped",
                        "--seam-check does not run: --vcgen-only skips it");
      emitResult("none");
      return Answer::None;
    }
    runSeamCheck();
    runNarrowCheck();
    runEqAudit();
    if (reach) {
      // the reach queries (lib/VC/Reach.cpp); the solver above holds the
      // query. --reach-rlimit is z3's (refused for other backends)
      auto limitSolver = [&](sea::solver::Solver &s) {
        if (!reachRlimit)
          return;
        sea::solver::Limits rl;
        rl.rlimit = reachRlimit;
        rl.timeoutMs = solveTimeout * 1000;
        sea::solver::setLimits(s, rl, solverConfig);
      };
      // a retry a model asked for (withModel returned kReachRerun)
      std::optional<RetryReason> reachRetry;
      sea::ReachHooks hooks;
      bool first = true;
      hooks.makeSolver = [&]() -> std::unique_ptr<sea::solver::Solver> {
        std::unique_ptr<sea::solver::Solver> s;
        if (first) {
          first = false;
          s = std::move(solver);
        } else {
          s = makeSolver(/*limits=*/true);
          if (s && !s->add(query))
            s = nullptr;
        }
        if (s)
          limitSolver(*s);
        return s;
      };
      // the model of the replay: as for a counterexample (below)
      hooks.withModel =
          [&](sea::solver::Solver &s,
              llvm::function_ref<void(sea::solver::Model &)> use) -> int {
        auto inner = s.get_model();
        // a model that puts two reads whose constraint the stride rule
        // dropped at one index breaks a GEP promise; under --reach every
        // query is run again without the rule (a counterexample is not)
        if (ackOn && strideOn && ack.stats().stridePairs) {
          expr::AckermannModel probe(*inner, ack);
          for (size_t a = 0; a < ack.arrays().size(); ++a)
            (void)probe.function(a);
          if (probe.strideBroken()) {
            sea::diag::warn("vc.ack-stride-reach-retry",
                            "the model breaks a GEP promise the stride rule "
                            "relied on (a wrapping offset: UB in LLVM); "
                            "running again without --ack-stride");
            reachRetry = RetryReason::StridePromise;
            return sea::kReachRerun;
          }
        }
        expr::ReadCellsModel cells(*inner, query);
        std::unique_ptr<expr::AckermannModel> am;
        if (lowered)
          am = std::make_unique<expr::AckermannModel>(cells, ack);
        sea::solver::Model &solved =
            am ? static_cast<sea::solver::Model &>(*am) : cells;
        std::unique_ptr<expr::WordsModel> wm;
        if (words && words->stats().chosen)
          wm = std::make_unique<expr::WordsModel>(solved, *words);
        sea::solver::Model &wordsOrSolved =
            wm ? static_cast<sea::solver::Model &>(*wm) : solved;
        // --fp-math=uf, sea.uf calls: the tables outermost, as for a
        // counterexample
        std::unique_ptr<expr::UfModel> um;
        if (sem.ufAny())
          um = std::make_unique<expr::UfModel>(wordsOrSolved, ufAck);
        use(um ? static_cast<sea::solver::Model &>(*um) : wordsOrSolved);
        if (um) {
          for (size_t f = 0; f < ufAck.functions().size(); ++f)
            (void)um->function(f);
          if (um->inconsistent()) {
            sea::diag::error("vc.uf-inconsistent",
                             "the model of the lowered query gives an "
                             "uninterpreted function two values at one "
                             "argument: a bug in the lowering of "
                             "uninterpreted functions");
            return 2;
          }
        }
        if (am && am->inconsistent()) {
          sea::diag::error("vc.ackermann-inconsistent",
                           am->ownBroken()
                               ? ownBrokenMessage
                               : "the model of the lowered query is not a "
                                 "function on an array: a bug in the "
                                 "Ackermann lowering");
          return 2;
        }
        return 0;
      };
      // z3 says `canceled` for both limits: the rlimit unless the check took
      // the time of --timeout
      if (z3Family())
        hooks.reasonUnknown = [](sea::solver::Solver &s,
                                 double sec) -> std::string {
          if (hitRlimit(s, reachRlimit, solveTimeout, sec))
            return "rlimit";
          return s.reason_unknown();
        };
      sea::ReachOptions ropts;
      // concrete runs first leave mostly unreachable targets, which a
      // fresh solver per target proves faster; =true still applies
      const bool incremental = reachIncremental.getNumOccurrences() ||
                                       (reachCorpus.empty() && !reachFuzz)
                                   ? bool(reachIncremental)
                                   : false;
      ropts.incremental = incremental;
      ropts.modelRuns = reachModelRuns;
      ropts.order = reachOrder;
      ropts.witnessDir = reachWitness;
      ropts.programPath = inputFilename;
      ropts.linkFiles.assign(linkFiles.begin(), linkFiles.end());
      ropts.linkOverrideUf = linkOverrideUf;
      ropts.lowered = lower;
      ropts.lemmas = loweredLemmas;
      ropts.plantMismatch = reachPlant == "mismatch";
      ropts.query = reachQuery;
      ropts.addr0IsNull = addr0IsNull;
      ropts.memhavocNullNoop = memhavocNull == MemhavocNull::Noop;
      if (inb && abstractModule)
        for (auto p : abstractModule->getOps<sea::ProgramOp>())
          if (p.getSymName() == program.getSymName())
            ropts.abstractProgram = p;
      // kind=: the selected kinds; covers only when they add targets or
      // are alone (bare --reach on a program without covers: kind=checks)
      sea::ReachKinds shown = reachKinds;
      if (shown.covers && inputCovers[program.getSymName().str()].empty() &&
          (shown.checks || shown.blocks || shown.failures))
        shown.covers = false;
      vout() << "reach.config: kind=" << shown.text()
             << " solver=" << (incremental ? "incremental" : "separate")
             << " rlimit=" << reachRlimit << " splits=" << reachSplits
             << " model-runs=" << (reachModelRuns ? 1 : 0) << " order="
             << (reachOrder == sea::ReachOrder::Deepest ? "deepest"
                                                        : "program");
      if (!reachQuery)
        vout() << " query=0";
      if (reachAll)
        vout() << " only=" << reachTargets.size() << "/" << *reachAll;
      if (reachRuns)
        vout() << " corpus=" << reachRuns->seedTrials << " fuzz=" << reachFuzz;
      vout() << "\n";
      std::vector<std::string> reachVerdicts;
      std::vector<bool> reachUfModel;
      if (unrollCheckCuts) {
        ropts.verdicts = &reachVerdicts;
        ropts.ufModel = &reachUfModel;
      }
      Phase reachPhase("reach");
      int rc =
          sea::runReach(program, reachTargets, vcgen, query, sem, ctx, ropts,
                        hooks, *gOut, reachRuns ? &*reachRuns : nullptr);
      // reach has answered: a budget never replaces its targets
      if (gMemWatch)
        gMemWatch->disarm();
      SEA_PHASE_END(reachPhase).kv("targets", reachTargets.size());
      printArenaStats();
      // --unroll-check-cuts: the cuts are targets of this run (Unroll.md,
      // "Composition with a job")
      if (unrollCheckCuts)
        rc = writeReachedCuts(sea::cutcheck::reachAnswer(
            cutList, sea::reachTargetOps(reachTargets), reachVerdicts, rc,
            &cutAnswer, *gOut, reachUfModel));
      if (reachRetry)
        return RunOutcome::retry(*reachRetry);
      return sea::vcrun::statusOf(rc);
    }
    Phase solvePhase("solve");
    sea::Stopwatch solveClock;
    sea::solver::SolverResult res = sea::solver::SolverResult::UNKNOWN;
    // --ack-relax: the rounds (a fresh solver each); the solver of the
    // answer becomes `solver`, or the whole query's after the last round
    std::optional<expr::AckRelaxOutcome> relaxOut;
    // the time of the solve that decided; the whole time is solveSec
    std::optional<double> decidingSec;
    bool relaxTimedOut = false; // --ack-relax: --timeout of the loop expired
    if (relaxOn) {
      sea::Stopwatch relaxClock;
      const bool incremental = ackRelaxMode == AckRelaxMode::Incremental;
      std::unique_ptr<sea::solver::Solver> last;
      bool addFailed = false;
      // --timeout bounds the whole loop: each solve gets what is left
      unsigned solvesDone = 0;
      auto leftMs = [&]() -> unsigned {
        const double left = solveTimeout * 1000.0 - solveClock.seconds() * 1000;
        return left < 1 ? 1 : unsigned(left);
      };
      // an unknown round that ran to its own deadline (z3 can stop just
      // before the loop's budget is gone) is a timeout
      bool roundTimedOut = false;
      auto expired = [&]() {
        if (roundTimedOut)
          return true;
        if (ackRelaxTestExpire && solvesDone >= ackRelaxTestExpire)
          return true;
        return solveTimeout && solveClock.seconds() >= solveTimeout;
      };
      // incremental: the candidates asserted into `last` so far; z3's counts
      // before this check (rlimit: of the context, over every check;
      // conflicts: of z3's incremental solver, over its checks)
      std::vector<bool> asserted;
      unsigned incChecks = 0;
      uint64_t incRlimit = 0, incConflicts = 0;
      // the effort of the check `s` just ran (fresh: the solver's own;
      // incremental: this check's share of z3's running counts)
      auto effort = [&](sea::solver::Solver &s, expr::AckRelaxRound &rd) {
        rd.conflicts = s.conflicts();
        rd.rlimit = s.rlimit_count();
        if (!incremental || backend != Backend::Z3)
          return;
        // z3's combined solver: the first check runs the logic's tactic
        // (its statistics are that check's); a check after more
        // assertions runs z3's incremental solver, whose statistics
        // accumulate over its checks: `conflicts` of the SMT core, or `sat
        // conflicts` of the incremental SAT solver (z3's
        // combined_solver.cpp, smt_strategic_solver.cpp)
        if (rd.rlimit) {
          uint64_t now = *rd.rlimit;
          rd.rlimit = now >= incRlimit ? now - incRlimit : now;
          incRlimit = now;
        }
        if (incChecks++ == 0) {
          rd.engine = "tactic";
          return;
        }
        // any `sat ` statistic: z3 drops a zero count, so `sat conflicts`
        // is missing on a check without conflicts
        rd.engine = s.statistic("conflicts")         ? "smt"
                    : s.has_statistic_prefix("sat ") ? "sat"
                                                     : "incremental";
        if (rd.conflicts) {
          uint64_t now = *rd.conflicts;
          rd.conflicts = now >= incConflicts ? now - incConflicts : now;
          incConflicts = now;
        }
      };
      relaxOut = expr::runAckRelax(
          relaxQ.facts.size(), *relaxSel, ackRelaxRounds,
          [&](const std::vector<bool> &keep, std::vector<size_t> &broken) {
            expr::AckRelaxRound rd;
            ++solvesDone;
            const double roundEnd =
                solveClock.seconds() + (solveTimeout ? leftMs() / 1000.0 : 0);
            if (!incremental || !last) {
              auto s = makeSolver(/*limits=*/true, solveTimeout ? leftMs() : 0);
              if (!s || !s->add(relaxQ.build(keep))) {
                addFailed = true;
                return rd; // unknown: ends the loop
              }
              last = std::move(s);
              asserted = keep;
            } else {
              // the candidates that joined K since the last check
              for (size_t i = 0; i < keep.size(); ++i)
                if (keep[i] && !asserted[i]) {
                  if (!last->add(relaxQ.facts[i])) {
                    addFailed = true;
                    return rd;
                  }
                  asserted[i] = true;
                }
            }
            sea::Stopwatch w;
            rd.result = last->check();
            rd.seconds = w.seconds();
            // an error the backend reported (diag::error): the run stops
            if (rd.result == sea::solver::SolverResult::ERROR) {
              addFailed = true;
              rd.result = sea::solver::SolverResult::UNKNOWN;
              return rd;
            }
            if (solveTimeout &&
                rd.result == sea::solver::SolverResult::UNKNOWN &&
                solveClock.seconds() >= roundEnd - 0.05)
              roundTimedOut = true;
            effort(*last, rd);
            if (rd.result == sea::solver::SolverResult::SAT) {
              auto m = last->get_model();
              broken = expr::ackRelaxBroken(ack, ack.constraints(), keep, *m,
                                            rd.unevaluated);
            }
            return rd;
          },
          expired);
      if (addFailed)
        return Status::Error;
      using Stop = expr::AckRelaxOutcome::Stop;
      // after the last round: the whole query, on the solver that has it
      // (incremental: the rounds' solver, given the candidates left)
      std::optional<expr::AckRelaxRound> fallback;
      if (relaxOut->stop == Stop::Timeout) {
        // the budget is gone: unknown, no further solve; the solver is
        // the last solve's (--ack-relax-smt2 writes its query; the stats
        // below are still printed)
        relaxTimedOut = true;
        if (last)
          solver = std::move(last);
        if (!relaxOut->rounds.empty())
          decidingSec = relaxOut->rounds.back().seconds;
      } else if (relaxOut->stop != Stop::Rounds) {
        solver = std::move(last);
        res = relaxOut->rounds.back().result;
        decidingSec = relaxOut->rounds.back().seconds;
      } else {
        sea::diag::warn("vc.ack-relax-fallback",
                        Twine(relaxOut->rounds.size()) +
                            " relaxed round(s) (--ack-relax-rounds) without "
                            "an answer: solving the whole query");
        if (incremental && last) {
          for (size_t i = 0; i < asserted.size(); ++i)
            if (!asserted[i] && !last->add(relaxQ.facts[i]))
              return Status::Error;
          solver = std::move(last);
        }
        last.reset();
        if (!incremental && solveTimeout) {
          // the whole query, with what is left of the budget
          solver = makeSolver(/*limits=*/true, leftMs());
          if (!solver || !solver->add(query))
            return Status::Error;
        }
        fallback.emplace();
        fallback->kept = relaxQ.facts.size();
        sea::Stopwatch w;
        res = solver->check();
        fallback->seconds = w.seconds();
        decidingSec = fallback->seconds;
        fallback->result = res;
        effort(*solver, *fallback);
      }
      const double relaxSec = relaxClock.seconds();
      {
        // the outcome first, then each round (broken: the omitted
        // constraints its model breaks, all added to the next round)
        sea::stats::Report r;
        if (incremental)
          r.line("vc.ack-relax-mode").value("incremental");
        r.line("vc.ack-relax-stop")
            .value(expr::AckRelaxOutcome::stopName(relaxOut->stop))
            .brunch(sea::stats::Brunch::Value);
        r.line("vc.ack-relax-rounds")
            .value(relaxOut->rounds.size())
            .brunch(sea::stats::Brunch::Value);
        r.line("vc.ack-relax-kept")
            .value(relaxOut->kept())
            .brunch(sea::stats::Brunch::Value);
        uint64_t conflictSum = 0;
        bool haveConflicts = false;
        std::vector<expr::AckRelaxRound> all = relaxOut->rounds;
        if (fallback)
          all.push_back(*fallback);
        for (size_t i = 0; i < all.size(); ++i) {
          const expr::AckRelaxRound &rd = all[i];
          auto &l = r.line("vc.ack-relax-round");
          if (fallback && i + 1 == all.size())
            l.value("fallback");
          else
            l.value(i + 1);
          l.kv("kept", rd.kept);
          l.kv("result", rd.result == sea::solver::SolverResult::SAT ? "sat"
                         : rd.result == sea::solver::SolverResult::UNSAT
                             ? "unsat"
                             : "unknown");
          l.kv("broken", rd.broken);
          if (rd.unevaluated)
            l.kv("unevaluated", rd.unevaluated);
          if (rd.conflicts) {
            l.kv("conflicts", *rd.conflicts);
            conflictSum += *rd.conflicts;
            haveConflicts = true;
          }
          if (rd.rlimit)
            l.kv("rlimit", *rd.rlimit);
          if (!rd.engine.empty())
            l.kv("engine", rd.engine);
          l.kv("time", llvm::formatv("{0:f3}", rd.seconds).str());
        }
        if (haveConflicts)
          r.line("vc.ack-relax-conflicts")
              .value(conflictSum)
              .brunch(sea::stats::Brunch::Value);
        // fresh: no line (its output stays what it was); solve-time is the
        // time of the rounds in both modes
        if (incremental)
          r.line("vc.ack-relax-time")
              .seconds(relaxSec)
              .brunch(sea::stats::Brunch::Value);
        r.print(vout(), brunchStats);
      }
      if (!ackRelaxSmt2.empty() && !consistencyRun &&
          failed(sea::writeFileAtomic(
              ackRelaxSmt2,
              [&](llvm::raw_ostream &os) {
                solver->to_smt_lib(os, smt2Dialect);
                return success();
              },
              "vc.ack-relax-smt2", "--ack-relax-smt2")))
        return Status::Error;
    } else {
      res = solver->check();
    }
    // an error the backend reported (diag::error): no verdict, the run
    // stops
    if (res == sea::solver::SolverResult::ERROR)
      return Status::Error;
    // read once: the log, solve-time and the split line show one value
    const double solveSec = solveClock.seconds();
    SEA_LOG(logSolve, sea::log::Flow)
        .kv("backend", sea::solver::backendName(backend))
        .kv("result", res == sea::solver::SolverResult::SAT     ? "sat"
                      : res == sea::solver::SolverResult::UNSAT ? "unsat"
                                                                : "unknown")
        .kv("time", solveSec)
        .kv("nodes-made", efac.nodesMade());
    // a verdict is never replaced by a budget hit: the budgets bound
    // encoding and solving (replay is bounded by --mem-limit only)
    if (gMemWatch && (res == sea::solver::SolverResult::SAT ||
                      res == sea::solver::SolverResult::UNSAT))
      gMemWatch->disarm();
    SEA_PHASE_END(solvePhase);
    splitPart.solveSeconds = solveSec;
    {
      // the solver's lines; BRUNCH_STAT solve-time only
      sea::stats::Report r;
      r.line("solve-time").seconds(solveSec).brunch(sea::stats::Brunch::Value);
      if (backend == Backend::Z3 && z3Tactic != "default")
        r.line("solver.z3-tactic").value(z3Tactic);
      if (backend == Backend::Z3 && !z3Logic.empty())
        r.line("solver.z3-logic").value(z3Logic);
      if (backend == Backend::Z3)
        for (const std::string &kv : z3Params)
          r.line("solver.z3-param").value(kv);
      // z3's peak allocation in this process (MB), and the limit of the
      // QF_BV tactic's steps after bit-blasting (warning
      // smt.aig-limit-exceeded, sea::z3NoteTacticSatCheck); not after a
      // memory-out (z3 is at its limit, and the outcome says so)
      if (z3Family() && solver->reason_unknown() != "memout")
        if (std::optional<uint64_t> mb = solver->statistic("max memory")) {
          auto &l = r.line("smt.z3-max-memory-mb").value(*mb);
          if (std::optional<uint64_t> lim = sea::z3AigMaxMemory())
            l.kv("aig-max-memory", *lim);
        }
      if (backend == Backend::Yices) {
        if (!yicesLogic.empty())
          r.line("solver.yices-logic").value(yicesLogic);
        for (const std::string &kv : yicesConfig)
          r.line("solver.yices-config").value(kv);
        for (const std::string &kv : yicesParams)
          r.line("solver.yices-param").value(kv);
      }
      // the solver's answer; the run's `result:` is the settled one (a sat
      // only once its replay confirms it)
      r.line("solver-answer")
          .value(res == sea::solver::SolverResult::SAT     ? "sat"
                 : res == sea::solver::SolverResult::UNSAT ? "unsat"
                                                           : "unknown");
      gSolverReached = true;
      r.print(vout(), brunchStats);
    }
    printArenaStats();
    // a consistency run's answer, no replay
    if (consistencyRun)
      return res == sea::solver::SolverResult::SAT     ? Answer::Sat
             : res == sea::solver::SolverResult::UNSAT ? Answer::Unsat
                                                       : Answer::Unknown;
    if (res == sea::solver::SolverResult::UNSAT) {
      // axiom instances in the query: the verdict waits for the
      // consistency query (one query, not a split part, a --reach run or
      // a cut check, whose unsat answers are settled elsewhere)
      const bool withInstances = !sem.axiomSidePositions().empty();
      const char *skipped = !withInstances || !ufAxiomsConsistency ? nullptr
                            : splitOn                              ? "split"
                            : unrollCheckCuts ? "unroll-check-cuts"
                            : checkOn || narrowCheck || auditOn ? "check-mode"
                                                                : nullptr;
      const bool consistencyDue =
          withInstances && ufAxiomsConsistency && !skipped;
      if (skipped)
        vout() << "uf.axioms-consistency: skipped reason=" << skipped << "\n";
      if (!consistencyDue)
        emitResult("unsat");
      sea::stats::Report r;
      if (sem.ptrIntChecking() && sem.companionChecked())
        r.line("seam.ptrint").value("holds");
      r.print(vout(), brunchStats);
      return consistencyDue ? RunOutcome::consistencyDue()
                            : RunOutcome(Answer::Unsat);
    }
    if (res != sea::solver::SolverResult::SAT) {
      emitResult("unknown");
      // why, when a limit of the run explains it: the backend's reason
      // (z3, Yices' watchdog); else the time spent reached --timeout; for
      // Bitwuzla (complete for the VC's logics) an unknown under
      // --mem-limit within the time is the memory limit
      std::string why = solver->reason_unknown();
      const bool timedOut =
          relaxTimedOut ||
          (solveTimeout && (why == "timeout" ||
                            decidingSec.value_or(solveSec) >= solveTimeout));
      const bool memHit = memLimit && !timedOut &&
                          (why == "memout" || backend == Backend::Bitwuzla);
      {
        // each line's BRUNCH_STAT line right after it
        sea::stats::Report r;
        if (timedOut)
          r.line("solve-timeout")
              .value("true")
              .brunch(sea::stats::Brunch::Value);
        if (memHit) {
          r.line("mem-limit").value("hit").brunch(sea::stats::Brunch::Value);
          // the solver's own limit: in solve (the new-handler's note line)
          r.line("mem-limit-phase").value("solve");
        }
        r.printEach(vout(), brunchStats);
      }
      // where to go next: the split targets, when the normalized query
      // has open alias questions to attribute, or else Ackermann
      // constraints (--split-candidates attributes the read indices; not a
      // split run, whose parts say which case is hard)
      if (hintQuery) {
        uint64_t open = 0;
        std::unordered_set<expr::ENode *> seen;
        std::vector<expr::ENode *> stack{hintQuery.get()};
        while (!stack.empty()) {
          expr::ENode *n = stack.back();
          stack.pop_back();
          if (!seen.insert(n).second)
            continue;
          if (expr::isOpX<expr::IS_OVERLAP>(n))
            ++open;
          for (size_t i = 0; i < n->arity(); ++i)
            stack.push_back(n->arg(i));
        }
        const uint64_t ackConstraints = ackOn ? ack.stats().constraints : 0;
        if (open || ackConstraints) {
          sea::out::Record rec("hint");
          rec.str("topic", "split").num("open_aliases", open);
          rec.text = "hint: split: open-aliases=" + std::to_string(open);
          if (!open) {
            rec.num("ackermann_constraints", ackConstraints);
            rec.text +=
                " ackermann-constraints=" + std::to_string(ackConstraints);
          }
          rec.str("option", "--split-candidates");
          rec.text += "; rerun with --split-candidates to list split targets "
                      "(no solver)";
          gOut->emit(rec);
        }
      }
      gOut->flush();
      // a limit of the solve: --timeout, or the solver's own time or
      // resource limit (z3's rlimit, --z3-param=rlimit=<n>; an incremental
      // z3 solver says canceled, normalized to timeout, for both)
      const bool limitHit =
          !memHit && (timedOut || why == "timeout" ||
                      why.find("resource limit") != std::string::npos);
      if (limitHit) {
        std::string limit;
        if (timedOut)
          limit = "--timeout=" + std::to_string(solveTimeout) + " s" +
                  (relaxTimedOut ? " (the --ack-relax rounds)" : "");
        else if (why == "timeout")
          limit = "the solver's own time or resource limit (reason: timeout)";
        else
          limit = "the solver's resource limit (reason: " + why + ")";
        warnSolveLimit(
            sea::ArithStats(query, origins, /*withConds=*/false).brief(), limit,
            ackOn && ack.stats().lowered > 0);
      } else if (!memHit) {
        sea::diag::warn("vc.unknown",
                        "the solver returned unknown" +
                            (why.empty() ? std::string() : " (" + why + ")"));
      }
      return Answer::Unknown;
    }
    // the stride rule: a model that puts two reads whose constraint it
    // dropped at one index breaks a GEP promise (or a wide access's
    // A-NOWRAP). The promises are trusted front-end facts, so the model is
    // an answer: sat, judged by its replay below (docs/design/PtrIndex.md
    // section 5). Counted here, before the result (the arrays are built
    // eagerly: AckermannModel)
    uint64_t strideBroken = 0;
    if (ackOn && strideOn && ack.stats().stridePairs) {
      auto probeSolver = solver->get_model();
      sea::TrailModel probeInner(*probeSolver, trailElim);
      expr::AckermannModel probe(probeInner, ack);
      for (size_t a = 0; a < ack.arrays().size(); ++a)
        (void)probe.function(a);
      {
        sea::stats::Report r;
        r.line("vc.ackermann-stride-idle").value(probe.strideIdle());
        // reads taken as executed for want of conditions: everywhere (a
        // load's walk stopped) / at indices with too many conditions
        r.line("vc.ackermann-stride-exec-unknown")
            .value(uint64_t(sem.seamRewriter() &&
                            sem.seamRewriter()->rules().ownExecIncomplete()));
        r.line("vc.ackermann-stride-exec-overflow")
            .value(accessOrigins.execOverflow);
        r.print(vout(), brunchStats);
      }
      strideBroken = probe.strideBroken();
      if (strideBroken) {
        sea::stats::Report r;
        r.line("vc.ackermann-stride-broken").value(strideBroken);
        r.print(vout(), brunchStats);
      }
    }
    if (sem.companionAssumed()) {
      sea::diag::warn("vc.ptrint-sat",
                      "sat under A-PTRINT (--ptr-companion=assume): the "
                      "counterexample may rest on the premise; running "
                      "again with --ptr-companion=exact");
      return RunOutcome::retry(RetryReason::SatUnderPtrInt);
    }
    if (sem.ptrIntChecking() && sem.companionChecked())
      printStats([](sea::stats::Report &r) {
        r.line("seam.ptrint").value("not discharged");
      });
    // the answer settles with the replay: `result: sat` when the run
    // confirms it (status 0), `result: unknown` on every other exit (the
    // status and its error say why: 1 replay-impossible or an error, 2 a
    // mismatch, 4 a premise, 6 the lowering); a --mem-limit hit in the
    // replay prints its own `result: unknown`
    auto settleSat = [&](Status status) -> RunOutcome {
      emitResult(status == Status::Ok ? "sat" : "unknown");
      gOut->flush();
      if (status == Status::Ok)
        return Answer::Sat;
      return status;
    };

    auto solverModel = solver->get_model();
    // --vc-fold-top-eqs: the model extended by the trail (a model of the
    // query before the eliminations)
    sea::TopConstEliminator noTrail;
    sea::TrailModel trailModel(*solverModel,
                               modelTrailPlantSkip ? noTrail : trailElim);
    // the cells of the solver's arrays no constraint reads: defaults
    // (`..` in prints, docs/design/Print.md)
    expr::ReadCellsModel model(trailModel, query);
    // with the lowering, the arrays are rebuilt from the model of the lowered
    // query: every evaluation (replay, validation) reads them through it
    std::unique_ptr<expr::AckermannModel> ackModel;
    if (lowered)
      ackModel = std::make_unique<expr::AckermannModel>(model, ack);
    sea::solver::Model &loweredModel =
        ackModel ? static_cast<sea::solver::Model &>(*ackModel) : model;
    // --simplify-ackermann: the reduced arrays from their cells
    std::unique_ptr<expr::flatarr::AckermannReductionModel> ackRedModel;
    if (ackReduction && !ackReduction->arrays().empty())
      ackRedModel = std::make_unique<expr::flatarr::AckermannReductionModel>(
          loweredModel, *ackReduction,
          [&sem](const expr::Expr &e) { return sem.solverTerm(e); });
    sea::solver::Model &solvedModel =
        ackRedModel ? static_cast<sea::solver::Model &>(*ackRedModel)
                    : loweredModel;
    // initial words: the byte arrays read back from the word arrays
    std::unique_ptr<expr::WordsModel> wordsModel;
    if (words && words->stats().chosen)
      wordsModel = std::make_unique<expr::WordsModel>(solvedModel, *words);
    sea::solver::Model &wordsOrSolved =
        wordsModel ? static_cast<sea::solver::Model &>(*wordsModel)
                   : solvedModel;
    // --fp-math=uf: each uninterpreted function a finite table from the
    // model (UfModel), outermost: every evaluation of a term with an
    // application, and run A's values of the abstracted ops, read through
    // it
    std::unique_ptr<expr::UfModel> ufModel;
    if (sem.ufAny())
      ufModel = std::make_unique<expr::UfModel>(wordsOrSolved, ufAck);
    sea::solver::Model &replayModel =
        ufModel ? static_cast<sea::solver::Model &>(*ufModel) : wordsOrSolved;
    Phase replayPhase("replay");
    if (memLimitPlantReplay && memLimit)
      memLimitHit();
    sea::ReplayResult replay = sea::replayAndValidate(
        program, replayModel, sem, ctx, addr0IsNull,
        memhavocNull == MemhavocNull::Noop, replayPerturb);
    SEA_PHASE_END(replayPhase)
        .kv("status", sea::stringifyRunStatus(replay.run.status))
        .kv("checked", replay.checked)
        .kv("mismatches", replay.mismatches.size())
        .kv("validated", replay.mismatches.empty());
    if (wordsModel)
      vout() << "words.model: decoded=" << wordsModel->decoded()
             << " defaulted=" << wordsModel->defaulted() << "\n";
    // --ack-own: a model whose only inconsistencies are pairs the ownership
    // drop dropped is excused when the replayed run confirms the answer (it
    // fails the assertion, every value validated): the sat rests on that run,
    // not on the model's arrays. Anything else keeps status 2 (or 4).
    uint64_t ownExcused = 0;
    if (ackModel && ackModel->ownBroken() &&
        ackModel->inconsistent() == ackModel->ownBroken() &&
        !(sem.ptrIntChecking() && sem.companionChecked()) &&
        replay.run.status == sea::RunStatus::AssertFailed &&
        replay.mismatches.empty())
      ownExcused = ackModel->ownBroken();
    if (ackRedModel) {
      vout() << "ackred.model: inconsistent=" << ackRedModel->inconsistent()
             << "\n";
      if (ackRedModel->inconsistent())
        sea::diag::error("vc.ack-reduction-inconsistent",
                         "the model of the reduced query puts two cells of "
                         "one array at one index with different values: a "
                         "bug in the Ackermann reduction");
    }
    // under --fp-math=uf always, also when no application is left in the
    // query (run A's values of the abstracted ops are then all defaults)
    if (ufModel) {
      for (size_t f = 0; f < ufAck.functions().size(); ++f)
        (void)ufModel->function(f);
      vout() << "vc.uf-model: defaulted=" << ufModel->defaulted()
             << " inconsistent=" << ufModel->inconsistent() << "\n";
      if (ufModel->inconsistent())
        sea::diag::error("vc.uf-inconsistent",
                         "the model of the lowered query gives an "
                         "uninterpreted function two values at one argument: "
                         "a bug in the lowering of uninterpreted functions");
    }
    if (ackModel) {
      vout() << "vc.ackermann-model: defaulted=" << ackModel->defaulted()
             << " inconsistent=" << ackModel->inconsistent();
      if (strideOn)
        vout() << " stride-broken=" << ackModel->strideBroken();
      if (ownDropOn)
        vout() << " own-broken=" << ackModel->ownBroken()
               << " own-excused=" << ownExcused;
      vout() << "\n";
      if (ownExcused)
        sea::diag::warn("vc.ack-own-collision-excused",
                        Twine(ownExcused) +
                            " read pair(s) whose constraint --ack-own or "
                            "--ack-arm dropped "
                            "are at one index with different cells in the "
                            "model (reads that do not execute, or whose guard "
                            "is false); the replayed run fails the assertion "
                            "and validates, so the counterexample is that run");
      else if (ackModel->inconsistent())
        sea::diag::error("vc.ackermann-inconsistent",
                         ackModel->ownBroken()
                             ? ownBrokenMessage
                             : "the model of the lowered query is not a "
                               "function on an array: a bug in the Ackermann "
                               "lowering");
    }
    for (const sea::CellRead &cr : replay.run.cellReads) {
      sea::out::Record rec("memread");
      rec.num("site", sea::memSiteOf(cr.siteOp));
      if (!cr.ctx.empty())
        rec.str("ctx", sea::ctxText(cr.ctx));
      rec.integer("addr", cr.addr)
          .num("width", cr.value.getBitWidth())
          .integer("value", cr.value);
      raw_string_ostream os(rec.text);
      os << "memread: site=" << sea::memSiteOf(cr.siteOp);
      if (!cr.ctx.empty())
        os << " ctx=" << sea::ctxText(cr.ctx);
      os << " addr=";
      cr.addr.print(os, /*isSigned=*/false);
      os << " width=" << cr.value.getBitWidth() << " value=";
      cr.value.print(os, /*isSigned=*/false);
      if (std::string obj = sea::locateAddress(replay.run.objects, cr.addr);
          !obj.empty()) {
        os << " obj=" << obj;
        rec.add(sea::locateAddressFields(replay.run.objects, cr.addr));
      }
      gOut->emit(rec);
    }
    for (sea::NondetRead &rd : replay.run.reads) {
      sea::out::Record rec("nondet");
      rec.num("site", rd.site);
      if (!rd.ctx.empty())
        rec.str("ctx", sea::ctxText(rd.ctx));
      rec.str("callee", rd.callee)
          .num("width", rd.value.getBitWidth())
          .integer("value", rd.value);
      raw_string_ostream os(rec.text);
      os << "nondet: site=" << rd.site;
      if (!rd.ctx.empty())
        os << " ctx=" << sea::ctxText(rd.ctx);
      os << " callee=" << rd.callee << " width=" << rd.value.getBitWidth()
         << " value=";
      rd.value.print(os, /*isSigned=*/false);
      gOut->emit(rec);
    }
    // the status line stays exactly `replay: <status>` (harnesses compare
    // it); the location is a line of its own
    // jsonl: one `replay` record of these lines
    bool assertFailed = replay.run.status == sea::RunStatus::AssertFailed;
    {
      sea::out::Record rec("replay");
      rec.str("status", sea::stringifyRunStatus(replay.run.status));
      raw_string_ostream os(rec.text);
      os << "replay: " << sea::stringifyRunStatus(replay.run.status);
      if (assertFailed && replay.run.failLoc) {
        if (std::string l = sea::formatLoc(*replay.run.failLoc); !l.empty())
          os << "\nreplay: assert-at: " << l;
        sea::addLocFields(rec, "at", *replay.run.failLoc);
      }
      if (std::optional<Location> stop = sea::stopLocOf(replay.run)) {
        std::string l;
        raw_string_ostream ls(l);
        ls << *stop;
        os << "\nat: " << l;
        rec.str("loc", l);
      }
      if (assertFailed) {
        std::string ctx;
        raw_string_ostream cs(ctx);
        sea::printAssertContext(cs, "replay: ", replay.run);
        if (!ctx.empty())
          os << "\n" << StringRef(ctx).drop_back();
        if (replay.run.assertLoc)
          sea::addLocFields(rec, "op", *replay.run.assertLoc);
        if (!replay.run.assertCtx.empty())
          rec.str("assert_ctx", sea::ctxText(replay.run.assertCtx));
        sea::addPathFields(rec, replay.run.branchPath);
      }
      if (!replay.run.message.empty()) {
        os << "\nmessage: " << replay.run.message;
        rec.str("message", replay.run.message);
      }
      gOut->emit(rec);
    }
    // the program's prints: a run of their own on the same model (the
    // validation run skips them; docs/design/Print.md)
    bool hasPrints = false;
    program.walk([&](Operation *op) { hasPrints |= sea::isPrintOp(op); });
    if (hasPrints && printMode != sea::PrintMode::Off) {
      sea::RunOptions printOptions;
      printOptions.printLimit = printLimit;
      printOptions.addr0IsNull = addr0IsNull;
      printOptions.memhavocNullNoop = memhavocNull == MemhavocNull::Noop;
      sea::RunResult printed =
          sea::replayPrints(program, replayModel, sem, ctx, printOptions);
      sea::printPrintRecords(*gOut, printed, printMode, printLocs);
    }
    {
      sea::out::Record rec("validate");
      rec.num("checked", replay.checked)
          .num("mismatches", replay.mismatches.size())
          .num("dontcare", replay.dontCare);
      raw_string_ostream os(rec.text);
      os << "validate: checked=" << replay.checked
         << " mismatches=" << replay.mismatches.size()
         << " dontcare=" << replay.dontCare;
      gOut->emit(rec);
    }
    // reads of earlier memory versions (Mem-SSA no-clobber claims): checked
    // by the validation above, so a count, not a warning per op
    if (!replay.run.earlierVersionLoads.empty())
      vout() << "interp.earlier-version-loads: "
             << replay.run.earlierVersionLoads.size() << "\n";
    if (!replay.run.earlierVersionMemmoves.empty())
      vout() << "interp.earlier-version-memmoves: "
             << replay.run.earlierVersionMemmoves.size() << "\n";
    for (const sea::ValueMismatch &m : replay.mismatches) {
      sea::out::Record rec("mismatch");
      std::string where, ty;
      raw_string_ostream ws(where), ts(ty);
      printValue(ws, m.value);
      ts << m.value.getType();
      rec.str("def", where).str("type", ty).integer("interp", m.interp);
      raw_string_ostream os(rec.text);
      os << "mismatch: " << where << " interp=";
      m.interp.print(os, /*isSigned=*/false);
      os << " model=";
      if (m.model) {
        m.model->print(os, /*isSigned=*/false);
        rec.integer("model", *m.model);
      } else {
        os << "none";
        rec.set("model", "null");
      }
      // an address: the object it points into (a location, by range)
      if (isa<sea::AddrType>(m.value.getType()))
        if (std::string obj = sea::locateAddress(replay.run.objects, m.interp);
            !obj.empty()) {
          os << " obj=" << obj;
          rec.add(sea::locateAddressFields(replay.run.objects, m.interp));
        }
      gOut->emit(rec);
    }
    // a mismatch explained by the program's own Mem-SSA no-clobber claim
    // (Memory.md): a load of an earlier version read a clobbered cell (one
    // line per location: a load split into cells keeps its location). A
    // memmove from an earlier version that a mismatch depends on only may
    // have copied one: its claim is not checked per cell (Memory.md).
    SmallVector<Operation *> noClobber = sea::noClobberSuspects(replay);
    size_t noClobberLoads = llvm::count_if(
        noClobber, [](Operation *op) { return !isa<sea::MemMoveOp>(op); });
    llvm::StringSet<> noClobberLocs;
    for (Operation *load : noClobber) {
      sea::out::Record rec("no-clobber-violated");
      std::string where;
      raw_string_ostream ws(where);
      if (std::optional<FileLineColLoc> l = sea::fileLocOf(load->getLoc()))
        sea::printFileLoc(ws, *l);
      else
        ws << load->getLoc();
      if (!noClobberLocs.insert(where).second)
        continue;
      rec.str("loc", where);
      raw_string_ostream os(rec.text);
      os << "replay: no-clobber-violated: " << where;
      if (isa<sea::MemMoveOp>(load))
        os << " (a memmove from an earlier memory version that a mismatched "
              "value depends on: it may have copied cells overwritten since; "
              "its no-clobber claim is not checked per cell)";
      else
        os << " (a load of an earlier memory version read a cell overwritten "
              "since; the program's Mem-SSA no-clobber claim fails here)";
      gOut->emit(rec);
    }
    // --ptr-companion=check: the query's property is the A-PTRINT guard of
    // every split pointer load, not the program's assertions; the replay
    // checks the guards on the run (PtrIntObservation) and names each that
    // fails: the stored pointer differs (A-PTRINT violated), or no pointer
    // was stored at the cell (A-PTRINT names none: not discharged)
    const bool ptrIntCheck = sem.ptrIntChecking() && sem.companionChecked();
    unsigned ptrIntViolated = 0, ptrIntUnstored = 0;
    if (ptrIntCheck) {
      for (const sea::PtrIntObservation &o : replay.ptrInt) {
        if (o.holds())
          continue;
        (o.stored ? ptrIntViolated : ptrIntUnstored)++;
        const char *what = o.stored ? "violated" : "unstored";
        sea::out::Record rec("ptrint");
        rec.str("status", what);
        raw_string_ostream os(rec.text);
        os << "seam.ptrint-" << what << ": ";
        std::string l = sea::formatLoc(o.fromBits->getLoc());
        if (l.empty()) {
          raw_string_ostream ls(l);
          ls << o.fromBits->getLoc();
        }
        os << l;
        rec.str("at", l);
        os << " addr=";
        o.addr.print(os, /*isSigned=*/false);
        rec.integer("addr", o.addr);
        if (std::string obj = sea::locateAddress(replay.run.objects, o.addr);
            !obj.empty()) {
          os << " obj=" << obj;
          rec.add(sea::locateAddressFields(replay.run.objects, o.addr));
        }
        os << " bits=";
        o.bits.print(os, /*isSigned=*/false);
        rec.integer("bits", o.bits);
        if (o.stored) {
          os << " stored=";
          o.stored->print(os, /*isSigned=*/false);
          rec.integer("stored", *o.stored);
        }
        gOut->emit(rec);
      }
      sea::out::Record rec("ptrint-replay");
      rec.num("loads", replay.ptrInt.size())
          .num("holds", replay.ptrInt.size() - ptrIntViolated - ptrIntUnstored)
          .num("violated", ptrIntViolated)
          .num("unstored", ptrIntUnstored);
      raw_string_ostream os(rec.text);
      os << "seam.ptrint-replay: loads=" << replay.ptrInt.size()
         << " holds=" << replay.ptrInt.size() - ptrIntViolated - ptrIntUnstored
         << " violated=" << ptrIntViolated << " unstored=" << ptrIntUnstored;
      gOut->emit(rec);
    }
    // what the sat claims, seen on the run: an assertion fails, or (the
    // A-PTRINT discharge) a split load's guard fails
    const bool claimSeen =
        ptrIntCheck ? ptrIntViolated + ptrIntUnstored > 0
                    : replay.run.status == sea::RunStatus::AssertFailed;
    gOut->flush();
    // A failed replay under the premises: if the model's inputs make the
    // abstract program access memory outside an object, the program has a
    // memory-safety error and the sat may be an artifact of a violated
    // premise (conditional soundness: the answer holds only for executions
    // that satisfy them). This tests bounds (A-INB, which implies the
    // premises), not separation: a run whose access only lands in a gap
    // keeps A-NULL, and A-SEP unless another provenance reaches the same
    // cell, and is labelled here as well (a VC bug would hide behind
    // it; a separation check of the run is a follow-up). Discharging the
    // premises is a separate memory-safety check's work.
    bool replayFailed = replay.run.status == sea::RunStatus::Error ||
                        !replay.mismatches.empty() || !claimSeen;
    // --ack-stride: a failed replay of a model that puts two executed reads
    // whose constraint the stride rule dropped at one index. The solver gave
    // them different cells; the model of the arrays (AckermannModel) keeps
    // one cell per index, the first executed read's, and the run reads that
    // cell at both. So the run does not follow the solver's path: the
    // assertion holds (replay: halted) or an assume that needed the other
    // value blocks (validate: mismatches=0 in both). Their offsets are never
    // equal as integers, so one of their GEPs breaks its nusw / nuw promise,
    // and its poison reaches the address of one of the two reads (directly
    // or through memory); the interpreter reports the break at that access
    // (RunResult::ptrIndexBroken). The promises are trusted: the answer is
    // sat on a run that breaks one (docs/design/PtrIndex.md section 5).
    // Any promise the run breaks at an access gives that answer, also one
    // that is not at either read of a colliding pair: a broken premise is
    // the answer. The classification does not tie the break to the failed
    // replay, so (as for A-INB, vc.seam-inb-spurious) status 4 can hide a VC
    // bug on such a run. It also wins over the Mem-SSA no-clobber
    // explanation of a mismatch (replay: no-clobber-violated, printed above,
    // status 2 otherwise). The access reported is the run's first.
    if (replayFailed && strideBroken) {
      if (Operation *gep = replay.run.ptrIndexBrokenAt) {
        auto locText = [](Location l) {
          std::string at = sea::formatLoc(l);
          if (at.empty()) {
            raw_string_ostream ls(at);
            ls << l;
          }
          return at;
        };
        std::string at = locText(gep->getLoc());
        Operation *access = replay.run.ptrIndexBrokenAccess;
        std::string accessAt = locText(access->getLoc());
        std::string accessName = access->getName().getStringRef().str();
        const bool viaMem = replay.run.ptrIndexBrokenViaMemory;
        // brokenPtrIndexPromise's text: "<nusw|nuw>: <what> (P<k>)"; an
        // inbounds GEP breaks its nusw part
        StringRef text = replay.run.ptrIndexBrokenWhat;
        StringRef flag = text.split(':').first;
        if (flag == "nusw")
          if (auto pi = dyn_cast<sea::PtrIndexOp>(gep); pi && pi.getInbounds())
            flag = "inbounds";
        StringRef part = text.rsplit('(').second.rtrim(')');
        vout() << "vc.ack-stride-promise-broken: " << at << " promise=" << part
               << " what=" << flag << " breaks=" << replay.run.ptrIndexBroken
               << " via-memory=" << (viaMem ? 1 : 0) << "\n";
        vout() << "vc.ack-stride-promise-broken-access: " << accessName << " "
               << accessAt << "\n";
        gOut->flush();
        sea::diag::error(
            "vc.ack-stride-promise-broken",
            "sat, but the model's run does not confirm the answer, and it "
            "breaks the front-end promise of the GEP at " +
                at + " (sea.ptr.index " + text + "): the " + accessName +
                " at " + accessAt + " uses its pointer as its address" +
                (viaMem ? " (the pointer went through memory)" : "") +
                ". It is the first access of this run whose address carries "
                "a broken promise; the stride rule (--ack-stride) trusts GEP "
                "promises, so this run is the answer. For a counterexample "
                "that keeps the promises, remove the promise of that GEP from "
                "the input, or strip all GEP promises, and check again",
            gep->getLoc());
        return settleSat(Status::PremiseBroken);
      }
      // no GEP promise broken in the run: a premise of the rule's K or
      // size-0 firings (A-INB, checked below), else the replay errors below
    }
    // --narrow-offsets: a failed replay of a model in which a narrowed read's
    // index i differs from its narrowed index i' (the model reads the cell
    // at i', a run at i). If that read executes, its load leaves its object
    // (A-INB does not hold); the answer rests on it: inconclusive, as for
    // vc.seam-inb-spurious (docs/design/Ackermann.md, "Narrowed offsets").
    if (replayFailed && ackModel && !ack.narrowedSelects().empty()) {
      std::vector<const expr::Ackermannizer::NarrowedSelect *> ns;
      for (const auto &kv : ack.narrowedSelects())
        ns.push_back(&kv.second);
      std::sort(ns.begin(), ns.end(), [](const auto *a, const auto *b) {
        return a->select->getId() < b->select->getId();
      });
      uint64_t differ = 0;
      std::string first;
      for (const auto *n : ns) {
        expr::Expr vi = model.eval(n->index, /*complete=*/true);
        expr::Expr vn = model.eval(n->narrowed, /*complete=*/true);
        if (!vi || !vn || !expr::op::bv::is_bvnum(vi) ||
            !expr::op::bv::is_bvnum(vn) ||
            expr::ackermann_detail::reducedValue(vi) ==
                expr::ackermann_detail::reducedValue(vn))
          continue;
        if (!differ++) {
          raw_string_ostream fs(first);
          fs << expr::RewriteTrail::text(n->index, 300) << " = "
             << expr::ackermann_detail::reducedValue(vi).to_string()
             << ", narrowed "
             << expr::ackermann_detail::reducedValue(vn).to_string();
        }
      }
      if (differ) {
        vout() << "seam.narrow-inb-violation: reads=" << differ
               << " first: " << first << "\n";
        gOut->flush();
        sea::diag::error(
            "vc.narrow-inb-spurious",
            "sat, but the counterexample does not replay, and in the model " +
                Twine(differ) +
                " narrowed read(s) lie outside their object (index != its "
                "narrowed index): the answer rests on A-INB "
                "(--narrow-offsets), which a run that executes such a load "
                "breaks; inconclusive (a memory-safety check of the program "
                "discharges A-INB; without --narrow-offsets the VC does not "
                "use it)");
        return settleSat(Status::PremiseBroken);
      }
    }
    if (replayFailed && inb && abstractProgram) {
      sea::ProgramOp absProg = abstractProgram;
      // nondet sites are stable across the lowering. Cells of nondet
      // memories are addresses in the model, not object offsets, so they are
      // not given: a run that reads one stops (Missing::Error) and decides
      // nothing. A run that reads none is the model's execution (same
      // inputs, deterministic), so a memory-safety error in it is the
      // model's own.
      sea::InputSource inputs(sea::InputSource::Missing::Error);
      for (const sea::NondetRead &rd : replay.run.reads) {
        llvm::SmallString<32> text;
        rd.value.toStringUnsigned(text);
        inputs.set(rd.site, sea::ctxText(rd.ctx), std::string(text));
      }
      // --fp-math=uf: the replay's values of the abstracted ops (the
      // model's tables)
      if (!replay.run.ufReads.empty())
        inputs.useUfTable(replay.run.ufReads);
      sea::RunOptions absOptions;
      absOptions.addr0IsNull = addr0IsNull;
      absOptions.memhavocNullNoop = memhavocNull == MemhavocNull::Noop;
      sea::RunResult abs = sea::interpret(absProg, inputs, absOptions);
      {
        sea::assume::Ledger used;
        used.useRun(abs);
        sea::stats::Report r;
        used.report(r);
        r.print(vout(), /*brunch=*/false);
      }
      if (sea::isOutOfObjectAccess(abs)) {
        vout() << "seam.inb-violation: " << abs.message << "\n";
        if (abs.at)
          vout() << "seam.inb-violation-at: " << abs.at->getLoc() << "\n";
        gOut->flush();
        // --fp-math=uf: the run took the abstracted ops' values from the
        // model's tables, so the access is the program's only if the
        // functions take those values
        const bool ufTableRun = !replay.run.ufReads.empty();
        sea::diag::error(
            "vc.seam-inb-spurious",
            std::string("sat, but the counterexample does not replay: the "
                        "program accesses memory outside an object with these "
                        "inputs") +
                (ufTableRun ? " and the model's values of uninterpreted "
                              "functions (math ops under --fp-math=uf, "
                              "whose declared values may differ; sea.uf "
                              "calls)"
                            : "") +
                ", so A-INB does not hold, and the premises --seam assumes "
                "(A-SEP, A-NULL) may not; the answer is inconclusive and " +
                (ufTableRun ? "the program has a memory-safety error if "
                              "the functions take it there"
                            : "the program has a memory-safety error") +
                " (a separate memory-safety check of the program discharges "
                "them; --seam-premises=0 drops them from the VC only, not "
                "from the lowering's dropped memhavocs, assume.a-sep)",
            abs.at ? std::optional<Location>(abs.at->getLoc()) : std::nullopt);
        return settleSat(Status::PremiseBroken);
      }
      vout() << "seam.inb-violation: undetermined ("
             << sea::stringifyRunStatus(abs.status)
             << (abs.message.empty() ? "" : ": " + abs.message) << ")\n";
      gOut->flush();
    }
    // The interpreter could not run the program (e.g. memory updates that are
    // not in place): no counterexample, but no evidence of a VC bug either.
    // The step limit is the same: the run did not finish, which says
    // nothing about the VC (a sea.box.set of many cells runs its body once
    // per cell).
    // A value mismatch or a claim seen before the cut-off still decides
    // (below); only a run that shows neither is unconfirmed.
    if (replay.run.status == sea::RunStatus::Error ||
        (replay.run.status == sea::RunStatus::StepLimit &&
         replay.mismatches.empty() && !claimSeen)) {
      gResultReason = "replay-impossible";
      sea::diag::error(
          "vc.replay-impossible",
          "sat, but the counterexample cannot be replayed: " +
              (replay.run.status == sea::RunStatus::StepLimit
                   ? std::string("the replayed run reached the interpreter "
                                 "step limit (e.g. a sea.box.set of many "
                                 "cells: the interpreter runs every cell)")
                   : replay.run.message),
          replay.run.at ? std::optional<Location>(replay.run.at->getLoc())
                        : std::nullopt);
      return settleSat(Status::Error);
    }
    // with initial words, a trusted `align` that does not hold makes the
    // annotated fast path read a word the bytes do not form: the word query
    // has a sat the byte query has not (SeaM-initial-words.md rev 3, point 5)
    auto noteWordsAlign = [&]() {
      if (words && words->stats().alignedByAnnotation)
        sea::diag::warn("vc.words-align-trusted",
                        Twine(words->stats().alignedByAnnotation) +
                            " word read(s) relied on a trusted `align` "
                            "(--seam-words): a wrong annotation also explains "
                            "a failed replay; check with --check-align");
    };
    if (!replay.mismatches.empty() || !claimSeen)
      noteWordsAlign();
    // --ack-stride: colliding pairs, but the run breaks no GEP promise
    const std::string strideNote =
        strideBroken ? " (" + std::to_string(strideBroken) +
                           " read pair(s) the stride rule dropped are at one "
                           "index in the model; the run breaks no GEP "
                           "promise)"
                     : "";
    if (!replay.mismatches.empty()) {
      if (noClobberLoads)
        sea::diag::error(
            "vc.replay-mismatch",
            Twine(replay.mismatches.size()) +
                " value(s) differ between the model and the interpreter: the "
                "cause is the program's Mem-SSA no-clobber claim, not the "
                "VC: " +
                Twine(noClobberLoads) +
                " load(s) of an earlier memory version read a cell overwritten "
                "since (replay: no-clobber-violated); the VC reads the version "
                "the program names");
      else if (!noClobber.empty())
        sea::diag::error(
            "vc.replay-mismatch",
            Twine(replay.mismatches.size()) +
                " value(s) differ between the model and the interpreter: a VC "
                "or interpreter bug, or the Mem-SSA no-clobber claim of " +
                Twine(noClobber.size()) +
                " memmove(s) from an earlier memory version that a mismatched "
                "value depends on (replay: no-clobber-violated; not checked "
                "per cell)" +
                strideNote);
      else
        sea::diag::error("vc.replay-mismatch",
                         Twine(replay.mismatches.size()) +
                             " value(s) differ between the model and the "
                             "interpreter: a VC or interpreter bug, or a load "
                             "of an earlier memory version whose cell was "
                             "clobbered" +
                             strideNote);
      return settleSat(Status::ReplayMismatch);
    }
    if (ptrIntCheck && !claimSeen) {
      sea::diag::error("vc.replay-no-failure",
                       "sat under --ptr-companion=check, but no split pointer "
                       "load of the replayed run fails its A-PTRINT guard "
                       "(status: " +
                           sea::stringifyRunStatus(replay.run.status) +
                           "): a VC or interpreter bug" + strideNote);
      return settleSat(Status::ReplayMismatch);
    }
    if (!ptrIntCheck && replay.run.status != sea::RunStatus::AssertFailed) {
      sea::diag::error("vc.replay-no-failure",
                       "sat, but the replayed run does not fail the "
                       "assertion (status: " +
                           sea::stringifyRunStatus(replay.run.status) +
                           "): a VC or interpreter bug" + strideNote);
      return settleSat(Status::ReplayMismatch);
    }
    if (ackModel && ackModel->inconsistent() && !ownExcused)
      return settleSat(Status::ReplayMismatch);
    if (ackRedModel && ackRedModel->inconsistent())
      return settleSat(Status::ReplayMismatch);
    if (ufModel && ufModel->inconsistent())
      return settleSat(Status::ReplayMismatch);
    // sea.uf calls (docs/design/UninterpretedFunctions.md, section 7):
    // functions known by their signature, so the answer is the one for
    // the model's function: run A's values of each (one `fnval:` line per
    // function and arguments, as sea-run prints them, so sea-run replays
    // the counterexample with the table), and the sat is marked with
    // their names (`model-only=`), whatever else follows. No run B for
    // them: run B (below) runs only for the math ops under --fp-math=uf,
    // and takes their values from the table too
    std::string modelOnlyNames;
    bool runAMath = false;
    if (ufModel) {
      runAMath = llvm::any_of(replay.run.ufReads, [](const sea::UfRead &u) {
        return sea::isFpMathUf(u.op);
      });
      for (sea::out::Record &rec :
           sea::fnvalRecords(replay.run.ufReads, &modelOnlyNames))
        gOut->emit(rec);
    }
    gUfModelAnswer = !modelOnlyNames.empty();
    auto addModelOnly = [&](sea::out::Record &rec) {
      if (modelOnlyNames.empty())
        return;
      rec.str("model_only", modelOnlyNames);
      rec.text += " model-only=" + modelOnlyNames;
    };
    if (!modelOnlyNames.empty() && !runAMath) {
      sea::out::Record rec("uf-cex");
      rec.str("value", "model");
      rec.text = "uf-cex: model";
      addModelOnly(rec);
      gOut->emit(rec);
      gOut->flush();
    }
    // --fp-math=uf (docs/design/UninterpretedFunctions.md, section 6;
    // FpMath.md, 7.3): run A (above, the model's values of the abstracted
    // ops, validated) confirms the sat for the abstraction. Run B: the same
    // inputs, each abstracted op the model's value where its declaration
    // allows it (within its ulp bound; without one, the reference) and the
    // reference elsewhere, no validation: an execution of the program's
    // declared semantics. Its assert fails: a counterexample of the program
    // (uf-cex: confirmed); it does not: unconfirmed (status 10), with the
    // table values the declaration does not allow. Premise asserts are
    // judged on run B.
    if (ufModel && runAMath) {
      sea::ReplayResult runB =
          sea::replayReal(program, replayModel, sem, ctx, addr0IsNull,
                          memhavocNull == MemhavocNull::Noop);
      // run A's applications whose model value the op's declaration does
      // not allow (outside its ulp bound of the reference; without one: not
      // the reference), once per (function, argument); run B took the
      // reference there (FpMath.md, 7.3)
      std::vector<const sea::UfRead *> diffs;
      std::vector<sea::FpBoundCheck> bounds;
      {
        std::set<std::pair<std::string, std::string>> seenArg;
        for (const sea::UfRead &u : replay.run.ufReads) {
          if (!sea::isFpMathUf(u.op))
            continue;
          if (!seenArg
                   .emplace(sea::fpMathFnName(u.op),
                            llvm::toString(u.args[0], 16, false))
                   .second)
            continue;
          sea::FpBoundCheck c = sea::checkFpBound(u.op, u.args[0], u.value);
          if (!c.within) {
            diffs.push_back(&u);
            bounds.push_back(c);
          }
        }
      }
      // an axiom instance false in run B: the answer rests on the
      // axiom, which the function this run computes does not satisfy
      // (UninterpretedFunctions.md, 9.6): status 4, as a broken premise
      if (runB.run.status == sea::RunStatus::LemmaViolated && runB.run.at &&
          sea::axiomInstanceOf(runB.run.at)) {
        gOut->flush();
        sea::diag::error("uf.axiom-violated",
                         runB.run.message +
                             " (found on the model's inputs, with the values "
                             "the ops' declarations allow; the answer rests "
                             "on this axiom)",
                         runB.run.at->getLoc());
        gResultReason = "uf-axiom-violated";
        return settleSat(Status::PremiseBroken);
      }
      const bool confirmed =
          !ptrIntCheck && runB.run.status == sea::RunStatus::AssertFailed;
      if (confirmed)
        if (auto premise = runB.run.assertOp
                               ? runB.run.assertOp->getAttrOfType<StringAttr>(
                                     sea::kPremiseAttr)
                               : StringAttr()) {
          reportPremiseFailed(premise.getValue(), *runB.run.assertOp, runB.run,
                              replayModel, sem, ctx);
          return settleSat(Status::PremiseBroken);
        }
      if (confirmed) {
        // run B's values of bounded ops other than the reference (within
        // the bound): an execution with that table, the answer depends on
        // it (no side taken: a table the declaration allows). Its rows, as
        // sea-run takes them, and the functions (`table=`)
        std::string tableNames;
        for (sea::out::Record &r :
             sea::fnvalRecords(runB.run.ufReads, &tableNames,
                               /*calls=*/false, /*math=*/true))
          gOut->emit(r);
        const bool same = runB.blocks == replay.blocks;
        sea::out::Record rec("uf-cex");
        rec.str("value", "confirmed").str("path", same ? "same" : "diverged");
        rec.text = std::string("uf-cex: confirmed path=") +
                   (same ? "same" : "diverged");
        addModelOnly(rec);
        if (!tableNames.empty()) {
          rec.str("table", tableNames);
          rec.text += " table=" + tableNames;
          gUfModelAnswer = true;
        }
        gOut->emit(rec);
        if (!same && runB.run.failLoc)
          if (std::string l = sea::formatLoc(*runB.run.failLoc); !l.empty()) {
            sea::out::Record at("uf-cex-at");
            sea::addLocFields(at, "at", *runB.run.failLoc);
            at.text = "uf-cex: assert-at: " + l;
            gOut->emit(at);
          }
        gOut->flush();
        if (originalModule)
          return settleSat(
              replayOnOriginal(replayModel, sem, ctx, runB.run, ptrIntCheck));
        return settleSat(Status::Ok);
      }
      for (size_t i = 0; i < diffs.size(); ++i) {
        const sea::UfRead &u = *diffs[i];
        std::string ty;
        raw_string_ostream ts(ty);
        ts << u.op->getResult(0).getType();
        // the op's short name (exp, log, ...), and its bound if any
        StringRef opName = u.op->getName().getStringRef();
        opName.consume_front("sea.fp.");
        std::optional<uint64_t> ulp = sea::fpUlpOf(u.op);
        sea::out::Record rec("uf-value");
        rec.str("fn", opName)
            .str("type", ty)
            .integer("arg", u.args[0])
            .integer("model", u.value)
            .integer("real", bounds[i].ref);
        if (ulp) {
          rec.num("ulp", *ulp);
          if (bounds[i].steps)
            rec.num("steps", *bounds[i].steps);
        }
        raw_string_ostream os(rec.text);
        os << "uf.value: " << opName << "(";
        u.args[0].print(os, /*isSigned=*/false);
        os << ") = ";
        u.value.print(os, /*isSigned=*/false);
        os << " real=";
        bounds[i].ref.print(os, /*isSigned=*/false);
        os << " type=" << ty;
        if (ulp) {
          os << " ulp=" << *ulp;
          if (bounds[i].steps)
            os << " steps=" << *bounds[i].steps;
        }
        // the float forms of the argument, the model's value and the
        // reference (the bits above are unsigned decimal)
        std::string fl = sea::ufCallText(u, opName, u.value);
        std::string realFl = sea::ufValueText(u, bounds[i].ref);
        rec.str("floats", fl).str("real_floats", realFl);
        os << " floats=" << fl << " real_floats=" << realFl;
        gOut->emit(rec);
      }
      sea::out::Record rec("uf-cex");
      rec.str("value", "unconfirmed")
          .num("diffs", diffs.size())
          .str("status", sea::stringifyRunStatus(runB.run.status));
      rec.text = "uf-cex: unconfirmed diffs=" + std::to_string(diffs.size()) +
                 " status=" + sea::stringifyRunStatus(runB.run.status).str();
      addModelOnly(rec);
      gOut->emit(rec);
      gOut->flush();
      sea::diag::warn(
          "uf.cex-unconfirmed",
          "the counterexample needs values the declarations of the ops do "
          "not allow (the uf.value: lines show them); an axiom "
          "(sea.lemma ... axiom) can rule them out, see sea-vc "
          "--help-page=uf");
      gResultReason = "uf-unconfirmed";
      gUfModelAnswer = true;
      return settleSat(Status::Unconfirmed);
    }
    // a premise assert failed (kPremiseAttr; --symbolic-size=assert): the run
    // breaks a premise the answer would otherwise rest on, not the
    // property; inconclusive, as a sat that breaks a premise (status 4)
    if (Operation *pa = ptrIntCheck ? nullptr : replay.run.assertOp)
      if (auto premise = pa->getAttrOfType<StringAttr>(sea::kPremiseAttr)) {
        reportPremiseFailed(premise.getValue(), *pa, replay.run, replayModel,
                            sem, ctx);
        return settleSat(Status::PremiseBroken);
      }
    if (originalModule)
      return settleSat(
          replayOnOriginal(replayModel, sem, ctx, replay.run, ptrIntCheck));
    return settleSat(Status::Ok);
  };
  // a retry no mode follows (nextMode): a bug, reported, never an answer
  auto unhandledRetry = [](RetryReason why) -> Status {
    sea::diag::error("vc.retry-unhandled",
                     "a run asks for a retry its mode does not allow (" +
                         sea::vcrun::text(why) + "): a bug in sea-vc");
    return Status::Error;
  };
  // the consistency query of the axiom instances after an unsat
  // (UninterpretedFunctions.md, 9.6): the query's side conditions without
  // the negated property. Sat: consistent. Unsat: once more without the
  // instances; sat there, every execution of the program meets an
  // instance it falsifies (the instances are local assumes: 9.2;
  // vacuous-with-axioms: the axioms contradict each other or the
  // program's facts on every path, and nothing here says which: a true
  // axiom and a program assume against it look the same); unsat there too, the
  // program's facts alone are unsat (vacuous). Neither changes the unsat:
  // a vacuity finding, warned about, as a lemma whose ensures is
  // unreachable. The runs print nothing of their own; they take the
  // mode of the run whose unsat they check (its premises, stride rule and
  // companion) and make no retry.
  auto checkAxiomConsistency = [&](const RunMode &checked) -> Status {
    auto run = [&](RunKind kind) -> RunOutcome {
      RunOutcome o = runVc(checked.as(kind));
      if (std::optional<RetryReason> why = o.retryReason())
        return unhandledRetry(*why);
      return o;
    };
    sea::Stopwatch clock;
    sea::out::Emitter quiet(llvm::nulls(), gOut->format());
    sea::out::Emitter *saved = gOut;
    gOut->flush();
    gOut = &quiet;
    RunOutcome with = run(RunKind::ConsWith);
    std::optional<RunOutcome> without;
    if (with.is(Answer::Unsat))
      without = run(RunKind::ConsWithout);
    const bool error =
        with.is(Status::Error) || (without && without->is(Status::Error));
    quiet.flush();
    gOut = saved;
    const char *answer = with.is(Answer::Sat) ? "consistent"
                         : without && without->is(Answer::Sat)
                             ? "vacuous-with-axioms"
                         : without && without->is(Answer::Unsat) ? "vacuous"
                         : error                                 ? "error"
                                                                 : "unknown";
    {
      sea::out::Record rec("uf-axioms-consistency");
      rec.str("value", answer)
          .set("time", llvm::formatv("{0:f3}", clock.seconds()).str());
      rec.text = std::string("uf.axioms-consistency: ") + answer +
                 " time=" + llvm::formatv("{0:f3}", clock.seconds()).str();
      gOut->emit(rec);
    }
    if (error)
      return Status::Error;
    if (StringRef(answer) == "vacuous-with-axioms") {
      gOut->flush();
      sea::diag::warn(
          "uf.axioms-vacuous",
          "check that the axioms do not contradict each other or the "
          "program's assumes: the query is unsat with the axiom instances "
          "and sat without them, so the axioms rule out every execution and "
          "the proof says nothing about the property "
          "(docs/design/UninterpretedFunctions.md, 9.6)");
    }
    if (StringRef(answer) == "unknown")
      sea::diag::warn("uf.axioms-consistency-unknown",
                      "the consistency query of the axiom instances is "
                      "unknown: the unsat answer stands, not checked for "
                      "vacuity under the axioms");
    emitResultRecord(checkInvalid || narrowUnproven ? "unknown" : "unsat");
    return Status::Ok;
  };
  // a mode's run with its retries (a part of a split, or the whole query):
  // the status it ends with. A retry changes the mode of this chain only;
  // the next part starts from its own.
  auto runToEnd = [&](RunMode mode) -> Status {
    for (;;) {
      RunOutcome outcome = runVc(mode);
      if (outcome.isConsistencyDue())
        return checkAxiomConsistency(mode);
      std::optional<RetryReason> why = outcome.retryReason();
      if (!why)
        return outcome.status();
      std::optional<RunMode> next = sea::vcrun::nextMode(mode, *why);
      if (!next)
        return unhandledRetry(*why);
      // the opt-in fallback (--seam-out-of-object=fallback): the lowering's
      // drops still rest on A-SEP. The stride rule stays on: its firings
      // that rest on a premise (K, size-0 bases) are off without the
      // premises.
      if (*why == RetryReason::OutOfObject && dropFreshInb)
        sea::diag::warn("vc.seam-fallback-conditional",
                        Twine("the run without the premises still rests on "
                              "A-SEP: the lowering dropped ") +
                            Twine(dropFreshInb) +
                            " memhavoc(s) that are no-ops only under A-SEP "
                            "(assume.a-sep), and an access of this program "
                            "leaves its object");
      mode = std::move(*next);
    }
  };
  RunMode startMode;
  startMode.premises = seamPremises;
  startMode.stride = ackStride;
  startMode.companion = ptrCompanion;
  Status status = Status::Ok;
  if (splitCandidatesOpt) {
    // --split-candidates: the pick run of --split-auto, listed; no split,
    // no solver
    status = [&]() -> Status {
      Status prc = runToEnd(startMode.as(RunKind::SplitPick));
      if (prc != Status::Ok)
        return prc;
      // no open question: the address candidates by the read indices that
      // hold them (--split-auto's order has nothing to rank by)
      if (llvm::all_of(splitCandidates,
                       [](const SplitCandidate &c) { return c.open == 0; }))
        std::stable_sort(splitCandidates.begin(), splitCandidates.end(),
                         [](const SplitCandidate &a, const SplitCandidate &b) {
                           return a.reads != b.reads ? a.reads > b.reads
                                                     : a.leaves > b.leaves;
                         });
      const size_t nBool = splitBoolCandidates.size();
      const size_t listed = splitCandidatesMax
                                ? std::min<size_t>(nBool, splitCandidatesMax)
                                : nBool;
      {
        std::string t = llvm::formatv("{0:f3}", splitPickSeconds).str();
        sea::out::Record rec("split-candidates");
        rec.num("open_aliases", splitOpenAliases)
            .num("leaves_candidates", splitCandidates.size())
            .num("bool_candidates", nBool)
            .num("bool_listed", listed)
            .num("bool_dropped", nBool - listed)
            .num("bool_values", splitBoolRecorded)
            .num("reads", splitReads)
            .num("same_object_open", splitSameObjectOpen)
            .num("memop_open", splitMemopOpen)
            .set("vc_time", t);
        rec.text =
            "split.candidates: open-aliases=" +
            std::to_string(splitOpenAliases) +
            " leaves-candidates=" + std::to_string(splitCandidates.size()) +
            " bool-candidates=" + std::to_string(nBool) +
            " bool-listed=" + std::to_string(listed) +
            " bool-dropped=" + std::to_string(nBool - listed) +
            " bool-values=" + std::to_string(splitBoolRecorded) +
            " reads=" + std::to_string(splitReads) +
            " same-object-open=" + std::to_string(splitSameObjectOpen) +
            " memop-open=" + std::to_string(splitMemopOpen) + " vc-time=" + t;
        gOut->emit(rec);
      }
      for (const SplitCandidate &c : splitCandidates) {
        sea::out::Record rec("split-leaves-candidate");
        rec.str("name", c.name)
            .str("loc", c.loc)
            .num("leaves", c.leaves)
            .num("unknown_leaves", c.unknownLeaves)
            .num("open_aliases", c.open)
            .num("direct", c.direct)
            .num("own", c.own)
            .num("reads", c.reads);
        rec.text = "split.leaves-candidate: name=" + c.name +
                   " leaves=" + std::to_string(c.leaves) +
                   " unknown-leaves=" + std::to_string(c.unknownLeaves) +
                   " open-aliases=" + std::to_string(c.open) +
                   " direct=" + std::to_string(c.direct) +
                   " own=" + std::to_string(c.own) +
                   " reads=" + std::to_string(c.reads) +
                   " loc=" + (c.loc.empty() ? "-" : c.loc);
        gOut->emit(rec);
      }
      for (size_t i = 0; i < listed; ++i) {
        const SplitBoolCandidate &c = splitBoolCandidates[i];
        sea::out::Record rec("split-bool-candidate");
        rec.str("name", c.name)
            .str("loc", c.loc)
            .str("target", c.guard ? "guard" : "value")
            .num("open_aliases", c.open)
            .num("addrs", c.addrs)
            .num("reads", c.reads)
            .num("cond_reads", c.condReads)
            .num("covers", c.covers)
            .str("same", c.same.empty() ? "-" : llvm::join(c.same, ","));
        rec.text = "split.bool-candidate: name=" + c.name +
                   " target=" + (c.guard ? "guard" : "value") +
                   " open-aliases=" + std::to_string(c.open) +
                   " addrs=" + std::to_string(c.addrs) +
                   " reads=" + std::to_string(c.reads) +
                   " cond-reads=" + std::to_string(c.condReads) +
                   " covers=" + std::to_string(c.covers) +
                   " same=" + (c.same.empty() ? "-" : llvm::join(c.same, ",")) +
                   " loc=" + (c.loc.empty() ? "-" : c.loc);
        gOut->emit(rec);
      }
      // the assumed i1 values that still guard a branch or select: a split
      // on one keeps only the case the assume allows
      // (vc.assumed-branches), not ranked by the query
      if (!assumedCandidates.empty()) {
        sea::ValueNames avn(program);
        for (const AssumedCandidate &c : assumedCandidates) {
          std::string name = avn.name(c.value).str();
          std::string loc = sea::formatLoc(c.value.getLoc());
          sea::out::Record rec("split-assumed-candidate");
          rec.str("name", name)
              .str("loc", loc)
              .num("assumed", c.truth ? 1 : 0)
              .num("branches", c.branches)
              .num("selects", c.selects);
          rec.text = "split.assumed-candidate: name=" + name +
                     " assumed=" + (c.truth ? "1" : "0") +
                     " branches=" + std::to_string(c.branches) +
                     " selects=" + std::to_string(c.selects) +
                     " loc=" + (loc.empty() ? "-" : loc);
          gOut->emit(rec);
        }
      }
      const size_t nArith = splitArithCandidates.size();
      const size_t arithListed =
          splitCandidatesMax ? std::min<size_t>(nArith, splitCandidatesMax)
                             : nArith;
      {
        sea::out::Record rec("split-arith-candidates");
        rec.num("arith_nodes", splitArithNodes)
            .num("int_values", splitIntRecorded)
            .num("candidates", nArith)
            .num("listed", arithListed)
            .num("dropped", nArith - arithListed);
        rec.text = "split.arith-candidates: arith-nodes=" +
                   std::to_string(splitArithNodes) +
                   " int-values=" + std::to_string(splitIntRecorded) +
                   " candidates=" + std::to_string(nArith) +
                   " listed=" + std::to_string(arithListed) +
                   " dropped=" + std::to_string(nArith - arithListed);
        gOut->emit(rec);
      }
      for (size_t i = 0; i < arithListed; ++i) {
        const SplitArithCandidate &c = splitArithCandidates[i];
        if (c.leavesCapped)
          sea::diag::warn("vc.split-max-paths",
                          "a split candidate (an ite-valued integer, " +
                              c.name +
                              ") is listed without its leaves (cases=0): "
                              "more than --split-max-paths distinct leaves");
        std::string same = c.same.empty() ? "-" : llvm::join(c.same, ",");
        sea::out::Record rec("split-arith-candidate");
        rec.str("name", c.name)
            .str("loc", c.loc)
            .str("target", c.target)
            .num("arith", c.arith)
            .num("mul", c.mul)
            .num("div", c.div)
            .num("direct", c.direct)
            .num("feeds", c.feeds)
            .num("cases", c.cases)
            .str("same", same);
        rec.text = "split.arith-candidate: name=" + c.name +
                   " target=" + c.target + " arith=" + std::to_string(c.arith) +
                   " mul=" + std::to_string(c.mul) +
                   " div=" + std::to_string(c.div) +
                   " direct=" + std::to_string(c.direct) +
                   " feeds=" + std::to_string(c.feeds) +
                   " cases=" + std::to_string(c.cases) + " same=" + same +
                   " loc=" + (c.loc.empty() ? "-" : c.loc);
        gOut->emit(rec);
      }
      emitResultRecord("none");
      gOut->flush();
      return Status::Ok;
    }();
  } else if (!splitOn) {
    status = runToEnd(startMode);
  } else {
    status = [&]() -> Status {
      // --split-auto: the pick run, then the leaves of the top candidate
      if (splitAuto) {
        Status prc = runToEnd(startMode.as(RunKind::SplitPick));
        if (prc != Status::Ok)
          return prc;
        unsigned shown = 0;
        for (const SplitCandidate &c : splitCandidates) {
          if (shown++ == 5)
            break;
          sea::out::Record rec("split-candidate");
          rec.str("name", c.name)
              .str("loc", c.loc)
              .num("leaves", c.leaves)
              .num("open_aliases", c.open);
          rec.text = "split.candidate: name=" + c.name +
                     " leaves=" + std::to_string(c.leaves) +
                     " open-aliases=" + std::to_string(c.open) +
                     " loc=" + (c.loc.empty() ? "-" : c.loc);
          gOut->emit(rec);
        }
        const SplitCandidate *pick = nullptr;
        for (const SplitCandidate &c : splitCandidates)
          if (c.open && c.leaves >= 2) {
            pick = &c;
            break;
          }
        if (!pick) {
          sea::diag::warn("vc.split-auto-none",
                          "--split-auto: no ite-valued address with at "
                          "least two leaves is behind an open alias "
                          "question");
        } else {
          for (const sea::SplitTarget &t : splitTargets)
            if (t.value == pick->value)
              pick = nullptr;
          if (pick) {
            splitTargets.push_back({sea::SplitTarget::Kind::Leaves, pick->value,
                                    nullptr, pick->name, "auto"});
            printStats([&](sea::stats::Report &r) {
              r.line("split.auto-pick").value(pick->name);
            });
          }
        }
      }
      // the parts, depth first: a run fixes the choices of its prefix and
      // takes case 0 below it; its levels give the siblings to run later
      std::vector<std::vector<unsigned>> todo{{}};
      unsigned nUnsat = 0, nSat = 0, nUnknown = 0, nNone = 0;
      unsigned nCheckUnknown = 0, nLeafStructural = 0;
      double hardest = -1;
      unsigned hardestId = 0;
      std::vector<std::string> unknownParts;
      bool stopped = false;
      while (!todo.empty()) {
        splitPrefix = std::move(todo.back());
        todo.pop_back();
        splitPart = SplitPartInfo();
        {
          sea::out::Record rec("split-part-start");
          rec.num("part", splitPartId);
          rec.text = "split.part-start: " + std::to_string(splitPartId);
          gOut->emit(rec);
          gOut->flush();
        }
        // from the start mode: a fallback in one part does not carry over
        Status prc = runToEnd(startMode);
        if (prc != Status::Ok && prc != Status::Unknown)
          return prc; // an error or a bug: stop
        const auto &lv = splitPart.levels;
        if (lv.size() < splitPrefix.size()) {
          sea::diag::error("vc.split-unstable",
                           "a part met fewer split levels than its planned "
                           "choices (the encoding is not deterministic)");
          return Status::Error;
        }
        // siblings below the prefix, deepest last (run first)
        for (size_t i = splitPrefix.size(); i < lv.size(); ++i)
          for (unsigned j = lv[i].first; j-- > 1;) {
            std::vector<unsigned> p;
            for (size_t k = 0; k < i; ++k)
              p.push_back(lv[k].second);
            p.push_back(j);
            todo.push_back(std::move(p));
          }
        {
          const SplitPartInfo &pi = splitPart;
          sea::out::Record rec("split-part");
          auto sec = [](double d) { return llvm::formatv("{0:f3}", d).str(); };
          rec.num("part", splitPartId)
              .str("choice", pi.choice)
              .str("result", pi.result)
              .set("vc_time", sec(pi.vcSeconds))
              .set("solve_time", sec(pi.solveSeconds))
              .num("dag", pi.dag)
              .num("alias_open", pi.aliasOpen)
              .num("alias_open_pairs", pi.aliasOpenPairs)
              .num("alias_open_memop", pi.memopOpen)
              .num("rows", pi.rows)
              .num("ack_reads", pi.ackReads)
              .num("ack_pairs", pi.ackPairs)
              .num("ack_constraints", pi.ackConstraints)
              .str("check", pi.check);
          rec.text = "split.part: " + std::to_string(splitPartId) +
                     " choice=" + pi.choice + " result=" + pi.result +
                     " vc-time=" + sec(pi.vcSeconds) +
                     " solve-time=" + sec(pi.solveSeconds) +
                     " dag=" + std::to_string(pi.dag) +
                     " alias-open=" + std::to_string(pi.aliasOpen) +
                     " alias-open-pairs=" + std::to_string(pi.aliasOpenPairs) +
                     " alias-open-memop=" + std::to_string(pi.memopOpen) +
                     " rows=" + std::to_string(pi.rows) +
                     " ack-reads=" + std::to_string(pi.ackReads) +
                     " ack-pairs=" + std::to_string(pi.ackPairs) +
                     " ack-constraints=" + std::to_string(pi.ackConstraints) +
                     " check=" + pi.check;
          gOut->emit(rec);
          gOut->flush();
          if (pi.result == "unsat")
            ++nUnsat;
          else if (pi.result == "sat")
            ++nSat;
          else if (pi.result == "none")
            ++nNone;
          else {
            ++nUnknown;
            unknownParts.push_back(std::to_string(splitPartId) + ":" +
                                   pi.choice);
          }
          if (pi.solveSeconds > hardest) {
            hardest = pi.solveSeconds;
            hardestId = splitPartId;
          }
        }
        nCheckUnknown += splitPart.checkUnknown;
        nLeafStructural += splitPart.leafStructural;
        ++splitPartId;
        if (nSat && splitStopOnSat) {
          stopped = !todo.empty();
          break;
        }
        if (splitPartId + todo.size() > splitMaxParts) {
          sea::diag::error(
              "vc.split-max-parts",
              "the split has more than " + Twine(unsigned(splitMaxParts)) +
                  " parts (--split-max-parts); " + Twine(splitPartId) +
                  " run, " + Twine(unsigned(todo.size())) +
                  " known left: no verdict");
          return Status::Error;
        }
      }
      const char *verdict = nSat       ? "sat"
                            : nNone    ? "none"
                            : nUnknown ? "unknown"
                                       : "unsat";
      {
        sea::out::Record rec("split-verdict");
        rec.str("result", verdict)
            .num("parts", splitPartId)
            .num("unsat", nUnsat)
            .num("sat", nSat)
            .num("unknown", nUnknown)
            .num("none", nNone)
            .num("hardest_part", hardestId)
            .set("hardest_solve_time",
                 llvm::formatv("{0:f3}", std::max(hardest, 0.0)).str())
            .num("check_unknown", nCheckUnknown)
            .str("check", splitCheck ? "on" : "off")
            .num("leaf_structural", nLeafStructural);
        if (stopped)
          rec.str("stopped", "first-sat");
        rec.text = std::string("split.verdict: ") + verdict +
                   " parts=" + std::to_string(splitPartId) +
                   " unsat=" + std::to_string(nUnsat) +
                   " sat=" + std::to_string(nSat) +
                   " unknown=" + std::to_string(nUnknown) +
                   " none=" + std::to_string(nNone) +
                   " hardest-part=" + std::to_string(hardestId) +
                   " hardest-solve-time=" +
                   llvm::formatv("{0:f3}", std::max(hardest, 0.0)).str() +
                   " check-unknown=" + std::to_string(nCheckUnknown) +
                   " check=" + (splitCheck ? "on" : "off") +
                   " leaf-structural=" + std::to_string(nLeafStructural) +
                   (stopped ? " stopped=first-sat" : "");
        gOut->emit(rec);
        printStats([&](sea::stats::Report &r) {
          for (const std::string &u : unknownParts)
            r.line("split.unknown-part").value(u);
        });
      }
      // as emitResult: the checks' failure statuses (5 / 7) give no verdict
      emitResultRecord(checkInvalid || narrowUnproven ? "unknown" : verdict);
      gOut->flush();
      return nSat || nUnknown == 0 ? Status::Ok : Status::Unknown;
    }();
  }
  int rc = int(status);
  if (auditOn) {
    statOut() << auditReport;
    gOut->flush();
  }
  if (checkOn || narrowCheck) {
    statOut() << checkReport;
    gOut->flush();
    if (checkInvalid > checkPremiseFalse && rc != 1)
      sea::diag::error("seam.check-invalid",
                       Twine(checkInvalid - checkPremiseFalse) +
                           " rule firing(s) or narrowed read indices are "
                           "not valid under their premises, or fill "
                           "expansions within the check cap not proved: a "
                           "rewriting bug (seam-check-invalid / "
                           "seam-check-failed / narrow-check-invalid lines)");
    if (checkPremiseFalse && rc != 1)
      sea::diag::error("seam.check-premise-false",
                       Twine(checkPremiseFalse) +
                           " rule firing(s) whose premise is false on every "
                           "execution: a provenance the rules got wrong, an "
                           "access out of its object, or a firing on a dead "
                           "path; do not trust the verdict "
                           "(seam-check-premise-false lines)");
    if (checkInvalid && rc != 1)
      rc = 5;
    if (narrowUnproven && (rc == 0 || rc == 3)) {
      sea::diag::error("vc.narrow-check-unproven",
                       Twine(narrowUnproven) +
                           " narrowed read index(es) whose --narrow-check "
                           "obligation is not proven (narrow-check-unknown / "
                           "-unexpressible lines): the narrowing of the "
                           "answer is not discharged");
      rc = 7;
    }
  }
  gOut->flush();
  // --unroll-check-cuts after an unsat (Unroll.md step 5; CutCheck.h)
  if (cutCheckDue && rc == 0)
    rc = runCutCheck(/*printResult=*/true);
  // a summarized program's sat: unconfirmed (emitResultRecord)
  if (gSummaryCex && rc == 0)
    rc = 10;
  // the run's one result line, now that no check can change its status
  settleResult(rc);
  {
    sea::stats::Report r;
    r.line("status").value(rc).brunch(sea::stats::Brunch::Value).brunchOnly();
    r.print(statOut(), brunchStats);
  }
  return rc;
}
