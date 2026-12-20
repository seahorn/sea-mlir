// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- CheckInbJob.h - sea-vc --check-inb: the A-INB discharge job -*- C++
//-*-===//
//
// docs/design/CheckInb.md. The selected abstract program is instrumented
// (sea-check-inb: a bounds check before every access, the program's asserts
// dropped, tier (a) static discharge) and split (sea-split-asserts: one
// program per check left, the earlier checks assumed). Each part is then an
// ordinary safety job: sea-vc runs itself on it, with the command line's
// options (--lower, --seam, --ackermannize=off, the solver, --timeout, ...),
// in a process of its own, and reads its jsonl output. One
// `check-inb.part:` line per part, then the verdict: unsat iff every part
// is unsat.
//
// A part runs in its own process: the safety flow of sea-vc is one long
// main() with global state (the output emitter, the warning summary, the
// assumption ledger), and a part needs all of it, fresh. A process per
// part also bounds each part's memory (--mem-limit) and leaves room for
// running parts in parallel later.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_CHECKINBJOB_H
#define SEA_VC_TOOL_CHECKINBJOB_H

#include "sea/Dialect/Sea/FloatingPoint.h"
#include "sea/Dialect/Sea/FpOps.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Expr/Smt/LogicGuard.h"
#include "sea/Interp/Interpreter.h"
#include "sea/Interp/ReachTargets.h"
#include "sea/Support/Diag.h"
#include "sea/Support/Output.h"
#include "sea/Support/Version.h"
#include "sea/Support/WriteFile.h"
#include "sea/Transforms/Lemmas.h"
#include "sea/Transforms/Passes.h"
#include "sea/Transforms/RangeFold.h"
#include "sea/Transforms/Unroll.h"
#include "sea/VC/Split.h"
#include "sea/VC/VCGen.h"

#include "CutCheck.h"
#include "JobDirCleanup.h"
#include "OptionTokens.h"

#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/Matchers.h"
#include "mlir/IR/OperationSupport.h"
#include "mlir/Pass/PassManager.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/JSON.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/Program.h"
#include "llvm/Support/SHA256.h"
#include "llvm/Support/raw_ostream.h"

#include <algorithm>
#include <chrono>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace sea::checkinb {

/// --split-asserts-only: which one assert to check, in the words of its
/// `split-asserts.part` line. Fields separated by blanks, each
/// `<key>=<value>` with key `name`, `at`, `inlined-at`, `conjunct` (the
/// line's fields, compared as text), `ctx` (the unroll context, `[3,0]`,
/// compared as a context) or `part` (the number after
/// `split-asserts.part:`); a lone word without `=` is a name. An assert
/// matches when every given field equals its own (an absent field of the
/// assert, as `name` of an unnamed one or `ctx` of one not in an unrolled
/// copy, matches nothing).
///
/// sea-vc --reach-only: the same syntax selects reach targets, in the words
/// of their `reach:` line: `name`, `at`, `inlined-at` (of `at=`), `site`
/// (the reach site) and `id` (SelectorKeys::Reach).
struct AssertSelector {
  /// the option's value, as given
  std::string text;
  std::optional<std::string> at, inlinedAt, name, conjunct, id;
  /// ctx=, in ctxText's form (parsed and printed again)
  std::optional<std::string> ctx;
  std::optional<unsigned> part;
  std::optional<int64_t> site;
};

/// The keys a selector may have: --split-asserts-only's (name, at,
/// inlined-at, conjunct, ctx, part) or --reach-only's (name, at, inlined-at,
/// site, id).
enum class SelectorKeys { SplitAsserts, Reach };

/// Parses \p s into \p sel; false with \p error on an empty selector, an
/// unknown key, an empty value, a key given twice, a part / site that is
/// no number or a ctx that is no non-empty context.
inline bool
parseAssertSelector(llvm::StringRef s, AssertSelector &sel, std::string &error,
                    SelectorKeys keys = SelectorKeys::SplitAsserts) {
  const bool reach = keys == SelectorKeys::Reach;
  sel = AssertSelector();
  sel.text = s.str();
  llvm::SmallVector<llvm::StringRef> words;
  s.split(words, ' ', -1, /*KeepEmpty=*/false);
  if (words.empty()) {
    error = "an empty selector";
    return false;
  }
  for (llvm::StringRef w : words) {
    w = w.trim();
    if (w.empty())
      continue;
    auto [key, value] = w.split('=');
    if (!w.contains('=')) {
      value = key;
      key = "name";
    }
    if (value.empty()) {
      error = "'" + w.str() + "' has no value";
      return false;
    }
    std::optional<std::string> *field = key == "name"         ? &sel.name
                                        : key == "at"         ? &sel.at
                                        : key == "inlined-at" ? &sel.inlinedAt
                                        : key == "conjunct" && !reach
                                            ? &sel.conjunct
                                        : key == "id" && reach ? &sel.id
                                                               : nullptr;
    if (key == "site" && reach) {
      int64_t n;
      if (value.getAsInteger(10, n) || n < 0) {
        error = "site=" + value.str() + " is no reach site";
        return false;
      }
      if (sel.site) {
        error = "site= given twice";
        return false;
      }
      sel.site = n;
      continue;
    }
    if (key == "ctx" && !reach) {
      llvm::SmallVector<int64_t, 4> es;
      if (mlir::failed(parseCtxText(value, es)) || es.empty()) {
        error = "ctx=" + value.str() +
                " is no unroll context (`[i,j,...]`, as on the "
                "`split-asserts.part` line; an assert outside every "
                "unrolled copy has no ctx=)";
        return false;
      }
      if (sel.ctx) {
        error = "ctx= given twice";
        return false;
      }
      sel.ctx = ctxText(es);
      continue;
    }
    if (key == "part" && !reach) {
      unsigned n;
      if (value.getAsInteger(10, n)) {
        error = "part=" + value.str() + " is no part number";
        return false;
      }
      if (sel.part) {
        error = "part= given twice";
        return false;
      }
      sel.part = n;
      continue;
    }
    if (!field) {
      error = "unknown field '" + key.str() + "' (the fields are " +
              (reach ? "name=, at=, inlined-at=, site=, id="
                     : "name=, at=, inlined-at=, conjunct=, ctx=, part=") +
              "; a lone word is a name)";
      return false;
    }
    if (*field) {
      error = key.str() + "= given twice";
      return false;
    }
    *field = value.str();
  }
  return true;
}

struct JobOptions {
  /// the job: the A-INB discharge (--check-inb: bounds checks instead of
  /// the program's asserts) or the per-assert split of the program's own
  /// asserts (--split-asserts, docs/design/RecoverAsserts.md: no
  /// instrumentation, the full lowering, the command line's solver)
  enum class Kind { CheckInb, SplitAsserts } kind = Kind::CheckInb;
  bool splitAsserts() const { return kind == Kind::SplitAsserts; }
  /// the prefix of the job's output lines and error kinds
  llvm::StringRef prefix() const {
    return splitAsserts() ? "split-asserts" : "check-inb";
  }
  /// this sea-vc
  std::string self;
  /// the options every part runs with (the command line's, without the
  /// input, --check-inb*, --program and --format)
  std::vector<std::string> partArgs;
  /// where the parts and their outputs go (empty: a temporary directory,
  /// removed at the end)
  std::string dir;
  bool staticDischarge = true;
  bool memhavocNullNoop = true;
  /// --check-inb-range-fold: sea-range-fold on the program with every
  /// check, before the split (docs/design/CheckInb.md, "Range fold");
  /// Check: the job checks those folds instead of the bounds
  RangeFoldMode rangeFold = RangeFoldMode::Off;
  /// stop starting parts after this many seconds (0: no limit); the parts
  /// not run are `skipped` and the verdict is unknown
  unsigned maxSeconds = 0;
  /// --split-asserts-log: per part, the locations of the asserts it
  /// assumes (a `split-asserts.assumed:` line)
  bool logAssumed = false;
  /// --split-asserts-only: check only the assert it selects (the others
  /// stay assumed as in its part, unchecked); unset: every assert
  std::optional<AssertSelector> only;
  /// --split-asserts under --seam with premises, on an abstract program:
  /// write the program before the lowering (abstract.mlir) and give each
  /// part --abstract-in, which classifies a SeaM replay failure as the one
  /// query does (vc.seam-inb-spurious)
  bool writeAbstract = false;
  /// --check-inb-keep: a temporary directory stays (and is printed)
  bool keep = false;
  /// --vcgen-only: write the parts and the manifest, run no part
  bool prepareOnly = false;
  /// the lemmas whose obligations no part checks (sea-vc's
  /// assume.lemma-obligations: --check-inb on a module with lemmas, whose
  /// applications are assumed implications, or --split-asserts on an input
  /// program that lost its obligations; 0: none): the job prints the line
  /// and lists `lemma-obligations` in under= (--check-inb: also in the
  /// manifest's discharge.under), since its parts drop the program's
  /// sea.lemmas
  uint64_t lemmaObligations = 0;
  /// the axiom instances of the program (sea-vc's assume.uf-axiom: axioms
  /// applied, instances; 0: none): every part keeps them (the parts are the
  /// lowered program, cone-pruned under --split-asserts), so the job prints
  /// the line and lists `uf-axiom` in under=
  /// (docs/design/UninterpretedFunctions.md, 9.6, 9.7)
  uint64_t ufAxiomLemmas = 0, ufAxiomInstances = 0;
  /// a pair program of sea-summarize-loops (sea-vc's
  /// assume.pair-iteration): the iteration program and the number of its
  /// asserts the pair program assumes (0: none, not a pair program); the
  /// job prints the line and lists `pair-iteration` in under=
  std::string pairIterationProgram;
  uint64_t pairIterationAsserts = 0;
  /// the input file (for the manifest: its path and hash) and the job's
  /// own command line (argv[1..])
  std::string source;
  std::vector<std::string> jobArgs;
  /// sea-lower-box-all's expand-max (sea-vc --box-all-expand)
  unsigned boxAllExpand = kBoxAllExpandDefault;
  /// the lowering, as --lower would run it (its options); the job runs its
  /// stages itself (docs/design/CheckInb.md, "Instrument, optimize,
  /// lower, unique")
  VCLowerConfig lower;
  /// the pointer mode resolved on the input (--ptr-mode for each part,
  /// which sees a lowered program)
  std::string ptrMode;
  /// the command line's --split / --split-leaves selectors, which every
  /// part gets (`@<file>:<line>[:<col>]` and `nd.<site>` only: value and
  /// block names are numbered per part, refused by sea-vc): the job
  /// resolves them on each part that runs before it writes any (a part
  /// that cannot is the run's vc.split-target error); empty: none
  std::vector<std::string> splitBool, splitLeaves;
  /// the steps a part runs on its program before it resolves the
  /// selectors, in that order, and which change its names: --print-refs
  /// (sea-print-weaken names print operands `print.<n>`) and
  /// --sink-assumes (new values)
  PrintRefs printRefs = PrintRefs::AsIs;
  bool sinkAssumes = false;
  /// the parts' solver and why (`check-inb.solver:`), and the read-only
  /// array mode when the job chose it (partDefaults)
  std::string solverName, solverReason, roArraysNote;
  /// the job's answer (`none`, its verdict): sea-vc holds it and prints the
  /// run's one `result:` line once the status is final (a verdict only with
  /// status 0); unset: a `result:` record on the emitter at once
  std::function<void(llvm::StringRef, int)> emitResult;
  /// --unroll-check-cuts (docs/design/Unroll.md, "Composition with a
  /// job"): called with the instrumented program (the bounds checks in,
  /// the program's asserts dropped), before anything else changes it; it
  /// makes the cut query of a copy. Unset: no cut check.
  std::function<mlir::LogicalResult(ProgramOp)> cutQuery;
  /// Runs the cut check (its lines on the emitter, no `result:`) and
  /// returns its status (0: no cut reachable, 9: some cut reachable, ...);
  /// called only for an unsat verdict with status 0, before
  /// `check-inb.discharges`, whose `under=` keeps `unroll-bound` unless
  /// the status is 0; then `under=` adds the assumptions in effect of the
  /// cut query's answer (its `assume.*` names, filled in \p assumes), on
  /// which the discharge of the bound rests. Set with cutQuery.
  std::function<int(std::vector<std::string> &assumes)> cutCheck;
};

/// What one part's run said.
struct PartRun {
  unsigned index = 0;
  int64_t checkId = -1;
  std::string at;
  std::string result = "error";
  int status = 1;
  double seconds = 0, solveSeconds = -1;
  std::string failAt;
  /// the call sites of the failing assert's inlined position (innermost
  /// caller first); empty when it was not inlined
  std::vector<std::string> failAtInlined;
  /// the named assumptions its answer rests on: the `assume.<name>` lines
  /// that are in effect (a field not 0, or the state word `vc`)
  std::vector<std::string> assumes;
  /// the kinds (tags) of its warnings and errors: its diag records
  std::vector<std::string> diagKinds;
  /// its first error: the text of its first diag record of level error
  /// (all its lines), its tag (else empty) and its fields (level, tag,
  /// message, loc, notes); without one, the first error line of its stderr
  /// (a crash), no fields
  std::string firstError, errorKind;
  std::vector<std::pair<std::string, std::string>> errorFields;
  /// its run failed a premise assert (sea.premise; --symbolic-size=assert):
  /// the `premise.failed:` line and its jsonl fields (in record order)
  std::string premiseText;
  std::vector<std::pair<std::string, std::string>> premiseFields;
  /// its model, as it printed it after a sat answer: its `nondet`,
  /// `memread`, `print*` and `uf-*` records, in order (isModelRecord)
  std::vector<out::Record> model;
  /// its sat holds for the model's table of an uninterpreted function only
  /// (`uf-cex` unconfirmed, or model-only= of sea.uf functions): ` uf=model`
  /// on its part line
  bool ufModel = false;
};

/// A record of a part's model: what sea-vc prints of a sat answer's
/// counterexample (the nondet values, the memory reads, the program's
/// prints, the tables of uninterpreted functions and what the answer rests
/// on: `fnval` (sea.uf values), `uf-value`, `uf-cex*`, e.g. `model-only=`
/// of sea.uf functions), not
/// the replay's verdict (`replay`, `validate`).
inline bool isModelRecord(llvm::StringRef kind) {
  return kind == "nondet" || kind == "memread" || kind == "print" ||
         kind.starts_with("print.") || kind == "fnval" || kind == "uf-value" ||
         kind.starts_with("uf-cex");
}

inline std::string locText(mlir::Location loc) {
  if (auto fl = loc->findInstanceOf<mlir::FileLineColLoc>())
    return (fl.getFilename().strref() + ":" + llvm::Twine(fl.getLine()) + ":" +
            llvm::Twine(fl.getColumn()))
        .str();
  std::string s;
  llvm::raw_string_ostream os(s);
  loc.print(os);
  return s;
}

