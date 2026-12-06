// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- sea-run.cpp - run a sea program on concrete inputs -------*- C++ -*-===//
//
// Prints a line-oriented report on stdout:
//
//   program: @main
//   nondet: site=0 callee=nondet_u32 width=32 value=7 origin=input
//   status: assert-failed
//   at: loc("t.mlir":5:3)
//   steps: 9
//
// Exit code 0 when the run ended (halted, assert-failed, assume-blocked,
// step-limit), 4 on a memory-safety finding (memory-error, with
// --defer-memory-errors), 1 on an error.
//
//===----------------------------------------------------------------------===//

#include "sea/Dialect/Sea/SeaDialect.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Dialect/SeaImp/SeaImpDialect.h"
#include "sea/Interp/Fuzz.h"
#include "sea/Interp/Interpreter.h"
#include "sea/Interp/ParseInput.h"
#include "sea/Interp/ReachTargets.h"
#include "sea/Support/AgentGuide.h"
#include "sea/Support/Assume.h"
#include "sea/Support/Diag.h"
#include "sea/Support/Log.h"
#include "sea/Support/Output.h"
#include "sea/Support/Stats.h"
#include "sea/Support/Version.h"
#include "sea/Transforms/Passes.h"

#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/MLIRContext.h"
#include "mlir/Parser/Parser.h"
#include "mlir/Pass/PassManager.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/FormatVariadic.h"
#include "llvm/Support/InitLLVM.h"
#include "llvm/Support/JSON.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/raw_ostream.h"

#include <iostream>
#include <set>
#include <string>

using namespace mlir;
using namespace llvm;

static cl::opt<std::string>
    inputFilename(cl::Positional, cl::desc("<input .mlir>"), cl::init("-"));

static cl::opt<std::string>
    programName("program", cl::desc("Program to run (default: the only one)"),
                cl::value_desc("name"));

static cl::list<std::string>
    inputs("input",
           cl::desc("Value of a nondet site (<site>=<value>) or of a memory "
                    "cell (<site>@<addr>=<value>); the site may be a "
                    "callee (memory: a sea.mem.nondet name) that names "
                    "one site"),
           cl::value_desc("site[@addr]=value"));

static cl::opt<sea::InputSource::Missing> missing(
    "missing", cl::desc("What a nondet site without --input gets"),
    cl::init(sea::InputSource::Missing::Error),
    cl::values(clEnumValN(sea::InputSource::Missing::Error, "error",
                          "stop with an error (default)"),
               clEnumValN(sea::InputSource::Missing::Zero, "zero", "zero"),
               clEnumValN(sea::InputSource::Missing::Random, "random",
                          "a random value (see --seed)")));

static cl::opt<uint64_t>
    seed("seed", cl::desc("Seed for --missing=random and --fuzz"), cl::init(0));

static cl::opt<uint64_t> maxSteps("max-steps", cl::desc("Step limit"),
                                  cl::init(1'000'000));

// a test knob: the cap on distinct sets of broken ptr.index promises
// (RunOptions::maxPoisonSets), lowered to reach its Limit error cheaply
static cl::opt<uint64_t> maxPoisonSets(
    "max-poison-sets",
    cl::desc("Most distinct sets of broken ptr.index promises a run "
             "tracks (at most 65535; past it: a limit error)"),
    cl::init(65535), cl::Hidden);

static cl::opt<bool> trace("trace", cl::desc("Print every computed value"),
                           cl::init(false));

static cl::opt<sea::PrintMode> printMode(
    "print", cl::desc("Output of the program's print ops (sea.print*)"),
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
    cl::desc("Convert the program's prints first (docs/design/Print.md)"),
    cl::init(sea::PrintRefs::AsIs),
    cl::values(clEnumValN(sea::PrintRefs::AsIs, "asis", "as written (default)"),
               clEnumValN(sea::PrintRefs::Weak, "weak",
                          "by name (sea-print-weaken)"),
               clEnumValN(sea::PrintRefs::Strong, "strong",
                          "SSA operands (sea-print-strengthen)")));

static cl::opt<sea::out::Format>
    outFormat("format", cl::desc("Output format of stdout"),
              cl::init(sea::out::Format::Text),
              cl::values(clEnumValN(sea::out::Format::Text, "text",
                                    "`key: value` lines (default)"),
                         clEnumValN(sea::out::Format::Jsonl, "jsonl",
                                    "one JSON object per line (see --agent)")));

static cl::opt<std::string>
    inputFile("input-file",
              cl::desc("Read inputs from a corpus file (one --input "
                       "assignment, or nondet: / memread: line, per line)"),
              cl::value_desc("file"));

enum class InputMatch { Site, Callee };
static cl::opt<InputMatch> inputMatch(
    "input-match", cl::desc("How --input-file's nondet: lines name their site"),
    cl::init(InputMatch::Site),
    cl::values(clEnumValN(InputMatch::Site, "site",
                          "by site= (default; a callee= that differs from "
                          "the site's is warned)"),
               clEnumValN(InputMatch::Callee, "callee",
                          "by callee=, which must name one value site (a "
                          "saved run of another program; memread: lines "
                          "are an error)")));

static cl::opt<uint64_t>
    fuzzTrials("fuzz",
               cl::desc("Fuzz: run this many trials on generated inputs "
                        "(docs/reference/fuzzing.md)"),
               cl::value_desc("N"), cl::init(0));

static cl::opt<double> fuzzTime("fuzz-time",
                                cl::desc("Fuzz for at most this many seconds"),
                                cl::value_desc("S"), cl::init(0));

static cl::list<std::string>
    corpus("corpus",
           cl::desc("Seed entries for --fuzz: corpus files or "
                    "directories of them"),
           cl::value_desc("dir|file"), cl::CommaSeparated);

static cl::opt<std::string>
    fuzzOut("fuzz-out",
            cl::desc("Write failing and new-coverage inputs of --fuzz here"),
            cl::value_desc("dir"));

static cl::opt<double> fuzzProgress(
    "fuzz-progress",
    cl::desc("Fuzz: print a fuzz.progress line (cost and coverage so far) "
             "every S seconds (default 0: none)"),
    cl::value_desc("S"), cl::init(0));

static cl::opt<std::string> fuzzCoverageOut(
    "fuzz-coverage-out",
    cl::desc("Fuzz: write the covered block, edge, assume ids and path "
             "hashes to this file at the end"),
    cl::value_desc("file"));

static cl::opt<bool> fuzzCmp(
    "fuzz-cmp",
    cl::desc("Fuzz: comparison coverage: the operand distance buckets of "
             "each sea.icmp / sea.addr.cmp the trials evaluate, and the "
             "branch distance of the assumes that block trials (a measure; "
             "default on, --fuzz-cmp=false turns it off)"),
    cl::init(true));

static cl::opt<std::string> fuzzKeep(
    "fuzz-keep",
    cl::desc("Fuzz: why a trial joins the corpus, a list of blocks (a new "
             "block, edge or passed assume), cmp (a new comparison bucket; "
             "needs --fuzz-cmp), frontier (more assumes passed than any "
             "kept trial), all (default blocks)"),
    cl::value_desc("reason,..."), cl::init("blocks"));

static cl::opt<uint64_t> fuzzCorpusMax(
    "fuzz-corpus-max",
    cl::desc("Fuzz: at most this many corpus entries; a trial kept when the "
             "corpus is full is not added, and counted (default 0: no "
             "bound)"),
    cl::value_desc("N"), cl::init(0));

static cl::list<std::string> fuzzSync(
    "fuzz-sync",
    cl::desc("Fuzz: run the new-coverage files (cov-*.txt) of these "
             "directories (other processes' --fuzz-out) as trials, every "
             "--fuzz-sync-period seconds; not reproducible"),
    cl::value_desc("dir,..."), cl::CommaSeparated);

static cl::opt<double> fuzzSyncPeriod(
    "fuzz-sync-period",
    cl::desc("Fuzz: seconds between two reads of the --fuzz-sync "
             "directories (default 5, not tuned)"),
    cl::value_desc("S"), cl::init(5));

static cl::opt<bool> fuzzGates(
    "fuzz-gates",
    cl::desc("Fuzz: one fuzz.gate line per sea.assume / sea.unreachable: "
             "trials that passed it, that it blocked, the best branch "
             "distance (with --fuzz-cmp)"),
    cl::init(false));

static cl::opt<std::string> fuzzReachable(
    "fuzz-reachable",
    cl::desc("Fuzz: the output of `sea-vc --reach=blocks` on this program; "
             "report block coverage of the reachable blocks and name the "
             "uncovered ones"),
    cl::value_desc("file"));

static cl::opt<bool>
    fuzzDict("fuzz-dict",
             cl::desc("Fuzz with the dictionary of the program's constants "
                      "(default on)"),
             cl::init(true));

static cl::opt<double> fuzzDictShare(
    "fuzz-dict-share",
    cl::desc("Fuzz: the probability that a fresh value and that a mutation "
             "is a dictionary value (default: unset, the original mix: 1/2 "
             "of fresh values, 1/5 of mutations)"),
    cl::value_desc("P"));

static cl::opt<bool> fuzzRanges(
    "fuzz-ranges",
    cl::desc("Fuzz: draw the values of a site that an assume bounds from its "
             "range, biased to the ends (default on; false: the generator "
             "without ranges)"),
    cl::init(true));

static cl::opt<double> fuzzRangeShare(
    "fuzz-range-share",
    cl::desc("Fuzz: the probability that a trial uses range draws; the "
             "others use the generator without ranges (default 0.5; 1: "
             "every trial)"),
    cl::value_desc("P"), cl::init(0.5));

static cl::opt<sea::FuzzStrategy> fuzzStrategy(
    "fuzz-strategy",
    cl::desc("Fuzz: how a trial after the seeds gets its input"),
    cl::values(clEnumValN(sea::FuzzStrategy::Corpus, "corpus",
                          "a corpus entry with 1, 2, 4 or 8 values mutated "
                          "(default)"),
               clEnumValN(sea::FuzzStrategy::Mcmc, "mcmc",
                          "a Metropolis-style chain: one value of the current "
                          "input mutated, accepted by the cost (approach "
                          "level and branch distance)")),
    cl::init(sea::FuzzStrategy::Corpus));

static cl::opt<double> fuzzMcmcBeta(
    "fuzz-mcmc-beta",
    cl::desc("Fuzz, mcmc: a move that raises the cost by d is accepted with "
             "probability exp(-B * d) (default 1, not tuned)"),
    cl::value_desc("B"), cl::init(1));

static cl::opt<uint64_t> fuzzMcmcRestart(
    "fuzz-mcmc-restart",
    cl::desc("Fuzz, mcmc: restart the chain from a corpus entry after N "
             "moves without a new best cost (default 1000, not tuned; 0: "
             "never)"),
    cl::value_desc("N"), cl::init(1000));

static cl::opt<double> fuzzMcmcShare(
    "fuzz-mcmc-share",
    cl::desc("Fuzz, mcmc: the probability that a trial is a chain move; the "
             "others are corpus-strategy trials (default 1)"),
    cl::value_desc("P"), cl::init(1));

static cl::opt<bool> keepGoing("keep-going",
                               cl::desc("Fuzz past the first failure, "
                                        "counting failures"),
                               cl::init(false));

static cl::opt<bool> deferMemoryErrors(
    "defer-memory-errors",
    cl::desc("Go on past a memory-safety violation (null, out of bounds, "
             "freed, bad free); it is a finding (status memory-error, exit 4) "
             "only if the run then reaches the end or a failing assert, not "
             "if an assume blocks it"),
    cl::init(false));

static cl::opt<bool> addr0IsNull(
    "addr0-is-null",
    cl::desc("The named assumption addr0-is-null (default on): address 0 "
             "is the null pointer, so all-zero bytes loaded as a pointer are "
             "null, null's bytes loaded as an integer are 0, ptr.to_int of "
             "null is 0 (`assume.addr0-is-null: uses=<n>` when relied on); "
             "=false: those stop the run (false in some embedded and kernel "
             "environments)"),
    cl::init(true));

enum class MemhavocNull { Noop, Error };
static cl::opt<MemhavocNull> memhavocNull(
    "memhavoc-null",
    cl::desc("sea.memhavoc of the null pointer in an abstract program: "
             "noop (default; an open semantics decision, counted as "
             "`assume.memhavoc-null-noop: uses=<n>`, warning "
             "interp.memhavoc-null-noop) or error (a memory-safety error, "
             "as any access through null)"),
    cl::values(clEnumValN(MemhavocNull::Noop, "noop", "a no-op"),
               clEnumValN(MemhavocNull::Error, "error",
                          "a memory-safety error")),
    cl::init(MemhavocNull::Noop));

static cl::opt<bool> fuzzSites(
    "fuzz-sites",
    cl::desc("List the input sites (nondet values, memory sources) and exit"),
    cl::init(false));

static cl::opt<bool> fuzzServe(
    "fuzz-serve",
    cl::desc("Serve runs: read one JSON request per line on stdin, write one "
             "JSON response per line (docs/reference/fuzzing.md)"),
    cl::init(false));

static cl::opt<sea::ReachKind> reachTargets(
    "reach-targets",
    cl::desc("Report which reach targets (sea-vc --reach's targets and ids) "
             "the run, or the --fuzz trials, reached: the top of the op, every "
             "earlier assume holding"),
    cl::init(sea::ReachKind::Off), cl::ValueOptional,
    cl::values(clEnumValN(sea::ReachKind::Off, "off", "none (default)"),
               clEnumValN(sea::ReachKind::Checks, "checks",
                          "every sea.assume, sea.assert and sea.unreachable "
                          "(--reach-targets alone)"),
               clEnumValN(sea::ReachKind::Checks, "", ""),
               clEnumValN(sea::ReachKind::Blocks, "blocks", "every block")));

static cl::opt<std::string> reachWitness(
    "reach-witness",
    cl::desc("With --fuzz --reach-targets: write the inputs of the trial that "
             "first reached each target to <dir>/reach-<k>.txt (not for a "
             "target a --corpus file reached: that file is its witness)"),
    cl::value_desc("dir"));

