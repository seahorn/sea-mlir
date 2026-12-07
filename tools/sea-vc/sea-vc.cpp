// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- sea-vc.cpp - verify a sea program with a VC --------------*- C++ -*-===//
//
// Encodes a sea program (in BMC form) as a SeaHorn-style VC, solves it, and on
// sat replays the model in the interpreter with validation.
//
//===----------------------------------------------------------------------===//

#include "ArithStats.h"
#include "CheckInbJob.h"
#include "EqAudit.h"
#include "MemWatch.h"
#include "sea/Dialect/Sea/SeaDialect.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Dialect/SeaImp/SeaImpDialect.h"
#include "sea/Expr/AckCellsPlan.hh"
#include "sea/Expr/AckRelax.hh"
#include "sea/Expr/Ackermann.hh"
#include "sea/Expr/Arena/ArenaCompare.hh"
#include "sea/Expr/Arena/TermsIO.hh"
#include "sea/Expr/CanonicalSums.hh"
#include "sea/Expr/ExprAPInt.hh"
#include "sea/Expr/ExprMlir.hh"
#include "sea/Expr/InitialWords.hh"
#include "sea/Expr/ReadCells.hh"
#include "sea/Expr/RewriteBench.hh"
#include "sea/Expr/ScopedMarks.hh"
#include "sea/Expr/SeaMRules.hh"
#include "sea/Expr/Smt/Yices2SolverImpl.hh"
#include "sea/Expr/SumNames.hh"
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
#include "sea/Support/InstallLayout.h"
#include "sea/Support/Log.h"
#include "sea/Support/Output.h"
#include "sea/Support/ProcMem.h"
#include "sea/Support/Stats.h"
#include "sea/Support/Timer.h"
#include "sea/Support/Version.h"
#include "sea/Support/WriteFile.h"
#include "sea/Transforms/AssumeFold.h"
#include "sea/Transforms/InlineLoops.h"
#include "sea/Transforms/Lcssa.h"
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
#include <cstdlib>
#include <cstring>
#include <map>
#include <new>
#include <set>
#include <sstream>
#include <sys/resource.h>
#include <unistd.h>

#include "mlir/IR/AsmState.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/MLIRContext.h"
#include "mlir/IR/Matchers.h"
#include "mlir/Parser/Parser.h"
#include "mlir/Support/Timing.h"
#include "llvm/ADT/DenseSet.h"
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

static cl::opt<std::string>
    inputFilename(cl::Positional, cl::desc("<input .mlir>"), cl::init("-"));

static cl::opt<std::string>
    programName("program", cl::desc("Program to check (default: the only one)"),
                cl::value_desc("name"));

using sea::solver::Backend;
static cl::opt<Backend>
    backend("solver", cl::desc("Solver"), cl::init(Backend::Z3),
            cl::values(clEnumValN(Backend::Z3, "z3", "z3 (default)"),
                       clEnumValN(Backend::Yices, "yices", "Yices 2"),
                       clEnumValN(Backend::Bitwuzla, "bitwuzla",
                                  "Bitwuzla (if built with BITWUZLA_ROOT)"),
                       clEnumValN(Backend::Arena, "arena",
                                  "the arena rewriter in front of z3, an "
                                  "experiment backend (each check rewritten "
                                  "as sea-terms --rewrite=dag, then z3; "
                                  "docs/design/QfbvDriver.md)")));

/// --solver=arena: the solver of the verdict and of the reach, --ack-relax
/// and --split part checks; z3 for the auxiliary checks
static cl::opt<std::string> arenaEffort(
    "arena-effort",
    cl::desc("With --solver=arena: the rewrite's effort, full (solve-eqs to "
             "its fixpoint, checked by a whole-cone size phase; default) or "
             "fast (at most 32 phases, no whole-cone check), as sea-terms "
             "--rewrite-effort"),
    cl::init("full"));

static cl::opt<bool> arenaDropDefs(
    "arena-drop-defs",
    cl::desc("With --solver=arena: drop-def as the rewrite's final phase "
             "(definitions x = t whose atom has no other use removed; a "
             "model gives x the value of t); default off"),
    cl::init(false));

static cl::opt<std::string> arenaSolverLog(
    "arena-log",
    cl::desc("With --solver=arena: write the certificate log of each "
             "rewrite, <prefix>.log, .rules.json, .in.terms, .out.terms "
             "(check k > 1 of the run: <prefix>.<k>.*), for "
             "utils/arena-certify.py"),
    cl::value_desc("prefix"), cl::init(""));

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

static cl::opt<bool> smt2("smt2",
                          cl::desc("Print the query as SMT-LIB and exit"),
                          cl::init(false));

static cl::opt<bool>
    terms("terms",
          cl::desc("Print the query in the arena term format "
                   "(docs/design/ArenaFormat.md) and exit: the query --smt2 "
                   "prints, pure bit-vector / Boolean or an error "
                   "(vc.terms-not-bv); read it with sea-terms"),
          cl::init(false));

/// --smt2 or --terms: stdout is the query, the statistics go to stderr
static bool queryOut() { return smt2 || terms; }

static cl::opt<sea::solver::Smt2Dialect> smt2Dialect(
    "smt2-dialect",
    cl::desc("The SMT-LIB of --smt2, --split-smt2 and --ack-relax-smt2 "
             "(z3's printer; include/sea/Expr/Smt/Smt2Dialect.hh)"),
    cl::init(sea::solver::Smt2Dialect::Native),
    cl::values(
        clEnumValN(sea::solver::Smt2Dialect::Native, "z3",
                   "the query z3 solves, under z3's names (default); a "
                   "construct Yices or Bitwuzla does not read is named in "
                   "the header and warned (smt2.nonportable.<name>)"),
        clEnumValN(sea::solver::Smt2Dialect::Portable, "portable",
                   "for z3, Yices and Bitwuzla: z3-only predicates (mul "
                   "overflow, bvredor / bvredand) expanded exactly; what "
                   "has no portable form is warned")));

static cl::opt<unsigned> unrollBound(
    "unroll",
    cl::desc(
        "With --lower: unroll the loops of the program to k head "
        "executions per loop and context (sea-lcssa, then "
        "sea-unroll{bound=k}, first, before sea-lower-seaimp and "
        "before anything reads the program; docs/design/Unroll.md). A loop "
        "cut at k is assumed not reached (assume.unroll-bound), unless "
        "--unroll-check-cuts checks it. No default: a program with a loop "
        "needs it"),
    cl::value_desc("k"), cl::init(0));

static cl::list<std::string> unrollAt(
    "unroll-at",
    cl::desc("With --unroll: the bound of one loop, <head id>=<k> "
             "(repeatable; the head id the cuts report, unroll-bound-reached: "
             "head=<id>): k head executions per context of that loop, "
             "inside an outer loop per outer iteration; other loops use "
             "--unroll. An id that heads no loop is error "
             "unroll.unknown-head, naming the heads"),
    cl::value_desc("head=k"));

static cl::opt<std::string> unrollBoundsFile(
    "unroll-bounds",
    cl::desc("With --unroll: per-loop bounds from a loops file "
             "(docs/reference/loops-file.md; what --unroll-loops-out "
             "writes, or a subset: {\"programs\": {<name>: {\"loops\": "
             "[{\"head\", \"bound\"}]}}}); --unroll-at overrides it, "
             "--unroll is the bound of the loops neither names. An unknown "
             "program or head is an error"),
    cl::value_desc("file"));

static cl::opt<std::string> unrollLoopsOut(
    "unroll-loops-out",
    cl::desc("Write the loops file (docs/reference/loops-file.md): each "
             "selected program's loops as a tree (head id, location, depth, "
             "exits, children) with the bound each gets (null without "
             "--unroll); after --unroll-check-cuts, rewritten with the "
             "reached cuts per loop"),
    cl::value_desc("file"));

static cl::list<std::string> cutQueryArgs(
    "x-cut-query-arg", cl::Hidden,
    cl::desc("Test only: an option passed to the cut query's job of "
             "--unroll-check-cuts only (repeatable), e.g. a planted failure "
             "there"));

static cl::opt<std::string> diagKindPrefix(
    "x-diag-kind-prefix", cl::Hidden,
    cl::desc("Internal: print every diagnostic kind with this prefix "
             "(`[<prefix><kind>]`); --unroll-check-cuts gives its cut "
             "query's job `unroll-cuts.`, whose diagnostics it relays"));

static cl::opt<unsigned> cutQueryFromRound(
    "x-cut-query-from-round", cl::Hidden,
    cl::desc("Test only: --x-cut-query-arg applies from this round of the "
             "cut check on (0: every round), e.g. a later round unknown"),
    cl::init(0));

static cl::opt<bool> unrollCheckCuts(
    "unroll-check-cuts",
    cl::desc("With --unroll: when the query is unsat, check that no cut is "
             "reachable (a separate query, the program's assertion assumed; "
             "docs/design/Unroll.md, \"The cut\"): unsat drops "
             "assume.unroll-bound (unroll-cuts: unreachable); a reachable "
             "cut is unroll-bound-reached with its head and context, exit "
             "status 9. With --check-inb the query is made of the job's "
             "instrumented program; with --reach the cuts are its targets "
             "(\"Composition with a job\"); other jobs are refused"),
    cl::init(false));

static cl::opt<bool> summarizeLoopsOpt(
    "summarize-loops",
    cl::desc("With --lower: replace each sea.loop that carries a summary "
             "(inv, post) by the summary and its obligations "
             "(sea-summarize-loops, first, before --unroll; "
             "docs/design/PureLoops.md); unsat proves the original, a "
             "confirmed sat is not a run of the original "
             "(summary-cex: unconfirmed, result: unknown, exit status 10); "
             "a loop the first slice refuses keeps unrolling (warning "
             "summarize.<why>). Without it summaries are ignored"),
    cl::init(false));

static cl::opt<bool>
    lower("lower",
          cl::desc("Run the VC lowering pipeline first (sea-opt "
                   "--sea-vc-lower; lib/Transforms/Passes.cpp): "
                   "sea-lower-seaimp (seaimp variables; run right after "
                   "parsing), sea-verify-shadow (the shadow-memory "
                   "refusals), sea-apply-tracking, sccp, "
                   "sea-scalarize-structs; for "
                   "abstract pointers sea-lower-shadow (pair keys of "
                   "shadow memories), sea-drop-fresh-memhavoc, "
                   "sea-lower-tracking, sea-lower-fat-pointers, "
                   "sea-place-static; sea-widen-memory (--widen-memory=k); "
                   "sea-expand-memset (not with --seam); sea-merge-asserts, "
                   "sea-split-wide-access (wide accesses kept whole with "
                   "--seam --seam-wide), sea-expand-intrinsics, "
                   "sea-split-critical-edges; cse after sccp and "
                   "canonicalize + cse before splitting edges "
                   "(--lower-opt)"),
          cl::init(false));

static cl::opt<bool> lowerOpt(
    "lower-opt",
    cl::desc("With --lower: upstream cse after sccp, canonicalize + cse "
             "after the lowerings (merge equal values, fold (constant "
             "assumes / asserts, straight blocks, a load of a just-stored "
             "value), erase dead ops and unreachable blocks; default on; "
             "=false keeps every op)"),
    cl::init(true));

static cl::opt<sea::RangeFoldMode> rangeFoldOpt(
    "range-fold",
    cl::desc("With --lower: sea-range-fold before the final canonicalize: a "
             "sea.icmp, i1 and / or / xor or select condition that the "
             "integer ranges settle, with the simple bounds of dominating "
             "sea.assume ops, is folded (docs/design/RangeFold.md); prints "
             "vc.range-fold. Untuned default: off"),
    cl::values(clEnumValN(sea::RangeFoldMode::Off, "off", "not run (default)"),
               clEnumValN(sea::RangeFoldMode::Fold, "on", "fold"),
               clEnumValN(sea::RangeFoldMode::Check, "check",
                          "the paranoid job: assert every fold instead, "
                          "drop the program's asserts; unsat = every fold "
                          "valid")),
    cl::init(sea::RangeFoldMode::Off));

static cl::opt<unsigned> expandMemMoveOpt(
    "expand-memmove",
    cl::desc("With --lower: a sea.memmove of a constant length <= K index "
             "units (bytes for byte-addressed memories) becomes loads of "
             "every source cell, then stores in address order "
             "(sea-expand-small-memmove; exact, overlap included; K <= "
             "1024). Every memmove is kept with --ptr-companion; a "
             "fat-pointer companion memmove is expanded only with its data "
             "memmove. "
             "For --seam, whose memmove term (mcopy) leaves Ackermann "
             "residue when the range test is undecided; prints "
             "vc.expand-memmove. Untuned default: 0 (off)"),
    cl::value_desc("K"), cl::init(0));

static cl::opt<unsigned> boxAllExpandOpt(
    "box-all-expand",
    cl::desc("With --lower: a sea.box.all whose upper bounds are constants "
             "and whose trip count (the product over its dimensions) is at "
             "most K is expanded: the body at every index, and-reduced "
             "(exact); larger or symbolic boxes get one nondet index. The "
             "polarity rule is the same for both. 0: never. Prints "
             "vc.box-all expanded= (docs/design/BoxAll.md). Untuned default"),
    cl::value_desc("K"), cl::init(sea::kBoxAllExpandDefault));

static cl::list<std::string> lowerDisable(
    "lower-disable",
    cl::desc("With --lower: leave these optimization passes out of the "
             "lowering (sccp, cse, canonicalize, assume-fold, prune-edges; "
             "comma-separated): a lowering with and without one, compared "
             "by utils/cover-diff.py, validates it"),
    cl::value_desc("pass,..."), cl::CommaSeparated);

static cl::opt<std::string> placeOut(
    "place-out",
    cl::desc("With --lower: write the placement of the program's objects "
             "(sea-place-static place-out) to this file, one object per "
             "line, for another lowering's --place-in"),
    cl::value_desc("file"));

static cl::opt<std::string> printLowered(
    "print-lowered",
    cl::desc("Write the program the VC encodes (after the lowering and "
             "every other pass of sea-vc) to this file, with its locations, "
             "named as the VC names it: the names of --split / "
             "--split-leaves selectors and of the split.* and other report "
             "lines (a nondet result is nd.<site> in the VC). The run goes "
             "on (--vcgen-only: no solver)"),
    cl::value_desc("file"));

static cl::opt<std::string> placeIn(
    "place-in",
    cl::desc("With --lower: place the objects at the bases of this file "
             "(written by --place-out; sea-place-static place-in), checked "
             "as placement does; an object the file does not name is an "
             "error (place.in-unplaced)"),
    cl::value_desc("file"));

static cl::opt<std::string> symbolicSizeOpt(
    "symbolic-size",
    cl::desc("With --lower, an abstract program: how placement bounds an "
             "allocation of non-constant size, which gets "
             "--max-symbolic-size units of room: assume (default; "
             "`assume.symbolic-size-bound: allocs=<n> room=<r>`, warning "
             "place.symbolic-size-assume), assert (a premise assert: a run "
             "whose size exceeds the room fails it, `premise.failed:`, "
             "exit 4; nothing assumed) or refuse (an error, "
             "place.symbolic-size-refused)"),
    cl::value_desc("assume|assert|refuse"), cl::init("assume"));

static cl::opt<uint64_t> maxSymbolicSizeOpt(
    "max-symbolic-size",
    cl::desc("With --lower, an abstract program: the units of room placement "
             "reserves for an allocation of non-constant size (default "
             "4096, SeaHorn's; not tuned)"),
    cl::value_desc("N"), cl::init(sea::kPlaceMaxSymbolicSize));

static cl::opt<std::string> placeSlotsOpt(
    "place-slots",
    cl::desc("With --lower, an abstract program: aligned (default; each "
             "object owns a power-of-two slot 2^s > its room, its base a "
             "multiple of max(2^s, align); same order and windows; if the "
             "slots do not fit, the plain placement with the warning "
             "place.slots-fallback) or none (each object at its own align, "
             "packed). Given explicitly, not with --place-in. The "
             "placement is reported as place.* lines"),
    cl::value_desc("aligned|none"), cl::init("aligned"));

static cl::opt<uint64_t> placeRedzoneOpt(
    "place-redzone",
    cl::desc("With --lower, an abstract program: the units of free address "
             "space placement leaves after every object (default 1, at "
             "least 1): the one-past-the-end address of an object is never "
             "in another object (sea-place-static's postcondition; a "
             "--place-in file without it is an error, place.in-redzone). "
             "The aligned slots always had 1 unit; larger values move "
             "objects apart and shrink the largest object that fits"),
    cl::value_desc("units"), cl::init(sea::kPlaceRedzoneDefault));

static cl::opt<sea::PtrMetaAddr> ptrMetaAddrOpt(
    "ptr-meta-addr",
    cl::desc("With --lower, the fat-pointer lowering (the metadata of "
             "sea.ptr.base / dereferenceable, and --check-inb): whether a "
             "pointer's metadata records the address it belongs to"),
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
    cl::init(sea::PtrMetaAddr::Off));

static cl::opt<sea::PtrMetaRoot> ptrMetaRootOpt(
    "ptr-meta-root",
    cl::desc("With --lower, the fat-pointer lowering: the offset / size "
             "companions of a root memory (sea.mem.nondet, sea.mem.const), "
             "read by a pointer load from a cell no pointer was stored to"),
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
    cl::init(sea::PtrMetaRoot::Zero));

static cl::opt<bool> addr0IsNull(
    "addr0-is-null",
    cl::desc("The named assumption addr0-is-null (default on) in the "
             "replays only: address 0 is the null pointer (zero bytes loaded "
             "as a pointer are null, null's bytes as an integer 0, ptr.to_int "
             "of null 0; `assume.addr0-is-null: uses=<n>` when relied on); "
             "=false: such a replay stops. The VC identifies null with "
             "address 0 either way (placement; `assume.addr0-is-null: vc`, "
             "warning vc.addr0-is-null-off)"),
    cl::init(true));

enum class MemhavocNull { Noop, Error };
static cl::opt<MemhavocNull> memhavocNull(
    "memhavoc-null",
    cl::desc("sea.memhavoc of the null pointer in an abstract program, in "
             "the lowering (sea-drop-fresh-memhavoc, "
             "sea-guard-null-memhavoc) and the replays: "
             "noop (default; an open semantics decision, counted as "
             "`assume.memhavoc-null-noop: uses=<n>`, warning "
             "interp.memhavoc-null-noop) or error (a memory-safety error, "
             "as any access through null)"),
    cl::values(clEnumValN(MemhavocNull::Noop, "noop", "a no-op"),
               clEnumValN(MemhavocNull::Error, "error",
                          "a memory-safety error")),
    cl::init(MemhavocNull::Noop));

static cl::opt<bool> replayOriginalOpt(
    "replay-original",
    cl::desc("With --lower (or --sink-assumes), on sat: also run the input "
             "program as it was before any pass on the model's inputs "
             "(with --ptr-int-idiom: the program after sea-ptr-int-idiom, "
             "the input before it cannot run abstractly) "
             "(nondet sites; cells <object>+<offset> at the placed bases) "
             "and check that it fails the same assertion "
             "(replay.original:; exit 6 if not: a lowering bug)"),
    cl::init(false));

static cl::opt<unsigned> widenMemory(
    "widen-memory",
    cl::desc("With --lower: give each byte memory whose accesses are all "
             "aligned whole words the largest word size <= k (k, k/2, ..., "
             "2) it qualifies for (sea-widen-memory; k a power of two)"),
    cl::init(0));

static cl::opt<bool> widenMemoryPerClass(
    "widen-memory-per-class",
    cl::desc("With --widen-memory=k: choose the word size per memory among "
             "k, k/2, ..., 2 (default); false: k only, one word size for the "
             "program"),
    cl::init(true));

static cl::opt<sea::JoinEncoding> joinEncoding(
    "vc-join", cl::desc("How joins define block arguments"),
    cl::values(clEnumValN(sea::JoinEncoding::Ite, "ite",
                          "ite over the incoming edges (default)"),
               clEnumValN(sea::JoinEncoding::Eq, "eq",
                          "fresh constant, guarded equality per edge")),
    cl::init(sea::JoinEncoding::Ite));

static cl::opt<bool> vcJoinCases(
    "vc-join-cases",
    cl::desc("Experimental, default off: build each ite join (block "
             "arguments, pointer companions) as a cases term, expanded at "
             "once to the same ite chain (the query does not change), and "
             "print its `cases.<name>: <n>` counters"),
    cl::init(false));

static cl::opt<bool> vcCasesReorder(
    "vc-cases-reorder",
    cl::desc("Experimental, default off, needs --vc-join-cases: merge a pair "
             "of a cases join whose value is an earlier pair's value into "
             "that pair, conjoining the negations of the conditions it skips "
             "(first-match semantics; changes the query)"),
    cl::init(false));

static cl::opt<bool> vcCasesDropDefault(
    "vc-cases-drop-default",
    cl::desc("Experimental, default off, needs --vc-join-cases: drop a pair "
             "of a cases join whose value is the default, conjoining the "
             "negation of its condition into the later pairs (changes the "
             "query)"),
    cl::init(false));

static cl::opt<bool> seamWide(
    "seam-wide",
    cl::desc("With --seam: a load / store of a byte memory wider than a byte "
             "is one width term (wselect / wstore), not split into bytes "
             "(docs/design/SeaM-mixed-width.md); the boundary expands what "
             "is left. Experimental, default off"),
    cl::init(false));

enum class SeamBoxSet { Symbolic, All };
static cl::opt<SeamBoxSet> seamBoxSet(
    "seam-box-set",
    cl::desc("With --seam: which sea.box.set ops of a shadow memory with an "
             "address index, or of an exact data memory with an index of at "
             "least 64 bits, are one mgen term (docs/design/BoxSet.md, "
             "\"SeaM\"); the others are expanded into stores"),
    cl::values(clEnumValN(SeamBoxSet::Symbolic, "symbolic",
                          "those of a count that is not a constant (a "
                          "constant count is expanded)"),
               clEnumValN(SeamBoxSet::All, "all",
                          "every one, constant counts too (default)")),
    cl::init(SeamBoxSet::All));

enum class WordsMode { Off, Auto, All };
static cl::opt<WordsMode> seamWords(
    "seam-words",
    cl::desc("With --seam: initial byte memories (nd.<site>, memhavoc "
             "arrays) only read in the query are re-encoded as 8-byte word "
             "arrays at the solver boundary, exactly "
             "(docs/design/SeaM-initial-words.md). Experimental"),
    cl::values(clEnumValN(WordsMode::Off, "off", "never (default)"),
               clEnumValN(WordsMode::Auto, "auto",
                          "arrays whose aligned 8-byte reads cover the bytes "
                          "read otherwise"),
               clEnumValN(WordsMode::All, "all", "every eligible array")),
    cl::init(WordsMode::Off));

static cl::opt<std::string> ackDumpPairs(
    "ack-dump-pairs",
    cl::desc("With the Ackermann lowering on: write every lowered read "
             "(`read <array> <k> <index>`) and every constrained pair "
             "(`pair <array> <k> <l>`) to <file> (pair-class census)"),
    cl::value_desc("file"));

static cl::opt<bool> wordsCheck(
    "words-check",
    cl::desc("With --seam-words: check the word query against the byte query "
             "(z3: the defining equations A_w[j] = concat(A[j+7..j]) of every "
             "word index read, and the two queries differ: expected unsat). "
             "Exit 2 if not"),
    cl::init(false));
static cl::opt<unsigned> wordsCheckTimeout(
    "words-check-timeout",
    cl::desc("Seconds for --words-check (0: none; default 60)"), cl::init(60));
static cl::opt<uint64_t> wordsCheckRlimit(
    "words-check-rlimit",
    cl::desc("z3's resource limit for --words-check (0: none; deterministic, "
             "unlike --words-check-timeout). Untuned: unset until a corpus "
             "sweep sets a default. An exhausted check is `unknown "
             "reason=rlimit`"),
    cl::init(0), cl::value_desc("n"));

static cl::opt<bool> checkAlign(
    "check-align",
    cl::desc("With --lower: the A-ALIGN discharge job: assert every `align` "
             "promise of a load / store / memset / memmove (after placement, "
             "before widening), drop the program's own asserts; unsat = "
             "every promise holds (within the bound)"),
    cl::init(false));

static cl::opt<bool> checkInb(
    "check-inb",
    cl::desc("With --lower, --seam and --ackermannize=off, on an abstract "
             "program: the A-INB discharge job: a bounds check before every "
             "access (sea-check-inb), the program's asserts dropped, one "
             "part per check left (sea-split-asserts, the earlier checks "
             "assumed), each part an ordinary safety query in a process of "
             "its own; unsat = every access stays in its object (within the "
             "bound). docs/design/CheckInb.md"),
    cl::init(false));
static cl::opt<std::string> checkInbDir(
    "check-inb-dir",
    cl::desc("With --check-inb: keep each part (part-<i>.mlir) and its "
             "output (part-<i>.jsonl, part-<i>.err) in this directory "
             "(default: a temporary one, removed)"),
    cl::value_desc("dir"), cl::init(""));
static cl::opt<bool> checkInbStatic(
    "check-inb-static",
    cl::desc("With --check-inb: the static discharge of checks proved with "
             "constants (tier (a); default on; off: every check is a part)"),
    cl::init(true));
static cl::opt<bool> checkInbKeep(
    "check-inb-keep",
    cl::desc("With --check-inb: keep the temporary job directory (parts, "
             "manifest.json, outputs) and print its path "
             "(check-inb-dir: <path>); for debugging"),
    cl::init(false));
static cl::opt<unsigned> checkInbMaxTime(
    "check-inb-max-time",
    cl::desc("With --check-inb: start no part after this many seconds (0: "
             "no limit); the parts not run are skipped, the verdict unknown"),
    cl::value_desc("s"), cl::init(0));

static cl::opt<bool> checkPtrIndex(
    "check-ptr-index",
    cl::desc("With --lower: the paranoid job of the trusted GEP flags: assert "
             "the no-wrap promise (P1-P3) of every inbounds / nusw / nuw "
             "sea.ptr.index at the accesses that use it, drop the program's "
             "own asserts; unsat = every used promise holds (within the "
             "bound). Not with --check-align (docs/design/PtrIndex.md "
             "section 6)"),
    cl::init(false));

static cl::opt<bool> vcTypecheck(
    "vc-typecheck",
    cl::desc("Type-check the whole query before the solver (Expr's "
             "TypeChecker): an ill-typed term is the error vc.ill-typed, a "
             "bug in the VC (PtrSort rev 5, S0: the check the pointer sort "
             "relies on). Default on: 2.3 s over vcc-pi2's 228 queries, "
             "against ~19 s of VC time; --vc-typecheck=false off"),
    cl::init(true));

enum class PtrMode { Auto, Opaque, Address };
static cl::opt<PtrMode> ptrMode(
    "ptr-mode",
    cl::desc("The pointer model (docs/design/PtrSort.md rev 5): opaque "
             "pointers (provenance + offset + meta; no int-to-ptr) or "
             "addresses (pointers may be packed into integers). Classified "
             "on the input program and reported (vc.ptr-mode); the encoding "
             "of addr.from_int reads it (PTR_FROM_INT in address mode)"),
    cl::values(clEnumValN(PtrMode::Auto, "auto",
                          "address mode iff the program has an int-to-ptr "
                          "(sea.ptr.from_int / sea.addr.from_int) (default)"),
               clEnumValN(PtrMode::Opaque, "opaque",
                          "opaque pointers; an int-to-ptr is the error "
                          "vc.int-to-ptr"),
               clEnumValN(PtrMode::Address, "address", "address mode")),
    cl::init(PtrMode::Auto));

static cl::opt<bool> ptrIntIdiom(
    "ptr-int-idiom",
    cl::desc("Run sea-ptr-int-idiom on the input first: a choice between a "
             "pointer and null written through integers "
             "(from_int(select(c, 0, to_int(p))), from_int(sext(b) & "
             "to_int(p))) becomes a pointer select, with p's object. Rests "
             "on the named assumption ptrint-provenance (reported: "
             "assume.ptrint-provenance: select=<n> mask=<n>); the pointer "
             "mode is classified after it. Off by default"),
    cl::init(false));

static cl::opt<bool> vcTypecheckPlant(
    "vc-typecheck-plant", cl::Hidden,
    cl::desc("Test hook: conjoin an ill-typed term to the query (an 8-bit "
             "and a 16-bit numeral compared), so a test shows --vc-typecheck "
             "catches it"),
    cl::init(false));

static cl::opt<bool> checkPtrIndexAssumeAsserts(
    "check-ptr-index-assume-asserts", cl::Hidden,
    cl::desc("Diagnostic for --check-ptr-index, never a discharge: the "
             "program's asserts become assumes (circular with the main "
             "job)"),
    cl::init(false));

static cl::opt<bool> widenMemoryReport(
    "widen-memory-report",
    cl::desc("With --widen-memory: a remark per memory, widened or kept as "
             "bytes and why (the first reason found)"),
    cl::init(false));

static cl::opt<std::string> z3Tactic(
    "z3-tactic",
    cl::desc("z3's default tactic for the solver (global parameter "
             "tactic.default_tactic, as SeaHorn's --horn-bmc-tactic; e.g. "
             "smtfd, sat; a tactic ending in `sat)` or `sat` also sets "
             "sat.euf=true, as SeaHorn). Applies to the solver of the verdict "
             "only, not to the auxiliary checks. default: z3's own. With "
             "--solver=arena: the tactic of the solve after the rewrite "
             "(postblast, the default: z3's qfbv stage after the bit-blast; "
             "aig; bitblast; default: z3's own; or a tactic expression)"),
    cl::init("default"));

static cl::opt<std::string> z3Logic(
    "z3-logic",
    cl::desc("z3's solver for this logic (SMT-LIB: ALL, or "
             "[QF_][A|AX][UF][BV][LIA|LRA|LIRA|NIA|NRA|NIRA]; e.g. QF_BV, "
             "QF_ABV, QF_UFBV, QF_AUFBV) for the solver of the verdict, the "
             "reach, --ack-relax and --split part solvers, and the "
             "--check-inb parts (each gets the option; not the auxiliary "
             "checks). z3 solves the "
             "first check with the logic's tactic and a check after more "
             "assertions (--ack-relax-mode=incremental) with its incremental "
             "solver: QF_BV its incremental SAT solver, the others and the "
             "default its SMT core. A query outside the logic is an error "
             "(vc.z3-logic-mismatch: z3 would drop what it does not "
             "understand). default: z3's default solver (the logic probed at "
             "the first check)"),
    cl::value_desc("logic"), cl::init(""));

static cl::opt<bool> z3PlantError(
    "z3-plant-error",
    cl::desc("Testing only: make an invalid z3 API call when every z3 "
             "solver is made (the first exits), as a z3 error of sea-vc's "
             "own would"),
    cl::init(false), cl::Hidden);

static cl::list<std::string>
    z3Params("z3-param",
             cl::desc("A global z3 parameter, key=value (repeatable, or comma "
                      "separated), set before any z3 solver is made"),
             cl::CommaSeparated, cl::value_desc("key=value"));

static cl::opt<unsigned> z3AigMaxMemory(
    "z3-aig-max-memory",
    cl::desc("z3's global parameter tactic.qfbv.aig.max_memory: its QF_BV "
             "tactic runs the steps after bit-blasting (simplify, solve-eqs, "
             "aig) only while the process has allocated fewer than this many "
             "MB (the whole process: earlier queries count). The low default "
             "is deliberate: crossing it (warning smt.aig-limit-exceeded) "
             "points at a query that grew; raise it per job. Not with "
             "--z3-param=tactic.qfbv.aig.max_memory=. default: z3's (300)"),
    cl::value_desc("MB"));

static cl::opt<bool> sinkAssumes(
    "sink-assumes",
    cl::desc("Before the VC: replace every sea.assume by one assume of the "
             "conjunction of the assumes on the path, right before the final "
             "assert (sea-sink-assumes, SeaHorn's UnifyAssumes; exact). A "
             "solver heuristic tradeoff, not tuned (on TX-PARSE: Yices' median "
             "over seeds 2-3x faster, z3 mixed); prints vc.sink-assumes: <n "
             "moved>. default: off"),
    cl::init(false));

static cl::list<std::string> yicesParams(
    "yices-param",
    cl::desc("With --solver=yices: a search parameter of every Yices check, "
             "key=value (repeatable, or comma separated; yices_set_param, "
             "e.g. random-seed=7 for seed variance). Printed as "
             "solver.yices-param lines. default: Yices' own"),
    cl::CommaSeparated, cl::value_desc("key=value"));

static cl::list<std::string> yicesConfig(
    "yices-config",
    cl::desc("With --solver=yices: a context configuration key of every "
             "Yices context, key=value (repeatable, or comma separated; "
             "yices_set_config, e.g. solver-type, mode, array-solver). "
             "default: Yices' general context (all theories, push-pop)"),
    cl::CommaSeparated, cl::value_desc("key=value"));

static cl::opt<std::string> yicesLogic(
    "yices-logic",
    cl::desc("With --solver=yices: configure every Yices context for this "
             "SMT-LIB logic first (yices_default_config_for_logic, e.g. "
             "QF_BV: the bit-vector solver without the egraph; a query "
             "outside the logic is an error). default: none (Yices' general "
             "context)"),
    cl::init(""));

enum class MemEncoding { Array, Lambda };
static cl::opt<MemEncoding> memEncoding(
    "mem", cl::desc("Memory encoding of the VC"),
    cl::values(clEnumValN(MemEncoding::Array, "array",
                          "SMT arrays (default; --seam rewrites them)"),
               clEnumValN(MemEncoding::Lambda, "lambda",
                          "unary functions, SeaHorn's lambda encoding "
                          "(docs/design/Lambda.md): z3 only, "
                          "no assumption")),
    cl::init(MemEncoding::Array));

enum class LambdaSimplify { Z3, None };
static cl::opt<LambdaSimplify> lambdaSimplify(
    "lambda-simplify",
    cl::desc("--mem=lambda: the simplifier applied to every value written to "
             "a register"),
    cl::values(clEnumValN(LambdaSimplify::Z3, "z3",
                          "z3's simplifier, one cache per VC (SeaHorn's "
                          "--horn-bv2-simplify; default)"),
               clEnumValN(LambdaSimplify::None, "none", "none")),
    cl::init(LambdaSimplify::Z3));

static cl::opt<unsigned> lambdaSimplifyEvery(
    "lambda-simplify-every",
    cl::desc("--mem=lambda: simplify every k-th write only (default 1: "
             "every write)"),
    cl::init(1));

static cl::opt<bool> lambdaCheckScopes(
    "lambda-check-scopes",
    cl::desc("--mem=lambda: check that no value written to a register has a "
             "free bound variable (error vc.lambda-free-bvar; a debug "
             "check, a walk per write)"),
    cl::init(false));

static cl::opt<bool> lambdaFinalSimplify(
    "lambda-final-simplify",
    cl::desc("--mem=lambda: also simplify the whole query with z3 before "
             "solving (a separate step from z3's own preprocessing)"),
    cl::init(false));

static cl::opt<bool> seam(
    "seam",
    cl::desc("SeaM (docs/design/SeaM.md): encode each object base "
             "(sea.segment) as the object term segment(obj.<name>, "
             "<address>), erased at the solver boundary to the constant "
             "obj.<name> with obj.<name> = <address> "
             "(docs/design/PtrSegment.md), and rewrite every load and store as "
             "it is encoded (object-aware read-over-write, pointer "
             "normalization, ite and Boolean simplification). Requires "
             "--vc-join=ite"),
    cl::init(false));