/// The call sites `loc` was inlined at (sea::inlinedAtOf: a CallSiteLoc's
/// callers), innermost caller first, as `<file>:<line>:<col>`; empty when
/// it was not inlined. locText keeps the innermost position (the callee's):
/// the parts of an assert in a helper inlined at two lines share `at`, and
/// the call sites tell them apart (`inlined-at=`, jsonl `<key>_inlined`, as
/// formatLoc / addLocFields show them).
inline std::vector<std::string> inlinedAtTexts(mlir::Location loc) {
  std::vector<std::string> sites;
  for (mlir::FileLineColLoc c : inlinedAtOf(loc))
    sites.push_back(fileLocText(c));
  return sites;
}

/// ` inlined-at=<file:line:col>[,...]` (sea::printInlinedAt's text) of
/// inlinedAtTexts, after the position it belongs to; empty for none.
inline std::string inlinedAtText(llvm::ArrayRef<std::string> sites) {
  return sites.empty() ? std::string()
                       : " inlined-at=" + llvm::join(sites, ",");
}

/// The jsonl form of a list of positions' inlinedAtTexts, as `path_inlined`
/// (sea::addPathFields): an array of arrays, one per position (an empty
/// array: not inlined); empty (the field is omitted) when none was inlined.
inline std::string
inlinedListJson(llvm::ArrayRef<std::vector<std::string>> sites) {
  if (llvm::all_of(sites, [](const auto &v) { return v.empty(); }))
    return "";
  std::string j = "[";
  for (auto [i, v] : llvm::enumerate(sites))
    j += (i ? "," : "") + out::jstrs(v);
  return j + "]";
}

/// The top-level fields of a JSON object \p line (valid JSON: json::parse
/// read it), in their order: each key and its value's text as written
/// (llvm::json::Object does not keep the order).
inline std::vector<std::pair<std::string, std::string>>
topLevelFields(llvm::StringRef line) {
  std::vector<std::pair<std::string, std::string>> fields;
  size_t i = 0, n = line.size();
  auto skipSpace = [&] {
    while (i < n && llvm::isSpace(line[i]))
      ++i;
  };
  // past the string that starts at i (a quote)
  auto skipString = [&] {
    for (++i; i < n && line[i] != '"'; ++i)
      if (line[i] == '\\')
        ++i;
    ++i;
  };
  skipSpace();
  if (i >= n || line[i] != '{')
    return fields;
  ++i;
  while (true) {
    skipSpace();
    if (i >= n || line[i] != '"')
      return fields;
    size_t k0 = i;
    skipString();
    llvm::Expected<llvm::json::Value> key =
        llvm::json::parse(line.slice(k0, i));
    if (!key) {
      llvm::consumeError(key.takeError());
      return fields;
    }
    skipSpace();
    ++i; // ':'
    skipSpace();
    size_t v0 = i;
    int depth = 0;
    for (; i < n; ++i) {
      char c = line[i];
      if (c == '"') {
        skipString();
        --i;
      } else if (c == '{' || c == '[') {
        ++depth;
      } else if (c == '}' || c == ']') {
        if (depth == 0)
          break;
        --depth;
      } else if (c == ',' && depth == 0) {
        break;
      }
    }
    fields.emplace_back(key->getAsString().value_or("").str(),
                        line.slice(v0, i).rtrim().str());
    if (i >= n || line[i] == '}')
      return fields;
    ++i; // ','
  }
}

/// Reads a part's jsonl output: the result, the solver time, the failing
/// assert's location, its diagnostics (diag records), its model.
inline void readPartOutput(llvm::StringRef path, PartRun &r) {
  auto buf = llvm::MemoryBuffer::getFile(path);
  if (!buf)
    return;
  llvm::SmallVector<llvm::StringRef> lines;
  (*buf)->getBuffer().split(lines, '\n', -1, false);
  for (llvm::StringRef line : lines) {
    llvm::Expected<llvm::json::Value> v = llvm::json::parse(line);
    if (!v) {
      llvm::consumeError(v.takeError());
      continue;
    }
    const llvm::json::Object *o = v->getAsObject();
    if (!o)
      continue;
    std::optional<llvm::StringRef> kind = o->getString("kind");
    if (!kind)
      continue;
    if (*kind == "result") {
      if (auto s = o->getString("value"))
        r.result = s->str();
    } else if (*kind == "stat") {
      auto key = o->getString("key");
      if (key && *key == "solve-time") {
        if (auto d = o->getNumber("value"))
          r.solveSeconds = *d;
        else if (auto s = o->getString("value")) {
          double x;
          if (!s->getAsDouble(x))
            r.solveSeconds = x;
        }
      }
      // a named assumption in effect: a nonzero count or `vc`
      if (key && key->starts_with("assume.")) {
        bool active = cutcheck::assumeInEffect(*o);
        std::string name =
            key->drop_front(llvm::StringRef("assume.").size()).str();
        if (active && !llvm::is_contained(r.assumes, name))
          r.assumes.push_back(name);
      }
    } else if (*kind == "premise") {
      // a failed premise assert (sea-vc's premise record): kept whole
      if (auto t = o->getString("text"))
        r.premiseText = t->str();
      r.premiseFields.clear();
      for (llvm::StringRef k :
           {"status", "name", "size", "room", "at", "at_inlined", "at_name"})
        if (const llvm::json::Value *val = o->get(k)) {
          std::string j;
          llvm::raw_string_ostream js(j);
          js << *val;
          r.premiseFields.emplace_back(k.str(), j);
        }
    } else if (isModelRecord(*kind)) {
      // kept whole: its fields as written, in their order, its text
      out::Record m(*kind);
      for (auto &[k, raw] : topLevelFields(line))
        if (k != "kind" && k != "text")
          m.set(k, std::move(raw));
      if (auto t = o->getString("text"))
        m.text = t->str();
      if (*kind == "uf-cex")
        if (auto v = o->getString("value"); (v && *v == "unconfirmed") ||
                                            o->getString("model_only") ||
                                            o->getString("table"))
          r.ufModel = true;
      r.model.push_back(std::move(m));
    } else if (std::optional<diag::ReadRecord> d = diag::readRecord(*o)) {
      // the kind is the record's tag, also for a multi-line error (whose
      // text has the `[kind]` on its last line)
      if (!d->tag.empty() && !llvm::is_contained(r.diagKinds, d->tag))
        r.diagKinds.push_back(d->tag);
      if (r.firstError.empty() && d->level == "error" && !d->text.empty()) {
        r.firstError = d->text;
        r.errorKind = d->tag;
        r.errorFields = d->fields;
      }
    } else if (*kind == "replay") {
      // the failing assert itself (assert-op): the check's access. Not
      // `at` (assert-at, where the condition is computed), which for a
      // condition folded to a constant names an unrelated op. With it its
      // call sites (`op_inlined`, else `at_inlined`), when it was inlined
      llvm::StringRef field = o->getString("op") ? "op" : "at";
      if (auto s = o->getString(field))
        r.failAt = s->str();
      r.failAtInlined.clear();
      if (const llvm::json::Array *a = o->getArray((field + "_inlined").str()))
        for (const llvm::json::Value &c : *a)
          if (auto s = c.getAsString())
            r.failAtInlined.push_back(s->str());
    }
  }
}

/// What a part's stderr adds to its diag records (readPartOutput first):
/// its first error line when it has no error record (a crash). Every
/// diagnostic of a part is a record, those of its --config file and
/// command line included: its argv has --format=jsonl, which sea-vc reads
/// before both (sea::diag::formatOption). Its stderr has no kinds: logs,
/// a crash, an option value error of cl (with an error record).
inline void readPartDiags(llvm::StringRef path, PartRun &r) {
  if (!r.firstError.empty())
    return;
  auto buf = llvm::MemoryBuffer::getFile(path);
  if (!buf)
    return;
  llvm::SmallVector<llvm::StringRef> lines;
  (*buf)->getBuffer().split(lines, '\n', -1, false);
  for (llvm::StringRef line : lines) {
    line = line.rtrim();
    if (line.starts_with("Error:") || line.contains("error:")) {
      r.firstError = line.str();
      return;
    }
  }
}

/// A part without its assert: a bug of the split.
inline mlir::LogicalResult postconditionFailedNoAssert(ProgramOp part) {
  diag::error("vc.check-inb-part",
              "sea-check-inb: part @" + part.getSymName() +
                  " has no assert (a bug of sea-split-asserts)",
              part.getLoc());
  return mlir::failure();
}

/// The worst of two exit statuses of parts: a bug or an error (5, 2, 6, 4,
/// 1, in that order) over a budget stop (8) over unknown (3) over a decided
/// part (0).
inline int worseStatus(int a, int b) {
  auto rank = [](int s) {
    switch (s) {
    case 0:
      return 0;
    case 3:
      return 1;
    case 8:
      return 2;
    case 1:
      return 3;
    case 4:
      return 4;
    case 6:
      return 5;
    case 2:
      return 6;
    case 5:
      return 7;
    default:
      return 3;
    }
  };
  return rank(a) >= rank(b) ? a : b;
}

/// The options of every part, from the job's expanded command line (no
/// --config, no response file): one `--name[=value]` token per option (a
/// two-token option joined), positionals (the input) dropped, the job's
/// own options and the lowering's dropped (a part is lowered already), and
/// so are diagnostic output options (--log-file, crash reproducers, IR
/// dumps): the job directory stays relocatable. An option that writes one
/// file every part would share, when in effect, is refused (false, \p bad
/// says which).
inline bool partArguments(llvm::ArrayRef<const char *> args,
                          std::vector<std::string> &out, std::string &bad) {
  // the job's own options, and the lowering's: a part is lowered already
  static const llvm::StringSet<> dropped = {
      "check-inb", "check-inb-dir", "check-inb-keep", "check-inb-static",
      "check-inb-max-time", "check-inb-range-fold", "split-asserts",
      "split-asserts-dir", "split-asserts-max-time", "split-asserts-log",
      "split-asserts-only", "recover-asserts", "abstract-in",
      "recover-asserts-markers", "program", "format", "vcgen-only", "config",
      "link", "link-override-uf", "lower", "lower-opt", "lower-disable",
      "range-fold", "expand-memmove", "box-all-expand", "merge-witnesses",
      "place-in", "place-out", "symbolic-size", "max-symbolic-size",
      "place-slots", "place-redzone", "ptr-meta-addr", "ptr-meta-root",
      "widen-memory", "widen-memory-report", "widen-memory-per-class",
      "ptr-mode", "ptr-int-idiom",
      // the unrolling (a part is unrolled already; the loops file is the
      // run's) and the cut check (the job's, after the parts)
      "unroll", "unroll-at", "unroll-bounds", "unroll-loops-out",
      "unroll-check-cuts", "x-cut-query-arg", "x-cut-query-from-round",
      // diagnostic output (logs,
      // crash reproducers, IR dumps):
      // not passed on, so the job
      // directory stays relocatable;
      // add one when running a part
      "log-file", "info-output-file", "mlir-pass-pipeline-crash-reproducer",
      "mlir-print-ir-tree-dir", "crash-diagnostics-dir"};
  // options that write one file (or stdout) every part would share
  static const llvm::StringSet<> shared = {
      "smt2",           "print-lowered", "seam-trail",     "ack-dump-pairs",
      "ack-relax-smt2", "split-smt2",    "model-trail-out"};
  return forEachOption(
      args, [&](llvm::StringRef name, bool hasValue, const std::string &v) {
        if (dropped.contains(name))
          return true;
        // a shared output option in effect: no value (a flag), or a value
        // other than false / 0 / empty (a profile may turn one off)
        auto inEffect = [&] {
          if (!hasValue)
            return true;
          std::string lv = llvm::StringRef(v).lower();
          return !(lv.empty() || lv == "false" || lv == "0");
        };
        if (shared.contains(name) && !inEffect())
          return true;
        if (shared.contains(name)) {
          bad = "--" + name.str() +
                " writes one output that every part would share; run it on a "
                "part instead (the job directory: --check-inb-dir / "
                "--split-asserts-dir, the manifest's argv)";
          return false;
        }
        out.push_back(optionToken(name, hasValue, v));
        return true;
      });
}

/// The defaults of the parts' solver (docs/design/CheckInb.md, "The parts'
/// solver"), applied to \p args (the parts' options, partArguments'
/// output). An explicit --solver= of the command line wins and is passed
/// through. Else a z3-only option (--z3-tactic, --z3-logic, --z3-param,
/// --z3-aig-max-memory, --z3-plant-error, --seam-check-rlimit) keeps z3
/// (reason: the option);
/// else the solver is Yices when the binary has it (\p haveYices), z3
/// otherwise (said in \p reason). With z3, `--ro-arrays=uf` unless the
/// command line gave --ro-arrays=: exact, and it cuts z3's time on the
/// parts' read-only arrays; not passed for Yices and Bitwuzla (not
/// measured with it). With z3 and --z3-logic=L (the parts' queries keep
/// the memory they read as arrays or, with --ro-arrays=uf, functions:
/// --check-inb needs --ackermannize=off), the default follows L, which
/// the logic guard holds every part to (sea/Expr/Smt/LogicGuard.h): L
/// with UF keeps `uf`; L with arrays but no UF gets `--ro-arrays=array`
/// (roNote `array (--z3-logic)`); L with neither is refused (false,
/// \p error): every part that reads memory would fail. An explicit
/// --ro-arrays= wins (the guard refuses a part outside L). \p roNote: what
/// happened to --ro-arrays. \p ignored: the z3-only options an explicit
/// non-z3 solver ignores.
inline bool partDefaults(std::vector<std::string> &args, bool haveYices,
                         std::string &solver, std::string &reason,
                         std::string &roNote, std::vector<std::string> &ignored,
                         std::string &error) {
  static const llvm::StringSet<> z3Only = {
      "z3-tactic",      "z3-logic",          "z3-param",
      "z3-plant-error", "z3-aig-max-memory", "seam-check-rlimit"};
  std::string explicitRo, logic;
  std::vector<std::string> z3Opts;
  bool hasSolver = false, hasRo = false;
  for (const std::string &a : args) {
    llvm::StringRef r(a);
    if (r.consume_front("--solver=")) {
      solver = r.str();
      hasSolver = true;
    } else if (r.consume_front("--ro-arrays=")) {
      explicitRo = r.str();
      hasRo = true;
    } else if (r.starts_with("--")) {
      auto [name, value] = r.drop_front(2).split('=');
      // a value that leaves the option off (its default, as in sea-vc.cpp)
      // does not count: --z3-tactic=default, --z3-logic=, --z3-param=,
      // --z3-plant-error=false|0, --seam-check-rlimit=0
      bool neutral = false;
      if (name == "z3-logic")
        logic = value.str(); // the last one counts, as for cl::opt
      if (name == "z3-tactic")
        neutral = value == "default";
      else if (name == "z3-logic" || name == "z3-param")
        neutral = r.contains('=') && value.empty();
      else if (name == "z3-plant-error")
        neutral =
            r.contains('=') &&
            llvm::is_contained({"false", "False", "FALSE", "0", ""}, value);
      else if (name == "seam-check-rlimit")
        neutral = value == "0";
      if (z3Only.contains(name) && !neutral &&
          !llvm::is_contained(z3Opts, "--" + name.str()))
        z3Opts.push_back("--" + name.str());
    }
  }
  if (hasSolver) {
    reason = "--solver";
    if (solver != "z3")
      ignored = z3Opts;
  } else if (!z3Opts.empty()) {
    solver = "z3";
    reason = z3Opts.front();
    args.push_back("--solver=z3");
  } else if (haveYices) {
    solver = "yices";
    reason = "default";
    args.push_back("--solver=yices");
  } else {
    solver = "z3";
    reason = "no yices in this build";
    args.push_back("--solver=z3");
  }
  std::optional<solver::LogicTheories> theories;
  if (solver == "z3" && !logic.empty()) {
    std::string why;
    theories = solver::parseLogic(logic, why);
    if (!theories) {
      error = "--z3-logic '" + logic + "': " + why;
      return false;
    }
  }
  if (hasRo)
    roNote = explicitRo + " (--ro-arrays)";
  else if (theories && !theories->uf && theories->arrays) {
    args.push_back("--ro-arrays=array");
    roNote = "array (--z3-logic)";
  } else if (theories && !theories->uf) {
    error = "--z3-logic=" + logic +
            " admits neither arrays nor uninterpreted functions, and a part "
            "that reads memory keeps it as one of them (--check-inb needs "
            "--ackermannize=off; --ro-arrays=uf states read-only arrays as "
            "functions): every such part would fail. Use a logic with A or "
            "UF (QF_ABV, QF_UFBV, QF_AUFBV, ALL)";
    return false;
  } else if (solver == "z3") {
    args.push_back("--ro-arrays=uf");
    roNote = "uf (default)";
  } else
    roNote = "array (default)";
  return true;
}