static cl::opt<bool> agent("agent",
                           cl::desc("Print a terse guide for agents and exit"),
                           cl::init(false));

static const char *const agentGuide = R"(sea-run agent guide (plain, terse)

WHAT: concrete interpreter for one sea.program. It is the golden semantics
of the sea dialect: values are computed by sea's op table (SMT-LIB
bit-vector semantics), so its answer is the reference for what a program
does on given nondet values.

WHY BEAT MANUAL: evaluating bit-vector ops by hand gets the edge cases
wrong (division by zero, srem sign, shifts >= width, wrap-around at the
width). Tracing block arguments through a CFG by hand is slow. Run it.

TYPICAL:
  sea-run p.mlir --input=0=5,1=-1           # nondet site 0 := 5, site 1 := -1
  sea-run p.mlir --input=2@16=7             # cell 16 of the memory at site 2 := 7
  sea-run p.mlir --missing=zero             # unlisted sites read 0
  sea-run p.mlir --format=jsonl             # one JSON object per line (jq)
  sea-run p.mlir --missing=random --seed=7  # unlisted sites random, reproducible
  sea-run p.mlir --trace                    # also print every computed value
  sea-run p.mlir --print=tree --print-locs  # the program's prints, indented
  sea-run p.mlir --print-refs=strong        # resolve weak prints to operands
  sea-run m.mlir --program=main             # pick one of several programs
  sea-run p.mlir --input-file=f.txt         # inputs from a corpus file
  sea-run p.mlir --input=pick=1             # by callee (one site of that name)
  sea-run p.mlir --input-file=run.txt --input-match=callee  # another program's run
  sea-run p.mlir --fuzz=10000 --seed=1 --fuzz-out=out   # fuzz (see FUZZING)
  sea-run p.mlir --defer-memory-errors      # classify memory errors (DEFERRED)
  sea-run p.mlir --fuzz-sites               # list the input sites and exit
  sea-run p.mlir --fuzz-serve < reqs.jsonl  # runs on given inputs (see SERVE)
  sea-run p.mlir --fuzz=10000 --keep-going --corpus=w --reach-targets \
      --reach-witness=w2                    # reach coverage (see REACH)

