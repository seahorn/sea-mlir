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

#include "AgentGuideText.h"

#include "sea/Dialect/Sea/FpOps.h"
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
#include "sea/Transforms/InlineProcs.h"
#include "sea/Transforms/Link.h"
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
#include <map>
#include <set>
#include <string>

using namespace mlir;
using namespace llvm;

// The --help categories: one per docs page docs/agents/sea-run/<name>.md
// (the option details); --agent gives the workflows
// (tools/sea-run/AgentGuideText.h).
static cl::OptionCategory
    catRun("run: inputs and the run (docs/agents/sea-run/run.md)");
static cl::OptionCategory catMemory(
    "memory: abstract programs, memory safety (docs/agents/sea-run/memory.md)");
static cl::OptionCategory
    catOutput("output: output, prints, logs (docs/agents/sea-run/output.md)");
static cl::OptionCategory
    catFuzz("fuzz: fuzzing campaigns (docs/agents/sea-run/fuzz.md)");
static cl::OptionCategory catSteer(
    "steer: corpus, strategy, model coverage (docs/agents/sea-run/steer.md)");
static cl::OptionCategory
    catReach("reach: reach targets (docs/agents/sea-run/reach.md)");
static cl::OptionCategory
    catServe("serve: runs driven over stdin (docs/agents/sea-run/serve.md)");

static cl::opt<std::string>
    inputFilename(cl::Positional, cl::desc("<input .mlir>"), cl::init("-"));

static cl::opt<std::string>
    programName("program", cl::desc("Program to run; default: the only one"),
                cl::value_desc("name"), cl::cat(catRun));

static cl::list<std::string> linkFiles(
    "link",
    cl::desc("Side file of sea.func macros to link (repeatable); default none"),
    cl::value_desc("file"), cl::cat(catRun));

static cl::opt<bool> linkOverrideUf(
    "link-override-uf",
    cl::desc("With --link: a definition replaces a sea.uf declaration of its "
             "name (warning link.uf-overridden); axioms over it are "
             "proved as lemmas against the body (sea-vc); default off: "
             "link.uf-defined"),
    cl::cat(catRun));

/// ` --link=<file>` per side file: part of the input a replay names.
static std::string linkOptions() {
  std::string s;
  for (const std::string &f : linkFiles)
    s += " --link=" + f;
  if (linkOverrideUf && !linkFiles.empty())
    s += " --link-override-uf";
  return s;
}

static cl::list<std::string>
    inputs("input",
           cl::desc("Value of a nondet site or memory cell, "
                    "<site>[@<cell>]=<v>,...; default none"),
           cl::value_desc("site[@addr]=value"), cl::cat(catRun));

static cl::opt<sea::InputSource::Missing> missing(
    "missing",
    cl::desc("What a site, cell or sea.uf call without an input gets; "
             "default error"),
    cl::init(sea::InputSource::Missing::Error),
    cl::values(clEnumValN(sea::InputSource::Missing::Error, "error",
                          "stop with an error (default)"),
               clEnumValN(sea::InputSource::Missing::Zero, "zero", "zero"),
               clEnumValN(sea::InputSource::Missing::Random, "random",
                          "a random value (see --seed)")),
    cl::cat(catRun));

static cl::opt<uint64_t>
    seed("seed", cl::desc("Seed of --missing=random and --fuzz; default 0"),
         cl::init(0), cl::cat(catRun));

static cl::opt<uint64_t>
    maxSteps("max-steps",
             cl::desc("Step limit of a run (of each --fuzz trial); "
                      "default 1000000"),
             cl::init(1'000'000), cl::cat(catRun));

// a test knob: the cap on distinct sets of broken ptr.index promises
// (RunOptions::maxPoisonSets), lowered to reach its Limit error cheaply
static cl::opt<uint64_t> maxPoisonSets(
    "max-poison-sets",
    cl::desc("Most distinct sets of broken ptr.index promises a run "
             "tracks (past it: a limit error); default 65535, the most"),
    cl::init(65535), cl::Hidden, cl::cat(catRun));

static cl::opt<bool> trace("trace",
                           cl::desc("Print every computed value; default off"),
                           cl::init(false), cl::cat(catRun));

static cl::opt<sea::PrintMode> printMode(
    "print",
    cl::desc("Output of the program's print ops (sea.print*); default lines"),
    cl::init(sea::PrintMode::Lines),
    cl::values(clEnumValN(sea::PrintMode::Lines, "lines",
                          "one `print:` line each (default)"),
               clEnumValN(sea::PrintMode::Tree, "tree", "indented by scope"),
               clEnumValN(sea::PrintMode::Off, "off", "none")),
    cl::cat(catOutput));