/// One part as the manifest describes it: everything an outside runner
/// needs to run it (docs/design/CheckInb.md, "The manifest").
struct PartSpec {
  unsigned index = 0;
  int64_t checkId = -1;
  std::string at;
  /// the call sites of `at` when its assert was inlined (inlinedAtTexts)
  std::vector<std::string> atInlined;
  /// the name of its assert's location (locNameOf), else empty
  std::string atName;
  /// the unroll context of its assert (AssertWhere::ctx), else empty
  std::string ctx;
  /// file names in the job directory
  std::string mlir, stdoutFile, stderrFile;
  /// the exact command line (argv[0] the sea-vc binary; absolute paths)
  std::vector<std::string> argv;
  /// the part's own solver when it is not the job's (fpPartSolver), else
  /// empty
  std::string solver;
};

/// The solver of a --check-inb part encoded with floating-point terms
/// (sea::encodesFpTerms; docs/design/CheckInb.md, "The parts' solver"):
/// z3 when the job's parts default to Yices, which takes no FP term; empty
/// (the job's solver) otherwise. A solver the command line names is kept
/// (Yices then refuses the part, vc.fp-solver), and so is z3 chosen for a
/// z3-only option or a build without Yices.
inline llvm::StringRef fpPartSolver(llvm::StringRef solver,
                                    llvm::StringRef reason) {
  return solver == "yices" && reason == "default" ? "z3" : "";
}

/// The manifest's format version: 1. Fields are only ever added.
constexpr unsigned kManifestVersion = 1;

/// The SHA-256 of a file, hex; empty if it cannot be read.
inline std::string sha256Of(llvm::StringRef path) {
  auto buf = llvm::MemoryBuffer::getFile(path);
  if (!buf)
    return "";
  auto h = llvm::SHA256::hash(llvm::arrayRefFromStringRef((*buf)->getBuffer()));
  return llvm::toHex(h, /*LowerCase=*/true);
}

/// The job's answer \p v: to JobOptions::emitResult, else a `result:` record
inline void emitJobResult(const JobOptions &o, out::Emitter &out,
                          llvm::StringRef v, int status) {
  if (o.emitResult) {
    o.emitResult(v, status);
    return;
  }
  out::Record rec("result");
  rec.str("value", v);
  rec.text = ("result: " + v).str();
  out.emit(rec);
}

/// What the job reports of its program, read before sea-split-asserts
/// consumes it: the job holds these, not the program, after the split.
struct ProgramFacts {
  /// sea-check-inb's counters (kCheckInbStatsAttr), the memhavocs the
  /// lowering guarded or dropped as no-ops on null added to null-noop
  uint64_t checks = 0, staticN = 0, left = 0, zero = 0, nullNoop = 0;
  /// the pointer width (the narrowest one, if several)
  unsigned ptrWidth = 64;
  /// the largest placed object (A-NOWRAP)
  llvm::APInt largestObject = llvm::APInt(128, 0);
  /// placement bounded symbolic sizes (kSymbolicSizeBoundAttr)
  bool sizeBound = false;
  /// --ptr-int-idiom: the idioms rewritten (kPtrIntIdiomStatsAttr)
  uint64_t ptrIntIdioms = 0;
  /// sea-lower-fat-pointers: the bounds checks (and the program's own
  /// queries) that read a loaded pointer's metadata without an address
  /// check (kPtrMetaAttr unchecked; --ptr-meta-addr=off), and those with
  /// one (checked; --ptr-meta-addr=check); what rests on which assumption
  PtrMetaCounts ptrMeta;
};

/// The facts of the instrumented program: the pointer width and
/// sea-check-inb's counters.
inline ProgramFacts readCheckInbFacts(ProgramOp program) {
  ProgramFacts f;
  unsigned w = 0;
  program.walk([&](mlir::Operation *op) {
    for (mlir::Type t : op->getResultTypes())
      if (auto pt = mlir::dyn_cast<PtrType>(t))
        w = w ? std::min(w, pt.getWidth()) : pt.getWidth();
  });
  if (w)
    f.ptrWidth = w;
  if (auto d =
          program->getAttrOfType<mlir::DictionaryAttr>(kCheckInbStatsAttr)) {
    auto get = [&](llvm::StringRef k) -> uint64_t {
      auto a = d.getAs<mlir::IntegerAttr>(k);
      return a ? a.getInt() : 0;
    };
    f.checks = get("checks");
    f.staticN = get("static");
    f.left = get("left");
    f.zero = get("zero-length");
    f.nullNoop = get("null-noop");
  }
  return f;
}

/// The size of the largest placed object (null aside: size 0).
inline llvm::APInt largestPlacedObject(ProgramOp program) {
  llvm::APInt largest(128, 0);
  program.walk([&](SegmentOp seg) {
    if (seg.getKind() == "null")
      return;
    llvm::APInt sz = seg.getSize().zextOrTrunc(128);
    if (sz.ugt(largest))
      largest = sz;
  });
  return largest;
}

/// The facts of the lowered program: the counters its lowering left on it.
inline void readLoweringFacts(ProgramOp program, ProgramFacts &f) {
  // placement's bounds of symbolic sizes, counted on the program
  f.sizeBound = program->hasAttr(kSymbolicSizeBoundAttr);
  // --ptr-int-idiom: the idioms rewritten
  if (auto d =
          program->getAttrOfType<mlir::DictionaryAttr>(kPtrIntIdiomStatsAttr))
    for (llvm::StringRef k : {"select", "mask"})
      if (auto i = d.getAs<mlir::IntegerAttr>(k))
        f.ptrIntIdioms += i.getInt();
  // the metadata of loaded pointers, read with or without an address check
  f.ptrMeta = readPtrMetaCounts(program);
  // the memhavocs guarded (or dropped) as no-ops on the null pointer
  if (auto g =
          program->getAttrOfType<mlir::IntegerAttr>(kMemhavocNullGuardsAttr))
    f.nullNoop += g.getInt();
}

/// The asserts of \p program whose condition is not the constant 1.
inline uint64_t countOpenAsserts(ProgramOp program) {
  uint64_t n = 0;
  program.walk([&](AssertOp a) {
    if (!mlir::matchPattern(a.getCond(), mlir::m_One()))
      ++n;
  });
  return n;
}

/// ` name=<name>` (formatLoc's text of a location's name) after the
/// position and its call sites; empty for none.
inline std::string nameText(llvm::StringRef name) {
  return name.empty() ? std::string() : " name=" + name.str();
}

/// An assert as a line of the job names it: its location (locText), the
/// call sites (inlinedAtTexts), the location's name (locNameOf) and, for a
/// conjunct of a recovered condition, `i/n` (kRecoveredConjunctAttr).
struct AssertWhere {
  std::string at;
  std::vector<std::string> atInlined;
  std::string name;
  std::string conjunct;
  /// the lemma whose obligation the assert belongs to (kLemmaAttr), else
  /// empty
  std::string lemma = {};
  /// the unroll context of the copy the assert is in (kAssertCtxAttr), as
  /// ctxText (`[3,0]`), else empty: with the fields above it tells apart
  /// the copies of one assert
  std::string ctx = {};
};

/// ` ctx=<ctx>` after the fields that name an assert; empty for none.
inline std::string ctxFieldText(llvm::StringRef ctx) {
  return ctx.empty() ? std::string() : " ctx=" + ctx.str();
}

inline AssertWhere assertWhere(AssertOp a) {
  AssertWhere w;
  w.at = locText(a.getLoc());
  w.atInlined = inlinedAtTexts(a.getLoc());
  w.name = locNameOf(a.getLoc()).value_or("");
  if (auto c =
          a->getAttrOfType<mlir::DenseI64ArrayAttr>(kRecoveredConjunctAttr);
      c && c.size() == 2)
    w.conjunct = (llvm::Twine(c[0]) + "/" + llvm::Twine(c[1])).str();
  if (auto l = a->getAttrOfType<mlir::StringAttr>(kLemmaAttr))
    w.lemma = l.getValue().str();
  if (auto c = a->getAttrOfType<mlir::ArrayAttr>(kAssertCtxAttr))
    w.ctx = ctxText(ctxEntries(c));
  return w;
}

/// Does the assert \p w, the line numbered \p index, match \p sel?
inline bool matchesSelector(const AssertSelector &sel, const AssertWhere &w,
                            unsigned index) {
  auto eq = [](const std::optional<std::string> &f, const std::string &v) {
    return !f || (!v.empty() && *f == v);
  };
  return eq(sel.at, w.at) && eq(sel.inlinedAt, llvm::join(w.atInlined, ",")) &&
         eq(sel.name, w.name) && eq(sel.conjunct, w.conjunct) &&
         eq(sel.ctx, w.ctx) && (!sel.part || *sel.part == index);
}

/// Does the reach target \p t match \p sel (SelectorKeys::Reach)? `at` and
/// `inlined-at` are the positions of its `at=`, `name` its location's name.
inline bool matchesReachSelector(const AssertSelector &sel,
                                 const ReachTarget &t) {
  auto eq = [](const std::optional<std::string> &f, const std::string &v) {
    return !f || (!v.empty() && *f == v);
  };
  SourcePositions p = positionsOf(t.loc);
  std::vector<std::string> inlined;
  for (size_t i = 1; i < p.size(); ++i)
    inlined.push_back(fileLocText(p[i]));
  return eq(sel.at, p.empty() ? "" : fileLocText(p.front())) &&
         eq(sel.inlinedAt, llvm::join(inlined, ",")) &&
         eq(sel.name, locNameOf(t.loc).value_or("")) && eq(sel.id, t.id) &&
         (!sel.site || (t.site >= 0 && *sel.site == t.site));
}

/// The fields of an assert's line that select it, as a selector
/// (`part=<i> at=<loc> [inlined-at=..] [name=..] [conjunct=..] [ctx=..]`).
inline std::string selectorText(const AssertWhere &w, unsigned index) {
  return "part=" + std::to_string(index) + " at=" + w.at +
         inlinedAtText(w.atInlined) + nameText(w.name) +
         (w.conjunct.empty() ? "" : " conjunct=" + w.conjunct) +
         ctxFieldText(w.ctx);
}

/// --split-asserts: the job's mark of each assert (its index): those of the
/// program before the lowering (constant ones too), then the premise
/// asserts the memory lowering made; removed right after the optimize
/// stage: the marked asserts the lowering and that stage removed (or
/// folded to true) are the ones `folded=` counts.
inline constexpr llvm::StringLiteral kJobAssertAttr = "sea.split_asserts_job";

/// A new directory, mode 0700, named by \p model with each `%` a random
/// hex digit (in the system's temporary directory if \p inTemp); its path
/// in \p out.
inline std::error_code makeUniqueDirectory(const llvm::Twine &model,
                                           bool inTemp, std::string &out) {
  std::error_code ec;
  for (int tries = 0; tries < 128; ++tries) {
    llvm::SmallString<256> p;
    llvm::sys::fs::createUniquePath(model, p, inTemp);
    ec = llvm::sys::fs::create_directory(p, /*IgnoreExisting=*/false,
                                         llvm::sys::fs::perms::owner_all);
    if (!ec) {
      out = p.str().str();
      return ec;
    }
    if (ec != std::errc::file_exists)
      return ec;
  }
  return ec;
}

