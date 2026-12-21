// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- FuzzReport.cpp - the fuzz.* lines of a fuzzing run -----------------===//
//
// printFuzzReport (Fuzz.h): the report of sea-run --fuzz, moved from
// tools/sea-run so that an external driver of fuzzWith prints the same
// lines (docs/design/FuzzGuidance.md, section 8). The output is sea-run's;
// its format is docs/agents/sea-run/output.md.
//
//===----------------------------------------------------------------------===//

#include "sea/Interp/Fuzz.h"
#include "sea/Support/Output.h"

#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/Format.h"
#include "llvm/Support/raw_ostream.h"

using namespace mlir;
using llvm::format;
using llvm::StringRef;

namespace sea {

void emitFuzzBlockerLine(out::Emitter &out, const std::string &line,
                         Operation *op) {
  auto assume = dyn_cast<AssumeOp>(op);
  if (!assume) {
    out.lines() << line << "\n";
    return;
  }
  ConditionText c = describeCondition(assume.getCond());
  std::string sites =
      c.sites.empty() ? "-"
                      : llvm::join(llvm::map_range(c.sites,
                                                   [](uint64_t s) {
                                                     return std::to_string(s);
                                                   }),
                                   ",");
  out::Record rec = out::parseLine(line);
  rec.str("sites", sites).str("cond", c.text);
  rec.text += " sites=" + sites + " cond=" + c.text;
  out.emit(rec);
}

/// The fields of a report that come from the executor's trials, replayed
/// or not (docs/design/FuzzGuidance.md, "Replays").
static const char *const kExecutorCounts =
    "steps,status,paths,gate-counts,blocked,frontier-mean,cmp-counts,"
    "blocked-before-assert-false,failure-counts,mcmc";

/// The model coverage lines: the assume frontier, the gates no trial
/// passed, with `gateLines` every gate, with comparison coverage the
/// comparison buckets.
static void printModelCoverage(out::Emitter &out, const FuzzReport &rep,
                               const FuzzOptions &fo, bool gateLines) {
  llvm::raw_ostream &os = out.lines();
  auto where = [](Operation *op) {
    std::string at = formatLoc(op->getLoc());
    return at.empty() ? std::string("-") : at;
  };
  auto dist = [](const FuzzGateStats &g) {
    return g.bestDistance ? std::to_string(*g.bestDistance) : std::string("-");
  };
  unsigned assumes = 0, passed = 0, closed = 0, unreached = 0;
  for (const FuzzGateStats &g : rep.gates) {
    if (!isa<AssumeOp>(g.op))
      continue;
    ++assumes;
    passed += g.passed != 0;
    closed += !g.passed && g.blocked;
    unreached += !g.passed && !g.blocked;
  }
  os << "fuzz.frontier: deepest=" << rep.frontierDeepest
     << " trial=" << rep.frontierTrial
     << " end=" << stringifyRunStatus(rep.frontierStatus);
  if (rep.frontierGate)
    os << " gate=" << *rep.frontierGate;
  os << " mean="
     << format("%.2f", rep.trials ? double(rep.frontierSum) / rep.trials : 0.0)
     << " assumes=" << assumes << " passed=" << passed << " closed=" << closed
     << " unreached=" << unreached << "\n";
  // the assumes that blocked trials and that no trial passed: the leads
  for (auto [id, g] : llvm::enumerate(rep.gates)) {
    if (!isa<AssumeOp>(g.op) || g.passed || !g.blocked)
      continue;
    std::string line;
    llvm::raw_string_ostream ls(line);
    ls << "fuzz.gate-closed: " << id << " blocked=" << g.blocked;
    if (fo.cmpCoverage)
      ls << " distance=" << dist(g);
    if (g.beforeAssertFalse)
      ls << " check=1";
    ls << " at=" << where(g.op);
    emitFuzzBlockerLine(out, line, g.op);
  }
  if (gateLines)
    for (auto [id, g] : llvm::enumerate(rep.gates)) {
      os << "fuzz.gate: " << id << " op=" << g.op->getName()
         << " passed=" << g.passed << " blocked=" << g.blocked;
      if (fo.cmpCoverage)
        os << " distance=" << dist(g) << " measured=" << g.distanceRuns;
      if (fo.strategy == FuzzStrategy::Mcmc)
        os << " mcmc-moves=" << g.mcmcMoves
           << " mcmc-improved=" << g.mcmcImproved;
      if (g.beforeAssertFalse)
        os << " check=1";
      os << " at=" << where(g.op) << "\n";
    }
  if (fo.cmpCoverage) {
    // buckets per role: what decides control and what does not
    unsigned hit[3] = {}, n[3] = {};
    for (const FuzzCmpStats &c : rep.cmps) {
      unsigned r = static_cast<unsigned>(c.role);
      ++n[r];
      for (uint64_t k : c.counts)
        hit[r] += k != 0;
    }
    os << "fuzz.cmp: " << rep.cmps.size() << " reached=" << rep.cmpsReached
       << " buckets=" << rep.cmpBucketsHit << "/"
       << rep.cmps.size() * kCmpBuckets << " outcomes=" << rep.cmpOutcomesHit
       << "/" << rep.cmps.size() * 2;
    for (CmpRole r : {CmpRole::Assume, CmpRole::Branch, CmpRole::Value}) {
      unsigned i = static_cast<unsigned>(r);
      os << " " << stringifyCmpRole(r) << "=" << hit[i] << "/"
         << n[i] * kCmpBuckets;
    }
    os << "\n";
  }
}

void printFuzzReport(out::Emitter &out, const FuzzReport &rep,
                     const FuzzOptions &fo,
                     llvm::ArrayRef<CorpusEntryText> seeds, bool gateLines) {
  llvm::raw_ostream &os = out.lines();
  auto where = [](const FuzzFailure &f) {
    std::string at = f.at ? formatLoc(f.at->getLoc()) : "";
    return at.empty() ? std::string("-") : at;
  };
  // `<key>: <runs> trial=<n> [file=<path>] [op=<op> [site=<n>]] at=<where>`
  auto head = [&](StringRef key, const FuzzFailure &f, bool op) {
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
  for (const FuzzFailure &f : rep.failures)
    if (f.status == RunStatus::AssertFailed)
      head("fuzz.failure", f, false);
  // a counterexample to a lemma (docs/design/Lemmas.md, "sea-run")
  for (const FuzzFailure &f : rep.failures)
    if (f.status == RunStatus::LemmaViolated) {
      head("fuzz.lemma-violated", f, false);
      os << "fuzz.lemma-violated-message: " << f.message << "\n";
    }
  for (const FuzzFailure &f : rep.failures)
    if (f.status == RunStatus::MemoryError) {
      head("fuzz.memory-safety", f, true);
      os << "fuzz.memory-safety-message: " << f.message << "\n";
    }
  for (const FuzzFailure &f : rep.memoryChecks) {
    head("fuzz.memory-check", f, true);
    os << "fuzz.memory-check-message: " << f.message << "\n";
  }
  for (const FuzzFailure &f : rep.limits) {
    head("fuzz.limit", f, true);
    os << "fuzz.limit-message: " << f.message << "\n";
  }
  double rate = rep.seconds > 0 ? rep.trials / rep.seconds : 0;
  double stepRate = rep.seconds > 0 ? rep.steps / rep.seconds : 0;
  os << "fuzz.trials: " << rep.trials << " seeds=" << rep.seedTrials
     << " time=" << format("%.3f", rep.seconds)
     << " execs/s=" << format("%.0f", rate) << " steps=" << rep.steps
     << " steps/s=" << format("%.0f", stepRate) << "\n";
  // fuzzWith: whose trials these were, and what the interpreter checked
  if (rep.executor)
    os << "fuzz.executor: name=" << rep.executor->name
       << " replays=" << rep.executor->replays
       << " ledger=replays executor-counts=" << kExecutorCounts << "\n";
  os << "fuzz.ranges: " << rep.ranges.sites << " value-sites=" << rep.valueSites
     << " assumes=" << rep.ranges.assumes << " skipped=" << rep.ranges.skipped
     << " draws=" << rep.rangeDraws << " mode="
     << (!fo.ranges || fo.rangeShare <= 0 ? "off"
         : fo.rangeShare >= 1             ? "edge"
                                          : "mix")
     << " share=" << format("%g", fo.ranges ? fo.rangeShare : 0.0)
     << " range-trials=" << rep.rangeTrials
     << " unread=" << rep.ranges.unread.size() << "\n";
  os << "fuzz.status:";
  for (RunStatus st :
       {RunStatus::Halted, RunStatus::AssertFailed, RunStatus::AssumeBlocked,
        RunStatus::StepLimit, RunStatus::Error})
    os << " " << stringifyRunStatus(st) << "="
       << rep.statusCount[static_cast<unsigned>(st)];
  // only when there are any: the line is unchanged for programs without
  // lemmas
  if (uint64_t n =
          rep.statusCount[static_cast<unsigned>(RunStatus::LemmaViolated)])
    os << " lemma-violated=" << n;
  if (fo.deferMemoryErrors)
    os << " memory-error="
       << rep.statusCount[static_cast<unsigned>(RunStatus::MemoryError)];
  os << "\n";
  if (fo.deferMemoryErrors) {
    // the runs that went past a violation, by how they ended
    uint64_t runs = 0;
    for (uint64_t n : rep.deferredStatusCount)
      runs += n;
    os << "fuzz.deferred: " << runs;
    for (RunStatus st : {RunStatus::MemoryError, RunStatus::AssumeBlocked,
                         RunStatus::StepLimit, RunStatus::Error})
      os << " " << stringifyRunStatus(st) << "="
         << rep.deferredStatusCount[static_cast<unsigned>(st)];
    os << "\n";
  }
  // of the assume-blocked runs: those blocked right before `assert false`
  // (SeaHorn's export form: they passed the program's check)
  if (rep.assumesBeforeAssertFalse)
    os << "fuzz.blocked-before-assert-false: " << rep.blockedBeforeAssertFalse
       << " assumes=" << rep.assumesBeforeAssertFalse
       << " deferred=" << rep.blockedBeforeAssertFalseDeferred << "\n";
  if (rep.assumptions.anyUse())
    os << "fuzz.assumptions: " << rep.assumptions.runFields(/*withRuns=*/true)
       << "\n";
  os << "fuzz.coverage: blocks=" << rep.blocksHit
     << " blocks-total=" << rep.blocksTotal << " edges=" << rep.edgesHit
     << " assumes=" << rep.assumesPassed
     << " assumes-total=" << rep.assumesTotal << " paths=" << rep.paths;
  if (rep.pathsCapped)
    os << " paths-capped=" << kFuzzPathCap;
  os << "\n";
  unsigned skipped = 0;
  for (const CorpusEntryText &s : seeds)
    skipped += s.skippedLines;
  os << "fuzz.corpus: " << rep.corpusSize << " seeds=" << seeds.size()
     << " skipped-lines=" << skipped << " files=" << rep.filesWritten
     << " dictionary=" << (fo.dictionary ? rep.dictionarySize : 0)
     << " keep=" << formatFuzzKeep(fo.keep);
  for (unsigned i = 0; i < kKeepReasons; ++i)
    os << " kept-" << kKeepNames[i] << "=" << rep.keptBy[i];
  if (fo.corpusMax)
    os << " max=" << fo.corpusMax;
  os << " dropped=" << rep.corpusDropped << "\n";
  if (!fo.syncDirs.empty())
    os << "fuzz.sync: imported=" << rep.syncImported << " kept=" << rep.syncKept
       << " skipped=" << rep.syncSkipped << " polls=" << rep.syncPolls
       << " dirs=" << fo.syncDirs.size() << " missing=" << rep.syncDirsMissing
       << " period=" << format("%g", fo.syncSeconds) << "\n";
  if (fo.strategy == FuzzStrategy::Mcmc) {
    // the chain: acceptance, restarts, its best state, where it stalls
    // (the gate with the most moves that did not lower the cost)
    const FuzzMcmcStats &m = rep.mcmc;
    std::optional<size_t> stall;
    uint64_t stallMoves = 0;
    for (auto [id, g] : llvm::enumerate(rep.gates))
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
  for (auto [op, n] : rep.blocked) {
    std::string at = formatLoc(op->getLoc());
    std::string line;
    llvm::raw_string_ostream ls(line);
    ls << "fuzz.blocked: " << n << " op=" << op->getName()
       << " at=" << (at.empty() ? "-" : at);
    emitFuzzBlockerLine(out, line, op);
  }
  printModelCoverage(out, rep, fo, gateLines);
}

} // namespace sea
