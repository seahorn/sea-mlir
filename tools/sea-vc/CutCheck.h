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
//   sat, confirmed by its replay: `unroll-bound-reached` with the cut
//     (head id and context) its failing assert names (its location,
//     kUnrollCutLocPrefix); exit status 9: the bound was reached, not a bug;
//   unknown: status 3; another status of the job (an error, a replay that
//     disagrees with its model, ...): that status.
// The cuts are named from the list makeCutQuery read before any lowering,
// so the passes that merge or split blocks do not matter; a cut the job's
// lowering removes (folded or pruned) is unreachable by construction and
// cannot be the answer.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_CUTCHECK_H
#define SEA_VC_TOOL_CUTCHECK_H

#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Support/Diag.h"
#include "sea/Support/Output.h"
#include "sea/Support/WriteFile.h"
#include "sea/Transforms/Unroll.h"

#include "OptionTokens.h"

#include "mlir/IR/BuiltinOps.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/JSON.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/Program.h"
#include "llvm/Support/raw_ostream.h"

#include <functional>
#include <string>
#include <vector>

namespace sea::cutcheck {

/// The job's options from the command line's (expanded: one
/// `--name[=value]` token each): without the input, the options of the
/// unrolling and the cut check, --program (the job's file holds one
/// program), --format, --replay-original (its original would be the cut
/// query), and the options that write a file or print to stdout a second
/// time (the job's query, logs, placement).
inline void jobArguments(llvm::ArrayRef<const char *> args,
                         std::vector<std::string> &out) {
  static const llvm::StringSet<> dropped = {
      "unroll",
      "unroll-check-cuts",
      "x-cut-query-arg",
      "program",
      "format",
      "replay-original",
      "smt2",
      "print-lowered",
      "seam-trail",
      "ack-dump-pairs",
      "ack-relax-smt2",
      "split-smt2",
      "model-trail-out",
      "place-out",
      "log-file",
      "info-output-file",
      "brunch-stats",
      "mlir-pass-pipeline-crash-reproducer",
      "mlir-print-ir-tree-dir",
      "crash-diagnostics-dir"};
  forEachOption(args,
                [&](llvm::StringRef name, bool hasValue, const std::string &v) {
                  if (!dropped.contains(name))
                    out.push_back(optionToken(name, hasValue, v));
                  return true;
                });
}

struct Job {
  /// this sea-vc
  std::string self;
  std::vector<std::string> args;
  /// the cut query (one program) and its cuts, by index
  mlir::ModuleOp query;
  llvm::ArrayRef<UnrollCut> cuts;
  /// prints the run's `result:` with a status (sea-vc's printResultNow)
  std::function<void(llvm::StringRef, int)> emitResult;
};

/// Runs the cut check; returns sea-vc's status. Prints `unroll-cuts:` (and
/// `unroll-bound-reached:`) and the run's result line.
/// A line of the job's output that its answer rests on (rules.md, the
/// assumptions to report with a verdict): the assumption ledger
/// (`assume.*`), SeaM's premises (`seam.premises`, `seam.out-of-object*`,
/// `seam.ptrint*`, `seam.inb-violation*`) and a failed premise assert
/// (`premise.failed`); and the lines that explain a failure status of the
/// job (`seam-check*`: 5, `narrow-check*`: 7, `budget*`: 8). The key is
/// the record's `key`, else its text's.
inline bool isLedgerKey(llvm::StringRef key) {
  return key.starts_with("assume.") || key == "seam.premises" ||
         key.starts_with("seam.out-of-object") ||
         key.starts_with("seam.ptrint") ||
         key.starts_with("seam.inb-violation") || key == "premise.failed" ||
         key.starts_with("seam-check") || key.starts_with("narrow-check") ||
         key.starts_with("budget");
}

/// The prefix of the job's ledger lines on the run's output.
inline constexpr llvm::StringLiteral kRelayPrefix = "unroll-cuts.";

inline int run(const Job &job, out::Emitter &out) {
  // the job's ledger lines, relayed before its answer (its unsat rests on
  // them as the run's own unsat rests on the run's)
  std::vector<out::Record> relayed;
  auto status = [&](llvm::StringRef st, int code,
                    const UnrollCut *cut = nullptr) {
    for (const out::Record &r : relayed)
      out.emit(r);
    out::Record rec("unroll-cuts");
    rec.str("status", st).num("cuts", job.cuts.size());
    rec.text =
        ("unroll-cuts: " + st + " cuts=" + llvm::Twine(job.cuts.size())).str();
    out.emit(rec);
    if (cut) {
      out::Record r("unroll-bound-reached");
      r.str("head", cut->head).str("ctx", ctxText(cut->ctx));
      r.text = "unroll-bound-reached: head=" + cut->head +
               " ctx=" + ctxText(cut->ctx);
      out.emit(r);
    }
    out.flush();
    job.emitResult(code == 0 ? "unsat" : "unknown", code);
    return code;
  };
  if (job.cuts.empty())
    return status("unreachable", 0);

  llvm::SmallString<128> mlir, jsonl, err;
  auto tmp = [&](llvm::StringRef suffix, llvm::SmallString<128> &path) {
    return !llvm::sys::fs::createTemporaryFile("sea-vc-cuts", suffix, path);
  };
  if (!tmp("mlir", mlir) || !tmp("jsonl", jsonl) || !tmp("err", err)) {
    diag::error("unroll.cut-check", "cannot create the cut query's files");
    return status("error", 1);
  }
  auto cleanup = llvm::scope_exit([&] {
    for (llvm::StringRef p : {mlir.str(), jsonl.str(), err.str()})
      llvm::sys::fs::remove(p);
  });
  std::string error;
  if (failed(writeFileAtomic(
          mlir,
          [&](llvm::raw_ostream &os) {
            mlir::ModuleOp q = job.query;
            q->print(os, mlir::OpPrintingFlags().enableDebugInfo());
            return mlir::success();
          },
          error))) {
    diag::error("unroll.cut-check", "cannot write the cut query: " + error);
    return status("error", 1);
  }
  std::vector<std::string> argv{job.self, mlir.str().str()};
  argv.insert(argv.end(), job.args.begin(), job.args.end());
  argv.push_back("--format=jsonl");
  std::vector<llvm::StringRef> refs(argv.begin(), argv.end());
  std::optional<llvm::StringRef> redirects[] = {std::nullopt, jsonl.str(),
                                                err.str()};
  out.flush();
  int rc = llvm::sys::ExecuteAndWait(job.self, refs, std::nullopt, redirects, 0,
                                     0, &error);
  // the job's diagnostics (its warnings belong to the answer)
  if (auto buf = llvm::MemoryBuffer::getFile(err))
    llvm::errs() << (*buf)->getBuffer();
  std::string result, cutName;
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
      std::optional<llvm::StringRef> key = o->getString("key");
      llvm::StringRef k =
          key ? *key : (text ? text->split(": ").first : llvm::StringRef());
      if (text && isLedgerKey(k)) {
        out::Record r("stat");
        r.str("key", (kRelayPrefix + k).str());
        // the fields in the job's order (a json::Object has none): by the
        // position of `"<name>":` in its line (inside a string value a
        // quote is escaped, so the first match is the field's)
        std::vector<std::pair<size_t, std::string>> order;
        for (const auto &[f, val] : *o)
          if (f != "kind" && f != "key" && f != "text")
            order.emplace_back(line.find(("\"" + f + "\":").str()), f.str());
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
          result = s->str();
      } else if (*kind == "replay") {
        if (auto s = o->getString("op_name"))
          cutName = s->str();
      }
    }
  }
  if (rc < 0) {
    diag::error("unroll.cut-check", "the cut query's run failed: " + error);
    return status("error", 1);
  }
  if (rc == 0 && result == "unsat")
    return status("unreachable", 0);
  if (rc == 0 && result == "sat") {
    std::optional<unsigned> i = cutIndexOf(cutName);
    if (!i || *i >= job.cuts.size()) {
      diag::error("unroll.cut-check",
                  "the cut query's counterexample names no cut (its failing "
                  "assert is '" +
                      cutName + "')");
      return status("error", 1);
    }
    return status("reached", 9, &job.cuts[*i]);
  }
  if (rc == 3 || (rc == 0 && result == "unknown"))
    return status("unknown", 3);
  diag::error("unroll.cut-check", "the cut query's run ended with status " +
                                      std::to_string(rc) +
                                      " (its diagnostics above)");
  return status("error", rc ? rc : 1);
}

} // namespace sea::cutcheck

#endif // SEA_VC_TOOL_CUTCHECK_H
