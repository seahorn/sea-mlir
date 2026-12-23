// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- CutCheck.h - sea-vc --unroll-check-cuts: the cut check ---*- C++ -*-===//
//
// docs/design/Unroll.md, "The cut" (step 5). When the query of an unrolled
// program is unsat, the cut query (sea::makeCutQuery: every cut an assert
// of false, the program's asserts assumed) of the unrolled program, as
// sea-unroll left it, is a safety job of its own: sea-vc runs itself on
// it with the command line's options (the lowering, the solver, the
// premises; not --unroll, which it does not need: it has no loop), in a
// process of its own, and reads its jsonl output (as --check-inb runs its
// parts, CheckInbJob.h: the safety flow is one long main() with global
// state). Its answer:
//   unsat: no cut is reachable; the bound covers every execution, and the
//     answer of the main query holds without assume.unroll-bound;
//   sat, confirmed by its replay: the cut (head id and context) its
//     failing assert names (its location, kUnrollCutLocPrefix) is reached;
//     it is assumed unreachable (blockCut) and the job runs again, so
//     every reachable cut is reported (`unroll-bound-reached`, one each);
//     exit status 9: the bound was reached, not a bug;
//   unknown: status 3 (9, incomplete, after a reached cut); another status
//     of the job (an error, a replay that disagrees with its model, ...):
//     that status. See run() for the precedence.
// The cuts are named from the list makeCutQuery read before any lowering,
// so the passes that merge or split blocks do not matter; a cut the job's
// lowering removes (folded or pruned) is unreachable by construction and
// cannot be the answer.
// With a job (Unroll.md, "Composition with a job"): --check-inb makes the
// cut query of its instrumented program and calls run() after an unsat of
// every part; under --reach the cuts are targets of the run itself, and
// reachAnswer() reads their answers (no cut query).
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_CUTCHECK_H
#define SEA_VC_TOOL_CUTCHECK_H

#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Support/Diag.h"
#include "sea/Support/Output.h"
#include "sea/Support/WriteFile.h"
#include "sea/Transforms/Unroll.h"
#include "sea/Transforms/UnrollLoops.h"

#include "JobDirCleanup.h"
#include "OptionTokens.h"

#include "mlir/IR/BuiltinOps.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/ADT/Twine.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/JSON.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/Program.h"
#include "llvm/Support/raw_ostream.h"

#include <functional>
#include <string>
#include <tuple>
#include <vector>

