// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- DiagTest.cpp - the diagnostics' text and jsonl forms -----*- C++ -*-===//
//
// Plain-main driver (no gtest). Run by test/Tools/diag-jsonl.test.
//
//  emit text|jsonl  reports the same diagnostics in the given format: a
//                   warning with a location, its repeat (summarized), a
//                   multi-line error, a tool error, an MLIR error, then the
//                   summary. A `mark` stat line on stdout before and after
//                   (the order of records).
//  read <file>      reads a jsonl file back as a job reads a part's output
//                   (sea::diag::readRecord): per diag record `level= tag=
//                   lines=` and its fields.
//  format <args>... the format the pre-scan of a command line finds
//                   (sea::diag::formatOption): none, text or jsonl.
//
//===----------------------------------------------------------------------===//

#include "sea/Support/Diag.h"

#include "mlir/IR/Diagnostics.h"
#include "mlir/IR/Location.h"
#include "mlir/IR/MLIRContext.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Support/JSON.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/raw_ostream.h"

using namespace llvm;

static int emit(bool jsonl) {
  sea::diag::setFormat(jsonl ? sea::out::Format::Jsonl
                             : sea::out::Format::Text);
  mlir::MLIRContext ctx;
  sea::diag::handleMlirDiagnostics(ctx);
  mlir::Location loc = mlir::FileLineColLoc::get(&ctx, "t.c", 3, 7);
  sea::out::Emitter out(outs(), jsonl ? sea::out::Format::Jsonl
                                      : sea::out::Format::Text);
  out.lines() << "mark: 1\n";
  sea::diag::warn("test.warn", "a warning", loc);
  sea::diag::warn("test.warn", "a warning again", loc);
  sea::diag::error("test.multi", "first line\n  second line\n    third line",
                   loc);
  sea::diag::toolError("sea-diag-test", "a tool error");
  mlir::emitError(loc) << "an mlir error";
  out.lines() << "mark: 2\n";
  out.flush();
  sea::diag::printSummary();
  return 0;
}

static int read(StringRef path) {
  auto buf = MemoryBuffer::getFile(path);
  if (!buf)
    return errs() << "cannot read " << path << "\n", 1;
  SmallVector<StringRef> lines;
  (*buf)->getBuffer().split(lines, '\n', -1, false);
  for (StringRef line : lines) {
    Expected<json::Value> v = json::parse(line);
    if (!v)
      return consumeError(v.takeError()), errs() << "not JSON\n", 1;
    const json::Object *o = v->getAsObject();
    if (!o)
      continue;
    std::optional<sea::diag::ReadRecord> r = sea::diag::readRecord(*o);
    if (!r) {
      outs() << "other: " << o->getString("kind").value_or("?") << "\n";
      continue;
    }
    outs() << "diag: level=" << r->level
           << " tag=" << (r->tag.empty() ? "-" : r->tag)
           << " lines=" << (StringRef(r->text).count('\n') + 1);
    for (const auto &[k, j] : r->fields)
      outs() << " " << k << "=" << j;
    outs() << "\n";
  }
  return 0;
}

int main(int argc, char **argv) {
  StringRef mode = argc > 1 ? argv[1] : "";
  if (mode == "emit" && argc == 3)
    return emit(StringRef(argv[2]) == "jsonl");
  if (mode == "read" && argc == 3)
    return read(argv[2]);
  if (mode == "format") {
    std::optional<sea::out::Format> f =
        sea::diag::formatOption(ArrayRef<const char *>(argv + 2, argv + argc));
    outs() << (!f                              ? "none"
               : *f == sea::out::Format::Jsonl ? "jsonl"
                                               : "text")
           << "\n";
    return 0;
  }
  errs() << "usage: sea-diag-test emit text|jsonl | read <file> | format "
            "<args>...\n";
  return 2;
}