inline int runJob(mlir::ModuleOp module, ProgramOp program, const JobOptions &o,
                  out::Emitter &out) {
  using Clock = std::chrono::steady_clock;
  auto secondsSince = [](Clock::time_point t0) {
    return std::chrono::duration<double>(Clock::now() - t0).count();
  };
  mlir::MLIRContext *ctx = module.getContext();
  // read before the job's passes: the bound the checks hold within
  const std::optional<UnrollBoundOf> unrollBound = unrollBoundOf(program);
  // the selected program only
  for (ProgramOp p : llvm::make_early_inc_range(module.getOps<ProgramOp>()))
    if (p != program)
      p.erase();
  std::string name = program.getSymName().str();
  // one pass manager run at a time, on one thread (the passes report
  // through the shared diagnostics)
  ctx->disableMultithreading();
  auto runOn = [&](mlir::ModuleOp m,
                   llvm::function_ref<void(mlir::OpPassManager &)> add) {
    mlir::PassManager pm(ctx);
    add(pm.nest<ProgramOp>());
    return pm.run(m);
  };
  auto run = [&](llvm::function_ref<void(mlir::OpPassManager &)> add) {
    return runOn(module, add);
  };
  const std::string pfx = o.prefix().str();
  // the program before the lowering, for the parts' replay (writeAbstract)
  mlir::OwningOpRef<mlir::ModuleOp> abstractCopy;
  if (o.writeAbstract)
    abstractCopy = module.clone();
  // instrument: tracking markers and boxes first, as the lowering does (the
  // loads of a box's body become ordinary loads at the box's place), then
  // the checks (static discharge included). --split-asserts: no checks,
  // the lowering's prefix
  // --split-asserts: each assert marked (kJobAssertAttr) before any fold,
  // the constant ones too, so that every assert of the program as given
  // (an unrolled copy, an inlined macro's) has a `split-asserts.part`
  // line, the ones the lowering settles with folded=split
  std::vector<AssertWhere> marked;
  auto markAsserts = [&](bool constantToo) {
    program.walk([&](AssertOp a) {
      if (a->hasAttr(kJobAssertAttr) ||
          (!constantToo && mlir::matchPattern(a.getCond(), mlir::m_One())))
        return;
      a->setAttr(kJobAssertAttr,
                 mlir::IntegerAttr::get(mlir::IntegerType::get(ctx, 64),
                                        int64_t(marked.size())));
      marked.push_back(assertWhere(a));
    });
  };
  if (o.splitAsserts()) {
    markAsserts(/*constantToo=*/true);
    if (mlir::failed(run([&](mlir::OpPassManager &prog) {
          addVCLowerPrefix(prog, o.lower);
        })))
      return 1;
  } else if (mlir::failed(run([&](mlir::OpPassManager &prog) {
               prog.addPass(createApplyTrackingPass());
               prog.addPass(createLowerBoxAllPass(o.boxAllExpand));
               prog.addPass(
                   createCheckInbPass(o.staticDischarge, o.memhavocNullNoop));
             })))
    return 1;
  // --unroll-check-cuts: the cut query of the instrumented program
  if (o.cutQuery && mlir::failed(o.cutQuery(program)))
    return 1;
  // what the job reports of the program, read from it before the split
  // consumes it (the pass counters travel on the program as attributes,
  // into the parts too; here they are copied once)
  ProgramFacts facts = readCheckInbFacts(program);
  if (!o.splitAsserts()) {
    out::Record rec("check-inb");
    rec.num("checks", facts.checks)
        .num("static", facts.staticN)
        .num("left", facts.left)
        .num("zero_length", facts.zero);
    rec.text = ("check-inb: checks=" + llvm::Twine(facts.checks) +
                " static=" + llvm::Twine(facts.staticN) +
                " left=" + llvm::Twine(facts.left) +
                " zero-length=" + llvm::Twine(facts.zero))
                   .str();
    out.emit(rec);
  }
  // optimize, lower once (placement, fat pointers), optimize again
  if (mlir::failed(run([&](mlir::OpPassManager &prog) {
        if (!o.splitAsserts()) {
          addVCOptimizeChecks(prog, o.lower);
          // a sea.box.set was checked as one range (sea-check-inb), now
          // expanded as in the lowering, after sccp folded its count
          // (docs/design/BoxSet.md)
          prog.addPass(
              createExpandBoxSetPass(o.lower.keepBoxSet, o.lower.abstract));
          prog.addPass(createScalarizeStructsPass());
        }
        addVCLowerMemory(prog, o.lower);
      })))
    return 1;
  // the largest placed object (A-NOWRAP): the sizes of the segments right
  // after placement (the folds after it erase unused ones), every part's
  // objects among them (null aside: size 0)
  facts.largestObject = largestPlacedObject(program);
  // --split-asserts: the premise asserts the memory lowering made
  // (--symbolic-size=assert) marked too, after the program's; folded= says
  // how many of all the marked asserts the lowering and the optimize stage
  // settled (a `split-asserts.part` line with folded=split each)
  if (o.splitAsserts())
    markAsserts(/*constantToo=*/false);
  const uint64_t assertsAtStart =
      o.splitAsserts() ? marked.size() : countOpenAsserts(program);
  readLoweringFacts(program, facts);
  if (mlir::failed(run([&](mlir::OpPassManager &prog) {
        addVCOptimizeChecks(prog, o.lower);
      })))
    return 1;
  // --check-inb-range-fold (docs/design/CheckInb.md, "Range fold"): the
  // range fold on the program with every check, each earlier check a fact
  // (first failure: an execution past a check passed it), then the
  // optimize stage again to drop what it settled. Off, or nothing folded:
  // the program is as before. Check: the folds become asserts, the checks
  // assumes
  const uint64_t beforeRange = countOpenAsserts(program);
  const bool rangeCheck = o.rangeFold == RangeFoldMode::Check;
  std::map<std::string, int64_t> rangeStats;
  uint64_t rangeFolds = 0;
  if (o.rangeFold != RangeFoldMode::Off) {
    if (mlir::failed(run([&](mlir::OpPassManager &prog) {
          prog.addPass(createRangeFoldPass(o.rangeFold, /*keepAsserts=*/true));
          // check: the folds are checked under the nsw / nuw flags of the
          // program (binding semantics, which the VC encoding drops): each
          // flag an assume before its op, so a sat is a wrong fold, not a
          // broken flag
          if (rangeCheck)
            prog.addPass(createWrapFlagsPass("assume"));
        })))
      return 1;
    if (auto d =
            program->getAttrOfType<mlir::DictionaryAttr>(kRangeFoldStatsAttr)) {
      for (mlir::NamedAttribute a : d)
        if (auto i = llvm::dyn_cast<mlir::IntegerAttr>(a.getValue()))
          rangeStats[a.getName().str()] = i.getInt();
      program->removeAttr(kRangeFoldStatsAttr);
    }
    for (const char *k : {"icmp", "addr", "bool", "select"})
      rangeFolds += rangeStats[k];
    if ((rangeFolds || rangeCheck) &&
        mlir::failed(run([&](mlir::OpPassManager &prog) {
          addVCOptimizeChecks(prog, o.lower);
        })))
      return 1;
  }
  uint64_t beforeSplit = countOpenAsserts(program);
  // the checks the range fold settled (check: none, its asserts are the
  // folds'; --split-asserts: not run)
  const uint64_t rangeFolded =
      !rangeCheck && beforeRange > beforeSplit ? beforeRange - beforeSplit : 0;
  // the marked asserts still there, the marks removed (the parts do not
  // carry them): each is a part (one still constant true is a trivial
  // part, folded=part); the others were settled. An open assert without a
  // mark (a pass made it) leaves the settled ones unknown: no folded=split
  // lines, said by a warning
  std::vector<AssertWhere> settled;
  if (o.splitAsserts()) {
    std::vector<bool> present(marked.size(), false);
    bool unmarked = false;
    uint64_t presentMarked = 0;
    program.walk([&](AssertOp a) {
      auto m = a->getAttrOfType<mlir::IntegerAttr>(kJobAssertAttr);
      a->removeAttr(kJobAssertAttr);
      if (m && uint64_t(m.getInt()) < present.size()) {
        present[m.getInt()] = true;
        ++presentMarked;
      } else if (!mlir::matchPattern(a.getCond(), mlir::m_One())) {
        unmarked = true;
      }
    });
    for (auto [i, w] : llvm::enumerate(marked))
      if (!present[i])
        settled.push_back(w);
    // folded= below: the marked asserts no part checks
    beforeSplit = presentMarked;
    if (unmarked || settled.size() != assertsAtStart - beforeSplit) {
      diag::warn("vc.split-asserts-folded-unknown",
                 "the asserts the lowering settled before the split "
                 "are not known by name (an open assert without the job's "
                 "mark, or a count other than folded=): no "
                 "`split-asserts.part` line with folded=split for them");
      settled.clear();
    }
  }
  // (read before the split consumes the program)
  const bool staticallySafe = isStaticallySafe(program);
  // the lemmas whose obligations are branches of the program
  // (docs/design/Lemmas.md)
  std::vector<std::string> lemmaNames;
  if (auto ls = program->getAttrOfType<mlir::ArrayAttr>(kLemmasAttr))
    for (mlir::Attribute l : ls)
      lemmaNames.push_back(llvm::cast<mlir::StringAttr>(l).getValue().str());
  const uint64_t atStart = o.splitAsserts() ? assertsAtStart : facts.left;
  // folded=: the checks the optimize stages settled, not those of the
  // range fold (--check-inb: checks = static + folded + range-folded +
  // parts); --split-asserts: the marked asserts no part checks
  const uint64_t openAfterFolds = o.splitAsserts() ? beforeSplit : beforeRange;
  const uint64_t folded =
      atStart > openAfterFolds ? atStart - openAfterFolds : 0;
  // the split, one part at a time: a part is a copy of the program pruned
  // to its assert's cone, so the parts of k asserts hold O(k) copies at
  // once. Each part is made, read, optimized, checked and (when it runs)
  // written to a staging directory, then freed; step 1 moves the files
  // into the job directory. The program goes after the last part (from
  // then on only the parts' data and the facts above)
  // the program's asserts in split order (part i checks assert i): their
  // locations (a part's assumed asserts are named by the parts that check
  // them, checked), and what selects them (--split-asserts-only, before
  // any part is made: a selector that matches no assert or several writes
  // no part)
  std::vector<mlir::Location> assertLocs;
  std::vector<AssertWhere> assertWhereList;
  program.walk([&](AssertOp a) {
    assertLocs.push_back(a.getLoc());
    AssertWhere w = assertWhere(a);
    // --split-asserts: the assert's name (a check of --check-inb has its
    // access's location, whose name is no name of the check)
    if (!o.splitAsserts())
      w.name.clear();
    assertWhereList.push_back(std::move(w));
  });
  // a program with no assert has no part (and is not checked for covers)
  unsigned nParts = 0;
  if (!assertLocs.empty()) {
    mlir::FailureOr<unsigned> k = splitAssertsCount(program);
    if (mlir::failed(k))
      return 1;
    nParts = *k;
  }
  if (assertLocs.size() != nParts) {
    diag::error("vc.check-inb-part",
                "sea-split-asserts: " + llvm::Twine(nParts) + " parts of " +
                    llvm::Twine(assertLocs.size()) +
                    " asserts (a bug of sea-split-asserts)");
    return 1;
  }
  // each part's check, before its own optimize merges it
  struct PartCheck {
    int64_t id = -1;
    std::string at;
    /// the call sites of `at` (inlinedAtTexts)
    std::vector<std::string> atInlined;
    /// the name of its location (locNameOf), else empty
    std::string name;
    /// the number of asserts the part assumes (sea-split-asserts)
    int64_t assumed = -1;
    /// --split-asserts: the part numbers of the parts that check them (their
    /// split indices, the same: one program is split, its parts in index
    /// order; checked). Their locations are those parts' `at`
    std::vector<int64_t> assumedIndex;
    /// `i/n`: the assert is conjunct i of n of a split recovered condition
    /// (kRecoveredConjunctAttr), else empty
    std::string conjunct;
    /// the z3 parameters of the lemma whose obligation the assert is part
    /// of (kLemmaZ3ParamsAttr; docs/design/Lemmas.md), else empty
    std::vector<std::string> z3Params;
    /// that lemma's name, else empty
    std::string lemma;
    /// that lemma's engine (kLemmaEngineAttr), else empty: the part's
    /// solver when it is not the job's (docs/design/LemmaJobs.md)
    std::string engine;
    /// the unroll context of its assert (AssertWhere::ctx), else empty
    std::string ctx;
    /// its first op encoded with floating-point terms
    /// (sea::encodesFpTerms), after the part's optimize, else empty
    std::string fpOp;
  };
  std::vector<PartCheck> partChecks;
  partChecks.reserve(nParts);
  // --split-asserts-only: the one assert to check, among every assert that
  // has a `split-asserts.part` line (the parts, then the asserts settled
  // before the split, numbered after them). Exactly one must match: none
  // or several stop the job before any part is written (reported after
  // the parts are made, whose errors come first)
  std::optional<unsigned> selected;
  auto whereOf = [&](unsigned i) {
    if (i < nParts)
      return assertWhereList[i];
    return settled[i - nParts];
  };
  const unsigned assertLines = nParts + settled.size();
  std::vector<unsigned> hits;
  if (o.only) {
    for (unsigned i = 0; i < assertLines; ++i)
      if (matchesSelector(*o.only, whereOf(i), i))
        hits.push_back(i);
    if (hits.size() == 1)
      selected = hits.front();
  }
  const bool selectionFailed = o.only && hits.size() != 1;
  auto skip = [&](unsigned i) { return selected && *selected != i; };
  // where the parts' files go as they are made, before the job directory
  // is announced (after the lines the job prints first): without
  // --<pfx>-dir, the job's temporary directory itself; with it, a new
  // sibling `<dir>.parts-XXXXXX` (one filesystem: step 1 renames), so
  // nothing goes to $TMPDIR. Made at the first part. An error before step
  // 1 leaves neither (a kept temporary directory is kept from step 1 on)
  const bool tempDir = o.dir.empty();
  const bool keepDir = !tempDir || o.keep || o.prepareOnly;
  std::string tempJobDir, stage;
  bool stepOne = false;
  // the directories this scope removes also go on SIGINT / SIGTERM /
  // SIGHUP and on sea-vc's fatal exits (JobDirCleanup.h)
  jobdir::installHandlers();
  auto removeDirs = llvm::scope_exit([&] {
    jobdir::untrack(jobdir::Stage);
    jobdir::untrack(jobdir::TempJobDir);
    if (!tempDir && !stage.empty())
      (void)llvm::sys::fs::remove_directories(stage);
    if (!tempJobDir.empty() && (!stepOne || !keepDir))
      (void)llvm::sys::fs::remove_directories(tempJobDir);
  });
  // the temporary job directory goes on a fatal end while removeDirs
  // would remove it: before step 1, and after it unless kept
  auto trackTempJobDir = [&] {
    if (!tempJobDir.empty() && (!stepOne || !keepDir) &&
        !jobdir::track(jobdir::TempJobDir, tempJobDir))
      diag::warn("vc." + pfx + "-dir-untracked",
                 "the temporary directory's path is too long to be removed "
                 "on a signal: " +
                     tempJobDir);
    if (stepOne && keepDir)
      jobdir::untrack(jobdir::TempJobDir);
  };
  auto makeTempJobDir = [&]() -> bool {
    if (!tempJobDir.empty())
      return true;
    if (std::error_code ec = makeUniqueDirectory("sea-vc-" + pfx + "-%%%%%%",
                                                 /*inTemp=*/true, tempJobDir)) {
      diag::error("vc." + pfx + "-dir",
                  "cannot make a temporary directory: " + ec.message());
      return false;
    }
    trackTempJobDir();
    return true;
  };
  auto makeStage = [&]() -> bool {
    if (tempDir) {
      if (!makeTempJobDir())
        return false;
      stage = tempJobDir;
      return true;
    }
    llvm::SmallString<256> abs(o.dir);
    (void)llvm::sys::fs::make_absolute(abs);
    while (abs.size() > 1 && llvm::sys::path::is_separator(abs.back()))
      abs.pop_back();
    std::error_code ec;
    if (llvm::StringRef parent = llvm::sys::path::parent_path(abs);
        !parent.empty())
      ec = llvm::sys::fs::create_directories(parent);
    if (!ec)
      ec = makeUniqueDirectory(abs + ".parts-%%%%%%", /*inTemp=*/false, stage);
    if (ec) {
      diag::error("vc." + pfx + "-dir",
                  "cannot make " + o.dir + ": " + ec.message());
      return false;
    }
    if (!jobdir::track(jobdir::Stage, stage))
      diag::warn("vc." + pfx + "-dir-untracked",
                 "the staging directory's path is too long to be removed "
                 "on a signal: " +
                     stage);
    return true;
  };
  // a part whose assert folded to true needs no solver: unsat
  std::vector<bool> trivial;
  trivial.reserve(nParts);
  uint64_t trivialN = 0;
  // --split-asserts with --range-fold=on: the folds of every part's
  // lowering that met an nsw / nuw flag (an upper bound), folded=part
  // parts included
  uint64_t partWrapFlags = 0;
  for (unsigned i = 0; i < nParts; ++i) {
    // the part alone in a module of its own, as the part process reads it
    mlir::OwningOpRef<mlir::ModuleOp> partModule =
        mlir::ModuleOp::create(mlir::UnknownLoc::get(ctx));
    sea::copyFpEnv(program, *partModule);
    sea::copyUfDecls(program, *partModule);
    mlir::OpBuilder pb = mlir::OpBuilder::atBlockEnd(partModule->getBody());
    ProgramOp part = makeSplitAssertsPart(program, i, nParts, pb);
    if (!part)
      return 1;
    AssertOp a;
    part.walk([&](AssertOp x) { a = x; });
    if (!a) {
      (void)postconditionFailedNoAssert(part);
      return 1;
    }
    PartCheck pc;
    AssertWhere w = assertWhere(a);
    pc.at = w.at;
    pc.atInlined = w.atInlined;
    if (o.splitAsserts())
      pc.name = w.name;
    pc.conjunct = w.conjunct;
    pc.lemma = w.lemma;
    pc.ctx = w.ctx;
    int64_t splitIndex = -1;
    std::vector<mlir::Attribute> assumedLocs;
    if (auto d = part->getAttrOfType<mlir::DictionaryAttr>(kSplitAssertAttr)) {
      if (auto n = d.getAs<mlir::IntegerAttr>("assumed"))
        pc.assumed = n.getInt();
      if (o.splitAsserts()) {
        if (auto locs = d.getAs<mlir::ArrayAttr>("assumed_at"))
          assumedLocs.assign(locs.begin(), locs.end());
        if (auto js = d.getAs<mlir::DenseI64ArrayAttr>("assumed_index"))
          pc.assumedIndex.assign(js.asArrayRef().begin(),
                                 js.asArrayRef().end());
      }
      if (auto n = d.getAs<mlir::IntegerAttr>("index"))
        splitIndex = n.getInt();
    }
    if (auto id = a->getAttrOfType<mlir::IntegerAttr>(kInbCheckAttr))
      pc.id = id.getInt();
    if (auto ps = a->getAttrOfType<mlir::ArrayAttr>(kLemmaZ3ParamsAttr))
      for (mlir::Attribute p : ps)
        pc.z3Params.push_back(llvm::cast<mlir::StringAttr>(p).getValue().str());
    if (auto e = a->getAttrOfType<mlir::StringAttr>(kLemmaEngineAttr);
        e && o.splitAsserts() && e.getValue() != o.solverName)
      pc.engine = e.getValue().str();
    // --split-asserts: an assumed assert is named by the part that checks
    // it: its split index is that part's number, and its location that
    // part's assert's
    if (o.splitAsserts()) {
      if (splitIndex != int64_t(i) || a.getLoc() != assertLocs[i] ||
          pc.assumedIndex.size() != assumedLocs.size()) {
        diag::error("vc.check-inb-part",
                    "sea-split-asserts: part " + llvm::Twine(i) +
                        " is not the part of assert " + llvm::Twine(i) +
                        " with an index for each assumed assert (a bug of "
                        "sea-split-asserts)");
        return 1;
      }
      for (auto [j, l] : llvm::zip_equal(pc.assumedIndex, assumedLocs))
        if (j < 0 || uint64_t(j) >= nParts ||
            l != mlir::Attribute(assertLocs[j])) {
          diag::error("vc.check-inb-part",
                      "sea-split-asserts: part " + llvm::Twine(i) +
                          " assumes assert " + llvm::Twine(j) +
                          ", which is no part at its location (a bug of "
                          "sea-split-asserts)");
          return 1;
        }
    }
    // what selects the part is what selected it before it was made
    // (--split-asserts-only)
    const AssertWhere &sw = assertWhereList[i];
    if (sw.at != pc.at || sw.atInlined != pc.atInlined || sw.name != pc.name ||
        sw.conjunct != pc.conjunct || sw.lemma != pc.lemma ||
        sw.ctx != pc.ctx) {
      diag::error("vc.check-inb-part",
                  "sea-split-asserts: part " + llvm::Twine(i) +
                      " checks an assert other than assert " + llvm::Twine(i) +
                      " (a bug of sea-split-asserts)");
      return 1;
    }
    // the tail follows the part's solver: mul overflow kept only for a
    // solver with the predicate (a lemma's engine, else the job's choice)
    VCLowerConfig partLower = o.lower;
    if (o.splitAsserts()) {
      llvm::StringRef ps = pc.engine.empty() ? o.solverName : pc.engine;
      partLower.nativeMulOverflow = ps != "yices" && ps != "arena";
    }
    partChecks.push_back(std::move(pc));
    // optimize the part with the rest of --lower: the fold of facts (the
    // earlier checks are assumes now), merge (one assert), the tail
    if (mlir::failed(runOn(*partModule, [&](mlir::OpPassManager &prog) {
          addVCAssumeFold(prog, partLower);
          prog.addPass(createMergeAssertsPass());
          addVCLowerTail(prog, partLower);
        })))
      return 1;
    if (auto d =
            part->getAttrOfType<mlir::DictionaryAttr>(kRangeFoldStatsAttr)) {
      if (auto w = d.getAs<mlir::IntegerAttr>("wrap-flags"))
        if (!skip(i))
          partWrapFlags += w.getInt();
      part->removeAttr(kRangeFoldStatsAttr);
    }
    bool t = true;
    part.walk([&](AssertOp x) {
      t = t && mlir::matchPattern(x.getCond(), mlir::m_One());
    });
    trivial.push_back(t);
    trivialN += t;
    part.walk([&](mlir::Operation *op) {
      if (sea::encodesFpTerms(op)) {
        partChecks.back().fpOp = op->getName().getStringRef().str();
        return mlir::WalkResult::interrupt();
      }
      return mlir::WalkResult::advance();
    });
    if (t || skip(i) || selectionFailed)
      continue;
    // --split / --split-leaves: each part resolves the selectors on its
    // own program, which is this one printed and read back, after
    // --print-refs and --sink-assumes if given. Resolved here first, on a
    // copy of every part that runs, before any is written to the job
    // directory: a selector that finds nothing or is ambiguous in a part
    // stops the job with the one query's error, instead of one error line
    // per part
    if (!o.splitBool.empty() || !o.splitLeaves.empty()) {
      // the passes below leave the part as it is (ValueNames numbers the
      // parent op: the copy's module is the part's, as the part process
      // reads it)
      mlir::OwningOpRef<mlir::ModuleOp> copy =
          mlir::ModuleOp::create(part.getLoc());
      sea::copyFpEnv(*partModule, *copy);
      sea::copyUfDecls(*partModule, *copy);
      copy->push_back(part->clone());
      if (o.printRefs != PrintRefs::AsIs || o.sinkAssumes) {
        mlir::PassManager pm(ctx);
        if (o.printRefs != PrintRefs::AsIs)
          addPrintRefsPass(pm, o.printRefs);
        if (o.sinkAssumes)
          pm.nest<ProgramOp>().addPass(createSinkAssumesPass());
        if (mlir::failed(pm.run(*copy)))
          return 1;
      }
      ProgramOp target = *copy->getOps<ProgramOp>().begin();
      std::vector<SplitTarget> targets;
      std::string error;
      if ((!o.splitBool.empty() &&
           mlir::failed(resolveSplitTargets(
               target, o.splitBool, SplitTarget::Kind::Bool, targets, error,
               /*namesSelectable=*/false))) ||
          (!o.splitLeaves.empty() &&
           mlir::failed(resolveSplitTargets(
               target, o.splitLeaves, SplitTarget::Kind::Leaves, targets, error,
               /*namesSelectable=*/false)))) {
        const PartCheck &pcI = partChecks[i];
        diag::error("vc.split-target",
                    "--" + pfx + " part " + std::to_string(i) +
                        " (at=" + pcI.at + inlinedAtText(pcI.atInlined) +
                        ", no part run): " + error + "\n  under --" + pfx +
                        ", select by @<file>:<line>[:<col>] or nd.<site>: "
                        "value and block names are numbered per part");
        return 1;
      }
    }
    // the part alone, with its source locations, staged
    if (stage.empty() && !makeStage())
      return 1;
    // the job accounts for the obligations (every part run, else
    // split-asserts.under): a part whose lemma asserts the split removed
    // does not report assume.lemma-obligations of its own
    part->removeAttr(kLemmasAttr);
    if (mlir::failed(writeFileAtomic(
            stage + "/part-" + std::to_string(i) + ".mlir",
            [&](llvm::raw_ostream &os) {
              partModule->print(os, mlir::OpPrintingFlags().enableDebugInfo());
              return mlir::success();
            },
            "vc." + pfx + "-dir", "--" + pfx + " part")))
      return 1;
  }
  program.erase();
  program = nullptr;
  if (selectionFailed) {
    // the candidates, as selectors to copy: the matches, or (none) the
    // asserts there are, the first 10
    std::vector<unsigned> shown = hits;
    if (hits.empty())
      for (unsigned i = 0; i < assertLines && i < 10; ++i)
        shown.push_back(i);
    std::string msg = "--split-asserts-only='" + o.only->text + "': ";
    if (hits.empty())
      msg += "no assert matches (" + std::to_string(assertLines) +
             " asserts; no part run)";
    else
      msg += std::to_string(hits.size()) +
             " asserts match (no part run); add fields of the one meant "
             "(inlined-at=, conjunct=, ctx=, or part=, the number after "
             "`split-asserts.part:`)";
    for (unsigned i : shown)
      msg += "\n  " + selectorText(whereOf(i), i);
    if (hits.empty() && assertLines > shown.size())
      msg += "\n  ... " + std::to_string(assertLines - shown.size()) +
             " more: run without --split-asserts-only for every "
             "`split-asserts.part` line";
    if (hits.empty() && folded > 0 && settled.empty())
      msg += "\n  the " + std::to_string(folded) +
             " asserts settled before the split are not known by name "
             "(vc.split-asserts-folded-unknown)";
    diag::error(hits.empty() ? "vc.split-asserts-only-none"
                             : "vc.split-asserts-only-ambiguous",
                msg);
    return 1;
  }
  // the parts encoded with FP terms that run with another solver than the
  // job's (fpPartSolver): counted on the solver line, named on their part
  // lines
  const std::string fpSolver =
      o.splitAsserts() ? "" : fpPartSolver(o.solverName, o.solverReason).str();
  auto fpFallback = [&](unsigned i) {
    return !fpSolver.empty() && !partChecks[i].fpOp.empty();
  };
  if (!o.splitAsserts()) {
    unsigned fpParts = 0;
    for (unsigned i = 0; i < nParts; ++i)
      fpParts += !trivial[i] && !skip(i) && fpFallback(i);
    out::Record rec("check-inb.solver");
    rec.str("solver", o.solverName)
        .str("reason", o.solverReason)
        .str("ro_arrays",
             llvm::StringRef(o.roArraysNote).split(' ').first.str())
        .str(
            "ro_arrays_reason",
            llvm::StringRef(o.roArraysNote).split(' ').second.trim("()").str());
    rec.text = ("check-inb.solver: " + o.solverName + " (" + o.solverReason +
                ") ro-arrays=" + o.roArraysNote);
    if (fpParts) {
      // the array mode of those parts: uf unless the command line gave one
      std::string fpRo = "uf";
      if (!llvm::StringRef(o.roArraysNote).ends_with("(default)"))
        fpRo = llvm::StringRef(o.roArraysNote).split(' ').first.str();
      rec.num("fp_parts", fpParts)
          .str("fp_solver", fpSolver)
          .str("fp_ro_arrays", fpRo);
      rec.text += " fp-parts=" + std::to_string(fpParts) +
                  " fp-solver=" + fpSolver + " fp-ro-arrays=" + fpRo;
      // the Yices options do not reach those parts (z3 takes none of them)
      std::vector<std::string> yicesOpts;
      for (const std::string &a : o.partArgs) {
        llvm::StringRef opt = llvm::StringRef(a).split('=').first;
        if (llvm::is_contained(
                {"--yices-param", "--yices-config", "--yices-logic"}, opt) &&
            !llvm::is_contained(yicesOpts, opt.str()))
          yicesOpts.push_back(opt.str());
      }
      if (!yicesOpts.empty())
        diag::warn("check-inb.yices-option-ignored",
                   "the parts with floating-point terms run " + fpSolver +
                       ", which ignores " + llvm::join(yicesOpts, ", "));
    }
    out.emit(rec);
  }
  // the job's range fold, when it changed the program (or checks it):
  // the checks it settled and its folds by kind
  if (o.rangeFold != RangeFoldMode::Off && (rangeFolds || rangeCheck)) {
    out::Record rec("check-inb.range-fold");
    std::string text = std::string("check-inb.range-fold: mode=") +
                       (rangeCheck ? "check" : "on");
    rec.str("mode", rangeCheck ? "check" : "on");
    auto field = [&](llvm::StringRef key, int64_t v) {
      std::string k = key.str();
      llvm::replace(k, '-', '_');
      rec.snum(k, v);
      text += " " + key.str() + "=" + std::to_string(v);
    };
    field("checks-folded", int64_t(rangeFolded));
    for (const char *k : {"icmp", "addr", "bool", "select", "assert-facts",
                          "wrap-flags", "checks"})
      field(k, rangeStats[k]);
    rec.text = text;
    out.emit(rec);
  }
  {
    out::Record rec(pfx + ".split");
    rec.num("folded", folded)
        .num("parts", nParts)
        .num("trivial", trivialN)
        .num("to_solve", nParts - trivialN);
    std::string text =
        llvm::formatv("{4}.split: folded={0} parts={1} "
                      "trivial={2} to-solve={3}",
                      folded, nParts, trivialN, nParts - trivialN, pfx)
            .str();
    // the parts' folds that met an nsw / nuw flag (--split-asserts
    // --range-fold=on: counted, an upper bound)
    if (partWrapFlags) {
      rec.num("wrap_flags", partWrapFlags);
      text += " wrap-flags=" + std::to_string(partWrapFlags);
    }
    rec.text = text;
    out.emit(rec);
  }
  // --split-asserts-only: the assert checked, among how many; the others
  // are not checked by this run (the ones its part assumes are in under=)
  if (selected) {
    out::Record rec("split-asserts.only");
    rec.num("part", *selected)
        .num("asserts", assertLines)
        .num("unchecked", assertLines - 1);
    rec.text = llvm::formatv("split-asserts.only: part={0} asserts={1} "
                             "unchecked={2}",
                             *selected, assertLines, assertLines - 1)
                   .str();
    out.emit(rec);
  }
  // --split-asserts with no part: the lines the one query prints for a
  // goal decided before the solver. There, sea-merge-asserts adds `assert
  // true` while a halt is reachable (cause folded: the folds settled every
  // assert, or there was none); with no reachable halt no guarantee is left
  // (cause no-assert, VCGen's goalConstantCause)
  if (o.splitAsserts() && nParts == 0) {
    if (staticallySafe)
      out.lines() << "vc.statically-safe: no reachable sea.halt (every path "
                     "is blocked; the assertion cannot fail)\n";
    out.lines() << "vc.goal-constant: true cause="
                << (staticallySafe ? "no-assert" : "folded") << "\n";
  }
  // --ptr-meta-addr=check: the checks that also check the address of a
  // loaded pointer's metadata, and the program's own queries that do not
  // --ptr-meta-root=zero (default): also the counts that decide whether
  // the queries of loaded pointers need ptr-meta-intact (PtrMetaCounts::
  // metaIntactBySyntax); with addr=off only when there are such queries
  const bool rootZero = o.lower.ptrMetaRoot == PtrMetaRoot::Zero;
  if (!o.splitAsserts() && (o.lower.ptrMetaAddr == PtrMetaAddr::Check ||
                            (rootZero && facts.ptrMeta.unchecked))) {
    const bool check = o.lower.ptrMetaAddr == PtrMetaAddr::Check;
    out::Record rec("check-inb.ptr-meta");
    rec.str("addr", check ? "check" : "off")
        .num("checked", facts.ptrMeta.checked)
        .num("unchecked", facts.ptrMeta.unchecked)
        .num("aligned_ptr_writes", facts.ptrMeta.alignedPtrWrites);
    rec.text =
        llvm::formatv("check-inb.ptr-meta: addr={3} checked={0} "
                      "unchecked={1} aligned-ptr-writes={2}",
                      facts.ptrMeta.checked, facts.ptrMeta.unchecked,
                      facts.ptrMeta.alignedPtrWrites, check ? "check" : "off")
            .str();
    if (rootZero) {
      const char *intact =
          facts.ptrMeta.metaIntactBySyntax() ? "syntax" : "assumed";
      rec.str("root", "zero")
          .num("int_writes", facts.ptrMeta.intWrites)
          .num("partial_ptr_writes", facts.ptrMeta.partialPtrWrites)
          .str("intact", intact)
          .num("unwritten_loads", facts.ptrMeta.unwrittenLoads);
      rec.text +=
          llvm::formatv(" root=zero int-writes={0} "
                        "partial-ptr-writes={1} intact={2} "
                        "unwritten-loads={3}",
                        facts.ptrMeta.intWrites, facts.ptrMeta.partialPtrWrites,
                        intact, facts.ptrMeta.unwrittenLoads)
              .str();
    }
    out.emit(rec);
  }

  // the work directory
  std::string dir = o.dir;
  if (tempDir) {
    if (!makeTempJobDir())
      return 1;
    dir = tempJobDir;
  } else if (std::error_code ec = llvm::sys::fs::create_directories(dir)) {
    diag::error("vc." + pfx + "-dir",
                "cannot make " + dir + ": " + ec.message());
    return 1;
  }
  {
    // absolute: the manifest's argv runs from any directory
    llvm::SmallString<256> abs(dir);
    (void)llvm::sys::fs::make_absolute(abs);
    dir = abs.str().str();
  }
  // a temporary directory goes on every return from here, unless kept
  // (--check-inb-keep, --vcgen-only; removeDirs)
  stepOne = true;
  trackTempJobDir();
  if (keepDir) {
    out::Record rec(pfx + "-dir");
    rec.str("path", dir);
    rec.text = pfx + "-dir: " + dir;
    out.emit(rec);
  }

  // the job's own contributions to under= (its lowering's facts), fixed
  // before any part runs: the manifest's `discharge` object and the
  // discharges line read the same set
  std::set<std::string> jobUnder;
  // the parts' folds rest on nsw / nuw flags (counted: wrap-flags= on the split
  // line)
  if (partWrapFlags)
    jobUnder.insert("wrap-flags");
  // placement made null address 0
  if (o.lower.abstract)
    jobUnder.insert("addr0-is-null");
  // a check that passes for memhavoc(null), or a memhavoc the lowering
  // guarded or dropped for it, rests on memhavoc(null) = no-op, even when
  // no part is left to report it
  if (facts.nullNoop)
    jobUnder.insert("memhavoc-null-noop");
  // placement assumed allocations of symbolic size to fit their room
  // (counted on the program, assume.symbolic-size-bound), even when no part
  // is left to report it
  if (facts.sizeBound)
    jobUnder.insert("symbolic-size-bound");
  // --ptr-int-idiom: pointers whose object the input's integer round trip
  // is assumed to keep (sea-ptr-int-idiom ran on the input before the job)
  if (facts.ptrIntIdioms)
    jobUnder.insert("ptrint-provenance");
  // a check read the metadata of a pointer loaded from memory without
  // checking that it belongs to the pointer's address (--ptr-meta-addr=off;
  // an integer write, a partial pointer write or, with
  // --ptr-meta-root=free, a root cell can leave it stale; not with zero
  // roots and neither of the others (PtrMetaCounts::metaIntactBySyntax)):
  // the check rests on the cell holding the bytes of the pointer
  // whose metadata it holds, even when no part is left to report it
  if (facts.ptrMeta.restsOnMetaIntact())
    jobUnder.insert("ptr-meta-intact");
  // an address check (--ptr-meta-addr=check), and a pointer's bytes can
  // reach another pointer's cell other than whole (an integer copy, a
  // partial pointer write): bytes of a pointer outside its object can equal
  // the checked address, so the check rests on such bytes being in bounds
  if (facts.ptrMeta.restsOnIntCopyInb())
    jobUnder.insert("ptr-int-copy-inb");
  // an unrolled program with cuts (sea-unroll's attribute, also on a dumped
  // unrolled program): the checks hold within the bound only
  if (unrollBound && unrollBound->cuts)
    jobUnder.insert("unroll-bound");
  // the lemmas' obligations, which no part checks: an application's
  // implication assumed (--check-inb), or an input that lost them (an R_T,
  // --split-asserts)
  if (o.lemmaObligations)
    jobUnder.insert("lemma-obligations");
  // the axioms of the program's instances, trusted
  if (o.ufAxiomInstances)
    jobUnder.insert("uf-axiom");
  // a pair program: the iteration program's asserts, assumed
  if (o.pairIterationAsserts)
    jobUnder.insert("pair-iteration");
  // the job's range fold settled values (checks among them) with the
  // earlier checks as facts: the answer rests on those folds, which
  // --check-inb-range-fold=check discharges
  if (!rangeCheck && rangeFolds)
    jobUnder.insert("range-fold");
  // the lowering's explicit assumptions: the job's own `*-assume` warnings
  for (const std::string &k : diag::warningKinds())
    if (llvm::StringRef(k).ends_with("-assume"))
      jobUnder.insert(k);
  const llvm::APInt nowrapHalf =
      llvm::APInt::getOneBitSet(128, facts.ptrWidth - 1);
  const bool nowrapImplied = facts.largestObject.ult(nowrapHalf);

  // step 1: every part, the parts' options (parts.cfg) and the manifest,
  // before any part runs. The directory is self-contained: every path in
  // it is relative to it, and a part runs with it as the working
  // directory (docs/design/CheckInb.md, "The manifest").
  const std::string partsCfg = "parts.cfg";
  // a part of a lemma with z3_params (docs/design/Lemmas.md): its z3
  // parameters are the command line's with the lemma's replacing those of
  // the same key, given on each part's own command line. With such a part,
  // the command line's --z3-param tokens leave parts.cfg for every part's
  // argv (no duplicate key on any part's command line)
  const bool lemmaParams = llvm::any_of(
      partChecks, [](const PartCheck &pc) { return !pc.z3Params.empty(); });
  // a part of a lemma with an engine other than the job's solver
  // (docs/design/LemmaJobs.md, section 5): it runs its engine, and the
  // options of another solver do not reach it. With such a part, every
  // solver's options leave parts.cfg for the argv of each part whose
  // solver takes them (arena: z3's too)
  const bool engineParts = llvm::any_of(
      partChecks, [](const PartCheck &pc) { return !pc.engine.empty(); });
  auto optionSolver = [](llvm::StringRef tok) -> llvm::StringRef {
    llvm::StringRef name = tok.drop_front(2).split('=').first;
    if (name.starts_with("z3-") || name == "seam-check-rlimit")
      return "z3";
    if (name.starts_with("yices-"))
      return "yices";
    if (name.starts_with("arena-"))
      return "arena";
    return "";
  };
  auto takes = [](llvm::StringRef solver, llvm::StringRef family) {
    return family == solver || (family == "z3" && solver == "arena");
  };
  auto partSolver = [&](unsigned i) -> llvm::StringRef {
    return partChecks[i].engine.empty() ? llvm::StringRef(o.solverName)
                                        : partChecks[i].engine;
  };
  std::vector<std::string> cfgArgs, cmdZ3, solverArgs;
  for (const std::string &a : o.partArgs) {
    llvm::StringRef t(a);
    if (lemmaParams && t.consume_front("--z3-param=")) {
      llvm::SmallVector<llvm::StringRef> kvs;
      t.split(kvs, ',', -1, /*KeepEmpty=*/false);
      for (llvm::StringRef kv : kvs)
        cmdZ3.push_back(kv.str());
      continue;
    }
    if (engineParts && !optionSolver(a).empty()) {
      solverArgs.push_back(a);
      continue;
    }
    cfgArgs.push_back(a);
  }
  // once, at the job: the options an engine part does not take
  if (engineParts) {
    std::vector<std::string> ignored, engines;
    for (unsigned i = 0; i < nParts; ++i) {
      if (partChecks[i].engine.empty() || trivial[i] || skip(i))
        continue;
      llvm::StringRef e = partChecks[i].engine;
      bool any = false;
      for (const std::string &a : solverArgs)
        if (!takes(e, optionSolver(a))) {
          std::string name = llvm::StringRef(a).split('=').first.str();
          if (!llvm::is_contained(ignored, name))
            ignored.push_back(name);
          any = true;
        }
      if (!cmdZ3.empty() && !takes(e, "z3")) {
        if (!llvm::is_contained(ignored, "--z3-param"))
          ignored.push_back("--z3-param");
        any = true;
      }
      if (any && !llvm::is_contained(engines, e.str()))
        engines.push_back(e.str());
    }
    if (!ignored.empty())
      diag::warn(
          "lemma.engine-option-ignored",
          "the parts of lemmas with engine " + llvm::join(engines, ", ") +
              " run that solver, which ignores " + llvm::join(ignored, ", "));
  }
  // z3 reads a name case-insensitively, `-` as `_`
  auto z3Key = [](llvm::StringRef kv) {
    std::string k = kv.split('=').first.trim().lower();
    llvm::replace(k, '-', '_');
    return k;
  };
  auto partZ3 = [&](const std::vector<std::string> &lemma) {
    std::vector<std::string> out;
    for (const std::string &kv : cmdZ3)
      if (llvm::none_of(lemma, [&](const std::string &l) {
            return z3Key(l) == z3Key(kv);
          }))
        out.push_back(kv);
    out.insert(out.end(), lemma.begin(), lemma.end());
    return out;
  };
  if (mlir::failed(writeFileAtomic(
          dir + "/" + partsCfg,
          [&](llvm::raw_ostream &os) {
            os << "# sea-vc --" << pfx
               << ": the options of every part (the "
                  "job's command line,\n# expanded and filtered; the "
                  "parts are lowered already)\n";
            auto line = [&](llvm::StringRef a) {
              // config-file syntax: a token with blanks, quotes, `#` or a
              // backslash is quoted
              if (a.find_first_of(" \t\"'#\\") == llvm::StringRef::npos) {
                os << a << "\n";
                return;
              }
              os << '"';
              for (char ch : a) {
                if (ch == '"' || ch == '\\')
                  os << '\\';
                os << ch;
              }
              os << "\"\n";
            };
            for (const std::string &a : cfgArgs)
              line(a);
            // the part is lowered: the pointer mode of the input, not of
            // the lowered program (sea-split-wide-access makes
            // addr.from_int)
            line("--ptr-mode=" + o.ptrMode);
            return mlir::success();
          },
          "vc." + pfx + "-dir", "--" + pfx + " parts.cfg")))
    return 1;
  const std::string abstractFile = "abstract.mlir";
  if (abstractCopy &&
      mlir::failed(writeFileAtomic(
          dir + "/" + abstractFile,
          [&](llvm::raw_ostream &os) {
            abstractCopy->print(os, mlir::OpPrintingFlags().enableDebugInfo());
            return mlir::success();
          },
          "vc." + pfx + "-dir", "--" + pfx + " abstract program")))
    return 1;
  std::vector<PartSpec> specs;
  for (unsigned i = 0; i < nParts; ++i) {
    if (trivial[i] || skip(i))
      continue;
    PartSpec sp;
    sp.index = i;
    sp.at = partChecks[i].at;
    sp.atInlined = partChecks[i].atInlined;
    sp.atName = partChecks[i].name;
    sp.ctx = partChecks[i].ctx;
    sp.checkId = partChecks[i].id;
    std::string base = ("part-" + llvm::Twine(i)).str();
    sp.mlir = base + ".mlir";
    sp.stdoutFile = base + ".jsonl";
    sp.stderrFile = base + ".err";
    // the part, staged when it was made (in the job directory already
    // when it is a temporary one): moved, else copied whole
    std::string staged = stage + "/" + sp.mlir, mlirPath = dir + "/" + sp.mlir;
    if (!tempDir && llvm::sys::fs::rename(staged, mlirPath)) {
      llvm::ErrorOr<std::unique_ptr<llvm::MemoryBuffer>> buf =
          llvm::MemoryBuffer::getFile(staged);
      if (!buf) {
        diag::error("vc." + pfx + "-dir", "--" + pfx + " part: cannot read '" +
                                              staged +
                                              "': " + buf.getError().message());
        return 1;
      }
      if (mlir::failed(writeFileAtomic(
              mlirPath,
              [&](llvm::raw_ostream &os) {
                os << (*buf)->getBuffer();
                return mlir::success();
              },
              "vc." + pfx + "-dir", "--" + pfx + " part")))
        return 1;
      (void)llvm::sys::fs::remove(staged);
    }
    // argv[0] names the tool, a runner substitutes its binary; paths are
    // relative to the job directory, the working directory of a part
    sp.argv = {"sea-vc", sp.mlir, "--config=" + partsCfg};
    sp.argv.push_back("--format=jsonl");
    // the last occurrence wins: a --config file or response file that
    // names the job does not run it again inside the part (nor the
    // recovery, which the part's program has had)
    if (o.splitAsserts()) {
      sp.argv.push_back("--split-asserts=false");
      sp.argv.push_back("--recover-asserts=false");
      if (abstractCopy)
        sp.argv.push_back("--abstract-in=" + abstractFile);
      // the z3 parameters: the command line's with the lemma's in place
      // of those of the same key (lemmaParams above)
      if (lemmaParams && (!engineParts || takes(partSolver(i), "z3")))
        for (const std::string &kv : partZ3(partChecks[i].z3Params))
          sp.argv.push_back("--z3-param=" + kv);
      // a lemma's engine, and the solver options its solver takes
      // (engineParts above)
      for (const std::string &a : solverArgs)
        if (takes(partSolver(i), optionSolver(a)))
          sp.argv.push_back(a);
      if (!partChecks[i].engine.empty()) {
        sp.solver = partChecks[i].engine;
        sp.argv.push_back("--solver=" + sp.solver);
      }
    } else
      sp.argv.push_back("--check-inb=false");
    // a part with FP terms under the default Yices: z3, as the job picks it
    // without Yices (--ro-arrays=uf unless the command line gave one)
    if (fpFallback(i)) {
      sp.solver = fpSolver;
      sp.argv.push_back("--solver=" + fpSolver);
      if (llvm::StringRef(o.roArraysNote).ends_with("(default)"))
        sp.argv.push_back("--ro-arrays=uf");
    }
    specs.push_back(std::move(sp));
  }
  {
    // a part's entry, made as it is written (the entries of --split-asserts
    // list the asserts each part assumes: O(k) each)
    auto partJson = [&](const PartSpec &sp) {
      llvm::json::Array argv;
      for (const std::string &s : sp.argv)
        argv.push_back(s);
      llvm::json::Object pj{{"index", int64_t(sp.index)},
                            {"at", sp.at},
                            {"mlir", sp.mlir},
                            {"argv", std::move(argv)},
                            {"stdout", sp.stdoutFile},
                            {"stderr", sp.stderrFile}};
      // the call sites of `at`, only for an inlined assert
      if (!sp.atInlined.empty())
        pj["at_inlined"] = llvm::json::Array(sp.atInlined);
      // the name of its location, only for a named one
      if (!sp.atName.empty())
        pj["at_name"] = sp.atName;
      // the unroll context of its assert, only for a copy in one
      if (!sp.ctx.empty())
        pj["ctx"] = sp.ctx;
      // --split-asserts: the asserts the part assumes, no check id
      if (o.splitAsserts()) {
        const PartCheck &pc = partChecks[sp.index];
        llvm::json::Array locs;
        for (int64_t j : pc.assumedIndex)
          locs.push_back(partChecks[j].at);
        pj["assumed"] = pc.assumed;
        pj["assumed_at"] = std::move(locs);
        // parallel to assumed_at, only when one of them was inlined
        if (llvm::any_of(pc.assumedIndex, [&](int64_t j) {
              return !partChecks[j].atInlined.empty();
            })) {
          llvm::json::Array lists;
          for (int64_t j : pc.assumedIndex)
            lists.push_back(llvm::json::Array(partChecks[j].atInlined));
          pj["assumed_at_inlined"] = std::move(lists);
        }
        if (!pc.conjunct.empty())
          pj["conjunct"] = pc.conjunct;
      } else {
        pj["check_id"] = sp.checkId;
      }
      return pj;
    };
    llvm::json::Array jobArgs;
    for (const std::string &s : o.jobArgs)
      jobArgs.push_back(s);
    std::string hash = sha256Of(o.source);
    llvm::SmallString<256> sourcePath(o.source);
    if (o.source != "-")
      (void)llvm::sys::fs::make_absolute(sourcePath);
    llvm::json::Object manifest{
        {"format", "sea-vc-" + pfx},
        {"version", int64_t(kManifestVersion)},
        {"sea_vc_version", versionString()},
        // a hint: the binary that wrote the job (argv[0] is `sea-vc`)
        {"sea_vc", o.self},
        // how to run a part: its argv, in the manifest's directory
        {"cwd", "."},
        {"config", partsCfg},
        {"source",
         llvm::json::Object{{"path", sourcePath.str()},
                            {"sha256", hash.empty()
                                           ? llvm::json::Value(nullptr)
                                           : llvm::json::Value(hash)}}},
        {"program", name},
        {"args", std::move(jobArgs)},
        {"counters",
         o.splitAsserts()
             ? llvm::json::Object{{"asserts", int64_t(assertsAtStart)},
                                  {"folded", int64_t(folded)},
                                  {"parts", int64_t(nParts)},
                                  {"trivial", int64_t(trivialN)}}
             : llvm::json::Object{{"checks", int64_t(facts.checks)},
                                  {"static", int64_t(facts.staticN)},
                                  {"left", int64_t(facts.left)},
                                  {"zero_length", int64_t(facts.zero)},
                                  {"folded", int64_t(folded)},
                                  {"range_folded", int64_t(rangeFolded)},
                                  {"parts", int64_t(nParts)},
                                  {"trivial", int64_t(trivialN)}}}};
    // --check-inb: the job's range fold (its mode; its folds, of which
    // checks_folded were checks; check: the parts check the folds)
    if (!o.splitAsserts())
      manifest["range_fold"] =
          llvm::json::Object{{"mode", o.rangeFold == RangeFoldMode::Off ? "off"
                                      : rangeCheck ? "check"
                                                   : "on"},
                             {"folds", int64_t(rangeFolds)},
                             {"checks_folded", int64_t(rangeFolded)},
                             {"wrap_flags", rangeStats["wrap-flags"]}};
    // --range-fold=on: the parts' wrap-flags, when any
    if (partWrapFlags)
      manifest["counters"].getAsObject()->try_emplace("wrap_flags",
                                                      int64_t(partWrapFlags));
    if (abstractCopy)
      manifest["abstract"] = abstractFile;
    // --split-asserts-only: the selector and the assert it selected (the
    // part's number; `parts` lists it alone, or nothing when it needs no
    // solver)
    if (selected)
      manifest["only"] = llvm::json::Object{{"selector", o.only->text},
                                            {"part", int64_t(*selected)}};
    // the job-level inputs of check-inb.discharges (docs/design/
    // CheckInb.md, "Rebuilding the discharges line"); --split-asserts
    // discharges nothing
    if (!o.splitAsserts())
      manifest["discharge"] = llvm::json::Object{
          {"pointer_width", int64_t(facts.ptrWidth)},
          {"largest_object",
           llvm::toString(facts.largestObject, 10, /*Signed=*/false)},
          {"nowrap_implied", nowrapImplied},
          {"null_noop", int64_t(facts.nullNoop)},
          // 0 since pair keys removed A-SHADOW-ROOM (fields are only
          // ever added; docs/design/CheckInb.md)
          {"shadow_room", int64_t(0)},
          {"under", [&] {
             llvm::json::Array a;
             for (const std::string &u : jobUnder)
               a.push_back(u);
             return a;
           }()}};
    if (mlir::failed(writeFileAtomic(
            dir + "/manifest.json",
            [&](llvm::raw_ostream &os) {
              // as llvm::json prints the whole object (keys sorted,
              // indent 2), with `parts` streamed one entry at a time
              std::vector<std::string> keys{"parts"};
              for (const auto &kv : manifest)
                keys.push_back(kv.first.str());
              llvm::sort(keys);
              llvm::json::OStream j(os, 2);
              j.object([&] {
                for (const std::string &k : keys) {
                  if (k != "parts") {
                    j.attribute(k, *manifest.get(k));
                    continue;
                  }
                  j.attributeArray(k, [&] {
                    for (const PartSpec &sp : specs)
                      j.value(partJson(sp));
                  });
                }
              });
              os << "\n";
              return mlir::success();
            },
            "vc." + pfx + "-dir", "--" + pfx + " manifest")))
      return 1;
  }
  if (o.prepareOnly) {
    out::Record pr(pfx + ".manifest");
    pr.str("path", dir + "/manifest.json").num("parts", specs.size());
    pr.text = llvm::formatv("{2}.manifest: {0}/manifest.json parts={1}", dir,
                            specs.size(), pfx)
                  .str();
    out.emit(pr);
    emitJobResult(o, out, "none", 0);
    out.flush();
    return 0;
  }
  std::vector<PartRun> runs;
  int worst = 0;
  unsigned skipped = 0;
  auto t0 = Clock::now();
  // --split-asserts-log: the asserts part i assumed, by location, name and
  // the number of the part that checks each
  auto emitAssumed = [&](unsigned i) {
    out::Record ar("split-asserts.assumed");
    // each assumed assert is the assert of the part that checks it
    const std::vector<int64_t> &partsOf = partChecks[i].assumedIndex;
    std::vector<std::string> locs, names, ctxs;
    std::vector<std::vector<std::string>> sitesOf;
    for (int64_t j : partsOf) {
      locs.push_back(partChecks[j].at);
      sitesOf.push_back(partChecks[j].atInlined);
      names.push_back(partChecks[j].name);
      ctxs.push_back(partChecks[j].ctx);
    }
    ar.num("part", i).set("at", out::jstrs(locs));
    // parallel to `at`, only when one of them was inlined
    if (std::string v = inlinedListJson(sitesOf); !v.empty())
      ar.set("at_inlined", v);
    // parallel to `at`, only when one of them has a name ("": none)
    if (llvm::any_of(names, [](const std::string &n) { return !n.empty(); }))
      ar.set("at_name", out::jstrs(names));
    // parallel to `at`, only when one of them is in an unrolled copy ("":
    // none)
    if (llvm::any_of(ctxs, [](const std::string &c) { return !c.empty(); }))
      ar.set("at_ctx", out::jstrs(ctxs));
    {
      std::string ps = "[";
      for (auto [k, j] : llvm::enumerate(partsOf))
        ps += (k ? "," : "") + out::jnum(j);
      ar.set("parts", ps + "]");
    }
    // each location, then ` inlined-at=` its call sites when it was
    // inlined, ` name=` its name when it has one, ` ctx=` its unroll
    // context when it has one, ` part=` its part
    ar.text = "split-asserts.assumed: " + std::to_string(i);
    if (locs.empty())
      ar.text += " none";
    for (auto [l, v, n, c, j] :
         llvm::zip_equal(locs, sitesOf, names, ctxs, partsOf))
      ar.text += " " + l + inlinedAtText(v) + nameText(n) + ctxFieldText(c) +
                 " part=" + std::to_string(j);
    out.emit(ar);
  };
  // --split-asserts: the line of an assert settled without a solver, unsat
  // (it holds under the asserts before it, as a part's): folded=part, a
  // part whose assert its own optimize folded to true (the split line's
  // trivial=), with the asserts it assumed; folded=split, an assert the
  // lowering before the split settled (folded=), numbered after the
  // parts, assumed unknown. No time: no part ran
  auto emitSettled = [&](unsigned i, const AssertWhere &w, int64_t assumed,
                         llvm::StringRef how) {
    out::Record rec("split-asserts.part");
    rec.num("part", i).str("at", w.at);
    if (!w.atInlined.empty())
      rec.set("at_inlined", out::jstrs(w.atInlined));
    if (!w.name.empty())
      rec.str("at_name", w.name);
    if (!w.conjunct.empty())
      rec.str("conjunct", w.conjunct);
    if (!w.ctx.empty())
      rec.str("ctx", w.ctx);
    std::string text = "split-asserts.part: " + std::to_string(i) +
                       " at=" + w.at + inlinedAtText(w.atInlined) +
                       nameText(w.name) +
                       (w.conjunct.empty() ? "" : " conjunct=" + w.conjunct) +
                       ctxFieldText(w.ctx);
    if (assumed >= 0) {
      rec.snum("assumed", assumed);
      text += " assumed=" + std::to_string(assumed);
    }
    rec.str("result", "unsat").snum("status", 0).str("folded", how);
    rec.text = text + " result=unsat status=0 folded=" + how.str();
    out.emit(rec);
  };
  // step 2: run the parts, from the data the manifest was written from.
  // The run order: the parts of lemma obligations (kLemmaAttr) first, then
  // the others, each group in part order; a part's line is printed when
  // it ends, so the lines follow the run order (a trivial part has its
  // line in its place). Every other part's answer rests on the
  // obligations (docs/design/Lemmas.md): a false lemma shows first, and
  // --<pfx>-max-time skips the other parts before any of them. The part
  // numbers, the manifest and the selectors keep the part order
  std::vector<unsigned> runOrder;
  runOrder.reserve(nParts);
  for (bool lemma : {true, false})
    for (unsigned i = 0; i < nParts; ++i)
      if (partChecks[i].lemma.empty() != lemma)
        runOrder.push_back(i);
  // the spec of part i (trivial and unselected parts have none)
  std::vector<size_t> specOf(nParts, specs.size());
  for (auto [k, sp] : llvm::enumerate(specs))
    specOf[sp.index] = k;
  for (unsigned i : runOrder) {
    if (skip(i))
      continue;
    if (trivial[i]) {
      if (o.splitAsserts()) {
        const PartCheck &pc = partChecks[i];
        emitSettled(i,
                    AssertWhere{pc.at, pc.atInlined, pc.name, pc.conjunct,
                                pc.lemma, pc.ctx},
                    pc.assumed, "part");
        if (o.logAssumed)
          emitAssumed(i);
        out.flush();
      }
      continue;
    }
    const PartSpec &sp = specs[specOf[i]];
    PartRun r;
    r.index = i;
    r.at = sp.at;
    r.checkId = sp.checkId;
    if (o.maxSeconds && secondsSince(t0) > o.maxSeconds) {
      // not started: its line says so (the fields of a run part's line
      // before result=; no status, no time), counted in skipped=
      ++skipped;
      const PartCheck &pc = partChecks[i];
      out::Record rec(pfx + ".part");
      rec.num("part", i);
      std::string text = pfx + ".part: " + std::to_string(i);
      if (!o.splitAsserts()) {
        rec.snum("id", r.checkId);
        text += " id=" + std::to_string(r.checkId);
      }
      rec.str("at", r.at);
      text += " at=" + r.at + inlinedAtText(pc.atInlined);
      if (!pc.atInlined.empty())
        rec.set("at_inlined", out::jstrs(pc.atInlined));
      if (!pc.name.empty())
        rec.str("at_name", pc.name);
      text += nameText(pc.name);
      if (o.splitAsserts() && !pc.conjunct.empty()) {
        rec.str("conjunct", pc.conjunct);
        text += " conjunct=" + pc.conjunct;
      }
      if (!pc.ctx.empty()) {
        rec.str("ctx", pc.ctx);
        text += ctxFieldText(pc.ctx);
      }
      if (o.splitAsserts()) {
        rec.snum("assumed", pc.assumed);
        text += " assumed=" + std::to_string(pc.assumed);
      }
      rec.str("result", "skipped").str("reason", "max-time");
      rec.text = text + " result=skipped reason=max-time";
      out.emit(rec);
      if (o.splitAsserts() && o.logAssumed)
        emitAssumed(i);
      out.flush();
      continue;
    }
    std::string jsonFile = dir + "/" + sp.stdoutFile,
                errFile = dir + "/" + sp.stderrFile;
    // exactly the manifest's argv, argv[0] this binary, in the job
    // directory
    std::vector<llvm::StringRef> args(sp.argv.begin(), sp.argv.end());
    args[0] = o.self;
    std::optional<llvm::StringRef> redirects[] = {
        std::nullopt, llvm::StringRef(jsonFile), llvm::StringRef(errFile)};
    auto tp = Clock::now();
    std::string err;
    llvm::SmallString<256> cwd;
    (void)llvm::sys::fs::current_path(cwd);
    if (std::error_code ec = llvm::sys::fs::set_current_path(dir)) {
      diag::error("vc." + pfx + "-dir",
                  "cannot enter " + dir + ": " + ec.message());
      return 1;
    }
    // as ExecuteAndWait, with the process known to the signal cleanup
    // (a signal kills the running part before the directory goes)
    r.status = jobdir::executeTracked(o.self, args, redirects, &err);
    (void)llvm::sys::fs::set_current_path(cwd);
    r.seconds = secondsSince(tp);
    if (r.status < 0) {
      diag::error("vc." + pfx + "-part",
                  "part " + llvm::Twine(i) + " did not run: " + err);
      r.status = 1;
    }
    readPartOutput(jsonFile, r);
    readPartDiags(errFile, r);
    // a failed premise is the part's answer: the premise class (status 4,
    // as sea-vc's premise.failed), not an inconclusive or failed part
    const bool premiseFailed = r.status == 4 && !r.premiseText.empty();
    if (premiseFailed)
      r.result = "premise-failed";
    else if (r.status != 0 && r.status != 3 &&
             (r.result != "unknown" || r.status == 1 || r.status == 2 ||
              r.status == 4 || r.status == 6))
      // a sat the replay does not confirm prints `result: unknown` (sea-vc
      // settles the answer); its status says why
      r.result = r.status == 4 ? "inconclusive" : "error";
    worst = worseStatus(worst, r.status);
    out::Record rec(pfx + ".part");
    rec.num("part", i);
    // --split-asserts: a part is named by its assert's location (there is
    // no check id)
    if (!o.splitAsserts())
      rec.snum("id", r.checkId);
    rec.str("at", r.at);
    // the call sites of `at`, innermost caller first (an inlined assert)
    const std::vector<std::string> &atInlined = partChecks[i].atInlined;
    if (!atInlined.empty())
      rec.set("at_inlined", out::jstrs(atInlined));
    // the name of its location (a NameLoc), only for a named one
    const std::string &atName = partChecks[i].name;
    if (!atName.empty())
      rec.str("at_name", atName);
    // --split-asserts: conjunct i of n of a split or.cond (only then): the
    // parts of one site can share `at` (RecoverAsserts.md, "Merged
    // conditions")
    const std::string &conj = partChecks[i].conjunct;
    if (o.splitAsserts() && !conj.empty())
      rec.str("conjunct", conj);
    // the unroll context of its assert (only for a copy in one): the
    // copies of one assert share at=, inlined-at= and name=
    const std::string &actx = partChecks[i].ctx;
    if (!actx.empty())
      rec.str("ctx", actx);
    // --split-asserts: how many asserts the part assumes (a lemma chain:
    // the part checks its assert under these)
    if (o.splitAsserts())
      rec.snum("assumed", partChecks[i].assumed);
    rec.str("result", r.result)
        .snum("status", r.status)
        .str("time", llvm::formatv("{0:f3}", r.seconds).str());
    std::string text =
        o.splitAsserts()
            ? llvm::formatv("split-asserts.part: {0} at={1}{7}{8}{6}{9} "
                            "assumed={2} result={3} status={4} time={5:f3}",
                            i, r.at, partChecks[i].assumed, r.result, r.status,
                            r.seconds,
                            conj.empty() ? std::string() : " conjunct=" + conj,
                            inlinedAtText(atInlined), nameText(atName),
                            ctxFieldText(actx))
                  .str()
            : llvm::formatv("check-inb.part: {0} id={1} at={2}{6}{7} "
                            "result={3} status={4} time={5:f3}",
                            i, r.checkId, r.at, r.result, r.status, r.seconds,
                            inlinedAtText(atInlined), ctxFieldText(actx))
                  .str();
    if (r.solveSeconds >= 0) {
      rec.str("solve_time", llvm::formatv("{0:f3}", r.solveSeconds).str());
      text += llvm::formatv(" solve-time={0:f3}", r.solveSeconds).str();
    }
    if (r.ufModel) {
      rec.str("uf", "model");
      text += " uf=model";
    }
    if (!r.failAt.empty()) {
      rec.str("fail_at", r.failAt);
      text += " fail-at=" + r.failAt;
      // its call sites: fail-at-inlined=, not a second inlined-at= (the
      // key of at='s) on this key=value line
      if (!r.failAtInlined.empty()) {
        rec.set("fail_at_inlined", out::jstrs(r.failAtInlined));
        text += " fail-at-inlined=" + llvm::join(r.failAtInlined, ",");
      }
    }
    // why a part failed, without --check-inb-dir: its error's kind here,
    // its first error, whole, on check-inb.part-error
    const bool failed = r.status != 0 && r.status != 3 && !premiseFailed;
    if (failed) {
      std::string kind = r.errorKind.empty() ? "-" : r.errorKind;
      rec.str("error", kind);
      text += " error=" + kind;
    }
    // a part that ran with its own solver (a part with FP terms,
    // fpPartSolver)
    if (!sp.solver.empty()) {
      rec.str("solver", sp.solver);
      text += " solver=" + sp.solver;
    }
    rec.text = text;
    out.emit(rec);
    // --split-asserts-log: the asserts the part assumed, by location
    if (o.splitAsserts() && o.logAssumed)
      emitAssumed(i);
    // --split-asserts: the part's model as it printed it (its nondet,
    // memread and print records, after a sat answer), each with its part:
    // ` part=<i>` at the end of the line, as premise.failed
    if (o.splitAsserts())
      for (const out::Record &m : r.model) {
        out::Record mr = m;
        mr.num("part", i);
        mr.text += " part=" + std::to_string(i);
        out.emit(mr);
      }
    // the part's premise.failed line, as the job's own (with its part)
    if (premiseFailed) {
      out::Record pr("premise");
      for (const auto &[k, v] : r.premiseFields)
        pr.set(k, v);
      pr.num("part", i);
      pr.text = r.premiseText + " part=" + std::to_string(i);
      out.emit(pr);
    }
    if (failed) {
      // the whole first diagnostic: its fields, and all its lines
      out::Record er(pfx + ".part-error");
      er.num("part", i);
      if (r.errorFields.empty())
        er.str("message", r.firstError);
      for (const auto &[k, v] : r.errorFields)
        er.set(k, v);
      er.text =
          llvm::formatv("{2}.part-error: {0} {1}", i,
                        r.firstError.empty() ? "(no error line)" : r.firstError,
                        pfx)
              .str();
      out.emit(er);
    }
    out.flush();
    // the model is printed: the summary does not read it (a sat part's
    // model can name every nondet of its cone, O(k n) for all parts)
    r.model = {};
    runs.push_back(std::move(r));
  }
  for (auto [k, w] : llvm::enumerate(settled))
    if (!skip(nParts + k))
      emitSettled(nParts + k, w, -1, "split");

  unsigned unsat = 0, sat = 0, unknown = 0, premise = 0, other = 0;
  std::vector<double> times;
  // no "slowest part" here: which part is slowest is a timing, which the
  // part lines give; a summary field of it would differ between two runs
  // that agree on everything else
  double maxT = 0, solveSum = 0;
  for (const PartRun &r : runs) {
    times.push_back(r.seconds);
    maxT = std::max(maxT, r.seconds);
    if (r.solveSeconds > 0)
      solveSum += r.solveSeconds;
    if (r.status == 0 && r.result == "unsat")
      ++unsat;
    else if (r.status == 0 && r.result == "sat")
      ++sat;
    else if (r.result == "unknown")
      ++unknown;
    else if (r.result == "premise-failed")
      ++premise;
    else
      ++other;
  }
  std::sort(times.begin(), times.end());
  double median =
      times.empty() ? 0
      : times.size() % 2
          ? times[times.size() / 2]
          : (times[times.size() / 2 - 1] + times[times.size() / 2]) / 2;
  {
    out::Record rec(pfx + ".parts");
    rec.num("total", specs.size())
        .num("unsat", unsat)
        .num("sat", sat)
        .num("unknown", unknown)
        .num("other", other)
        .num("skipped", skipped)
        .num("premise", premise)
        .str("median_time", llvm::formatv("{0:f3}", median).str())
        .str("max_time", llvm::formatv("{0:f3}", maxT).str())
        .str("solve_time", llvm::formatv("{0:f3}", solveSum).str())
        .str("time", llvm::formatv("{0:f3}", secondsSince(t0)).str());
    rec.text =
        llvm::formatv("{11}.parts: total={0} unsat={1} sat={2} "
                      "unknown={3} other={4} skipped={5} premise={6} "
                      "median-time={7:f3} max-time={8:f3} solve-time={9:f3} "
                      "time={10:f3}",
                      specs.size(), unsat, sat, unknown, other, skipped,
                      premise, median, maxT, solveSum, secondsSince(t0), pfx)
            .str();
    out.emit(rec);
  }
  // the verdict: sat if a part's failure replayed, a bounds violation; a
  // failed premise (premise.failed) is status 4, the premise class; unsat
  // iff every part is unsat (a trivial part is); else unknown. A sat part
  // and a failed part: the failed part's status (a premise part's 4), and
  // the run's `result:` is unknown (a verdict only with status 0)
  std::string verdict = sat                                 ? "sat"
                        : unsat == specs.size() && !skipped ? "unsat"
                                                            : "unknown";
  {
    // the parts' diagnostics, their diag records (readPartOutput): the
    // number of parts that reported each kind. A warning names an
    // approximation or an assumption the part's answer rests on.
    std::map<std::string, unsigned> kinds;
    for (const PartRun &r : runs)
      for (const std::string &k : r.diagKinds)
        ++kinds[k];
    out::Record rec(pfx + ".part-diags");
    std::string text = pfx + ".part-diags:";
    if (kinds.empty())
      text += " none";
    for (const auto &[k, n] : kinds) {
      rec.num(k, n);
      text += " " + k + "=" + std::to_string(n);
    }
    rec.text = text;
    out.emit(rec);
  }
  // the status of the parts: a verdict only with status 0
  const int partsStatus = worst != 0 && worst != 3 ? worst
                          : verdict == "unknown"   ? 3
                                                   : 0;
  // --unroll-check-cuts after an unsat (-1: not run): its status is the
  // run's
  int cutRc = -1;
  std::vector<std::string> cutAssumes;
  if (o.cutCheck && partsStatus == 0 && verdict == "unsat")
    cutRc = o.cutCheck(cutAssumes);
  {
    // what an unsat discharges (docs/design/CheckInb.md): A-INB, and the
    // premises of --seam it implies. A-NOWRAP reads an offset as signed,
    // so A-INB implies it only for objects of fewer than 2^(w-1) units:
    // the largest placed object decides.
    std::string what = "none";
    // --check-inb-range-fold=check: the parts checked the folds, not the
    // bounds: an unsat discharges the job's range fold, under the parts'
    // assumptions (their premises included: each rests on the bounds
    // checks before its fold, which a run of the job checks)
    if (verdict == "unsat" && rangeCheck)
      what = "range-fold";
    else if (verdict == "unsat" && !o.splitAsserts()) {
      what = "a-inb a-sep a-null";
      std::string whyNot;
      if (!nowrapImplied)
        whyNot = "an object of " +
                 llvm::toString(facts.largestObject, 10, /*Signed=*/false) +
                 " units, at least 2^" + std::to_string(facts.ptrWidth - 1);
      if (whyNot.empty())
        what += " a-nowrap";
      else
        diag::warn("check-inb.nowrap-not-implied",
                   "A-INB implies A-NOWRAP only for objects of fewer than "
                   "2^(w-1) units (w = " +
                       llvm::Twine(facts.ptrWidth) + "): " + whyNot +
                       "; a-nowrap is not discharged");
    }
    // what the result rests on: the parts' named assumptions in effect
    // (their assume.* lines), but the premises the job discharges, and the
    // assumptions their placement made explicit (warnings `<kind>-assume`,
    // as place.symbolic-size-assume: an allocation of symbolic size is
    // assumed to fit its room); sorted, `none` without any
    std::set<std::string> under = jobUnder;
    // --split-asserts-only: the checked assert holds under the asserts its
    // part assumes, which no part of this run checks (in a run of every
    // part, their own parts do). An assert settled before the split has
    // no part, and what the folds used is not known: assumed too
    if (selected && (*selected >= nParts || partChecks[*selected].assumed != 0))
      under.insert("earlier-asserts");
    // --split-asserts-only: every lemma whose obligation this run does not
    // check whole (an assert of its branch other than the selected one,
    // or none known), `lemma.<L>`: an application's assumed ensures, in
    // the checked part or in an assert it assumes, rests on it
    // (docs/design/Lemmas.md). Conservative: every such lemma, applied on
    // the part's path or not
    if (selected)
      for (const std::string &l : lemmaNames) {
        bool any = false, whole = true;
        for (unsigned i = 0; i < assertLines; ++i)
          if (whereOf(i).lemma == l) {
            any = true;
            whole = whole && i == *selected;
          }
        if (!any || !whole)
          under.insert("lemma." + l);
      }
    // a premise the job discharges: A-SEP, A-NULL, A-NOWRAP only when
    // listed. Not in under= for a part, nor for the cut query, whose
    // accesses up to the cut are all checks it assumes (Unroll.md,
    // "Composition with a job")
    // --split-asserts discharges nothing
    auto discharged = [&](const std::string &a) {
      if (o.splitAsserts() || rangeCheck)
        return false;
      return a == "a-sep" || a == "a-null" ||
             (a == "a-nowrap" &&
              llvm::StringRef(what).find("a-nowrap") != llvm::StringRef::npos);
    };
    for (const PartRun &r : runs) {
      for (const std::string &a : r.assumes)
        if (!discharged(a))
          under.insert(a);
      for (const std::string &k : r.diagKinds)
        if (llvm::StringRef(k).ends_with("-assume"))
          under.insert(k);
    }
    // --unroll-check-cuts: no cut reachable discharges the bound, under
    // the cut query's own assumptions
    if (cutRc == 0) {
      under.erase("unroll-bound");
      for (const std::string &a : cutAssumes)
        if (!discharged(a))
          under.insert(a);
    }
    std::string underText =
        under.empty() ? "none" : llvm::join(under.begin(), under.end(), ",");
    // with the cut check requested the line is never printed (as for the
    // safety query): `unroll-cuts:` says whether the bound is discharged,
    // and `under=` names it while it is not
    if (unrollBound && unrollBound->cuts && !o.cutCheck)
      out.lines() << "assume.unroll-bound: cuts=" << unrollBound->cuts
                  << " bound=" << unrollBound->bound
                  << (unrollBound->at.empty()
                          ? std::string()
                          : " at=" + unrollAtText(unrollBound->at))
                  << "\n";
    if (o.lemmaObligations)
      out.lines() << "assume.lemma-obligations: lemmas=" << o.lemmaObligations
                  << "\n";
    if (o.ufAxiomInstances)
      out.lines() << "assume.uf-axiom: lemmas=" << o.ufAxiomLemmas
                  << " instances=" << o.ufAxiomInstances << " scope=program\n";
    if (o.pairIterationAsserts)
      out.lines() << "assume.pair-iteration: program=" << o.pairIterationProgram
                  << " asserts=" << o.pairIterationAsserts << "\n";
    if (o.splitAsserts()) {
      // what the parts' answers rest on, as one list
      out::Record rec("split-asserts.under");
      rec.str("under", underText);
      rec.text = "split-asserts.under: " + underText;
      out.emit(rec);
    } else {
      out::Record rec("check-inb.discharges");
      rec.str("premises", what).str("under", underText);
      rec.text = "check-inb.discharges: " + what + " under=" + underText;
      out.emit(rec);
    }
  }
  // the status, then the run's one `result:`: a verdict only with status 0
  const int status = cutRc >= 0 ? cutRc : partsStatus;
  emitJobResult(o, out, status == 0 ? verdict : "unknown", status);
  out.flush();
  return status;
}

} // namespace sea::checkinb

#endif // SEA_VC_TOOL_CHECKINBJOB_H
