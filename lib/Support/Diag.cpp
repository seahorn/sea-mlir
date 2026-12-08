// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- Diag.cpp - visible, non-flooding warnings ----------------*- C++ -*-===//

#include "sea/Support/Diag.h"
#include "sea/Support/Log.h"

#include "mlir/IR/Diagnostics.h"
#include "mlir/IR/MLIRContext.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/Support/CommandLine.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <mutex>
#include <string>

using namespace llvm;

namespace sea::diag {

namespace {
struct Entry {
  unsigned count = 0;
  bool isError = false;
  std::string first; // location of the first occurrence
};

StringMap<Entry> &registry() {
  static StringMap<Entry> entries;
  return entries;
}

/// MLIR runs passes on different programs in parallel: every access to the
/// registry and to stderr goes through this lock.
std::mutex &lock() {
  static std::mutex m;
  return m;
}

std::string locString(std::optional<mlir::Location> loc) {
  if (!loc)
    return "";
  std::string s;
  raw_string_ostream os(s);
  os << *loc;
  return s;
}

/// Colors only on a terminal, and never with NO_COLOR set.
bool useColor(raw_ostream &os) {
  return os.has_colors() && !std::getenv("NO_COLOR");
}

std::string &kindPrefix() {
  static std::string prefix;
  return prefix;
}

bool logEnabled(StringRef kind) { return log::warningSelected(kind); }

std::atomic<bool> jsonlOut{false};

/// A `diag` record: \p msg split into message (its first line) and notes
/// (the others); \p text is the text format's rendering.
out::Record record(StringRef level, StringRef tag, StringRef msg,
                   StringRef where, std::string text) {
  out::Record r("diag");
  r.str("level", level);
  if (!tag.empty())
    r.str("tag", tag);
  auto [first, rest] = msg.split('\n');
  r.str("message", first);
  if (!where.empty())
    r.str("loc", where);
  if (msg.contains('\n')) {
    SmallVector<StringRef> lines;
    rest.split(lines, '\n');
    std::vector<std::string> notes(lines.begin(), lines.end());
    r.set("notes", out::jstrs(notes));
  }
  r.text = std::move(text);
  return r;
}

/// A record on stdout, flushed (a fatal path may _exit next).
void emit(const out::Record &r) {
  raw_ostream &os = outs();
  os << r.json() << "\n";
  os.flush();
}

void print(raw_ostream::Colors color, StringRef prefix, StringRef kind,
           const Twine &msg, const std::string &where) {
  if (jsonlOut) {
    std::string m = msg.str();
    std::string tag = kindPrefix() + kind.str();
    std::string text = prefix.str() + m;
    if (!where.empty())
      text += " at " + where;
    text += " [" + tag + "]";
    emit(record(color == raw_ostream::RED ? "error" : "warning", tag, m, where,
                std::move(text)));
    return;
  }
  // what the tool printed before the message comes first: stdout is
  // buffered, so without the flush a message lands inside a buffered line
  // at a position that depends on the buffer (2>&1 readers see it there)
  outs().flush();
  raw_ostream &os = errs();
  bool c = useColor(os);
  if (c)
    os.changeColor(color, /*bold=*/true);
  os << prefix;
  if (c)
    os.resetColor();
  os << msg;
  if (!where.empty())
    os << " at " << where;
  os << " [" << kindPrefix() << kind << "]\n";
  os.flush();
}
} // namespace

void warn(StringRef kind, const Twine &msg, std::optional<mlir::Location> loc) {
  std::lock_guard<std::mutex> guard(lock());
  Entry &e = registry()[kind];
  if (++e.count == 1) {
    e.first = locString(loc);
    print(raw_ostream::YELLOW, "Warning: ", kind, msg, e.first);
  } else if (logEnabled(kind)) {
    print(raw_ostream::YELLOW, "Warning: ", kind, msg, locString(loc));
  }
}

void error(StringRef kind, const Twine &msg,
           std::optional<mlir::Location> loc) {
  std::lock_guard<std::mutex> guard(lock());
  Entry &e = registry()[kind];
  e.isError = true;
  if (++e.count == 1)
    e.first = locString(loc);
  print(raw_ostream::RED, "Error: ", kind, msg, locString(loc));
}

void setFormat(out::Format f) { jsonlOut = f == out::Format::Jsonl; }

bool jsonl() { return jsonlOut; }

std::optional<out::Format> formatOption(ArrayRef<const char *> args) {
  std::optional<out::Format> f;
  for (size_t i = 0; i < args.size(); ++i) {
    StringRef a = args[i];
    if (a == "--")
      break;
    if (!a.consume_front("--") && !a.consume_front("-"))
      continue;
    StringRef v;
    if (a.consume_front("format="))
      v = a;
    else if (a == "format" && i + 1 < args.size())
      v = args[++i];
    else
      continue;
    f = v == "jsonl" ? out::Format::Jsonl : out::Format::Text;
  }
  return f;
}

bool parseCommandLine(int argc, const char *const *argv, StringRef overview,
                      StringRef tool, StringRef hint) {
  if (!jsonlOut) {
    // straight to stderr, as cl does: keeps its lines in order with an
    // option's value errors
    if (cl::ParseCommandLineOptions(argc, argv, overview, &errs()))
      return true;
    std::lock_guard<std::mutex> guard(lock());
    errs() << hint << "\n";
    return false;
  }
  std::string clErrs;
  raw_string_ostream es(clErrs);
  if (cl::ParseCommandLineOptions(argc, argv, overview, &es))
    return true;
  std::lock_guard<std::mutex> guard(lock());
  SmallVector<StringRef> lines;
  StringRef(clErrs).split(lines, '\n', -1, /*KeepEmpty=*/false);
  // nothing on cl's stream: it printed an option's value error on stderr
  std::string msg =
      lines.empty() ? "invalid command line: the option's error is on stderr"
                    : "";
  std::string text = lines.empty() ? (tool + ": " + msg).str() : "";
  lines.push_back(hint);
  for (StringRef l : lines) {
    StringRef m = l.rtrim();
    if (!text.empty())
      text += "\n";
    text += m;
    m.consume_front((tool + ": ").str());
    if (!msg.empty())
      msg += "\n";
    msg += m.trim();
  }
  emit(record("error", "", msg, "", std::move(text)));
  return false;
}

void toolError(StringRef tool, const Twine &msg) {
  std::lock_guard<std::mutex> guard(lock());
  std::string m = msg.str();
  if (!jsonlOut) {
    errs() << tool << ": " << m << "\n";
    return;
  }
  emit(record("error", "", m, "", (tool + ": " + m).str()));
}

void remark(StringRef loc, const Twine &msg) {
  std::lock_guard<std::mutex> guard(lock());
  std::string m = msg.str();
  if (!jsonlOut) {
    errs() << "remark: " << loc << ": " << m << "\n";
    return;
  }
  emit(record("remark", "", m, loc, ("remark: " + loc + ": " + m).str()));
}

void relay(StringRef jsonLine, StringRef text) {
  std::lock_guard<std::mutex> guard(lock());
  if (!jsonlOut) {
    errs() << text << "\n";
    return;
  }
  raw_ostream &os = outs();
  os << jsonLine << "\n";
  os.flush();
}

void handleMlirDiagnostics(mlir::MLIRContext &ctx) {
  ctx.getDiagEngine().registerHandler([](mlir::Diagnostic &d) {
    // MLIR's default prints errors only, `<loc>: error: <msg>`
    if (!jsonlOut || d.getSeverity() != mlir::DiagnosticSeverity::Error)
      return mlir::failure();
    std::string where;
    if (!llvm::isa<mlir::UnknownLoc>(d.getLocation()))
      where = locString(d.getLocation());
    std::string m = d.str();
    std::string text = (where.empty() ? "" : where + ": ") + "error: " + m;
    std::lock_guard<std::mutex> guard(lock());
    emit(record("error", "", m, where, std::move(text)));
    return mlir::success();
  });
}

std::optional<ReadRecord> readRecord(const json::Object &o) {
  std::optional<StringRef> kind = o.getString("kind");
  if (!kind || *kind != "diag")
    return std::nullopt;
  ReadRecord r;
  if (auto s = o.getString("level"))
    r.level = s->str();
  if (auto s = o.getString("tag"))
    r.tag = s->str();
  if (auto s = o.getString("text"))
    r.text = s->str();
  for (StringRef k : {"level", "tag", "message", "loc", "notes"})
    if (const json::Value *v = o.get(k)) {
      std::string j;
      raw_string_ostream js(j);
      js << *v;
      r.fields.emplace_back(k.str(), j);
    }
  return r;
}

void setKindPrefix(StringRef prefix) {
  std::lock_guard<std::mutex> guard(lock());
  kindPrefix() = prefix.str();
}

unsigned count(StringRef kind) {
  std::lock_guard<std::mutex> guard(lock());
  auto it = registry().find(kind);
  return it == registry().end() ? 0 : it->second.count;
}

std::vector<std::string> warningKinds() {
  std::lock_guard<std::mutex> guard(lock());
  std::vector<std::string> out;
  for (const auto &kv : registry())
    if (!kv.second.isError && kv.second.count)
      out.push_back(kv.first().str());
  std::sort(out.begin(), out.end());
  return out;
}

void printSummary(raw_ostream &os) {
  std::lock_guard<std::mutex> guard(lock());
  // Sorted, so the summary is deterministic.
  SmallVector<StringRef> kinds;
  for (auto &kv : registry())
    if (!kv.second.isError && kv.second.count > 1)
      kinds.push_back(kv.first());
  llvm::sort(kinds);
  for (StringRef k : kinds) {
    const Entry &e = registry()[k];
    if (jsonlOut) {
      std::string tag = kindPrefix() + k.str();
      std::string m =
          "[" + tag + "] occurred " + std::to_string(e.count) + " times";
      if (!e.first.empty())
        m += " (first at " + e.first + ")";
      m += "; --log=warn." + k.str() + ":2 shows each";
      out::Record r = record("warning", tag, m, "", "Warning: " + m);
      r.num("count", e.count);
      if (!e.first.empty())
        r.str("first", e.first);
      // text last, as in every record: rebuilt by json()
      emit(r);
      continue;
    }
    bool c = useColor(os);
    if (c)
      os.changeColor(raw_ostream::YELLOW, /*bold=*/true);
    os << "Warning: ";
    if (c)
      os.resetColor();
    os << "[" << kindPrefix() << k << "] occurred " << e.count << " times";
    if (!e.first.empty())
      os << " (first at " << e.first << ")";
    os << "; --log=warn." << k << ":2 shows each\n";
  }
  os.flush();
}

} // namespace sea::diag