static cl::opt<uint64_t>
    printLimit("print-limit",
               cl::desc("At most this many print lines (0: no limit); "
                        "default 1000"),
               cl::init(1000), cl::cat(catOutput));

static cl::opt<bool>
    printLocs("print-locs",
              cl::desc("Append at=<file:line:col> [at_name=<name>] "
                       "to print lines; default off"),
              cl::init(false), cl::cat(catOutput));

static cl::opt<sea::PrintRefs> printRefs(
    "print-refs", cl::desc("Convert the program's prints first; default asis"),
    cl::init(sea::PrintRefs::AsIs),
    cl::values(clEnumValN(sea::PrintRefs::AsIs, "asis", "as written (default)"),
               clEnumValN(sea::PrintRefs::Weak, "weak",
                          "by name (sea-print-weaken)"),
               clEnumValN(sea::PrintRefs::Strong, "strong",
                          "SSA operands (sea-print-strengthen)")),
    cl::cat(catOutput));

static cl::opt<sea::out::Format>
    outFormat("format", cl::desc("Output format of stdout; default text"),
              cl::init(sea::out::Format::Text),
              cl::values(clEnumValN(sea::out::Format::Text, "text",
                                    "`key: value` lines (default)"),
                         clEnumValN(sea::out::Format::Jsonl, "jsonl",
                                    "one JSON object per line")),
              cl::cat(catOutput));

static cl::opt<std::string>
    inputFile("input-file",
              cl::desc("Inputs from a corpus file or a saved text run "
                       "(nondet: / memread: lines); default none"),
              cl::value_desc("file"), cl::cat(catRun));

enum class InputMatch { Site, Callee };
static cl::opt<InputMatch> inputMatch(
    "input-match",
    cl::desc("How --input-file's nondet: lines name their site; default site"),
    cl::init(InputMatch::Site),
    cl::values(clEnumValN(InputMatch::Site, "site", "by site= (default)"),
               clEnumValN(InputMatch::Callee, "callee",
                          "by callee= (a saved run of another program)")),
    cl::cat(catRun));

static cl::opt<uint64_t>
    fuzzTrials("fuzz",
               cl::desc("Fuzz: run this many trials on generated inputs; "
                        "default 0 (no fuzzing)"),
               cl::value_desc("N"), cl::init(0), cl::cat(catFuzz));

static cl::opt<double>
    fuzzTime("fuzz-time",
             cl::desc("Fuzz for at most this many seconds; default 0 (no "
                      "bound)"),
             cl::value_desc("S"), cl::init(0), cl::cat(catFuzz));

static cl::list<std::string>
    corpus("corpus",
           cl::desc("Fuzz: seed inputs, corpus files or directories of "
                    "them, run first; default none"),
           cl::value_desc("dir|file"), cl::CommaSeparated, cl::cat(catFuzz));

static cl::opt<std::string>
    fuzzOut("fuzz-out",
            cl::desc("Fuzz: write failing and new-coverage inputs to this "
                     "new or empty directory; default none"),
            cl::value_desc("dir"), cl::cat(catFuzz));

static cl::opt<double> fuzzProgress(
    "fuzz-progress",
    cl::desc("Fuzz: a fuzz.progress line every S seconds; default 0 (none)"),
    cl::value_desc("S"), cl::init(0), cl::cat(catFuzz));

static cl::opt<std::string> fuzzCoverageOut(
    "fuzz-coverage-out",
    cl::desc("Fuzz: write the covered ids to this file at the end; default "
             "none"),
    cl::value_desc("file"), cl::cat(catFuzz));

static cl::opt<bool>
    fuzzCmp("fuzz-cmp",
            cl::desc("Fuzz: comparison coverage and branch distances (a "
                     "measure); default on"),
            cl::init(true), cl::cat(catSteer));

static cl::opt<std::string>
    fuzzKeep("fuzz-keep",
             cl::desc("Fuzz: why a trial joins the corpus: blocks, cmp, "
                      "frontier, all; default blocks"),
             cl::value_desc("reason,..."), cl::init("blocks"),
             cl::cat(catSteer));

static cl::opt<uint64_t>
    fuzzCorpusMax("fuzz-corpus-max",
                  cl::desc("Fuzz: at most this many corpus entries; default "
                           "0 (no bound)"),
                  cl::value_desc("N"), cl::init(0), cl::cat(catSteer));