INPUTS: a module with sea.program ops (seaimp ops: error run.seaimp; run
sea-opt --sea-lower-seaimp first). Loops run with the context of each
site: the iteration indices of its enclosing loops (WTO components),
outermost first, as sea-unroll names its copies (`[7] ctx [3, 0]`); a
site has one value per (site, context). An irreducible CFG (which
sea-unroll refuses) runs without contexts: one value per site, no ctx=.
docs/design/Unroll.md. A sea.loop (docs/design/PureLoops.md) runs its
body per iteration: a site in iteration n of a loop in context c reads
(site, c+[n]); a memory input must be the current version of its chain
(else error interp.loop-input-version); a loop that never exits stops at
--max-steps (step-limit, a cut-off, not a verdict).
--input values are decimal, negative decimal, or 0x-hex, and must fit
the nondet's width (a negative v means
2^w + v). The key is the site number in `sea.nondet "<callee>" [<site>]`,
or a callee that names exactly one value site (a cell key: a
sea.mem.nondet name of one memory site), in --input and in --input-file
lines (`pick=3`, `m@5=1`); a key of decimal digits is always a site
number; an unknown or ambiguous name is an error listing the sites or
names. --input-file's `nondet:` lines (a saved run) match by site=; one
whose callee= is not that site's callee is warned
interp.input-callee-mismatch (a run of another program; the value is still
used). --input-match=callee matches them by callee= instead (one value
site per callee; memread: lines are an error then; two sites of the run
onto one site here are an error);
<site>@[<i>,<j>,...] gives a site in one context only (wins over
<site>, which holds in every context; `[]` is the empty context, and
`<site>@[]` holds there only; an entry `*` is the summary context of a
summarized sea.loop, `<site>@[*]`, docs/design/PureLoops.md D6); a site
given twice in --input, in
--input-file or between them is an error;
for a memory cell, <site>@<addr> with the site of `sea.mem.nondet` or
`sea.memhavoc` (the cell's initial or havocked value), or
<site>@<object>+<offset> for abstract memories (objects are named as in the
segment map: stack.<site>, heap.<site>, global.<name>; in a context
stack.<site>.<i>.<j>), and <site>@[<ctx>]@<addr> for a cell of a memory
made in one context. Cells are asked
lazily, only when read; --missing applies to them too.

ABSTRACT PROGRAMS (!sea.ptr) run directly: pointers are (object, offset);
null, freed and out-of-bounds accesses, double free and a free of a
pointer that is not a heap object's start (memory safety) stop the run with
an error (--defer-memory-errors: see DEFERRED); ptr.to_int, ptr.from_int of
non-zero, and reading a pointer cell as an integer stop it too (no
addresses before placement: limits, never deferred), except for null under
addr0-is-null (default on: address 0 is null; zero bytes read as a pointer
are null, null's bytes read as an integer are 0, ptr.to_int of null is 0).
A sea.memhavoc of the null pointer (offset 0) is a no-op by default (an open
semantics decision: counted, warned interp.memhavoc-null-noop;
--memhavoc-null=error makes it a memory-safety error).

DEFERRED (--defer-memory-errors; docs/reference/fuzzing.md): a run may
reach a memory-safety violation and later an assume that blocks it
(late assumptions: unified assumes, prophecy variables): infeasible, not a
bug. With the flag the run records the first violation, counts them, and
goes on: a load reads 0 (a pointer load: null), a store / memset / memmove
/ memhavoc with a violation does nothing, a bad free does nothing. These
substitutes pick one continuation and only decide whether a later assume
holds. Assumed: past the first violation any behaviour is allowed; a
finding = the violation is reached on an exact prefix and some continuation
reaches the end (blocked may hide a finding; none is made up). Not a VC
counterexample with array semantics past it: an out-of-bounds store is
dropped here, sea-vc's arrays read it back. At the end: assume-blocked (infeasible),
with `deferred:`; reaching sea.halt or a failing sea.assert: status
memory-error at the first violation (a failing assert after it is not
reported separately: its condition may depend on the substitutes), exit 4;
step-limit / error: not classified, with `deferred:`. Layout errors and
limits are never deferred.

MEMORY: executed in place. Every memory update must be marked `inplace`
and consume the current version of its chain, else status: error.
Loads, memmove sources and is_modified may read earlier versions: they
see the current contents (a Mem-SSA no-clobber claim, Memory.md), with the
warnings interp.load-earlier-version, interp.memmove-earlier-version,
interp.is-modified-earlier-version.
Word layouts (`!sea.mem<..., iC, aligned|unaligned>`): a cell is k bytes;
an input cell is keyed by its start byte. aligned: an access off a word
boundary, or to an object aligned below k, is an error; unaligned: an
access overlapping a cell that starts elsewhere is an error (accesses must
match), in any order: every cell touched counts (inputs, stores, the
mem.const fill, each cell of a memhavoc). Range-op lengths must be whole
cells.

CLAIMS OVER AN INDEX BOX: `sea.box.all` (docs/design/BoxAll.md) is
evaluated at every index of its box (unsigned, upper bound exclusive; an
empty box is 1), each body op one step: a box too large to run ends at the
step limit. The lowered program (sea-vc) checks one arbitrary index
instead (nondet `box.all.<tag>.<d>`); both are runnable.
`sea.box.set` (docs/design/BoxSet.md) runs its body once per written cell,
t = 0 .. min(n, 2^(w-a)) - 1 (the clamp), each body op one step; a data
memory's run is checked whole first, as memset (nothing when n = 0), at
most 2^20 cells; a shadow memory's is not checked.

OUTPUT (stdout, one `key: value` per line, stable order):
  program: @<name>
  nondet: site=<n> [ctx=[i,j]] callee=<f> width=<w> value=<unsigned> origin=input|zero|random
  memread: site=<n> [ctx=[i,j]] addr=<a> width=<w> value=<unsigned> origin=...
    (ctx: the context of a site in a loop, or of an unrolled copy)
          [obj=&<o>[<off>]]                (each cell read from a source;
                                           obj: the placed object holding a
                                           concrete address)
  value: <op> <loc> : <type> = <unsigned>  (only with --trace; block
                                           arguments print as block-arg;
                                           an abstract pointer prints its
                                           token, &heap.3[8]; an address
                                           its number and ptr=<token>)
  print: <scope>.<tag> = <value>          (the program's print ops, in
                                           execution order; see PRINTS)
  print.object: <obj> kind=<k> size=<n> [label=..] [at=..]
                [inlined-at=..] [at_name=..] [base=..]
  print.note: <unmatched sea.print.end>
  print.truncated: <records dropped by --print-limit>
  status: halted|assert-failed|assume-blocked|step-limit|memory-error|error
  at: <loc of the op that ended the run>   (a failing assert: the
                                    original assert of a sea-merge-asserts
                                    program, its whole MLIR location)
  assert-at: <where>                (assert-failed; see LOCATIONS: where
                                    the failing condition is computed. A
                                    computed condition: its defining op,
                                    or through a chain of sea.and the first
                                    false conjunct's. A constant or
                                    block-argument condition (SeaHorn's one
                                    `assert false`): the last executed op
                                    before the assert with a file location
                                    (a branch, or the condition; source
                                    locations over named ones over .mlir
                                    positions; print ops never), which
                                    names the C check that failed. Only
                                    the program can name the reach site
                                    of an `assert false`: an exporter
                                    that leaves the error branch and the
                                    assert unlocated leaves the last op
                                    before them, maybe inside an inlined
                                    callee)
  assert-op: <where>                (assert-failed; see LOCATIONS: the
                                    sea.assert's own; the original one
                                    under sea-merge-asserts)
  assert-ctx: [i,j]                 (assert-failed in a loop: the iteration
                                    context of the failing assert, outermost
                                    loop first, like ctx= of a site read;
                                    no line outside loops)
  assert-path: <loc> <- <loc> ...   (assert-failed: up to 5 distinct
                                    locations of executed branches, most
                                    recent first; each <loc> is
                                    <file:line:col>[ inlined-at=..], see
                                    LOCATIONS. In a program with source
                                    locations only those: a sea.cond_br
                                    without one shows its condition's,
                                    else that of the last op before it
                                    in its block; else, like an
                                    unlocated sea.br, it is left out)
  box-all-false: index=(<k>[, <k>]) [op=<where>]   (assert-failed, a
                                    sea.box.all of the run was 0: the first
                                    such op and its first false index, row
                                    major; docs/design/BoxAll.md)
  reached: halted|assert-failed at=<where>
                                    (memory-error: the op that made the
                                    violation reachable; at: is the
                                    violation)
  message: <why, for error and memory-error>
  deferred: <n> kind=null|out-of-bounds|use-after-free|double-free|bad-free
            at=<where>              (--defer-memory-errors, a run that went
                                    past n violations: the first one)
  steps: <ops executed>             (print ops are not counted)
  interp.shadow-outside: <n>        (n > 0: accesses of pointer-indexed
                                    shadow memories with a cell outside its
                                    object; no error: a shadow access is no
                                    program access)
  assume.addr0-is-null: uses=<n>    (n > 0: steps that rested on the
                                    assumption that address 0 is null: zero
                                    bytes loaded as a pointer, null's bytes
                                    loaded as an integer, ptr.to_int of null;
                                    --addr0-is-null=false: they stop the run)
  assume.memhavoc-null-noop: uses=<n>   (n > 0: memhavocs of the null
                                    pointer the run executed as no-ops, an
                                    open semantics decision;
                                    --memhavoc-null=error: a memory-safety
                                    error)
Values print as unsigned decimal. assume-blocked means the run is
infeasible (not a bug); assert-failed means the run reached a failing
sea.assert (a bug if the inputs are feasible).

PRINTS (docs/design/Print.md): sea.print "t" = "x" : i64 shows the value
named x (loc("x"), or nd.<site>) most recently defined on the run; none
prints `<dangling: x>`. sea.print "t" %x : i64 (strong) reads its operand.
sea.print.mem reads memory without affecting the run (an unread cell is
peeked: `??` when no --input gives it).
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
Pointers print as object + offset (&heap.3[8], `end`, `oob`, `freed`,
null), also after placement (provenance through address ops and memory);
an address without provenance is a number with a `~obj[off]` hint.
--print=lines|tree|off, --print-limit=N (default 1000), --print-locs
(at=<file:line:col> [inlined-at=..] [at_name=<name>] of each print op).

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

OUTPUT FORMATS (--format=text|jsonl; default text, the lines above):
jsonl: every stdout line is one JSON object
  {"kind":"<kind>", <fields>..., "text":"<the text line(s)>"}
`text` is the text format's rendering, so `jq -r .text` gives the text
output (timings aside). Integers are JSON numbers when below 2^53, else
decimal strings; field order is stable. Diagnostics stay on stderr as text
(no diag records). --agent prints this guide as text whatever --format.
Objects: one id in every record (stack.1, heap.3, global.g):
print.object.id, and obj in print / print.mem / memread; join on it.
Addresses (base, addr) are numbers.
Kinds and fields:
  program       name
  nondet        site, [ctx] (a string, `[3,0]`), callee, width, value, origin
  memread       site, [ctx], addr | obj + off (abstract memory: no address),
                width, value, origin, [obj + off] (a placed cell in an
                object; text obj=&<obj>[<off>])
  value         (--trace) def (op name | block-arg), loc, type, [value],
                [ptr] (the pointer token)
  status        status, [loc] (at:), [at] [at_inlined] [at_name]
                (assert-at), [op] [op_inlined] [op_name] (assert-op),
                [assert_ctx] (a string, `[3,0]`: assert-ctx),
                [path] (array) [path_inlined], [box_all_false]
                [box_all_op] [box_all_op_inlined] [box_all_op_name],
                [reached] [reached_at]
                [reached_at_inlined] [reached_at_name], [message],
                [deferred] [deferred_kind] [deferred_at]
                [deferred_at_inlined] [deferred_at_name]; one
                record for the status / at / assert-* / reached /
                message / deferred lines (text has several lines)
  reach         id, status (reached|not-reached), op, [by], [witness],
                [at] [at_inlined] [at_name] (--reach-targets;
                reach.summary is a stat record)
  stat          key, value: `steps`; the fuzz.* lines (key, value and
                their k=v fields; fuzz.blocked: sites and cond as
                strings)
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
  sea-run p.mlir --format=jsonl | jq -r 'select(.kind=="status").status'
  ... | jq -c 'select(.kind=="print") | {path, obj, off, value}'

FUZZING (docs/reference/fuzzing.md): --fuzz=N runs N trials in-process,
--fuzz-time=S at most S seconds (both: whichever ends first). A trial runs
the program on generated nondet values: a corpus entry (or none) mutated
per site and cell (fresh random, bit flip, +-1, 0/1/-1/min/max of the
width, dictionary); sites the entry does not set get random or dictionary
values. The dictionary is the program's integer constants used by
comparisons and arithmetic, +-1, sized to the site's width
(--fuzz-dict=false: none). Dictionary share: 1/2 of fresh values, 1/5 of
mutations; --fuzz-dict-share=P: P of both (the other mutations equally
likely). Ranges (--fuzz-ranges, default on; =false: the generator without
them, same trials as before for a seed): each trial picks, from the seeded
random stream, range draws with probability --fuzz-range-share=P (default
0.5; 1: every trial, 0: none, no draw for the pick at 0 or 1 or without a
range) or the generator without ranges. In a range trial, a sea.nondet site of <= 64 bits
bounded by an assume (ult sN K) -> [0,K-1], (ult (add sN M) K) ->
[-M, -M+K-1], (ule sN E), E a sum of sites and constants -> [0,E] per
trial, gets its fresh values and its fresh-random mutation from the range:
lo, hi, lo+r, hi-r (r < 64) with 1/6 each, uniform 2/6. The other
mutations may leave the range (the assume then blocks the run). A site has
one value per (site, context) and trial, as with --input (ranges are per
site, for every context). An input that reaches a new block, edge or passed sea.assume
joins the corpus (default --fuzz-keep=blocks; CORPUS). The fuzzer stops at the first failure: an assert
failure, or with --defer-memory-errors a memory-safety finding (status
memory-error) (--keep-going: counts them instead). A run that stops with
status: error is recorded per op and never stops it: a memory-safety
check (fuzz.memory-check; without --defer-memory-errors, so feasibility is
unknown) or a limit (fuzz.limit: an interpreter limit, unsupported op, an
access off a word of a word-layout memory; never a finding; warning
fuzz.limit once). A broken `align` promise is a warning,
interp.align-promise, not an error.
Same --seed and corpus = same run (--fuzz-time: best effort, the trial
count depends on speed; --fuzz-sync: not reproducible).
  --corpus=DIR|FILE,...  seed entries, run first, in order (directory:
                         its files by name)
  --fuzz-out=DIR         (new or empty) writes failure-<trial>.txt /
                         memory-check-<trial>.txt / limit-<trial>.txt
                         (the first trial of each failing / erring op)
                         and cov-<trial>.txt (new coverage; other keep
                         reasons: cov-cmp-, cov-frontier-<trial>.txt), as
                         corpus files, each written whole (temp + rename)
  --fuzz-progress=S      a fuzz.progress line every S seconds (default 0:
                         none), flushed: cost and coverage so far; if
                         blocks/edges/paths/assumes still grow, the run
                         is making progress
  --fuzz-coverage-out=F  writes the covered ids at the end: `block: <id>`,
                         `edge: <from> <to>` (from -1: the entry),
                         `assume: <id>`, `path: <hash>`, after a `totals:`
                         line (blocks-total, assumes-total, paths-capped);
                         ids as in SERVE (block: position in the program
                         body; assume: the fuzz.assume id), the same in
                         every process on the same program, so the files
                         of several runs join (utils/fuzz-par.py); then
                         `frontier: deepest=<n> sum=<n>`, one
                         `gate: <id> op=<op> passed=<n> blocked=<n>
                         [distance=<d>|-] [mcmc-moves=<n>
                         mcmc-improved=<n>]` per fuzz.assume id, and, unless
                         --fuzz-cmp=false, one `cmp: <id> pred=<p>
                         role=assume|branch|value counts=<7 counts>
                         at=<where>` per comparison (MODEL COVERAGE)
  --fuzz-cmp             comparison coverage and branch distances (MODEL
                         COVERAGE; default on: a measure; =false turns it off)
  --fuzz-keep=R,...      corpus feedback: blocks (default), cmp, frontier,
                         all (CORPUS)
  --fuzz-corpus-max=N    at most N corpus entries (default 0: no bound)
  --fuzz-sync=DIR,...    corpus sync with peers' --fuzz-out dirs (CORPUS)
  --fuzz-sync-period=S   seconds between two sync reads (default 5, not
                         tuned)
  --fuzz-gates           one fuzz.gate line per blocking op
  --fuzz-strategy=corpus|mcmc  how a trial after the seeds gets its input:
                         a mutated corpus entry (default) or a chain led
                         by a cost (MCMC)
  --fuzz-mcmc-beta=B, --fuzz-mcmc-restart=N, --fuzz-mcmc-share=P  (MCMC)
  --fuzz-reachable=F     F: `sea-vc --reach=blocks` output on the same
                         file; block coverage of the reachable blocks
  --input-file=F         replays one corpus file (also without --fuzz)
Cost and paths: trials are a poor cost unit (a trial an early assume
blocks is cheap); steps (ops executed, over all trials) are the cost.
A path is the sequence of blocks a trial entered, whatever ended it, kept
as a 64-bit hash (collisions possible: a lower bound); counted, not corpus
feedback. A program with loops has unboundedly many: at most 2^20 are
counted (paths-capped).
Corpus file: one assignment per line, `<site>=<v>`, `<site>@<addr>=<v>`,
`<site>@<object>+<offset>=<v>` (the --input syntax), or a `nondet:` /
`memread:` line of a sea-run or sea-vc output (site, addr, value fields);
`#` comments and blank lines are skipped, other `key: ...` lines (the rest
of a saved run) are skipped and counted. A saved run is a seed.
Output of --fuzz: the first failure as a plain run on its input
(the lines of OUTPUT; what --input-file=<its file> [--defer-memory-errors]
prints; the fuzzer checks the replay ends the same way), then stat lines:
  fuzz.progress: <elapsed s> trials=<n> steps=<n> blocks=<n> edges=<n>
                 paths=<n> assumes=<n> failures=<n> frontier=<n>
                 [cmp-buckets=<n>] corpus=<n> [cost=<c>|-]
                                 (--fuzz-progress, during the run, before
                                 the lines below; failures: failing trials
                                 so far; frontier, cmp-buckets: MODEL
                                 COVERAGE, cmp-buckets unless --fuzz-cmp=false;
                                 cost: the chain's, MCMC)
  fuzz.failure: <runs> trial=<first> [file=<path>] at=<where> time=<s>
                                 (per failing sea.assert; time: of the
                                 first, since the trials started)
  fuzz.memory-safety: <runs> trial=<first> [file=<path>] op=<op>
                      [site=<n>] at=<where> time=<s>
  fuzz.memory-safety-message: <message of the first>
                                 (--defer-memory-errors: per op with a
                                 memory-safety finding)
  fuzz.memory-check: <runs> trial=<first> [file=<path>] op=<op> [site=<n>]
                     at=<where> time=<s>
  fuzz.memory-check-message: <message of the first>
                                 (per op that stopped a run at a
                                 memory-safety check; site: the op's site,
                                 if it has one)
  fuzz.limit: <runs> trial=<first> [file=<path>] op=<op> [site=<n>]
              at=<where> time=<s>
  fuzz.limit-message: <message of the first>
                                 (per op that stopped a run at a limit or
                                 a layout error)
  fuzz.trials: <n> seeds=<n> time=<s> execs/s=<n> steps=<n> steps/s=<n>
                               (steps: ops executed over all trials)
  fuzz.ranges: <sites> value-sites=<n> assumes=<n> skipped=<n> draws=<n>
               mode=mix|edge|off share=<p> range-trials=<n> unread=<n>
                               (value sites with a range; the assumes used;
                                recognized but unused; values drawn; mode:
                                both generators, range draws only, none;
                                the share asked for; the trials that used
                                range draws; the comparisons of sites that
                                gave no range, listed by --fuzz-sites as
                                fuzz.range-unread)
  fuzz.status: halted=<n> assert-failed=<n> assume-blocked=<n>
               step-limit=<n> error=<n> [memory-error=<n>]
  fuzz.deferred: <runs> memory-error=<n> assume-blocked=<n> step-limit=<n>
                 error=<n>       (--defer-memory-errors: runs that went
                                 past a violation, by final status)
  fuzz.blocked-before-assert-false: <runs> assumes=<n> deferred=<n>
                                 (only if the program has an assume
                                 directly followed by `assert false`, pure
                                 ops and sea.br between: runs blocked at
                                 one; in SeaHorn's export form these
                                 passed the check; still in assume-blocked;
                                 deferred: of them, runs past a deferred
                                 memory-safety violation, not passed checks)
  fuzz.assumptions: addr0-is-null=<uses> addr0-is-null-runs=<n>
                    memhavoc-null-noop=<uses> memhavoc-null-noop-runs=<n>
                                 (any > 0: what the trials rested on, the
                                 assumption addr0-is-null and the open
                                 decision memhavoc(null) = no-op; also in
                                 a failure file's `# assume:` header)
  fuzz.coverage: blocks=<n> blocks-total=<n> edges=<n> assumes=<n>
                 assumes-total=<n> paths=<n> [paths-capped=<cap>]
                                    (edges include the entry; assumes:
                                     sea.assume ops that held at least once;
                                     paths: distinct block sequences, see
                                     Cost and paths)
  fuzz.corpus: <entries> seeds=<files> skipped-lines=<n> files=<written>
               dictionary=<n> keep=<reasons> kept-blocks=<n> kept-cmp=<n>
               kept-frontier=<n> [max=<n>] dropped=<n>   (CORPUS)
  fuzz.sync: imported=<n> kept=<n> skipped=<n> polls=<n> dirs=<n>
             missing=<n> period=<s>          (--fuzz-sync; CORPUS)
  fuzz.mcmc: moves=<n> accepted=<n> uphill=<n> restarts=<n>
             restarts-rejected=<n> failure-restarts=<n>
             best-cost=<c> best-trial=<n>|best-cost=-
             stall=<gate id>:<n>|- beta=<b> restart=<n> share=<p>  (MCMC)
  fuzz.blocked: <runs> op=sea.assume|sea.unreachable at=<where>
                [sites=<n,...>|- cond=<expr>]
                                 (each blocking site, most runs first;
                                 sea.assume: its condition, see COND)
  fuzz.frontier: deepest=<n> trial=<n> end=<status> [gate=<id>]
                 mean=<x> assumes=<n> passed=<n> closed=<n> unreached=<n>
  fuzz.gate-closed: <id> blocked=<n> [distance=<d>|-] [check=1]
                    at=<where> [sites=<n,...>|- cond=<expr>]
  fuzz.gate: <id> op=<op> passed=<n> blocked=<n> [distance=<d>|-
             measured=<n>] [mcmc-moves=<n> mcmc-improved=<n>] [check=1]
             at=<where>  (--fuzz-gates; mcmc-*: MCMC)
  fuzz.cmp: <n> reached=<n> buckets=<hit>/<n*7> outcomes=<hit>/<n*2>
            assume=<hit>/<total> branch=<hit>/<total> value=<hit>/<total>
                                                (--fuzz-cmp)
  fuzz.reachable: covered=<n> reachable=<n> unreachable=<n> unknown=<n>
                  unknown-covered=<n> unlisted=<n>  (--fuzz-reachable)
  fuzz.uncovered: <block id> at=<where>         (--fuzz-reachable)
                                 (see MODEL COVERAGE)
<where> is a location as in LOCATIONS. Logs: --log=fuzz.run (start, end),
--log=fuzz.run:2 (each trial that reached new coverage).

CORPUS (docs/reference/fuzzing.md, "Corpus feedback", "Corpus sync"):
  --fuzz-keep: why a trial joins the corpus. blocks: a new block, edge or
    passed assume (default; the corpus and random stream of earlier
    versions); cmp: a new comparison bucket (needs --fuzz-cmp, default
    on); frontier: more distinct assumes passed than any kept
    trial (one dropped by --fuzz-corpus-max included); all. Untuned options. fuzz.corpus kept-<reason>: the kept
    trials by their first reason (blocks, cmp, frontier order), so
    kept-cmp is what cmp added beyond blocks. Without a bound the corpus
    is at most blocks + edges + assumes + buckets + assumes entries;
    --fuzz-corpus-max=N: a kept trial is not added to a full corpus
    (dropped=; its file is still written).
  --fuzz-sync=DIR,...: every --fuzz-sync-period seconds, the cov-*.txt
    files of DIRs (peers' --fuzz-out; the run's own is skipped) not read
    yet run as trials (counted in fuzz.trials) and join the corpus by the
    keep rule; not written to this run's --fuzz-out (no echo). Failure
    files are not imported. skipped: unreadable, not a corpus file, or a
    value that does not fit (another program); missing: dirs absent at the
    last poll. Not reproducible. utils/fuzz-par.py --sync wires N
    processes.

MCMC (--fuzz-strategy=mcmc; docs/reference/fuzzing.md, "MCMC strategy"):
  a Metropolis-style chain over inputs. One current input; a move mutates
  one of its values (a mutation of TRIALS) and runs it as a trial (coverage,
  corpus, failures as any trial). cost = 65 * (deepest - frontier) +
  bitlen(distance): frontier = distinct assumes the trial passed, deepest
  = the most of any trial so far, distance = the branch distance of the
  blocking assume (0: not blocked; 64 for the term: no distance). One
  more assume passed always lowers the cost. A move that raises it by d
  is accepted with probability exp(-B * d), B = --fuzz-mcmc-beta (default
  1); not raising: accepted. --fuzz-mcmc-restart=N (default 1000, 0:
  never): after N moves without a new best of the chain, restart from a
  corpus entry or the empty one (unmutated). A failing trial ends the
  chain (--keep-going: restart). A trial with an error or at the step
  limit: rejected. --fuzz-mcmc-share=P: each trial a chain move with
  probability P, else a corpus-strategy trial (default 1; 0: the corpus
  strategy's trials). B, 65 and N are not tuned. Needs --fuzz-cmp (default
  on). Read fuzz.mcmc: accepted/moves = acceptance; uphill = accepted
  moves that raised the cost (high: B too small, a random walk; ~0 with
  few accepted: stuck, only restarts move it); best-cost against the
  deepest frontier at the end (0: a chain state at the deepest frontier
  with nothing left to cross; a failure at a shallower frontier is not the
  best state); restarts-rejected: restarts whose trial erred or hit the
  step limit; stall=<gate>:<n>: the gate with most moves that did not lower
  the cost (per gate: mcmc-moves, mcmc-improved on fuzz.gate and the
  coverage file's gate: lines). A stall at an assume of x != y (distance
  1 on every blocked trial) or of a non-comparison: the cost is flat
  there; use a corpus entry, the dictionary or the corpus strategy.

MODEL COVERAGE (--fuzz; docs/reference/fuzzing.md, "Model coverage"):
measures of the program as a model, not corpus feedback unless
--fuzz-keep asks (the inputs, the corpus and the random stream are the
same with or without them). Gate ids
are the fuzz.assume ids of --fuzz-sites.
  frontier: the distinct sea.assume ops one trial passed (the approach
    level); deepest: the most of any trial, the first such trial, how it
    ended and where it was blocked; mean over the trials; of the assumes:
    passed by some trial, closed (blocked trials, never passed: the first
    lead), unreached (no trial got to it).
  fuzz.gate-closed: one per closed assume, with its condition. check=1:
    the assume is directly followed by `assert false` (SeaHorn's export
    form: the assume of a check's failure; closed = no trial failed the
    check, the expected state of a proof, not a lead).
  --fuzz-cmp (default on; =false turns it off): per sea.icmp / sea.addr.cmp evaluated, buckets of d = lhs -
    rhs, exact, signed for a signed predicate (eq, ne and the unsigned ones:
    unsigned): -L (< -16), -S (-16..-2), -1, 0, +1, +S, +L. role: the
    condition of an assume (directly or through xor with true), of a
    cond_br, or neither. outcomes: true / false seen. sea.ptr.cmp is not
    counted. distance: the least branch distance of a trial a closed or
    blocking assume of a comparison blocked: how far one operand had to
    move (eq: |lhs - rhs| the short way mod 2^w; ne: 1; ult: lhs - rhs +
    1; ule: lhs - rhs; ugt: rhs - lhs + 1; uge: rhs - lhs; signed alike;
    clamped at 2^64 - 1); `-`: none measured (not a comparison; and/or of
    comparisons included). ne has no gradient: a trial an assume of
    x != y blocks has x = y, so |x - y| = 0 on every one.
  --fuzz-reachable=F: F is `sea-vc --reach=blocks` text output on the same
    file (ids of --reach-targets=blocks); every id must be a block of the
    program (another program or lowering: error). covered of reachable;
    unknown-covered: covered blocks sea-vc did not decide; unlisted:
    blocks F does not list; a covered block F calls unreachable is the
    error fuzz.reach-inconsistent (exit 1). Not with
    --defer-memory-errors.

FUZZ SITES (--fuzz-sites: list and exit, no run; not with --fuzz, --input,
--input-file, --trace, --seed, --max-steps, --defer-memory-errors):
  fuzz.site: <site> callee=<f>|<memory name>|- width=<w>
             input=value|memory op=<op> at=<where>
  fuzz.assume: <id> op=sea.assume|sea.unreachable at=<where>
               [sites=<n,...>|- cond=<expr>]
                                          (each op that can block a run;
                                          sea.assume: its condition, see
                                          COND)
  fuzz.range: <site> width=<w> lo=<n> span=<n>|- bounds=<sum,...>|-
              assumes=<id,...>   (each value site with a range: lo + [0,
                                 span] mod 2^w, span also <= each bound
                                 sum `s<N>+...+<const>` per trial)
  fuzz.range-unread: <assume id> site=<n> reason=<why>
                                 (a conjunct of an assume that compares a
                                 site, or a cast of one, by <, <=, >, >=
                                 and gives no range; why:
                                 signed-without-lower, lower-bound,
                                 bound-form, cast, empty, offset-conflict,
                                 cycle; docs/reference/fuzzing.md Ranges)
  fuzz.sites: <n> value=<n> memory=<n> assumes=<n> unreachables=<n>
                                          (last; 0: no input sites;
                                          assumes: sea.assume ops, as
                                          assumes-total of fuzz.coverage)
value: sea.nondet, sea.struct.nondet (one value per run, <site>=<v>);
memory: sea.mem.nondet, sea.memhavoc (callee -), width = the cell width,
one value per cell read (<site>@<addr>=<v>). Program order.
sea.ptr.nondet takes no input: not listed. fuzz.assume: every sea.assume
and sea.unreachable, program order; <id> is the position in that order
(the id of --fuzz-serve's blocked and new assumes).

COND (fuzz.blocked and fuzz.assume of a sea.assume): the assume's
condition written over the input sites, computed from the program text
when the report prints (no cost per trial). A backward walk, not
symbolic execution.
  s<N>                 the value of input site N
  <number>             a constant, unsigned decimal (a placed object's
                       base address too)
  (<pred> a b)         sea.icmp / addr.cmp / ptr.cmp: eq ne ult ule ugt
                       uge slt sle sgt sge, at the operands' width
  (<op> a ...)         an op whose value the rendering fully shows, IR
                       name without `sea.`: arithmetic, bitwise, min/max, abs,
                       overflow tests, concat, select, struct.create,
                       addr.* and ptr.add / ptr.diff / ptr.null; nsw/nuw
                       as .nsw/.nuw (add.nsw); width changes carry the
                       result width: (zext:64 a), (trunc:8 a),
                       (extract:8 a <low>); (struct.extract s <index>),
                       (struct.insert s v <index>), (global @<name>),
                       (func_addr @<name>), (ptr.index <base> <indices>
                       strides=<s,...> offset=<n> [inbounds nusw nuw])
  (load:<w> s<N>@<a>)  a w-bit load from sea.mem.nondet site N whose
                       only users are loads (the initial cells a.., low
                       byte first)
  ?                    the walk stopped: any other op (memory reads,
                       ops with effects, ptr.base, ptr.to_int, ...), a
                       block argument with several incoming values (one
                       incoming value is followed), an op more than 6
                       levels down, a node past 40
sites: the sites cond names, ascending (- for none). cond is the last
field and runs to the end of the line (it holds spaces); jsonl: string
fields sites and cond. cond=0: an assume of false, nothing passes it. The
path to the assume is not part of cond.

REACH (--reach-targets[=checks|blocks]; docs/reference/fuzzing.md, "Reach
coverage"): which reach targets the run, or the --fuzz trials (corpus files
first), reached. Targets and ids are sea-vc --reach's (a program's
sea.assume / sea.assert / sea.unreachable and reach-site markers, the
sea.print of a check of true kept by sea-vc --reach-keep-sites or an
assert's failure, or blocks); run on the lowered
program to get sea-vc --lower --reach's. A target is reached when a run is
about to execute its op (a block: its first op), every earlier assume
having held; the rest of the run does not matter. Not with --fuzz-serve,
--fuzz-sites, --defer-memory-errors. Use --keep-going with --fuzz (the
fuzzer stops at the first failure otherwise). After the other lines:
  reach: <id> reached|not-reached op=<op> [by=seed:<file>|trial:<n>|run]
         [witness=<file>] at=<where>     (one per target, program order;
                                         by: the first run that reached it;
                                         trial: 1-based, seed runs counted;
                                         run: a plain run)
  reach.summary: targets=<n> reached=<n> not-reached=<n>
                 [by-seed=<n> by-trial=<n> witnesses=<n>]   (--fuzz)
  assume.addr0-is-null: uses=<n>, assume.memhavoc-null-noop: uses=<n>
                                         (n > 0: the deciding runs', each
                                         run once)
--reach-witness=<dir> (with --fuzz): the first trial's inputs per target,
<dir>/reach-<k>.txt (k: the target's position; a corpus file that reached a
target is its witness, none written). not-reached is no claim: sea-vc
--reach decides it.

SERVE (--fuzz-serve; docs/reference/fuzzing.md; utils/fuzz-driver.py is a
Python driver): parses once, then reads one JSON request per stdin line
and writes one JSON response per stdout line, flushed; EOF ends it, with a
summary line. The run is a trial of --fuzz on the given values (one value
per site or cell per run); coverage is kept across requests. Takes
--program, --missing (the requests' default), --seed (the stream of random
values of requests without a seed), --max-steps, --defer-memory-errors;
not --fuzz, --fuzz-time, --fuzz-out, --fuzz-dict, --fuzz-sites,
--keep-going, --input, --input-file, --corpus, --trace, --format; the
program is a file (stdin holds the requests).
Request: {"inputs": {"<site>": <v>, "<site>@<addr>": <v>, ...},
          "missing": "zero"|"random"|"error", "seed": <n>,
          "trace_sites": true, "id": <any>}   (all optional)
  <v>: an integer, or a string (decimal, negative, 0x-hex); it must fit
  the site's width. A key may name its site by callee as in --input
  (`"pick"`, `"m@16"`); one site given twice (by name and number) is an
  error. A cell the run never reads is ignored (as --input);
  object names (stack.1) come from earlier responses' input / reads.
  missing: what sites the request does not set get
  (error: the run stops, status error, as plain sea-run).
Response (kind "response"): request (1-based line count), [id], then the
fields of a jsonl status record (status, loc = the at: line, at / op /
assert_ctx / path = assert-at / assert-op / assert-ctx / assert-path,
reached*, message, deferred*;
text = the status lines of a plain run), and:
  addr0_is_null, memhavoc_null_noop   the run's uses of the assumption
                        addr0-is-null and of the open decision
                        memhavoc(null) = no-op (0: none)
  blocked, blocked_at   assume-blocked: the id and <where> of the
                        blocking op; join on the id (the number of
                        --fuzz-sites' fuzz.assume line), not on the
                        location (inlined code repeats one)
  new                   {"blocks": [id], "edges": [[from, to]],
                        "assumes": [id]}: what no earlier request reached;
                        assumes: sea.assume ids (as assumes_total);
                        block id = position in the program body (entry 0),
                        from -1 = the entry of the run
  coverage              {"blocks", "blocks_total", "edges", "assumes",
                        "assumes_total"}: all requests so far
  input                 ["<site>=<v>", "<site>@<addr>=<v>", ...]: every
                        value the run read; these lines as a file replay
                        with --input-file
  reads                 (trace_sites) [{"site", ["addr",] "width", "value",
                        "origin": input|zero|random}] in read order
  steps
A bad request (not JSON, unknown field, a site the program does not have,
a value that does not fit, <site>@<addr> for a value site or the reverse)
gets {"kind":"error","request":n,["id",]"error":"<why>"} and runs nothing;
the server goes on. At EOF: {"kind":"summary","requests","errors",
"coverage"}. Exit 0.

DIAGNOSTICS (stderr): "Warning: ... [kind]" (yellow), once per kind, with a
summary of repeats at exit (--log=warn.<kind>:2 prints each); "Error: ...
[kind]" (red) when the run stops with status: error. Logs: --log, SEA_LOG
(docs/reference/logging.md). interp.ptr-index-promise: a warning at an
executed access whose address carries the poison of a sea.ptr.index whose
no-wrap promise broke (LLVM poison: through every value op and through
memory; other uses are silent); more than 65535 distinct sets of such
promises in one run is status: error (a limit).

STATUS CODES: 0 the run ended (any status but error or memory-error); 4
memory-error (--defer-memory-errors: a memory-safety violation on a run
that reached the end or a failing assert; like sea-vc's 4 (A-INB), plus
double free and bad free); 1 error (bad
input, missing nondet value, unsupported op). --fuzz: 0 when the trials ran
(assert failures are in the output), 4 when there is a memory-safety
finding (fuzz.memory-safety), 1 on a bad option or corpus, an unwritable
--fuzz-out or --fuzz-coverage-out, a bad --fuzz-reachable file, a failure
that does not replay (fuzz.replay-mismatch), or a covered block that
--fuzz-reachable calls unreachable (fuzz.reach-inconsistent).
)";

static int fail(const Twine &msg) {
  errs() << "sea-run: " << msg << "\n";
  return 1;
}

static std::string locText(Location l) {
  std::string t;
  raw_string_ostream os(t);
  os << l;
  return t;
}

static sea::out::Record statusRecord(const sea::RunResult &r);

/// The `assume.<name>: uses=<n>` lines of \p used (no BRUNCH_STAT lines).
static void printAssumptions(sea::out::Emitter &out,
                             const sea::assume::Ledger &used) {
  sea::stats::Report r;
  used.report(r);
  r.print(out.lines(), /*brunch=*/false);
}

/// The report of one run: program, its inputs, prints, status, steps.
static void printRun(sea::out::Emitter &out, sea::ProgramOp program,
                     const sea::RunResult &r) {
  {
    sea::out::Record rec("program");
    rec.str("name", program.getSymName());
    rec.text = ("program: @" + program.getSymName()).str();
    out.emit(rec);
  }
  for (const sea::NondetRead &rd : r.reads) {
    sea::out::Record rec("nondet");
    rec.num("site", rd.site);
    if (!rd.ctx.empty())
      rec.str("ctx", sea::ctxText(rd.ctx));
    rec.str("callee", rd.callee)
        .num("width", rd.value.getBitWidth())
        .integer("value", rd.value)
        .str("origin", rd.origin);
    raw_string_ostream os(rec.text);
    os << "nondet: site=" << rd.site;
    if (!rd.ctx.empty())
      os << " ctx=" << sea::ctxText(rd.ctx);
    os << " callee=" << rd.callee << " width=" << rd.value.getBitWidth()
       << " value=";
    rd.value.print(os, /*isSigned=*/false);
    os << " origin=" << rd.origin;
    out.emit(rec);
  }
  for (const sea::CellRead &cr : r.cellReads) {
    sea::out::Record rec("memread");
    rec.num("site", sea::memSiteOf(cr.siteOp));
    if (!cr.ctx.empty())
      rec.str("ctx", sea::ctxText(cr.ctx));
    // an abstract memory's cell: object id + offset (no address)
    if (!cr.object.empty())
      rec.str("obj", cr.object).integer("off", cr.addr);
    else
      rec.integer("addr", cr.addr);
    rec.num("width", cr.value.getBitWidth())
        .integer("value", cr.value)
        .str("origin", cr.origin);
    raw_string_ostream os(rec.text);
    os << "memread: site=" << sea::memSiteOf(cr.siteOp);
    if (!cr.ctx.empty())
      os << " ctx=" << sea::ctxText(cr.ctx);
    os << " addr=";
    if (!cr.object.empty())
      os << cr.object << "+";
    cr.addr.print(os, /*isSigned=*/false);
    os << " width=" << cr.value.getBitWidth() << " value=";
    cr.value.print(os, /*isSigned=*/false);
    os << " origin=" << cr.origin;
    if (cr.object.empty())
      if (std::string obj = sea::locateAddress(r.objects, cr.addr);
          !obj.empty()) {
        os << " obj=" << obj;
        rec.add(sea::locateAddressFields(r.objects, cr.addr));
      }
    out.emit(rec);
  }
  sea::printPrintRecords(out, r, printMode, printLocs);
  out.emit(statusRecord(r));
  out.emit(sea::out::parseLine("steps: " + std::to_string(r.steps)));
  if (r.shadowOutside)
    out.emit(sea::out::parseLine("interp.shadow-outside: " +
                                 std::to_string(r.shadowOutside)));
  sea::assume::Ledger used;
  used.useRun(r);
  printAssumptions(out, used);
}

/// One record: the status and where the run stopped (the status / at /
/// assert-* / reached / message / deferred lines).
static sea::out::Record statusRecord(const sea::RunResult &r) {
  {
    sea::out::Record rec("status");
    rec.str("status", sea::stringifyRunStatus(r.status));
    raw_string_ostream os(rec.text);
    os << "status: " << sea::stringifyRunStatus(r.status);
    if (std::optional<Location> stop = sea::stopLocOf(r)) {
      std::string l = locText(*stop);
      os << "\nat: " << l;
      rec.str("loc", l);
    }
    if (r.status == sea::RunStatus::AssertFailed) {
      if (r.failLoc) {
        if (std::string l = sea::formatLoc(*r.failLoc); !l.empty())
          os << "\nassert-at: " << l;
        sea::addLocFields(rec, "at", *r.failLoc);
      }
      std::string ctx;
      raw_string_ostream cs(ctx);
      sea::printAssertContext(cs, "", r);
      if (!ctx.empty())
        os << "\n" << StringRef(ctx).drop_back();
      if (r.boxAllFalse) {
        rec.str("box_all_false", sea::boxAllFalseText(r));
        sea::addLocFields(rec, "box_all_op", r.boxAllFalse->op->getLoc());
      }
      if (r.assertLoc)
        sea::addLocFields(rec, "op", *r.assertLoc);
      if (!r.assertCtx.empty())
        rec.str("assert_ctx", sea::ctxText(r.assertCtx));
      sea::addPathFields(rec, r.branchPath);
    }
    if (r.status == sea::RunStatus::MemoryError) {
      // the end or failing assert the run reached past the violation
      std::optional<Location> reached = sea::reachedLocOf(r);
      std::string l = reached ? sea::formatLoc(*reached) : "";
      os << "\nreached: " << sea::stringifyRunStatus(r.reachedStatus)
         << " at=" << (l.empty() ? "-" : l);
      rec.str("reached", sea::stringifyRunStatus(r.reachedStatus));
      if (reached)
        sea::addLocFields(rec, "reached_at", *reached);
    }
    if (!r.message.empty()) {
      os << "\nmessage: " << r.message;
      rec.str("message", r.message);
    }
    if (r.deferredCount) {
      // --defer-memory-errors: the violations the run went past
      std::string l = sea::formatLoc(r.deferredAt->getLoc());
      os << "\ndeferred: " << r.deferredCount
         << " kind=" << sea::stringifyRunErrorKind(r.deferredKind)
         << " at=" << (l.empty() ? "-" : l);
      rec.num("deferred", r.deferredCount)
          .str("deferred_kind", sea::stringifyRunErrorKind(r.deferredKind));
      sea::addLocFields(rec, "deferred_at", r.deferredAt->getLoc());
    }
    return rec;
  }
}

/// Emits `line` (a `key: <n> op=.. at=..` stat line of a blocking op); for
/// a sea.assume, with ` sites=<n,...>|- cond=<expr>` appended: the
/// condition over input sites (static). cond is last: it holds spaces, so
/// the stat record is built here, not parsed.
static void emitBlockerLine(sea::out::Emitter &out, const std::string &line,
                            Operation *op) {
  auto assume = dyn_cast<sea::AssumeOp>(op);
  if (!assume) {
    out.lines() << line << "\n";
    return;
  }
  sea::ConditionText c = sea::describeCondition(assume.getCond());
  std::string sites =
      c.sites.empty()
          ? "-"
          : join(map_range(c.sites,
                           [](uint64_t s) { return std::to_string(s); }),
                 ",");
  sea::out::Record rec = sea::out::parseLine(line);
  rec.str("sites", sites).str("cond", c.text);
  rec.text += " sites=" + sites + " cond=" + c.text;
  out.emit(rec);
}

/// sea-run --fuzz-sites: one `fuzz.site:` line per input site, one
/// `fuzz.assume:` line per op that can block a run, then the counts.
static int listSites(sea::ProgramOp program) {
  sea::out::Emitter out(outs(), outFormat);
  std::vector<sea::InputSite> sites = sea::inputSitesOf(program);
  unsigned memories = 0;
  for (const sea::InputSite &s : sites) {
    memories += s.memory;
    std::string at = sea::formatLoc(s.op->getLoc());
    out.lines() << "fuzz.site: " << s.site << " callee=" << s.callee
                << " width=" << s.width
                << " input=" << (s.memory ? "memory" : "value")
                << " op=" << s.op->getName()
                << " at=" << (at.empty() ? "-" : at) << "\n";
  }
  // every op that can block a run, with its condition: plan before fuzzing
  std::vector<Operation *> blockers = sea::blockingOpsOf(program);
  for (auto [id, op] : llvm::enumerate(blockers)) {
    std::string at = sea::formatLoc(op->getLoc());
    std::string line;
    raw_string_ostream ls(line);
    ls << "fuzz.assume: " << id << " op=" << op->getName()
       << " at=" << (at.empty() ? "-" : at);
    emitBlockerLine(out, line, op);
  }
  // the ranges the fuzzer draws from (--fuzz-ranges)
  sea::RangeStats rstats;
  for (const sea::InputRange &r : sea::inputRangesOf(program, rstats)) {
    auto ids = [](ArrayRef<unsigned> xs) {
      return join(map_range(xs, [](unsigned x) { return std::to_string(x); }),
                  ",");
    };
    std::vector<std::string> bounds;
    for (const sea::InputRange::Sum &b : r.bounds) {
      std::vector<std::string> terms;
      for (uint64_t x : b.sites)
        terms.push_back("s" + std::to_string(x));
      if (b.constant || terms.empty())
        terms.push_back(std::to_string(b.constant));
      bounds.push_back(join(terms, "+"));
    }
    out.lines() << "fuzz.range: " << r.site << " width=" << r.width
                << " lo=" << r.lo << " span="
                << (r.spanConst ? std::to_string(*r.spanConst) : "-")
                << " bounds=" << (bounds.empty() ? "-" : join(bounds, ","))
                << " assumes=" << ids(r.assumes) << "\n";
  }
  // the comparisons of sites that gave no range (docs/reference/fuzzing.md)
  for (const sea::RangeUnread &u : rstats.unread)
    out.lines() << "fuzz.range-unread: " << u.assume << " site=" << u.site
                << " reason=" << u.reason << "\n";
  out.lines() << "fuzz.sites: " << sites.size()
              << " value=" << sites.size() - memories << " memory=" << memories
              << " assumes="
              << llvm::count_if(
                     blockers,
                     [](Operation *op) { return isa<sea::AssumeOp>(op); })
              << " unreachables="
              << llvm::count_if(
                     blockers,
                     [](Operation *op) { return isa<sea::UnreachableOp>(op); })
              << "\n";
  out.flush();
  return 0;
}

/// --reach-targets: a `reach` record per target (program order), then
/// `reach.summary` and the deciding runs' uses of the interpreter's
/// assumptions. `hits` is parallel to `targets` (a plain run: trial 1 for
/// every target it reached, `by=run`).
static int emitReach(sea::out::Emitter &out, ArrayRef<sea::ReachTarget> targets,
                     ArrayRef<sea::ReachHit> hits, bool plain) {
  if (!reachWitness.empty())
    if (std::error_code ec = sys::fs::create_directories(reachWitness))
      return fail("cannot create '" + reachWitness + "': " + ec.message());
  unsigned reached = 0, bySeed = 0, byTrial = 0, witnesses = 0;
  sea::assume::Ledger used; // of the deciding runs, each once
  std::set<uint64_t> deciding;
  for (auto [k, t] : llvm::enumerate(targets)) {
    const sea::ReachHit &h = hits[k];
    std::string at = sea::formatLoc(t.loc);
    if (at.empty())
      at = "-";
    sea::out::Record rec("reach");
    rec.str("id", t.id).str("status", h.trial ? "reached" : "not-reached");
    rec.str("op", t.opName);
    raw_string_ostream os(rec.text);
    os << "reach: " << t.id << " " << (h.trial ? "reached" : "not-reached")
       << " op=" << t.opName;
    if (h.trial) {
      ++reached;
      if (deciding.insert(h.trial).second)
        used.useRun(h);
      std::string by = plain            ? "run"
                       : h.seed.empty() ? "trial:" + std::to_string(h.trial)
                                        : "seed:" + h.seed;
      ++(plain || h.seed.empty() ? byTrial : bySeed);
      rec.str("by", by);
      os << " by=" << by;
      if (!plain && h.seed.empty() && !reachWitness.empty()) {
        SmallString<128> path(reachWitness);
        llvm::sys::path::append(path, "reach-" + Twine(k) + ".txt");
        std::vector<std::string> header{
            "sea-run --reach-targets: " + t.id + " op=" + t.opName +
                " at=" + at + " trial=" + std::to_string(h.trial),
            "replays on: " +
                (inputFilename == "-" ? std::string("<program>")
                                      : inputFilename.getValue()) +
                ", with sea-run <program> --input-file=<this file>"};
        if (sea::assume::Ledger hit; hit.useRun(h), hit.anyUse())
          header.push_back("assume: " + hit.runFields(/*withRuns=*/false));
        std::string error;
        if (failed(sea::writeCorpusFile(path, header, h.input, error)))
          return fail(error);
        ++witnesses;
        rec.str("witness", path.str());
        os << " witness=" << path;
      }
    }
    os << " at=" << at;
    sea::addLocFields(rec, "at", t.loc);
    out.emit(rec);
  }
  raw_ostream &os = out.lines();
  os << "reach.summary: targets=" << targets.size() << " reached=" << reached
     << " not-reached=" << targets.size() - reached;
  if (!plain)
    os << " by-seed=" << bySeed << " by-trial=" << byTrial
       << " witnesses=" << witnesses;
  os << "\n";
  printAssumptions(out, used);
  return 0;
}

/// The reachable blocks of --fuzz-reachable: the block targets of the
/// program (collectReachTargets, the ids of sea-vc --reach=blocks) with the
/// status the file gives each (reachable, unreachable, unknown; empty: the
/// file does not list it).
struct ReachableBlocks {
  std::vector<sea::ReachTarget> targets;
  std::vector<std::string> status;
};

/// Reads the `reach:` lines of `sea-vc --reach=blocks` output (text). Every
/// id must be a block target of `program`: another program or lowering is
/// an error, not a partial match.
static LogicalResult readReachable(StringRef path, sea::ProgramOp program,
                                   ReachableBlocks &out, std::string &error) {
  auto buf = MemoryBuffer::getFile(path, /*IsText=*/true);
  if (!buf) {
    error = "cannot read --fuzz-reachable file '" + path.str() +
            "': " + buf.getError().message();
    return failure();
  }
  out.targets = sea::collectReachTargets(program, sea::ReachKind::Blocks);
  out.status.assign(out.targets.size(), "");
  llvm::StringMap<size_t> byId;
  for (auto [i, t] : llvm::enumerate(out.targets))
    byId[t.id] = i;
  SmallVector<StringRef> lines;
  (*buf)->getBuffer().split(lines, '\n');
  unsigned listed = 0, lineNo = 0;
  for (StringRef line : lines) {
    ++lineNo;
    line = line.trim();
    if (line.starts_with("reach.config:") && !line.contains(" kind=blocks")) {
      error = path.str() + ":" + std::to_string(lineNo) +
              ": not the output of sea-vc --reach=blocks (" + line.str() + ")";
      return failure();
    }
    if (!line.consume_front("reach: "))
      continue;
    SmallVector<StringRef> toks;
    line.split(toks, ' ', -1, /*KeepEmpty=*/false);
    if (toks.size() < 3 || toks[2] != "op=block") {
      error = path.str() + ":" + std::to_string(lineNo) +
              ": expected `reach: <id> <status> op=block ...` "
              "(sea-vc --reach=blocks)";
      return failure();
    }
    auto it = byId.find(toks[0]);
    if (it == byId.end()) {
      error = path.str() + ":" + std::to_string(lineNo) + ": block '" +
              toks[0].str() +
              "' is not a block of this program (sea-vc --reach ran on "
              "another program or lowering: run it on the fuzzed file, or "
              "fuzz the lowered program)";
      return failure();
    }
    if (toks[1] != "reachable" && toks[1] != "unreachable" &&
        toks[1] != "unknown") {
      error = path.str() + ":" + std::to_string(lineNo) +
              ": unknown reach status '" + toks[1].str() + "'";
      return failure();
    }
    if (!out.status[it->second].empty()) {
      error = path.str() + ":" + std::to_string(lineNo) + ": block '" +
              toks[0].str() + "' listed twice";
      return failure();
    }
    out.status[it->second] = toks[1].str();
    ++listed;
  }
  if (!listed) {
    error = "--fuzz-reachable file '" + path.str() +
            "' has no `reach:` lines (sea-vc --reach=blocks output)";
    return failure();
  }
  return success();
}

/// The model coverage lines of --fuzz: the assume frontier, the gates no
/// trial passed, with --fuzz-gates every gate, with --fuzz-cmp the
/// comparison buckets, with --fuzz-reachable the reachable blocks.
static int emitModelCoverage(sea::out::Emitter &out, sea::ProgramOp program,
                             const sea::FuzzReport &rep,
                             const ReachableBlocks &reachable) {
  raw_ostream &os = out.lines();
  auto where = [](Operation *op) {
    std::string at = sea::formatLoc(op->getLoc());
    return at.empty() ? std::string("-") : at;
  };
  auto dist = [](const sea::FuzzGateStats &g) {
    return g.bestDistance ? std::to_string(*g.bestDistance) : std::string("-");
  };
  unsigned assumes = 0, passed = 0, closed = 0, unreached = 0;
  for (const sea::FuzzGateStats &g : rep.gates) {
    if (!isa<sea::AssumeOp>(g.op))
      continue;
    ++assumes;
    passed += g.passed != 0;
    closed += !g.passed && g.blocked;
    unreached += !g.passed && !g.blocked;
  }
  os << "fuzz.frontier: deepest=" << rep.frontierDeepest
     << " trial=" << rep.frontierTrial
     << " end=" << sea::stringifyRunStatus(rep.frontierStatus);
  if (rep.frontierGate)
    os << " gate=" << *rep.frontierGate;
  os << " mean="
     << format("%.2f", rep.trials ? double(rep.frontierSum) / rep.trials : 0.0)
     << " assumes=" << assumes << " passed=" << passed << " closed=" << closed
     << " unreached=" << unreached << "\n";
  // the assumes that blocked trials and that no trial passed: the leads
  for (auto [id, g] : llvm::enumerate(rep.gates)) {
    if (!isa<sea::AssumeOp>(g.op) || g.passed || !g.blocked)
      continue;
    std::string line;
    raw_string_ostream ls(line);
    ls << "fuzz.gate-closed: " << id << " blocked=" << g.blocked;
    if (fuzzCmp)
      ls << " distance=" << dist(g);
    if (g.beforeAssertFalse)
      ls << " check=1";
    ls << " at=" << where(g.op);
    emitBlockerLine(out, line, g.op);
  }
  if (fuzzGates)
    for (auto [id, g] : llvm::enumerate(rep.gates)) {
      os << "fuzz.gate: " << id << " op=" << g.op->getName()
         << " passed=" << g.passed << " blocked=" << g.blocked;
      if (fuzzCmp)
        os << " distance=" << dist(g) << " measured=" << g.distanceRuns;
      if (fuzzStrategy == sea::FuzzStrategy::Mcmc)
        os << " mcmc-moves=" << g.mcmcMoves
           << " mcmc-improved=" << g.mcmcImproved;
      if (g.beforeAssertFalse)
        os << " check=1";
      os << " at=" << where(g.op) << "\n";
    }
  if (fuzzCmp) {
    // buckets per role: what decides control and what does not
    unsigned hit[3] = {}, n[3] = {};
    for (const sea::FuzzCmpStats &c : rep.cmps) {
      unsigned r = static_cast<unsigned>(c.role);
      ++n[r];
      for (uint64_t k : c.counts)
        hit[r] += k != 0;
    }
    os << "fuzz.cmp: " << rep.cmps.size() << " reached=" << rep.cmpsReached
       << " buckets=" << rep.cmpBucketsHit << "/"
       << rep.cmps.size() * sea::kCmpBuckets
       << " outcomes=" << rep.cmpOutcomesHit << "/" << rep.cmps.size() * 2;
    for (sea::CmpRole r :
         {sea::CmpRole::Assume, sea::CmpRole::Branch, sea::CmpRole::Value}) {
      unsigned i = static_cast<unsigned>(r);
      os << " " << sea::stringifyCmpRole(r) << "=" << hit[i] << "/"
         << n[i] * sea::kCmpBuckets;
    }
    os << "\n";
  }
  if (reachable.targets.empty())
    return 0;
  // block coverage of the reachable blocks; a covered block sea-vc calls
  // unreachable is a bug of one of the two
  std::vector<bool> covered(rep.blocksTotal, false);
  for (unsigned b : rep.coveredBlocks)
    covered[b] = true;
  llvm::DenseMap<Block *, unsigned> blockId;
  unsigned nextId = 0;
  for (Block &b : program.getBody())
    blockId[&b] = nextId++;
  unsigned nReach = 0, nCov = 0, nUnreach = 0, nUnknown = 0, nUnlisted = 0,
           nUnknownCov = 0;
  std::vector<size_t> uncovered;
  for (auto [i, t] : llvm::enumerate(reachable.targets)) {
    bool cov = covered[blockId.lookup(t.op->getBlock())];
    const std::string &st = reachable.status[i];
    if (st.empty()) {
      ++nUnlisted;
    } else if (st == "unreachable") {
      ++nUnreach;
      if (cov) {
        out.flush();
        sea::diag::error("fuzz.reach-inconsistent",
                         "a trial entered block " + t.id +
                             ", which sea-vc --reach calls unreachable");
        return 1;
      }
    } else if (st == "unknown") {
      ++nUnknown;
      nUnknownCov += cov;
    } else {
      ++nReach;
      nCov += cov;
      if (!cov)
        uncovered.push_back(i);
    }
  }
  os << "fuzz.reachable: covered=" << nCov << " reachable=" << nReach
     << " unreachable=" << nUnreach << " unknown=" << nUnknown
     << " unknown-covered=" << nUnknownCov << " unlisted=" << nUnlisted << "\n";
  for (size_t i : uncovered)
    os << "fuzz.uncovered: " << reachable.targets[i].id
       << " at=" << where(reachable.targets[i].op) << "\n";
  return 0;
}

/// sea-run --fuzz (docs/reference/fuzzing.md): the first failure is
/// replayed from its input and reported as a plain run; then the `fuzz.*`
/// stat lines.
static int runFuzz(sea::ProgramOp program) {
  if (trace || !inputs.empty() || !inputFile.empty() ||
      missing.getNumOccurrences())
    return fail("--fuzz does not take --trace, --input, --input-file or "
                "--missing");
  std::vector<sea::CorpusEntryText> seeds;
  std::string error;
  sea::SiteNames siteNames = sea::SiteNames::of(program);
  for (const std::string &c : corpus)
    if (failed(sea::readCorpus(c, seeds, error, {&siteNames})))
      return fail(error);
  ReachableBlocks reachable;
  if (!fuzzReachable.empty() &&
      failed(readReachable(fuzzReachable, program, reachable, error)))
    return fail(error);
  sea::FuzzOptions fo;
  fo.trials = fuzzTrials;
  fo.seconds = fuzzTime;
  fo.seed = seed;
  fo.dictionary = fuzzDict;
  if (fuzzDictShare.getNumOccurrences())
    fo.dictShare = fuzzDictShare;
  fo.ranges = fuzzRanges;
  fo.rangeShare = fuzzRangeShare;
  fo.keepGoing = keepGoing;
  fo.deferMemoryErrors = deferMemoryErrors;
  fo.addr0IsNull = addr0IsNull;
  fo.memhavocNullNoop = memhavocNull == MemhavocNull::Noop;
  fo.outDir = fuzzOut;
  fo.coverageOut = fuzzCoverageOut;
  fo.cmpCoverage = fuzzCmp;
  if (failed(sea::parseFuzzKeep(fuzzKeep, fo.keep, error)))
    return fail("--fuzz-keep: " + error);
  if ((fo.keep & sea::kKeepCmp) && !fuzzCmp)
    return fail("--fuzz-keep=cmp needs the comparison counters (--fuzz-cmp)");
  fo.corpusMax = fuzzCorpusMax;
  fo.syncDirs.assign(fuzzSync.begin(), fuzzSync.end());
  if (fuzzSyncPeriod <= 0)
    return fail("--fuzz-sync-period must be positive");
  fo.syncSeconds = fuzzSyncPeriod;
  fo.maxSteps = maxSteps;
  fo.strategy = fuzzStrategy;
  fo.mcmcBeta = fuzzMcmcBeta;
  fo.mcmcRestart = fuzzMcmcRestart;
  fo.mcmcShare = fuzzMcmcShare;
  sea::out::Emitter out(outs(), outFormat);
  raw_ostream &os = out.lines();
  // `fuzz.progress:` lines while the trials run, flushed one by one
  fo.progressSeconds = fuzzProgress;
  fo.onProgress = [&](const sea::FuzzProgress &p) {
    os << "fuzz.progress: " << format("%.3f", p.seconds)
       << " trials=" << p.trials << " steps=" << p.steps
       << " blocks=" << p.blocksHit << " edges=" << p.edgesHit
       << " paths=" << p.paths << " assumes=" << p.assumesPassed
       << " failures=" << p.failures << " frontier=" << p.frontier;
    if (fuzzCmp)
      os << " cmp-buckets=" << p.cmpBuckets;
    os << " corpus=" << p.corpus;
    if (p.mcmc) {
      os << " cost=";
      if (p.mcmcCost)
        os << *p.mcmcCost;
      else
        os << "-";
    }
    os << "\n";
    out.flush();
  };
  std::vector<sea::ReachTarget> targets;
  if (reachTargets != sea::ReachKind::Off) {
    targets = sea::collectReachTargets(program, reachTargets);
    fo.reachTargets = sea::reachTargetOps(targets);
  }
  FailureOr<sea::FuzzReport> rep = sea::fuzz(program, seeds, fo, error);
  if (failed(rep)) {
    out.flush();
    return fail(error);
  }

  // The first failure, as a plain run on its input: what
  // `sea-run --input-file=<its file>` prints (with --defer-memory-errors
  // for a memory-error).
  if (!rep->failures.empty()) {
    const sea::FuzzFailure &f = rep->failures.front();
    sea::InputSource source;
    sea::addAssignments(source, f.input);
    sea::RunOptions options;
    options.maxSteps = maxSteps;
    options.maxPoisonSets = maxPoisonSets;
    options.deferMemoryErrors = deferMemoryErrors;
    options.addr0IsNull = addr0IsNull;
    options.memhavocNullNoop = memhavocNull == MemhavocNull::Noop;
    options.prints = printMode != sea::PrintMode::Off;
    options.printLimit = printLimit;
    sea::RunResult r = sea::interpret(program, source, options);
    printRun(out, program, r);
    if (r.status != f.status || r.at != f.at) {
      out.flush();
      sea::diag::error("fuzz.replay-mismatch",
                       "the failing input of trial " + Twine(f.trial) +
                           " replays to status " +
                           sea::stringifyRunStatus(r.status) + ", not " +
                           sea::stringifyRunStatus(f.status));
      return 1;
    }
  }
  auto where = [](const sea::FuzzFailure &f) {
    std::string at = f.at ? sea::formatLoc(f.at->getLoc()) : "";
    return at.empty() ? std::string("-") : at;
  };
  // `<key>: <runs> trial=<n> [file=<path>] [op=<op> [site=<n>]] at=<where>`
  auto head = [&](StringRef key, const sea::FuzzFailure &f, bool op) {
    os << key << ": " << f.count << " trial=" << f.trial;
    if (!f.file.empty())
      os << " file=" << f.file;
    if (op && f.at) {
      os << " op=" << f.at->getName();
      if (auto site = f.at->getAttrOfType<IntegerAttr>("site"))
        os << " site=" << site.getInt();
    }
    os << " at=" << where(f) << " time=" << format("%.3f", f.seconds) << "\n";
  };
  bool memoryFinding = false;
  for (const sea::FuzzFailure &f : rep->failures)
    if (f.status == sea::RunStatus::AssertFailed)
      head("fuzz.failure", f, false);
  for (const sea::FuzzFailure &f : rep->failures)
    if (f.status == sea::RunStatus::MemoryError) {
      memoryFinding = true;
      head("fuzz.memory-safety", f, true);
      os << "fuzz.memory-safety-message: " << f.message << "\n";
    }
  for (const sea::FuzzFailure &f : rep->memoryChecks) {
    head("fuzz.memory-check", f, true);
    os << "fuzz.memory-check-message: " << f.message << "\n";
  }
  for (const sea::FuzzFailure &f : rep->limits) {
    head("fuzz.limit", f, true);
    os << "fuzz.limit-message: " << f.message << "\n";
  }
  double rate = rep->seconds > 0 ? rep->trials / rep->seconds : 0;
  double stepRate = rep->seconds > 0 ? rep->steps / rep->seconds : 0;
  os << "fuzz.trials: " << rep->trials << " seeds=" << rep->seedTrials
     << " time=" << format("%.3f", rep->seconds)
     << " execs/s=" << format("%.0f", rate) << " steps=" << rep->steps
     << " steps/s=" << format("%.0f", stepRate) << "\n";
  os << "fuzz.ranges: " << rep->ranges.sites
     << " value-sites=" << rep->valueSites << " assumes=" << rep->ranges.assumes
     << " skipped=" << rep->ranges.skipped << " draws=" << rep->rangeDraws
     << " mode="
     << (!fuzzRanges || fuzzRangeShare <= 0 ? "off"
         : fuzzRangeShare >= 1              ? "edge"
                                            : "mix")
     << " share=" << format("%g", fuzzRanges ? double(fuzzRangeShare) : 0.0)
     << " range-trials=" << rep->rangeTrials
     << " unread=" << rep->ranges.unread.size() << "\n";
  os << "fuzz.status:";
  for (sea::RunStatus st :
       {sea::RunStatus::Halted, sea::RunStatus::AssertFailed,
        sea::RunStatus::AssumeBlocked, sea::RunStatus::StepLimit,
        sea::RunStatus::Error})
    os << " " << sea::stringifyRunStatus(st) << "="
       << rep->statusCount[static_cast<unsigned>(st)];
  if (deferMemoryErrors)
    os << " memory-error="
       << rep->statusCount[static_cast<unsigned>(sea::RunStatus::MemoryError)];
  os << "\n";
  if (deferMemoryErrors) {
    // the runs that went past a violation, by how they ended
    uint64_t runs = 0;
    for (uint64_t n : rep->deferredStatusCount)
      runs += n;
    os << "fuzz.deferred: " << runs;
    for (sea::RunStatus st :
         {sea::RunStatus::MemoryError, sea::RunStatus::AssumeBlocked,
          sea::RunStatus::StepLimit, sea::RunStatus::Error})
      os << " " << sea::stringifyRunStatus(st) << "="
         << rep->deferredStatusCount[static_cast<unsigned>(st)];
    os << "\n";
  }
  // of the assume-blocked runs: those blocked right before `assert false`
  // (SeaHorn's export form: they passed the program's check)
  if (rep->assumesBeforeAssertFalse)
    os << "fuzz.blocked-before-assert-false: " << rep->blockedBeforeAssertFalse
       << " assumes=" << rep->assumesBeforeAssertFalse
       << " deferred=" << rep->blockedBeforeAssertFalseDeferred << "\n";
  if (rep->assumptions.anyUse())
    os << "fuzz.assumptions: " << rep->assumptions.runFields(/*withRuns=*/true)
       << "\n";
  os << "fuzz.coverage: blocks=" << rep->blocksHit
     << " blocks-total=" << rep->blocksTotal << " edges=" << rep->edgesHit
     << " assumes=" << rep->assumesPassed
     << " assumes-total=" << rep->assumesTotal << " paths=" << rep->paths;
  if (rep->pathsCapped)
    os << " paths-capped=" << sea::kFuzzPathCap;
  os << "\n";
  unsigned skipped = 0;
  for (const sea::CorpusEntryText &s : seeds)
    skipped += s.skippedLines;
  os << "fuzz.corpus: " << rep->corpusSize << " seeds=" << seeds.size()
     << " skipped-lines=" << skipped << " files=" << rep->filesWritten
     << " dictionary=" << (fuzzDict ? rep->dictionarySize : 0)
     << " keep=" << sea::formatFuzzKeep(fo.keep);
  for (unsigned i = 0; i < sea::kKeepReasons; ++i)
    os << " kept-" << sea::kKeepNames[i] << "=" << rep->keptBy[i];
  if (fo.corpusMax)
    os << " max=" << fo.corpusMax;
  os << " dropped=" << rep->corpusDropped << "\n";
  if (!fo.syncDirs.empty())
    os << "fuzz.sync: imported=" << rep->syncImported
       << " kept=" << rep->syncKept << " skipped=" << rep->syncSkipped
       << " polls=" << rep->syncPolls << " dirs=" << fo.syncDirs.size()
       << " missing=" << rep->syncDirsMissing
       << " period=" << format("%g", fo.syncSeconds) << "\n";
  if (fo.strategy == sea::FuzzStrategy::Mcmc) {
    // the chain: acceptance, restarts, its best state, where it stalls
    // (the gate with the most moves that did not lower the cost)
    const sea::FuzzMcmcStats &m = rep->mcmc;
    std::optional<size_t> stall;
    uint64_t stallMoves = 0;
    for (auto [id, g] : llvm::enumerate(rep->gates))
      if (g.mcmcMoves - g.mcmcImproved > stallMoves) {
        stall = id;
        stallMoves = g.mcmcMoves - g.mcmcImproved;
      }
    os << "fuzz.mcmc: moves=" << m.moves << " accepted=" << m.accepted
       << " uphill=" << m.uphill << " restarts=" << m.restarts
       << " restarts-rejected=" << m.restartsRejected
       << " failure-restarts=" << m.failureRestarts << " best-cost=";
    if (m.bestCost)
      os << *m.bestCost << " best-trial=" << m.bestTrial;
    else
      os << "-";
    os << " stall=";
    if (stall)
      os << *stall << ":" << stallMoves;
    else
      os << "-";
    os << " beta=" << format("%g", fo.mcmcBeta) << " restart=" << fo.mcmcRestart
       << " share=" << format("%g", fo.mcmcShare) << "\n";
  }
  for (auto [op, n] : rep->blocked) {
    std::string at = sea::formatLoc(op->getLoc());
    std::string line;
    raw_string_ostream ls(line);
    ls << "fuzz.blocked: " << n << " op=" << op->getName()
       << " at=" << (at.empty() ? "-" : at);
    emitBlockerLine(out, line, op);
  }
  if (int rc = emitModelCoverage(out, program, *rep, reachable))
    return rc;
  if (reachTargets != sea::ReachKind::Off)
    if (int rc = emitReach(out, targets, rep->reachHits, /*plain=*/false))
      return rc;
  out.flush();
  return memoryFinding ? 4 : 0;
}
/// A JSON array of unsigned numbers.
static std::string jnums(ArrayRef<unsigned> xs) {
  return "[" +
         join(map_range(xs, [](unsigned x) { return sea::out::jnum(x); }),
              ",") +
         "]";
}

static std::string coverageJson(const sea::ServeCoverage &c) {
  return "{\"blocks\":" + sea::out::jnum(c.blocksHit) +
         ",\"blocks_total\":" + sea::out::jnum(c.blocksTotal) +
         ",\"edges\":" + sea::out::jnum(c.edgesHit) +
         ",\"assumes\":" + sea::out::jnum(c.assumesPassed) +
         ",\"assumes_total\":" + sea::out::jnum(c.assumesTotal) + "}";
}

/// Parses one --fuzz-serve request line; `trace` is its trace_sites.
static LogicalResult parseRequest(StringRef line, sea::ServeRequest &req,
                                  bool &trace, std::optional<json::Value> &id,
                                  const sea::SiteNames &names,
                                  std::string &error) {
  Expected<json::Value> v = json::parse(line);
  if (!v) {
    error = "not JSON: " + toString(v.takeError());
    return failure();
  }
  json::Object *o = v->getAsObject();
  if (!o) {
    error = "a request is a JSON object";
    return failure();
  }
  if (json::Value *i = o->get("id"))
    id = *i;
  req.missing = missing;
  trace = false;
  for (auto &[key, val] : *o) {
    if (key == "id")
      continue;
    if (key == "inputs") {
      json::Object *in = val.getAsObject();
      if (!in) {
        error = "\"inputs\" is an object {\"<site>[@<addr>]\": <value>}";
        return failure();
      }
      // sorted keys: the same request gives the same order
      std::vector<std::string> keys;
      for (auto &kv : *in)
        keys.push_back(kv.first.str());
      llvm::sort(keys);
      for (const std::string &k : keys) {
        const json::Value &x = *in->get(k);
        std::string text;
        if (std::optional<StringRef> str = x.getAsString())
          text = str->str();
        else if (std::optional<int64_t> n = x.getAsInteger())
          text = std::to_string(*n);
        else if (std::optional<uint64_t> n = x.getAsUINT64())
          text = std::to_string(*n);
        else {
          error = "input \"" + k +
                  "\": the value is an integer or a string (decimal, "
                  "negative, 0x-hex)";
          return failure();
        }
        sea::Assignment a;
        std::string expected;
        if (failed(sea::parseAssignment(k + "=" + text, a, expected, &names))) {
          error = "bad input \"" + k + "\": " + expected;
          return failure();
        }
        // a name and a number (or two spellings) of one key: one value
        for (const sea::Assignment &b : req.inputs)
          if (b.site == a.site && b.ctx == a.ctx && b.cell == a.cell) {
            error = "input \"" + k +
                    "\": its site is given twice (by name and number)";
            return failure();
          }
        req.inputs.push_back(std::move(a));
      }
      continue;
    }
    if (key == "missing") {
      std::optional<StringRef> m = val.getAsString();
      if (m == "zero")
        req.missing = sea::InputSource::Missing::Zero;
      else if (m == "random")
        req.missing = sea::InputSource::Missing::Random;
      else if (m == "error")
        req.missing = sea::InputSource::Missing::Error;
      else {
        error = "\"missing\" is \"zero\", \"random\" or \"error\"";
        return failure();
      }
      continue;
    }
    if (key == "seed") {
      std::optional<uint64_t> n = val.getAsUINT64();
      if (!n) {
        error = "\"seed\" is a non-negative integer";
        return failure();
      }
      req.seed = *n;
      continue;
    }
    if (key == "trace_sites") {
      std::optional<bool> b = val.getAsBoolean();
      if (!b) {
        error = "\"trace_sites\" is true or false";
        return failure();
      }
      trace = *b;
      continue;
    }
    error = "unknown request field \"" + key.str() +
            "\" (inputs, missing, seed, trace_sites, id)";
    return failure();
  }
  return success();
}

/// sea-run --fuzz-serve (docs/reference/fuzzing.md): one response per
/// request line, flushed; a summary at EOF.
static int runServe(sea::ProgramOp program) {
  if (fuzzTrials || fuzzTime > 0 || trace || !inputs.empty() ||
      !inputFile.empty() || !corpus.empty() || !fuzzOut.empty() || keepGoing ||
      fuzzDict.getNumOccurrences() || fuzzSites ||
      outFormat.getNumOccurrences())
    return fail("--fuzz-serve does not take --fuzz, --fuzz-time, --trace, "
                "--input, --input-file, --corpus, --fuzz-out, --keep-going, "
                "--fuzz-dict, --fuzz-sites or --format (it writes JSON lines)");
  sea::FuzzOptions fo;
  fo.seed = seed;
  fo.maxSteps = maxSteps;
  fo.deferMemoryErrors = deferMemoryErrors;
  fo.addr0IsNull = addr0IsNull;
  fo.memhavocNullNoop = memhavocNull == MemhavocNull::Noop;
  sea::FuzzServer server(program, fo);
  sea::SiteNames siteNames = sea::SiteNames::of(program);
  sea::out::Emitter out(outs(), sea::out::Format::Jsonl);
  uint64_t requests = 0, errors = 0;
  std::string line;
  while (std::getline(std::cin, line)) {
    if (StringRef(line).trim().empty())
      continue;
    ++requests;
    sea::ServeRequest req;
    bool traceSites = false;
    std::optional<json::Value> id;
    std::string error;
    FailureOr<sea::ServeResult> res = failure();
    if (succeeded(parseRequest(line, req, traceSites, id, siteNames, error)))
      res = server.run(req, error);
    if (failed(res)) {
      ++errors;
      sea::out::Record rec("error");
      rec.num("request", requests);
      if (id)
        rec.set("id", formatv("{0}", *id).str());
      rec.str("error", error);
      rec.text = "error: " + error;
      out.emit(rec);
      out.flush();
      continue;
    }
    const sea::RunResult &r = res->run;
    sea::out::Record st = statusRecord(r);
    sea::out::Record rec("response");
    rec.num("request", requests);
    if (id)
      rec.set("id", formatv("{0}", *id).str());
    rec.add(st.fields);
    rec.num("addr0_is_null", r.addr0IsNullUses)
        .num("memhavoc_null_noop", r.memhavocNullNoopUses);
    if (res->blocked) {
      std::string at = sea::formatLoc(r.at->getLoc());
      rec.num("blocked", *res->blocked)
          .str("blocked_at", at.empty() ? "-" : at);
    }
    std::string edges = "[" +
                        join(map_range(res->newEdges,
                                       [](auto e) {
                                         return "[" + sea::out::jnum(e.first) +
                                                "," + sea::out::jnum(e.second) +
                                                "]";
                                       }),
                             ",") +
                        "]";
    rec.set("new", "{\"blocks\":" + jnums(res->newBlocks) + ",\"edges\":" +
                       edges + ",\"assumes\":" + jnums(res->newAssumes) + "}");
    rec.set("coverage", coverageJson(server.coverage()));
    std::vector<std::string> in;
    for (const sea::Assignment &a : res->input)
      in.push_back(sea::formatAssignment(a));
    rec.set("input", sea::out::jstrs(in));
    if (traceSites) {
      std::vector<std::string> reads;
      for (const sea::NondetRead &rd : r.reads)
        reads.push_back(
            "{\"site\":" + sea::out::jnum(rd.site) +
            (rd.ctx.empty()
                 ? std::string()
                 : ",\"ctx\":" + sea::out::jstr(sea::ctxText(rd.ctx))) +
            ",\"width\":" + sea::out::jnum(rd.value.getBitWidth()) +
            ",\"value\":" + sea::out::jint(rd.value) +
            ",\"origin\":" + sea::out::jstr(rd.origin) + "}");
      for (const sea::CellRead &cr : r.cellReads) {
        std::string addr = cr.object.empty()
                               ? sea::out::jint(cr.addr)
                               : sea::out::jstr(cr.object + "+" +
                                                toString(cr.addr, 10, false));
        reads.push_back(
            "{\"site\":" + sea::out::jnum(sea::memSiteOf(cr.siteOp)) +
            (cr.ctx.empty()
                 ? std::string()
                 : ",\"ctx\":" + sea::out::jstr(sea::ctxText(cr.ctx))) +
            ",\"addr\":" + addr +
            ",\"width\":" + sea::out::jnum(cr.value.getBitWidth()) +
            ",\"value\":" + sea::out::jint(cr.value) +
            ",\"origin\":" + sea::out::jstr(cr.origin) + "}");
      }
      rec.set("reads", "[" + join(reads, ",") + "]");
    }
    rec.num("steps", r.steps);
    rec.text = st.text;
    out.emit(rec);
    out.flush();
  }
  sea::out::Record sum("summary");
  sum.num("requests", requests).num("errors", errors);
  sum.set("coverage", coverageJson(server.coverage()));
  sum.text = "fuzz.serve: " + std::to_string(requests) +
             " errors=" + std::to_string(errors);
  out.emit(sum);
  out.flush();
  return 0;
}

int main(int argc, char **argv) {
  InitLLVM y(argc, argv);
  // SEA_LOG / SEA_LOG_FILE, before --log entries override them
  sea::log::init();
  // Repeated warnings are summarized at exit, whatever the exit path.
  struct Summary {
    ~Summary() { sea::diag::printSummary(); }
  } summary;
  sea::setVersionPrinter("sea-run");
  cl::ParseCommandLineOptions(argc, argv, "Run a sea program\n");
  if (agent) {
    sea::printAgentGuide(outs(), agentGuide, argv[0]);
    return 0;
  }
  if (fuzzTime < 0)
    return fail("--fuzz-time must not be negative");
  if (!(fuzzProgress >= 0))
    return fail("--fuzz-progress must not be negative");
  if (!fuzzTrials && fuzzTime <= 0 &&
      (!corpus.empty() || !fuzzOut.empty() || keepGoing ||
       fuzzDict.getNumOccurrences() || fuzzDictShare.getNumOccurrences() ||
       fuzzRanges.getNumOccurrences() || fuzzRangeShare.getNumOccurrences() ||
       fuzzProgress.getNumOccurrences() || !fuzzCoverageOut.empty()))
    return fail("--corpus, --fuzz-out, --fuzz-coverage-out, "
                "--fuzz-progress, --fuzz-dict, --fuzz-dict-share, "
                "--fuzz-ranges, --fuzz-range-share and --keep-going need "
                "--fuzz or --fuzz-time");
  if (fuzzRangeShare.getNumOccurrences() &&
      !(fuzzRangeShare >= 0 && fuzzRangeShare <= 1))
    return fail("--fuzz-range-share must be in [0, 1]");
  if (fuzzRangeShare.getNumOccurrences() && !fuzzRanges)
    return fail("--fuzz-range-share does not go with --fuzz-ranges=false "
                "(give --fuzz-range-share=0 for no range trials)");
  if (fuzzDictShare.getNumOccurrences() &&
      !(fuzzDictShare >= 0 && fuzzDictShare <= 1))
    return fail("--fuzz-dict-share must be in [0, 1]");
  if (fuzzDictShare.getNumOccurrences() && !fuzzDict)
    return fail("--fuzz-dict-share does not go with --fuzz-dict=false "
                "(give --fuzz-dict-share=0 for no dictionary values)");

  bool mcmcOpts = fuzzMcmcBeta.getNumOccurrences() ||
                  fuzzMcmcRestart.getNumOccurrences() ||
                  fuzzMcmcShare.getNumOccurrences();
  if ((fuzzStrategy.getNumOccurrences() || mcmcOpts) && !fuzzTrials &&
      fuzzTime <= 0)
    return fail("--fuzz-strategy and --fuzz-mcmc-* need --fuzz or --fuzz-time");
  if (mcmcOpts && fuzzStrategy != sea::FuzzStrategy::Mcmc)
    return fail("--fuzz-mcmc-beta, --fuzz-mcmc-restart and --fuzz-mcmc-share "
                "need --fuzz-strategy=mcmc");
  if (fuzzStrategy == sea::FuzzStrategy::Mcmc && !fuzzCmp)
    return fail("--fuzz-strategy=mcmc needs the branch distances: not with "
                "--fuzz-cmp=false");
  if (!(fuzzMcmcBeta >= 0))
    return fail("--fuzz-mcmc-beta must not be negative");
  if (!(fuzzMcmcShare >= 0 && fuzzMcmcShare <= 1))
    return fail("--fuzz-mcmc-share must be in [0, 1]");
  if (maxPoisonSets > 65535)
    return fail("--max-poison-sets must be at most 65535 (16-bit set ids)");

  if (fuzzSites &&
      (fuzzTrials || fuzzTime > 0 || !inputs.empty() || !inputFile.empty() ||
       trace || seed.getNumOccurrences() || maxSteps.getNumOccurrences() ||
       deferMemoryErrors.getNumOccurrences()))
    return fail("--fuzz-sites lists the input sites and exits; it does not "
                "take --fuzz, --fuzz-time, --input, --input-file, --trace, "
                "--seed, --max-steps or --defer-memory-errors");

  if (reachTargets != sea::ReachKind::Off &&
      (fuzzServe || fuzzSites || deferMemoryErrors))
    return fail("--reach-targets reports exact runs: not with --fuzz-serve, "
                "--fuzz-sites or --defer-memory-errors (past a substituted "
                "violation a run is not an execution of the program)");
  if ((fuzzCmp.getNumOccurrences() || fuzzGates || !fuzzReachable.empty()) &&
      !fuzzTrials && fuzzTime <= 0)
    return fail("--fuzz-cmp, --fuzz-gates and --fuzz-reachable need --fuzz "
                "or --fuzz-time");
  if (!fuzzReachable.empty() && deferMemoryErrors)
    return fail("--fuzz-reachable compares exact runs with sea-vc --reach: "
                "not with --defer-memory-errors (past a substituted "
                "violation a run is not an execution of the program)");
  if (!reachWitness.empty() &&
      (reachTargets == sea::ReachKind::Off || (!fuzzTrials && fuzzTime <= 0)))
    return fail("--reach-witness needs --reach-targets and --fuzz or "
                "--fuzz-time (a plain run's witness is its input)");

  if (fuzzServe && inputFilename == "-")
    return fail("--fuzz-serve reads requests on stdin; give the program as "
                "a file");

  sea::log::setFormat(outFormat);
  MLIRContext context;
  context.getOrLoadDialect<sea::SeaDialect>();
  context.getOrLoadDialect<sea::imp::SeaImpDialect>();
  OwningOpRef<ModuleOp> module = sea::parseInputFile(inputFilename, &context);
  if (!module)
    return 1;
  // seaimp has no runtime semantics: only its lowering to sea runs
  if (Operation *imp = sea::imp::findSeaImpOp(*module)) {
    sea::diag::error("run.seaimp",
                     "seaimp ops have meaning only through their lowering: "
                     "run sea-opt --sea-lower-seaimp first",
                     imp->getLoc());
    return 1;
  }
  if (printRefs != sea::PrintRefs::AsIs) {
    PassManager pm(&context);
    sea::addPrintRefsPass(pm, printRefs);
    if (failed(pm.run(*module)))
      return 1;
  }

  sea::ProgramOp program;
  for (auto p : module->getOps<sea::ProgramOp>()) {
    if (!programName.empty() && p.getSymName() != programName)
      continue;
    if (program)
      return fail("several programs; pick one with --program");
    program = p;
  }
  if (!program)
    return fail(programName.empty() ? "no sea.program in input"
                                    : "no program named '" + programName + "'");

  if (inputMatch.getNumOccurrences() && inputFile.empty())
    return fail("--input-match applies to --input-file");
  sea::SiteNames siteNames = sea::SiteNames::of(program);
  sea::InputSource source(missing, seed);
  // a site (same context, same cell) given twice, in one file or list or
  // between --input-file and --input, is an error, not last-wins
  using GivenKey = std::tuple<uint64_t, std::string, std::string>;
  // key -> {hand-written, from --input-file}
  std::map<GivenKey, std::pair<bool, bool>> given;
  auto keyText = [](const sea::Assignment &a) {
    std::string k = std::to_string(a.site);
    if (!a.ctx.empty())
      k += "@" + a.ctx;
    if (!a.cell.empty())
      k += "@" + a.cell;
    return k;
  };
  if (!inputFile.empty()) {
    if (sys::fs::is_directory(inputFile))
      return fail("--input-file '" + inputFile +
                  "' is a directory; give one corpus file");
    std::vector<sea::CorpusEntryText> entries;
    std::string error;
    if (failed(sea::readCorpus(inputFile, entries, error,
                               {&siteNames, inputMatch == InputMatch::Callee})))
      return fail(error);
    // a saved run of another program, matched by site number
    if (inputMatch == InputMatch::Site)
      sea::checkInputCallees(siteNames, entries.front());
    // a key given twice is an error unless both lines are records of a
    // saved run (last wins there)
    for (const sea::Assignment &a : entries.front().assignments) {
      GivenKey key{a.site, a.ctx, a.cell};
      auto it = given.find(key);
      if (it != given.end() && (!a.record || it->second.first)) {
        sea::diag::error("interp.input-duplicate",
                         "--input-file gives '" + keyText(a) +
                             "' twice (one value per site, context and "
                             "cell)");
        return 1;
      }
      given[key] = {!a.record, true};
    }
    sea::addAssignments(source, entries.front().assignments);
  }
  // --input takes a comma-separated list; a comma inside a context
  // (`7@[3,0]=v`) is not a separator. An unclosed `[` takes the rest of
  // the list into its entry, which parseAssignment then refuses (no `]`):
  // an error, never a silently lost entry
  for (StringRef list : inputs) {
    SmallVector<StringRef> items;
    unsigned depth = 0;
    size_t start = 0;
    for (size_t i = 0; i <= list.size(); ++i) {
      char c = i < list.size() ? list[i] : ',';
      depth += c == '[';
      depth -= c == ']' && depth;
      // the end closes the last entry, also an unbalanced one (an error
      // of parseAssignment)
      if (i == list.size() || (c == ',' && !depth)) {
        items.push_back(list.slice(start, i));
        start = i + 1;
      }
    }
    for (StringRef in : items) {
      sea::Assignment a;
      std::string expected;
      if (failed(sea::parseAssignment(in, a, expected, &siteNames)))
        return fail("bad --input '" + in + "', " + expected);
      auto it = given.find({a.site, a.ctx, a.cell});
      if (it != given.end()) {
        sea::diag::error("interp.input-duplicate",
                         it->second.second
                             ? "'" + keyText(a) +
                                   "' is given in --input-file and in "
                                   "--input (one value per site, context "
                                   "and cell)"
                             : "--input gives '" + keyText(a) +
                                   "' twice (one value per site, context "
                                   "and cell)");
        return 1;
      }
      given[{a.site, a.ctx, a.cell}] = {true, false};
      sea::addAssignments(source, a);
    }
  }

  if (fuzzServe)
    return runServe(program);
  if (fuzzSites)
    return listSites(program);
  if (fuzzTrials || fuzzTime > 0)
    return runFuzz(program);

  sea::RunOptions options;
  options.maxSteps = maxSteps;
  options.maxPoisonSets = maxPoisonSets;
  options.prints = printMode != sea::PrintMode::Off;
  options.printLimit = printLimit;
  options.deferMemoryErrors = deferMemoryErrors;
  options.addr0IsNull = addr0IsNull;
  options.memhavocNullNoop = memhavocNull == MemhavocNull::Noop;
  sea::out::Emitter out(outs(), outFormat);
  // `value: <op> <loc> : <type> = `
  auto traceHead = [&](Value val, sea::out::Record &rec) {
    raw_string_ostream os(rec.text);
    std::string loc;
    if (Operation *op = val.getDefiningOp()) {
      loc = locText(op->getLoc());
      os << "value: " << op->getName() << " " << loc;
      rec.str("def", op->getName().getStringRef());
    } else {
      loc = locText(val.getLoc());
      os << "value: block-arg " << loc;
      rec.str("def", "block-arg");
    }
    std::string ty;
    raw_string_ostream ts(ty);
    ts << val.getType();
    os << " : " << ty << " = ";
    rec.str("loc", loc).str("type", ty);
  };
  if (trace) {
    options.onValue = [&](Value val, const APInt &v) {
      if (isa<sea::AddrType>(val.getType()))
        return; // with its pointer token (onPointer)
      sea::out::Record rec("value");
      traceHead(val, rec);
      rec.text += toString(v, 10, /*Signed=*/false);
      rec.integer("value", v);
      out.emit(rec);
    };
    options.onPointer = [&](Value val, const APInt *bits,
                            const std::string &token) {
      sea::out::Record rec("value");
      traceHead(val, rec);
      if (bits) {
        rec.text += toString(*bits, 10, /*Signed=*/false) + " ptr=" + token;
        rec.integer("value", *bits);
      } else {
        rec.text += token;
      }
      rec.str("ptr", token);
      out.emit(rec);
    };
  }

  // --reach-targets: the targets the run reaches the top of
  std::vector<sea::ReachTarget> targets;
  std::vector<sea::ReachHit> hits;
  if (reachTargets != sea::ReachKind::Off) {
    targets = sea::collectReachTargets(program, reachTargets);
    hits.resize(targets.size());
    llvm::DenseMap<Operation *, size_t> index;
    for (auto [k, t] : llvm::enumerate(targets))
      index[t.op] = k;
    options.onOp = [&, index](Operation &op, auto) {
      if (auto it = index.find(&op); it != index.end())
        hits[it->second].trial = 1;
    };
  }

  sea::RunResult r = sea::interpret(program, source, options);

  printRun(out, program, r);
  if (reachTargets != sea::ReachKind::Off) {
    for (sea::ReachHit &h : hits)
      if (h.trial) {
        h.addr0IsNullUses = r.addr0IsNullUses;
        h.memhavocNullNoopUses = r.memhavocNullNoopUses;
      }
    if (int rc = emitReach(out, targets, hits, /*plain=*/true))
      return rc;
  }
  out.flush();
  if (r.status == sea::RunStatus::Error) {
    sea::diag::error("interp.stopped", "the interpreter stopped: " + r.message,
                     r.at ? std::optional<Location>(r.at->getLoc())
                          : std::nullopt);
    return 1;
  }
  return r.status == sea::RunStatus::MemoryError ? 4 : 0;
}