static cl::opt<bool> simplifyOpt(
    "simplify",
    cl::desc("Normalize every term of the VC (side conditions and query) with "
             "the bit-vector and Boolean rules of include/sea/Expr/BvRules.hh "
             "(extract / concat, linear equalities, argument order of bvadd / "
             "bvmul / bvand / bvor / bvxor / and / or, Boolean ite), each "
             "valid over plain bit-vectors. Not with --seam (it has this on by "
             "default; "
             "--seam-simplify=0 turns it off)"),
    cl::init(false));

static cl::opt<bool> seamSimplify(
    "seam-simplify",
    cl::desc("With --seam: the --simplify rules (default on). "
             "--seam-simplify=0 keeps the rules of the memory terms only"),
    cl::init(true));

static cl::opt<bool> ackStride(
    "ack-stride",
    cl::desc("The stride rule in the Ackermann lowering (with --seam): two "
             "reads whose addresses are sea.ptr.index nodes with a promise "
             "(inbounds / nusw / nuw, trusted), over one base, whose offsets "
             "can never be equal as integers (the gcd of the strides does not "
             "divide the constant difference) get no constraint "
             "(docs/design/PtrIndex.md section 5); counted "
             "vc.ackermann-stride-pairs; default on, --ack-stride=false off"),
    cl::init(true));

static cl::opt<bool> ackDecider(
    "ack-decider",
    cl::desc("The difference decider in the Ackermann lowering: a pair of "
             "reads whose indices are never equal by ranges of their "
             "cancelled difference (intervals, congruences, signed "
             "representatives of sext, the layout values; through ite / "
             "bvadd / bvsub leaves) gets no constraint. Exact (premise "
             "LAYOUT, a conjunct of the query); on the index the lowering "
             "compares, at its width (k bits under --narrow-offsets). "
             "Counted vc.ackermann-decider-*; default on, "
             "--ack-decider=false off (docs/design/Ackermann.md)"),
    cl::init(true));

static cl::opt<unsigned> ackDeciderLeaves(
    "ack-decider-leaves",
    cl::desc("--ack-decider: at most this many leaves per index node (else "
             "the node is one leaf); default 256 (untuned)"),
    cl::init(256));

static cl::opt<unsigned> ackDeciderLeafPairs(
    "ack-decider-leaf-pairs",
    cl::desc("--ack-decider: at most this many leaf pairs per read pair "
             "(else no leaf split, counted vc.ackermann-decider-budget); "
             "default 16384 (untuned)"),
    cl::init(16384));

static cl::opt<bool> ackOwn(
    "ack-own",
    cl::desc("The ownership drop in the Ackermann lowering (with --seam): a "
             "pair of reads of two different objects (every address of each "
             "index a pointer into its object; a load's reads and the selects "
             "the boundary made for memory operations, not shadow reads) gets "
             "no constraint. An unsat answer needs no premise (dropping "
             "constraints only adds models); the sat answers rest on "
             "A-INB/A-OWN, shown by the vc.ackermann-own-* counters. A "
             "sat model that puts two such reads at one index is "
             "vc.ackermann-inconsistent (status 2), unless the replayed run "
             "fails the assertion and validates (vc.ack-own-collision-"
             "excused). Off by default "
             "(docs/design/Ackermann.md, \"The ownership drop\")"),
    cl::init(false));

static cl::opt<bool> ackArm(
    "ack-arm",
    cl::desc("ARM separation in the Ackermann lowering (with --seam): a pair "
             "of reads whose ARM maps (of the addresses the reads' selects "
             "had before the boundary) share no value gets no constraint. One "
             "base with disjoint offset intervals: exact, right after the "
             "difference decider (vc.ackermann-arm-interval-pairs). With "
             "SeaM's premises on, after the ownership drop: different bases "
             "or a size-0 provenance, resting on A-INB/A-OWN as --ack-own "
             "and handled as its pairs in the model check (own-broken, "
             "vc.ack-own-collision-excused); vc.ackermann-arm-cross-base-"
             "pairs / -arm-size0-pairs. Off by default "
             "(docs/design/Ackermann.md, \"ARM separation\")"),
    cl::init(false));

static cl::opt<bool> ackCellsPlan(
    "ack-cells-plan",
    cl::desc("Cell representatives, the plan only (with --seam and the "
             "Ackermann lowering): a second lowering made for the plan, "
             "discarded, counts per group of objects (ARM over the reads' "
             "access addresses) the constraints a cell mode would remove "
             "(keep) against what it would add (the arms of the reads' case "
             "splits, the cells, a constraint per cell and read in no known "
             "object), by count and by bits; vc.cells-plan-*, one line per "
             "group with --log=vc.cells-plan:2. The query is unchanged. "
             "Off by default (docs/design/Ackermann.md, \"Cell "
             "representatives: the plan\")"),
    cl::init(false));

// --ack-cells-plan: one event per (array, object) of the plan
static sea::log::Tag logCellsPlan(
    "vc.cells-plan", 2,
    "--ack-cells-plan: per group of objects: reads by source, unknown "
    "reads, cells, arms, keep, both costs and both modes");

static cl::opt<std::string> ackRelax(
    "ack-relax",
    cl::desc("Lazy Ackermann constraints, a diagnosis mode (off by default; "
             "the eager lowering stays the default): the constraints the "
             "lowering keeps after its drops are candidates; the selector "
             "picks those of the first solve (all: none of them). Each round "
             "solves on a fresh solver; a sat model that breaks omitted "
             "constraints adds them and solves again; unsat, unknown or a "
             "model that breaks none is the answer. After "
             "--ack-relax-rounds the whole query is solved (vc.ack-relax-"
             "stop: rounds). Needs the lowering; not with --smt2, "
             "--vcgen-only, --reach or a split (docs/design/Ackermann.md, "
             "\"Lazy constraints\")"),
    cl::value_desc("selector"), cl::init(""));

static cl::opt<unsigned> ackRelaxRounds(
    "ack-relax-rounds",
    cl::desc("--ack-relax: at most this many relaxed solves, then the whole "
             "query; default 50 (untuned)"),
    cl::init(50));

static cl::opt<unsigned> ackRelaxTestExpire(
    "ack-relax-test-expire",
    cl::desc("Testing only: --ack-relax: the time budget of the loop counts "
             "as gone after this many solves (a deterministic --timeout)"),
    cl::init(0), cl::Hidden);

enum class AckRelaxMode { Fresh, Incremental };
static cl::opt<AckRelaxMode> ackRelaxMode(
    "ack-relax-mode",
    cl::desc("--ack-relax: how the rounds solve. fresh (default): a new "
             "solver per round, with the round's whole query. incremental: "
             "one solver for every round; the first round asserts the query "
             "without the omitted candidates, each later round asserts the "
             "candidates the last model broke and checks again (z3: the "
             "second check on runs on z3's incremental solver, which "
             "--z3-logic picks; vc.ack-relax-round engine=)"),
    cl::values(clEnumValN(AckRelaxMode::Fresh, "fresh",
                          "a new solver per round"),
               clEnumValN(AckRelaxMode::Incremental, "incremental",
                          "one solver; broken candidates are asserted into "
                          "it")),
    cl::init(AckRelaxMode::Fresh));

static cl::opt<std::string> ackRelaxSmt2(
    "ack-relax-smt2",
    cl::desc("--ack-relax: write the query of the last solve (the round that "
             "answered, or the whole query after a fallback) as SMT-LIB to "
             "this file"),
    cl::value_desc("file"), cl::init(""));

/// vc.ackermann-inconsistent when the pairs at fault are --ack-own drops
/// (or --ack-arm's premise classes)
static constexpr const char *ownBrokenMessage =
    "the model puts two reads of different objects whose constraint "
    "--ack-own or --ack-arm dropped at one index with different cells: it "
    "breaks A-INB or A-OWN (an access through one object reaches another "
    "object's cells), or a read that does not execute lands on another "
    "object; the answer is not built on it (run without --ack-own / "
    "--ack-arm)";

static cl::opt<bool> narrowOffsets(
    "narrow-offsets",
    cl::desc("With --seam and the Ackermann lowering: a read whose address "
             "lies in a recorded access of an object of size N reads at "
             "base + zext(low k bits of its offset), 2^k >= N; two such "
             "reads of one object are compared at k bits. Rests on A-INB "
             "for each such access (assume.a-inb, --seam-check states it; "
             "docs/design/Ackermann.md, \"Narrowed offsets\"). Off by "
             "default"),
    cl::init(false));

static cl::opt<uint64_t> narrowCheckRlimit(
    "narrow-check-rlimit",
    cl::desc("z3's resource limit per --narrow-check obligation (0: none). "
             "Default 50000000: untuned, a bound against runaway queries, "
             "not measured on a corpus; an exhausted one is "
             "narrow-check-unknown reason=rlimit. 64-bit; z3 enforces at "
             "most 4294967295 (a larger value is clamped, "
             "vc.limit-clamped)"),
    cl::init(50000000));

static cl::opt<bool> narrowCheck(
    "narrow-check",
    cl::desc("With --narrow-offsets: for each narrowed read index base + S, "
             "check that the A-INB of its read addresses gives S < 2^k (the "
             "narrow-check: lines of --seam-check, without the rule trail; "
             "also with --vcgen-only). That the narrowed index then equals "
             "the index is the LowBits lemma, not checked per run. Exit 5 "
             "if one is invalid, 7 if one is not proven"),
    cl::init(false));

static cl::opt<bool> seamStride(
    "seam-stride",
    cl::desc("R-STRIDE in SeaM (with --seam): a store-map entry b + o is "
             "skipped for a read at sea.ptr.index nodes with a promise over b "
             "whose offsets never reach o (docs/design/PtrIndex.md section "
             "0c). Uses the promises (premise.ptr-index) and, for a node "
             "with a byte offset K != 0, A-NOWRAP (only for b + size - 2^n <= "
             "K <= b, the window where in-bounds would give the same); "
             "--seam-check checks the "
             "firings under them. Opt-in, with known wrong answers (an "
             "unsat that should be sat): an entry outside its object "
             "justified by the signed no-wrap reading; after "
             "constant offsets are folded mod 2^n into a GEP's byte offset; a "
             "promise used where --check-ptr-index does "
             "not reach it (through memory, a block argument or an integer "
             "round trip)"),
    cl::init(false));

enum class AckMode { Auto, On, Off };
static cl::opt<AckMode> ackermannize(
    "ackermannize",
    cl::desc("Lower reads of read-only array constants (initial memories, "
             "memhavoc arrays) to fresh constants with functional-consistency "
             "constraints, after the solver boundary "
             "(docs/design/Ackermann.md)"),
    cl::values(clEnumValN(AckMode::Auto, "auto",
                          "on when the query has no store, except with "
                          "--solver=bitwuzla (default)"),
               clEnumValN(AckMode::On, "on",
                          "always (arrays used other than by select are kept)"),
               clEnumValN(AckMode::Off, "off", "never")),
    cl::init(AckMode::Auto));

enum class RoArrays { Array, Uf };
static cl::opt<RoArrays> roArrays(
    "ro-arrays",
    cl::desc("How the query states the read-only array constants the "
             "Ackermann lowering would lower (used only under select) when "
             "it does not lower them (--ackermannize=off, or auto that does "
             "not lower): as arrays, or as uninterpreted functions of their "
             "own index and cell sorts, uf.<A>(i) for select(A, i), "
             "consistency left to the solver (docs/design/Ackermann.md, "
             "\"Read-only arrays as functions\")"),
    cl::values(clEnumValN(RoArrays::Array, "array", "arrays (default)"),
               clEnumValN(RoArrays::Uf, "uf", "uninterpreted functions")),
    cl::init(RoArrays::Array));

static cl::opt<bool> vcFoldTopEqs(
    "vc-fold-top-eqs",
    cl::desc("Substitute the top-level facts of the query after the "
             "rewriting (T = c, the parts of concat(a, b) = c, Boolean "
             "constants; the defining conjunct stays), then simplify again, "
             "to a fixpoint, before the solver boundary and the Ackermann "
             "lowering; after the lowering, eliminate the top-level "
             "definitions x = c of constants (the Ackermann reads among "
             "them) into a model trail that extends the solver's model. "
             "Exact; needs --simplify (on under --seam); not with --reach "
             "or --ack-relax; counted vc.fold-top-eqs, vc.model-trail. "
             "Default: on where it applies (simplify on, no --reach, no "
             "--ack-relax; also under --smt2 / --split-smt2: the written "
             "query is equisatisfiable with the VC, not equivalent), else "
             "off, the reason in vc.fold-top-eqs-status; "
             "=true where it does not apply is an error, =false turns it "
             "off (docs/design/FoldTopEqs.md)"),
    cl::init(false));

static cl::opt<sea::ConcatIte> vcFoldConcatIte(
    "vc-fold-concat-ite",
    cl::desc("With the fold of --vc-fold-top-eqs on: the concat-ite hoist "
             "of each round, "
             "concat of numerals and ites on one condition -> ite of concats "
             "(counted vc.fold-top-eqs concat-ite=, refused "
             "concat-ite-refused=; docs/design/FoldTopEqs.md, \"The "
             "concat-ite hoist\")"),
    cl::values(clEnumValN(sea::ConcatIte::Off, "off", "no hoist"),
               clEnumValN(sea::ConcatIte::Numeral, "numeral",
                          "only when every leaf is a concat of numerals and "
                          "it makes no more ites than the parts have "
                          "(default)"),
               clEnumValN(sea::ConcatIte::All, "all",
                          "wherever it applies (leaves of any kind)")),
    cl::init(sea::ConcatIte::Numeral));

static cl::opt<bool> foldNoBaseSkip(
    "x-fold-top-eqs-no-base-skip", cl::Hidden,
    cl::desc("Test only: the fold of --vc-fold-top-eqs also substitutes a "
             "fact whose term mentions an object (skipped-base= counts 0; "
             "docs/design/PtrSegment.md, \"What F2 does then\")"),
    cl::init(false));

static cl::opt<bool> memLimitPlantReplay(
    "x-mem-limit-plant-replay", cl::Hidden,
    cl::desc("Test only: under --mem-limit, the replay of a sat hits the "
             "memory limit as it starts (as an allocation that fails there)"),
    cl::init(false));

static cl::opt<bool> modelTrailPlantSkip(
    "x-model-trail-plant-skip", cl::Hidden,
    cl::desc("Test only: with --vc-fold-top-eqs, the model is not extended "
             "by the trail (a replay that needs it diverges)"),
    cl::init(false));

static cl::opt<std::string> modelTrailOut(
    "model-trail-out",
    cl::desc("With the fold of --vc-fold-top-eqs on: write the model "
             "trail to this file "
             "(not stdout; with --split, <file>.part<N> per part), "
             "JSON lines, one elimination per line in order, terms in "
             "SMT-LIB over the symbols of the query (--smt2) "
             "(docs/design/FoldTopEqs.md, \"Model trail\")"),
    cl::value_desc("file"));

enum class VcDefs { Inline, Nest, Eq, Hidden };
static cl::opt<VcDefs> vcDefs(
    "vc-defs",
    cl::desc("Named address sums, after the Ackermann lowering "
             "(docs/design/SumNames.md): the index sums of the query that "
             "share a prefix get fresh constants def.<k>, each address is "
             "def.<k> + c or a parent's name plus the rest"),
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
    cl::init(VcDefs::Inline));

static cl::opt<bool> vcCanonicalSums(
    "vc-canonical-sums",
    cl::desc("Canonical linear forms of the query, the last encoding step "
             "before the solver (docs/design/CanonicalSums.md): every "
             "maximal bit-vector sum as P + ~N + c over one leaf order, "
             "equalities with a sum side balanced; exact, no assumption. "
             "Off by default (not tuned); not with --vc-defs"),
    cl::init(false));

static cl::opt<bool> solverNarySums(
    "solver-nary-sums",
    cl::desc("Give the solvers an n-ary bit-vector add, mul, and, or and xor "
             "of the query as one n-ary term (z3: one app, what z3's SMT-LIB "
             "parser builds from --smt2; Yices: one yices_bvsum, the same "
             "term) instead of a right-nested chain of binary ones; Bitwuzla "
             "always gets the left-associated chain. Every solver of the "
             "run's configuration (verdict, --smt2, --split-smt2, "
             "--seam-check, --narrow-check, --reach; not the words, split or "
             "eq-audit checks). "
             "Off by default (not tuned)"),
    cl::init(false));

enum class CanonNeg { Bvnot, Sub, Auto };
static cl::opt<CanonNeg> vcCanonicalSumsNeg(
    "vc-canonical-sums-neg",
    cl::desc("With --vc-canonical-sums: how a sum's negative leaves N are "
             "written (docs/design/CanonicalSums.md, \"The negation\")"),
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
    cl::init(CanonNeg::Bvnot));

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
    cl::desc("With --vc-canonical-sums: which equalities with a sum side "
             "are balanced (docs/design/CanonicalSums.md, \"Balancing "
             "equalities\")"),
    cl::values(clEnumValN(expr::CanonicalSums::EqForm::Balance, "balance",
                          "every one (default; not tuned)"),
               clEnumValN(expr::CanonicalSums::EqForm::Unshared, "unshared",
                          "only one with a side that is a sum used once in "
                          "the query (no other use): an equality of shared "
                          "sums keeps its canonical sides"),
               clEnumValN(expr::CanonicalSums::EqForm::Keep, "keep",
                          "none: each side's sum canonical on its own")),
    cl::init(expr::CanonicalSums::EqForm::Balance));

static cl::opt<expr::CanonicalSums::InnerForm> vcCanonicalSumsInner(
    "vc-canonical-sums-inner",
    cl::desc("With --vc-canonical-sums: what a sum inside a sum is "
             "(docs/design/CanonicalSums.md, \"Shared inner sums\")"),
    cl::values(clEnumValN(expr::CanonicalSums::InnerForm::Flatten, "flatten",
                          "merged into its parent's form: one flat form per "
                          "maximal sum (default; not tuned)"),
               clEnumValN(expr::CanonicalSums::InnerForm::SharedLeaf,
                          "shared-leaf",
                          "a sum used more than once in the query is "
                          "canonical on its own, one node, and a leaf of "
                          "its parents")),
    cl::init(expr::CanonicalSums::InnerForm::Flatten));

static cl::opt<bool> dagStats(
    "dag-stats",
    cl::desc("Print the size of the query as a DAG (vc.dag-size) and the "
             "distinct DAG nodes per operator (vc.dag-op: <op> <n>)"),
    cl::init(false));

static cl::opt<unsigned> rewriteBench(
    "x-rewrite-bench", cl::Hidden,
    cl::desc("Measurement only: at the last encoding step (before "
             "--vc-canonical-sums), rewrite the query N times with a fresh "
             "rewriter of the --simplify rules (BvRules.hh, no memory rule, "
             "no premise) and print the times and counters (rwbench.* "
             "lines; include/sea/Expr/RewriteBench.hh, docs/design/Arena.md). "
             "The query is not changed. Its time and nodes count in "
             "vc-time and the --max-nodes budget. 0: off"),
    cl::init(0));

static cl::opt<bool> arenaCompare(
    "x-arena-compare", cl::Hidden,
    cl::desc("Measurement only: at the place of --x-rewrite-bench, run the "
             "arena BV slice (include/sea/Expr/Arena/Machine.hh) and the "
             "current rewriter of the --simplify rules once each on the "
             "query and compare the outputs modulo term order (arena.* "
             "lines; docs/design/Arena.md, \"The BV slice\"). The query is "
             "not changed"),
    cl::init(false));

static cl::opt<std::string> arenaPolicy(
    "x-arena-policy", cl::Hidden,
    cl::desc("With --x-arena-compare (an error without it): the arena's "
             "policy, port (default), dag (DAG-aware: arena.vs-port and "
             "arena.cone-port lines added; docs/design/Arena.md, "
             "\"DAG-aware scheduler\") or reject"),
    cl::init("port"));

static cl::opt<bool> arenaNoRevisit(
    "x-arena-no-revisit", cl::Hidden,
    cl::desc("With --x-arena-compare: do not wake the nodes of rejected "
             "candidates when a node they would make appears "
             "(docs/design/Arena.md, \"Revisiting rejected candidates\")"),
    cl::init(false));

static cl::opt<bool> arenaNoFanoutRevisit(
    "x-arena-no-fanout-revisit", cl::Hidden,
    cl::desc("With --x-arena-compare: do not wake the nodes of rejected "
             "candidates when a fanout their costing read changes "
             "(docs/design/Arena.md, \"Revisiting rejected candidates\")"),
    cl::init(false));

static cl::opt<bool> arenaNoLookahead(
    "x-arena-no-lookahead", cl::Hidden,
    cl::desc("With --x-arena-compare: cost every step alone, without the "
             "follow-ups its rule enables (docs/design/Arena.md, "
             "\"Lookahead\")"),
    cl::init(false));

static cl::opt<std::string> arenaTies(
    "x-arena-ties", cl::Hidden,
    cl::desc("With --x-arena-compare --x-arena-policy=dag: the queue's order "
             "among nodes of one rank, id, term or walk (docs/design/Arena.md, "
             "\"Term-order ties in the queue\")"),
    cl::init(expr::arena::rw::tiesName(expr::arena::rw::kDefaultTies)));

static cl::opt<std::string>
    arenaLog("x-arena-log", cl::Hidden,
             cl::desc("With --x-arena-compare: write <prefix>.log, .in.terms, "
                      ".out.terms and .rules.json for utils/arena-certify.py"),
             cl::init(""));

static cl::opt<std::string> arenaDumps(
    "x-arena-dumps", cl::Hidden,
    cl::desc("With --x-arena-log: the query files, a comma-separated list of "
             "terms (docs/design/ArenaFormat.md; what utils/arena-check.py "
             "reads) and smt2 (for solvers; not read by the checker); "
             "default terms"),
    cl::init("terms"));

static cl::opt<bool> arenaLogInputRef(
    "x-arena-log-input-ref", cl::Hidden,
    cl::desc("With --x-arena-log and terms dumps: the log names "
             "<prefix>.in.terms and its hash instead of defining the input"),
    cl::init(false));

static cl::opt<bool> arithStats(
    "arith-stats",
    cl::desc("Print the multiplications, divisions and remainders of the "
             "query the solver gets, by operator, width and operand kind "
             "(numeral, ite of numerals, ite with symbolic leaves, two "
             "non-constant terms), with the distinct ite conditions, in "
             "total (arith.total, arith.op) and per source location of the "
             "sea op that made them (arith.loc; nodes made or rewritten by a "
             "later stage: unattributed). Works with --vcgen-only"),
    cl::init(false));
static cl::opt<bool> iteStats(
    "ite-stats",
    cl::desc("Report the values whose VC terms are ite trees (memories, "
             "addresses, integers feeding mul/div/rem) per source location, "
             "with leaves and conditions, and the loads at non-ground "
             "addresses by kind and location (ite.* lines; also with "
             "--vcgen-only; not with a split)"),
    cl::init(false));
static cl::opt<unsigned> iteStatsMax(
    "ite-stats-max",
    cl::desc("--ite-stats: the most ite.site lines per kind and ite.load-site "
             "lines (default 40; 0: all); the summary lines count the rest"),
    cl::init(40));

static cl::opt<bool> seamStats(
    "seam-stats",
    cl::desc("With --seam or --simplify: print the rewriter's counters as "
             "`seam.<name>: <n>` lines (stderr with --smt2, else stdout)"),
    cl::init(false));

static cl::opt<bool> seamPremises(
    "seam-premises",
    cl::desc("With --seam: use the named premises A-SEP (no cell is accessed "
             "through two different objects in one execution), A-NULL (no "
             "access of positive width through an object of size 0, such as "
             "null) and A-NOWRAP (an access address base + offset does not "
             "wrap); reported as assume.a-sep / a-null / a-nowrap. "
             "--seam-premises=0 uses no assumption: the rewriting is valid "
             "over plain bit-vectors and arrays"),
    cl::init(true));

/// What a static out-of-object access (an access with no alternative inside
/// its object) does to a run with the premises.
enum class OutOfObject { Report, Fallback };
static cl::opt<OutOfObject> seamOutOfObject(
    "seam-out-of-object",
    cl::desc("With --seam: what a static out-of-object access does (an "
             "access whose every address alternative is outside its "
             "object). report (default): warning vc.seam-out-of-object and "
             "the seam.out-of-object lines (where each lands: another "
             "object, a gap cell another provenance also reaches (shared), "
             "unknown, null, a gap); the premises stay, so an unsat holds "
             "for the executions that do not reach such an access (an object "
             "one may break A-SEP if it executes through that alternative "
             "and the cell is also accessed through the other object, a "
             "shared pair if both execute through the alternatives that "
             "meet, an unknown one may; whatever its class, one through "
             "null breaks A-NULL and one whose address wraps A-NOWRAP if "
             "it executes through that alternative). "
             "fallback: run again without the premises (as --seam-premises=0)"),
    cl::values(clEnumValN(OutOfObject::Report, "report",
                          "report and keep the premises (default)"),
               clEnumValN(OutOfObject::Fallback, "fallback",
                          "report, then run without the premises")),
    cl::init(OutOfObject::Report));

static cl::opt<bool> seamPruneSize0(
    "seam-prune-size0",
    cl::desc(
        "With --seam: rule addr.prune-size0 (docs/design/SeaM-provenance.md, "
        "step 0; uses A-NULL): drop the ite leaves of an access address "
        "(load, store, memory-operation range) that point into an object of "
        "size 0, such as null (default on; --seam-prune-size0=0 off)"),
    cl::init(true));

static cl::opt<bool> seamLayout(
    "seam-layout",
    cl::desc("With --seam and without the premises (--seam-premises=0, or "
             "--seam-out-of-object=fallback): decide the address compares of "
             "accesses and memop range tests between two placed objects at "
             "numeral offsets by their placed numerals (cmp.layout, "
             "mem.in-layout; uses: LAYOUT, a fact of the VC). Default on; "
             "never for program compares"),
    cl::init(true));

static cl::opt<bool> seamRowExpand(
    "seam-row-expand",
    cl::desc("With --seam: expand a read over a store whose address compare is "
             "unknown into ite(i = j, v, select(a, j)) (default). "
             "--seam-row-expand=0 keeps such a select for the solver (smaller "
             "queries when most compares stay unknown; ARM, --seam-arm, "
             "decides some)"),
    cl::init(true));

static cl::opt<bool> seamCancelNeg(
    "seam-cancel-neg",
    cl::desc("With --seam: x + (0 - x) cancels in a sum and in a pointer "
             "node's index pairs (add.cancel-neg, ptrindex.cancel-neg; "
             "exact). Default on; =0 for comparison"),
    cl::init(true));

static cl::opt<bool> seamShadowKeyIn(
    "seam-shadow-key-in",
    cl::desc("With --seam: a read of a shadow memory with pair keys at its "
             "own object's key compares offsets, not whole keys "
             "(shadow.key-in for a range, shadow.key-eq for a store; "
             "exact; docs/design/ShadowMemories.md). Default on; =0 for "
             "comparison"),
    cl::init(true));

static cl::opt<bool> seamShadowKeyCopy(
    "seam-shadow-key-copy",
    cl::desc("With --seam: a read through a memmove between shadow "
             "memories with pair keys reads the source at a pair key of "
             "the source object (shadow.key-copy; exact; "
             "docs/design/ShadowMemories.md). Default on; =0 for "
             "comparison"),
    cl::init(true));

static cl::opt<bool> seamShadowIndex(
    "seam-shadow-index",
    cl::desc("With --seam: a read of a shadow memory with pair keys "
             "continues past the writes of other objects at once, by a "
             "per-base index of the write chain (shadow.key-index; uses "
             "LAYOUT; docs/design/ShadowMemories.md). Default on; =0 for "
             "comparison"),
    cl::init(true));

static cl::opt<bool> seamRowGroup(
    "seam-row-group",
    cl::desc("With --seam: an expanded read over consecutive undecided "
             "writes of one value is one ite over the disjunction of their "
             "compares, built at once (row.store-group / row.smap-group; "
             "exact; linear in the chain, where merging one ite per write "
             "was quadratic). Default on; =0 for comparison"),
    cl::init(true));

static cl::opt<bool> seamCheckInbPremise(
    "seam-check-inb-premise",
    cl::desc("With --seam: check that the addresses of every cross-object "
             "decision (cmp.diff-base, cmp.size0-vacuous, arm.skip across "
             "objects, a read decided apart from a memset / memmove / "
             "memhavoc range, wow.commute, smap.commute and row.smap-skip "
             "against each entry) lie in accesses whose in-bounds "
             "condition the run "
             "recorded (counters premise.inb-checked / "
             "premise.inb-unrecorded; warning vc.inb-premise-unrecorded). "
             "Default off: the matcher is still too narrow (keyed companions, "
             "other normal forms of one address)"),
    cl::init(false));

static cl::opt<bool> seamPullIndex(
    "seam-pull-index",
    cl::desc("With --seam: pull a PTR_INDEX node through its first ite, the "
             "base or an index of any stride, within the leaf bound "
             "(PtrSort S4; counter ptrindex.pull-ite-index). "
             "Off: the parity rule only (the base ite, a stride-1 index "
             "ite)"),
    cl::init(false));

static cl::opt<unsigned> seamResolveIteNodes(
    "seam-resolve-ite-nodes",
    cl::desc("With --seam: resolve a loaded pointer through an ite of "
             "loaded values with at most N distinct ite nodes (a memoized "
             "map over the DAG; PtrSort S4, counter "
             "ptr.load-resolve-ite-dag). 0 (default): the leaf bound "
             "(at most 4 tree leaves) only"),
    cl::init(0));

static cl::opt<unsigned> seamPullConcat(
    "seam-pull-concat",
    cl::desc("With --seam: resolve a split pointer load (a concat of bytes) "
             "by pulling an ite condition out of the concat: one its ite "
             "bytes share, else the first of its first ite byte (counter "
             "ptr.load-resolve-concat.unshared); at most N pulls per load, "
             "kept only when a side reassembles a stored pointer (PtrSort "
             "S6 probe, counter ptr.load-resolve-concat). 0 (default): off"),
    cl::init(0));

static cl::opt<bool> seamCongruence(
    "seam-congruence",
    cl::desc("With --seam: decide two addresses apart when their "
             "difference is sum c_k x_k + d with 2^t dividing every c_k "
             "and not d (exact, no premise; rule cmp.congruence; e.g. "
             "T + 8i + 1 vs T + 8j). Default on; "
             "--seam-congruence=false off"),
    cl::init(true));

static cl::opt<bool> seamWideIteOpen(
    "seam-wide-ite-open",
    cl::desc("With --seam --seam-wide: W-ITE (a wide read over a write, an "
             "ite address split into leaf pairs) also when a pair is "
             "undecided: that leaf becomes the read at its own address "
             "(counter wide.ite-leaf-open). Default off: W-ITE only when "
             "every pair is decided (an open question, untuned)"),
    cl::init(false));

static cl::opt<unsigned> seamOffsetLeaves(
    "seam-offset-leaves",
    cl::desc("With --seam: the boundary's byte expansion of a width term "
             "at an ite address pushes the byte offset into the ite leaves, "
             "ite(c, x, y) + k -> ite(c, x + k, y + k), when the ite has at "
             "most this many distinct leaves (counters "
             "wide.expanded-ite-offset, wide.expanded-ite-offset-refused over "
             "the cap). 0: off. Default 8 (untuned: the cap of the access "
             "decisions). Only with --seam-wide (without it no width term "
             "reaches the boundary)."),
    cl::init(8));

static cl::opt<bool> seamLeafSplit(
    "seam-leaf-split",
    cl::desc("With --seam: R-LEAVES, a read at an ite address is the ite "
             "of the reads at its leaves when every leaf read is decided "
             "down the whole memory and a write gives every leaf (exact; "
             "counters row.leaf-split, ptr.load-resolve-leaves for a split "
             "pointer load whose bytes then share one ite spine; "
             "row.leaf-split-refused: a leaf reads the memory without "
             "writes). The address may be a node over an ite base; at most "
             "maxDecideLeaves (8) distinct leaves (counter "
             "row.leaf-split-node). Default on"),
    cl::init(true));

static cl::opt<bool> seamLeafSplitPartial(
    "seam-leaf-split-partial",
    cl::desc("With --seam: R-LEAVES also when some leaf reads are "
             "undecided: the decided leaves split, the undecided ones stay "
             "one read at the ite of them (exact; counters "
             "row.leaf-split-partial, row.leaf-split-residual-leaves). "
             "Default off (a tradeoff, untuned)"),
    cl::init(false));

enum class CompanionMode { Off, Exact, Check, Assume };
static cl::opt<CompanionMode> ptrCompanion(
    "ptr-companion",
    cl::desc("With --seam, opaque pointer mode: the pointer companion "
             "(PtrSort S6): an Expr-only memory of the stored pointers "
             "beside each pointer-indexed memory, read at split pointer "
             "loads (counters vc.ptr-companion, vc.ptr-companion-arrays)"),
    cl::values(clEnumValN(CompanionMode::Off, "off", "no companion (default)"),
               clEnumValN(CompanionMode::Exact, "exact",
                          "from_bits(bits) at q is ite(to_bits(c) = bits, c, "
                          "from_bits(bits)), c the companion's cell at q "
                          "(value-exact)"),
               clEnumValN(CompanionMode::Check, "check",
                          "the discharge of A-PTRINT: exact, and the "
                          "property is that every split pointer load reads "
                          "the companion's pointer (the program's "
                          "assertions are not checked): unsat = A-PTRINT "
                          "holds (seam.ptrint: holds / not discharged); "
                          "a sat replay names the failing loads "
                          "(seam.ptrint-violated / -unstored)"),
               clEnumValN(CompanionMode::Assume, "assume",
                          "A-PTRINT: the load is c (a pointer loaded from "
                          "memory is the one last stored there; assumed, "
                          "reported as seam.ptrint; a sat answer is "
                          "rerun with exact)")),
    cl::init(CompanionMode::Off));

static cl::opt<bool> seamArm(
    "seam-arm",
    cl::desc(
        "With --seam: ARM (thesis Ch. 5, include/sea/Expr/AddrRangeMap.hh): "
        "when the syntactic checks of a read-over-write compare leave it "
        "unknown, decide it false if the address range maps of the two "
        "addresses are disjoint (counter arm.skip). Same-base intervals "
        "need no assumption; different bases use A-SEP, which is "
        "assumed and reported (assume.a-sep: seam=<n>): an unsat holds "
        "if no cell is accessed through two objects. Never used for a "
        "compare of the "
        "program. "
        "--seam-arm=0 turns it off"),
    cl::init(true));

static cl::opt<bool> seamStoreMap(
    "seam-store-map",
    cl::desc("With --seam: Store-Map (thesis Ch. 6): compress writes to one "
             "object at numeral offsets into store-map terms (SMAP-NEW, "
             "SMAP-HIT), commute writes to different objects into allocation "
             "order (uses A-SEP), and read store-maps by R-HIT / R-MISS / "
             "R-SKIP / R-ABORT. Faster rewriting of long write sequences; the "
             "query is the same. Store-maps are expanded into stores before "
             "the solver sees the query. --seam-store-map=0 keeps linear "
             "chains of stores"),
    cl::init(true));

static cl::opt<std::string> seamTrail(
    "seam-trail",
    cl::desc("With --seam or --simplify: write the rule trail to "
             "<file>, one JSON record per rule firing, and the terms (one "
             "JSON record per node) to <file>.terms"),
    cl::value_desc("file"));