namespace sea::cutcheck {

/// The job's options from the command line's (expanded: one
/// `--name[=value]` token each): without the input, the options of the
/// unrolling and the cut check, --program (the job's file holds one
/// program), --link (its calls are inlined), --format, --replay-original (its
/// original would be the cut query), and the options that write a file or print
/// to stdout a second time (the job's query, logs, placement).
inline void jobArguments(llvm::ArrayRef<const char *> args,
                         std::vector<std::string> &out) {
  static const llvm::StringSet<> dropped = {
      "unroll", "unroll-at", "unroll-bounds", "unroll-loops-out",
      "unroll-check-cuts", "x-cut-query-arg", "x-cut-query-from-round",
      "x-diag-kind-prefix",
      // the record is the run's
      "config-out", "show-config",
      // the cut query assumes the program's asserts: no witness merging
      // (docs/design/WitnessMerge.md, "Assumed asserts")
      "merge-witnesses",
      // the query has its macros inlined already
      "link", "link-override-uf",
      // the cut query would write the same log files (the last two need
      // --x-arena-log)
      "arena-log", "x-arena-log", "x-arena-dumps", "x-arena-log-input-ref",
      // --check-inb: the cut query is made of its instrumented program
      // and runs as a safety job (Unroll.md, "Composition with a job")
      "check-inb", "check-inb-dir", "check-inb-static", "check-inb-keep",
      "check-inb-max-time", "check-inb-range-fold", "program", "format",
      "replay-original", "smt2", "print-lowered", "seam-trail",
      "seam-trail-text", "ack-dump-pairs", "ack-relax-smt2", "split-smt2",
      // of --ack-relax-smt2
      "smt2-dialect", "model-trail-out", "place-out", "log-file",
      "info-output-file", "brunch-stats", "mlir-pass-pipeline-crash-reproducer",
      "mlir-print-ir-tree-dir", "crash-diagnostics-dir"};
  forEachOption(args,
                [&](llvm::StringRef name, bool hasValue, const std::string &v) {
                  if (!dropped.contains(name))
                    out.push_back(optionToken(name, hasValue, v));
                  return true;
                });
}

/// A job's `assume.<name>` record (jsonl) in effect: some field other
/// than kind / key / text is a nonzero number or a nonempty string other
/// than "0" (a count, or `vc`). Also --check-inb's rule for its parts.
inline bool assumeInEffect(const llvm::json::Object &o) {
  for (const auto &[k, val] : o) {
    if (k == "kind" || k == "key" || k == "text")
      continue;
    if (auto n = val.getAsNumber(); n && *n != 0)
      return true;
    if (auto str = val.getAsString(); str && !str->empty() && *str != "0")
      return true;
  }
  return false;
}

struct Job {
  /// this sea-vc
  std::string self;
  std::vector<std::string> args;
  /// test only (--x-cut-query-arg with --x-cut-query-from-round): options
  /// added from round `lateFrom` on (0: the first)
  std::vector<std::string> lateArgs;
  unsigned lateFrom = 0;
  /// the cut query (one program) and its cuts, by index
  mlir::ModuleOp query;
  llvm::ArrayRef<UnrollCut> cuts;
  /// if set: the answer, for the loops file (--unroll-loops-out)
  ReachedCuts *answer = nullptr;
  /// if set: the names of the `assume.*` lines in effect of the round
  /// whose ledger is relayed (the last), which the answer rests on
  std::vector<std::string> *assumes = nullptr;
  /// prints the run's `result:` with a status (sea-vc's printResultNow)
  std::function<void(llvm::StringRef, int)> emitResult;
};

/// Runs the cut check; returns sea-vc's status. Prints `unroll-cuts:` (and
/// `unroll-bound-reached:`) and the run's result line.
/// A line of the job's output that its answer rests on (rules.md, the
/// assumptions to report with a verdict): the assumption ledger
/// (`assume.*`), SeaM's premises (`seam.premises`, `seam.out-of-object*`,
/// `seam.ptrint*`, `seam.inb-violation*`), a failed premise assert
/// (`premise.failed`) and a constant goal (`vc.goal-constant`: the lowering
/// erased every cut); the lines that explain a failure status of the
/// job (`seam-check*`: 5, `narrow-check*`: 7, `check-retried-run` around
/// those of a run the job retried, `budget*`: 8); and under
/// --fp-math=uf the two runs' answer (`uf-cex*`, `uf.value`, `vc.uf-model`:
/// a cut reached only with the model's tables), and the values of
/// sea.uf functions the cut's run took (`fnval`). The key is the
/// record's `key`, else its text's.
inline bool isLedgerKey(llvm::StringRef key) {
  return key.starts_with("assume.") || key == "seam.premises" ||
         key.starts_with("uf-cex") || key == "uf.value" || key == "fnval" ||
         key == "vc.uf-model" || key == "vc.goal-constant" ||
         key.starts_with("seam.out-of-object") ||
         key.starts_with("seam.ptrint") ||
         key.starts_with("seam.inb-violation") || key == "premise.failed" ||
         key.starts_with("seam-check") || key.starts_with("narrow-check") ||
         key == "check-retried-run" || key.starts_with("budget");
}

/// The prefix of the job's ledger lines on the run's output.
inline constexpr llvm::StringLiteral kRelayPrefix = "unroll-cuts.";

/// One round of the cut check: the job's run on the query as it is now.
struct Round {
  /// the job's exit status (< 0: it did not run; `error` says why)
  int rc = -1;
  std::string error;
  /// its `result:` value, and the failing assert of its replay (sat)
  std::string result, cutName;
  /// --fp-math=uf, sea.uf calls: its sat is the model's table's only
  /// (uf-cex: unconfirmed, status 10; or model-only=, a sea.uf function's
  /// values, status 0): the cut is reached for that table
  bool ufModel = false;
  /// its `assume.*` lines in effect (assumeInEffect), by name
  std::vector<std::string> assumes;
};

/// Runs the job once on \p query; its ledger lines go to \p relayed
/// (replacing an earlier round's).
inline Round runRound(const Job &job, unsigned n, mlir::ModuleOp query,
                      std::vector<out::Record> &relayed, out::Emitter &out) {
  relayed.clear();
  Round round;
  llvm::SmallString<128> mlir, jsonl, err;
  auto tmp = [&](llvm::StringRef suffix, llvm::SmallString<128> &path) {
    return !llvm::sys::fs::createTemporaryFile("sea-vc-cuts", suffix, path);
  };
  auto cleanup = llvm::scope_exit([&] {
    for (jobdir::Slot k :
         {jobdir::CutQuery, jobdir::CutOutput, jobdir::CutErrors})
      jobdir::untrack(k);
    for (llvm::StringRef p : {mlir.str(), jsonl.str(), err.str()})
      if (!p.empty())
        llvm::sys::fs::remove(p);
  });
  // a signal or a fatal exit removes them too (JobDirCleanup.h)
  jobdir::installHandlers();
  if (!tmp("mlir", mlir) || !tmp("jsonl", jsonl) || !tmp("err", err)) {
    round.error = "cannot create the cut query's files";
    return round;
  }
  jobdir::track(jobdir::CutQuery, mlir.str().str());
  jobdir::track(jobdir::CutOutput, jsonl.str().str());
  jobdir::track(jobdir::CutErrors, err.str().str());
  std::string error;
  if (failed(writeFileAtomic(
          mlir,
          [&](llvm::raw_ostream &os) {
            query->print(os, mlir::OpPrintingFlags().enableDebugInfo());
            return mlir::success();
          },
          error))) {
    round.error = "cannot write the cut query: " + error;
    return round;
  }
  std::vector<std::string> argv{job.self, mlir.str().str()};
  argv.insert(argv.end(), job.args.begin(), job.args.end());
  if (n >= job.lateFrom)
    argv.insert(argv.end(), job.lateArgs.begin(), job.lateArgs.end());
  argv.push_back("--format=jsonl");
  // its diagnostics are relayed: `[unroll-cuts.<kind>]`, not to be taken
  // for the run's own (a fold of the cut query is not one of the query)
  argv.push_back(("--x-diag-kind-prefix=" + kRelayPrefix).str());
  std::vector<llvm::StringRef> refs(argv.begin(), argv.end());
  std::optional<llvm::StringRef> redirects[] = {std::nullopt, jsonl.str(),
                                                err.str()};
  out.flush();
  // the running round is killed by a signal's cleanup
  int rc = jobdir::executeTracked(job.self, refs, redirects, &error);
  // the job's diagnostics (its warnings belong to the answer): its diag
  // records, relayed as they are (text: their text on stderr), then the
  // rest of its stderr (logs, a crash)
  if (auto buf = llvm::MemoryBuffer::getFile(jsonl)) {
    llvm::SmallVector<llvm::StringRef> lines;
    (*buf)->getBuffer().split(lines, '\n', -1, false);
    for (llvm::StringRef line : lines) {
      llvm::Expected<llvm::json::Value> v = llvm::json::parse(line);
      if (!v) {
        llvm::consumeError(v.takeError());
        continue;
      }
      const llvm::json::Object *o = v->getAsObject();
      std::optional<llvm::StringRef> kind =
          o ? o->getString("kind") : std::nullopt;
      if (!kind)
        continue;
      std::optional<llvm::StringRef> text = o->getString("text");
      if (*kind == "diag") {
        if (text)
          diag::relay(line, *text);
        continue;
      }
      // reached for the model's table: unconfirmed by run B, or depending
      // on a sea.uf function's values or a bounded op's table
      // (UF-dependent)
      if (*kind == "uf-cex")
        if (auto s = o->getString("value"); (s && *s == "unconfirmed") ||
                                            o->getString("model_only") ||
                                            o->getString("table"))
          round.ufModel = true;
      std::optional<llvm::StringRef> key = o->getString("key");
      llvm::StringRef k =
          key ? *key : (text ? text->split(": ").first : llvm::StringRef());
      if (text && isLedgerKey(k)) {
        if (k.starts_with("assume.") && assumeInEffect(*o))
          round.assumes.push_back(k.drop_front(7).str());
        // relayed as `stat` with the prefixed key, but the two-run
        // records of --fp-math=uf and the fnval records of sea.uf values
        // (their text is not their fields') get the prefixed kind
        // `unroll-cuts.<kind>` (not the run's own uf-cex)
        const bool isStat = !kind->starts_with("uf-") && *kind != "fnval";
        out::Record r(isStat ? std::string("stat")
                             : (kRelayPrefix + *kind).str());
        if (isStat)
          r.str("key", (kRelayPrefix + k).str());
        // the fields in the job's order (a json::Object has none): by the
        // position of `"<name>":` in its line (inside a string value a
        // quote is escaped, so the first match is the field's)
        std::vector<std::pair<size_t, std::string>> order;
        for (const auto &[f, val] : *o)
          if (f != "kind" && f != "key" && f != "text")
            order.emplace_back(
                line.find(("\"" + llvm::StringRef(f) + "\":").str()), f.str());
        llvm::sort(order);
        for (const auto &[pos, f] : order) {
          std::string j;
          llvm::raw_string_ostream js(j);
          js << *o->get(f);
          r.set(f, j);
        }
        // every line of a multi-line text gets the prefix
        llvm::SmallVector<llvm::StringRef> ls;
        text->split(ls, '\n');
        for (auto [n, l] : llvm::enumerate(ls))
          r.text += (n ? "\n" : "") + (kRelayPrefix + l).str();
        relayed.push_back(std::move(r));
        continue;
      }
      if (*kind == "result") {
        if (auto s = o->getString("value"))
          round.result = s->str();
      } else if (*kind == "replay") {
        if (auto s = o->getString("op_name"))
          round.cutName = s->str();
      }
    }
  }
  if (auto buf = llvm::MemoryBuffer::getFile(err))
    llvm::errs() << (*buf)->getBuffer();
  if (rc < 0)
    round.error = "the cut query's run failed: " + error;
  round.rc = rc;
  return round;
}

/// The cut check's answer: the relayed ledger lines, one
/// `unroll-bound-reached:` per reached cut (by head id, then context, not
/// in the order they were found, so the output does not depend on the
/// solver's models), then `unroll-cuts:`; and, if \p answer is set, the
/// answer for the loops file. \p st: unreachable, reached, unknown or
/// error; \p incomplete: empty, unknown or error; \p folded (--reach): the
/// cuts that are no target, printed when nonzero. Shared by the cut query
/// job (run) and --reach, whose targets include the cuts.
/// \p ufModel: the reached cuts (indices into \p cuts) reached only with
/// the model's table of an uninterpreted function (--fp-math=uf): ` uf=model`
/// on their line, ` uf-model=<n>` on `unroll-cuts:`.
inline void emitAnswer(llvm::ArrayRef<UnrollCut> cuts,
                       std::vector<unsigned> reached,
                       llvm::ArrayRef<out::Record> relayed, llvm::StringRef st,
                       llvm::StringRef incomplete, ReachedCuts *answer,
                       out::Emitter &out, unsigned folded = 0,
                       llvm::ArrayRef<unsigned> ufModel = {}) {
  llvm::sort(reached, [&](unsigned a, unsigned b) {
    const UnrollCut &x = cuts[a], &y = cuts[b];
    return std::tie(x.head, x.ctx) < std::tie(y.head, y.ctx);
  });
  for (const out::Record &r : relayed)
    out.emit(r);
  for (unsigned i : reached) {
    const UnrollCut &cut = cuts[i];
    out::Record r("unroll-bound-reached");
    r.str("head", cut.head).str("ctx", ctxText(cut.ctx));
    r.text =
        "unroll-bound-reached: head=" + cut.head + " ctx=" + ctxText(cut.ctx);
    if (llvm::is_contained(ufModel, i)) {
      r.str("uf", "model");
      r.text += " uf=model";
    }
    out.emit(r);
  }
  out::Record rec("unroll-cuts");
  rec.str("status", st).num("cuts", cuts.size()).num("reached", reached.size());
  rec.text = ("unroll-cuts: " + st + " cuts=" + llvm::Twine(cuts.size()) +
              " reached=" + llvm::Twine(reached.size()))
                 .str();
  if (folded) {
    rec.num("folded", folded);
    rec.text += (" folded=" + llvm::Twine(folded)).str();
  }
  if (!incomplete.empty()) {
    rec.str("incomplete", incomplete);
    rec.text += (" incomplete=" + incomplete).str();
  }
  if (!ufModel.empty()) {
    rec.num("uf_model", ufModel.size());
    rec.text += (" uf-model=" + llvm::Twine(ufModel.size())).str();
  }
  out.emit(rec);
  out.flush();
  if (answer) {
    answer->status = st.str();
    answer->complete =
        incomplete.empty() && (st == "unreachable" || st == "reached");
    answer->cuts.clear();
    answer->ufModel.clear();
    for (unsigned i : reached) {
      answer->cuts.push_back(cuts[i]);
      answer->ufModel.push_back(llvm::is_contained(ufModel, i));
    }
  }
}

/// Runs the cut check; returns sea-vc's status. Prints the relayed ledger
/// lines, one `unroll-bound-reached:` per reached cut, `unroll-cuts:` and
/// the run's result line.
///
/// Rounds (Unroll.md, "The cut"): after a sat whose replay reaches cut c,
/// c is assumed not reached (blockCut: its assert becomes the unroll's
/// sea.unreachable again) and the job runs again, until unsat, unknown,
/// an error, or every cut reached: at most one round per cut, plus the
/// last. One job per round, a process of its own: sea-vc's flow has no
/// incremental mode to keep a solver across queries.
/// Status: any reached cut gives 9; an unknown round gives 3 only when no
/// cut was reached before it, else 9 with `incomplete=unknown` (the list
/// may miss cuts); an error of a round (any other status of the job) is
/// the run's status whatever was reached before it (a failure of
/// sea-mlir or of the job outranks the answer), with the cuts reached so
/// far still listed.
///
/// Relayed ledger: the last round's only. Its answer (unsat, unknown, an
/// error) is the claim that no other cut is reachable, and it rests on
/// that round's premises; the reached cuts are replayed executions, and
/// the premise-dependent statuses of their rounds already decide the
/// run's status. When every cut is reached (no final unsat round), the
/// last sat round's ledger.
/// Reached cuts are printed in the order of (head id, context), not in
/// the order the rounds found them, so the output does not depend on the
/// solver's models.
inline int run(const Job &job, out::Emitter &out) {
  // the last round's ledger lines, relayed before the answer
  std::vector<out::Record> relayed;
  std::vector<std::string> lastAssumes;
  std::vector<unsigned> reached, ufModel;
  auto status = [&](llvm::StringRef st, int code,
                    llvm::StringRef incomplete = {}) {
    if (job.assumes)
      *job.assumes = lastAssumes;
    emitAnswer(job.cuts, reached, relayed, st, incomplete, job.answer, out,
               /*folded=*/0, ufModel);
    job.emitResult(code == 0 ? "unsat" : "unknown", code);
    return code;
  };
  if (job.cuts.empty())
    return status("unreachable", 0);
  // the error of a round: the run's status, the cuts so far listed
  auto failedRound = [&](const std::string &msg, int code) {
    diag::error("unroll.cut-check", msg);
    if (!reached.empty())
      diag::warn("unroll.cuts-incomplete",
                 "the cut check stopped after " +
                     std::to_string(reached.size()) +
                     " reached cut(s); others may be reachable too");
    return status("error", code, reached.empty() ? "" : "error");
  };
  for (unsigned n = 0;; ++n) {
    Round round = runRound(job, n, job.query, relayed, out);
    lastAssumes = round.assumes;
    if (round.rc < 0)
      return failedRound(round.error, 1);
    if (round.rc == 0 && round.result == "unsat")
      return reached.empty() ? status("unreachable", 0) : status("reached", 9);
    // --fp-math=uf: a sat run B does not confirm (status 10) reaches the
    // cut with the model's tables: reported, uf=model
    const bool ufOnly = round.rc == 10 && round.ufModel;
    const bool sat = round.rc == 0 && round.result == "sat";
    if (sat || ufOnly) {
      std::optional<unsigned> i = cutIndexOf(round.cutName);
      if (!i || *i >= job.cuts.size())
        return failedRound("the cut query's counterexample names no cut (its "
                           "failing assert is '" +
                               round.cutName + "')",
                           1);
      if (llvm::is_contained(reached, *i))
        return failedRound("the cut query's counterexample reaches cut " +
                               std::to_string(*i) +
                               ", which an earlier round reached and the "
                               "query assumes unreachable",
                           1);
      reached.push_back(*i);
      if (round.ufModel)
        ufModel.push_back(*i);
      if (reached.size() == job.cuts.size())
        return status("reached", 9);
      bool blocked = true;
      mlir::ModuleOp q = job.query;
      for (auto p : q.getOps<ProgramOp>())
        blocked = blocked && succeeded(blockCut(p, *i));
      if (!blocked)
        return failedRound("cannot assume cut " + std::to_string(*i) +
                               " unreachable for the next round",
                           1);
      continue;
    }
    if (round.rc == 3 || (round.rc == 0 && round.result == "unknown")) {
      if (reached.empty())
        return status("unknown", 3);
      diag::warn("unroll.cuts-incomplete",
                 "a later round of the cut check is unknown: cuts other "
                 "than the " +
                     std::to_string(reached.size()) +
                     " reported may be reachable");
      return status("reached", 9, "unknown");
    }
    return failedRound("the cut query's run ended with status " +
                           std::to_string(round.rc) +
                           " (its diagnostics above)",
                       round.rc ? round.rc : 1);
  }
}

/// --reach with --unroll-check-cuts (Unroll.md, "Composition with a
/// job"): the cuts are targets of the reach run itself (each cut's
/// sea.unreachable, kUnrollCutAttr, is a target of --reach=checks), with
/// the reach semantics of every other target, so no cut query is made.
/// \p targetOps / \p verdicts: the targets and reach's answers;
/// \p reachRc: reach's status. Prints the answer (emitAnswer; no relayed
/// lines: the ledger is the run's own) and returns the run's status: a
/// reached cut gives 9 (over reach's 0 and 3; `incomplete=unknown` when
/// another cut is unknown); no cut reached and one unknown gives 3; no cut
/// reachable keeps reach's status. Any other status of reach is the run's
/// (`unroll-cuts: error`). A cut that is no target is one the lowering
/// erased with its dead block (A3, Unroll.md): unreachable, counted as
/// `folded=` on `unroll-cuts:`.
inline int reachAnswer(llvm::ArrayRef<UnrollCut> cuts,
                       llvm::ArrayRef<mlir::Operation *> targetOps,
                       llvm::ArrayRef<std::string> verdicts, int reachRc,
                       ReachedCuts *answer, out::Emitter &out,
                       const std::vector<bool> &ufModelOf = {}) {
  std::vector<unsigned> reached, ufModel;
  // the cuts that are targets; the others the lowering folded away
  llvm::SmallDenseSet<unsigned> targeted;
  bool unknown = false;
  for (auto [t, ov] : llvm::enumerate(llvm::zip(targetOps, verdicts))) {
    auto [op, v] = ov;
    auto u = llvm::dyn_cast<UnreachableOp>(op);
    auto d = u ? u->getAttrOfType<mlir::DictionaryAttr>(kUnrollCutAttr)
               : mlir::DictionaryAttr();
    if (!d)
      continue;
    auto head = d.getAs<mlir::StringAttr>("head");
    auto ctx = d.getAs<mlir::ArrayAttr>("ctx");
    const UnrollCut *c =
        head && ctx
            ? llvm::find_if(cuts,
                            [&](const UnrollCut &x) {
                              return x.head == head.getValue() &&
                                     llvm::ArrayRef(x.ctx) ==
                                         llvm::ArrayRef(ctxEntries(ctx));
                            })
            : cuts.end();
    if (c == cuts.end()) {
      diag::error("unroll.cut-check",
                  "a reach target is a cut the unrolled program did not "
                  "list (a bug)",
                  op->getLoc());
      emitAnswer(cuts, reached, {}, "error", reached.empty() ? "" : "error",
                 answer, out);
      return 1;
    }
    targeted.insert(unsigned(c - cuts.begin()));
    if (v == "reachable") {
      reached.push_back(unsigned(c - cuts.begin()));
      if (t < ufModelOf.size() && ufModelOf[t])
        ufModel.push_back(unsigned(c - cuts.begin()));
    } else if (v != "unreachable")
      unknown = true;
  }
  const unsigned folded = cuts.size() - targeted.size();
  if (reachRc != 0 && reachRc != 3) {
    emitAnswer(cuts, reached, {}, "error", reached.empty() ? "" : "error",
               answer, out, folded, ufModel);
    return reachRc;
  }
  if (!reached.empty()) {
    if (unknown)
      diag::warn("unroll.cuts-incomplete",
                 "a cut is unknown to reach: cuts other than the " +
                     std::to_string(reached.size()) +
                     " reported may be reachable");
    emitAnswer(cuts, reached, {}, "reached", unknown ? "unknown" : "", answer,
               out, folded, ufModel);
    return 9;
  }
  if (unknown) {
    emitAnswer(cuts, reached, {}, "unknown", "", answer, out, folded, ufModel);
    return 3;
  }
  emitAnswer(cuts, reached, {}, "unreachable", "", answer, out, folded,
             ufModel);
  return reachRc;
}

} // namespace sea::cutcheck

#endif // SEA_VC_TOOL_CUTCHECK_H