static cl::list<std::string> fuzzSync(
    "fuzz-sync",
    cl::desc("Fuzz: run the new-coverage files of these peers' --fuzz-out "
             "dirs as trials; default none"),
    cl::value_desc("dir,..."), cl::CommaSeparated, cl::cat(catSteer));

static cl::opt<double> fuzzSyncPeriod(
    "fuzz-sync-period",
    cl::desc("Fuzz: seconds between two reads of the --fuzz-sync "
             "directories; default 5 (not tuned)"),
    cl::value_desc("S"), cl::init(5), cl::Hidden, cl::cat(catSteer));

static cl::opt<bool>
    fuzzGates("fuzz-gates",
              cl::desc("Fuzz: one fuzz.gate line per sea.assume / "
                       "sea.unreachable; default off"),
              cl::init(false), cl::cat(catSteer));

static cl::opt<std::string> fuzzReachable(
    "fuzz-reachable",
    cl::desc("Fuzz: coverage of the blocks a `sea-vc --reach=blocks` output "
             "calls reachable; default none"),
    cl::value_desc("file"), cl::cat(catSteer));

static cl::opt<bool>
    fuzzDict("fuzz-dict",
             cl::desc("Fuzz with the dictionary of the program's constants; "
                      "default on"),
             cl::init(true), cl::cat(catFuzz));

static cl::opt<double> fuzzDictShare(
    "fuzz-dict-share",
    cl::desc("Fuzz: probability of a dictionary value; default unset (1/2 "
             "of fresh values, 1/5 of mutations)"),
    cl::value_desc("P"), cl::cat(catFuzz));

static cl::opt<bool>
    fuzzRanges("fuzz-ranges",
               cl::desc("Fuzz: draw an assume-bounded site's values from its "
                        "range; default on"),
               cl::init(true), cl::cat(catFuzz));

static cl::opt<double> fuzzRangeShare(
    "fuzz-range-share",
    cl::desc("Fuzz: probability that a trial uses range draws; default 0.5"),
    cl::value_desc("P"), cl::init(0.5), cl::cat(catFuzz));

static cl::opt<sea::FuzzStrategy> fuzzStrategy(
    "fuzz-strategy",
    cl::desc("Fuzz: how a trial after the seeds gets its input; default "
             "corpus"),
    cl::values(clEnumValN(sea::FuzzStrategy::Corpus, "corpus",
                          "a mutated corpus entry (default)"),
               clEnumValN(sea::FuzzStrategy::Mcmc, "mcmc",
                          "a chain led by a cost (branch distance)")),
    cl::init(sea::FuzzStrategy::Corpus), cl::cat(catSteer));

static cl::opt<double>
    fuzzMcmcBeta("fuzz-mcmc-beta",
                 cl::desc("Fuzz, mcmc: accept a cost rise d with probability "
                          "exp(-B * d); default 1 (not tuned)"),
                 cl::value_desc("B"), cl::init(1), cl::cat(catSteer));

static cl::opt<uint64_t> fuzzMcmcRestart(
    "fuzz-mcmc-restart",
    cl::desc("Fuzz, mcmc: restart after N moves without a new best (0: "
             "never); default 1000"),
    cl::value_desc("N"), cl::init(1000), cl::cat(catSteer));

static cl::opt<double>
    fuzzMcmcShare("fuzz-mcmc-share",
                  cl::desc("Fuzz, mcmc: probability that a trial is a chain "
                           "move; default 1"),
                  cl::value_desc("P"), cl::init(1), cl::cat(catSteer));

static cl::opt<bool>
    keepGoing("keep-going",
              cl::desc("Fuzz past the first failure, counting failures; "
                       "default off"),
              cl::init(false), cl::cat(catFuzz));

static cl::opt<bool> deferMemoryErrors(
    "defer-memory-errors",
    cl::desc("Go on past a memory-safety violation; a finding (exit 4) only "
             "if the run then ends or fails; default off"),
    cl::init(false), cl::cat(catMemory));

static cl::opt<bool>
    addr0IsNull("addr0-is-null",
                cl::desc("The named assumption: address 0 is null (=false: "
                         "such steps stop the run); default on"),
                cl::init(true), cl::cat(catMemory));

enum class MemhavocNull { Noop, Error };
static cl::opt<MemhavocNull> memhavocNull(
    "memhavoc-null",
    cl::desc("sea.memhavoc of null in an abstract program; default noop (an "
             "open decision, counted)"),
    cl::values(clEnumValN(MemhavocNull::Noop, "noop", "a no-op"),
               clEnumValN(MemhavocNull::Error, "error",
                          "a memory-safety error")),
    cl::init(MemhavocNull::Noop), cl::cat(catMemory));