static cl::opt<bool> seamTrailText(
    "seam-trail-text",
    cl::desc("With --seam-trail: also print each firing's lhs and rhs terms "
             "(lhs_text / rhs_text, cut at 2000 characters)"),
    cl::init(false));

static cl::list<std::string> seamTrace(
    "seam-trace",
    cl::desc("With --seam or --simplify: print the firings of these rules to "
             "stderr as they happen (`seam-trace:` lines; `prefix*` matches a "
             "prefix, `all` every firing)"),
    cl::CommaSeparated, cl::value_desc("rule,..."));

static cl::opt<std::string> seamCheck(
    "seam-check",
    cl::desc("With --seam or --simplify: check every rule firing (or N of "
             "them, evenly spaced: --seam-check=N) with the solver: "
             "`premises => lhs = rhs` on its terms. Exit 5 if one "
             "is invalid or premise-false (its premise is false on every "
             "execution)"),
    cl::ValueOptional, cl::value_desc("N"));

static cl::opt<std::string> eqAudit(
    "eq-audit",
    cl::desc("With --seam: audit the equalities left undecided (Ackermann "
             "pairs, reads over a store or a memory-operation term the rules "
             "left undecided): N of each source (--eq-audit=N, default 200), "
             "each classified by the lowest level of facts that decides it "
             "(L0 none, L1 layout, L2 A-INB; `eq-audit:` lines)"),
    cl::ValueOptional, cl::value_desc("N"));

static cl::opt<unsigned>
    eqAuditTimeout("eq-audit-timeout",
                   cl::desc("Seconds per --eq-audit check (z3; default 5)"),
                   cl::init(5));
static cl::opt<uint64_t> eqAuditRlimit(
    "eq-audit-rlimit",
    cl::desc("z3's resource limit per --eq-audit check (0: none; "
             "deterministic, unlike --eq-audit-timeout). Untuned: unset "
             "until a corpus sweep sets a default. Checks that exhaust it "
             "are `unknown`, counted as unknown-rlimit"),
    cl::init(0), cl::value_desc("n"));

static cl::opt<unsigned> eqAuditShapes(
    "eq-audit-shapes",
    cl::desc("--eq-audit: the most frequent shapes printed per level "
             "(default 8)"),
    cl::init(8));

static cl::opt<unsigned> seamCheckTimeout(
    "seam-check-timeout",
    cl::desc("Seconds per --seam-check query (default 10; z3 and Bitwuzla)"),
    cl::init(10));
static cl::opt<uint64_t> seamCheckRlimit(
    "seam-check-rlimit",
    cl::desc("z3's resource limit per --seam-check query (0: none; "
             "deterministic, unlike --seam-check-timeout; z3 only, other "
             "backends warn). Untuned: unset until a corpus sweep sets a "
             "default. An exhausted query is `seam-check-unknown ... "
             "reason=rlimit`"),
    cl::init(0), cl::value_desc("n"));

static cl::opt<bool> seamCheckCost(
    "seam-check-cost",
    cl::desc("--seam-check: one `seam-check-cost: id=<n> rlimit=<n> "
             "time=<s>` line per checked firing, the resources of its "
             "query (rlimit: z3's count, the unit of --seam-check-rlimit; "
             "`-` for another backend)"),
    cl::init(false));

static cl::opt<std::string> seamPlantBug(
    "seam-plant-bug",
    cl::desc("Test only: make one rule wrong (sub.const, row.store-hit), to "
             "show that --seam-check catches it"),
    cl::Hidden);

static cl::opt<unsigned> seamRuleLimit(
    "seam-rule-limit",
    cl::desc("Test only: stop each rewrite after this many rule calls (the "
             "rewriter's maxRuleCalls; 0 = no limit), to show that the "
             "solver boundary does not depend on the rewriting finishing"),
    cl::init(0), cl::Hidden);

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

static cl::opt<sea::out::Format>
    outFormat("format", cl::desc("Output format of stdout"),
              cl::init(sea::out::Format::Text),
              cl::values(clEnumValN(sea::out::Format::Text, "text",
                                    "`key: value` lines (default)"),
                         clEnumValN(sea::out::Format::Jsonl, "jsonl",
                                    "one JSON object per line (see --agent)")));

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
    cl::desc("Also print BRUNCH_STAT <key> <value> lines (brunch's format)"),
    cl::init(false));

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

