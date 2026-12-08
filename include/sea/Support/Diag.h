// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- Diag.h - visible, non-flooding warnings ------------------*- C++ -*-===//
//
// Every unimplemented or incomplete feature must be visible. A warning kind
// (a short stable tag such as "vc.mem-op-expanded") prints in color the first
// time it occurs, with the location; later occurrences are counted, and
// printed only when the kind is selected with --log=warn.<kind>:2 (or the
// old spelling --log=<kind>; sea/Support/Log.h). At exit, printSummary reports
// the kinds that occurred more than once, so one issue cannot drown the log and
// none goes unnoticed.
//
// Errors (unsupported input the tool cannot handle) print in red; the caller
// stops. Colors appear only on a terminal. Thread-safe (MLIR runs passes on
// different programs in parallel).
//
// Under a tool's --format=jsonl (setFormat), every diagnostic is a `diag`
// record on stdout instead, in order with the tool's other records:
// level, tag (the kind), message (the first line), loc, notes (the other
// lines), count / first (a summary), text (the stderr rendering of the text
// format). docs/reference/output-formats.md, "Diagnostics".
//
//===----------------------------------------------------------------------===//

#ifndef SEA_SUPPORT_DIAG_H
#define SEA_SUPPORT_DIAG_H

#include "sea/Support/Output.h"

#include "mlir/IR/Location.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/ADT/Twine.h"
#include "llvm/Support/JSON.h"
#include "llvm/Support/raw_ostream.h"

#include <optional>
#include <string>
#include <vector>

namespace mlir {
class MLIRContext;
} // namespace mlir

namespace sea::diag {

/// Where diagnostics go: text (stderr, the default) or jsonl (`diag`
/// records on stdout). Tools set it before they read the command line,
/// from formatOption of the options known so far, and again from --format
/// once it is parsed.
void setFormat(out::Format f);
bool jsonl();

/// The format a --format option among \p args selects, before the command
/// line is parsed: the last `--format=<v>` / `--format <v>` (one or two
/// dashes) before a `--`; text if its value is not `jsonl` (`text`, or a
/// value cl rejects). None: no --format among them. Response files
/// (`@file`) are not read.
std::optional<out::Format> formatOption(llvm::ArrayRef<const char *> args);

/// cl::ParseCommandLineOptions with its usage errors as diagnostics: false
/// after one. The errors cl writes to its error stream (an unknown option,
/// too many positional arguments, a response file cl cannot expand
/// (recursive)) and then \p hint (a line, `<tool>: ...`) are one error: in
/// text, printed as cl prints them; under jsonl, one `diag` record of level
/// error without a tag (message: the first line without `<tool>: `, notes: the
/// others). cl prints an option's value errors (a bad value, a missing value)
/// on stderr itself: text, also under jsonl, where the record says so.
bool parseCommandLine(int argc, const char *const *argv,
                      llvm::StringRef overview, llvm::StringRef tool,
                      llvm::StringRef hint);

/// Reports a warning of `kind`. First occurrence: printed (yellow). Later:
/// counted; printed only if `kind` is selected with --log=warn.<kind>:2.
void warn(llvm::StringRef kind, const llvm::Twine &msg,
          std::optional<mlir::Location> loc = std::nullopt);

/// Reports an error of `kind` (red). Always printed; the caller stops.
void error(llvm::StringRef kind, const llvm::Twine &msg,
           std::optional<mlir::Location> loc = std::nullopt);

/// How many times `kind` was reported (warnings and errors).
unsigned count(llvm::StringRef kind);

/// The kinds of the warnings reported so far, sorted.
std::vector<std::string> warningKinds();

/// A prefix printed before every kind (`[<prefix><kind>]`, in warnings,
/// errors and the summary), for a tool run as a job of another whose
/// diagnostics are relayed (sea-vc's cut query: `unroll-cuts.`), so they
/// cannot be taken for the other run's. count(), warningKinds() and the
/// --log selection use the kind without it. Empty: none (the default).
void setKindPrefix(llvm::StringRef prefix);

/// Prints one line per warning kind that occurred more than once. Call at
/// tool exit. Under jsonl: one `diag` record each, on stdout (not \p os).
void printSummary(llvm::raw_ostream &os = llvm::errs());

/// A tool's own error without a kind, `<tool>: <msg>` (a bad option, a file
/// it cannot read): stderr, or a `diag` record of level error under jsonl.
void toolError(llvm::StringRef tool, const llvm::Twine &msg);

/// An MLIR remark the tool prints on request (`remark: <loc>: <msg>`):
/// stderr, or a `diag` record of level remark.
void remark(llvm::StringRef loc, const llvm::Twine &msg);

/// A `diag` record of a job's jsonl output (\p jsonLine, whose rendering is
/// \p text), relayed as the run's: the text to stderr, or the line as it is
/// on stdout under jsonl. Not counted.
void relay(llvm::StringRef jsonLine, llvm::StringRef text);

/// A `diag` record read back from a job's jsonl output (the parts of
/// --check-inb / --split-asserts): its level, tag (empty without one),
/// text (all its lines) and its fields level, tag, message, loc, notes as
/// JSON text, in that order. None: not a diag record.
struct ReadRecord {
  std::string level, tag, text;
  std::vector<std::pair<std::string, std::string>> fields;
};
std::optional<ReadRecord> readRecord(const llvm::json::Object &o);

/// Under jsonl, the MLIR diagnostics of \p ctx that MLIR's default handler
/// prints on stderr (errors: `<loc>: error: <msg>`) become `diag` records;
/// in text the handler declines and the default prints them as before.
void handleMlirDiagnostics(mlir::MLIRContext &ctx);

} // namespace sea::diag

#endif // SEA_SUPPORT_DIAG_H