static cl::opt<bool>
    fuzzSites("fuzz-sites",
              cl::desc("List the input sites, assumes and ranges, and exit; "
                       "default off"),
              cl::init(false), cl::cat(catFuzz));

static cl::opt<bool>
    fuzzServe("fuzz-serve",
              cl::desc("Serve runs: one JSON request per stdin line, one "
                       "response per line; default off"),
              cl::init(false), cl::cat(catServe));

static cl::opt<std::string> reachTargetsOpt(
    "reach-targets",
    cl::desc("Report the sea-vc --reach targets the run or the trials "
             "reached; kinds (comma list): checks, blocks, covers; alone: "
             "checks,covers; default off"),
    cl::init(""), cl::ValueOptional, cl::value_desc("kinds"),
    cl::cat(catReach));
// the kinds --reach-targets selects (none: off)
static sea::ReachKinds reachTargets;

static cl::opt<std::string> reachWitness(
    "reach-witness",
    cl::desc("With --fuzz --reach-targets: each target's first inputs to "
             "<dir>/reach-<k>.txt; default none"),
    cl::value_desc("dir"), cl::cat(catReach));

// --agent: the router; --agent=<topic>: one workflow topic; --agent=all:
// everything (tools/sea-run/AgentGuideText.h)
static cl::opt<std::string> agent(
    "agent",
    cl::desc(
        "Print the agent guide (=<topic>: one topic) and exit; default none"),
    cl::ValueOptional, cl::value_desc("topic"), cl::cat(catOutput));

// --help: the pointer to --agent first (the overview) and last
static const std::string helpOverview =
    "Run a sea program on concrete inputs, or fuzz it\n\n" +
    sea::agentPointer("sea-run") +
    "\nOption details: docs/agents/sea-run/<category>.md (the category "
    "headings below; --help-hidden: every option).\n";
static const std::string helpEpilogue =
    "\n" + sea::agentPointer("sea-run") + "\n";
static cl::extrahelp helpMore(helpEpilogue.c_str());

static int fail(const Twine &msg) {
  sea::diag::toolError("sea-run", msg);
  return 1;
}

static std::string locText(Location l) {
  std::string t;
  raw_string_ostream os(t);
  os << l;
  return t;
}

static sea::out::Record statusRecord(const sea::RunResult &r);

/// A row of an overridden function (--link-override-uf: its definition
/// replaced a sea.uf declaration) the body does not compute: the warning
/// interp.fn-row-overridden-differs, with the float forms for float types.
static void warnDifferingFnRows(const sea::RunResult &r) {
  for (const sea::FnRowCheck &c : r.fnRows) {
    if (c.row == c.body)
      continue;
    auto call = llvm::cast<sea::CallOp>(c.op);
    const std::string fn = call.getCallee().str();
    auto dec = [](const llvm::APInt &v) {
      return llvm::toString(v, 10, /*Signed=*/false);
    };
    std::string msg = "drop the input row fn." + fn + "@" +
                      sea::ufArgsKey(c.args) + "=" + dec(c.row) +
                      " or change the body of @" + fn +
                      ": the row differs from the body, which computes " +
                      dec(c.body) + " at argument " + sea::ufArgsKey(c.args) +
                      ", and the run uses the body's value, so a "
                      "counterexample that relied on the row is not "
                      "reproduced";
    sea::UfRead u{c.op, c.args, c.row, ""};
    bool hasFloat = false;
    std::string rowF = sea::ufCallText(u, fn, c.row, &hasFloat);
    if (hasFloat) {
      std::string bodyF = sea::ufCallText(u, fn, c.body);
      msg += " (row " + rowF + ", body " + bodyF + ")";
      // two NaNs print alike: their bits tell them apart
      if (StringRef(rowF).ends_with("=nan") &&
          StringRef(bodyF).ends_with("=nan"))
        msg += " bits 0x" + llvm::toString(c.row, 16, false) + " vs 0x" +
               llvm::toString(c.body, 16, false);
    }
    sea::diag::warn("interp.fn-row-overridden-differs", msg, c.op->getLoc());
  }
}