/// The run's settled answer \p v (sat / unsat: status 0; `none`: no
/// verdict; unknown). A sat of a summarized program is `unknown` with
/// status 10: its model reads fresh values at c·[*], or fails an
/// obligation, so it is not a run of the original until confirmed
/// (docs/design/PureLoops.md, D6).
static void emitResultRecord(StringRef v) {
  if (v == "sat" && gSummaryProgram) {
    sea::out::Record rec("summary-cex");
    rec.str("value", "unconfirmed").num("loops", gSummarized);
    rec.text = "summary-cex: unconfirmed loops=" + std::to_string(gSummarized);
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

static cl::opt<unsigned> solveTimeout(
    "timeout",
    cl::desc("Wall-clock limit of the solver's check in seconds (0: none; "
             "with --ack-relax, of the whole loop of rounds); "
             "VC generation (lowering, encoding, the SeaM rewrite) is not "
             "covered; on expiry `result: unknown` and `solve-timeout: true`"),
    cl::init(0), cl::value_desc("seconds"));

static cl::opt<unsigned> memLimit(
    "mem-limit",
    cl::desc("Memory limit in GB (0: none): RLIMIT_AS of the process, z3's "
             "memory_max_size, Bitwuzla's memory-limit; when hit, "
             "`result: unknown` and `mem-limit: hit`. macOS refuses "
             "RLIMIT_AS: the solvers' limits only (warning "
             "vc.mem-limit-unenforced)"),
    cl::init(0), cl::value_desc("GB"));

static cl::opt<bool> vcgenOnly(
    "vcgen-only",
    cl::desc("Stop once the VC is generated (after the solver boundary and "
             "the checks of the query): print the statistics and "
             "`result: none`, run no solver"),
    cl::init(false));

// --reach (lib/VC/Reach.cpp): reachability of check sites or blocks, not
// the safety query
static cl::opt<sea::ReachKind> reachKind(
    "reach",
    cl::desc("Decide, per target, whether an execution reaches it with every "
             "earlier assume holding (one query per target; not the safety "
             "query, no `result:` line)"),
    cl::init(sea::ReachKind::Off), cl::ValueOptional,
    cl::values(clEnumValN(sea::ReachKind::Off, "off",
                          "the safety query (default)"),
               clEnumValN(sea::ReachKind::Checks, "checks",
                          "every sea.assume, sea.assert and sea.unreachable "
                          "after the lowering (--reach alone)"),
               clEnumValN(sea::ReachKind::Checks, "", ""),
               clEnumValN(sea::ReachKind::Blocks, "blocks",
                          "every block after the lowering")));
static cl::opt<uint64_t> reachRlimit(
    "reach-rlimit",
    cl::desc("z3's resource limit per reach query (0: none; deterministic, "
             "unlike --timeout); a query over it is `unknown reason=rlimit`"),
    cl::init(0), cl::value_desc("n"));
static cl::opt<std::string> reachWitness(
    "reach-witness",
    cl::desc("Write the inputs of each reachable target's replayed run to "
             "<dir>/reach-<k>.txt (sea-run --input-file syntax)"),
    cl::value_desc("dir"));
// TEST ONLY: plant a fault to exercise --reach's checks of its answers
// (skip-assumes: the reach query without the assume facts; block-last: the
// last target's guard forced false; mismatch: one mismatch per replay)
static cl::opt<std::string> reachPlant("x-reach-plant", cl::Hidden,
                                       cl::init(""));
// concrete runs first (lib/VC/Reach.cpp, runReachRuns): the targets runs
// reach are not queried
static cl::list<std::string> reachCorpus(
    "reach-corpus",
    cl::desc("Before any reach query, run these corpus files (or every file "
             "of these directories; sea-run --input-file syntax, e.g. an "
             "earlier --reach-witness directory) on the program the targets "
             "are on; a target a run reaches is reachable via=run, not "
             "queried"),
    cl::value_desc("dir|file"), cl::CommaSeparated);
static cl::opt<uint64_t> reachFuzz(
    "reach-fuzz",
    cl::desc("After the --reach-corpus runs, N fuzz trials (sea-run --fuzz "
             "mutations) before any reach query; targets they reach are not "
             "queried"),
    cl::init(0), cl::value_desc("N"));
static cl::opt<uint64_t>
    reachSeed("reach-seed", cl::desc("The seed of --reach-fuzz (default 0)"),
              cl::init(0), cl::value_desc("n"));
static cl::opt<std::string> reachPrograms(
    "reach-programs",
    cl::desc("Write R_T, the program with every assert dropped and an "
             "assert(false) at T (sea-opt --sea-reach-target), for each "
             "reach target T to <dir>/reach-<k>.mlir and exit: no query"),
    cl::value_desc("dir"));
static cl::opt<bool> reachIncremental(
    "reach-incremental",
    cl::desc("One solver for every reach query, check-sat-assuming the "
             "target's guard (default without --reach-corpus / "
             "--reach-fuzz); =false: a new solver per target, the guard "
             "asserted (default with them: the queries left are mostly "
             "unreachable targets)"),
    cl::init(true));
static cl::opt<bool> reachModelRuns(
    "reach-model-runs",
    cl::desc("The replay of a reachable target's model decides every target "
             "it reaches whose query is still to come (via=model-run; "
             "default on)"),
    cl::init(true));
static cl::opt<bool> reachKeepSites(
    "reach-keep-sites",
    cl::desc("With --reach: the lowering's canonicalize replaces a tagged "
             "assume / assert of the constant true by a reach-site marker "
             "(sea.print with its sea.reach_site; inert in the VC) instead "
             "of erasing it, so the site stays a target (utils/cover-diff.py)"),
    cl::init(false));
static cl::opt<bool> reachFoldFacts(
    "reach-fold-facts",
    cl::desc("With --reach and --lower: run sea-assume-fold and "
             "sea-prune-edges (off under --reach by default: everything stays "
             "visible). Exact for the safety query only: they can make "
             "checks constant (canonicalize erases them with their reach "
             "sites) and blocks dead (erased with their checks), and remove "
             "prefixes of executions that block later, so targets disappear "
             "and reach sites change; an opt-in for performance "
             "(docs/design/AssumeFold.md, docs/design/PruneEdges.md)"),
    cl::init(false));
static cl::opt<bool> reachFailures(
    "reach-failures",
    cl::desc("With --reach: the failure of every tagged assert is a target "
             "too (op=sea.print of=sea.assert.fail, id <assert id>.fail): "
             "reached iff an execution reaches the assert with its "
             "condition false (utils/cover-diff.py)"),
    cl::init(false));
static cl::opt<bool> reachQuery(
    "reach-query",
    cl::desc("=false: no reach query; the --reach-corpus / --reach-fuzz runs "
             "decide what they reach, every other target is `unknown "
             "reason=no-query` (a witness of one lowering replayed on "
             "another, utils/cover-diff.py)"),
    cl::init(true));
static cl::opt<sea::ReachOrder> reachOrder(
    "reach-order", cl::desc("The order of the reach queries"),
    cl::init(sea::ReachOrder::Deepest),
    cl::values(clEnumValN(sea::ReachOrder::Program, "program", "program order"),
               clEnumValN(sea::ReachOrder::Deepest, "deepest",
                          "reverse program order (default): a model's run "
                          "passes through the targets before its own")));

// Flow logs (docs/reference/logging.md). Every event is written whole and
// flushed, so the phase in progress is visible when a run is killed.
static sea::log::Tag logPhase(
    "vc.phase", 1,
    "the start and end of each sea-vc phase (lower, encode, simplify, "
    "solver-term, ackermann, solve, replay, replay-original); the end with "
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
    cl::desc("A memory heartbeat on stderr, or the log file: an alias of "
             "--log=vc.mem (=false: vc.mem:0); `log: vc.mem beat` lines "
             "every --mem-trace-interval seconds while Expr nodes are made "
             "and `log: vc.mem phase-end` lines: rss, live nodes, the "
             "operators with the most live nodes, the rules fired since the "
             "last beat, the sea ops that made the most nodes "
             "(docs/agents/blowups.md)"),
    cl::init(false), cl::cb<void, bool>([](bool on) {
      sea::log::select(on ? "vc.mem" : "vc.mem:0", "--mem-trace");
    }));

static cl::opt<double> memTraceInterval(
    "mem-trace-interval",
    cl::desc("Seconds between vc.mem beats (default 10, untuned; a beat "
             "also waits 20 times its own census's time; 0: at every check, "
             "every 4096 nodes made, however slow)"),
    cl::init(10.0), cl::value_desc("seconds"));

static cl::opt<unsigned> memTop(
    "mem-top",
    cl::desc("The length of each top list of vc.mem beats and of a budget "
             "stop's census (default 8)"),
    cl::init(8), cl::value_desc("n"));

static cl::opt<unsigned> memWatchStep(
    "mem-watch-step",
    cl::desc("Testing only: the --mem-trace / budget checks run every <n> "
             "Expr nodes made (default 4096; --max-nodes=<m> lowers it to "
             "m/8)"),
    cl::init(4096), cl::value_desc("n"), cl::Hidden);

static cl::opt<std::string> budgetTestHit(
    "budget-test-hit",
    cl::desc("Testing only: the budgets report a hit (resource=test, error "
             "vc.test-budget, status 8) at the end of the named phase, if "
             "they are still armed (not after the solver answered or reach "
             "decided)"),
    cl::init(""), cl::value_desc("phase"), cl::Hidden);

static cl::opt<uint64_t> maxNodes(
    "max-nodes",
    cl::desc("Budget of live Expr nodes (hash-consed, 0: none), for "
             "encoding and solving (not after the solver answered): when "
             "exceeded, stop with `result: unknown`, `budget: hit "
             "resource=nodes` and the census (budget.* lines), error "
             "vc.node-budget, status 8; checked every n/8 (at most 4096) "
             "nodes made and at phase boundaries (deterministic)"),
    cl::init(0), cl::value_desc("n"));

static cl::opt<uint64_t> maxRss(
    "max-rss",
    cl::desc("Budget of resident memory in MiB (0: none): as --max-nodes, "
             "`budget: hit resource=rss`, error vc.rss-budget (an error "
             "vc.rss-budget-unsupported at startup where the process's "
             "memory cannot be read); checked every "
             "4096 Expr nodes made and at phase boundaries (not inside the "
             "solver's check: --mem-limit bounds that)"),
    cl::init(0), cl::value_desc("MiB"));

static cl::opt<bool> progress(
    "progress",
    cl::desc("Log the start and end of each phase on stderr, or the log "
             "file: an alias of --log=vc.phase (=false: vc.phase:0) (lower, "
             "encode, simplify, solver-term, "
             "ackermann, solve, replay, replay-original); the end with time, "
             "memory and sizes; progress lines inside encode "
             "(--progress-interval)"),
    cl::init(false), cl::cb<void, bool>([](bool on) {
      sea::log::select(on ? "vc.phase" : "vc.phase:0", "--progress");
    }));

static cl::opt<double> progressInterval(
    "progress-interval",
    cl::desc("vc.phase progress lines inside encode: one when this many "
             "seconds passed since the last (checked before each op and "
             "after each block); 0: one after every block (default 10, "
             "untuned); under --mem-limit also how often the "
             "mem-limit-progress note is refreshed"),
    cl::init(10.0), cl::value_desc("seconds"));

static cl::opt<uint64_t> memLimitPlant(
    "mem-limit-plant",
    cl::desc("Testing only: before encode op <n> (1, 2, ... in encoding "
             "order; 0: off), end the run as an allocation failing under "
             "--mem-limit would"),
    cl::init(0), cl::value_desc("n"), cl::Hidden);

static cl::opt<bool> memLimitPlantLlvm(
    "mem-limit-plant-llvm",
    cl::desc("Testing only: with --mem-limit-plant, fail through LLVM's "
             "out-of-memory path (llvm::report_bad_alloc_error, as an LLVM "
             "container's failed allocation does) instead of operator new's"),
    cl::init(false), cl::Hidden);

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
        memLimitPlantLlvm ? llvm::report_bad_alloc_error("planted", false)
                          : memLimitHit();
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

/// --mem-limit: an allocation that fails (operator new; Bitwuzla, the VC)
/// ends the run as unknown (LLVM containers fail through
/// llvm::report_bad_alloc_error: memLimitHitLlvm). Writes without allocating.
[[noreturn]] static void memLimitHit() {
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
  // a hit after the run's result line keeps its status (the answer is
  // settled; `result: sat` never goes with status 3)
  const bool settled = gResultPrinted;
  if (!settled) {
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
  if (jsonl)
    (void)!::write(1, jmsg, sizeof(jmsg) - 1);
  else
    (void)!::write(1, msg, sizeof(msg) - 1);
  // where: the phase in progress, and the last progress tick of encode
  memPhaseNote.write(1);
  memProgressNote.write(1);
  writeMemCurOp(1);
  static const char err[] =
      "Error: memory limit (--mem-limit) hit [vc.mem-limit]\n";
  (void)!::write(2, err, sizeof(err) - 1);
  ::_exit(settled ? gSettledStatus : 3);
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
  (void)!::write(2, err, sizeof(err) - 1);
  ::_exit(settled ? gSettledStatus : 3);
}

/// The LLVM bad-alloc handler (llvm::safe_malloc, SmallVector growth, ...);
/// it must not return.
[[noreturn]] static void memLimitHitLlvm(void *, const char *, bool) {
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
  ::_exit(8);
}

static cl::list<std::string> configFiles(
    "config",
    cl::desc("Read options from a config file (LLVM config-file syntax: # "
             "comments, @file includes relative to the file); repeatable, "
             "the configs' options come before the command line's, so later "
             "ones win. A bare name (no '/', no extension) is <name>.cfg in "
             "$SEA_MLIR_PROFILE_PATH, then <prefix>/share/sea-mlir/profiles, "
             "then, for a build directory, the source tree's profiles/ "
             "(docs/Profiles.md)"),
    cl::value_desc("file|name"));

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
  }
  out.append(rest.begin(), rest.end());
  return true;
}

static cl::opt<sea::PrintMode> printMode(
    "print",
    cl::desc("Output of the program's print ops (sea.print*) in a sat "
             "replay"),
    cl::init(sea::PrintMode::Lines),
    cl::values(clEnumValN(sea::PrintMode::Lines, "lines",
                          "one `print:` line each, scopes as dotted paths "
                          "(default)"),
               clEnumValN(sea::PrintMode::Tree, "tree", "indented by scope"),
               clEnumValN(sea::PrintMode::Off, "off", "none")));

static cl::opt<uint64_t>
    printLimit("print-limit",
               cl::desc("At most this many print lines (0: no limit)"),
               cl::init(1000));

static cl::opt<bool>
    printLocs("print-locs",
              cl::desc("Append at=<file:line:col> [at_name=<name>] "
                       "to print lines"),
              cl::init(false));

static cl::opt<sea::PrintRefs> printRefs(
    "print-refs",
    cl::desc("Convert the program's prints before the lowering "
             "(docs/design/Print.md)"),
    cl::init(sea::PrintRefs::AsIs),
    cl::values(
        clEnumValN(sea::PrintRefs::AsIs, "asis", "as written (default)"),
        clEnumValN(sea::PrintRefs::Weak, "weak",
                   "by name (sea-print-weaken): nothing kept alive; a value "
                   "optimized away prints <dangling: name>"),
        clEnumValN(sea::PrintRefs::Strong, "strong",
                   "SSA operands (sea-print-strengthen): the values are kept "
                   "through the lowering")));

// Case splitting of the VC (sea/VC/Split.h, docs/design/Split.md)
static cl::list<std::string> splitBool(
    "split", cl::CommaSeparated,
    cl::desc("Split the VC on a Boolean: an i1 value or a block guard of the "
             "encoded program, by VC name (%x, nd.<site>, ^bb3) or "
             "@<file>:<line> (the one i1 op result there). Two parts: the "
             "value fixed to 1 / 0 (the guard to true / false) before SeaM "
             "rewrites its uses, each with its condition. Repeatable "
             "(nested splits)"),
    cl::value_desc("selector"));
static cl::list<std::string> splitLeaves(
    "split-leaves", cl::CommaSeparated,
    cl::desc("Split the VC on an address or integer (iN, N > 1) value whose "
             "term is an ite tree (an address: or ptr-from-bits of one): one "
             "part per distinct leaf, the value fixed to the leaf, with the "
             "disjunction of the leaf's path conditions. Selector as for "
             "--split (an address or integer op result or block argument)"),
    cl::value_desc("selector"));
static cl::opt<bool> splitAuto(
    "split-auto",
    cl::desc("Heuristic (needs --seam): one VC generation without a solver "
             "picks the ite-valued address whose term the most open alias "
             "questions (IS_OVERLAP) contain, then splits on its leaves "
             "(--split-leaves); ranks the candidates as split.candidate "
             "lines"),
    cl::init(false));
static cl::opt<bool> splitCandidatesOpt(
    "split-candidates",
    cl::desc("List split targets and exit (needs --seam; no solver, "
             "`result: none`): the pick run of --split-auto, then every "
             "ite-valued address (split.leaves-candidate, for "
             "--split-leaves) and the i1 values and block guards in the ite "
             "conditions behind open alias questions or in the indices of "
             "array reads (split.bool-candidate, for --split), ranked by "
             "those questions, then those reads; and the integer and i1 "
             "values and guards by the mul/div/rem nodes they control "
             "(split.arith-candidate) (heuristics)"),
    cl::init(false));
static cl::opt<unsigned> splitCandidatesMax(
    "split-candidates-max",
    cl::desc("--split-candidates: the most split.bool-candidate and "
             "split.arith-candidate lines (default 20; 0: all); the "
             "split.candidates and split.arith-candidates lines count the "
             "dropped ones"),
    cl::init(20));
static cl::opt<unsigned> splitMaxParts(
    "split-max-parts",
    cl::desc("Hard cap on the number of parts of a split (default 64, "
             "untuned): more is an error (vc.split-max-parts); raise it for "
             "nested splits or wide leaf sets"),
    cl::init(64));
static cl::opt<unsigned> splitMaxPaths(
    "split-max-paths",
    cl::desc("--split-leaves: the most root-to-leaf paths of an ite tree "
             "(default 1024)"),
    cl::init(1024));
static cl::opt<bool> splitCheck(
    "split-check",
    cl::desc("Check the construction of every split level with z3 (default "
             "on): its case conditions are exhaustive (valid disjunction) "
             "and the chosen case's condition implies term = value; "
             "split.check lines; a failed check is exit 5"),
    cl::init(true));
static cl::opt<uint64_t> splitCheckRlimit(
    "split-check-rlimit",
    cl::desc("z3 rlimit of each --split-check query (default 10000000; 0: "
             "none); an exhausted one is unknown, reported"),
    cl::init(10000000));
static cl::opt<bool> splitStopOnSat(
    "split-stop-on-sat",
    cl::desc("Stop at the first part whose answer is sat (the verdict is sat "
             "then; the parts not run are not reported)"),
    cl::init(false));
static cl::opt<std::string>
    splitPlant("x-split-plant", cl::Hidden,
               cl::desc("Test only: plant a split construction bug "
                        "(drop-case, wrong-value) for --split-check"));
static cl::opt<std::string> splitSmt2(
    "split-smt2",
    cl::desc("Write the query of part N to <prefix>.part<N>.smt2 (the "
             "solver's SMT-LIB, as --smt2 prints it); with --vcgen-only, "
             "nothing is solved"),
    cl::value_desc("prefix"));

static cl::opt<bool> agent("agent",
                           cl::desc("Print a terse guide for agents and exit"),
                           cl::init(false));

static const char *const agentGuide = R"(sea-vc agent guide (plain, terse)

WHAT: verifies a sea.program with a SeaHorn-style verification condition:
symbolic execution of each block (OpSem) plus a VC that connects blocks
(block Booleans, edge conditions, block arguments). sat means the assertion
can fail; the counterexample is then replayed in the interpreter (sea-run's
semantics) and every computed value is checked against the model.

SLOW OR TIMEOUT: read docs/agents/slow-vc.md. First commands:
  sea-vc p.mlir <flags> --smt2 > q.smt2; z3 -v:10 -st q.smt2   # size or
                                 #   search: num-exprs per step, conflicts
                                 #   (the query is the solving run's,
                                 #   folded by --vc-fold-top-eqs unless
                                 #   =false: equisatisfiable with the VC;
                                 #   the query-diff tools turn it off)
  sea-vc p.mlir <flags> --z3-param=verbose=10   # the same inside a run
  sea-vc p.mlir <flags> --dag-stats --vcgen-only  # size with sharing
  sea-vc p.mlir <flags> --ack-dump-pairs=f --eq-audit   # big terms by value
  utils/reduce-test.py (--agent): reduce on a counter, not on time

WHY BEAT MANUAL: the VC is exhaustive over all nondet values; the replay
turns a solver model into a concrete run you can trust (or exposes a VC bug).

INPUT FORM (checked; anything else is an error, never approximated):
  loop-free; one sea.halt; exactly one sea.assert immediately before it;
  no critical edges; sea.cond_br targets distinct. Also: no sea.halt and
  no sea.assert (every path ends in sea.unreachable): statically safe.
  nsw / nuw flags are binding semantics (a front end that does not trust
  them strips them: sea-wrap-flags mode=drop). The VC encoding ignores them
  (the value wraps, as in SeaHorn: an over-approximation); --range-fold=on
  uses them (counted: vc.range-fold wrap-flags=). sea-wrap-flags turns
  them into assumes or asserts.
  seaimp variables (seaimp.var / get / set, region ops on memory
  variables, docs/design/SeaImp.md) need --lower: sea-lower-seaimp makes
  them SSA values right after parsing, one program after the other (a
  read before any set is the nondet of the var's site; pointers start
  null); without --lower they are error vc.seaimp.
  Loops (back edges in the CFG) need --lower --unroll=k: sea-lcssa, then
  sea-unroll{bound=k}, first (before sea-lower-seaimp, which then builds
  the joins of seaimp variables on the loop-free result): k executions of each
  loop head per context (a loop whose body runs n times needs k = n + 1);
  copied sites get a context (`[7] ctx [3, 0]`, VC name nd.7.3.0); a
  feedback edge past k goes to a cut (sea.unreachable): the answer holds
  for executions within the bound only (assume.unroll-bound), unless
  --unroll-check-cuts checks the cuts after an unsat: a separate sea-vc
  run (its warnings relayed) on the cut query (sea-unroll-cut-query:
  asserts assumed, each cut an assert of false), run in rounds: after a
  sat that reaches a cut, that cut is assumed unreachable and the query
  runs again (one sea-vc run per round, at most one per cut), so every
  reachable cut is reported: one unroll-bound-reached: head=<id>
  ctx=[i,j] per reached cut (read before the lowering; status 9), then
  unroll-cuts: unreachable|reached|unknown|error cuts=<m> reached=<r>
  [incomplete=unknown|error] (a later round unknown: still 9, the list
  may miss cuts; a later round's error: the run's status, the cuts so far
  listed; the reached cuts ordered by head id, then context); before them
  the last round's ledger lines (when every cut is reached, the last sat
  round's) (assume.*,
  seam.premises, seam.out-of-object*, seam.ptrint*, seam.inb-violation*,
  premise.failed, vc.goal-constant) and the lines that explain a failure
  status of the job (seam-check*, narrow-check*, budget*), with the prefix
  unroll-cuts. (the answer rests on them); the job's diagnostics (stderr)
  are relayed with kinds [unroll-cuts.<kind>]. With a job, the cut check asks whether an
  execution the job considers reaches a cut: --check-inb: the cut query
  is made of the instrumented program (bounds checks assumed, the
  program's asserts dropped as the job drops them) and runs after an
  unsat of every part, before check-inb.discharges (under= keeps
  unroll-bound unless no cut is reachable, then adds the cut query's
  assume.* in effect); --reach (=checks): the cuts
  are targets of the run, read after reach.summary: (a reachable cut:
  status 9 over 0 and 3). A finding (sat) wins: no cut check. Other jobs
  are error unroll.cut-check-job with the reason (--check-align,
  --check-ptr-index[-assume-asserts], --range-fold=check,
  --ptr-companion=check, --reach=blocks, --reach-fold-facts,
  --reach-programs, --vcgen-only, --smt2, --split*). An asserted
  sea.box.all is dropped from the cut query (it has no assume form;
  assuming less is sound). An irreducible CFG is
  error unroll.irreducible.
  Per-loop bounds: --unroll-at=<head id>=<k> (repeatable; the id of
  unroll-bound-reached: head=) and --unroll-bounds=<file> (the loops file,
  docs/reference/loops-file.md: {"programs": {<name>: {"loops": [{"head",
  "bound"}]}}}, children nested); the command line wins over the file,
  --unroll is the bound of the loops neither names (required). Inside an
  outer loop a bound is per outer iteration. An unknown head is error
  unroll.unknown-head (naming the heads; without --program a head must head
  a loop in every selected program), an unknown program or a bad file
  unroll.bounds-file. --unroll-loops-out=<file> writes the loops file: each
  loop's head id, location, depth, exits, children and bound; after
  --unroll-check-cuts again, with the reached cuts per loop: raise the
  bounds of the loops with reached cuts and pass it back with
  --unroll-bounds.
  Line: unroll: bound=<k> copies=<n> cuts=<m> loops=<l> [at=<head>:<k>,...]
  (at=: the per-loop bounds, only when given). A sat replays
  with one value per (site, context); --replay-original runs the program
  with its loops, the interpreter giving each site the context sea-unroll
  gives its copy. docs/design/Unroll.md.
  sea.loop (a structured loop, docs/design/PureLoops.md) needs --lower
  --unroll=k too: sea-inline-loops makes each a CFG loop (the head keeps
  its block id, sites get the contexts the interpreter gives the
  iterations) before sea-lcssa and sea-unroll, so it unrolls, cuts and
  writes the loops file as that CFG loop; --replay-original replays on the
  sea.loop itself. Without --unroll: error vc.loop-unlowered.
  A sea.loop summary (inv, post j regions; docs/design/PureLoops.md) is
  ignored unless --summarize-loops (needs --lower): sea-summarize-loops
  runs first and replaces each summarized loop by assert Inv(s0)
  (sea.summary.init), a fresh state at context [*] (nd.<site>.s) with Inv
  assumed, one copy of the body (its sites at [*], its asserts kept),
  assert Inv(s') on loop.next (sea.summary.step, then blocked), and on an
  exit with post j: assert Post_j (sea.summary.exit), fresh exit values
  with Post_j assumed. unsat proves the original (the obligations are in
  the query). A confirmed sat is no run of the original (fresh values, or
  a wrong summary; the failing assert's name= says which obligation):
  summary-cex: unconfirmed loops=<n>, result: unknown, status 10; confirm
  by unrolling. First slice, refused per loop with a warning (the loop
  stays, so --unroll unrolls it): summarize.nested (in a sea.loop body or
  a CFG loop), summarize.inner-loop, summarize.state-type (a fresh value
  that is not an integer or a memory), summarize.mem-pointer-pieces /
  summarize.mem-tracked (a memory is havocked and the program stores a
  pointer / tracks modifications). Not with --replay-original, --check-inb
  or --reach; --seam is error summarize.seam (an unsat would rest on
  A-INB, whose --check-inb job does not run on a summarized program yet).
  Line: summarize: loops=<n> refused=<m>.
  sea.box.all (a claim over a box of 1-2 i64 indices, docs/design/BoxAll.md)
  needs --lower: sea-lower-box-all replaces it by its body at one
  arbitrary index (nondet box.all.<tag>.<d>, assume t <u trip count; a box
  that may be empty is entered only when it is not) where its result
  reaches sea.assert through i1 sea.and / sea.or only; any other use is an
  error box-all.use-<assume|branch|negation|select|print|value> (no
  unrolling fallback). A box of constant upper bounds (the op folders
  reduce them to one before sccp: sea.const, arithmetic on constants;
  nsw / nuw only when they keep the promise) with at most K indices
  (--box-all-expand=K <= 1024, untuned default 16) is expanded instead:
  the body at every index, and-reduced (same polarity rule). Prints
  vc.box-all: dead= empty= expand-max= expanded= guarded= lowered=
  nondets=. Use it for claims whose instances
  are each expensive (a read of a memory through many writes: one index
  replaces them all); keep a
  claim whose instances are each matched by an assumption instance (e.g.
  pairwise distinctness assumed and asserted) as explicit conjunctions:
  one arbitrary instance hides the match and was measured slower.
  sea.box.set (cell p + stride*t := f(t) for t < n, a pure integer body;
  docs/design/BoxSet.md) needs --lower: sea-expand-box-set turns a
  constant count into one store per cell (arrays and --seam); a symbolic
  count is error vc.box-set-symbolic, more than 2^16 cells
  vc.box-set-large (memset's bound; above 1024 a warning). --mem=lambda keeps every set and encodes its
  definition (any count); a set of a pair-key shadow memory is then error
  shadow.box-set-pair. --check-inb checks a data memory's set as one
  range (n == 0 or deref(p, n)); a symbolic count is then error
  vc.box-set-symbolic (the job runs --seam) until the SeaM term.

TYPICAL:
  sea-vc p.mlir                  # solve with z3, replay if sat
  sea-vc p.mlir --solver=yices   # same with Yices 2
  sea-vc p.mlir --sink-assumes   # one assume (the conjunction of the
                                 #   assumes on the path) before the assert,
                                 #   instead of one per site (exact; a solver
                                 #   tradeoff: vc.sink-assumes: <n moved>)
  sea-vc p.mlir --solver=yices --yices-param=random-seed=7  # a Yices search
                                 #   parameter (seed variance of a timing);
                                 #   --yices-logic=QF_BV / --yices-config=
                                 #   key=value choose the context (default:
                                 #   Yices' general one). Printed as
                                 #   solver.yices-{param,logic,config} lines
  sea-vc p.mlir --solver=bitwuzla  # same with Bitwuzla (only if sea-mlir was
                                 #   built with -DBITWUZLA_ROOT=<install>;
                                 #   else an error)
  sea-vc p.mlir --lower --solver=arena  # experiment backend: each check's
                                 #   assertions rewritten by the arena (the
                                 #   pipeline of sea-terms --rewrite=dag),
                                 #   then z3 with the tactic postblast (z3's
                                 #   qfbv stage after the bit-blast; simplify
                                 #   first with a division or remainder);
                                 #   --z3-tactic=aig|bitblast|default|
                                 #   <tactic> replaces it. A query
                                 #   outside the Boolean / bit-vector layer
                                 #   (an array left: --ackermannize=off, a
                                 #   store the eager lowering keeps) is error
                                 #   vc.arena-unsupported, exit 1, never
                                 #   solved another way. Push / pop and
                                 #   repeated checks (--reach, --ack-relax-
                                 #   mode=incremental) solve each check's
                                 #   whole assertion set anew. Models are of
                                 #   the asserted query (atoms the rewrite
                                 #   removed: any value; dropped definitions:
                                 #   their terms' values) and replay as
                                 #   usual. --arena-effort=full|fast (full),
                                 #   --arena-drop-defs (off), --arena-log=
                                 #   <prefix> (certificate log per check, for
                                 #   utils/arena-certify.py). --timeout
                                 #   covers the bit-vector check, rewrite and
                                 #   solve (the rewrite is not interrupted);
                                 #   --reach-rlimit is z3's after the
                                 #   rewrite. The auxiliary checks
                                 #   use z3. docs/design/QfbvDriver.md
  sea-vc p.mlir --smt2           # print the query (SMT-LIB) only: a
                                 #   header (; sea.smt2-dialect, one
                                 #   ; sea.smt2-nonportable <name> line per
                                 #   construct Yices or Bitwuzla does not
                                 #   read, warned smt2.nonportable.<name>),
                                 #   (set-logic ALL | --z3-logic), the query
                                 #   z3 solves, under z3's names
  sea-vc p.mlir --smt2 --smt2-dialect=portable  # for z3, Yices 2.8 and
                                 #   Bitwuzla 0.9: mul overflow (z3's
                                 #   bvumul_noovfl, ...) and bvredor /
                                 #   bvredand expanded exactly; z3 then solves
                                 #   another (equivalent) query. No portable
                                 #   form: const-array (not Yices), lambda,
                                 #   quantifiers, array-map/-default, as-array
  sea-vc p.mlir --lower --seam --terms > q.terms  # the query --smt2
                                 #   prints, in the arena term format
                                 #   (docs/design/ArenaFormat.md; atoms =
                                 #   the VC's symbol names; mul overflow /
                                 #   bvredor / bvredand in the portable
                                 #   form, terms.expanded: <name> on
                                 #   stderr; terms.nodes: <n>). Pure bit-
                                 #   vector / Boolean only: arrays (memory
                                 #   without --seam, a read --seam leaves
                                 #   to an array, --mem=lambda), lambdas,
                                 #   uninterpreted functions stop with
                                 #   vc.terms-not-bv naming them. Solve,
                                 #   rewrite or convert it with sea-terms
                                 #   (sea-terms --agent)
  sea-vc p.mlir --lower --seam --split-leaves=@f.cc:768  # one part per leaf
                                 #   of the address loaded there, each with
                                 #   its counters, answer and time (SPLIT;
                                 #   --split-auto picks one)
  sea-vc p.mlir --lower --seam --split-candidates  # list what --split and
                                 #   --split-leaves can split on, ranked by
                                 #   the open alias questions (none open:
                                 #   by the array reads whose index they
                                 #   are in), and by the mul/div/rem they
                                 #   control; no solver
  sea-vc p.mlir --lower --split-leaves=@f.cc:286  # one part per value of a
                                 #   path-merged integer (a column index):
                                 #   each part multiplies by a constant
  sea-vc p.mlir --lower --ite-stats --vcgen-only  # which memories,
                                 #   addresses and integers feeding
                                 #   arithmetic are ite trees over block
                                 #   guards, and the loads at non-ground
                                 #   addresses, per source line; no solver
  sea-vc p.mlir --format=jsonl   # every stdout line one JSON object (jq;
                                 #   OUTPUT FORMATS)
  sea-vc p.mlir --timeout=600 --mem-limit=16  # limits: the solver's check
                                 #   (wall clock, s; z3 timeout, Bitwuzla
                                 #   time-limit-per, Yices a watchdog that
                                 #   stops the search) and the process's
                                 #   memory (GB: RLIMIT_AS, z3
                                 #   memory_max_size, Bitwuzla memory-limit);
                                 #   either one gives result: unknown,
                                 #   status 3
                                 #   --timeout does not bound VC generation
                                 #   (lowering, encoding, the SeaM rewrite);
                                 #   a run whose VC generation may not
                                 #   terminate (e.g. a SeaM rewrite blowup)
                                 #   is bounded by --mem-limit (an
                                 #   allocation failure gives result:
                                 #   unknown, mem-limit: hit) or an external
                                 #   `timeout`; --progress shows the phase
                                 #   it is stuck in
                                 #   --mem-limit is RLIMIT_AS (address
                                 #   space, not resident memory): set it
                                 #   above the expected resident size, with
                                 #   headroom; macOS refuses RLIMIT_AS:
                                 #   only the solvers' limits apply there
                                 #   (--mem-limit warns
                                 #   vc.mem-limit-unenforced)
  sea-vc p.mlir --mem-trace --max-nodes=50000000  # a VC blowup: a
                                 #   heartbeat of what grows (vc.mem beats on
                                 #   stderr) and a diagnosed stop (budget:
                                 #   hit, the census, status 8) instead of
                                 #   an out-of-memory kill;
                                 #   docs/agents/blowups.md
  sea-vc p.mlir --lower --reach  # REACH: per check site (sea.assume,
                                 #   sea.assert, sea.unreachable = a folded
                                 #   assume of false) after the lowering, is
                                 #   its top reached by an execution on which
                                 #   every earlier assume holds? One query
                                 #   per target, each reachable one replayed
                                 #   (vacuity evidence; not the safety
                                 #   query: no result: line)
  sea-vc p.mlir --lower --reach=blocks  # the same per block
  sea-vc p.mlir --reach --reach-rlimit=300000000  # z3 resource limit per
                                 #   query (deterministic; over it: unknown
                                 #   reason=rlimit); --timeout bounds each
                                 #   query too
  sea-vc p.mlir --reach --reach-witness=<dir>  # each reachable target's
                                 #   inputs to <dir>/reach-<k>.txt (k = the
                                 #   target's position): sea-run <lowered
                                 #   program> --input-file=<file> reaches it
  sea-vc p.mlir --lower --reach --reach-corpus=<dir> --reach-fuzz=1000
                                 # CONCRETE FIRST: run the corpus files (e.g.
                                 #   an earlier --reach-witness dir) and 1000
                                 #   fuzz trials on the program the targets
                                 #   are on; targets a run reaches are
                                 #   reachable via=run, not queried; the
                                 #   solver answers the rest (--reach-seed:
                                 #   the trials' seed)
  sea-vc p.mlir --lower --reach --reach-programs=<dir>  # R_T per target T
                                 #   (every assert dropped, assert(false) at
                                 #   T) to <dir>/reach-<k>.mlir, then exit:
                                 #   sea-vc <dir>/reach-<k>.mlir is sat iff T
                                 #   is reachable (sea-opt
                                 #   --sea-reach-target="id=<id>": one R_T)
  sea-vc p.mlir --reach --reach-incremental=false  # a new solver per target
                                 #   with the guard asserted, a plain check
                                 #   (default: one solver, check-sat-assuming
                                 #   the guard; z3 answers that with its
                                 #   incremental core: cheaper sat answers,
                                 #   an unsat one can be much slower; with
                                 #   --reach-corpus / --reach-fuzz the
                                 #   default is =false, =true still applies)
  sea-vc p.mlir --reach --reach-model-runs=false  # every target queried
                                 #   (default: a model's replay decides the
                                 #   targets it reaches whose query is still
                                 #   to come, via=model-run)
  sea-vc p.mlir --lower --reach --reach-query=false --reach-corpus=<f>
                                 #   runs only: what the corpus reaches,
                                 #   every other target unknown
                                 #   reason=no-query (a witness of another
                                 #   lowering, utils/cover-diff.py)
  sea-vc p.mlir --reach --reach-order=program  # query in program order
                                 #   (default deepest: reverse program order,
                                 #   a deep target's model run passes the
                                 #   targets before it)
  sea-vc p.mlir --vcgen-only     # generate and check the VC, print its
                                 #   statistics and result: none; no solver
                                 #   of the query; --eq-audit runs (its own
                                 #   z3 checks); --vcgen-only skips
                                 #   --seam-check
                                 #   (warning vc.vcgen-only-check-skipped);
                                 #   not with
                                 #   --smt2
  sea-vc p.mlir --print-refs=strong  # keep every printed value alive
                                 #   through the lowering (PRINTS)
  sea-vc p.mlir --progress       # = --log=vc.phase: the start and end
                                 #   (time, memory, sizes) of each phase on
                                 #   stderr; progress inside encode
  sea-vc p.mlir '--log=*:1'      # the whole flow: phases, passes, solver
                                 #   calls (LOGS)
  sea-vc p.mlir --config=seam    # options from a profile (CONFIG below);
                                 #   the command line still overrides them
  sea-vc p.mlir --lower          # lower first (= sea-opt
                                 #   --sea-vc-lower): tracking markers,
                                 #   fold constants (sccp), scalarize
                                 #   structs; if abstract: tracking and
                                 #   fat-pointer metadata to memories, then
                                 #   place; widen (--widen-memory=k); expand
                                 #   fills into cell stores (with --seam:
                                 #   only those of word / keyed memories;
                                 #   without --lower and --seam a fill is
                                 #   refused: vc.mem-fill; an expansion
                                 #   of more than 2^16 cells is error
                                 #   vc.mem-fill-large, above 1024 a
                                 #   warning; prints
                                 #   vc.expand-mem-fill: expanded= cells=
                                 #   kept= expanded-word-layout=
                                 #   expanded-keyed= expanded-other=); expand
                                 #   symbolic memsets (not with --seam);
                                 #   merge asserts, split wide accesses
                                 #   (kept whole with --seam --seam-wide),
                                 #   expand intrinsics (z3 and bitwuzla
                                 #   keep umulo/smulo: native overflow
                                 #   predicates), split critical edges;
                                 #   cse after sccp, canonicalize + cse
                                 #   before splitting edges (--lower-opt;
                                 #   canonicalize also folds constant
                                 #   assumes / asserts, merges straight
                                 #   blocks, forwards a stored value to a
                                 #   load at the same address)
  sea-vc p.mlir --lower --lower-opt=false  # the lowering without cse /
                                 #   canonicalize: every op stays (A/B of
                                 #   the clean-up)
  sea-vc p.mlir --lower --lower-disable=canonicalize  # leave
                                 #   optimization passes out (sccp, cse,
                                 #   canonicalize, assume-fold,
                                 #   prune-edges;
                                 #   comma-separated): the A
                                 #   side of a pass validation
                                 #   (utils/cover-diff.py). Not
                                 #   sea-drop-fresh-memhavoc: it decides
                                 #   that a fresh memhavoc is no tracked
                                 #   write (a semantics decision)
  sea-vc p.mlir --lower --print-lowered=low.mlir --vcgen-only  # the program
                                 #   the VC encodes, with locations, named
                                 #   as the VC (split selectors, split.*
                                 #   lines) names it; input to sea-vc
                                 #   without --lower (same names)
  sea-vc p.mlir --lower --place-out=p.place  # write the placement (one
                                 #   object per line: name= kind= base=
                                 #   size= align=)
  sea-vc p.mlir --lower --place-in=p.place  # place the objects at the
                                 #   file's bases (another lowering's
                                 #   --place-out), checked as placement
                                 #   does (place.in-*); an object the
                                 #   file does not name is an error
                                 #   (place.in-unplaced), file objects
                                 #   the program lacks are holes. Two
                                 #   lowerings on one file: common objects
                                 #   at the same addresses (cover-diff)
  sea-vc p.mlir --lower --symbolic-size=assert  # assert, not assume,
                                 #   that each allocation of non-constant
                                 #   size fits its room: no
                                 #   assume.symbolic-size-bound; a run that
                                 #   exceeds it is premise.failed (exit 4):
                                 #   bound the size in the harness, or
                                 #   rerun with --max-symbolic-size=<n>
  sea-vc p.mlir --lower --place-slots=none  # the packed placement (each
                                 #   object at its own align, SeaHorn's);
                                 #   the default, aligned, gives each
                                 #   object a power-of-two slot (2^s >
                                 #   room, base a multiple of max(2^s,
                                 #   align)): the bits above s name the
                                 #   object. A verdict differs only if
                                 #   the result depends on address bits
                                 #   above the objects' alignment (one
                                 #   particular layout; so under either
                                 #   placement) or on an out-of-bounds
                                 #   access (packed: the next object;
                                 #   slots: padding; under --seam A-INB
                                 #   excludes it). Not with --place-in or
                                 #   a placed program
  sea-vc p.mlir --lower --place-redzone=<u>  # the free units after
                                 #   every object (default 1, at least 1):
                                 #   one past the end of an object is
                                 #   never in another (placement's
                                 #   postcondition; the slots always had
                                 #   it); more moves objects apart
  sea-vc p.mlir --lower --reach --reach-failures  # also each tagged
                                 #   assert's failure (reached with its
                                 #   condition false): op=sea.print
                                 #   of=sea.assert.fail id=<id>.fail
  sea-vc p.mlir --lower --reach --reach-keep-sites  # canonicalize keeps a
                                 #   tagged check of true as a reach-site
                                 #   marker (sea.print, op=sea.print
                                 #   of=<op>), a target, instead of
                                 #   erasing it
  sea-vc p.mlir --lower --reach --reach-fold-facts  # also run
                                 #   sea-assume-fold and sea-prune-edges
                                 #   (off under --reach: they erase the
                                 #   checks they make constant and the
                                 #   blocks they make dead, and remove
                                 #   prefixes that block later, so targets
                                 #   disappear and reach sites change;
                                 #   exact for the safety query only);
                                 #   sea-opt --sea-vc-lower='reach=true
                                 #   reach-fold-facts=true' is its lowering
  sea-vc p.mlir --lower --widen-memory=8 --widen-memory-report  # a remark
                                 #   per memory: widened (and, below k, why
                                 #   not k), or kept as bytes and the first
                                 #   reason (remark: <loc>:
                                 #   sea-widen-memory: ...)
  sea-vc p.mlir --lower --widen-memory=8  # each byte memory whose accesses
                                 #   are all aligned whole words gets the
                                 #   largest word size of 8, 4, 2 it
                                 #   qualifies for (fewer, wider array
                                 #   cells; exact). Prints vc.widen-memory:
                                 #   k= classes= widened-8= widened-4=
                                 #   widened-2= bytes= other=
  sea-vc p.mlir --lower --widen-memory=8 --widen-memory-per-class=false
                                 #   8-byte words only, one word size for
                                 #   the program (the rule before per-class
                                 #   sizes)
  sea-vc p.mlir --lower --seam   # SeaM: a placed object's base is the
                                 #   object segment(obj.<name>, <address>)
                                 #   (the query: the constant obj.<name> with
                                 #   obj.<name> = <address>), not the numeral,
                                 #   and every load / store is rewritten as it
                                 #   is encoded: select over store / ite
                                 #   (hit and skip decided by an object-aware
                                 #   compare), pointer normalization, ite and
                                 #   Boolean rules. Conditionally sound: it
                                 #   assumes three named premises about the
                                 #   program: A-SEP (no cell is accessed
                                 #   through two different objects in one
                                 #   execution: the store and read address
                                 #   of a ROW step in different objects
                                 #   differ; never a compare of the
                                 #   program), A-NULL (no access of positive
                                 #   width through an object of size 0:
                                 #   sea.ptr.null is the null object,
                                 #   obj.null, size 0; a ROW pair or an
                                 #   address alternative there is vacuous)
                                 #   and A-NOWRAP (an access address base +
                                 #   offset does not wrap: the stride
                                 #   rules). A-INB (every access stays in
                                 #   its object) implies all three;
                                 #   --seam-premises=0 uses none. An access
                                 #   none of whose alternatives can be in
                                 #   its object (a numeral offset outside
                                 #   it, an object of size 0) is reported,
                                 #   classified by where it lands (warning
                                 #   vc.seam-out-of-object,
                                 #   seam.out-of-object lines); the
                                 #   premises stay (they fail only if the
                                 #   access executes; the check is
                                 #   path-insensitive);
                                 #   --seam-out-of-object=fallback runs
                                 #   again without them. An impossible
                                 #   alternative of a mixed pointer is only
                                 #   false in its condition.
                                 #   Shadow memories (sea.mem.const ...
                                 #   shadow) are read by object identity,
                                 #   never by a premise: their accesses are
                                 #   not counted in seam.premises
                                 #   (seam.rule.shadow.access). Two
                                 #   different bases at offset 0 are
                                 #   different cells (shadow.distinct-base);
                                 #   a pointer-indexed one not of the
                                 #   per-object form has pair keys
                                 #   (sea-lower-shadow), two objects' keys
                                 #   never meet (shadow.key-apart), and a
                                 #   read skips the other objects' writes
                                 #   at once (shadow.key-index;
                                 #   --seam-shadow-index=0 off); a read at
                                 #   its own object's key compares
                                 #   offsets (shadow.key-in / key-eq;
                                 #   --seam-shadow-key-in=0 off), a read
                                 #   through a memmove its source object's
                                 #   key (shadow.key-copy;
                                 #   --seam-shadow-key-copy=0 off). All use
                                 #   LAYOUT (the obj.k = <address>
                                 #   equations; not an assumption)
                                 #   The premises are assumed and reported
                                 #   (`assume.a-sep: seam=<n>` ...: the
                                 #   rewrites that rest on each), never
                                 #   discharged by sea-vc: an unsat holds
                                 #   for programs whose accesses satisfy
                                 #   them. Discharging them is a separate
                                 #   memory-safety job (bounds checks before
                                 #   every access discharge A-INB)
                                 #   Needs --vc-join=ite. Segments must have
                                 #   distinct names and disjoint ranges
                                 #   (errors vc.seam-segment-duplicate /
                                 #   -overlap)
                                 #   memset / memmove / memhavoc of a byte
                                 #   memory are one term each (mset / mcopy /
                                 #   mhavoc, any length, symbolic too: no
                                 #   sea-expand-memset, no n <= K bound, so
                                 #   executions with a long n count: an old
                                 #   unsat may become sat). A read over a
                                 #   term is decided once (counters
                                 #   seam.rule.row.<op>-hit / -skip, or
                                 #   row.<op>: one ite with (j - d) <u n).
                                 #   No term reaches the solver: the boundary
                                 #   translates what is left by the read
                                 #   equations, no assumption
                                 #   (seam.rule.memop.translated)
                                 #   sea.mem.fill of a byte memory (a global
                                 #   initializer) is one term, mfill: a read
                                 #   at a numeral offset from its start is
                                 #   the data byte (row.mfill-hit) or below
                                 #   it (row.mfill-skip), a read decided
                                 #   outside it is below it (row.mfill-skip-
                                 #   disjoint), an ite address per leaf
                                 #   (row.mfill-split); any other read
                                 #   reads its store expansion
                                 #   (row.mfill-expand, one
                                 #   store per byte, as without --seam); a
                                 #   fill of one repeated byte is an mset
                                 #   (mem.fill-replicate)
                                 #   sea.box.set of a symbolic count (a
                                 #   data memory, exact, 64-bit index, or a
                                 #   shadow memory with an address index) is
                                 #   one term, mgen: a read in the run is
                                 #   the body at its cell number
                                 #   (row.mgen-hit), outside it, unaligned
                                 #   or in another object below it
                                 #   (row.mgen-skip / -skip-unaligned), an
                                 #   ite address per leaf (row.mgen-split),
                                 #   else one ite (row.mgen); a body without
                                 #   the index on byte cells is an mset
                                 #   (mem.gen-const). Constant counts too;
                                 #   --seam-box-set=symbolic expands
                                 #   those into stores
  sea-vc p.mlir --lower --seam --seam-prune-size0=0   # no addr.prune-size0
                                 #   (default on, uses A-NULL): an access
                                 #   address ite(c, null + o, B + x) is
                                 #   kept; with the rule a load / store uses
                                 #   B + x (seam.rule.addr.prune-size0), a
                                 #   range drops the null leaf
                                 #   (addr.prune-size0-range) or, all leaves
                                 #   size 0, is a no-op (A-NULL: n = 0;
                                 #   addr.prune-size0-noop). Only the access
                                 #   argument changes, never a compare or a
                                 #   stored pointer; shadow memories exempt
  sea-vc p.mlir --lower --seam --seam-premises=0 --seam-layout=0
                                 # without the premises, do not decide access
                                 #   compares / memop ranges of two placed
                                 #   objects by their placed numerals
                                 #   (cmp.layout, mem.in-layout; default on)
  sea-vc p.mlir --lower --seam --seam-row-expand=0   # keep a read over a
                                 #   store whose address compare is unknown
                                 #   for the solver, instead of expanding it
                                 #   into ite(i = j, v, select(a, j)): much
                                 #   smaller queries when most compares stay
                                 #   unknown (ARM decides some of them)
  sea-vc p.mlir --lower --seam --seam-resolve-ite-nodes=N  # resolve
                                 #   a loaded pointer through an ite of
                                 #   loaded values with <= N distinct ite
                                 #   nodes (default 0: <= 4 tree leaves;
                                 #   counter ptr.load-resolve-ite-dag)
  sea-vc p.mlir --lower --seam --seam-pull-concat=N  # resolve a split
                                 #   pointer load by pulling ite conditions
                                 #   out of the concat, shared by its bytes
                                 #   first (<= N pulls; counters
                                 #   ptr.load-resolve-concat[.unshared])
  sea-vc p.mlir --lower --seam --ptr-companion=exact  # split pointer
                                 #   loads read a companion memory of the
                                 #   stored pointers, guarded (opaque mode;
                                 #   counters vc.ptr-companion*); =assume:
                                 #   unguarded under A-PTRINT
                                 #   (seam.ptrint), a sat answer rerun exact
  sea-vc p.mlir --lower --seam --seam-wide --seam-wide-ite-open  # W-ITE
                                 #   with undecided leaf pairs too (each a
                                 #   read at its leaf address; default:
                                 #   only when every pair is decided)
  sea-vc p.mlir --lower --seam --seam-wide --seam-offset-leaves=0  # the boundary's
                                 #   byte k of a width term at an ite
                                 #   address as ite + k (default: k in the
                                 #   ite leaves, <= 8 leaves; counter
                                 #   wide.expanded-ite-offset; only with
                                 #   --seam-wide)
  sea-vc p.mlir --lower --seam --seam-leaf-split=0  # keep reads at ite
                                 #   addresses whole (default: split when
                                 #   a write gives every leaf read)
  sea-vc p.mlir --lower --seam --seam-leaf-split-partial  # R-LEAVES with
                                 #   undecided leaves too: they stay one
                                 #   read at the ite of them (untuned)
  sea-vc p.mlir --lower --seam --seam-congruence=false  # do not decide
                                 #   addresses apart by divisibility
                                 #   (8i+1 vs 8j; rule cmp.congruence,
                                 #   exact, default on)
  sea-vc p.mlir --lower --seam --seam-pull-index  # pull a pointer
                                 #   node through any ite in its base or
                                 #   indices (default off: the base ite and
                                 #   stride-1 index ites only; counter
                                 #   seam.rule.ptrindex.pull-ite-index)
  sea-vc p.mlir --lower --seam --seam-arm=0   # no ARM: only the syntactic
                                 #   compares (default: on; the compare of
                                 #   a read-over-write step falls back to
                                 #   disjoint address range maps, counter
                                 #   seam.rule.arm.skip; same-base intervals
                                 #   use no assumption, different bases use
                                 #   A-SEP; never a program compare)
  sea-vc p.mlir --lower --seam --seam-store-map=0   # no Store-Map (default
                                 #   on): writes stay a linear chain of
                                 #   stores. With it, writes to one object at
                                 #   numeral offsets are grouped into a
                                 #   store-map (an ordered map per object),
                                 #   writes to objects allocated earlier move
                                 #   below it (A-SEP), and a read is a map
                                 #   lookup: same query, much less rewriting
                                 #   time on long write sequences (thesis
                                 #   Table 8.4). Counters seam.rule.smap.* and
                                 #   seam.rule.row.smap-*
  sea-vc p.mlir --lower --seam --seam-simplify=0   # only the rules of the
                                 #   memory terms; default (--seam-simplify=1)
                                 #   also normalizes every term of the VC, the
                                 #   side conditions and the query: byte
                                 #   reassembly (concat / extract), linear
                                 #   equalities, the order of the arguments of
                                 #   bvadd / bvmul / bvand / bvor / bvxor / and /
                                 #   or, Boolean ite. Valid over plain
                                 #   bit-vectors (no assumption); counters
                                 #   seam.rule.bv.*, seam.rule.bool.*
  sea-vc p.mlir --lower --simplify   # the same normalization without SeaM
                                 #   (an error together with --seam, which has it on)
                                 #   (the plain VC); with --seam-stats too
  sea-vc p.mlir --lower --seam --seam-stats   # also print what fired
  sea-vc p.mlir --lower --seam --seam-trail=t.jsonl   # the rule trail:
                                 #   one JSON line per rule firing (rules,
                                 #   premises, op / loc, lhs / rhs node ids)
                                 #   in t.jsonl, the term DAG in
                                 #   t.jsonl.terms; --seam-trail-text adds
                                 #   the printed terms. Query it with
                                 #   utils/seam-trail.py (--agent)
  sea-vc p.mlir --lower --seam --seam-trace=row.store-skip,cmp.*   # print
                                 #   the firings of those rules to stderr
                                 #   (`seam-trace:` lines; `all` = every one)
  sea-vc p.mlir --z3-tactic=smtfd     # z3's default tactic for the solver
                                 #   of the verdict (not for the auxiliary
                                 #   checks; tactic.default_tactic, as
                                 #   SeaHorn's --horn-bmc-tactic; `sat` /
                                 #   `...sat)` also set sat.euf);
                                 #   --z3-param=key=value sets any global
                                 #   z3 parameter, for every solver. Prints
                                 #   solver.z3-tactic: <t>. A sat is still
                                 #   replayed through the interpreter
  sea-vc p.mlir --lower --widen-memory=8 --seam --z3-tactic=sls-smt --timeout=60
                                 #   z3's stochastic local search (sat or
                                 #   unknown, never unsat: an unknown ends at
                                 #   the timeout, exit 3; always give
                                 #   --timeout). Try it when the default
                                 #   solve times out on a query that looks
                                 #   sat, or as a cross-check; on small bugs
                                 #   that CDCL finds in seconds it found
                                 #   none. A seed:
                                 #   --z3-tactic='(using-params sls-smt
                                 #   :random_seed 3)'
  sea-vc p.mlir --lower --mem=lambda   # SeaHorn's lambda memory encoding
                                 #   (docs/design/Lambda.md): memories are
                                 #   unary functions, loads fapp, stores /
                                 #   memset / memmove / memhavoc lambdas
                                 #   with (i - d) <u n (exact symbolic
                                 #   lengths, no sea-expand-memset); z3's
                                 #   simplifier on every value written to a
                                 #   register (--lambda-simplify=z3|none,
                                 #   --lambda-simplify-every=k,
                                 #   --lambda-final-simplify: also the whole
                                 #   query). z3 only (byte and widened memories), ite
                                 #   joins; no assumption. Lines:
                                 #   lambda.writes / lambda.simplify.memory /
                                 #   .scalar / .skipped: <n>,
                                 #   lambda.simplify-time,
                                 #   lambda.final-simplify-time: <s>
  sea-vc p.mlir --lower --seam --eq-audit[=N]   # which undecided
                                 #   equalities were decidable: N (200) of
                                 #   each source (ack: Ackermann constraint
                                 #   pairs; row-store: reads over a store
                                 #   whose compare stayed unknown; row-memop:
                                 #   reads over mset / mcopy / mhavoc left
                                 #   as one ite, the membership (j-d) <u n),
                                 #   each by the lowest level that decides
                                 #   it with z3: L0 nothing (a missing exact
                                 #   rewrite), L1 + layout, L2 + A-INB of the
                                 #   accesses (a missing premise rule), else
                                 #   undecided (the solver's search, or a
                                 #   path fact); unknown = timeout
                                 #   (--eq-audit-timeout=<s>, 5) or rlimit
                                 #   (--eq-audit-rlimit=<n>: z3 resource
                                 #   limit, deterministic; unset by
                                 #   default, untuned until a corpus sweep
                                 #   sets one; the line then has
                                 #   unknown-rlimit=<items>), vacuous =
                                 #   the L2 premise is unsat, unstated = no
                                 #   A-INB premise. Lines (after the run):
                                 #   eq-audit: source=<s> items=<n>
                                 #     sampled=<n> L0=.. L1=.. L2=..
                                 #     undecided=.. unknown=.. vacuous=..
                                 #     unstated=..
                                 #   eq-audit-shape: source= level= count=
                                 #     example=<firing id | pair number>
                                 #     shape=<a | b>  (O object, N size-0
                                 #     object, K numeral, R Ackermann read,
                                 #     X other constant, _ cut at depth 3;
                                 #     top --eq-audit-shapes=<k> (8) per
                                 #     level), then eq-audit-example: <the
                                 #     first example's terms>
                                 #   eq-audit-time: <s>; with --brunch-stats
                                 #     BRUNCH_STAT eq-audit.<source>.<level>
  sea-vc p.mlir --lower --seam --seam-check   # check every firing with the
                                 #   solver (--solver): premises => lhs = rhs
                                 #   on its actual terms (store-maps
                                 #   expanded); a firing that uses A-SEP,
                                 #   A-NULL or A-NOWRAP gets the layout and
                                 #   the in-bounds conditions (A-INB, which
                                 #   implies the three) of the accesses the
                                 #   rule compares (this checks the rule
                                 #   against a sufficient premise; it does
                                 #   not discharge one). A premise no
                                 #   assignment satisfies: premise-false
                                 #   (exit 5), also for a firing on a dead
                                 #   path (not told apart).
                                 #   --seam-check=N: N firings, evenly
                                 #   spaced; --seam-check-timeout=<s> (10);
                                 #   --seam-check-rlimit=<n>: z3 resource
                                 #   limit per query, deterministic (unset
                                 #   by default: untuned until a corpus
                                 #   sweep sets one; a non-z3 backend warns);
                                 #   --seam-check-cost: each query's rlimit
                                 #   count and seconds (to choose one)
  sea-vc p.mlir --ackermannize=on  # reads of read-only array constants
                                 #   (nd.<site> memories, memhavoc arrays:
                                 #   used only under select) become fresh
                                 #   constants ack.<array>.<k> with
                                 #   constraints i_k = i_l -> r_k = r_l
                                 #   (index = S + c, S the non-numeral
                                 #   summands: same S and c: one constant;
                                 #   same S, different c: no constraint).
                                 #   auto (default): on when the query (after
                                 #   the boundary) has no store, not with
                                 #   --solver=bitwuzla (slower measured);
                                 #   off: never.
                                 #   The model's arrays are rebuilt from the
                                 #   reads (0 at unread cells) for replay.
                                 #   docs/design/Ackermann.md
  sea-vc p.mlir --ackermannize=off --ro-arrays=uf  # the same arrays as
                                 #   uninterpreted functions uf.<array> of
                                 #   the array's own index and cell sorts,
                                 #   select(A, i) -> uf.<A>(i), no
                                 #   constraint (the solver's own handling
                                 #   of UF); arrays used otherwise stay
                                 #   arrays. Every backend, --smt2, --vc-defs;
                                 #   the model's arrays are rebuilt as for
                                 #   the lowering. A no-op when the lowering
                                 #   runs. Default array.
  sea-vc p.mlir --seam --vc-fold-top-eqs=false  # the A/B baseline: by
                                 #   default (on where it applies: simplify
                                 #   on, no --reach, no --ack-relax; also
                                 #   under --smt2 / --split-smt2, where the
                                 #   query is equisatisfiable with the VC;
                                 #   vc.fold-top-eqs-status) the query's
                                 #   top-level facts T = c are substituted
                                 #   (concat facts by part, Boolean
                                 #   constants), simplified again to a
                                 #   fixpoint; after Ackermann the
                                 #   definitions x = c of constants leave
                                 #   the query for a model trail that
                                 #   extends the model (exact; an explicit
                                 #   --vc-fold-top-eqs with --reach,
                                 #   --ack-relax or no simplify is an error;
                                 #   --model-trail-out=<file>: the trail as
                                 #   JSON lines; --vc-fold-concat-ite=
                                 #   numeral|all|off: where the concat-ite
                                 #   hoist fires, default numeral,
                                 #   docs/design/FoldTopEqs.md)
  sea-vc p.mlir --seam --vc-defs=hidden  # named address sums, after
                                 #   Ackermann: index sums that share a
                                 #   prefix (a parser cursor) become fresh
                                 #   constants def.<k>, each defined from its
                                 #   parent's name (exact, no assumption).
                                 #   hidden: two bvule atoms per name (no
                                 #   equation: survives z3's solve-eqs);
                                 #   eq: an equation (solvers substitute it
                                 #   back); nest: no names, each shared sum
                                 #   one node (solver-neutral; z3 flattens
                                 #   it again); inline (default, not tuned):
                                 #   flat sums. docs/design/SumNames.md
  sea-vc p.mlir --vc-canonical-sums  # (off by default, not tuned) the
                                 #   last encoding step: every maximal
                                 #   bit-vector sum as P, P + c or
                                 #   (P + ~N) + c+1 over one leaf order (by
                                 #   base: x, zext x, low extract x),
                                 #   equalities with a sum side balanced
                                 #   (P + c = N), extracts kept on top of
                                 #   full-width sums, bitwise terms left
                                 #   alone. Exact; the in-process query and
                                 #   --smt2 alike. Not with --vc-defs.
                                 #   docs/design/CanonicalSums.md
  sea-vc p.mlir --solver-nary-sums  # (off by default, not tuned) an
                                 #   n-ary bvadd / bvmul / bvand / bvor /
                                 #   bvxor of the query reaches z3 as one
                                 #   n-ary app (the term z3 parses from the
                                 #   flat (bvadd a b c) of --smt2), not a
                                 #   right-nested chain of binary apps;
                                 #   Yices: one yices_bvsum (the same term);
                                 #   Bitwuzla: the left-associated chain
                                 #   either way. Every solver made with the
                                 #   run's configuration (verdict, --smt2,
                                 #   --split-smt2, --seam-check,
                                 #   --narrow-check, --reach)
  sea-vc p.mlir --vc-canonical-sums --vc-canonical-sums-neg=sub
                                 #   the negative leaves as (P + c) - N
                                 #   instead of (P + ~N) + c+1 (bvnot, the
                                 #   default, not tuned); auto: sub for
                                 #   --solver=yices, bvnot for z3 and
                                 #   Bitwuzla (also for --smt2)
  sea-vc p.mlir --vc-canonical-sums --vc-canonical-sums-inner=shared-leaf
                                 #   a sum used more than once stays one
                                 #   canonical node, a leaf of its parents
                                 #   (flatten: merged, the default, not
                                 #   tuned)
  sea-vc p.mlir --vc-canonical-sums --vc-canonical-sums-eq=unshared
                                 #   balance an equality only when a side
                                 #   is a sum with no other use (keep: none;
                                 #   balance: all, the default, not tuned)
  sea-vc p.mlir --seam --narrow-offsets  # (off by default; rests on
                                 #   A-INB) a program load's read at its own
                                 #   address in an object of size N (also an
                                 #   ite of such addresses) reads at
                                 #   base + zext(low k bits of its offset),
                                 #   2^k >= N: two reads of one object are
                                 #   compared at k bits, the offset sums
                                 #   computed at k bits (with --vc-defs: k-bit
                                 #   names). Exact for an access that stays
                                 #   in its object: assume.a-inb counts the
                                 #   reads. --narrow-check (alone, also with
                                 #   --vcgen-only; also under --seam-check)
                                 #   checks per run, for each narrowed index
                                 #   base + S, that the A-INB of its read
                                 #   addresses gives S < 2^k (z3, rlimit
                                 #   --narrow-check-rlimit); that i' = i then
                                 #   rests on the LowBits lemma (unit test,
                                 #   not per run). Exit 7 if one is not
                                 #   proven. A pointer compare of the
                                 #   program is not narrowed.
                                 #   Needs the premises and the Ackermann
                                 #   lowering (else vc.narrow: off-...).
                                 #   docs/design/Ackermann.md
  sea-vc p.mlir --seam --seam-wide --seam-words=all|auto [--words-check]
                                 # initial byte memories (nd.<site>,
                                 #   memhavoc arrays) only read in the query
                                 #   become 8-byte word arrays <A>.w8 at the
                                 #   boundary, exactly (aligned word reads:
                                 #   one read; others: pieces of the words
                                 #   touched, a canonical masked base per
                                 #   symbolic part). A load's `align` >= 8 is
                                 #   trusted for the one-read form (counted;
                                 #   wrong annotations give a sat that replay
                                 #   rejects: warning vc.words-align-trusted).
                                 #   auto: arrays whose aligned word reads
                                 #   cover the other bytes read. --words-check:
                                 #   z3 check of the word query against the
                                 #   byte query (exit 2 if they differ);
                                 #   --words-check-timeout=<s> (60),
                                 #   --words-check-rlimit=<n> (z3 resource
                                 #   limit, deterministic; unset by default:
                                 #   untuned until a corpus sweep sets one;
                                 #   `words.check: unknown ... reason=rlimit`).
                                 #   docs/design/SeaM-initial-words.md
  sea-vc p.mlir --seam --ack-relax=all [--ack-relax-rounds=<n>]
      [--ack-relax-smt2=<f>]     # (off; a diagnosis mode, the eager
                                 #   lowering stays the default) lazy
                                 #   Ackermann constraints: the constraints
                                 #   left after every drop are candidates;
                                 #   the first round omits them; a sat
                                 #   model that breaks some adds them all
                                 #   and solves again on a fresh solver.
                                 #   Unsat, unknown, or a model that breaks
                                 #   none (a model of the whole query: the
                                 #   usual replay) is the answer; after
                                 #   <n> rounds (50, untuned) the whole
                                 #   query (warning vc.ack-relax-fallback).
                                 #   --timeout bounds the whole loop (each
                                 #   solve gets what is left; stop: timeout,
                                 #   result unknown, the stats still print).
                                 #   vc.ack-relax-stop / -rounds / -kept /
                                 #   -round; <f>: the last solve's query.
                                 #   Not with --smt2, --vcgen-only, --reach,
                                 #   splits. docs/design/Ackermann.md
      [--ack-relax-mode=incremental]  # one solver for every round: the
                                 #   broken candidates are asserted into
                                 #   it (default fresh: a new solver per
                                 #   round). z3: rounds 2+ run on z3's
                                 #   incremental solver, the SMT core, or
                                 #   with --z3-logic=QF_BV its incremental
                                 #   SAT solver (engine= per round)
                                 #   --timeout: checked between rounds;
                                 #   the solver's per-check limit is set
                                 #   when it is made (first round), so one
                                 #   check may run the whole timeout
  sea-vc p.mlir --z3-logic=QF_BV  # z3's solver for that logic (ALL, or
                                 #   [QF_][A|AX][UF][BV][LIA|..|NIRA]: QF_BV,
                                 #   QF_ABV, QF_UFBV, QF_AUFBV, ...), the
                                 #   solver of the verdict, the reach,
                                 #   --ack-relax and --split part solvers
                                 #   and the --check-inb parts (not the
                                 #   auxiliary checks); default: z3's
                                 #   default solver (logic probed). Prints
                                 #   solver.z3-logic: <logic>. A term of the
                                 #   query outside the logic (an array
                                 #   under QF_BV, a function symbol without
                                 #   UF, ...) is an error
                                 #   vc.z3-logic-mismatch (z3 would drop it:
                                 #   a wrong sat)
  sea-vc p.mlir --z3-aig-max-memory=16000   # z3's QF_BV tactic runs
                                 #   simplify, solve-eqs and aig after
                                 #   bit-blasting only while the process
                                 #   has allocated less than this many MB
                                 #   (tactic.qfbv.aig.max_memory; z3's
                                 #   default 300; earlier queries of the
                                 #   process count). The low default is
                                 #   deliberate: crossing it (warning
                                 #   smt.aig-limit-exceeded) is a signal
                                 #   to look at the encoding; raise it per
                                 #   job. Not with --z3-param=
                                 #   tactic.qfbv.aig.max_memory=
  sea-vc p.mlir --seam --ack-decider=false  # (default on) the difference decider in
                                 #   the Ackermann lowering: a pair whose
                                 #   indices are never equal by ranges of
                                 #   their cancelled difference (intervals,
                                 #   congruences, signed sext readings, the
                                 #   layout values; ite / bvadd / bvsub
                                 #   leaves) gets no constraint. Exact; on the
                                 #   index compared, at its width (k bits
                                 #   under --narrow-offsets). Budgets:
                                 #   --ack-decider-leaves=<n> (256),
                                 #   --ack-decider-leaf-pairs=<n> (16384),
                                 #   untuned. vc.ackermann-decider-*;
                                 #   docs/design/Ackermann.md
  sea-vc p.mlir --seam --ack-own  # (off by default; rests on A-INB and
                                 #   A-OWN) the ownership drop in the
                                 #   Ackermann lowering: two reads of
                                 #   different objects (every address of the
                                 #   index in its object: loads' reads and
                                 #   the selects the boundary made for
                                 #   memmoves, store maps, wide loads; not
                                 #   shadow reads or loaded pointers) get no
                                 #   constraint. vc.ack-own-indices / -boundary-
                                 #   indices: the read indices in one object,
                                 #   of them those of boundary selects. Unsat needs no premise (a
                                 #   drop weakens the query); a sat model
                                 #   that puts two such reads at one index
                                 #   is vc.ackermann-inconsistent (status
                                 #   2), unless the replayed run fails the
                                 #   assertion and validates (sat on that
                                 #   run, warning vc.ack-own-collision-
                                 #   excused). No premise line: an
                                 #   unsat needs none; vc.ackermann-own-*;
                                 #   needs the premises
                                 #   (else vc.ack-own: off-...).
                                 #   docs/design/Ackermann.md
  sea-vc p.mlir --seam --ack-arm  # (off by default) ARM separation in
                                 #   the Ackermann lowering: two reads whose
                                 #   ARM maps (over the addresses of their
                                 #   selects) share no value get no
                                 #   constraint. One base, disjoint
                                 #   intervals: exact, after the decider.
                                 #   Different bases or a size-0 provenance
                                 #   (with the premises; else vc.ack-arm:
                                 #   exact-only): A-INB / A-OWN, handled as
                                 #   --ack-own's pairs (own-broken, the
                                 #   excused run); after --ack-own when both
                                 #   are on. vc.ackermann-arm-*;
                                 #   docs/design/Ackermann.md
  sea-vc p.mlir --seam --ack-cells-plan  # (off by default) the cells
                                 #   plan, counts only: per group of objects
                                 #   (ARM over the reads' access addresses),
                                 #   the constraints a cell mode would remove
                                 #   against what it would add, by count and
                                 #   by bits, from a second lowering,
                                 #   discarded; the query is unchanged.
                                 #   vc.cells-plan-*; per group
                                 #   --log=vc.cells-plan:2.
                                 #   docs/design/Ackermann.md
  sea-vc p.mlir --seam --ack-stride=false   # (default on) the stride rule in the Ackermann
                                 #   lowering: reads at sea.ptr.index nodes
                                 #   with a promise (inbounds / nusw / nuw:
                                 #   trusted front-end facts) over one base
                                 #   whose offsets never meet (gcd of the
                                 #   strides does not divide the constant
                                 #   difference) get no constraint; a read
                                 #   also reached through a plain address is
                                 #   not eligible. A dropped constraint only
                                 #   weakens the query: unsat is sound with
                                 #   no premise; a sat model that breaks a
                                 #   promise is an answer: its run breaks
                                 #   the promise instead of failing an
                                 #   assertion (status 4,
                                 #   vc.ack-stride-promise-broken). Also
                                 #   turns on the K writers in SeaM: a byte
                                 #   of a wide access at a promised node is
                                 #   that node with K = k (needs A-NOWRAP).
                                 #   docs/design/PtrIndex.md sections 0b, 5
  sea-vc p.mlir --ptr-mode=opaque     # the pointer model (default auto:
                                 #   address mode iff the program has an
                                 #   int-to-ptr; opaque refuses one,
                                 #   vc.int-to-ptr). Reported as
                                 #   vc.ptr-mode / vc.int-to-ptr (program
                                 #   ops) / vc.ptr-from-int-opaque (with
                                 #   --seam: addr.from_int encoded as a
                                 #   pointer with no provenance, address
                                 #   mode only) (docs/design/PtrSort.md)
  sea-vc p.mlir --lower --ptr-int-idiom  # (off by default) first, a
                                 #   pointer-or-null select written through
                                 #   integers, from_int(select(c, 0,
                                 #   to_int(p))) or from_int(sext(b:i1) &
                                 #   to_int(p)), becomes a pointer select
                                 #   with p's object (sea-ptr-int-idiom);
                                 #   other from_int ops stay. Rests on
                                 #   ptrint-provenance, reported as
                                 #   assume.ptrint-provenance; the pointer
                                 #   mode is classified after it
  sea-vc p.mlir --vc-typecheck=false  # (default on) type-check the whole
                                 #   query before the solver: an
                                 #   ill-typed term is vc.ill-typed (a VC
                                 #   bug); prints vc.typecheck-time
  sea-vc p.mlir --lower --check-align      # discharge jobs of trusted
  sea-vc p.mlir --lower --check-ptr-index  #   front-end facts: assert every
                                 #   `align` / every used GEP no-wrap
                                 #   promise, drop the program's asserts;
                                 #   unsat = they hold (one job at a time)
  sea-vc p.mlir --check-inb --lower --seam --ackermannize=off
                                 # the A-INB discharge job (abstract
                                 #   program): a bounds check before
                                 #   every access, the program's asserts
                                 #   dropped, checks proved with
                                 #   constants removed, one part per
                                 #   check left (earlier checks assumed),
                                 #   each part a sea-vc run of its own;
                                 #   check-inb.part: per part,
                                 #   check-inb.parts: summary,
                                 #   check-inb.discharges: the premises
                                 #   an unsat discharges; unsat iff every
                                 #   part is unsat (docs/design/CheckInb.md)
                                 #   the parts' solver: Yices if built in
                                 #   (else z3), --solver= wins; z3 gets
                                 #   --ro-arrays=uf (check-inb.solver:)
  sea-vc p.mlir --check-inb ... --ptr-meta-addr=check
                                 # the fat-pointer metadata also records
                                 #   its address; a bounds check through a
                                 #   pointer loaded from memory requires
                                 #   it (an integer store over a pointer
                                 #   leaves stale metadata: the check
                                 #   fails; it rests on ptr-int-copy-inb
                                 #   when integer loads copy pointer
                                 #   memory or a pointer write may cover
                                 #   part of another). Default off: the
                                 #   discharge rests on ptr-meta-intact
                                 #   (under=)
  sea-vc p.mlir --check-inb ... --vcgen-only --check-inb-dir=d
                                 # write d/part-<i>.mlir, d/parts.cfg
                                 #   (the expanded part options) and
                                 #   d/manifest.json (each part's argv,
                                 #   run in d), run none: result: none
  sea-vc p.mlir --lower --range-fold=on  # fold a sea.icmp / i1 op /
                                 #   select condition the integer ranges
                                 #   settle (InferIntRangeInterface walk,
                                 #   intersected with the simple bounds
                                 #   `icmp x, C` of dominating assumes;
                                 #   no memory reasoning: a load is a
                                 #   leaf). Off by default (untuned).
                                 #   Prints vc.range-fold: mode= bool=
                                 #   checks= depth-cap= empty= facts=
                                 #   facts-skipped= facts-used= icmp=
                                 #   no-facts= queries= select=
                                 #   wrap-flags= (folds whose walk met an
                                 #   op with nsw / nuw: they use the flag
                                 #   semantics, which the VC encoding
                                 #   over-approximates)
  sea-vc p.mlir --lower --range-fold=check  # its paranoid job: assert
                                 #   every fold instead, drop the
                                 #   program's asserts; unsat = every
                                 #   fold valid (docs/design/RangeFold.md)
  sea-vc p.mlir --lower --seam --expand-memmove=K  # a memmove of a
                                 #   constant length <= K bytes as copies:
                                 #   loads of every source byte, then
                                 #   stores in address order (exact). For
                                 #   mcopy reads SeaM cannot decide (symbolic
                                 #   destination): Ackermann residue.
                                 #   Pays for short copies (up to ~16
                                 #   bytes measured), loses for long ones
                                 #   (one load + store per byte).
                                 #   Untuned default: 0 (off). Prints
                                 #   vc.expand-memmove: k= expanded= bytes=
                                 #   kept-symbolic= kept-over-k=
                                 #   kept-word-layout= kept-abstract=
                                 #   kept-tracked= kept-companion-mirror=
                                 #   kept-ptr-companion= (K in index
                                 #   units: bytes in byte memories; every
                                 #   memmove kept with --ptr-companion)
  sea-vc p.mlir --seam --seam-stride  # R-STRIDE: store-map entries
                                 #   skipped for reads at promised GEP
                                 #   nodes whose offsets never reach them
                                 #   (premise.ptr-index; --seam-check proves
                                 #   each firing under P1-P3). Off: known
                                 #   wrong unsat answers (see --help and
                                 #   docs/reference/limitations.md), and on
                                 #   vcc it slows the solver
  sea-vc p.mlir --ack-dump-pairs=<f>  # with the lowering on: every lowered
                                 #   read (`read <a> <k> <index> loc=<l>`)
                                 #   and every constrained pair (`pair <a>
                                 #   <k> <l>`) to <f>, for a census of
                                 #   undecided pairs; loc= (last field) the
                                 #   loads the read came from, `;`-separated
                                 #   (- for none: a select a later stage
                                 #   made); split the line at its last
                                 #   ` loc=`
  sea-vc p.mlir --lower --seam --vcgen-only --arith-stats  # the products,
                                 #   divisions and remainders of the query
                                 #   the solver gets, by operand kind
                                 #   (numeral: linear; ite-num / ite-sym: an
                                 #   operand is path-merged, ite / concat of
                                 #   ites, leaves numerals or not; nonconst:
                                 #   two non-constant terms) and per source
                                 #   location: a
                                 #   product by a path-merged value (ite-*)
                                 #   is cheap per path and can be a solver
                                 #   cliff as one term (try --split on its
                                 #   condition); see OUTPUT
  sea-vc p.mlir --vc-join=eq     # joins as fresh constants with guarded
                                 #   equalities (default ite: a block
                                 #   argument is ite over the incoming edges,
                                 #   as SeaHorn's --horn-vcgen-use-ite)
  sea-vc p.mlir --vc-join-cases  # experimental: each ite join built as a
                                 #   cases term and expanded at once (same
                                 #   query); prints the cases.* counters
  sea-vc p.mlir --vc-join-cases --vc-cases-reorder [--vc-cases-drop-default]
                                 # experimental, changes the query: merge
                                 #   pairs of a join with equal values (the
                                 #   moved pair's condition conjoins the
                                 #   negations of the conditions it skips);
                                 #   drop pairs equal to the default (their
                                 #   negation conjoined into later pairs)

OUTPUT (stdout, `key: value` lines):
  tool.version: sea-mlir <x.y.z> (<git describe>)
                                  (first line, always; with --smt2 on
                                  stderr; --version: also LLVM and solvers)
  vc.config: <path>               (--config: each config loaded, in order,
                                  first; with --smt2 on stderr)
  program: @<name>
  vc.assume-fold: uses=<n> by-assume=<n> by-assert=<n> by-edge=<n>
      values=<n> branches=<n> selects=<n> asserts-held=<n>
      asserts-failed=<n> blocks=<n> int-uses=<n> int-values=<n>
      rounds=<n>
                                  (--lower, when it folded a use:
                                  sea-assume-fold, on by default, exact;
                                  uses of an i1 a dominating assume or
                                  assert fixes (its condition, conjuncts,
                                  negations), or every edge into a
                                  dominating block fixes (cond_br %c: 1 on
                                  the true edge, 0 on the false one),
                                  became constants, by-*: by which kind of
                                  fact; branches / selects:
                                  ops whose condition did; asserts-held /
                                  -failed: asserts made 1 (dropped) / 0
                                  (a direct failure); blocks: no
                                  longer reachable, erased by canonicalize;
                                  int-uses / int-values: uses of an
                                  integer x replaced by K under a fact
                                  x == K (icmp eq x, K true or icmp ne
                                  false, same sources and regions; not
                                  pointers or addresses), and distinct x;
                                  rounds: rounds that replaced a use (a
                                  substitution can make a new fact);
                                  off: --lower-disable=assume-fold;
                                  docs/design/AssumeFold.md)
  vc.prune-edges: edges=<n> by-args=<n> dead-target=<n> falsified=<n>
      cond-br=<n> unreachable=<n> blocks=<n> rounds=<n> fold-uses=<n>
                                  (--lower, when it pruned an edge:
                                  sea-prune-edges, on by default, exact for
                                  the safety query, not under --reach
                                  unless --reach-fold-facts;
                                  edges on which no run reaches an assert
                                  or a halt removed: by-args: constant
                                  block arguments make the target's leading
                                  assume 0; dead-target: every path from
                                  the target blocks; falsified: such
                                  argument edges where they are; cond-br:
                                  branches made assume + br; unreachable:
                                  branches made sea.unreachable; blocks: cut
                                  off; rounds: with assume-fold /
                                  canonicalize / cse between them;
                                  fold-uses: folded in those rounds; off:
                                  --lower-disable=prune-edges;
                                  docs/design/PruneEdges.md)
  vc.assumed-branches: branches=<n> selects=<n> values=<n>
                                  (cond_br / select ops left whose condition
                                  an assume fixes: not under the assume, or
                                  the fold is off; only when there is one;
                                  each value is a split.assumed-candidate
                                  of --split-candidates)
  vc.expand-mem-fill: expanded=<n> cells=<n> kept=<n>
      expanded-word-layout=<n> expanded-keyed=<n> expanded-other=<n>
                                  (--lower of a program with sea.mem.fill:
                                  fills expanded into cell stores, the
                                  stores, fills kept as SeaM mfill terms
                                  (--seam: byte memories), and under --seam
                                  the fills expanded by kind of memory)
  vc.widen-memory: bytes=<n> classes=<n> k=<K> other=<n> widened-2=<n>
      widened-4=<n> widened-8=<n>  (--widen-memory=K: memory classes,
                                  widened to each word size, byte memories
                                  kept as bytes, classes that are not byte
                                  memories; widened-<k> per size from max(K, 8) down to 2)
  place.slots: none|aligned|fallback|file   (--lower of an abstract
                                  program: the placement's rule; fallback:
                                  --place-slots=aligned did not fit,
                                  warning place.slots-fallback; file:
                                  --place-in)
  place.objects: <n>  place.slot-bits-max: <s>  place.span-up: <bytes>
  place.span-stack: <bytes>  place.over-aligned: <n>   (the objects placed
                                  but null; the largest slot exponent s =
                                  bitwidth(max(room, 1)); lowest base to
                                  highest end of the non-stack objects and
                                  of the stack objects; objects whose base
                                  is a multiple of a power of two above
                                  their align, from the numerals, not 0
                                  under none either: compare two runs, when
                                  a verdict differs between placements;
                                  these numeric lines are BRUNCH_STAT
                                  place.<key>, place.slots is not)
  vc.box-all: dead=<n> empty=<n> expand-max=<K> expanded=<n> guarded=<n>
      lowered=<n> nondets=<n>     (--lower, a program with sea.box.all:
                                  ops erased unused, constant empty boxes
                                  (true), --box-all-expand, boxes expanded
                                  at every index, boxes entered behind a
                                  non-empty test, ops lowered to one index,
                                  index nondets made;
                                  docs/design/BoxAll.md)
  vc.ptr-load-unwritten: <n>      (--lower, --ptr-meta-root=zero, the
                                  default: n pointer loads from a memory
                                  no pointer store, memset or fill
                                  reaches (roots and memhavoc do not
                                  count); each such
                                  pointer has no object (size 0), so an
                                  assume that it is dereferenceable is
                                  false: warning fat.ptr-load-unwritten,
                                  likely a vacuous harness)
  vc.fold: assume-false=<n> assert-false=<n>   (the lowering folded an
                                  assume / assert of constant false:
                                  warnings fold.assume-false (a proved
                                  check or vacuity, not told apart) and
                                  fold.assert-false, also from
                                  sea-merge-asserts for an assert of
                                  constant 0 that is not the only assert
                                  right before the halt, or has a source
                                  location (SeaHorn's unlocated error
                                  marker `assert false; halt` is not
                                  reported), and from canonicalize for a
                                  merged assert's branch that a later
                                  lowering made constant 0; only if one
                                  fired. Not reported: an assert that
                                  becomes constant only in canonicalize's
                                  own folders (icmp ne x, x); the
                                  verdict still shows it. Counts
                                  of the whole file: every program the
                                  lowering ran on, not only --program's
  vc.statically-safe: no reachable sea.halt ...   (no path reaches the
                                  assertion: it cannot fail; the solver
                                  still answers, unsat)
  vc.goal-constant: true cause=folded|no-assert
                                  (the safety goal was decided before the
                                  solver (folds or no reachable assertion),
                                  not by it: folded = every assertion true
                                  as encoded (the lowering's folds, which
                                  may use the program's facts, or x = x);
                                  no-assert = none in a block a path
                                  reaches (vacuity, vc.statically-safe);
                                  no claim either way that the
                                  answer is the intended one; status
                                  unchanged; not under --reach; match the
                                  key at line start (the cut query's is
                                  unroll-cuts.vc.goal-constant);
                                  BRUNCH_STAT vc.goal-constant true,
                                  vc.goal-constant-cause <c>)
  vc.ptr-companion: loads=<n> stores=<n> copies=<n> fresh=<n>
                                  (--ptr-companion: split pointer loads read
                                  through the companion, pointer stores /
                                  memmoves it records, fresh companion
                                  arrays)
  vc.ptr-companion-arrays: <n>    (companion arrays the query still reads)
  cases.<counter>: <total> scalar=<n> memory=<n> companion=<n>
                                  (--vc-join-cases, experimental; stderr
                                  with --smt2: joins, arity.<n>, values,
                                  distinct-values, with-dup,
                                  redundant-values, all-equal,
                                  adjacent-equal-pairs, ite-folded-pairs,
                                  last-equal-default, nonadjacent-redundant,
                                  with-nonadjacent, default-not-most-frequent;
                                  with --vc-cases-reorder or
                                  --vc-cases-drop-default also reorder-joins
                                  (joins changed), reorder-merged-pairs,
                                  reorder-merged-adjacent,
                                  reorder-merge-negations,
                                  reorder-dropped-default,
                                  reorder-drop-negations, reorder-pairs
                                  (pairs left); include/sea/VC/JoinCases.h)
  seam.ptrint: assumed loads=<n>  (--ptr-companion=assume: loads resting on
                                  A-PTRINT; checked loads=<n> with =check,
                                  then `seam.ptrint: holds` (unsat) or
                                  `not discharged` (sat: some split load may
                                  read bytes that are not the companion's
                                  pointer, e.g. a cell no pointer was stored
                                  to) after the result)
  object: name=obj.<seg> order=<n> kind=<k> base=<a> size=<s> align=<a>
                                  (--seam: the base registry, allocation order)
  vc-time: <seconds>              (generating the VC: encoding, with --seam
                                  rewriting every load and store, and
                                  building the query; with --smt2 on stderr)
  solve-time: <seconds>           (the solver's check, not with --smt2)
  smt.z3-max-memory-mb: <n> aig-max-memory=<m>
                                  (z3: after the check of the verdict, z3's
                                  peak allocation in this process (MB,
                                  statistic `max memory`) and the limit of
                                  its QF_BV tactic's steps after
                                  bit-blasting (--z3-aig-max-memory). When
                                  a check whose z3 tactic ran its SAT
                                  engine (as the QF_BV tactic does) sees
                                  the peak at or above the limit: warning
                                  smt.aig-limit-exceeded, the steps may
                                  have been skipped. A skip on a
                                  non-incremental check always warns (not
                                  noted: an incremental check that z3
                                  hands back to its tactic when the
                                  incremental solver gives up); a warning
                                  can be a false alarm (the peak came
                                  after the steps, or from an earlier
                                  query: the guard reads the allocation
                                  after bit-blasting, the peak bounds it).
                                  Check: --z3-param=verbose=10 prints no
                                  `(aig` line after `(bit-blast` when
                                  skipped)
  vc.ro-arrays: uf=<n> kept-array=<n> reads=<n> | off-ackermann
                                  (--ro-arrays=uf only: arrays stated as
                                  functions, arrays kept (used other than
                                  by select), distinct reads; off-ackermann:
                                  the eager lowering ran)
  vc.ackermann: on|off            (with on: vc.ackermann-arrays / -kept /
                                  -reads / -pairs / -numeral-pairs /
                                  -offset-pairs / -residue-pairs /
                                  -leaf-pairs (ites leaf by leaf, layout
                                  values of the objects) / -decider-pairs
                                  (--ack-decider: ranges of the cancelled
                                  difference; of them -decider-residue /
                                  -interval / -congruence / -signed by
                                  class, -decider-layout (premise LAYOUT),
                                  -decider-split (leaf by leaf);
                                  -decider-always (kept), -decider-budget
                                  (undecided, a leaf budget hit)) /
                                  -stride-pairs
                                  (--ack-stride: trusted GEP promises) /
                                  -own-reads / -own-pairs /
                                  -own-same-object / -own-not-eligible
                                  (--ack-own: reads in one known object,
                                  pairs of two objects dropped, pairs of
                                  one object and pairs with a read in no
                                  known object kept) /
                                  -arm-reads / -arm-interval-pairs /
                                  -arm-size0-pairs / -arm-cross-base-pairs
                                  (--ack-arm: reads with an ARM map; pairs
                                  dropped: one base, disjoint intervals
                                  (exact); disjoint once size-0
                                  provenances are dropped (A-INB);
                                  different bases (A-INB + A-OWN)) /
                                  -constraints: arrays lowered and kept,
                                  distinct reads, read pairs, pairs of two
                                  different numerals, pairs S + c1, S + c2
                                  with c1 != c2, and pairs whose symbolic
                                  difference is a multiple of 2^t while
                                  c2 - c1 is not (no constraint: never
                                  equal), constraints added; with vc-time,
                                  stderr with --smt2)
  vc.ack-own: on|off-no-premises|off-no-ackermann   (--ack-own: whether
                                  the ownership drop ran; on:
                                  vc.ack-own-indices / -boundary-indices:
                                  read indices in one known object, of them
                                  those with a select the boundary made
                                  (resting on a memory operation's or an
                                  expansion's A-INB); the pair counters are
                                  vc.ackermann-own-*)
  vc.ack-arm: on|exact-only|off-no-seam|off-no-ackermann|off-seam-words
                                  (--ack-arm: whether ARM separation ran;
                                  exact-only: SeaM's premises off, only
                                  the exact class; the pair counters are
                                  vc.ackermann-arm-*)
  vc.cells-plan: on|off-no-premises|off-no-ackermann|off-seam-words
                                  (--ack-cells-plan; on: vc.cells-plan-
                                  reads / -reads-arm-interval / -reads-full-
                                  object / -reads-unknown / -reads-multi-
                                  base / -reads-a-inb / -reads-inb-gap /
                                  -reads-unusable (reads by ARM source; of
                                  the unknown ones, an address whose ARM
                                  provenance no A-INB condition names, an
                                  object of size >= 2^63),
                                  -groups / -cells / -cells-marked /
                                  -groups-cells-bound / -arms / -decider-
                                  dropped / -unknown-constraints / -keep,
                                  -pairs / -arm-pairs-cross-base / -arm-
                                  pairs-size0 / -arm-pairs-interval (the
                                  constrained pairs, those ARM separates,
                                  by --ack-arm's classes),
                                  by count: -converted / -reads-converted /
                                  -removed / -added / -other-object-pairs,
                                  by bits: -bits-converted / -bits-reads-
                                  converted / -bits-removed / -bits-keep /
                                  -bits-cost / -bits-other-object-pairs)
  vc.narrow: on|off-no-premises|off-no-ackermann   (--narrow-offsets; on:
                                  vc.narrow-indices / -eligible / -skip-not-
                                  own / -skip-shared-boundary / -skip-no-
                                  object / -skip-shadow /
                                  -skip-size / -skip-many / -skip-shape /
                                  -reads / -objects / -k-max / -pairs /
                                  -pair-bits / -mixed: read indices seen,
                                  those whose every select is a program
                                  load's read at its own address into one
                                  object of known size, the others by reason
                                  (a select the boundary made, such as a
                                  memmove's read; an own read that is also
                                  such a select, one node; not one object,
                                  a shadow
                                  memory, size 0 or too large, more than 8
                                  addresses, not base + offset after the
                                  boundary), reads narrowed, their objects,
                                  the largest k, constraints compared at k
                                  bits and the sum of their k, constraints
                                  with one narrowed read and another (64
                                  bits); with vc-time, stderr with --smt2;
                                  vc.narrow-base-aligned / -unaligned: the
                                  narrowed indices whose object's base is /
                                  is not a multiple of 2^k, read from the
                                  placement, see --place-slots)
  vc.ack-relax: all|off-no-ackermann   (--ack-relax: the selector, or
                                  not run (no lowering); with a selector:
                                  vc.ack-relax-candidates: the constraints
                                  the lowering keeps; with vc-time)
  vc.ack-relax-stop: unsat|consistent|unknown|rounds|timeout   (--ack-relax,
                                  after the rounds: the last round's answer
                                  (consistent: sat, its model breaks no
                                  candidate), or rounds: the bound was hit
                                  and the whole query was solved, or
                                  timeout: --timeout, which bounds the whole
                                  loop, is gone; result unknown)
  vc.ack-relax-rounds: <n>        (relaxed solves)
  vc.ack-relax-kept: <n>          (candidates given to the last relaxed
                                  solve)
  vc.ack-relax-round: <i>|fallback kept=<n> result=sat|unsat|unknown
      broken=<n> [unevaluated=<n>] [conflicts=<n> rlimit=<n>]
      [engine=tactic|smt|sat|incremental] time=<s>
                                  (one per solve: candidates given, answer,
                                  omitted candidates the model breaks (all
                                  added to the next round; unevaluated: a
                                  term without a value, counted broken),
                                  z3's search conflicts and resource count
                                  (incremental: this check's share); engine:
                                  z3, incremental mode only, the z3 solver
                                  of the check, inferred from z3's
                                  statistics keys (incremental: no
                                  conflicts yet))
  vc.ack-relax-conflicts: <n>     (z3: conflicts of every solve, summed)
  vc.ack-relax-mode: incremental  (--ack-relax-mode=incremental only)
  vc.ack-relax-time: <s>          (--ack-relax-mode=incremental only: the
                                  rounds, the fallback and the assertions)
  vc.fold-top-eqs-status: on|off-flag|off-reach|off-ack-relax|
      off-no-simplify             (--vc-fold-top-eqs: whether the fold ran:
                                  on by default where it applies, also
                                  under --smt2 / --split-smt2 (the written
                                  query is equisatisfiable with the VC);
                                  off by =false, under --reach, under
                                  --ack-relax, without the simplifier)
  vc.fold-top-eqs: facts=<n> term=<n> split=<n> bool=<n> uses=<n>
      rounds=<n> concat-ite=<n> concat-ite-refused=<n> skipped-masked=<n>
      skipped-untyped=<n> skipped-base=<n> re-added=<n>
      re-added-const=<n>
                                  (fold on: keys substituted, by
                                  kind (T = c, concat parts, Boolean
                                  constants); operand uses replaced; rounds
                                  that changed the query; concats of ites
                                  on one condition made ites (distinct
                                  nodes), top concats the
                                  --vc-fold-concat-ite mode refused (both
                                  summed over the rounds: a concat refused
                                  in one round and still in the query is
                                  counted again); facts not
                                  used: bvand(x, m) = c, a concat part of
                                  unknown width, a term or concat part
                                  that mentions an object outside a memory
                                  read (the objects' addresses are stated
                                  at the boundary; step 2 eliminates them
                                  after it); facts re-added
                                  after the last round (a fact replaced in
                                  a round in which no conjunct stated it,
                                  and stated by none at the end: kept so
                                  the query stays equivalent; normally 0),
                                  of them over a constant (step 2 moves
                                  those to the model trail);
                                  warning
                                  vc.fold-top-eqs-rounds: the round bound
                                  stopped it)
  vc.model-trail: cells=<n> defs=<n> rounds=<n>  (fold on:
                                  constants eliminated after Ackermann into
                                  the model trail: Ackermann reads (cells)
                                  and other constants (defs))
  vc.defs: inline|nest|eq|hidden  (--vc-defs; not inline: vc.defs-sums /
                                  -index-sums / -names / -atoms / -rewritten:
                                  distinct sums of the query, those at an
                                  index, names made (nest: shared sums),
                                  definition atoms
                                  asserted, bvadd nodes replaced; with
                                  vc-time, stderr with --smt2)
  vc.solver-nary-sums: on         (--solver-nary-sums; with vc-time,
                                  stderr with --smt2)
  vc.canonical-sums: on neg=bvnot|sub neg-choice=flag|auto
                     eq=balance|unshared|keep inner=flatten|shared-leaf
                                  (--vc-canonical-sums; then
                                  vc.canonical-sums-sums / -changed /
                                  -leaves / -eqs-balanced / -eqs-changed /
                                  -eqs-kept-shared / -eqs-kept /
                                  -inner-shared: maximal
                                  sums emitted, of them changed, their
                                  leaves, balanced equalities, of them
                                  changed, equalities with a sum side not
                                  balanced (unshared: both sides shared;
                                  keep), shared inner sums kept as leaves;
                                  with vc-time, stderr with --smt2)
  vc.ackermann-stride-broken: <n>  (sat, --ack-stride with stride pairs:
  vc.ackermann-stride-idle: <n>    pairs the rule dropped that the model
                                  puts at one index with different cells;
                                  broken: both reads execute (a GEP promise
                                  broken at an access the run performs;
                                  printed before the result, the answer is
                                  sat and the replay judges it: status 4
                                  with vc.ack-stride-promise-broken if it
                                  fails; --reach: warning
                                  vc.ack-stride-reach-retry, run again
                                  without the rule); idle: a read of the
                                  pair does not execute (its block's guard
                                  is false; no promise there))
  vc.ackermann-stride-exec-unknown: 0|1  (with stride-idle: 1 if a load's
  vc.ackermann-stride-exec-overflow: <n>  walk of its reads stopped at its
                                  node bound, so every read counts as
                                  executed; overflow: read indices with
                                  more than 16 execution conditions,
                                  counted as executed)
  vc.ackermann-model: defaulted=<n> inconsistent=<n> [stride-broken=<n>]
      [own-broken=<n> own-excused=<n>]   (sat, lowering on: reads at indices the
                                  query does not read (cell 0; any value
                                  satisfies the query), and read pairs the
                                  model gives equal indices but different
                                  cells: a lowering bug, error
                                  vc.ackermann-inconsistent, status 2;
                                  own-broken, of them: pairs --ack-own
                                  (or --ack-arm across bases / size 0)
                                  dropped, the model breaks A-INB / A-OWN
                                  or a read that does not execute lands on
                                  another object, same error; own-excused:
                                  all of them, when inconsistent =
                                  own-broken and the replay fails the
                                  assertion with mismatches=0: sat, status
                                  0, warning vc.ack-own-collision-excused;
                                  stride-broken: pairs --ack-stride
                                  dropped at one index with different
                                  cells, also the line
                                  vc.ackermann-stride-broken: <n> before
                                  the result: the model breaks a GEP
                                  promise; if its replay fails, status 4)
  vc.ack-stride-promise-broken: <gep file:line:col> promise=P1|P2|P3
      what=nusw|nuw|inbounds breaks=<n> via-memory=0|1
  vc.ack-stride-promise-broken-access: <op> <file:line:col>
                                  (sat, stride-broken > 0, the replay
                                  fails: the first access of the run whose
                                  address carries a broken GEP promise
                                  (interp.ptr-index-promise) and that GEP:
                                  the part of the promise broken, the
                                  flag, how many (access, broken promise)
                                  pairs the run has, whether the pointer
                                  went through memory; error
                                  vc.ack-stride-promise-broken, status 4,
                                  also with replay: no-clobber-violated.
                                  Any such access counts, not only the
                                  colliding reads'. No such access in the
                                  run: the other replay errors
                                  (vc.replay-mismatch /
                                  vc.replay-no-failure name the colliding
                                  pairs))
  words.<counter>: <n>            (--seam-words: candidates, eligible,
                                  chosen, translated, word-reads,
                                  aligned-proved, aligned-by-annotation,
                                  aligned-partial, masked-reads,
                                  masked-parts; with the SeaM counters)
  words.array: name=<A> chosen=0|1 selects=<n> wselects=<n>
               aligned-words=<n> other-bytes=<n> [reason=<why not>]
  words.check: ok|failed|unknown defs=<n> [reason=rlimit]   (--words-check)
  words.model: decoded=<n> defaulted=<n>    (sat with words: bytes read
                                  back from words; defaulted: a word with
                                  no value, byte 0)
  vc.dag-size: <n>                (--dag-stats: distinct nodes of the query
                                  the solver gets; with --smt2 on stderr)
  vc.dag-op: <op> <n>             (--dag-stats: distinct nodes per operator)
  rwbench.<key>: ...              (--x-rewrite-bench=N, hidden: the
                                  --simplify rules timed on the query before
                                  --vc-canonical-sums; docs/design/Arena.md)
  arena.<key>: ...                (--x-arena-compare, hidden: the arena BV
                                  slice against the current rewriter at the
                                  same point; verdict identical|ac-order|
                                  order-cascade|differ; --x-arena-policy=
                                  port|dag|reject; --x-arena-no-revisit,
                                  --x-arena-no-fanout-revisit,
                                  --x-arena-no-lookahead,
                                  --x-arena-ties=id|term|walk: the dag
                                  scheduler switches; arena.rows: total=
                                  live= killed= edges=, the arena's table
                                  at the end; sea-rewrite-bench --agent
                                  lists the keys)
  arith.total: ops=<n> attributed=<n> unattributed=<n> locations=<n>
               shared=<n>          (--arith-stats; with --smt2 on stderr:
                                  the distinct bvmul / bvudiv / bvsdiv /
                                  bvurem / bvsrem / bvsmod / mul-overflow
                                  predicate nodes of the query the solver
                                  gets; unattributed: made or rewritten by a
                                  stage after the encoding (SeaM rules,
                                  the boundary's expansions, e.g. address
                                  arithmetic of ptr.index); shared: nodes
                                  of several locations, counted at each)
  arith.op: op=<op> width=<w> operands=numeral|ite-num|ite-sym|nonconst
            count=<n> unattributed=<n>[ conds=<n> conds-max=<n>]
                                  (per operator, operand width and kind,
                                  numeral operands dropped first (n-ary
                                  products): numeral = at most one operand
                                  left; else ite-num = an operand is
                                  path-merged (its value tree, through ite
                                  branches, concat, extract, extensions,
                                  bvneg, bvnot, holds an ite) with numeral
                                  leaves only; else ite-sym = one is
                                  path-merged; else nonconst. ite kinds:
                                  conds = the distinct ite conditions of the
                                  group, conds-max = the most of one node)
  arith.loc: op=<op> width=<w> operands=<kind> count=<n>[ conds-max=<n>]
             loc=<file:line:col>[ inlined-at=..][ name=..]
                                  (per source location of the sea op that
                                  made the node: mul / div / rem / umulo /
                                  smulo / ptr.index; loc is the last field)
  ite.values: kind=mem|addr|int values= over-guards= sites= listed= dropped=
    leaves-max= capped=           (--ite-stats, after the run's first
                                  encoding, before any solver; on stderr
                                  under --smt2 in text; with or without --vcgen-only
                                  and --seam; not with a split: values of
                                  the kind whose term (as encoded) is an ite
                                  tree (addr: or ptr-from-bits of one).
                                  mem: memory values; addr: addresses; int:
                                  integers in the backward slice of an
                                  operand of mul / udiv / sdiv / urem / srem
                                  / umulo / smulo / sdivo, through integer
                                  and i1 ops and block arguments, not
                                  through memory. over-guards: values with
                                  a block guard among the atoms of their
                                  conditions; sites: distinct locations;
                                  capped: values whose leaf, condition or
                                  guard set reached the cap, 256)
  ite.site: kind= values= leaves= conds= guard-atoms= capped= name= loc=
                                  (per location of a kind, most leaves
                                  first, at most --ite-stats-max (40; 0:
                                  all); leaves / conds / guard-atoms: the
                                  most over its values of distinct leaves,
                                  distinct ite conditions, block guards
                                  among the conditions' atoms; name: its
                                  first value, a --split-leaves selector;
                                  a block argument without a position has
                                  its block's first op's)
  ite.loads: loads= dynamic= ite= ite-index= from-bits= symbolic= sites=
    listed= dropped=              (--ite-stats: loads the encoding met;
                                  dynamic: address term with a free
                                  constant (numerals and object bases are
                                  ground), by kind: ite (an ite tree, or
                                  ptr-from-bits of one), from-bits (a
                                  pointer read back from memory), ite-index
                                  (an ite below the top: an index chosen by
                                  a path or a select), symbolic (other))
  ite.load-site: kind= loads= loc=  (per kind and location, most first, at
                                  most --ite-stats-max)
  check-inb: checks= static= left= zero-length=
                                  (--check-inb: the bounds checks, those
                                  proved statically, those left, ranges of
                                  constant length 0)
  check-inb.solver: <name> (<reason>) ro-arrays=<mode> (<reason>)
                                  (--check-inb: the parts' solver: --solver=
                                  wins; else z3 if a z3-only option is
                                  given (--z3-tactic ...: reason is the
                                  option); else yices if the binary has it
                                  (default), else z3 (no yices in this
                                  build). z3 gets --ro-arrays=uf unless
                                  given; with --z3-logic without UF,
                                  --ro-arrays=array (reason --z3-logic),
                                  or the job is refused when the logic has
                                  no arrays either (check-inb.z3-logic).
                                  The lowering follows it.)
  check-inb.split: folded= parts= trivial= to-solve=
                                  (checks the optimize stages removed
                                  before the split; parts; parts folded to
                                  true in their own optimize; parts run)
  check-inb.ptr-meta: addr=check checked= unchecked= aligned-ptr-writes=
                                  (--ptr-meta-addr=check: the bounds checks
                                  of loaded pointers that check the
                                  metadata's address; the program's own
                                  sea.ptr.base / dereferenceable of loaded
                                  pointers, which do not: under= then names
                                  ptr-meta-intact; the pointer stores and
                                  memmoves of pointer memory whose align
                                  (trusted) says they cover whole pointer
                                  cells; under= names ptr-int-copy-inb as
                                  in assume.ptr-int-copy-inb.
                                  --ptr-meta-root=zero (default): followed
                                  by root=zero int-writes=
                                  partial-ptr-writes= intact=syntax|assumed
                                  (syntax when both are 0: the unchecked
                                  queries need no ptr-meta-intact)
                                  unwritten-loads= (the pointer loads
                                  warned fat.ptr-load-unwritten: a
                                  discharge that needs an assume about
                                  such a pointer is vacuous there); also
                                  with addr=off when there are unchecked
                                  queries)
  check-inb-dir: <path>           (a kept job directory: --check-inb-dir,
                                  --check-inb-keep, --vcgen-only)
  check-inb.manifest: <path> parts=<k>
                                  (--check-inb --vcgen-only: parts and
                                  manifest written, none run)
  check-inb.part: <i> id= at= result= status= time= [solve-time=]
                  [fail-at=] [error=<kind>]   (one per part, as it ends)
  check-inb.part-error: <i> <first error line>  (a part that failed)
  premise.failed: <name> size= room= at= part=<i>   (after a part with
                                  result=premise-failed: its run failed a
                                  premise assert, --symbolic-size=assert;
                                  the job then exits 4, also with a sat
                                  part, and says result: unknown)
  check-inb.parts: total= unsat= sat= unknown= other= skipped= premise=
                  median-time= max-time= solve-time= time=
  check-inb.part-diags: none | <kind>=<parts> ...
  check-inb.discharges: a-inb a-sep a-null [a-nowrap] | none
                  under=<name>,... | none   (the premises an unsat
                                  discharges; under= the assumptions the
                                  result rests on; docs/design/CheckInb.md)
  solver-answer: sat|unsat|unknown  (the solver's answer, after its check;
                                  not the verdict)
  arena.config: effort=full|fast drop-defs=0|1
                tactic=postblast|aig|bitblast|default|<expr>|none
  arena.checks: <n>               (--solver=arena, after the solve or the
  arena.rewrite-time: <s>          reach targets: sums over the run's arena
  arena.solve-time: <s>            checks; rewrite-time: import, rewrite,
  arena.nodes-before: <n>          export; solve-time: z3; nodes: the cones
  arena.nodes-after: <n>           at import and after the rewrite;
  arena.rewrite: rewrites= solve-eqs-fired= dropped= rewrite-timeouts=
                bv-check-time= (the check of the bit-vector layer, s)
                                  BRUNCH_STAT for checks, the times and
                                  the nodes)
  result: sat|unsat|unknown|none  (the verdict, one line per run that
                                  reached a solver: sat / unsat only with
                                  exit status 0 and a confirmed answer (a
                                  sat after its replay confirms it); every
                                  other ending prints unknown, and the
                                  error lines and the status say why;
                                  none: no verdict (--vcgen-only,
                                  --split-candidates))
  hint: split: open-aliases=<n>[ ackermann-constraints=<m>]; rerun with
                                  --split-candidates ...
                                  (unknown, --seam, not a split, n > 0 open
                                  alias questions in the normalized query,
                                  or n = 0 and m > 0 constraints of the
                                  Ackermann lowering (then shown): where to
                                  look next; jsonl kind hint)
  solve-timeout: true             (unknown because --timeout expired)
  mem-limit: hit                  (unknown because --mem-limit was hit
                                  (RLIMIT_AS: address space, not resident
                                  memory, so it can hit before the resident
                                  size reaches the limit):
                                  z3's memory-out; an allocation that
                                  fails (operator new: the VC, Bitwuzla's
                                  C++; LLVM containers: llvm bad-alloc
                                  handler) prints result: unknown and this line
                                  and exits 3; Bitwuzla: an unknown within
                                  the time under --mem-limit. Not detected:
                                  Yices exits on its own out-of-memory
                                  (status 16, "Out of memory"), and GMP
                                  aborts)
  mem-limit-phase: <phase> [run=<n>]   (after mem-limit: hit: the phase
                                  running, the last vc.phase start; none:
                                  before the first phase; solve: the
                                  solver's own limit)
  mem-limit-progress: time= blocks= blocks-total= ops= ops-total=
      nodes-made= [rss-mb= vm-mb=] peak-rss-mb= [slowest-op=
      slowest-op-time= slowest-op-at=] [biggest-op= biggest-op-nodes=
      biggest-op-at=]             (a hit in encode, after a progress tick:
                                  the counters of the last tick, see
                                  PROGRESS; up to --progress-interval old)
  budget: hit resource=nodes|rss limit=<n> nodes-live=<n> nodes-made=<n>
      [rss-mb= vm-mb=] peak-rss-mb= phase=<p> [run=<n>] time=<s>
      [rw-cache=<n> rule-calls=<n>]   (after result: unknown: --max-nodes
                                  (live hash-consed Expr nodes) or
                                  --max-rss (MiB) exceeded; the census of
                                  that moment follows; rw-cache: entries of
                                  the rewriter's cache)
  budget.op-in-progress: <op> nodes=<n> at=<where>   (a hit in encode: the
                                  op being encoded, the nodes it made so far)
  budget.op: <operator> live=<n>  (the operators with the most live nodes,
                                  --mem-top of them, largest first)
  budget.rule: <rule> fired=<n> recent=<n>   (the rewrite rules by firings,
                                  recent: since the last vc.mem beat)
  budget.site: <op> nodes=<n> at=<where>   (the sea ops whose encoding,
                                  SeaM rewriting included, made the most
                                  nodes; the op in progress counted so far)
                                  Then, with --seam-stats, the seam.*
                                  counters; with --brunch-stats
                                  BRUNCH_STAT result unknown, budget
                                  nodes|rss, status 8. Error
                                  vc.node-budget / vc.rss-budget
  mem-limit-op: <op> ops=<n> at=<where>   (a hit in encode: the op being
                                  encoded, n-th in encoding order; where:
                                  file:line:col, else the location name,
                                  else -; bytes other than printable
                                  ASCII, " \ and space shown as ?)
  nondet: site=<n> [ctx=[i,j]] callee=<f> width=<w> value=<unsigned>
                                  (sat: from the model; ctx: the copy's
                                  context, a site of an unrolled loop)
  memread: site=<n> [ctx=[i,j]] addr=<a> width=<w> value=<v> [obj=&<o>[<off>]]
                                  (sat: cells from the model; obj: the
                                  placed object the cell lies in)
  replay: <interpreter status, expected assert-failed>   (with
                                  --ptr-companion=check any status: the
                                  property is A-PTRINT, below)
  replay: assert-at: <where>   (after `replay: assert-failed`; see
                                  LOCATIONS: where the failing condition
                                  is computed. A computed condition: its
                                  defining op, or through a chain of
                                  sea.and the first false conjunct's (the
                                  original assert's condition under
                                  sea-merge-asserts). A constant or
                                  block-argument condition (SeaHorn's one
                                  `assert false`): the last executed op
                                  before the assert with a file location
                                  (a branch, or the condition; source
                                  locations over named ones over .mlir
                                  positions; print ops never), which
                                  names the C check that failed. Only the
                                  program can name the reach site of an
                                  `assert false`: an exporter that leaves
                                  the error branch and the assert
                                  unlocated leaves the last op before
                                  them, maybe inside an inlined callee)
  at: <loc of the op that ended the replay>   (a failing assert: the
                                  original assert under sea-merge-asserts,
                                  its whole MLIR location)
  replay: assert-op: <where>   (see LOCATIONS; the failing sea.assert's
                                  own; the original one under
                                  sea-merge-asserts)
  replay: assert-path: <loc> <- <loc> ...    (up to 5 distinct locations of
                                  executed branches, most recent first;
                                  each <file:line:col>[ inlined-at=..],
                                  see LOCATIONS. In a program with source
                                  locations only those: a sea.cond_br
                                  without one shows its condition's, else
                                  that of the last op before it in its
                                  block; else, like an unlocated sea.br,
                                  it is left out)
  print: ... / print.object: ... / print.note: ... / print.truncated: <n>
                                  (sat: the program's print ops, run on the
                                  model's inputs after the replay status;
                                  see PRINTS)
  validate: checked=<values> mismatches=<n> dontcare=<n>   (dontcare: values
                                  the model leaves unconstrained, its
                                  evaluation a term: not compared; a nondet
                                  or memory cell so left replays as 0,
                                  origin default)
  interp.earlier-version-loads: <n>   (loads of an earlier memory version,
                                  Mem-SSA no-clobber claims: checked by
                                  validate, so counted here instead of
                                  the interp.load-earlier-version warning)
  interp.earlier-version-memmoves: <n>   (memmoves whose source is an
                                  earlier version; instead of the
                                  interp.memmove-earlier-version warning)
  mismatch: <value> <loc> interp=<v> model=<v|none> [obj=&<o>[<off>]]
                                  (one per mismatch; obj: the placed object
                                  an address value lies in)
  replay: no-clobber-violated: <file:line:col> (...)   (after the
                                  mismatches: a load of an earlier memory
                                  version whose value mismatches, or that
                                  a mismatch depends on (an is_modified
                                  appears as a load of its shadow memory,
                                  at the is_modified's location): the in-place
                                  interpreter read a cell overwritten since
                                  the version; the program's Mem-SSA
                                  no-clobber claim (Memory.md) fails there,
                                  not the VC; exit 2, vc.replay-mismatch
                                  names the claim. Also a memmove from an
                                  earlier version that a mismatch depends
                                  on: it may have copied such cells (not
                                  checked per cell); with only memmoves
                                  named, vc.replay-mismatch leaves a VC
                                  bug open)
  premise.failed: <name> [size=<n> room=<r>] at=<where>   (sat, after
                                  validate: the replayed run fails a
                                  premise assert, not a property assert:
                                  --symbolic-size=assert, name
                                  symbolic-size-bound, at the allocation
                                  whose size n (the counterexample's;
                                  `?`: not found) exceeds its room r; a
                                  bound in the harness passes it, and so
                                  may a rerun with --max-symbolic-size >= n
                                  if placement can give that room (else
                                  place.out-of-space: an unbounded nondet
                                  size can be huge). Error
                                  vc.premise-failed, exit 4;
                                  replay: assert-op names the allocation)
  seam.ptrint-violated: <loc> addr=<q> [obj=&<o>[<off>]] bits=<b> stored=<p>
  seam.ptrint-unstored: <loc> addr=<q> [obj=&<o>[<off>]] bits=<b>
                                  (--ptr-companion=check, sat: a split
                                  pointer load of the replayed run whose
                                  A-PTRINT guard fails: the pointer last
                                  stored at q (its bits p) is not the
                                  loaded bits b (violated), or no pointer
                                  was stored at q (unstored: A-PTRINT names
                                  none); loc the sea.addr.from_bits.
                                  The replay keeps the stored pointers as
                                  the VC's companion does)
  seam.ptrint-replay: loads=<n> holds=<n> violated=<n> unstored=<n>
                                  (--ptr-companion=check, sat: the split
                                  pointer loads the run executed; the sat
                                  is confirmed (exit 0) iff one fails, else
                                  vc.replay-no-failure, exit 2)
  replay.original: status=<s> at=<file:line:col|-> match=yes|no|undetermined
      nondets=<n> cells=<n> defaulted=<n> unmapped=<n> [box-all-false=(<k>..)]
      [earlier-version-loads=<n>] [earlier-version-memmoves=<n>]
      [earlier-version-is-modified=<n>]   (box-all-false: the first false index
                                  of the input's first false sea.box.all;
                                  the lowered program's nondet
                                  box.all.<tag>.<d> is the trip number t
                                  of dimension d, index = lo + step*t)
                                  (--replay-original, sat confirmed by the
                                  replay above: the input program as it
                                  was before any pass (with
                                  --ptr-int-idiom: after sea-ptr-int-idiom,
                                  the input before it cannot run
                                  abstractly), run on the model's
                                  inputs (nondets by site; a cell
                                  <object>+<offset> at the object's placed
                                  base; widened words split little-endian),
                                  deferring memory-safety violations.
                                  match=yes: it fails the same assertion
                                  (status assert-failed, or memory-error
                                  that reached it): the same id, which
                                  each sea.assert gets before the clone
                                  (attribute sea.assert_id, kept by
                                  sea-merge-asserts on its branches); an
                                  assert without one by its location, if
                                  no other
                                  assert has it. defaulted: inputs the
                                  model leaves unconstrained, unmapped:
                                  sites (kind, number, callee / name) or
                                  objects the lowered program has not;
                                  both read as 0. undetermined: the
                                  interpreter cannot run it (ptr.to_int
                                  before placement, ...) or hits the step
                                  limit (a large sea.box.all), it loads an
                                  earlier memory version or a memmove or
                                  is_modified reads one, it read an
                                  unmapped input, or the assert cannot be
                                  told apart: warning
                                  vc.replay-original-undetermined, exit
                                  unchanged. no: exit 6, or 4 after a
                                  memory-safety violation. Not a match:
                                  `replay.original: expected: <loc>
                                  [assert=<id>]`, `got:`, `message:` lines
                                  follow)
  replay.original: assert-ctx: [i,j]   (the original's failing assert ran in
                                  a loop: its iteration context, outermost
                                  loop first; no line outside loops)
  replay.original: skipped (<reason>)   (no lowering ran, a check job, or
                                  --ptr-companion=check)
  assume.ptrint-provenance: select=<n> mask=<n>   (--ptr-int-idiom: the
                                  pointer selects written through integers
                                  rewritten, by form; each result has the
                                  object of the pointer behind the integer,
                                  an assumption no check discharges)
  assume.ptr-meta-intact: unchecked=<n> loads=<n>   (the fat-pointer
                                  lowering: n sea.ptr.base / dereferenceable
                                  of pointers loaded from memory read the
                                  cell's metadata without checking that it
                                  belongs to the loaded address; an integer
                                  store or a partial pointer store over a
                                  pointer leaves the old one; with
                                  --ptr-meta-root=free a cell no pointer
                                  was stored to has a free one.
                                  --ptr-meta-addr=check checks it for the
                                  --check-inb bounds checks)
  vc.ptr-meta-root: zero intact=syntax unchecked=<n> aligned-ptr-writes=<n>
                                  (--ptr-meta-root=zero, the default: a
                                  cell no pointer was stored to has
                                  metadata 0, and the program has no
                                  integer write and no partial pointer
                                  write into a pointer-holding memory: the
                                  n queries need no ptr-meta-intact. The
                                  rule relies on the trusted align of the
                                  aligned-ptr-writes pointer stores and
                                  memmoves that cover whole pointer cells)
  assume.ptr-int-copy-inb: checked=<n> int-loads=<n> partial-ptr-writes=<n>
                                  (--ptr-meta-addr=check: n bounds checks
                                  compared a loaded pointer's address with
                                  its metadata's; they rest on pointer
                                  bytes that reach another pointer's cell
                                  other than whole coming from pointers in
                                  their object or one past their end. Made
                                  with int-loads integer loads from a
                                  pointer-holding memory and an integer
                                  write into one, or partial-ptr-writes
                                  pointer stores / memmoves into one that
                                  may cover part of a stored pointer (no
                                  align or align below the pointer's size,
                                  or a memmove length that is not a
                                  constant multiple of it); not
                                  discharged)
  assume.unroll-bound: cuts=<m> bound=<k> [at=<head>:<k>,...]
                                  (m > 0: --unroll=k left m cut
                                  blocks, counted as sea-unroll made them,
                                  before the lowering's folds: an unsat
                                  holds only for executions in which every
                                  loop head runs at most k times per
                                  context (at=: the loops with a bound of
                                  their own, --unroll-at /
                                  --unroll-bounds); it may be vacuous when every
                                  execution reaches a cut. Read from the
                                  program's sea.unroll attribute, so a
                                  dumped unrolled program reports it too;
                                  every job prints it (--check-inb also in
                                  under=; --smt2 / --split-smt2 queries
                                  start with `; sea.assume unroll-bound
                                  cuts=<m> bound=<k>`). Discharged by
                                  --unroll-check-cuts, which drops it)
  assume.memhavoc-null-noop: vc sites=<n>   (n > 0: --lower of an abstract
                                  program guarded or dropped n memhavocs
                                  whose pointer may be null: guarded
                                  (sea-guard-null-memhavoc), the VC runs
                                  them only when it is not null, as the
                                  interpreter; dropped
                                  (sea-drop-fresh-memhavoc), the object is
                                  fresh; --memhavoc-null=error: neither,
                                  the VC havocs from address 0)
  assume.memhavoc-null-noop: uses=<n>   (after replay.original or
                                  seam.inb-violation, n > 0: memhavocs of
                                  null its run executed as no-ops, an open
                                  semantics decision; BRUNCH_STAT
                                  assume.memhavoc-null-noop-uses;
                                  --memhavoc-null=error: a memory-safety
                                  error)
  assume.addr0-is-null: uses=<n>   (after replay.original, n > 0: steps
                                  of its run that rested on the named
                                  assumption addr0-is-null, address 0 is
                                  null: zero bytes loaded as a pointer,
                                  null's bytes as an integer, ptr.to_int
                                  of null; --addr0-is-null=false: they
                                  stop the run, undetermined)
  assume.addr0-is-null: vc null-uses=<n>   (--lower: placement puts the null
                                  object at address 0, so the VC
                                  identifies null with address 0; n: the
                                  uses of its segment. A fact about the
                                  target, discharged by no check; the
                                  replays' own uses: `uses=<n>` lines)
  assume.a-sep: seam=<n> [drop-fresh-memhavoc=<m>]
  assume.a-null: seam=<n>
  assume.a-nowrap: seam=<n>       (--seam with the premises: the SeaM
                                  rewrites that rest on each named premise,
                                  0: the answer does not; A-SEP: no cell is
                                  accessed through two different objects in
                                  one execution; A-NULL: no access of
                                  positive width through an object of size
                                  0, such as null; A-NOWRAP: an access
                                  address base + offset does not wrap. A
                                  bounds check of the program (A-INB)
                                  discharges all three.
                                  drop-fresh-memhavoc=<m>, m > 0: --lower of
                                  an abstract program dropped m memhavocs of
                                  fresh objects whose no-op rests on A-SEP:
                                  a run through the memhavoc may access the
                                  memory as it was before it (any pointer,
                                  any order), or its range is not provably
                                  in its object; also without --seam and
                                  with --seam-premises=0, then the only
                                  field)
  assume.a-inb: narrow-reads=<n> narrow-pairs=<m>   (--narrow-offsets, on:
                                  n reads whose index was narrowed rest on
                                  the A-INB of their access (each stays in
                                  its object), m pairs of them compared at
                                  k bits; a bounds check of the program
                                  discharges it)
  assume.memset-bound: count=<n> bound=<K>   (n > 0: --lower without --seam
                                  expanded n symbolic-length memsets /
                                  memmoves with assume(len <= K), counted
                                  where sea-expand-memset made them (the
                                  program attribute sea.memset_bound: it
                                  may include bounds a later fold proved
                                  redundant or whose memset the lowering
                                  erased); an unsat holds only for lengths
                                  <= K; K the largest bound; with --smt2 on
                                  stderr)
  assume.symbolic-size-bound: allocs=<n> room=<r>   (n > 0: --lower of an
                                  abstract program placed n allocations of
                                  non-constant size in r units of room each
                                  (--max-symbolic-size) with assume(size
                                  <= r), counted at placement (the program
                                  attribute sea.symbolic_size_bound): it
                                  may include bounds a later fold proved
                                  redundant or whose allocation the
                                  lowering erased; an unsat holds only
                                  for sizes <= r (--symbolic-size=assume,
                                  the default; =assert asserts it instead
                                  and records nothing)
  seam.premises: assumed accesses=<n> conditions=<m>
  seam.premises: off [(fallback: an access leaves its object)]
      [(lowering: drop-fresh-memhavoc=<n> rests on A-SEP)]   (--seam:
                                  whether the premises are on; n program
                                  accesses, m of them with an in-bounds
                                  condition that is not constant (what a
                                  bounds check would check). off: the VC
                                  runs without them, the lowering's dropped
                                  memhavocs still rest on A-SEP; after the
                                  opt-in fallback, warning
                                  vc.seam-fallback-conditional)
  seam.out-of-object: accesses=<n> object=<a> shared=<s> unknown=<u> null=<z> gap=<g>
                                  (--seam, n > 0: n accesses leave their
                                  object on every address alternative
                                  (warning vc.seam-out-of-object), by where
                                  they land in the placement, classified
                                  pairwise: another object (A-SEP may break
                                  if one executes through that alternative
                                  and the cell is also accessed through
                                  the other object), shared (a gap cell an
                                  out-of-object access, or an address
                                  alternative of another access that is
                                  outside its object, also reaches through
                                  another provenance, one of the two a
                                  write: A-SEP may break if both execute
                                  through the alternatives that meet),
                                  unknown (a symbolic offset or length, or
                                  a gap cell such an access may reach),
                                  null (an object of size 0: A-NULL breaks
                                  if one executes through that
                                  alternative), gap (no other out-of-object
                                  access or address alternative the check
                                  sees reaches the cell through another
                                  provenance; best effort, not a proof
                                  that A-SEP holds). The premises
                                  stay. Whatever its class, an access with
                                  an address alternative in an object of
                                  size 0 also breaks A-NULL, and one whose
                                  address wraps (base plus signed offset
                                  outside the address space) A-NOWRAP, if
                                  it executes through that alternative;
                                  the warning names both. An unsat holds
                                  for the executions that reach none of
                                  the object / shared / unknown / null
                                  ones and none the warning names for
                                  A-NULL or A-NOWRAP;
                                  --seam-out-of-object=fallback runs again
                                  without the premises)
  seam.out-of-object-at: <file:line:col> <op>: <reason> lands=<class> [with=<file:line:col>]
                                  (the first 8 of them: op load / store /
                                  memset / memmove / companion, reason the
                                  check that failed: numeral offset
                                  outside, range outside, object of size 0
                                  or smaller than the access, ARM range
                                  outside; class object / shared / unknown /
                                  null / gap; with: for shared, the access
                                  of another provenance in the same cell,
                                  possibly one not listed here (an access
                                  with one address alternative outside its
                                  object);
                                  with --smt2 on stderr)
  seam.alias.open.<kind>: <n>     (--seam-stats: the alias questions the
                                  rewriter left to the solver, IS_OVERLAP
                                  terms of the query; kind all,
                                  same-object, diff-object, one-unknown,
                                  both-unknown: what the views of the two
                                  pointers say, per leaf pair of an ite
                                  pointer, the least decided pair (in that
                                  order, diff-object first); many-leaves:
                                  more pairs than the decisions look at;
                                  same-object: also the offset compares
                                  one-object questions reduce to)
  seam.alias.open-pairs.<kind>: <n>  (--seam-stats: the leaf pairs of the
                                  IS_OVERLAP questions, by kind)
  seam.alias.open-memop.<kind>: <n>  (--seam-stats: the open in-tests
                                  (idx - d) <u n of reads over memset /
                                  memmove / memhavoc terms, one per leaf
                                  pair left open; kinds as above, of the
                                  read and destination pointers)
  seam.alias.same-object-reduced: <n>  (--seam-stats: one-object alias
                                  questions asked, decided or not)
  seam.ptr.from-bits-left.<kind>: <n>  (--seam-stats: loaded pointers no
                                  rule resolved, by what they hold)
                                  (--seam: the assumption the answer rests
                                  on; conditions = accesses whose in-bounds
                                  condition is not constant. Assumed, not checked: an
                                  unsat holds if every access stays in its
                                  object)
  seam.rewrite-time: <seconds>     (--seam-stats: the part of vc-time spent in
                                  the rewriter: the thesis' pre-processing)
  seam.simplify-time: <seconds>    (--seam-stats: the final pass of the
                                  normalization over the side conditions and
                                  the query, also part of vc-time)
  vc.<phase>-time: <seconds>       (--seam-stats: the parts of vc-time, in
                                  order: setup (factory, names, SeaOpSem),
                                  encode (genVc; of it vc.exec-time the ops
                                  and vc.join-time the block guards, edges
                                  and block arguments), simplify-sides,
                                  mkquery, simplify-query, solver-term (the
                                  boundary: store-maps expanded, memory-
                                  operation terms translated), unique-names,
                                  ackermannize)
  seam-trace: id=<n> rules=<r,...> premises=<A-SEP,A-NULL,A-NOWRAP,LAYOUT,ALIGN,PTR-INDEX|none> op=<kind>
      [loc=<file:line:col>] lhs=<node id> rhs=<node id>   (--seam-trace,
                                  stderr; then seam-trace-lhs: / -rhs: with
                                  the printed terms, cut at 400 characters)
  seam-check: firings=<n> checked=<n> valid=<n> invalid=<n> unknown=<n>
      unexpressible=<n> covered=<n> failed=<n> [unknown-rlimit=<n>]
      premise-false=<n>
                                  (--seam-check, after the verdict; checked =
                                  valid + invalid + unknown + failed;
                                  covered: row.mfill-expand firings of a
                                  fill over 64 bytes, covered by the theorem
                                  RangeExpr.eval_mfill_eq_fillStores, not
                                  checked (never valid or unknown); failed:
                                  such a firing of at most 64 bytes the
                                  solver did not prove (unknown), exit 5 as
                                  invalid; unexpressible: a
                                  firing whose premise cannot be stated, e.g.
                                  a premise firing while an address is
                                  normalized, or one the boundary cannot
                                  translate: warning
                                  seam.check-unexpressible, never counted
                                  valid; premise-false: a firing whose
                                  premise no assignment satisfies (fail
                                  closed: a firing on a dead path too):
                                  exit 5, warning seam.check-premise-false,
                                  never counted valid. A memory-valued firing
                                  over a memory-operation term is compared
                                  at a fresh index seam-check.cell)
  seam-check-invalid: id=<n> rules=<r,...> premises=<p> op=<kind> loc=<loc>
  seam-check-premise-false: id=<n> rules=<r,...> premises=<p> op=<kind>
      loc=<loc>                   (then the lhs / rhs lines)
  seam-check-lhs: <term> / seam-check-rhs: <term>
  seam-check-smt: <line>          (the SMT-LIB of the failed check: sat means
                                  the rule's result differs from its input)
  seam-check-unknown: id=<n> rules=<r,...> [reason=rlimit]   (timeout, rlimit or solver unknown)
  seam-check-unknown: id=<n> rules=<r,...> reason=premise-unknown
      [premise-reason=rlimit]     (the premise's satisfiability is undecided:
                                  the validity query is not run; counted
                                  unknown (failed for a fill expansion
                                  within the cap), never valid)
  seam-check-covered: id=<n> rules=<r,...> bytes=<n> theorem=<name>
  seam-check-failed: id=<n> rules=<r,...> bytes=<n> reason=unknown|premise-unknown
  seam-check-cost: id=<n> rlimit=<n>|- time=<s>   (--seam-check-cost: per
                                  checked firing, valid or not, before its
                                  other lines; the query's z3 rlimit count, the unit of
                                  --seam-check-rlimit, `-` for another
                                  backend; the premise's satisfiability
                                  check is not counted; none for a
                                  reason=premise-unknown firing)
  narrow-check: indices=<n> checked=<n> valid=<n> invalid=<n> unknown=<n>
      unexpressible=<n> not-narrowed=<n> syntactic=<n>   (--seam-check or
                                  --narrow-check with --narrow-offsets: per
                                  narrowed index i = base + S, the premise
                                  bound S <u 2^k under the layout and
                                  inBounds(a, 1) of each read address a:
                                  syntactic when a premise conjunct is the
                                  bound (counted), else z3, rlimit
                                  --narrow-check-rlimit; proves A-INB =>
                                  S < 2^k, never A-INB. That i' = i then is
                                  the LowBits lemma (unit test, proved in
                                  seam-lean; not checked per run). invalid: exit 5,
                                  narrow-check-invalid: index=<term> k=<k>;
                                  narrow-check-unknown: index=<term>
                                  [reason=rlimit],
                                  narrow-check-unexpressible: index=<term>
                                  why=shape|premise (--narrow-check: exit 7);
                                  narrow-check-not-narrowed: index=<term>,
                                  eligible but not narrowed by the lowering)
  seam.<counter>: <n>              (--seam-stats, before `result:`; with
                                  --smt2 on stderr): rule-calls, rules-fired,
                                  cache-hits, ..., and seam.rule.<rule>: the
                                  times each rule fired (row.store-hit,
                                  row.store-skip, cmp.diff-base [A-SEP],
                                  cmp.same-base, add.normalize, ...); every
                                  rule behind a decision is counted, not only
                                  the first; seam.rule.premise.a-sep / a-null
                                  / a-nowrap: the rewrites that depend on
                                  each (as assume.a-*: seam=),
                                  seam.rule.arm.skip-diff-base:
                                  the ARM skips across two bases)
Names in the query are the names `sea-opt --mlir-use-nameloc-as-prefix`
prints (%x, ^bb1); nondet constants are nd.<site>; with --seam an
object base is obj.<segment name>: obj.<kind>.<site or name>,
obj.nondet.<site> for a ptr.nondet, and obj.null (size 0, address 0) for
sea.ptr.null (docs/design/SeaM-null.md). A site with a context (an
unrolled copy, `[7] ctx [3, 0]`) appends the entries: nd.7.3.0,
obj.stack.7.3.0; the replay's nondet: / memread: lines add ctx=[3,0].

MEMORY: array encoding (single-cell load and store, address ops; memset,
memmove and memhavoc with a constant length become store chains; a
symbolic length is an error: --lower bounds memset / memmove lengths by
sea-expand-memset, assume(n <= 16), warning memset.symbolic-bound, line
assume.memset-bound). With
--seam, byte memories get memory-operation terms instead (exact, any
length; docs/design/SeaM-memops.md); word memories (--widen-memory) keep
the constant-length store chains. Error vc.memop-term-at-boundary: a term
in a position that is not read (by design; not produced by sea-vc's VCs).
Addresses are pointers, ptr(w), in every VC but --mem=lambda
(docs/design/PtrSort.md): sea.ptr.index and addr.add are PTR_INDEX nodes,
casts, loads and stores of addresses are explicit markers, eq / ne is
PTR_EQ; all of it is erased to bit-vectors at the solver boundary (error
vc.ptr-sort-at-boundary: a pointer-sorted term reached the solver, a
bug). Accesses spanning several cells and
abstract pointers need lowering first (--lower). Replay runs memory in place, so updates must be `inplace` (else
status 1 after `solver-answer: sat`, `result: unknown`).

CONFIG (--config=<file|name>, repeatable; docs/Profiles.md): LLVM config
files (as clang --config): options separated by whitespace / newlines, `#`
comments, `@file` includes (nested; relative paths against the including
file's directory; <CFGDIR> is that directory). The options of the configs
are inserted, in order, before the command line's: later configs, then the
command line, win (the last value of an option counts; lists accumulate).
A bare name (no '/', no extension) is <name>.cfg, looked up in order in:
the directories of $SEA_MLIR_PROFILE_PATH (colon-separated), then
<prefix>/share/sea-mlir/profiles (../share/sea-mlir/profiles from the
binary's real path), then, for a build directory, the source tree's
profiles/ (the tree <build>/CMakeCache.txt names). Anything else is a path. Not found: error vc.config-not-found (the searched directories);
unreadable / a bad include: error vc.config-read; status 1. Inside a config,
include another with @file (a --config there is LLVM's own: a path or a
file name in the same directories, not printed). Shipped examples (not
recommended defaults): seam (--lower --seam), seam-wide (@seam.cfg
--seam-wide), canonical (canonical sums + a z3 tactic for pure bit-vector
queries; no --lower: --config=seam --config=canonical).

PRINTS (docs/design/Print.md): sea.print / sea.print.mem /
sea.print.scope / sea.print.end show values in the counterexample; the VC
ignores them (the query is byte-identical without them). Weak prints name
what they show (`"x"`: the value with loc("x"), or `nd.<site>`): they
keep nothing alive, and a value the lowering removed prints
`<dangling: x>` (never a guess). Strong prints have SSA operands: kept
alive through the lowering. --print-refs=weak|strong converts the
program's prints first (sea-print-weaken / sea-print-strengthen; default
asis).
Op syntax (weak: names in strings; strong: SSA operands):
  sea.print "t"                             a tag line
  sea.print "t" = "x" : i64 {fmt = "s"}     the value named x (loc("x"),
                                            or nd.<site>: a nondet's result)
  sea.print "t" %x : i64                    strong
  sea.print "t" %s : !sea.struct<i32, i64> {names = ["a", "b"]}
  sea.print.mem "t" = "nd.<site>"["<ptr>"] : i32 {count = 4, offset = 8}
                                            memory: nd.<site> of a
                                            sea.mem.nondet / sea.memhavoc
                                            (the region) or a named memory
                                            value; <ptr>: a named pointer or
                                            address
  sea.print.mem "t" %m[%p], %n : !sea.mem<!sea.ptr<64>, i8>, i64 -> i8
                                            strong (%n: the count)
  sea.print.scope "t" ... sea.print.end "t" nests tags as t.<tag>
print.mem attributes: count (elements, default 1; count_ref = "<name>":
the value of a named integer, capped at 65536), offset (bytes past the
address, signed), fmt. Element types: whole-byte integers
(little-endian), pointers, addresses. Formats (fmt): auto (default:
unsigned decimal below 2^32, else hex; an i1 as a bool), u, s, x, b
(bool), c (char), bits; hexdump (print.mem of i8 only).
Lines (--print=lines, default; tree: indented by scope; off):
  print: <scope>.<tag> = 5 : ui32 | -1 : si32 | 0xff : i8 | true
  print: <tag> = &heap.3[8]       (object + byte offset; `end` one past,
                                  `oob` outside, `freed`; null, &null[8],
                                  &func.f; an address without provenance:
                                  0x1000 or 0x1000 ~heap.3[8], a hint)
  print: <tag> = heap.3[0..20]    (a hex dump: then `<tag> +00: xx .. |ascii|`
                                  rows, `*` for repeated rows; `..` a byte
                                  the model leaves unconstrained, `??` one
                                  no source gives)
  print: <tag>[i] = ...           (print.mem count > 1); `(default)` after
                                  a value read from unconstrained bytes
  print.object: heap.3 kind=heap size=24 [label=<l>] [at=<file:line:col>]
                [inlined-at=..] [at_name=<name>] [base=0x..]   (once, before the first
                                  line using it; at: the allocation)
--print-limit=N (default 1000, 0 none) then print.truncated: <dropped>;
--print-locs appends at=<file:line:col> [inlined-at=..] [at_name=<name>]
of each print op.
Names live in locations: keep them (sea-opt --mlir-print-debuginfo)
between tools.

LOCATIONS (assert-at, assert-op, assert-path entries; print at=): <where> is
  <file>:<line>:<col> [inlined-at=<file:line:col>[,<file:line:col>...]]
  [name=<name>]
The position comes first: a source location if the op has one, else its
position in the input .mlir file; `-` if it has none. An op inlined from
a callee (loc(callsite(<callee> at <caller>)), nested for deeper chains)
shows its innermost position (in the callee), then ` inlined-at=` the
call sites, innermost first, outermost (the entry function's) last:
callsite("f.c":3:5 at callsite("g.c":9:2 at "main.c":20:7)) gives
`f.c:3:5 inlined-at=g.c:9:2,main.c:20:7`. ` name=<name>` follows when
the location has a name: loc("claim.x") gives `p.mlir:154:3
name=claim.x` (the op's line in the input), and
loc("claim.x"("a.py":61:4)) gives `a.py:61:4 name=claim.x`. The name is
the last field and runs to the end of the line. In print and print.object
lines the same is at=<pos> [inlined-at=..] [at_name=<name>]. A fused
location's metadata (the SeaHorn exporter's link
fused<"llvm @f %bb #i">[...]) is neither a position nor a name: only
`at:` (the whole MLIR location) shows it; a fused location without a
file position gets its .mlir position. jsonl: the position in the field
(at, op), the call sites in <field>_inlined (at_inlined, op_inlined: an
array of file:line:col strings, outermost last), the name in
<field>_name (at_name, op_name), each only when present; assert-path:
path (positions) and, when an entry was inlined, path_inlined (an array
parallel to path of call-site arrays, [] for an entry not inlined).

MEMORY TRACE (--mem-trace = --log=vc.mem; docs/agents/blowups.md; on
stderr, or the log file, each line flushed): while Expr nodes are made,
every --mem-trace-interval=<s> seconds (default 10, untuned; a beat also
waits 20 times its census's time; 0: every check), and at the end of each
phase:
`log: vc.mem beat|phase-end phase=<p> [run=<n>] time=<s> <memory>
nodes-live=<n> nodes-made=<n> [rw-cache=<n> rule-calls=<n>] [op=<op>
op-at=<where> op-nodes=<n>] top-ops=<n>:<operator>,...
[top-rules=<n>:<rule>,...] [top-sites=<n>:<op>@<where>,...]`: live
hash-consed nodes, nodes made so far, the rewriter's cache entries and rule
calls; in encode the op in progress and the nodes it made so far; the
operators with the most live nodes; the rules fired since the last beat;
the sea ops (encode) that made the most nodes. Lists: --mem-top=<n> items
(default 8), count first, `-` when empty. The checks run every 4096 nodes
made, so a phase that makes none (solve) has its phase-end line only.
Budgets: --max-nodes=<n> (live nodes), --max-rss=<MiB>, checked at the
same points and at phase boundaries: exceeded, the run stops with
result: unknown, budget: hit and the census (OUTPUT FORMATS), status 8.
The budgets bound encoding and solving: once the solver has answered
(sat, unsat) they are off, so a verdict is never replaced (the replay is
bounded by --mem-limit only).
Off (no flag): one compare per node made.

PROGRESS (--progress = --log=vc.phase, --progress=false = vc.phase:0; on
stderr, or the log file; each line flushed as it is written):
`log: vc.phase start phase=<name>` at the start of each phase and
`log: vc.phase end phase=<name> time=<s> <memory> <sizes>` at its end;
phases: lower, encode, simplify (with the rewriter's normalization),
solver-term, ackermann, solve, replay (sat only). A killed run's last
start line names the phase it was in. A run that restarts (the
--seam-out-of-object=fallback, the --ack-stride retry of --reach) repeats them from
encode. <memory>: rss-mb vm-mb (now; Linux only, else omitted)
peak-rss-mb (so far), in MB; vm-mb is what --mem-limit bounds.
Inside encode, every --progress-interval=<s> seconds (default 10,
untuned; 0: after every block; checked before each op and after each
block, so never inside one op):
`log: vc.phase progress phase=encode run=<n> time=<s> blocks=<d>
blocks-total=<n> ops=<d> ops-total=<n> nodes-made=<n> <memory>
[slowest-op=<op> slowest-op-time=<s> slowest-op-at=<where>]
[biggest-op=<op> biggest-op-nodes=<n> biggest-op-at=<where>]`: blocks
encoded of those reachable; ops whose encoding started (no terminators);
the op that took longest and the one that made the most Expr nodes so far
(SeaM's load / store rewriting is part of its op; block joins are in no
op). One op can dominate the phase: these fields name it once it ends.
Under --mem-limit the counters are kept without the log, for the
mem-limit-* lines of a hit (OUTPUT FORMATS).

DIAGNOSTICS (stderr): "Warning: ... [kind]" (yellow) for incomplete or
approximate handling, once per kind; repeats are counted and summarized at
exit (--log=warn.<kind>:2 prints each). "Error: ... [kind]" (red) when
the tool cannot continue.

LOGS (stderr, or --log-file / SEA_LOG_FILE; off by default): SEA_LOG, then
--log=<pattern>[:<level>],... (pattern: a tag, <prefix>.* or *; level 1
flow, 2 object, 3 detail; 0 off); --log=help lists the tags. One line per
event: `log: <tag> [<msg>] k=v ... [at <loc>]`; under --format=jsonl
{"log":"<tag>","level":L,...,"text":"<the text line>"}.
Level-1 (flow) tags, `--log=*:1` for all:
  vc.phase    start phase=<p> / end phase=<p> time=<s> rss-mb vm-mb
              peak-rss-mb + sizes (progress: PROGRESS): lower
              ops-before ops-after; encode nodes-made sides guarantees
              (its start: run=<n>, 2+ after a fallback or retry);
              simplify, solver-term nodes-made; ackermann on arrays pairs
              nodes-made; solve (time only); replay status checked
              mismatches validated. nodes-made = Expr nodes made so far in
              this run (freed ones included; not the DAG size).
  lower.pass  pass=<arg> on=<op> program=@<name> ops-before ops-after
              time, per pass run
              (failed: msg `failed`)
  vc.solve    backend result time nodes-made, per solver call of the
              verdict
MLIR's pass-manager options apply to the lowering: --mlir-print-ir-after-all,
--mlir-print-ir-after-change, --mlir-timing, --mlir-pass-statistics;
--mlir-print-ir-module-scope needs --mlir-disable-threading. --mlir-timing
(stderr, at exit) also times sea-vc's phases (those of vc.phase), the
lowering's passes nested under `lower`.

REACH (--reach[=checks|blocks]): the VC without the exit requirement and
without the ban on sea.unreachable blocks; sea-split-at-checks gives each
target a block right before it (no check site in it but its first op), and
the query of a target is check-sat-assuming that block's guard (an assume
before the target holds, one after it does not count). Not with --smt2,
--vcgen-only, --sink-assumes, --ptr-companion=assume|check. A model that
breaks a promise of the stride rule (--ack-stride) reruns every query
without it (warning vc.ack-stride-reach-retry; a counterexample does
not rerun). The records are printed after the
last query (--log=vc.reach:2 shows each as it is answered). Ids: file:line:col of the op (a block: of its first
located op), call sites appended with @ (inlined-at), a position in the
.mlir file by its basename, `unlocated#<k>` without a position, `#<n>` on a
repeat; stable for one input and options. With --check-align /
--check-ptr-index the merged assert of the promises is a target too.
Under --seam each model also runs on the input program with its accesses
checked (as for a counterexample): a run that leaves an object before the
target is replay=memory-error (status 4); inb=undetermined: that run read
a nondet memory cell and decided nothing. Witness headers say which
program they replay on (lowered or input).
Block ids: --reach also tags every block of the input (sea.block_ids =
["<n>"] on its terminator; the passes keep them: merged blocks hold both
lists, a split tail is <last>.s<k>, a new block <last>.<role><k>, an edge
block <a>><b>); R_T keeps them, and --smt2 on a program with them ends the
query with `; sea.block-ids <guard> <id>,...` lines (query-diff's Skolem
hints). A reachable block without ids: warning vc.block-ids-missing.
Targets are those of the lowered program: a site the lowering removed (an
assume of true, the code after an assume of false) is not listed; the
folded assume of false is the sea.unreachable at its location.
Reach sites: --reach tags every sea.assume / sea.assert of the input
before any pass (sea.reach_site = its position in program order; an input
that has the attribute keeps its tags; a tag two checks share is error
vc.reach-site). A target whose op carries one reports site=<k>: the
input check it is (kept), or was (the sea.unreachable of a folded assume;
the sea.assume sea-merge-asserts makes of an assert, reached once the
assert holds). Checks the lowering made have none. Two lowerings of one
input match targets by site (utils/cover-diff.py). With --reach-failures
the failure of a tagged assert is a target too: a reach-site marker (op=sea.print
of=sea.assert.fail site=<k>) in a block of its own, reached iff an
execution reaches the assert with its condition false
(sea-split-assert-failures; for a merged assert, sea-merge-asserts'
landing block). A check of the
constant true also has cond=true [next=<k>]: k is the site of the next
target in its block, reached iff it is. Canonicalize (--lower) erases
such a check; with --reach-keep-sites its marker (op=sea.print
of=<op>) has cond=true (an input assert that folded to true); markers of
jobs that drop the asserts (--check-inb, ...) have none.
  reach.config: kind=checks|blocks solver=incremental|separate rlimit=<n>
                splits=<n> model-runs=0|1 order=program|deepest
                [query=0] [corpus=<n> fuzz=<n>]
  reach: <id> reachable|unreachable|unknown op=<sea.assume|sea.assert|
         sea.unreachable|block> [reason=cfg|rlimit|timeout|guard-free|
         no-query|...]
         [replay=reached|mismatch|memory-error|not-reached|error]
         [inb=undetermined]
         [mismatches=<n>] [witness=<file>] time=<s> at=<loc>
         [site=<k> [cond=true [next=<k>]]]
                                  (one per target, in program order;
                                  reason=cfg: no path from the entry;
                                  replay=reached: the model's run reaches
                                  the target, its values agree up to it)
  reach: <id> reachable op=<op> via=model-run by=<id> [inb=undetermined]
         [witness=<file>] time=0.000 at=<loc> [site=<k>]
                                  (no query: the replay of the model of
                                  target by= reached it; witness: that
                                  model's run)
  reach.summary: targets=<n> reachable=<n> unreachable=<n> unknown=<n>
                 queries=<n> time=<s> [model-runs=<n>]
MODEL RUNS (--reach-model-runs, default on): a sat model's replay is an
execution; every target it reaches (about to execute the op) whose query
is still to come is reachable via=model-run, under --seam only if the
input program's run on the model reaches it inside every object (as for
the model's own target). The cross-check stays: a clean run that reaches
a target the solver answers unreachable is vc.reach-inconsistent.
--reach-order=deepest (default) queries in reverse program order, so a
deep target's model passes the targets before it; =program: in order.
CONCRETE FIRST (--reach-corpus=<dir|file,...>, --reach-fuzz=<N>): before any
query the corpus files run, in order, then N fuzz trials (sea-run --fuzz
mutations), on the program the targets are on (after the lowering and the
splits), with the reach replays' interpreter options (sites by number:
a nondet: line whose callee= is not the site's callee is warned
interp.input-callee-mismatch, its value still used); the queries of the
rest use a fresh solver each (--reach-incremental=false) unless
--reach-incremental is given. A run that is about
to execute a target's op reached it (its prefix is an execution with every
earlier assume holding; what it does later does not matter):
  reach: <id> reachable op=<op> via=run by=seed:<file>|trial:<n>
         [inb=undetermined] [witness=<file>] time=0.000 at=<loc> [site=<k>]
                                  (no query; by: the first run that reached
                                  it; witness: that corpus file, or with
                                  --reach-witness the trial's inputs)
  reach.runs: decided=<n> model-run=<n> solver=<n> cfg=<n> unknown=<n>
              trials=<n> seeds=<n> inb-violated=<n> time=<s>
                                  (after reach.summary; inb-violated: under
                                  --seam, reached only by runs that leave an
                                  object first, or leave one and reach the
                                  target by a location other ops share:
                                  left to the solver)
  The deciding runs' assumption uses are in the assume.* uses= lines.
R_T (--reach-programs=<dir>; then exit, no query): per target T, the program
the targets are on with every sea.assert dropped, T's block split before T
and branching to `sea.assert false {sea.reach_target = "<id>"}; sea.halt`,
every other sea.halt a sea.unreachable, unreachable blocks erased: BMC
form when the input is (a target no path reaches: no assert, no halt left,
statically safe). sea-vc on R_T: sat iff T reachable; T's witness fails
R_T's assert in sea-run. Ids on R_T: its assert has T's id (the
sea.reach_target attribute); R_T's other targets are numbered on R_T (#n,
unlocated#k, and the sea.unreachable of each replaced halt is a target).
R_T of a --lower --seam run keeps symbolic-length
memset / memmove: run sea-vc --seam on it.
  reach.program: <id> op=<op> file=<dir>/reach-<k>.mlir at=<loc> [site=<k>]
  reach.programs: <n> dir=<dir>
  The seam.premises / assume.* lines are the assumptions the answers rest on, as
  for a verdict; the reach runs use the safety replays' interpreter options
  (--addr0-is-null, --memhavoc-null), and after reach.summary
  assume.addr0-is-null: uses=<n> / assume.memhavoc-null-noop: uses=<n>
  count their steps that rested on them. An unreachable check site is vacuity or dead
  code; a reachable one has satisfiable preconditions (on the premises
  under --seam). Errors: vc.reach-replay-mismatch, vc.reach-replay-not-reached,
  vc.reach-inconsistent (a replay that reached its own target, agrees
  with the model and stays in its objects reaches a target the VC answers
  unreachable): bugs, status 2; warning vc.reach-replay-memory-error.
  Status: 0 every target decided and every reachable one replayed to it;
  3 some unknown; 4 a replay stops at a memory-safety error before its
  target (the answer rests on the premises); 2 a bug as above; 1 error. Not a
  safety verdict.

SPLIT (--split=<sel,...>, --split-leaves=<sel,...>, --split-auto,
--split-candidates; docs/design/Split.md): Shannon cofactoring of the VC,
as experiment and debugging infrastructure (which case of a timeout is
hard). A target is
fixed when the encoding defines it, before SeaM rewrites its uses; each part
is VC[t := value] /\ condition, answered by the usual run (lowering once;
encoding, SeaM, Ackermann, solver, replay per part). --split: an i1 value
(2 parts: 1, 0) or a block guard (true, false). --split-leaves: an address
or an integer (iN, N > 1) whose term is an ite tree (an address: or
ptr-from-bits of one): one part per distinct leaf, condition = the
disjunction of its path conditions (a path-merged column index: one part
per column). Selectors: the VC
name (%x, nd.<site>, ^bb3; names of the lowered program as
--print-lowered=<file> writes it; sea-opt numbers values differently) or
@<file>:<line>[:<col>] (the one op result or block argument of the kind with
a file position, its own or an inlined call site, on that line (and column),
by kind preference: --split-leaves takes address op results, else address
block arguments, else integer op results, else integer block arguments;
--split takes i1 op results, else i1 block arguments; only the first
non-empty class may be ambiguous; an ambiguous one lists every match:
name, op, type, col=; one that finds nothing lists the results of other
types on the line and the nearest lines with results of the kind). Several targets nest (one level per target, in
encoding order, under the cases before it; enumerated depth-first, one run
per part; a part whose levels differ from its plan is vc.split-unstable).
--split-auto (--seam): a solverless pick run ranks the ite-valued addresses
by the open alias questions (IS_OVERLAP of the normalized query) whose
pointers contain the address's term or one of its leaves without an object
(ties: more leaves first; a heuristic: one unknown leaf behind several ites
counts for each), prints the top 5 as split.candidate lines, splits on the
leaves of the first with >= 2 leaves (none: warning vc.split-auto-none,
one unsplit part). --split-check (default on): per level, z3 (rlimit
--split-check-rlimit) proves the case conditions exhaustive and the chosen
case exact (condition => term = value, on the solver's terms: pointers by
address (pointer identity holds by construction and is checked
structurally)); failed: exit 5, vc.split-check-failed; unknown: warning
vc.split-check-unknown. --split-max-parts (64, untuned): more parts is an
error (vc.split-max-parts), no verdict; raise it for nested levels or wide
leaf sets (each part is one encoding and one solver run). --split-max-paths (1024): paths of an ite
tree. --split-stop-on-sat. --split-smt2=<prefix>: <prefix>.part<N>.smt2
per part (with --vcgen-only: nothing solved). Not with --smt2, --reach,
--mem=lambda. Under --seam a split turns on --seam-stats (the per-part
counters). A level with one case (warning vc.split-trivial), a target the
encoding never meets (vc.split-unmet).
Lines: every part prints its usual output between
  split.part-start: <N>
  split.check: level=<i> target=<name> cases=<n> exhaustive=ok|failed|unknown exact=...
  split.smt2: <path>
  split.part-result: sat|unsat|unknown|none   (a part's answer; no result: line)
  split.part: <N> choice=<name>=<case>#<k>/<n>[,...] result=... vc-time=
    solve-time= dag= alias-open= alias-open-pairs= alias-open-memop= rows=
    ack-reads= ack-pairs= ack-constraints= check=ok|unknown|off
  (<case>: 1|0, true|false, leaf:<obj> or leaf:unknown(<op>) (address),
  leaf:<numeral, unsigned> or leaf:term(<op>) (integer), with /paths=<n>; dag: nodes of the solver's query; rows: the row.* counters'
  sum)
then
  split.verdict: <v> parts= unsat= sat= unknown= none= hardest-part=
    hardest-solve-time= check-unknown= check=on|off leaf-structural=
    [stopped=first-sat]
    (check-unknown: levels whose exhaustive or exact check was unknown or
    unexpressible, summed over the parts: > 0 means the construction is not
    fully checked; check=off: --split-check=false; leaf-structural: --split-leaves
    levels whose chosen value was checked structurally)
  split.unknown-part: <N>:<choice>   (each unknown part)
  result: <v>     sat if a part is sat (replayed), unsat if every part is,
                  none under --vcgen-only, else unknown
--split-auto adds split.auto: open-aliases= candidates= vc-time=,
split.candidate: name= leaves= open-aliases= loc=, split.auto-pick: <name>.
--split-candidates (--seam; not with a split, --smt2, --reach, --mem=lambda;
--split-max-paths applies): the pick run of --split-auto, listed; no split,
no solver; then result: none. Start here when the names are unknown (a
--seam run that ends unknown with open alias questions prints
`hint: split: open-aliases=<n>; ...` pointing here, also with
open-aliases=0 ackermann-constraints=<m> when Ackermann constraints are
left). An ite tree with more
paths than --split-max-paths is listed with leaves=0 (warning
vc.split-max-paths).
  split.candidates: open-aliases= leaves-candidates= bool-candidates=
    bool-listed= bool-dropped= bool-values= reads= same-object-open=
    memop-open= vc-time=
    (bool-values: i1 values and guards recorded; bool-candidates: those
    behind an open question or in a read index, one per term;
    bool-dropped: cut by --split-candidates-max; reads: array reads (select,
    index not a numeral) of the query at the solver boundary, the reads the
    Ackermann lowering pairs; open-aliases: IS_OVERLAP questions only;
    same-object-open: one-object questions reduced to an offset compare and
    left open, memop-open: open in-tests of memset / memmove / memhavoc
    reads; neither is attributed. --seam-stats' seam.alias.open.all =
    open-aliases + same-object-open; seam.alias.open-memop.all = memop-open)
  split.leaves-candidate: name= leaves= unknown-leaves= open-aliases=
    direct= own= reads= loc=     every ite-valued address, in
    --split-auto's order (with no open question at all: by reads, then
    leaves); name is a --split-leaves selector. reads: array reads whose
    index holds its term. unknown-leaves: leaves
    without an object; open-aliases as split.candidate; direct: questions
    holding the term itself, not only an unknown leaf of it; own: questions
    no other candidate is behind (own < open-aliases: the count is shared,
    e.g. one unknown leaf behind several ites)
  split.bool-candidate: name= target=value|guard open-aliases= addrs=
    reads= cond-reads= covers= same= loc=
    an i1 value or block guard (name: a --split selector) in an ite
    condition of a question's pointers, of the term of an address candidate
    behind it, or of the index of an array read; open-aliases: those
    questions; addrs: address candidates with it in an ite condition;
    reads: array reads with it in an ite condition of the index (anywhere
    in the condition); cond-reads: of those, reads with an ite whose
    condition is it; covers: other candidates in its Boolean structure (an
    and covers its compares); same: other values with the same term, listed
    with the one with the most uses that reach a select or branch
    condition or an address, through and / or / xor / i1 selects / i1
    block arguments (a split replaces that op's value only: uses of a
    same= value keep the term).
    Ranked by open-aliases; ties: addrs, then encoding order; among
    open-aliases=0: reads, cond-reads, covers, addrs, encoding order. Only
    those behind a question or in a read index; at most
    --split-candidates-max (20; 0: all). A guard's loc is its first op's.
  split.assumed-candidate: name= assumed=1|0 branches= selects= loc=
    an i1 value an assume fixes (to assumed) that still guards branches /
    selects (vc.assumed-branches; name: a --split selector); a split on it
    keeps the assumed case in one part. Program order, not ranked.
  split.arith-candidates: arith-nodes= int-values= candidates= listed=
    dropped=
    (arith-nodes: bvmul / bvudiv / bvsdiv / bvurem / bvsrem / bvsmod and
    the multiplication overflow predicates of the query at the solver
    boundary; int-values: integer values (iN, N > 1) whose term is an ite
    tree; candidates: those and the i1 values / guards controlling at least
    one node; dropped: cut by --split-candidates-max)
  split.arith-candidate: name= target=int|value|guard arith= mul= div=
    direct= feeds= cases= same= loc=
    a value controlling arithmetic: an int (a --split-leaves selector)
    counts a node with, in an operand, its term or an ite whose condition's
    atoms are all atoms of its tree's conditions (the normalization folds
    a compare of the term into its conditions); an i1 value or guard (a
    --split selector) counts a node with it in an ite condition of an
    operand. mul / div: of arith, products (and overflow predicates) /
    quotients and remainders; direct: (int) nodes with the term itself in
    an operand; feeds: (int) other int values whose term holds this one's;
    cases: leaves (int; 0 with warning vc.split-max-paths: more than
    --split-max-paths) or 2; same: other values with the same term (ints
    too), as split.bool-candidate. Ranked by
    arith, then ints first, then feeds, then direct, then cases, then
    encoding order (untuned); at most --split-candidates-max. Values that
    share the paths of a merge share the count (over-attribution).
  All rankings are heuristics (cheap counts, not a measure of hardness);
  reads is for queries whose residue is Ackermann pairs, not open alias
  questions; arith for queries whose cost is products or quotients by
  path-merged values.

OUTPUT FORMATS (--format=text|jsonl; default text, the lines above):
jsonl: every stdout line is one JSON object
  {"kind":"<kind>", <fields>..., "text":"<the text line(s)>"}
`text` is the text format's rendering, so `jq -r .text` gives the text
output (timings aside). Integers are JSON numbers when below 2^53, else
decimal strings; field order is stable. Diagnostics stay on stderr as text
(no diag records). --agent prints this guide as text whatever --format.
Objects: one id in every record, the print notation (stack.1, heap.3,
global.g): object.id, print.object.id, and obj in print / print.mem /
memread / mismatch; join on it. Addresses (base, addr) are numbers.
Kinds and fields:
  stat          key, value (a number when the text is one), plus one field
                per k=v of the line: every `key: value [k=v ...]` line
                that is not below (vc-time, seam.*, vc.ackermann-*,
                seam.premises: value=assumed accesses= conditions=,
                seam.out-of-object: accesses= object= ..., seam-check:
                firings= ..., vc.ptr-companion: loads= ...); a field named
                kind/text/value twice gets a `_` suffix. BRUNCH_STAT lines
                are stat records with "brunch":true
  line          text only: a line not of the form `key: ...`
  program       name
  object        id (<seg>), symbol (the VC constant obj.<seg> of the text's
                name=), order, objkind, base, size, align
  result        value: sat|unsat|unknown|none, [reason] (unknown only:
                replay-impossible, a sat the interpreter cannot replay)
  check-inb     (--check-inb) checks, static, left, zero_length
  check-inb.solver solver, reason (default | --solver | --z3-<option> | no
                yices in this build), ro_arrays (uf | array),
                ro_arrays_reason (default | --ro-arrays | --z3-logic)
  check-inb.split folded (checks the optimize stages removed before the
                split), parts, trivial (folded to true in their own
                optimize: not run), to_solve
  check-inb.ptr-meta addr (off | check), checked, unchecked,
                aligned_ptr_writes, [root, int_writes, partial_ptr_writes,
                intact, unwritten_loads] (--ptr-meta-addr=check, or
                unchecked queries with --ptr-meta-root=zero)
  check-inb-dir path (a kept job directory: --check-inb-dir,
                --check-inb-keep, --vcgen-only)
  check-inb.manifest path, parts (--check-inb --vcgen-only: the parts and
                manifest.json written, none run; result: none)
  check-inb.part part, id, at, result, status, time, [solve_time],
                [fail_at], [error] (a failed part: its error kind, `-`
                without one); one per part, as it ends
  check-inb.part-error part, message (a failed part's first error line)
  check-inb.parts total, unsat, sat, unknown, other, skipped, premise,
                median_time, max_time, solve_time (summed over the parts),
                time
  check-inb.part-diags one field per diagnostic kind of the parts' stderr:
                the number of parts that reported it
  check-inb.discharges premises (`a-inb a-sep a-null[ a-nowrap]` or `none`;
                a-nowrap only when every object is below 2^(w-1) units),
                under (the assumptions the result rests on: the parts'
                assume.* names in effect but the discharged premises,
                addr0-is-null (the job's placement), the job's *-assume
                warning kinds, memhavoc-null-noop when a check passed for
                null or a memhavoc was guarded for it, ptr-meta-intact /
                ptr-int-copy-inb when a check rests on the loaded
                pointer metadata; comma-separated, or `none`)
  split-part-start part
  split-part    part, choice, result, vc_time, solve_time, dag, alias_open,
                alias_open_pairs, alias_open_memop, rows, ack_reads,
                ack_pairs, ack_constraints, check
  split-verdict result, parts, unsat, sat, unknown, none, hardest_part,
                hardest_solve_time, check_unknown, check (on|off),
                leaf_structural, [stopped]
  split-candidate name, loc, leaves, open_aliases
  arith-total   ops, attributed, unattributed, locations, shared
  arith-op      op, width, operands, count, unattributed, [conds, conds_max]
  arith-loc     op, width, operands, count, [conds_max], loc [loc_inlined]
                [loc_name] (--arith-stats)
  split-candidates open_aliases, leaves_candidates, bool_candidates,
                bool_listed, bool_dropped, bool_values, reads,
                same_object_open, memop_open, vc_time
  split-leaves-candidate name, loc, leaves, unknown_leaves, open_aliases,
                direct, own, reads
  split-bool-candidate name, loc, target (value|guard), open_aliases, addrs,
                reads, cond_reads, covers, same (names, comma-separated;
                - for none)
  split-assumed-candidate name, loc, assumed, branches, selects
  split-arith-candidates arith_nodes, int_values, candidates, listed,
                dropped
  split-arith-candidate name, loc, target (int|value|guard), arith, mul,
                div, direct, feeds, cases, same
  ite-values    value_kind (the text's kind=), values, over_guards, sites,
                listed, dropped, leaves_max, capped
  ite-site      value_kind, values, leaves, conds, guard_atoms, capped, name,
                loc
  ite-loads     loads, dynamic, ite, ite_index, from_bits, symbolic, sites,
                listed, dropped
  ite-load-site addr_kind (the text's kind=), loads, loc
  hint          topic (split), open_aliases, ackermann_constraints (only
                with open_aliases 0), option (--split-candidates)
  nondet        site, [ctx] (a string, `[3,0]`), callee, width, value
  memread       site, [ctx], addr, width, value, [obj + off] (the object id and
                the cell's offset in it; text obj=&<obj>[<off>])
  replay        status, [at] [at_inlined] [at_name] (assert-at), [loc]
                (at:), [op] [op_inlined] [op_name] (assert-op), [path]
                (array, most recent first) [path_inlined], [message];
                one record
                for the `replay:` / `at:` / `message:` lines (text has
                several lines)
  validate      checked, mismatches, dontcare
  premise       status (failed), name, [size, room] (null: not found), at
                [at_inlined] [at_name] (premise.failed), [part] (--check-inb)
  reach         id, status, op, [via, by], [reason], [replay], [inb],
                [mismatches], [witness], time, [at] [at_inlined] [at_name],
                [site] (--reach; reach.config, reach.summary and reach.runs are
                stat records)
  reach.program id, op, file, [at] [at_inlined] [at_name], [site]
                (--reach-programs; reach.programs is a stat record)
  mismatch      def (`<op> <loc>`), type, interp, model (null: none),
                [obj + off] (an address: the object it points into)
  no-clobber-violated  loc (the load's or memmove's file:line:col)
  unroll-cuts   (--unroll-check-cuts) status (unreachable, reached,
                unknown, error), cuts, reached, [folded] (--reach: cuts
                erased with their dead blocks, no target; unreachable),
                [incomplete] (unknown, error: a later round stopped the
                check); after the
                unroll-bound-reached records; the jobs' ledger lines
                before them (the last round's; none under --reach):
                stat records, key unroll-cuts.<key> (text
                unroll-cuts.<line>)
  unroll-bound-reached  head, ctx (a reachable cut; one per cut)
  summary-cex   value (unconfirmed), loops (--summarize-loops: a confirmed
                sat of a summarized program; then result: unknown, status 10)
  replay-original  (--replay-original) status, at, match, nondets, cells,
                defaulted, unmapped, [box_all_false],
                [earlier_version_loads], [earlier_version_memmoves],
                [earlier_version_is_modified], [assert_ctx], [expected,
                got, message] (not a match); skipped: status `skipped`,
                reason; one record for the `replay.original:` lines
  smt2          (--smt2) the query in text (its header, the query, its
                `; sea.block-ids` lines); the statistics follow as records on stdout (text
                mode: stderr)
  terms         (--terms) the query as a term file in text; the statistics
                follow as records on stdout (text mode: stderr)
  print         path (scope.tag[.leaf|[i]]), [scope], [at], [at_inlined],
                [at_name], [depth] (tree),
                and the value: type (iN|ptr|addr), integers fmt + value
                (signed for fmt s), pointers obj + off [+ state
                end|oob|freed], addresses addr [+ obj/off with provenance,
                else near/near_off for a `~obj[off]` hint], repr (the
                value's text: `100 : si64`, `&heap.3[0]`); error
                (dangling|stale|pointer-bytes|not-a-pointer) + ref,
                unknown (`?`), default (model default) when they apply
  print.mem     (hexdump header) path, obj + lo + hi (or addr_lo/addr_hi
                without provenance), bytes (hex, 00 where unknown),
                unknown / default: [[lo,hi),...] byte ranges, repr
  print.mem.row path, row (one hexdump row as text)
  print.scope   (--print=tree) path, tag, depth
  print.object  id, objkind, size, [label], [at], [at_inlined],
                [at_name], [base], [freed]
  print.note    message
  print.truncated count
jq one-liners:
  sea-vc p.mlir --format=jsonl | jq -r 'select(.kind=="result").value'
  ... | jq -c 'select(.kind=="replay") | {status, at, path}'
  ... | jq -r 'select(.kind=="print") | [.path, .repr] | @tsv'
  ... | jq 'select(.kind=="stat" and (.key|startswith("seam.rule."))) | {(.key): .value}'
  ... | jq -s 'map(select(.kind=="stat" and .brunch|not)) | map({(.key): .value}) | add'

BRUNCH STATS (--brunch-stats): also prints `BRUNCH_STAT <key> <value>` lines
(one token values; brunch collects them into a CSV, utils/bench.py too): result,
vc-time, solve-time, status (the exit status; not for status 1 before the
verdict), seam.premises (assumed|off) with seam.premises-accesses /
seam.premises-conditions, the assume.* lines split the same way
(assume.a-sep-seam, assume.a-sep-drop-fresh-memhavoc,
assume.memset-bound-count / -bound, assume.symbolic-size-bound-allocs /
-room, assume.unroll-bound-cuts / -bound, assume.addr0-is-null vc with
assume.addr0-is-null-null-uses), vc.goal-constant true with
vc.goal-constant-cause folded|no-assert (decided before the solver),
with --ack-relax vc.ack-relax-stop /
-rounds / -kept / -conflicts,
and with --seam-stats every seam.* counter and time (also vc.*-time). With
--smt2 they go to stderr with the other statistics. Existing output unchanged.

STATUS CODES: 5 (--seam-check) a rule firing is invalid: a rewriting bug,
or premise-false: a firing whose SeaM premise is false on every execution
(a provenance the rules got wrong, an access out of its object, which the
A-INB job --check-inb finds, or a firing on a dead path); the verdict is
not to be trusted (takes precedence over 0, 2, 3, 4; not
over 1). 0 unsat (with vc.goal-constant: true, decided before the
solver (folds or no reachable assertion), not by it), or
sat confirmed by replay (the replayed run fails an
assertion; with --ptr-companion=check, whose property is A-PTRINT and not
the assertions, a split pointer load fails its guard: seam.ptrint-violated
or seam.ptrint-unstored, whatever the run's status); 1 error (bad input, form,
unsupported op, replay impossible: a memory update without inplace, which
the warning vc.update-not-inplace names on every run, result: unknown with
jsonl reason replay-impossible); 2 sat but replay disagrees with the
model (a value differs, or the run shows no failure of the property:
vc.replay-no-failure): a bug in the VC or the interpreter, or a load of an earlier memory
version whose cell was clobbered (the in-place interpreter sees the new
value, the VC the old one); also 2 when the model of the Ackermann lowering
is not a function on an array (vc.ackermann-inconsistent), except (--ack-own,
--ack-arm) when every such pair is one the ownership drop (or ARM's premise
classes: across bases, size 0) dropped and the replay fails
the assertion with mismatches=0: then 0, warning
vc.ack-own-collision-excused; 3 unknown (also --timeout, --mem-limit);
4 (--seam) sat that does not replay
because the program leaves an object with the model's inputs: A-INB does not
hold (A-SEP or A-NULL may: the check is of bounds, not of separation, so a
run that only leaves into a gap is reported here as well, though it keeps
A-NULL, and A-SEP unless another provenance reaches the same cell), the
answer is
inconclusive, the program has a memory-safety error
(`seam.inb-violation: <message>`, `seam.inb-violation-at: <loc>`; the
abstract program is run with the model's nondet values, and only a run that
reads no nondet memory cell is the model's execution: otherwise
`seam.inb-violation: undetermined (...)` and the replay's own status);
with --replay-original also: the original program's run went past a
memory-safety violation and did not fail the same assertion
(vc.replay-original-memory-error); with --ack-stride also: the model
puts reads whose constraint the stride rule dropped at one index, and
the replayed run does not confirm the answer and breaks a GEP promise at
an access, any access of the run (vc.ack-stride-promise-broken: the
answer is that run; remove the promise and check again for a
counterexample that keeps it; also when replay: no-clobber-violated is
printed; as for A-INB, such a run can hide a VC bug). 6 (--replay-original) sat confirmed on
the lowered program, but the original program on the same inputs does not
fail the same assertion (vc.replay-original-mismatch): the lowering changed
what the program does, a bug in a pass, or a program whose behavior depends
on placement (a pointer compare across objects). 4 also (--narrow-offsets)
when the replay fails and a narrowed read's index differs from its narrowed
index in the model (seam.narrow-inb-violation, vc.narrow-inb-spurious): a
run that executes that load leaves its object. 7 (--narrow-check) a
narrowed read index whose obligation is not proven (narrow-check-unknown /
-unexpressible lines, vc.narrow-check-unproven): the narrowing is not
discharged (takes precedence over 0 and 3). 4 also
(--symbolic-size=assert) when the replayed run fails a premise assert, not
the property (premise.failed, vc.premise-failed): an allocation's size
exceeds its room; inconclusive, before --replay-original (the input
program has no premise assert). Under --check-inb a part that fails one
makes the job's status 4, its premise.failed line on the job's output.
9 (--unroll-check-cuts) the query (--check-inb: every part) is unsat
within the bound, or (--reach) a cut target is reachable, and some cut
is reachable: one unroll-bound-reached: head=<id> ctx=[...] per cut
(result: unknown; the bound was reached, not a bug; a path to the cut may
still be blocked by an assume after it). The cut query's status 3 is 3
when no cut was reached before it, else 9 with incomplete=unknown; its
other failures (1, 2, 4, ...) are the run's, in any round (error
unroll.cut-check).
8 --max-nodes / --max-rss exceeded (budget: hit, after result: unknown;
the run stops there, also in a split or --reach; never after the solver's
answer).
10 (--summarize-loops, or a program sea-summarize-loops made, or one with
a site at a context with *) sat of the summarized program, confirmed on
it, but no run of the original: it reads the fresh values at [*], fails
a summary obligation, or fails elsewhere (not classified yet)
(summary-cex: unconfirmed; result: unknown).
Split (--split*): the status of the verdict (0 sat or unsat, 3
unknown); a part's status 1, 2, 4, 5 or 6 stops the split with that status; 5 also for
a failed --split-check.
)";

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
  errs() << "sea-vc: " << msg << "\n";
  return 1;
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
    // the same list on the copy: the k-th target is T
    std::vector<sea::ReachTarget> ts = sea::collectReachTargets(p, reachKind);
    if (ts.size() != targets.size() || ts[k].id != t.id)
      return fail("--reach-programs: the targets of a copy of the program "
                  "differ (a bug)");
    if (failed(sea::buildReachTargetProgram(p, ts[k].op, t.id)))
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
  // --config files: their options first, then the command line's
  BumpPtrAllocator configAlloc;
  StringSaver configSaver(configAlloc);
  SmallVector<const char *> args;
  std::vector<std::string> configsLoaded;
  if (!expandConfigs(argc, argv, configSaver, configAlloc, args, configsLoaded))
    return 1;
  sea::setVersionPrinter("sea-vc", printSolverVersions);
  cl::ParseCommandLineOptions(args.size(), args.data(),
                              "Verify a sea program with a VC\n");
  if (!diagKindPrefix.empty())
    sea::diag::setKindPrefix(diagKindPrefix);
  for (const std::string &kv :
       llvm::concat<std::string>(yicesParams, yicesConfig)) {
    auto [k, v] = StringRef(kv).split('=');
    if (k.empty() || v.empty()) {
      errs() << "sea-vc: --yices-param / --yices-config wants key=value, "
                "got '"
             << kv << "'\n";
      return 1;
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
      errs() << "sea-vc: --z3-param wants key=value, got '" << kv << "'\n";
      return 1;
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
  if (agent) {
    sea::printAgentGuide(outs(), agentGuide, argv[0]);
    return 0;
  }
  sea::out::Emitter emitter(outs(), outFormat);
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
      !yicesConfig.empty() || !yicesLogic.empty())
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
  const bool reach = reachKind != sea::ReachKind::Off;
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
                       .Default(0);
    if (p == "sea-drop-fresh-memhavoc")
      return fail("--lower-disable: sea-drop-fresh-memhavoc is a semantics "
                  "decision, not an optimization: it decides that a "
                  "memhavoc of a fresh object is no modification (tracking), "
                  "so the lowering without it means something else");
    if (!bit)
      return fail("--lower-disable: '" + p +
                  "' is not one of sccp, cse, canonicalize, assume-fold, "
                  "prune-edges");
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
  if (expandMemMoveOpt && !lower)
    return fail("--expand-memmove needs --lower");
  if (boxAllExpandOpt.getNumOccurrences() && !lower)
    return fail("--box-all-expand needs --lower");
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
    memWatch.emplace(logMem, mo,
                     [&memWatch](sea::MemWatch::Budget b, uint64_t limit,
                                 const sea::MemWatch::Census &c) {
                       budgetHit(b, limit, c);
                     });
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
  }

  MLIRContext context;
  // remarks (sea-widen-memory's report) are printed only when asked for; the
  // other diagnostics go to the default handler
  if (widenMemoryReport)
    context.getDiagEngine().registerHandler([](Diagnostic &d) {
      if (d.getSeverity() != DiagnosticSeverity::Remark)
        return failure();
      errs() << "remark: " << d.getLocation() << ": " << d.str() << "\n";
      return success();
    });
  context.getOrLoadDialect<sea::SeaDialect>();
  context.getOrLoadDialect<sea::imp::SeaImpDialect>();
  OwningOpRef<ModuleOp> module = sea::parseInputFile(inputFilename, &context);
  if (!module)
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
  // --summarize-loops: summarized loops first, before the loops file and
  // the unrolling see them (docs/design/PureLoops.md); refused ones stay
  if (summarizeLoopsOpt) {
    if (!lower)
      return fail("--summarize-loops needs --lower (the summarized program "
                  "is lowered like any other)");
    // jobs whose sat or part answers mean something else, or that rerun
    // the original: not yet with summaries
    if (replayOriginalOpt || checkInb || reachKind != sea::ReachKind::Off)
      return fail("--summarize-loops is not supported with "
                  "--replay-original, --check-inb or --reach (a "
                  "counterexample of the summarized program reads fresh "
                  "values the original does not have)");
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
      if (checkAlign || checkPtrIndex) {
        with = checkAlign ? "--check-align" : "--check-ptr-index";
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
      if (reachKind == sea::ReachKind::Blocks) {
        with = "--reach=blocks";
        why = "a target is the top of a block, and the lowering merges a "
              "cut into a block with other ops; --reach (=checks) has "
              "every cut as a target";
      }
      if (reachKind != sea::ReachKind::Off && reachFoldFacts) {
        with = "--reach-fold-facts";
        why = "sea-prune-edges turns the edge into a cut into an assume (a "
              "cut reaches no assert), so a reachable cut would leave the "
              "targets";
      }
      if (reachKind != sea::ReachKind::Off && !reachPrograms.empty()) {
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
    if (unrollCheckCuts && reachKind != sea::ReachKind::Off) {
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
            name == "check-ptr-index" ||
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
  if ((!seamPremises || seamOutOfObject.getNumOccurrences() || !seamRowExpand ||
       !seamRowGroup || !seamShadowIndex || !seamCancelNeg ||
       !seamShadowKeyIn || !seamShadowKeyCopy || seamCheckInbPremise ||
       !seamLayout || !seamArm || !seamPruneSize0 || seamWide ||
       seamWideIteOpen || !seamLeafSplit || seamLeafSplitPartial ||
       seamPullIndex || seamOffsetLeaves.getNumOccurrences() ||
       seamResolveIteNodes || seamPullConcat ||
       seamCongruence.getNumOccurrences() ||
       ptrCompanion != CompanionMode::Off || !seamStoreMap || !seamSimplify) &&
      !seam)
    return fail("--seam-premises, --seam-out-of-object, --seam-row-expand, "
                "--seam-row-group, --seam-shadow-index, --seam-cancel-neg, "
                "--seam-shadow-key-in, --seam-shadow-key-copy, "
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
  // --check-inb: instrument, split, and run each part as a job of its own
  if (checkInb) {
    if (!program)
      return fail(programName.empty()
                      ? "no sea.program in input"
                      : "no program named '" + programName + "'");
    if (!lower || !seam || ackermannize != AckMode::Off) {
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
    if (checkAlign || checkPtrIndex || reachKind != sea::ReachKind::Off ||
        rangeFoldOpt == sea::RangeFoldMode::Check ||
        ptrCompanion == CompanionMode::Check) {
      sea::diag::error("vc.check-jobs",
                       "--check-inb is a job of its own: not with "
                       "--check-align, --check-ptr-index, --reach, "
                       "--range-fold=check or --ptr-companion=check");
      return 1;
    }
    if (!sea::isAbstract(program)) {
      sea::diag::error("vc.check-inb-config",
                       "--check-inb needs an abstract program (pointers "
                       "with their objects)",
                       program.getLoc());
      return 1;
    }
    sea::checkinb::JobOptions jo;
    jo.self = llvm::sys::fs::getMainExecutable(
        argv[0], reinterpret_cast<void *>(&printSolverVersions));
    jo.dir = checkInbDir;
    jo.staticDischarge = checkInbStatic;
    jo.memhavocNullNoop = memhavocNull == MemhavocNull::Noop;
    jo.maxSeconds = checkInbMaxTime;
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
        sea::diag::error("check-inb.unsupported", "--check-inb: " + bad);
        return 1;
      }
#ifdef WITH_YICES2
      constexpr bool haveYices = true;
#else
      constexpr bool haveYices = false;
#endif
      std::vector<std::string> ignored;
      std::string defaultsError;
      if (!sea::checkinb::partDefaults(jo.partArgs, haveYices, jo.solverName,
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
    jo.lower.abstract = true;
    // the parts' solver, not the job's: Yices gets the mul overflow
    // expansion
    jo.lower.nativeMulOverflow = jo.solverName != "yices";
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
    jo.keep = checkInbKeep;
    // --vcgen-only: the parts and the manifest, no part run
    jo.prepareOnly = vcgenOnly;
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
    if (unrollCheckCuts) {
      jo.cutQuery = [&](sea::ProgramOp p) -> LogicalResult {
        OwningOpRef<ModuleOp> q = ModuleOp::create(p.getLoc());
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
    const int jrc = sea::checkinb::runJob(*module, program, jo, *gOut);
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
  // --reach: every block gets its stable id too (kBlockIdsAttr; the passes
  // keep them): R_T keeps them, and its --smt2 query names the ids of each
  // block guard, from which utils/query-diff.py builds Skolem hints
  if (reach)
    sea::tagBlockIds(*module);
  // --reach-keep-sites: read by the canonicalizer (kKeepReachSitesAttr)
  for (auto p : module->getOps<sea::ProgramOp>()) {
    if (reachKeepSites)
      p->setAttr(sea::kKeepReachSitesAttr, UnitAttr::get(&context));
    if (reachFailures)
      p->setAttr(sea::kReachFailuresAttr, UnitAttr::get(&context));
  }
  OwningOpRef<ModuleOp> abstractModule;
  if (seam && seamPremises && abstract && lower)
    abstractModule = module->clone();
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
      (checkAlign || checkPtrIndex)) {
    sea::diag::error("vc.check-jobs",
                     "--range-fold=check is a job of its own (each check "
                     "job drops the program's asserts): run one at a time");
    return 1;
  }
  if (checkAlign && checkPtrIndex) {
    sea::diag::error("vc.check-jobs",
                     "--check-align and --check-ptr-index are separate jobs "
                     "(each drops the program's asserts): run one at a time");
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
        boxAllExpandOpt, widenMemoryPerClass, /*expandByteFills=*/!seam,
        ptrMetaAddrOpt, ptrMetaRootOpt, boxSetKeep);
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
  if (reach) {
    // --reach-failures: the failure of each tagged assert, a target of
    // its own (a block with its reach-site marker; the program means the
    // same)
    if (reachFailures) {
      PassManager pm(&context, sea::ProgramOp::getOperationName());
      pm.addPass(sea::createSplitAssertFailuresPass());
      if (failed(configurePM(pm)) || failed(pm.run(program)))
        return 1;
    }
    reachTargets = sea::collectReachTargets(program, reachKind);
    if (!reachPrograms.empty())
      return writeReachPrograms(*module, program, reachTargets);
    PassManager pm(&context, sea::ProgramOp::getOperationName());
    pm.addPass(sea::createSplitAtChecksPass(reachKind == sea::ReachKind::Blocks,
                                            &reachSplits));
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
    ropts.lowered = lower;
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
    if (failed(sea::resolveSplitTargets(program, splitBool,
                                        sea::SplitTarget::Kind::Bool,
                                        splitTargets, error)) ||
        failed(sea::resolveSplitTargets(program, splitLeaves,
                                        sea::SplitTarget::Kind::Leaves,
                                        splitTargets, error))) {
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
  bool splitPickRun = false;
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
  // One run of the VC and the solver. Returns kRetryWithoutPremises when an
  // access leaves its object statically and --seam-out-of-object=fallback.
  constexpr int kRetryWithoutPremises = -1;
  // --reach: a model that breaks a GEP promise the stride rule relied on
  // reruns every query without the rule (a counterexample does not: it is
  // an answer, PtrIndex.md section 5)
  constexpr int kRetryWithoutStride = -2;
  // a sat answer under A-PTRINT: rerun with the exact companion (the
  // counterexample may rest on the premise)
  constexpr int kRetryExactCompanion = -3;
  // --replay-original: the confirmed counterexample of the lowered program,
  // run on the input program as it was before any pass (sea::replayOriginal).
  // It must fail the same assertion (its own location, stopLocOf): else the
  // lowering changed what the program does on these inputs (exit 6). A run
  // that went past a memory-safety violation (deferred) and fails elsewhere
  // has an error placement defines and the abstract program does not: exit 4.
  auto replayOnOriginal = [&](sea::solver::Model &replayModel,
                              sea::SeaOpSem &sem, sea::OpSemContext &ctx,
                              const sea::RunResult &lowRun,
                              bool ptrIntCheck) -> int {
    const char *skip = nullptr;
    if (!lower && !sinkAssumes)
      skip = "no lowering: the same program";
    else if (checkAlign || checkPtrIndex)
      skip = "a check job: its assertions are not the program's";
    else if (ptrIntCheck)
      skip = "--ptr-companion=check: the property is A-PTRINT";
    if (skip) {
      sea::out::Record rec("replay-original");
      rec.str("status", "skipped").str("reason", skip);
      rec.text = std::string("replay.original: skipped (") + skip + ")";
      gOut->emit(rec);
      gOut->flush();
      return 0;
    }
    sea::ProgramOp orig;
    for (auto p : originalModule->getOps<sea::ProgramOp>())
      if (p.getSymName() == program.getSymName())
        orig = p;
    if (!orig) {
      sea::diag::error("vc.replay-original-impossible",
                       "no program named '" + program.getSymName().str() +
                           "' in the input");
      return 1;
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
    const char *matchText = match          ? "yes"
                            : undetermined ? "undetermined"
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
    if (match)
      return 0;
    if (undetermined) {
      sea::diag::warn("vc.replay-original-undetermined",
                      Twine("sat, but the replay on the original program "
                            "decides nothing: ") +
                          undetermined +
                          (o.run.message.empty() ? "" : ": " + o.run.message));
      return 0;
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
      return 4;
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
    return 6;
  };
  CompanionMode companionMode = ptrCompanion;
  bool strideOn = ackStride;
  unsigned vcRuns = 0; // vc.phase run=
  auto runVc = [&](bool inb, bool mayRetry, const char *note) -> int {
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
    sem.setPtrCompanion(companionMode != CompanionMode::Off,
                        companionMode == CompanionMode::Assume,
                        companionMode == CompanionMode::Check);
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
      /// \p final also the time of the final simplification
      void report(sea::stats::Report &r, StringRef prefix, bool final) const {
        r.line((prefix + "writes").str()).value(writes);
        r.line((prefix + "simplify.memory").str()).value(memory);
        r.line((prefix + "simplify.scalar").str()).value(scalar);
        r.line((prefix + "simplify.skipped").str()).value(skipped);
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
    if (splitPickRun) {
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
      return 1;
    lap("encode");
    if (splitRun) {
      if (!splitRun->failure().empty()) {
        sea::diag::error(splitRun->unstable() ? "vc.split-unstable"
                                              : "vc.split-target",
                         "cannot split: " + splitRun->failure());
        return 1;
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
    if (failed(sea::verifyUniqueNames(query, clash))) {
      sea::diag::error("vc.ptr-erase-name-clash",
                       "two distinct VC constants are both named '" + clash +
                           "' (after the pointer sort is erased they would "
                           "be one constant)");
      return 1;
    }
    lap("mkquery");
    sem.setTrailContext("query");
    query = sem.simplify(query);
    lap("simplify-query");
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
    if (!splitOn && !splitPickRun && !reach && sem.seamRewriter())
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
          if (splitPickRun)
            ++splitSameObjectOpen;
        }
        if (expr::isOpX<expr::IS_OVERLAP>(n) && sem.seamRewriter()) {
          ++aliasOpen[aliasKind(expr::Expr(n->arg(0)), expr::Expr(n->arg(2)),
                                aliasOpenPairs)];
          ++aliasOpen["all"];
          if (splitPickRun)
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
    if (splitPickRun) {
      census->attribute(sem, openOverlaps, splitMaxPaths);
      // --split-candidates: the array reads of the query at the solver
      // boundary (Ackermann pairs their indices), by the candidates in
      // their indices
      if (splitCandidatesOpt) {
        expr::Expr solverQuery = sem.solverTerm(query);
        if (!solverQuery)
          return 1; // vc.memop-term-at-boundary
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
      return 0;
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
          return 1;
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
          return 2;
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
        return 1; // vc.memop-term-at-boundary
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
      return 1;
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
      if (failed(sea::writeFileAtomic(ackDumpPairs, body, "vc.ack-dump-pairs",
                                      "--ack-dump-pairs")))
        return 1;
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
        if (failed(sea::writeFileAtomic(trailPath, body, "vc.model-trail-out",
                                        "--model-trail-out")))
          return 1;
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
      if (mayRetry)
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
      if (mayRetry)
        return kRetryWithoutPremises;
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
        return 5;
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
        return 1;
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
        return 1;
      }
    }
    // no solver knows the pointer sort: every boundary erases it first;
    // checked again here (after the lowerings that rebuild the query)
    if (ptrSortLeft(query))
      return 1;
    // add reports (through sea::diag) a query the backend cannot encode
    if (solver && !solver->add(query))
      return 1;
    // --split-smt2: the part's query (the solver's SMT-LIB), also without a
    // solver of the verdict (--vcgen-only)
    if (!splitSmt2.empty()) {
      std::unique_ptr<sea::solver::Solver> printer;
      sea::solver::Solver *ps = solver.get();
      if (!ps) {
        printer = makeSolver();
        if (!printer || !printer->add(query))
          return 1;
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
        return 1;
      printStats(
          [&](sea::stats::Report &r) { r.line("split.smt2").value(path); });
    }
    // the SeaM counters: with --smt2 stdout is the query, so they go to stderr
    auto seamReport = [&](sea::stats::Report &r) {
      r.line("vc-time").seconds(vcSeconds);
      if (lambdaMem)
        lstats.report(r, "lambda.", lambdaFinalSimplify);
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
          sea::stats::Line &l = r.line("seam.premises").value("off").text(note);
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
      if (!expr::arena::writeExprTerms(ts, efac, {ps.front()}, true, terr,
                                       &tw)) {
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
        return 1;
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
      return 0;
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
      return 0;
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
      return 0;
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
            return kRetryWithoutStride;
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
        use(wm ? static_cast<sea::solver::Model &>(*wm) : solved);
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
      ropts.lowered = lower;
      ropts.plantMismatch = reachPlant == "mismatch";
      ropts.query = reachQuery;
      ropts.addr0IsNull = addr0IsNull;
      ropts.memhavocNullNoop = memhavocNull == MemhavocNull::Noop;
      if (inb && abstractModule)
        for (auto p : abstractModule->getOps<sea::ProgramOp>())
          if (p.getSymName() == program.getSymName())
            ropts.abstractProgram = p;
      vout() << "reach.config: kind="
             << (reachKind == sea::ReachKind::Checks ? "checks" : "blocks")
             << " solver=" << (incremental ? "incremental" : "separate")
             << " rlimit=" << reachRlimit << " splits=" << reachSplits
             << " model-runs=" << (reachModelRuns ? 1 : 0) << " order="
             << (reachOrder == sea::ReachOrder::Deepest ? "deepest"
                                                        : "program");
      if (!reachQuery)
        vout() << " query=0";
      if (reachRuns)
        vout() << " corpus=" << reachRuns->seedTrials << " fuzz=" << reachFuzz;
      vout() << "\n";
      std::vector<std::string> reachVerdicts;
      if (unrollCheckCuts)
        ropts.verdicts = &reachVerdicts;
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
            &cutAnswer, *gOut));
      return rc;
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
        return 1;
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
              return 1;
          solver = std::move(last);
        }
        last.reset();
        if (!incremental && solveTimeout) {
          // the whole query, with what is left of the budget
          solver = makeSolver(/*limits=*/true, leftMs());
          if (!solver || !solver->add(query))
            return 1;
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
      if (!ackRelaxSmt2.empty() &&
          failed(sea::writeFileAtomic(
              ackRelaxSmt2,
              [&](llvm::raw_ostream &os) {
                solver->to_smt_lib(os, smt2Dialect);
                return success();
              },
              "vc.ack-relax-smt2", "--ack-relax-smt2")))
        return 1;
    } else {
      res = solver->check();
    }
    // an error the backend reported (diag::error): no verdict, the run
    // stops
    if (res == sea::solver::SolverResult::ERROR)
      return 1;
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
    if (res == sea::solver::SolverResult::UNSAT) {
      emitResult("unsat");
      sea::stats::Report r;
      if (sem.ptrIntChecking() && sem.companionChecked())
        r.line("seam.ptrint").value("holds");
      r.print(vout(), brunchStats);
      return 0;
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
      if (!timedOut && !memHit)
        sea::diag::warn("vc.unknown",
                        "the solver returned unknown" +
                            (why.empty() ? std::string() : " (" + why + ")"));
      return 3;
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
      return kRetryExactCompanion;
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
    auto settleSat = [&](int rc) -> int {
      emitResult(rc == 0 ? "sat" : "unknown");
      gOut->flush();
      return rc;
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
    sea::solver::Model &solvedModel =
        ackModel ? static_cast<sea::solver::Model &>(*ackModel) : model;
    // initial words: the byte arrays read back from the word arrays
    std::unique_ptr<expr::WordsModel> wordsModel;
    if (words && words->stats().chosen)
      wordsModel = std::make_unique<expr::WordsModel>(solvedModel, *words);
    sea::solver::Model &replayModel =
        wordsModel ? static_cast<sea::solver::Model &>(*wordsModel)
                   : solvedModel;
    Phase replayPhase("replay");
    if (memLimitPlantReplay && memLimit)
      memLimitHit();
    sea::ReplayResult replay =
        sea::replayAndValidate(program, replayModel, sem, ctx, addr0IsNull,
                               memhavocNull == MemhavocNull::Noop);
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
        return settleSat(4);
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
        return settleSat(4);
      }
    }
    if (replayFailed && inb && abstractModule) {
      sea::ProgramOp absProg;
      for (auto p : abstractModule->getOps<sea::ProgramOp>())
        if (p.getSymName() == program.getSymName())
          absProg = p;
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
        sea::diag::error(
            "vc.seam-inb-spurious",
            "sat, but the counterexample does not replay: the program "
            "accesses memory outside an object with these inputs, so A-INB "
            "does not hold, and the premises --seam assumes (A-SEP, A-NULL) "
            "may not; the answer is inconclusive and the program has a "
            "memory-safety error (a separate memory-safety check of the "
            "program discharges them; --seam-premises=0 drops them from the "
            "VC only, not from the lowering's dropped memhavocs, "
            "assume.a-sep)",
            abs.at ? std::optional<Location>(abs.at->getLoc()) : std::nullopt);
        return settleSat(4);
      }
      vout() << "seam.inb-violation: undetermined ("
             << sea::stringifyRunStatus(abs.status)
             << (abs.message.empty() ? "" : ": " + abs.message) << ")\n";
      gOut->flush();
    }
    // The interpreter could not run the program (e.g. memory updates that are
    // not in place): no counterexample, but no evidence of a VC bug either.
    if (replay.run.status == sea::RunStatus::Error) {
      gResultReason = "replay-impossible";
      sea::diag::error("vc.replay-impossible",
                       "sat, but the counterexample cannot be replayed: " +
                           replay.run.message,
                       replay.run.at
                           ? std::optional<Location>(replay.run.at->getLoc())
                           : std::nullopt);
      return settleSat(1);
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
      return settleSat(2);
    }
    if (ptrIntCheck && !claimSeen) {
      sea::diag::error("vc.replay-no-failure",
                       "sat under --ptr-companion=check, but no split pointer "
                       "load of the replayed run fails its A-PTRINT guard "
                       "(status: " +
                           sea::stringifyRunStatus(replay.run.status) +
                           "): a VC or interpreter bug" + strideNote);
      return settleSat(2);
    }
    if (!ptrIntCheck && replay.run.status != sea::RunStatus::AssertFailed) {
      sea::diag::error("vc.replay-no-failure",
                       "sat, but the replayed run does not fail the "
                       "assertion (status: " +
                           sea::stringifyRunStatus(replay.run.status) +
                           "): a VC or interpreter bug" + strideNote);
      return settleSat(2);
    }
    if (ackModel && ackModel->inconsistent() && !ownExcused)
      return settleSat(2);
    // a premise assert failed (kPremiseAttr; --symbolic-size=assert): the run
    // breaks a premise the answer would otherwise rest on, not the
    // property; inconclusive, as a sat that breaks a premise (status 4)
    if (Operation *pa = ptrIntCheck ? nullptr : replay.run.assertOp)
      if (auto premise = pa->getAttrOfType<StringAttr>(sea::kPremiseAttr)) {
        reportPremiseFailed(premise.getValue(), *pa, replay.run, replayModel,
                            sem, ctx);
        return settleSat(4);
      }
    if (originalModule)
      return settleSat(
          replayOnOriginal(replayModel, sem, ctx, replay.run, ptrIntCheck));
    return settleSat(0);
  };
  // one VC and solver run with its fallbacks (a part of a split, or the
  // whole query)
  // the opt-in fallback: a static out-of-object access reruns without the
  // premises
  const bool mayDropPremises =
      seam && seamPremises && seamOutOfObject == OutOfObject::Fallback;
  auto runOnce = [&]() -> int {
    int rc = runVc(seamPremises, mayDropPremises, "");
    if (rc == kRetryExactCompanion) {
      companionMode = CompanionMode::Exact;
      rc = runVc(seamPremises, mayDropPremises,
                 " (fallback: sat under A-PTRINT)");
    }
    if (rc == kRetryWithoutStride) {
      strideOn = false;
      rc = runVc(seamPremises, mayDropPremises,
                 " (fallback: the model breaks a GEP promise)");
      if (rc == kRetryExactCompanion) {
        companionMode = CompanionMode::Exact;
        rc = runVc(seamPremises, mayDropPremises,
                   " (fallback: sat under A-PTRINT)");
      }
    }
    // the opt-in fallback (--seam-out-of-object=fallback) keeps the stride
    // rule: its firings that rest on a premise (K, size-0 bases) are off
    // without the premises.
    if (rc == kRetryWithoutPremises) {
      // the lowering's drops still rest on A-SEP
      if (dropFreshInb)
        sea::diag::warn("vc.seam-fallback-conditional",
                        Twine("the run without the premises still rests on "
                              "A-SEP: the lowering dropped ") +
                            Twine(dropFreshInb) +
                            " memhavoc(s) that are no-ops only under A-SEP "
                            "(assume.a-sep), and an access of this program "
                            "leaves its object");
      rc = runVc(false, false, " (fallback: an access leaves its object)");
    }
    return rc;
  };
  int rc = 0;
  if (splitCandidatesOpt) {
    // --split-candidates: the pick run of --split-auto, listed; no split,
    // no solver
    rc = [&]() -> int {
      splitPickRun = true;
      int prc = runVc(seamPremises, false, "");
      splitPickRun = false;
      if (prc)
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
      return 0;
    }();
  } else if (!splitOn) {
    rc = runOnce();
  } else {
    rc = [&]() -> int {
      // --split-auto: the pick run, then the leaves of the top candidate
      if (splitAuto) {
        splitPickRun = true;
        int prc = runVc(seamPremises, false, "");
        splitPickRun = false;
        if (prc)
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
        // a fallback in one part (stride, companion) does not carry over
        const bool strideSaved = strideOn;
        const CompanionMode companionSaved = companionMode;
        int prc = runOnce();
        strideOn = strideSaved;
        companionMode = companionSaved;
        if (prc != 0 && prc != 3)
          return prc; // an error or a bug: stop
        const auto &lv = splitPart.levels;
        if (lv.size() < splitPrefix.size()) {
          sea::diag::error("vc.split-unstable",
                           "a part met fewer split levels than its planned "
                           "choices (the encoding is not deterministic)");
          return 1;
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
          return 1;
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
      return nSat || nUnknown == 0 ? 0 : 3;
    }();
  }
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