/// The `fnrows:` line: `overridden=<f>[,<g>...] agree=<n> differ=<n>
/// unused=<n>`, for the functions of \p given (rows from --input /
/// --input-file) that a definition replaced (--link-override-uf); none
/// when no such row was given. agree and differ count the rows the run
/// reached (RunResult::fnRows), unused the others.
static void emitFnRowsSummary(sea::out::Emitter &out, sea::ProgramOp program,
                              const sea::RunResult &r,
                              llvm::ArrayRef<sea::Assignment> given) {
  auto module = program->getParentOfType<ModuleOp>();
  if (!module)
    return;
  std::string names;
  std::set<std::pair<std::string, std::string>> reached;
  for (const sea::FnRowCheck &c : r.fnRows)
    reached.emplace(llvm::cast<sea::CallOp>(c.op).getCallee().str(),
                    sea::ufArgsKey(c.args));
  unsigned agree = 0, differ = 0, unused = 0;
  std::set<std::string> fns;
  std::set<std::pair<std::string, std::string>> counted;
  for (const sea::Assignment &a : given) {
    auto f = module.lookupSymbol<sea::FuncOp>(a.fn);
    if (!f || f.isExternal() || !f->hasAttr(sea::kUfOverriddenAttrName) ||
        !counted.emplace(a.fn, a.cell).second)
      continue;
    if (fns.insert(a.fn).second)
      names += (names.empty() ? "" : ",") + a.fn;
    unused += !reached.count({a.fn, a.cell});
  }
  for (const sea::FnRowCheck &c : r.fnRows)
    (c.row == c.body ? agree : differ) += 1;
  if (fns.empty())
    return;
  sea::out::Record rec("fnrows");
  rec.str("overridden", names)
      .num("agree", agree)
      .num("differ", differ)
      .num("unused", unused);
  rec.text = "fnrows: overridden=" + names + " agree=" + std::to_string(agree) +
             " differ=" + std::to_string(differ) +
             " unused=" + std::to_string(unused);
  out.emit(rec);
}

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
  // the environment of a run that executed an FP op (FloatingPoint.md, 6)
  if (r.fpEnv) {
    sea::out::Record rec("fp.env");
    rec.str("env", *r.fpEnv);
    rec.text = "fp.env: " + *r.fpEnv;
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
  // the values of sea.uf functions (docs/design/UninterpretedFunctions.md,
  // section 7) and of bounded math ops other than the reference
  // (FpMath.md, 6.2): one per function and argument tuple
  for (sea::out::Record &rec : sea::fnvalRecords(r.ufReads, nullptr,
                                                 /*calls=*/true,
                                                 /*math=*/true))
    out.emit(rec);
  // per bounded math function executed: its distinct arguments, and how
  // many values came from input rows and from --missing=random (the rest
  // are the reference)
  {
    struct Table {
      std::set<std::string> args;
      unsigned input = 0, random = 0;
    };
    std::vector<std::string> order;
    std::map<std::string, Table> tables;
    for (const sea::UfRead &u : r.ufReads) {
      if (!sea::isFpMathUf(u.op) || !sea::fpUlpOf(u.op))
        continue;
      std::string fn = sea::ufNameOf(u.op);
      auto [it, fresh] = tables.try_emplace(fn);
      if (fresh)
        order.push_back(fn);
      if (!it->second.args.insert(sea::ufArgsKey(u.args)).second)
        continue;
      it->second.input += u.origin == "input";
      it->second.random += u.origin == "random";
    }
    for (const std::string &fn : order) {
      const Table &t = tables[fn];
      sea::out::Record rec("fp.table");
      rec.str("fn", fn)
          .num("rows", t.args.size())
          .num("input", t.input)
          .num("random", t.random);
      rec.text = "fp.table: fn=" + fn +
                 " rows=" + std::to_string(t.args.size()) +
                 " input=" + std::to_string(t.input) +
                 " random=" + std::to_string(t.random);
      out.emit(rec);
    }
  }
  sea::printPrintRecords(out, r, printMode, printLocs);
  // the covers the run reached with their condition 1, in the order of the
  // first such hit
  for (const auto &[op, hits] : r.covers) {
    sea::out::Record rec("cover");
    std::string at = sea::formatLoc(op->getLoc());
    rec.text = "cover: " + (at.empty() ? std::string("-") : at) +
               " hits=" + std::to_string(hits);
    sea::addLocFields(rec, "at", op->getLoc());
    rec.num("hits", hits);
    out.emit(rec);
  }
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
                linkOptions() +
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

/// Reads the block targets of `sea-vc --reach` output (text) whose kinds
/// include blocks (`--reach=blocks`, `--reach=checks,blocks`): the `reach:`
/// lines with op=block; the lines of check targets are skipped. Kinds
/// failures and covers are refused: their splits add blocks the program
/// does not have. Every block id must be a block target of `program`:
/// another program or lowering is an error, not a partial match.
static LogicalResult readReachable(StringRef path, sea::ProgramOp program,
                                   ReachableBlocks &out, std::string &error) {
  auto buf = MemoryBuffer::getFile(path, /*IsText=*/true);
  if (!buf) {
    error = "cannot read --fuzz-reachable file '" + path.str() +
            "': " + buf.getError().message();
    return failure();
  }
  sea::ReachKinds blocks;
  blocks.blocks = true;
  out.targets = sea::collectReachTargets(program, blocks);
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
    if (line.starts_with("reach.config:")) {
      StringRef kind;
      SmallVector<StringRef> fields;
      line.split(fields, ' ', -1, /*KeepEmpty=*/false);
      for (StringRef f : fields)
        if (f.consume_front("kind="))
          kind = f;
      sea::ReachKinds listed;
      std::string kindError;
      if (!sea::parseReachKinds(kind, listed, kindError) || !listed.blocks) {
        error = path.str() + ":" + std::to_string(lineNo) +
                ": not the output of sea-vc --reach=blocks (" + line.str() +
                ")";
        return failure();
      }
      if (listed.failures || listed.covers) {
        error = path.str() + ":" + std::to_string(lineNo) +
                ": the blocks of sea-vc --reach with kind failures or "
                "covers are those of a program split at its asserts or "
                "covers, not of this one: run sea-vc --reach=blocks (" +
                line.str() + ")";
        return failure();
      }
    }
    if (!line.consume_front("reach: "))
      continue;
    SmallVector<StringRef> toks;
    line.split(toks, ' ', -1, /*KeepEmpty=*/false);
    if (toks.size() < 3 || !toks[2].starts_with("op=")) {
      error = path.str() + ":" + std::to_string(lineNo) +
              ": expected `reach: <id> <status> op=<op> ...` "
              "(sea-vc --reach=blocks)";
      return failure();
    }
    if (toks[2] != "op=block")
      continue;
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
  // the fuzzer's block ids (sea::cfgBlockIds)
  llvm::DenseMap<Block *, unsigned> blockId = sea::cfgBlockIds(program);
  unsigned nReach = 0, nCov = 0, nUnreach = 0, nUnknown = 0, nUnlisted = 0,
           nUnknownCov = 0;
  std::vector<size_t> uncovered;
  for (auto [i, t] : llvm::enumerate(reachable.targets)) {
    bool cov = covered[blockId.at(t.op->getBlock())];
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
  if (reachTargets.any()) {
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
    options.recordUfReads = true;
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
  // a counterexample to a lemma (docs/design/Lemmas.md, "sea-run")
  for (const sea::FuzzFailure &f : rep->failures)
    if (f.status == sea::RunStatus::LemmaViolated) {
      head("fuzz.lemma-violated", f, false);
      os << "fuzz.lemma-violated-message: " << f.message << "\n";
    }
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
  // only when there are any: the line is unchanged for programs without
  // lemmas
  if (uint64_t n = rep->statusCount[static_cast<unsigned>(
          sea::RunStatus::LemmaViolated)])
    os << " lemma-violated=" << n;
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
  if (reachTargets.any())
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
          if (b.site == a.site && b.ctx == a.ctx && b.cell == a.cell &&
              b.fn == a.fn) {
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
  std::string mapError;
  FailureOr<std::unique_ptr<sea::FuzzServer>> created =
      sea::FuzzServer::create(program, fo, mapError);
  if (failed(created))
    return fail(mapError);
  sea::FuzzServer &server = **created;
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
        .num("memhavoc_null_noop", r.memhavocNullNoopUses)
        .num("fp_nan_bits", r.fpNanBitsUses)
        .num("fp_to_int_in_range", r.fpToIntInRangeUses);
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
  // the library's options: --log / --log-file under output, one line
  // each (the full text: docs/agents/sea-run/output.md); LLVM's --color
  // hidden (no behaviour changes)
  for (auto &[name, opt] : cl::getRegisteredOptions()) {
    if (name == "log" || name == "log-file")
      opt->addCategory(catOutput);
    if (name == "log")
      opt->setDescription("Select logs: <tag|prefix.*|*>[:level],... "
                          "(--log=help lists the tags); default none");
    else if (name == "log-file")
      opt->setDescription("Append log events to this file instead of "
                          "stderr (also SEA_LOG_FILE); default stderr");
    else if (name == "color")
      opt->setHiddenFlag(cl::Hidden);
  }
  // diagnostics follow --format from the start (jsonl: diag records),
  // usage errors included: the command line's, read before it is parsed
  sea::diag::setFormat(
      sea::diag::formatOption(ArrayRef<const char *>(argv + 1, argv + argc))
          .value_or(sea::out::Format::Text));
  // a usage error points to the guide as well
  if (!sea::diag::parseCommandLine(argc, argv, helpOverview, "sea-run",
                                   "sea-run: " + sea::agentPointer("sea-run") +
                                       " Options: sea-run --help."))
    return 1;
  // the parsed --format (the pre-scan's choice, unless it misread one)
  sea::diag::setFormat(outFormat);
  if (agent.getNumOccurrences()) {
    sea::AgentGuide guide{"sea-run", searun::kAgentRouter,
                          searun::kAgentTopics};
    return sea::runAgentGuide(outs(), errs(), guide, agent, argv[0]);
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

  if (reachTargetsOpt.getNumOccurrences() && reachTargetsOpt != "off") {
    std::string error;
    if (reachTargetsOpt.empty())
      reachTargets.checks = reachTargets.covers = true;
    else if (!sea::parseReachKinds(reachTargetsOpt, reachTargets, error))
      return fail("--reach-targets: " + error);
    // an assert's failure is a target of the program after
    // sea-split-assert-failures (sea-vc --reach-failures), not of the input
    if (reachTargets.failures)
      return fail("--reach-targets: kind failures (also in `all`) is a "
                  "target of sea-vc's reach lowering (--reach-failures); "
                  "sea-run takes checks, blocks, covers");
  }
  if (reachTargets.any() && (fuzzServe || fuzzSites || deferMemoryErrors))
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
      (!reachTargets.any() || (!fuzzTrials && fuzzTime <= 0)))
    return fail("--reach-witness needs --reach-targets and --fuzz or "
                "--fuzz-time (a plain run's witness is its input)");

  if (fuzzServe && inputFilename == "-")
    return fail("--fuzz-serve reads requests on stdin; give the program as "
                "a file");

  sea::log::setFormat(outFormat);
  MLIRContext context;
  // under --format=jsonl, the errors it prints are diag records
  sea::diag::handleMlirDiagnostics(context);
  context.getOrLoadDialect<sea::SeaDialect>();
  context.getOrLoadDialect<sea::imp::SeaImpDialect>();
  // with --link the input may call macros of a side file: verified once
  // linked (sea::linkFiles, PureFunctions.md, section 4)
  OwningOpRef<ModuleOp> module =
      sea::parseInputFile(inputFilename, &context, nullptr, linkFiles.empty());
  if (!module)
    return 1;
  if (!linkFiles.empty() &&
      failed(sea::linkFiles(*module, linkFiles, linkOverrideUf)))
    return 1;
  // procedures: every seaimp.call inlined, the procedures dropped, before
  // anything else reads the module, as sea-vc does (the same function, so
  // the copies' sites are numbered alike; docs/design/Procedures.md)
  if (failed(sea::inlineProcs(*module)))
    return 1;
  // a call of an undefined declaration, anywhere in the module: bad input,
  // once, before any run, fuzz trial or served request (sea-vc refuses
  // the same module, call.undefined)
  if (failed(sea::checkUndefinedCalls(*module, "interp.call-undefined")))
    return 1;
  // seaimp runs through its elaboration (docs/design/Procedures.md, section
  // 4): the procedures inlined above, sea-lower-seaimp on every program,
  // then the run of the result. No
  // lcssa / unroll: the interpreter runs loops itself, with the contexts
  // sea-unroll would give. One program at a time, in module order.
  if (sea::imp::findSeaImpOp(*module)) {
    PassManager pm(&context, sea::ProgramOp::getOperationName());
    pm.addPass(sea::createLowerSeaImpPass());
    for (auto p : module->getOps<sea::ProgramOp>())
      if (failed(pm.run(p)))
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
  using GivenKey = std::tuple<uint64_t, std::string, std::string, std::string>;
  // key -> {hand-written, from --input-file}
  std::map<GivenKey, std::pair<bool, bool>> given;
  auto keyText = [](const sea::Assignment &a) {
    if (!a.fn.empty())
      return "fn." + a.fn + "@" + a.cell;
    std::string k = std::to_string(a.site);
    if (!a.ctx.empty())
      k += "@" + a.ctx;
    if (!a.cell.empty())
      k += "@" + a.cell;
    return k;
  };
  // memread records of a placed run keyed by obj= (parseCorpusText)
  unsigned placedReads = 0;
  // the rows of sea.uf functions given (fnRowsSummary: those of overridden
  // functions are compared with the body's values)
  std::vector<sea::Assignment> givenFnRows;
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
      std::string why, kind;
      if (!a.fn.empty() && failed(sea::ufRowWidth(program, a, why, &kind))) {
        sea::diag::error(kind, "--input-file: " + why);
        return 1;
      }
      GivenKey key{a.site, a.ctx, a.cell, a.fn};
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
    for (const sea::Assignment &a : entries.front().assignments)
      if (!a.fn.empty())
        givenFnRows.push_back(a);
    placedReads = entries.front().placedReads;
  }
  // --input takes a comma-separated list; a comma inside a context
  // (`7@[3,0]=v`) is not a separator, nor one between the arguments of a
  // sea.uf row (`fn.f@1,2=3`: in an entry starting with `fn.`, before its
  // `=`). An unclosed `[` takes the rest of the list into its entry, which
  // parseAssignment then refuses (no `]`): an error, never a silently lost
  // entry
  for (StringRef list : inputs) {
    SmallVector<StringRef> items;
    unsigned depth = 0;
    size_t start = 0;
    for (size_t i = 0; i <= list.size(); ++i) {
      char c = i < list.size() ? list[i] : ',';
      depth += c == '[';
      depth -= c == ']' && depth;
      StringRef entry = list.slice(start, i);
      if (i < list.size() && c == ',' && entry.starts_with("fn.") &&
          !entry.contains('='))
        continue;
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
      std::string kind;
      if (!a.fn.empty() &&
          failed(sea::ufRowWidth(program, a, expected, &kind))) {
        sea::diag::error(kind, "--input: " + expected);
        return 1;
      }
      auto it = given.find({a.site, a.ctx, a.cell, a.fn});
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
      given[{a.site, a.ctx, a.cell, a.fn}] = {true, false};
      sea::addAssignments(source, a);
      if (!a.fn.empty())
        givenFnRows.push_back(a);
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
  // the sea.uf values the run took (fnval: lines, a saved run replays)
  options.recordUfReads = true;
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
  if (reachTargets.any()) {
    targets = sea::collectReachTargets(program, reachTargets);
    hits.resize(targets.size());
    llvm::DenseMap<Operation *, SmallVector<size_t, 1>> index;
    for (auto [k, t] : llvm::enumerate(targets))
      index[t.op].push_back(k);
    // a cover: reached with its condition 1
    options.onOp = [&, index](Operation &op, auto value) {
      if (auto it = index.find(&op);
          it != index.end() && sea::isReachedTarget(op, value))
        for (size_t k : it->second)
          hits[k].trial = 1;
    };
  }

  sea::RunResult r = sea::interpret(program, source, options);

  warnDifferingFnRows(r);
  printRun(out, program, r);
  emitFnRowsSummary(out, program, r, givenFnRows);
  if (reachTargets.any()) {
    for (sea::ReachHit &h : hits)
      if (h.trial) {
        h.addr0IsNullUses = r.addr0IsNullUses;
        h.memhavocNullNoopUses = r.memhavocNullNoopUses;
        h.fpNanBitsUses = r.fpNanBitsUses;
        h.fpToIntInRangeUses = r.fpToIntInRangeUses;
      }
    if (int rc = emitReach(out, targets, hits, /*plain=*/true))
      return rc;
  }
  out.flush();
  if (r.status == sea::RunStatus::Error) {
    // a cell the placed run read at another site (the lowering moved it,
    // e.g. dropped the memhavoc of a fresh object), or pointer bytes it
    // gave as an integer (an address): its inputs do not carry over
    StringRef msg = r.message;
    std::string why;
    if (placedReads && (msg.starts_with("no input for cell ") ||
                        msg.contains("do not hold one whole pointer")))
      why = "; --input-file keyed " + std::to_string(placedReads) +
            " memread records of a placed run (sea-vc --lower) by their "
            "obj= as cells of this program's abstract memory; the program "
            "sea-vc encoded may not read this cell (a read the lowering "
            "removed, or one at another memory site), and gives a pointer "
            "in memory as address bytes: run that program "
            "(sea-vc --lower --print-lowered=<file>) or sea-vc "
            "--replay-original";
    sea::diag::error(
        "interp.stopped", "the interpreter stopped: " + r.message + why,
        r.at ? std::optional<Location>(r.at->getLoc()) : std::nullopt);
    return 1;
  }
  return r.status == sea::RunStatus::MemoryError ? 4 : 0;
}
