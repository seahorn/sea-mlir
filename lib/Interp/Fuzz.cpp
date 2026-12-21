// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- Fuzz.cpp - greybox fuzzing over the interpreter --------------------===//
//
// See Fuzz.h and docs/reference/fuzzing.md.
//
//===----------------------------------------------------------------------===//

#include "sea/Interp/Fuzz.h"
#include "FuzzInputsImpl.h"
#include "FuzzRunner.h"
#include "sea/Dialect/Sea/FpOps.h"
#include "sea/Dialect/SeaImp/SeaImpDialect.h"
#include "sea/Interp/FuzzGuidance.h"
#include "sea/Interp/FuzzMap.h"
#include "sea/Interp/FuzzTrace.h"
#include "sea/Interp/ReachTargets.h"

#include "sea/Support/Diag.h"
#include "sea/Support/Log.h"
#include "sea/Support/Timer.h"
#include "sea/Support/WriteFile.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Format.h"
#include "llvm/Support/JSON.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/raw_ostream.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <random>
#include <set>

using namespace mlir;
using llvm::APInt;
using llvm::StringRef;

namespace sea {

static log::Tag logFuzz("fuzz.run", 2,
                        "sea-run --fuzz: start and end (1); each trial that "
                        "reached new coverage (2)");

//===----------------------------------------------------------------------===//
// Corpus files
//===----------------------------------------------------------------------===//

/// `addrText` (`<addr>` or `<object>+<offset>`) as InputSource keys a cell.
static bool cellKey(StringRef addrText, std::string &key) {
  auto [object, offText] = addrText.rsplit('+');
  if (offText.empty())
    std::tie(object, offText) = std::make_pair(StringRef(), addrText);
  APInt addr;
  if (offText.getAsInteger(0, addr))
    return false;
  key = llvm::toString(addr, 10, /*Signed=*/false);
  if (!object.empty())
    key = (object + "+" + key).str();
  return true;
}

SiteNames SiteNames::of(ProgramOp program) {
  SiteNames n;
  using Memory = SiteNames::Memory;
  for (const InputSite &s : inputSitesOf(program)) {
    if (!s.memory) {
      n.values[s.callee].insert(s.site);
      n.valueCallees[s.site].insert(s.callee);
      continue;
    }
    if (isa<MemNondetOp>(s.op))
      n.memories[s.callee].insert(s.site);
    Value mem = isa<MemNondetOp>(s.op) ? Value(s.op->getResult(0))
                                       : cast<MemHavocOp>(s.op).getMem();
    n.memorySites.try_emplace(
        s.site,
        Memory{isa<PtrType>(cast<MemType>(mem.getType()).getIndex()), s.width});
  }
  return n;
}

LogicalResult SiteNames::resolve(StringRef name, bool memory, uint64_t &site,
                                 std::string &error) const {
  const auto &by = memory ? memories : values;
  const char *what = memory ? "the sea.mem.nondet name" : "the callee";
  const char *sites = memory ? "memory sites" : "value sites";
  auto it = by.find(name.str());
  if (it != by.end() && it->second.size() == 1) {
    site = *it->second.begin();
    return success();
  }
  // at most kShown entries of a list, then the count
  constexpr size_t kShown = 20;
  auto shown = [&](const std::vector<std::string> &xs) {
    std::string list = llvm::join(
        llvm::ArrayRef(xs).take_front(std::min(xs.size(), kShown)), ", ");
    if (xs.size() > kShown)
      list += ", ... (" + std::to_string(xs.size()) + ")";
    return list;
  };
  if (it != by.end()) {
    std::vector<std::string> ids;
    for (uint64_t x : it->second)
      ids.push_back(std::to_string(x));
    error = "'" + name.str() + "' is " + what + " of " +
            std::to_string(it->second.size()) + " " + sites + ": " +
            shown(ids) + "; give the site number";
    return failure();
  }
  // unknown: the names there are, but those of decimal digits (such a key
  // is a site number, never a name)
  std::vector<std::string> known;
  for (const auto &[k, ss] : by)
    if (k.empty() || !llvm::all_of(k, llvm::isDigit))
      known.push_back(k);
  error = "'" + name.str() + "' is " + what + " of no " + sites +
          " of the program" +
          (known.empty() ? std::string(" (it has none)")
                         : "; names: " + shown(known));
  return failure();
}

FailureOr<unsigned> ufRowWidth(ProgramOp program, const Assignment &a,
                               std::string &error, std::string *kind) {
  if (kind)
    *kind = "interp.input-fn";
  auto module = program->getParentOfType<ModuleOp>();
  // a function of a math op (FpMath.md, 6.2): the module's ops by name
  if (StringRef(a.fn).starts_with("sea.fp.")) {
    Operation *math = nullptr;
    Operation *root = module ? module.getOperation() : program.getOperation();
    root->walk([&](Operation *op) {
      if (!isFpMathOp(op) || StringRef(fpMathFnName(op)).drop_front(3) != a.fn)
        return WalkResult::advance();
      math = op;
      return WalkResult::interrupt();
    });
    if (!math) {
      error = "'" + formatAssignment(a) +
              "': the module has no math op of the function " + a.fn +
              " (fn.sea.fp.<op>.<type>[.<mode>.ulp<n>], docs/design/"
              "FpMath.md, 6.2)";
      return failure();
    }
    if (!fpUlpOf(math)) {
      if (kind)
        *kind = "interp.fp-exact";
      error = "'" + formatAssignment(a) +
              "': " + math->getName().getStringRef().str() +
              " without ulp is correctly rounded: its only value is the "
              "reference, it takes no row (docs/design/FpMath.md, 6.2)";
      return failure();
    }
    unsigned w = math->getResult(0).getType().getIntOrFloatBitWidth();
    APInt x;
    if (StringRef(a.cell).contains(',') ||
        StringRef(a.cell).getAsInteger(10, x) || x.getActiveBits() > w) {
      error = "'" + formatAssignment(a) + "': " + a.fn +
              " takes one argument of " + std::to_string(w) + " bits";
      return failure();
    }
    FailureOr<APInt> y = parseBitVector(a.value, w);
    if (failed(y)) {
      error = "'" + formatAssignment(a) + "': not an i" + std::to_string(w) +
              " value";
      return failure();
    }
    if (failed(checkFpMathRow(math, x.zextOrTrunc(w), *y, formatAssignment(a),
                              error))) {
      if (kind)
        *kind = "interp.fp-bound";
      return failure();
    }
    return w;
  }
  auto fn = module ? module.lookupSymbol<FuncOp>(a.fn) : FuncOp();
  // a definition that replaced a sea.uf declaration (--link-override-uf)
  // takes rows too: sea-run compares them with the body's values
  const bool overridden =
      fn && !fn.isExternal() && fn->hasAttr(kUfOverriddenAttrName);
  if (!fn || !(isUfDecl(fn) || overridden)) {
    error = "'" + formatAssignment(a) +
            "': the module has no sea.uf "
            "declaration @" +
            a.fn;
    return failure();
  }
  SmallVector<StringRef> args;
  StringRef(a.cell).split(args, ',');
  ArrayRef<Type> params = fn.getArgumentTypes();
  if (args.size() != params.size()) {
    error = "'" + formatAssignment(a) + "': @" + a.fn + " takes " +
            std::to_string(params.size()) + " argument(s), not " +
            std::to_string(args.size());
    return failure();
  }
  for (auto [t, x] : llvm::zip(params, args)) {
    APInt v;
    (void)x.getAsInteger(10, v);
    unsigned w = t.getIntOrFloatBitWidth();
    if (v.getActiveBits() > w) {
      error = "'" + formatAssignment(a) + "': argument " + x.str() +
              " does not fit its type's " + std::to_string(w) + " bits";
      return failure();
    }
  }
  return fn.getResultTypes()[0].getIntOrFloatBitWidth();
}

/// `fn.<name>@<arg>[,<arg>...]=<value>` (parseAssignment): the arguments
/// to ufArgsKey's form.
static LogicalResult parseUfRow(StringRef text, Assignment &out,
                                std::string &error) {
  const char *expected =
      "expected fn.<name>@<arg>[,<arg>...]=<value> (a sea.uf function's "
      "value at the arguments' bits: unsigned decimal or 0x hex; a key "
      "starting with fn. is such a row, so a nondet whose callee starts "
      "with fn. is given by its site number)";
  auto [key, value] = text.split('=');
  auto [name, argsText] = key.drop_front(strlen("fn.")).split('@');
  out = Assignment();
  if (!key.contains('@') || !isUfSymbol(name) || argsText.empty() ||
      value.empty() || !text.contains('=')) {
    error = expected;
    return failure();
  }
  SmallVector<StringRef> parts;
  argsText.split(parts, ',', -1, /*KeepEmpty=*/true);
  std::string args;
  for (StringRef p : parts) {
    unsigned radix = 10;
    if (p.consume_front("0x") || p.consume_front("0X"))
      radix = 16;
    APInt v;
    if (p.empty() || p.getAsInteger(radix, v)) {
      error = expected;
      return failure();
    }
    args += (args.empty() ? "" : ",") + llvm::toString(v, 10, false);
  }
  out.fn = name.str();
  out.cell = std::move(args);
  out.value = value.str();
  return success();
}

LogicalResult parseAssignment(StringRef text, Assignment &out,
                              std::string &error, const SiteNames *names) {
  if (text.starts_with("fn."))
    return parseUfRow(text, out, error);
  auto [key, value] = text.split('=');
  auto [siteKey, addrRest] = key.split('@');
  StringRef siteText = siteKey, addrText = addrRest;
  out = Assignment();
  // the site: a number (decimal digits: always a number), or with `names`
  // a name of a value / memory site. resolved: an error message is set
  bool resolved = false;
  auto siteOf = [&](bool memory) {
    if (!siteText.getAsInteger(10, out.site))
      return true;
    if (!names || siteText.empty() || llvm::all_of(siteText, llvm::isDigit))
      return false;
    resolved = true;
    return succeeded(names->resolve(siteText, memory, out.site, error));
  };
  auto bad = [&](const char *expected) {
    if (!resolved)
      error = expected;
    return failure();
  };
  // `<site>@[<ctx>]...`: the value in one context (ctxText)
  if (addrText.starts_with("[")) {
    auto [ctxPart, rest] = addrText.split(']');
    SmallVector<int64_t, 4> ctx;
    if (!addrText.contains(']') ||
        failed(parseCtxText((ctxPart + "]").str(), ctx)) ||
        (!rest.empty() && !rest.starts_with("@"))) {
      error = "expected <site>@[<i>,<j>,...]=<value> (a context: "
              "non-negative iteration indices, outermost first)";
      return failure();
    }
    out.ctx = ctxText(ctx);
    addrText = rest.drop_front(rest.empty() ? 0 : 1);
    if (rest.empty()) {
      if (value.empty())
        return bad("expected <site>@[<ctx>]=<value>");
      if (!siteOf(/*memory=*/false))
        return bad("expected <site>@[<ctx>]=<value>");
      out.value = value.str();
      return success();
    }
  }
  // `<site>@` (no address) is a cell key without its cell: an error
  if (key.contains('@')) {
    const char *expected = "expected <site>@<addr>=<value> or "
                           "<site>@<object>+<offset>=<value> (after the "
                           "site, optionally @[<ctx>])";
    if (!cellKey(addrText, out.cell) || value.empty())
      return bad(expected);
    if (!siteOf(/*memory=*/true))
      return bad(expected);
    out.value = value.str();
    return success();
  }
  if (value.empty())
    return bad("expected <site>=<value>");
  if (!siteOf(/*memory=*/false))
    return bad("expected <site>=<value>");
  out.value = value.str();
  return success();
}

void addAssignments(InputSource &source, llvm::ArrayRef<Assignment> as) {
  for (const Assignment &a : as) {
    if (!a.fn.empty())
      source.setUf(a.fn, a.cell, a.value);
    else if (a.cell.empty())
      source.set(a.site, a.ctx, a.value);
    else
      source.setCell(a.site, a.cell, a.value, a.ctx);
  }
}

std::string formatAssignment(const Assignment &a) {
  if (!a.fn.empty())
    return "fn." + a.fn + "@" + a.cell + "=" + a.value;
  std::string k = std::to_string(a.site);
  // the empty context (`[]`) is not written: a read in it is also what
  // `<site>=<value>` gives (the site has no context)
  if (!a.ctx.empty() && a.ctx != "[]")
    k += "@" + a.ctx;
  if (!a.cell.empty())
    k += "@" + a.cell;
  return k + "=" + a.value;
}

/// Writes `text` to `path` whole (writeFileAtomic): a reader of the
/// directory (a peer's --fuzz-sync) sees the file complete or not at all.
static LogicalResult writeWhole(StringRef path, StringRef text,
                                std::string &error) {
  return writeFileAtomic(
      path,
      [&](llvm::raw_ostream &os) {
        os << text;
        return success();
      },
      error);
}

LogicalResult writeCorpusFile(StringRef path,
                              llvm::ArrayRef<std::string> header,
                              llvm::ArrayRef<Assignment> input,
                              std::string &error) {
  std::string text;
  llvm::raw_string_ostream os(text);
  for (const std::string &h : header)
    os << "# " << h << "\n";
  for (const Assignment &a : input)
    os << formatAssignment(a) << "\n";
  return writeWhole(path, text, error);
}

const char *const kKeepNames[kKeepReasons] = {"blocks", "cmp", "frontier"};

LogicalResult parseFuzzKeep(StringRef text, unsigned &keep,
                            std::string &error) {
  keep = 0;
  llvm::SmallVector<StringRef> parts;
  text.split(parts, ',', -1, /*KeepEmpty=*/true);
  for (StringRef p : parts) {
    p = p.trim();
    if (p == "all") {
      keep |= kKeepAll;
      continue;
    }
    unsigned bit = 0;
    for (unsigned i = 0; i < kKeepReasons; ++i)
      if (p == kKeepNames[i])
        bit = 1u << i;
    if (!bit) {
      error = "unknown keep reason '" + p.str() +
              "' (expected a list of blocks, cmp, frontier, all)";
      return failure();
    }
    keep |= bit;
  }
  return success();
}

std::string formatFuzzKeep(unsigned keep) {
  std::string s;
  for (unsigned i = 0; i < kKeepReasons; ++i)
    if (keep & (1u << i))
      s += (s.empty() ? "" : ",") + std::string(kKeepNames[i]);
  return s.empty() ? "-" : s;
}

/// The k=v fields of a record line's rest.
static std::map<std::string, std::string> recordFields(StringRef rest) {
  std::map<std::string, std::string> f;
  llvm::SmallVector<StringRef> toks;
  rest.split(toks, ' ', -1, /*KeepEmpty=*/false);
  for (StringRef t : toks) {
    auto [k, v] = t.split('=');
    if (!v.empty())
      f.emplace(k.str(), v.str());
  }
  return f;
}

LogicalResult parseCorpusText(StringRef text, CorpusEntryText &out,
                              std::string &error, CorpusNames names) {
  assert((!names.byCallee || names.names) && "byCallee needs the names");
  // byCallee: the site of the run's program each target site came from
  std::map<std::pair<uint64_t, std::string>, uint64_t> fromSite;
  llvm::SmallVector<StringRef> lines;
  text.split(lines, '\n');
  unsigned lineNo = 0;
  for (StringRef raw : lines) {
    ++lineNo;
    StringRef line = raw.trim();
    if (line.empty() || line.starts_with("#"))
      continue;
    auto where = [&] {
      return out.name + ":" + std::to_string(lineNo) + ": '" + line.str() + "'";
    };
    // a line of a --format=jsonl run: its text field is the text line
    if (line.starts_with("{")) {
      if (llvm::Expected<llvm::json::Value> j = llvm::json::parse(line);
          j && j->getAsObject()) {
        error = "bad corpus line " + where() +
                ", a JSON line (a --format=jsonl run?); --input-file reads "
                "the text output: convert with jq -r .text <file>";
        return failure();
      } else if (!j) {
        llvm::consumeError(j.takeError());
      }
    }
    auto [head, rest] = line.split(": ");
    bool isRecord = head != line && !head.contains('=') && !head.contains(' ');
    if (!isRecord) {
      Assignment a;
      std::string why;
      if (failed(parseAssignment(line, a, why, names.names))) {
        error = "bad corpus line " + where() + ", " + why;
        return failure();
      }
      a.line = lineNo;
      out.assignments.push_back(std::move(a));
      continue;
    }
    // a value of a sea.uf function (fnval: fn=<f> arg=<a,...> value=<v>)
    if (head == "fnval") {
      std::map<std::string, std::string> f = recordFields(rest);
      Assignment a;
      std::string why;
      if (!f.count("fn") || !f.count("arg") || !f.count("value") ||
          failed(parseUfRow("fn." + f["fn"] + "@" + f["arg"] + "=" + f["value"],
                            a, why))) {
        error = "bad corpus line " + where() +
                ", expected fn=<name> arg=<a>[,<b>...] value=<v>";
        return failure();
      }
      a.record = true;
      a.line = lineNo;
      out.assignments.push_back(std::move(a));
      continue;
    }
    if (head != "nondet" && head != "memread") {
      ++out.skippedLines; // another line of a saved run
      continue;
    }
    std::map<std::string, std::string> f = recordFields(rest);
    Assignment a;
    bool ok = f.count("site") && f.count("value") &&
              !StringRef(f["site"]).getAsInteger(10, a.site);
    // a read in a context (ctx=[3,0]): the value of that context
    if (ok && f.count("ctx")) {
      SmallVector<int64_t, 4> ctx;
      ok = succeeded(parseCtxText(f["ctx"], ctx));
      a.ctx = ctxText(ctx);
    }
    if (ok && head == "memread")
      ok = f.count("addr") && cellKey(f["addr"], a.cell);
    if (!ok) {
      error = "bad corpus line " + where() + ", expected site=<n> " +
              (head == "memread" ? "addr=<a> " : "") + "value=<v>";
      return failure();
    }
    // a placed run's read (sea-vc --lower: addr=<n> obj=&<o>[<i>]) of a
    // memory this program keeps abstract: the cell <o>+<i>, when the cells
    // are the same (an abstract cell is keyed by object and offset, never
    // by an address)
    if (head == "memread" && names.names && !StringRef(a.cell).contains('+'))
      if (auto it = names.names->memorySites.find(a.site);
          it != names.names->memorySites.end() && it->second.abstract) {
        auto refuse = [&](const std::string &why) {
          error = "bad corpus line " + where() + ", " + why + "; memory site " +
                  std::to_string(a.site) +
                  " of this program is abstract (cells <object>+<offset>): "
                  "run the program sea-vc encoded (sea-vc --lower "
                  "--print-lowered=<file>) or sea-vc --replay-original";
          return failure();
        };
        StringRef obj = f.count("obj") ? StringRef(f["obj"]) : StringRef();
        StringRef name, off;
        if (obj.consume_front("&") && obj.consume_back("]"))
          std::tie(name, off) = obj.split('[');
        APInt offset;
        if (name.empty() || off.getAsInteger(10, offset))
          return refuse(!f.count("obj")
                            ? "a read at a placed address (addr=) in no "
                              "object (no obj=)"
                            : "obj=" + f["obj"] + " is not &<object>[<i>]");
        unsigned width = 0;
        if (!f.count("width") ||
            StringRef(f["width"]).getAsInteger(10, width) ||
            width != it->second.cellWidth)
          return refuse("width=" + (f.count("width") ? f["width"] : "") +
                        " is not the memory's cell width " +
                        std::to_string(it->second.cellWidth) +
                        " (sea-vc --widen-memory?)");
        a.cell = (name + "+" + llvm::toString(offset, 10, false)).str();
        ++out.placedReads;
      }
    a.value = f["value"];
    a.record = true;
    a.line = lineNo;
    if (f.count("callee"))
      a.callee = f["callee"];
    if (names.byCallee) {
      // the site of this program that the line's callee names
      if (head == "memread") {
        error = "bad corpus line " + where() +
                ", a memread line has no callee: matching by callee "
                "takes nondet lines only";
        return failure();
      }
      if (a.callee.empty()) {
        error = "bad corpus line " + where() +
                ", matching by callee needs callee=<f>";
        return failure();
      }
      uint64_t site = 0;
      std::string why;
      if (failed(names.names->resolve(a.callee, /*memory=*/false, site, why))) {
        error = "bad corpus line " + where() + ", " + why;
        return failure();
      }
      // two sites of the run's program onto one site here: not a
      // last-wins repeat of one read
      auto [it, fresh] = fromSite.try_emplace({site, a.ctx}, a.site);
      if (!fresh && it->second != a.site) {
        error = "bad corpus line " + where() + ", callee '" + a.callee +
                "' is at sites " + std::to_string(it->second) + " and " +
                std::to_string(a.site) +
                " of the run's program; one site here (" +
                std::to_string(site) + ")";
        return failure();
      }
      a.site = site;
    }
    out.assignments.push_back(std::move(a));
  }
  return success();
}

static LogicalResult readCorpusFile(StringRef path,
                                    std::vector<CorpusEntryText> &out,
                                    std::string &error,
                                    CorpusNames names = {}) {
  auto buf = llvm::MemoryBuffer::getFile(path, /*IsText=*/true);
  if (!buf) {
    error = "cannot read corpus file '" + path.str() +
            "': " + buf.getError().message();
    return failure();
  }
  CorpusEntryText e;
  e.name = path.str();
  if (failed(parseCorpusText((*buf)->getBuffer(), e, error, names)))
    return failure();
  out.push_back(std::move(e));
  return success();
}

LogicalResult readCorpus(StringRef path, std::vector<CorpusEntryText> &out,
                         std::string &error, CorpusNames names) {
  if (!llvm::sys::fs::is_directory(path))
    return readCorpusFile(path, out, error, names);
  std::vector<std::string> files;
  std::error_code ec;
  for (llvm::sys::fs::directory_iterator it(path, ec), end; it != end && !ec;
       it.increment(ec))
    if (!llvm::sys::path::filename(it->path()).starts_with(".") &&
        llvm::sys::fs::is_regular_file(it->path()))
      files.push_back(it->path());
  if (ec) {
    error =
        "cannot list corpus directory '" + path.str() + "': " + ec.message();
    return failure();
  }
  llvm::sort(files);
  for (const std::string &f : files)
    if (failed(readCorpusFile(f, out, error, names)))
      return failure();
  return success();
}

unsigned checkInputCallees(const SiteNames &names,
                           const CorpusEntryText &entry) {
  unsigned n = 0;
  for (const Assignment &a : entry.assignments) {
    if (a.callee.empty() || !a.cell.empty())
      continue;
    auto it = names.valueCallees.find(a.site);
    if (it != names.valueCallees.end() && it->second.count(a.callee))
      continue;
    ++n;
    std::string here = it == names.valueCallees.end()
                           ? std::string("the program has no value site ") +
                                 std::to_string(a.site)
                           : "the program's site " + std::to_string(a.site) +
                                 " is callee=" + llvm::join(it->second, ",");
    diag::warn("interp.input-callee-mismatch",
               entry.name + ":" + std::to_string(a.line) +
                   ": site=" + std::to_string(a.site) + " callee=" + a.callee +
                   ", " + here +
                   " (a saved run of another program? its value is used "
                   "by site number)");
  }
  return n;
}

//===----------------------------------------------------------------------===//
// The fuzzer
//===----------------------------------------------------------------------===//

const char *const kCmpBucketNames[kCmpBuckets] = {"-L", "-S", "-1", "0",
                                                  "+1", "+S", "+L"};

StringRef stringifyCmpRole(CmpRole r) {
  switch (r) {
  case CmpRole::Assume:
    return "assume";
  case CmpRole::Branch:
    return "branch";
  case CmpRole::Value:
    return "value";
  }
  llvm_unreachable("unknown comparison role");
}

namespace {

using fuzz_detail::Entry;
using fuzz_detail::Key;

class Fuzzer {
public:
  ProgramOp programOp() const { return program; }
  const FuzzMap &fuzzMap() const { return map; }
  /// The strategies on the interpreter (`external` null: sea::fuzz,
  /// --fuzz-serve), or on `external`, whose trials are replayed in the
  /// interpreter by the rules of fuzzWith when `replays` is set (else
  /// taken as they are: fuzzUnreplayed). `external` is prepared by the
  /// caller, on fuzzMap().
  Fuzzer(ProgramOp program, FuzzMap fuzzMap, const FuzzOptions &options,
         FuzzExecutor *external = nullptr, bool replays = false)
      : program(program), options(options), map(std::move(fuzzMap)),
        rng(options.seed),
        inputs(FuzzInputs::Impl::make(
            [this](const Key &k, unsigned w, const Entry &values) {
              return std::optional(freshValue(k, w, values));
            })),
        source(inputs), trace(map, options.cmpCoverage),
        guidance(map, FuzzGuidanceOptions{options.cmpCoverage, options.keep}),
        interp(program, options.deferMemoryErrors), external(external) {
    if (external && replays) {
      replay = std::make_unique<Replay>(map, options.cmpCoverage);
      report.executor = FuzzExecutorStats{external->name().str(), 0};
    }
    program.walk([&](Operation *op) {
      if (auto c = dyn_cast<ConstOp>(op))
        addDictionary(c);
    });
    for (const FuzzMap::Site &s : map.sites)
      report.valueSites += !s.site.memory;
    std::vector<InputRange> rs = inputRangesOf(program, report.ranges);
    if (options.ranges)
      for (InputRange &r : rs)
        ranges.emplace(r.site, std::move(r));
    report.dictionarySize = dict.size();
    // the gates' mcmc counts are the strategy's; the guidance fills the
    // rest of the coverage fields (fillReport)
    report.gates.resize(map.gates.size());
    // the interpreter runs every program it was made for
    std::string unused;
    [[maybe_unused]] LogicalResult prepared =
        interp.prepare(program, map, semanticsOf(options), unused);
    assert(succeeded(prepared) && "the interpreter refuses nothing");
    if (!options.reachTargets.empty()) {
      for (auto [i, op] : llvm::enumerate(options.reachTargets))
        targetIndex[op].push_back(i);
      report.reachHits.resize(options.reachTargets.size());
      // the top of a target: the op is about to execute (a cover: with its
      // condition 1)
      interp.runOptions.onOp = [this](Operation &op, auto value) {
        auto it = targetIndex.find(&op);
        if (it == targetIndex.end() || !isReachedTarget(op, value))
          return;
        for (size_t i : it->second)
          if (!report.reachHits[i].trial)
            runHits.push_back({i, source.ufTaken});
      };
    }
  }

  FailureOr<FuzzReport> run(llvm::ArrayRef<CorpusEntryText> seeds,
                            std::string &error);

  /// The run semantics of `options`, as prepare() takes them.
  static FuzzSemantics semanticsOf(const FuzzOptions &options) {
    return {options.maxSteps, options.addr0IsNull, options.memhavocNullNoop};
  }

  /// One interpreter run on `src`, recording its trace. The runner of the
  /// interpreter's trials and of serve mode.
  RunResult runOn(NondetSource &src) {
    runHits.clear();
    return interp.runOn(src, trace);
  }

  /// The guidance reads the trace of the last interpreter run `r` into
  /// `fb` (FuzzGuidance::absorb). The interpreter's trace is well-formed,
  /// so this fails (fuzz.trace-invalid) only on a bug.
  LogicalResult absorb(const RunResult &r, FuzzTrialFeedback &fb,
                       std::string &error) {
    return absorb(FuzzInterpreter::endOf(r, map), fb, error);
  }
  /// The guidance reads the trace of the last trial, which ended `end`.
  LogicalResult absorb(const FuzzTrialEnd &end, FuzzTrialFeedback &fb,
                       std::string &error) {
    FailureOr<FuzzTrialFeedback> got = guidance.absorb(trace, end, error);
    if (failed(got))
      return failure();
    fb = std::move(*got);
    return success();
  }

  /// The running totals (FuzzOptions::onProgress).
  FuzzProgress progress(double seconds) const {
    FuzzProgress p;
    p.seconds = seconds;
    p.trials = report.trials;
    p.steps = report.steps;
    guidance.fillProgress(p);
    p.failures = failingTrials;
    p.corpus = corpus.size();
    p.mcmc = options.strategy == FuzzStrategy::Mcmc;
    if (chain.valid)
      p.mcmcCost = guidance.mcmcCost(chain.frontier, chain.distance);
    return p;
  }

  /// Writes the coverage file to the stream opened before the trials.
  void writeCoverage(llvm::raw_fd_ostream &os);

  ServeCoverage coverage() const {
    FuzzProgress p;
    guidance.fillProgress(p);
    ServeCoverage c;
    c.blocksHit = p.blocksHit;
    c.blocksTotal = map.blocks.size();
    c.edgesHit = p.edgesHit;
    c.assumesPassed = p.assumesPassed;
    for (const FuzzMap::Gate &g : map.gates)
      c.assumesTotal += g.assume;
    return c;
  }

private:
  /// The program's integer constants used by comparisons and arithmetic,
  /// and +-1 of each, at their width.
  void addDictionary(ConstOp c) {
    auto attr = dyn_cast<IntegerAttr>(c.getValue());
    if (!attr)
      return;
    bool used = llvm::any_of(c->getUsers(), [](Operation *u) {
      return isa<ICmpOp, AddOp, SubOp, MulOp, UDivOp, SDivOp, URemOp, SRemOp,
                 UMinOp, UMaxOp, SMinOp, SMaxOp, UAddOOp, SAddOOp, USubOOp,
                 SSubOOp, UMulOOp, SMulOOp, SDivOOp>(u);
    });
    if (!used)
      return;
    APInt v = attr.getValue();
    if (v.getBitWidth() > 64)
      return; // wide constants: not in the dictionary
    for (APInt x : {v - 1, v, v + 1}) {
      auto key = std::make_pair(x.getBitWidth(), x.getZExtValue());
      if (dictSeen.insert(key).second)
        dict.push_back(x);
    }
  }

  APInt randomValue(unsigned w) {
    llvm::SmallVector<uint64_t> words((w + 63) / 64);
    for (uint64_t &x : words)
      x = rng();
    return APInt(w, words);
  }

  /// A dictionary value sized to `w` (sign or zero extended, truncated).
  APInt dictValue(unsigned w) {
    const APInt &c = dict[rng() % dict.size()];
    if (c.getBitWidth() >= w)
      return c.trunc(w);
    return (rng() & 1) ? c.sext(w) : c.zext(w);
  }

  bool useDict() { return options.dictionary && !dict.empty(); }

  /// True with probability p.
  bool chance(double p) { return double(rng() >> 11) * 0x1.0p-53 < p; }

  /// The range of a value site, if it has one at width `w`.
  const InputRange *rangeOf(const Key &k, unsigned w) const {
    if (!trialRanges || !k.cell.empty())
      return nullptr;
    auto it = ranges.find(k.site);
    return it != ranges.end() && it->second.width == w ? &it->second : nullptr;
  }

  /// A value of range `r` (as the native runner draws: lo, hi, lo + [0,64),
  /// hi - [0,64) with 1/6 each, uniform with 2/6). A bound is evaluated on
  /// the trial's `values`; one that names a site without a value yet (read
  /// later) is not used.
  APInt rangeValue(const InputRange &r, const Entry &values) {
    uint64_t mask = r.width == 64 ? ~uint64_t(0) : (uint64_t(1) << r.width) - 1;
    uint64_t span = r.spanConst.value_or(mask);
    for (const InputRange::Sum &b : r.bounds) {
      uint64_t v = b.constant;
      bool known = true;
      for (uint64_t t : b.sites) {
        // a bound names a site by its number: its value in the empty
        // context. A bound site in a loop has values only in contexts, so
        // such a bound is not used (a known limit, docs/reference/
        // fuzzing.md: the reader's context is not the bound site's)
        auto it = values.find({t, ctxText({}), ""});
        if (it == values.end()) // a value for every context holds here too
          it = values.find({t, "", ""});
        if (it == values.end() || it->second.getBitWidth() != r.width) {
          known = false;
          break;
        }
        v += it->second.getZExtValue();
      }
      if (known)
        span = std::min(span, v & mask);
    }
    // the number of values, 0 for 2^64
    uint64_t n = span + 1;
    uint64_t near = n == 0 || n > 64 ? 64 : n;
    uint64_t x;
    switch (rng() % 6) {
    case 0:
      x = 0;
      break;
    case 1:
      x = span;
      break;
    case 2:
      x = rng() % near;
      break;
    case 3:
      x = span - rng() % near;
      break;
    default:
      x = n == 0 ? rng() : rng() % n;
    }
    ++report.rangeDraws;
    return APInt(r.width, (r.lo + x) & mask);
  }

  /// A fresh random value of key `k`: from its range, if it has one.
  APInt randomValue(const Key &k, unsigned w, const Entry &values) {
    if (const InputRange *r = rangeOf(k, w))
      return rangeValue(*r, values);
    return randomValue(w);
  }

  /// A value for a key the entry does not set: from its range, if it has
  /// one, else random or dictionary.
  APInt freshValue(const Key &k, unsigned w, const Entry &values) {
    if (const InputRange *r = rangeOf(k, w))
      return rangeValue(*r, values);
    if (useDict() &&
        (options.dictShare ? chance(*options.dictShare) : bool(rng() & 1)))
      return dictValue(w);
    return randomValue(w);
  }

  /// A mutation of the value `v` of key `k` in entry `e`.
  APInt mutate(const Key &k, const APInt &v, const Entry &e) {
    unsigned w = v.getBitWidth();
    unsigned kind;
    if (options.dictShare) {
      // dictionary with the given probability, else the other four kinds
      if (useDict() && chance(*options.dictShare))
        return dictValue(w);
      kind = rng() % 4;
    } else {
      kind = rng() % 5;
    }
    switch (kind) {
    case 0:
      return randomValue(k, w, e);
    case 1: {
      APInt r = v;
      r.flipBit(rng() % w);
      return r;
    }
    case 2:
      return (rng() & 1) ? v + 1 : v - 1;
    case 3:
      switch (rng() % 5) {
      case 0:
        return APInt::getZero(w);
      case 1:
        return APInt(w, 1);
      case 2:
        return APInt::getAllOnes(w);
      case 3:
        return APInt::getSignedMinValue(w);
      default:
        return APInt::getSignedMaxValue(w);
      }
    default:
      return useDict() ? dictValue(w) : randomValue(k, w, e);
    }
  }

  /// The next trial's preset: a corpus entry (or the empty one) with 1, 2,
  /// Picks the generation strategy of the next trial: range draws or the
  /// generator without ranges (FuzzOptions::rangeShare). Draws from the
  /// random stream only when both are possible.
  void pickStrategy() {
    if (ranges.empty())
      trialRanges = false;
    else if (options.rangeShare >= 1)
      trialRanges = true;
    else if (options.rangeShare <= 0)
      trialRanges = false;
    else
      trialRanges = chance(options.rangeShare);
    report.rangeTrials += trialRanges;
  }

  /// 4 or 8 mutations.
  Entry nextEntry() {
    uint64_t pick = rng() % (corpus.size() + 1);
    if (pick == corpus.size())
      return {};
    Entry e = corpus[pick];
    if (e.empty())
      return e;
    unsigned n = 1u << (rng() % 4);
    for (unsigned i = 0; i < n; ++i) {
      auto it = e.begin();
      std::advance(it, rng() % e.size());
      it->second = mutate(it->first, it->second, e);
    }
    return e;
  }

public:
  static std::vector<Assignment> assignmentsOf(const Entry &e) {
    std::vector<Assignment> as;
    for (const auto &[k, v] : e) {
      as.push_back({k.site, k.cell, llvm::toString(v, 10, false), k.ctx});
      as.back().fn = k.fn;
    }
    return as;
  }

private:
  /// Writes `e` as a corpus file, whole; returns its path. `keep`: the
  /// reasons a new-coverage entry was kept (FuzzKeep), in its header.
  /// `status`: the trial's; `run`: the interpreter run whose assumptions
  /// the header lists (the trial's or its replay; none: no such line).
  FailureOr<std::string> write(StringRef kind, const Entry &e, RunStatus status,
                               const RunResult *run, std::string &error,
                               unsigned keep = 0) {
    llvm::SmallString<128> path(options.outDir);
    llvm::sys::path::append(
        path, (kind + "-" + llvm::Twine(report.trials) + ".txt").str());
    std::string text;
    llvm::raw_string_ostream os(text);
    os << "# sea-run --fuzz: trial=" << report.trials
       << " status=" << stringifyRunStatus(status);
    // the reasons, unless only blocks can be one (the files of earlier
    // versions)
    if (keep && options.keep != kKeepBlocks)
      os << " keep=" << formatFuzzKeep(keep);
    os << "\n";
    if (status == RunStatus::MemoryError)
      os << "# replay with: sea-run --defer-memory-errors --input-file=<this "
            "file>\n";
    // what the run rested on (the replay needs the same options)
    if (assume::Ledger used; run && (used.useRun(*run), used.anyUse()))
      os << "# assume: " << used.runFields(/*withRuns=*/false) << "\n";
    for (const Assignment &a : assignmentsOf(e))
      os << formatAssignment(a) << "\n";
    if (failed(writeWhole(path, text, error)))
      return failure();
    ++report.filesWritten;
    return path.str().str();
  }

  /// One trial on `preset` (and a seed's text, from corpus file
  /// `seedName`; `imported`: a file of a peer, FuzzOptions::syncDirs).
  /// Returns failure on an error of the fuzzer (`error` set); `stop` when
  /// the run must end.
  LogicalResult trial(Entry preset, const std::map<Key, std::string> *seedText,
                      StringRef seedName, bool &stop, std::string &error,
                      bool imported = false);

  /// One trial of the executor (fuzzWith, fuzzUnreplayed) on `inputs`.
  FuzzTrialEnd runExternal() {
    trace.reset();
    return external->run(inputs, trace);
  }

  /// fuzzWith: replays the last trial, which ended `end`, in the
  /// interpreter (replay->result) and compares; fails with
  /// fuzz.executor-mismatch on a difference.
  LogicalResult replayTrial(const FuzzTrialEnd &end, std::string &error);
  /// The first difference between the last trial (`end`) and its replay
  /// (`ref`), empty if none.
  std::string replayDifference(const FuzzTrialEnd &end,
                               const FuzzTrialEnd &ref);

  /// FuzzStrategy::Mcmc: one trial of the chain, a move or a restart.
  LogicalResult mcmcStep(bool &stop, std::string &error);

  /// How the last trial ended (trial() sets them): its status class and
  /// what the guidance read from it (the frontier, the gate that blocked
  /// it and the branch distance there).
  bool lastFailing = false, lastErring = false;
  FuzzTrialFeedback last;

  /// The mcmc chain: the current input (the values its trial read), that
  /// trial's frontier, distance term and blocking gate; the chain's best
  /// cost (as kMcmcLevelWeight * -frontier + distance, so independent of
  /// the deepest frontier) and the moves since it last improved.
  struct Chain {
    bool valid = false;
    Entry entry;
    unsigned frontier = 0;
    int64_t distance = 0;
    std::optional<unsigned> gate;
    int64_t best = 0;
    uint64_t sinceBest = 0;
  } chain;

  /// The acceptance thresholds of an uphill move by d > 0: exp(-beta * d)
  /// * 2^64 rounded, by d, filled on demand (exp runs once per d; a 1-ulp
  /// libm difference almost never changes a decision). A move is accepted
  /// iff a draw of the stream is below it.
  std::map<int64_t, uint64_t> acceptThreshold;
  uint64_t acceptAt(int64_t d) {
    auto [it, fresh] = acceptThreshold.try_emplace(d, 0);
    if (fresh) {
      double s = std::ldexp(std::exp(-options.mcmcBeta * double(d)), 64);
      it->second = !(s < 0x1.0p64) ? UINT64_MAX
                   : !(s >= 1.0)   ? 0
                                   : uint64_t(std::nearbyint(s));
    }
    return it->second;
  }

  ProgramOp program;
  const FuzzOptions &options;
  /// the ids (blocks, edges, gates, comparisons, sites)
  FuzzMap map;
  std::mt19937_64 rng;
  /// the trial's inputs, and the interpreter's source over them
  FuzzInputs inputs;
  FuzzNondetSource source;
  /// the trial's events, and the coverage of all trials
  FuzzTrace trace;
  FuzzGuidance guidance;
  /// the interpreter: the trials of sea::fuzz, the replays of fuzzWith
  FuzzInterpreter interp;
  /// fuzzWith, fuzzUnreplayed: the executor of the trials
  FuzzExecutor *external;
  /// fuzzWith: the replay of a trial, on exactly the values the executor
  /// read (a key without one is no fresh value: the replay's error, and
  /// `missing` names it), its trace and its run
  struct Replay {
    Replay(const FuzzMap &map, bool cmps)
        : inputs(FuzzInputs::Impl::make(
              [this](const Key &k, unsigned w,
                     const Entry &) -> std::optional<APInt> {
                missing = k.text() + " (i" + std::to_string(w) + ")";
                return std::nullopt;
              })),
          source(inputs), trace(map, cmps) {}
    FuzzInputs inputs;
    FuzzNondetSource source;
    FuzzTrace trace;
    std::string missing;
    RunResult result;
  };
  std::unique_ptr<Replay> replay;
  std::vector<APInt> dict;
  std::set<std::pair<unsigned, uint64_t>> dictSeen;
  /// FuzzOptions::ranges: the value sites' ranges, by site
  std::map<uint64_t, InputRange> ranges;
  /// whether the current trial draws from `ranges` (pickStrategy)
  bool trialRanges = false;
  std::vector<Entry> corpus;
  uint64_t failingTrials = 0;
  /// the run's start (failure times, progress)
  Stopwatch start;
  /// FuzzOptions::reachTargets: op -> index; the targets the current run
  /// reached that no earlier one did (repeats possible)
  llvm::DenseMap<Operation *, llvm::SmallVector<size_t, 1>> targetIndex;
  /// the targets the run reached, each with whether a sea.uf value was
  /// taken before (FuzzNondetSource::ufTaken)
  std::vector<std::pair<size_t, bool>> runHits;
  FuzzReport report;
};

} // namespace

LogicalResult Fuzzer::trial(Entry preset,
                            const std::map<Key, std::string> *seedText,
                            StringRef seedName, bool &stop, std::string &error,
                            bool imported) {
  source.reset(std::move(preset), seedText);
  // the trial: an interpreter run (r), or the executor's (r stays empty;
  // each initialized in place: a RunResult is large to move)
  RunResult r = external ? RunResult() : runOn(source);
  FuzzTrialEnd end = external ? runExternal() : FuzzInterpreter::endOf(r, map);
  if (source.impl().badSeed) {
    if (imported) {
      // a peer's file with a value that does not fit (another program?):
      // skipped, and not a trial
      ++report.syncSkipped;
      diag::warn("fuzz.sync-skip",
                 "a --fuzz-sync file was skipped (a value that does not fit "
                 "its site); the fuzz.sync line counts them: " +
                     seedName.str());
      return success();
    }
    // the lookup's own error: an executor's message need not carry it
    error = source.impl().badSeedError;
    return failure();
  }
  // errors are grouped by their op: an executor must give it
  if (external && end.status == RunStatus::Error && !end.at) {
    error = "fuzz.trace-invalid: at: an error end without the op it stopped "
            "at";
    return failure();
  }
  // a trial: the guidance reads its trace (a skipped sync file above is
  // none, so its run counts nothing)
  ++report.trials;
  report.syncImported += imported;
  FuzzTrialFeedback fb;
  if (failed(absorb(end, fb, error)))
    return failure();
  report.steps += end.steps;
  for (auto [i, ufBefore] : runHits) {
    ReachHit &h = report.reachHits[i];
    if (h.trial)
      continue;
    h.trial = report.trials;
    h.seed = seedName.str();
    h.input = assignmentsOf(source.impl().used);
    h.addr0IsNullUses = r.addr0IsNullUses;
    h.memhavocNullNoopUses = r.memhavocNullNoopUses;
    h.fpNanBitsUses = r.fpNanBitsUses;
    h.fpToIntInRangeUses = r.fpToIntInRangeUses;
    h.ufDependent = ufBefore;
  }
  ++report.statusCount[static_cast<unsigned>(end.status)];
  bool failing = end.status == RunStatus::AssertFailed ||
                 end.status == RunStatus::MemoryError ||
                 end.status == RunStatus::LemmaViolated;
  bool erring = end.status == RunStatus::Error;
  lastFailing = failing;
  lastErring = erring || end.status == RunStatus::StepLimit;
  auto atOp = [&](std::vector<FuzzFailure> &list) {
    return llvm::find_if(list,
                         [&](const FuzzFailure &f) { return f.at == end.at; });
  };
  // the interpreter run the report's details come from: the trial itself,
  // or its replay (fuzzWith; none for a trial not replayed)
  const RunResult *run = external ? nullptr : &r;
  if (replay) {
    // the replay rules (docs/design/FuzzGuidance.md, "Replays"): a first
    // hit of any kind, a kept trial, the first failing or erring trial at
    // its op. A kept trial need not have a first hit: the frontier reason
    // compares with the kept trials' frontier (FuzzGuidance::kept), which
    // trails the deepest when the keep mask left deeper trials out.
    bool firstAtOp =
        failing  ? atOp(report.failures) == report.failures.end()
        : erring ? atOp(report.memoryChecks) == report.memoryChecks.end() &&
                       atOp(report.limits) == report.limits.end()
                 : false;
    if (fb.anyFirstHit() || fb.keep || firstAtOp) {
      if (failed(replayTrial(end, error)))
        return failure();
      run = &replay->result;
      ++report.executor->replays;
    }
  }
  if (run) {
    report.assumptions.useRun(*run);
    if (run->deferredCount)
      ++report.deferredStatusCount[static_cast<unsigned>(run->status)];
    // past a deferred violation (interpreter-only): not a passed check
    if (fb.gate && map.gates[*fb.gate].beforeAssertFalse)
      report.blockedBeforeAssertFalseDeferred += run->deferredCount != 0;
  }
  // a memory-safety check that stopped the run (no deferMemoryErrors), or
  // a limit (a layout error included); a trial not replayed is grouped
  // with the first at its op
  bool memoryCheck =
      erring && (run ? isMemorySafetyError(*run)
                     : atOp(report.memoryChecks) != report.memoryChecks.end());
  const std::string &message = run ? run->message : end.message;
  if (erring && !memoryCheck)
    diag::warn("fuzz.limit",
               "a trial stopped at an interpreter limit (not a finding; "
               "fuzz.limit lines count them per op): " +
                   message,
               end.at ? std::optional<Location>(end.at->getLoc())
                      : std::nullopt);
  // the keep rule (FuzzKeep): the reasons this trial has, of those asked for
  unsigned keep = fb.keep;
  if (keep) {
    unsigned first = 0; // the first reason (kKeepNames order)
    while (!(keep & (1u << first)))
      ++first;
    ++report.keptBy[first];
    report.syncKept += imported;
    bool full = options.corpusMax && corpus.size() >= options.corpusMax;
    // the frontier rises with every kept trial, dropped or not: a later
    // trial is kept for it only when deeper than any kept trial
    guidance.kept(fb);
    if (full)
      ++report.corpusDropped;
    else
      corpus.push_back(source.impl().used);
    SEA_LOG(logFuzz, 2)
        .msg("new-coverage")
        .kv("trial", report.trials)
        .kv("status", stringifyRunStatus(end.status))
        .kv("keep", formatFuzzKeep(keep))
        .kv("blocks", fb.newBlocks.size())
        .kv("edges", fb.newEdges.size())
        .kv("assumes", fb.newAssumes.size())
        .kv("cmp-buckets", fb.newCmpBuckets)
        .kv("frontier", fb.frontier)
        .kv("corpus", corpus.size())
        .kv("dropped", full ? 1 : 0);
    // an imported entry stays in its peer's directory (no echo back)
    if (!options.outDir.empty() && !failing && !erring && !imported) {
      std::string kind =
          first == 0 ? "cov" : "cov-" + std::string(kKeepNames[first]);
      if (failed(write(kind, source.impl().used, end.status, run, error, keep)))
        return failure();
    }
  }
  last = std::move(fb);
  if (!failing && !erring)
    return success();
  failingTrials += failing;
  std::vector<FuzzFailure> &list = failing       ? report.failures
                                   : memoryCheck ? report.memoryChecks
                                                 : report.limits;
  auto it = atOp(list);
  if (it != list.end()) {
    ++it->count;
  } else {
    FuzzFailure f;
    f.trial = report.trials;
    f.status = end.status;
    f.at = end.at;
    f.message = message;
    f.input = assignmentsOf(source.impl().used);
    f.count = 1;
    f.seconds = start.seconds();
    if (!options.outDir.empty()) {
      FailureOr<std::string> p =
          write(failing       ? "failure"
                : memoryCheck ? "memory-check"
                              : "limit",
                source.impl().used, end.status, run, error);
      if (failed(p))
        return failure();
      f.file = *p;
    }
    list.push_back(std::move(f));
  }
  if (failing && !options.keepGoing)
    stop = true;
  return success();
}

/// `op` as `<name> at <location>`, `-` for none.
static std::string describeAt(Operation *op) {
  if (!op)
    return "-";
  std::string at = formatLoc(op->getLoc());
  return op->getName().getStringRef().str() + " at " +
         (at.empty() ? std::string("-") : at);
}

/// An end as `<status> <op> [gate=<g>] steps=<n>`.
static std::string describeEnd(const FuzzTrialEnd &e) {
  std::string s = stringifyRunStatus(e.status).str() + " " + describeAt(e.at);
  if (e.gate)
    s += " gate=" + std::to_string(*e.gate);
  return s + " steps=" + std::to_string(e.steps);
}

std::string Fuzzer::replayDifference(const FuzzTrialEnd &end,
                                     const FuzzTrialEnd &ref) {
  Replay &rp = *replay;
  // the keys and values read, in key order
  if (!rp.missing.empty())
    return "inputs: the interpreter read " + rp.missing +
           ", which the executor did not read";
  const Entry &mine = source.impl().used, &theirs = rp.source.impl().used;
  auto value = [](const APInt &v) {
    return "i" + std::to_string(v.getBitWidth()) + " " +
           llvm::toString(v, 10, /*Signed=*/false);
  };
  for (auto a = mine.begin(), b = theirs.begin();
       a != mine.end() || b != theirs.end(); ++a, ++b) {
    if (b == theirs.end() || (a != mine.end() && a->first < b->first))
      return "inputs: the executor read " + a->first.text() +
             ", which the interpreter did not read";
    if (a == mine.end() || b->first < a->first)
      return "inputs: the interpreter read " + b->first.text() +
             ", which the executor did not read";
    if (a->second.getBitWidth() != b->second.getBitWidth() ||
        a->second != b->second)
      return "inputs: " + a->first.text() + " is " + value(a->second) +
             " for the executor, " + value(b->second) + " for the interpreter";
  }
  // the end
  if (end.status != ref.status || end.at != ref.at || end.gate != ref.gate ||
      end.steps != ref.steps)
    return "end: the executor's is " + describeEnd(end) +
           ", the interpreter's " + describeEnd(ref);
  // the trace
  const FuzzTrace &t = trace, &u = rp.trace;
  auto sequence = [](StringRef what, llvm::ArrayRef<uint32_t> xs,
                     llvm::ArrayRef<uint32_t> ys) -> std::string {
    for (size_t i = 0; i < std::max(xs.size(), ys.size()); ++i) {
      auto at = [&](llvm::ArrayRef<uint32_t> zs) {
        return i < zs.size() ? std::to_string(zs[i]) : std::string("none");
      };
      if (i >= xs.size() || i >= ys.size() || xs[i] != ys[i])
        return "trace: " + what.str() + " " + std::to_string(i) +
               " (first-hit order) is " + at(xs) + " for the executor, " +
               at(ys) + " for the interpreter";
    }
    return {};
  };
  if (std::string d = sequence("edge", t.edgesTaken(), u.edgesTaken());
      !d.empty())
    return d;
  if (std::string d =
          sequence("assume passed", t.assumesPassed(), u.assumesPassed());
      !d.empty())
    return d;
  auto counts = [&](const FuzzTrace &x, const FuzzTrace &y, const char *xName,
                    const char *yName) -> std::string {
    for (uint32_t slot : x.bucketsHit())
      if (x.bucketCount(slot) != y.bucketCount(slot))
        return "trace: comparison " + std::to_string(slot / kCmpBuckets) +
               " bucket " + kCmpBucketNames[slot % kCmpBuckets] + " has " +
               std::to_string(x.bucketCount(slot)) + " evaluations for the " +
               xName + ", " + std::to_string(y.bucketCount(slot)) +
               " for the " + yName;
    for (uint32_t c : x.flipsRecorded())
      if (x.flip(c) != y.flip(c))
        return "trace: comparison " + std::to_string(c) +
               " has flip distance " + std::to_string(*x.flip(c)) +
               " for the " + xName + ", " +
               (y.flip(c) ? std::to_string(*y.flip(c)) : std::string("none")) +
               " for the " + yName;
    return {};
  };
  if (std::string d = counts(t, u, "executor", "interpreter"); !d.empty())
    return d;
  if (std::string d = counts(u, t, "interpreter", "executor"); !d.empty())
    return d;
  if (t.pathHash() != u.pathHash())
    return "trace: the path hash (the blocks entered, in order) differs";
  return {};
}

LogicalResult Fuzzer::replayTrial(const FuzzTrialEnd &end, std::string &error) {
  Replay &rp = *replay;
  rp.missing.clear();
  rp.source.reset(source.impl().used, nullptr);
  rp.result = interp.runOn(rp.source, rp.trace);
  std::string diff =
      replayDifference(end, FuzzInterpreter::endOf(rp.result, map));
  if (diff.empty())
    return success();
  // the executor's bug, not a finding: the run stops, with the input that
  // reproduces the reference run (sea-run --input-file)
  std::string file;
  if (!options.outDir.empty()) {
    std::string why;
    FailureOr<std::string> p = write("mismatch", source.impl().used,
                                     rp.result.status, &rp.result, why);
    file = succeeded(p) ? "; input: " + *p : "; input not written: " + why;
  }
  error =
      "fuzz.executor-mismatch: trial " + std::to_string(report.trials) +
      " of executor " + external->name().str() + ": " + diff +
      "; executor: " + describeEnd(end) +
      (end.message.empty() ? "" : " (" + end.message + ")") +
      "; interpreter: " + describeEnd(FuzzInterpreter::endOf(rp.result, map)) +
      (rp.result.message.empty() ? "" : " (" + rp.result.message + ")") + file;
  return failure();
}

LogicalResult Fuzzer::mcmcStep(bool &stop, std::string &error) {
  FuzzMcmcStats &m = report.mcmc;
  bool restart = !chain.valid || (options.mcmcRestart &&
                                  chain.sinceBest >= options.mcmcRestart);
  // the cost as kMcmcLevelWeight * -frontier + distance (mcmcCost minus a
  // term every state shares)
  auto raw = [](unsigned frontier, int64_t d) {
    return -kMcmcLevelWeight * int64_t(frontier) + d;
  };
  Entry proposal;
  std::optional<unsigned> from; // the gate the move starts at
  if (restart) {
    // a restart (the first start included, not counted): a corpus entry or
    // the empty one, as nextEntry picks, unmutated
    if (chain.valid)
      ++m.restarts;
    chain.valid = false;
    uint64_t pick = rng() % (corpus.size() + 1);
    if (pick < corpus.size())
      proposal = corpus[pick];
  } else {
    // a move: one value of the current input mutated (none read: the empty
    // input, all values fresh)
    ++m.moves;
    from = chain.gate;
    proposal = chain.entry;
    if (!proposal.empty()) {
      auto it = proposal.begin();
      std::advance(it, rng() % proposal.size());
      it->second = mutate(it->first, it->second, proposal);
    }
  }
  if (failed(trial(std::move(proposal), nullptr, "", stop, error)))
    return failure();
  if (lastFailing) {
    // the chain found a failure: it ends there (keepGoing: a restart next)
    ++m.failureRestarts;
    // a failing trial (distance 0) becomes the chain's best state when its
    // frontier beats the best
    if (!m.bestCost ||
        -kMcmcLevelWeight * int64_t(last.frontier) <
            -kMcmcLevelWeight * int64_t(m.bestFrontier) + m.bestDistance) {
      m.bestCost = 0;
      m.bestTrial = report.trials;
      m.bestFrontier = last.frontier;
      m.bestDistance = 0;
    }
    if (from) {
      ++report.gates[*from].mcmcMoves;
      report.gates[*from].mcmcImproved +=
          raw(last.frontier, 0) < raw(chain.frontier, chain.distance);
    }
    chain.valid = false;
    return success();
  }
  int64_t distance = FuzzGuidance::mcmcDistance(last);
  int64_t cost = raw(last.frontier, distance);
  bool accept;
  if (lastErring) {
    accept = false; // no cost: a limit or an error
    m.restartsRejected += restart;
  } else if (restart) {
    accept = true;
  } else {
    int64_t d = cost - raw(chain.frontier, chain.distance);
    accept = d <= 0 || rng() < acceptAt(d);
    m.uphill += accept && d > 0;
  }
  if (from) {
    FuzzGateStats &g = report.gates[*from];
    ++g.mcmcMoves;
    g.mcmcImproved += accept && cost < raw(chain.frontier, chain.distance);
  }
  if (!accept) {
    ++chain.sinceBest;
    return success();
  }
  m.accepted += !restart;
  chain.entry = source.impl().used;
  chain.frontier = last.frontier;
  chain.distance = distance;
  chain.gate = last.gate;
  if (!chain.valid || cost < chain.best) {
    chain.best = cost;
    chain.sinceBest = 0;
  } else {
    ++chain.sinceBest;
  }
  chain.valid = true;
  if (!m.bestCost || cost < raw(m.bestFrontier, m.bestDistance)) {
    m.bestCost = cost; // made relative at the end
    m.bestTrial = report.trials;
    m.bestFrontier = last.frontier;
    m.bestDistance = distance;
  }
  return success();
}

FailureOr<FuzzReport> Fuzzer::run(llvm::ArrayRef<CorpusEntryText> seeds,
                                  std::string &error) {
  if (!options.reachTargets.empty() && options.deferMemoryErrors) {
    error = "reach targets need exact runs: not with deferred memory errors "
            "(past a substituted violation a run is not an execution of the "
            "program)";
    return failure();
  }
  if (!options.keep) {
    error = "no keep reason: give at least one of blocks, cmp, frontier";
    return failure();
  }
  if ((options.keep & kKeepCmp) && !options.cmpCoverage) {
    error = "keep reason cmp needs the comparison counters (--fuzz-cmp)";
    return failure();
  }
  if (options.strategy == FuzzStrategy::Mcmc) {
    if (!options.cmpCoverage) {
      error = "the mcmc strategy needs the branch distances (--fuzz-cmp)";
      return failure();
    }
    if (!(options.mcmcBeta >= 0) || !(options.mcmcShare >= 0) ||
        !(options.mcmcShare <= 1)) {
      error = "mcmc: beta must be >= 0 and the share in [0, 1]";
      return failure();
    }
  }
  if (!options.syncDirs.empty() && !(options.syncSeconds > 0)) {
    error = "corpus sync needs a positive period (--fuzz-sync-period)";
    return failure();
  }
  if (!options.outDir.empty() && llvm::sys::fs::exists(options.outDir)) {
    std::error_code ec;
    llvm::sys::fs::directory_iterator it(options.outDir, ec);
    if (ec || it != llvm::sys::fs::directory_iterator()) {
      error = "--fuzz-out directory '" + options.outDir +
              "' is not empty (or not a directory); give a new or empty one, "
              "so the inputs of different runs do not mix";
      return failure();
    }
  }
  if (!options.outDir.empty())
    if (std::error_code ec =
            llvm::sys::fs::create_directories(options.outDir)) {
      error = "cannot create '" + options.outDir + "': " + ec.message();
      return failure();
    }
  // open the coverage file now: a bad path fails before the trials, not after
  std::error_code covEc;
  std::optional<llvm::raw_fd_ostream> covOs;
  if (!options.coverageOut.empty()) {
    covOs.emplace(options.coverageOut, covEc, llvm::sys::fs::OF_Text);
    if (covEc) {
      error = "cannot write '" + options.coverageOut + "': " + covEc.message();
      return failure();
    }
  }
  SEA_LOG(logFuzz, 1)
      .msg("start")
      .kv("program", ("@" + program.getSymName()).str())
      .kv("seeds", seeds.size())
      .kv("trials", options.trials)
      .kv("seconds", options.seconds)
      .kv("seed", options.seed)
      .kv("dictionary", options.dictionary ? dict.size() : 0);
  start.restart();
  auto elapsed = [&] { return start.seconds(); };
  auto budgetLeft = [&] {
    if (options.trials && report.trials >= options.trials)
      return false;
    if (options.seconds > 0 && elapsed() >= options.seconds)
      return false;
    return true;
  };
  // onProgress at k * progressSeconds, after the trial that crossed it
  bool progressOn = options.progressSeconds > 0 && options.onProgress;
  double nextProgress = options.progressSeconds;
  auto tick = [&] {
    if (!progressOn)
      return;
    double t = elapsed();
    if (t < nextProgress)
      return;
    options.onProgress(this->progress(t));
    while (nextProgress <= t)
      nextProgress += options.progressSeconds;
  };
  // corpus sync: every syncSeconds, the peers' cov-*.txt files not read yet
  // (this run's own outDir excluded), in name order per directory
  std::vector<std::string> syncDirs;
  for (const std::string &d : options.syncDirs) {
    bool own = false;
    if (!options.outDir.empty())
      llvm::sys::fs::equivalent(d, options.outDir, own);
    if (!own)
      syncDirs.push_back(d);
  }
  std::set<llvm::sys::fs::UniqueID> syncSeen;
  double nextSync = options.syncSeconds;
  auto sync = [&](bool &stop) -> LogicalResult {
    if (syncDirs.empty() || elapsed() < nextSync)
      return success();
    while (nextSync <= elapsed())
      nextSync += options.syncSeconds;
    ++report.syncPolls;
    unsigned missing = 0;
    for (const std::string &dir : syncDirs) {
      if (!llvm::sys::fs::is_directory(dir)) {
        ++missing;
        continue;
      }
      std::vector<std::string> files;
      std::error_code ec;
      for (llvm::sys::fs::directory_iterator it(dir, ec), end; it != end && !ec;
           it.increment(ec)) {
        StringRef name = llvm::sys::path::filename(it->path());
        if (name.starts_with("cov-") && name.ends_with(".txt"))
          files.push_back(it->path());
      }
      if (ec) {
        // a directory that does not list now: counted as missing this poll
        ++missing;
        continue;
      }
      llvm::sort(files);
      for (const std::string &f : files) {
        if (stop || !budgetLeft())
          break;
        // by file identity: one directory under two spellings is read once
        llvm::sys::fs::UniqueID id;
        if (llvm::sys::fs::getUniqueID(f, id)) {
          ++report.syncSkipped;
          diag::warn("fuzz.sync-skip",
                     "a --fuzz-sync file was skipped (unreadable): " + f);
          continue;
        }
        if (!syncSeen.insert(id).second)
          continue;
        std::vector<CorpusEntryText> entry;
        std::string why;
        if (failed(readCorpusFile(f, entry, why))) {
          ++report.syncSkipped;
          diag::warn("fuzz.sync-skip", "a --fuzz-sync file was skipped (" +
                                           why +
                                           "); the fuzz.sync line counts them");
          SEA_LOG(logFuzz, 2).msg("sync-skip").kv("file", f).kv("why", why);
          continue;
        }
        std::map<Key, std::string> text;
        for (const Assignment &a : entry.front().assignments)
          text[{a.site, a.ctx, a.cell, a.fn}] = a.value;
        pickStrategy();
        if (failed(trial({}, &text, f, stop, error, /*imported=*/true)))
          return failure();
      }
    }
    report.syncDirsMissing = missing;
    return success();
  };
  bool stop = false;
  for (const CorpusEntryText &s : seeds) {
    if (stop || !budgetLeft())
      break;
    std::map<Key, std::string> text;
    for (const Assignment &a : s.assignments)
      text[{a.site, a.ctx, a.cell, a.fn}] = a.value;
    pickStrategy();
    if (failed(trial({}, &text, s.name, stop, error))) {
      error = s.name + ": " + error;
      return failure();
    }
    ++report.seedTrials;
    tick();
  }
  bool mcmc = options.strategy == FuzzStrategy::Mcmc;
  while (!stop && budgetLeft()) {
    pickStrategy();
    // mcmc: a chain step, or with a share below 1 sometimes a corpus trial
    bool step = mcmc && (options.mcmcShare >= 1 ||
                         (options.mcmcShare > 0 && chance(options.mcmcShare)));
    if (step) {
      if (failed(mcmcStep(stop, error)))
        return failure();
    } else if (failed(trial(nextEntry(), nullptr, "", stop, error))) {
      return failure();
    }
    tick();
    if (failed(sync(stop)))
      return failure();
  }
  report.seconds = elapsed();
  guidance.fillReport(report);
  if (report.mcmc.bestCost)
    report.mcmc.bestCost =
        guidance.mcmcCost(report.mcmc.bestFrontier, report.mcmc.bestDistance);
  report.corpusSize = corpus.size();
  if (covOs)
    writeCoverage(*covOs);
  SEA_LOG(logFuzz, 1)
      .msg("end")
      .kv("trials", report.trials)
      .kv("time", report.seconds)
      .kv("blocks", report.blocksHit)
      .kv("blocks-total", report.blocksTotal)
      .kv("corpus", report.corpusSize)
      .kv("failures",
          report.statusCount[static_cast<unsigned>(RunStatus::AssertFailed)] +
              report
                  .statusCount[static_cast<unsigned>(RunStatus::MemoryError)] +
              report
                  .statusCount[static_cast<unsigned>(RunStatus::LemmaViolated)])
      .kv("errors",
          report.statusCount[static_cast<unsigned>(RunStatus::Error)]);
  return report;
}

void Fuzzer::writeCoverage(llvm::raw_fd_ostream &os) {
  // sorted ids, so equal coverage gives equal files (the report's lists
  // are ascending)
  std::vector<std::pair<int64_t, unsigned>> es;
  for (unsigned id : report.coveredEdges)
    es.push_back({map.edges[id].from, map.edges[id].to});
  llvm::sort(es);
  os << "# sea-run --fuzz coverage: program=@" << program.getSymName()
     << " trials=" << report.trials << "\n";
  os << "totals: blocks-total=" << report.blocksTotal
     << " assumes-total=" << report.assumesTotal
     << " paths-capped=" << (report.pathsCapped ? 1 : 0) << "\n";
  for (unsigned b : report.coveredBlocks)
    os << "block: " << b << "\n";
  for (auto [from, to] : es)
    os << "edge: " << from << " " << to << "\n";
  for (unsigned a : report.coveredAssumes)
    os << "assume: " << a << "\n";
  for (uint64_t p : report.pathHashes)
    os << "path: " << llvm::format_hex(p, 18) << "\n";
  os << "frontier: deepest=" << report.frontierDeepest
     << " sum=" << report.frontierSum << "\n";
  for (auto [id, g] : llvm::enumerate(report.gates)) {
    os << "gate: " << id << " op=" << g.op->getName() << " passed=" << g.passed
       << " blocked=" << g.blocked;
    if (options.cmpCoverage)
      os << " distance="
         << (g.bestDistance ? std::to_string(*g.bestDistance) : "-");
    if (options.strategy == FuzzStrategy::Mcmc)
      os << " mcmc-moves=" << g.mcmcMoves
         << " mcmc-improved=" << g.mcmcImproved;
    os << "\n";
  }
  if (!options.cmpCoverage)
    return;
  for (auto [id, c] : llvm::enumerate(report.cmps)) {
    os << "cmp: " << id << " pred=" << stringifyICmpPredicate(map.cmps[id].pred)
       << " role=" << stringifyCmpRole(c.role) << " counts=";
    for (unsigned k = 0; k < kCmpBuckets; ++k)
      os << (k ? "," : "") << c.counts[k];
    std::string at = formatLoc(c.op->getLoc());
    os << " at=" << (at.empty() ? "-" : at) << "\n";
  }
}

/// The checks of the seeds before any trial: a saved run of another
/// program, applied by site number, is named (a warning); the rows of
/// sea.uf functions name a declaration and fit its types.
static LogicalResult checkSeeds(ProgramOp program,
                                llvm::ArrayRef<CorpusEntryText> seeds,
                                std::string &error) {
  if (!seeds.empty()) {
    SiteNames names = SiteNames::of(program);
    for (const CorpusEntryText &s : seeds)
      checkInputCallees(names, s);
  }
  for (const CorpusEntryText &s : seeds)
    for (const Assignment &a : s.assignments) {
      std::string kind;
      if (!a.fn.empty() && failed(ufRowWidth(program, a, error, &kind))) {
        error = s.name + ": " + error +
                (kind == "interp.input-fn" ? "" : " (" + kind + ")");
        return failure();
      }
    }
  return success();
}

FailureOr<FuzzReport> fuzz(ProgramOp program,
                           llvm::ArrayRef<CorpusEntryText> seeds,
                           const FuzzOptions &options, std::string &error) {
  if (failed(checkSeeds(program, seeds, error)))
    return failure();
  FailureOr<FuzzMap> map = FuzzMap::of(program, error);
  if (failed(map))
    return failure();
  Fuzzer f(program, std::move(*map), options);
  return f.run(seeds, error);
}

/// fuzzWith and fuzzUnreplayed: the strategies on `executor`.
static FailureOr<FuzzReport> fuzzOn(ProgramOp program, FuzzExecutor &executor,
                                    llvm::ArrayRef<CorpusEntryText> seeds,
                                    const FuzzOptions &options, bool replays,
                                    std::string &error) {
  // what only the interpreter path serves (docs/design/FuzzGuidance.md,
  // section 8), then the executor's own refusals, before any trial
  auto refuse = [&](const std::string &why) {
    error = "fuzz.executor-refused: " + why;
    return failure();
  };
  Operation *root = program->getParentOfType<ModuleOp>();
  if (Operation *imp = imp::findSeaImpOp(root ? root : program.getOperation()))
    return refuse("the module has seaimp ops (" +
                  imp->getName().getStringRef().str() +
                  "), which have no run-time semantics: lower them first "
                  "(sea-lower-seaimp)");
  if (options.deferMemoryErrors)
    return refuse("deferred memory errors are interpreter-only (sea-run "
                  "--defer-memory-errors)");
  if (!options.reachTargets.empty())
    return refuse("reach targets are interpreter-only (sea-run "
                  "--reach-targets)");
  if (failed(checkSeeds(program, seeds, error)))
    return failure();
  FailureOr<FuzzMap> map = FuzzMap::of(program, error);
  if (failed(map))
    return failure();
  Fuzzer f(program, std::move(*map), options, &executor, replays);
  std::string why;
  if (failed(executor.prepare(program, f.fuzzMap(),
                              Fuzzer::semanticsOf(options), why)))
    return refuse("executor " + executor.name().str() + ": " + why);
  return f.run(seeds, error);
}

FailureOr<FuzzReport> fuzzWith(ProgramOp program, FuzzExecutor &executor,
                               llvm::ArrayRef<CorpusEntryText> seeds,
                               const FuzzOptions &options, std::string &error) {
  return fuzzOn(program, executor, seeds, options, /*replays=*/true, error);
}

#ifdef SEA_FUZZ_UNREPLAYED
// Test-only (FuzzRunner.h): compiled into sea-fuzz-executor-test, never
// into the library.
FailureOr<FuzzReport> fuzzUnreplayed(ProgramOp program, FuzzExecutor &executor,
                                     llvm::ArrayRef<CorpusEntryText> seeds,
                                     const FuzzOptions &options,
                                     std::string &error) {
  return fuzzOn(program, executor, seeds, options, /*replays=*/false, error);
}
#endif

//===----------------------------------------------------------------------===//
// The interpreter as an executor
//===----------------------------------------------------------------------===//

FuzzExecutor::~FuzzExecutor() = default;

FuzzInterpreter::FuzzInterpreter(ProgramOp program, bool deferMemoryErrors)
    : program(program) {
  runOptions.deferMemoryErrors = deferMemoryErrors;
  runOptions.prints = false;
}

LogicalResult FuzzInterpreter::prepare(ProgramOp p, const FuzzMap &,
                                       const FuzzSemantics &semantics,
                                       std::string &error) {
  if (p != program) {
    error = "the interpreter executor was made for program @" +
            program.getSymName().str();
    return failure();
  }
  runOptions.maxSteps = semantics.maxSteps;
  runOptions.addr0IsNull = semantics.addr0IsNull;
  runOptions.memhavocNullNoop = semantics.memhavocNullNoop;
  runOptions.facts = programFactsOf(program);
  return success();
}

FuzzTrialEnd FuzzInterpreter::run(FuzzInputs &inputs, FuzzTrace &trace) {
  FuzzNondetSource source(inputs);
  return endOf(runOn(source, trace), trace.map());
}

FuzzTrialEnd FuzzInterpreter::endOf(const RunResult &r, const FuzzMap &map) {
  FuzzTrialEnd end;
  end.status = r.status;
  end.at = r.at;
  end.steps = r.steps;
  end.message = r.message;
  if (r.status == RunStatus::AssumeBlocked && r.at) {
    end.gate = map.gateId(r.at);
    if (LLVM_UNLIKELY(!end.gate))
      llvm::reportFatalInternalError(
          "fuzz-map.postcondition: a run blocked at a gate the fuzz map "
          "lacks");
  }
  return end;
}

//===----------------------------------------------------------------------===//
// Serve mode
//===----------------------------------------------------------------------===//

class FuzzServerImpl {
public:
  FuzzServerImpl(ProgramOp program, FuzzMap map, const FuzzOptions &options)
      : options(options), fuzzer(program, std::move(map), this->options),
        rng(options.seed), inputs(FuzzInputs::Impl::make(
                               [this](const Key &, unsigned w, const Entry &) {
                                 return freshValue(w);
                               })),
        source(inputs) {
    source.givenOrigin = "input";
    for (const FuzzMap::Site &s : fuzzer.fuzzMap().sites)
      sites[s.site.site] = s.site;
  }

  FailureOr<ServeResult> run(const ServeRequest &req, std::string &error);

  FuzzOptions options;
  Fuzzer fuzzer;

private:
  std::optional<APInt> freshValue(unsigned w) {
    switch (missing) {
    case InputSource::Missing::Error:
      return std::nullopt;
    case InputSource::Missing::Zero:
      return APInt::getZero(w);
    case InputSource::Missing::Random: {
      llvm::SmallVector<uint64_t> words((w + 63) / 64);
      for (uint64_t &x : words)
        x = (*random)();
      return APInt(w, words);
    }
    }
    llvm_unreachable("unknown missing-input policy");
  }

  std::mt19937_64 rng;
  /// the trial's inputs, and the interpreter's source over them
  FuzzInputs inputs;
  FuzzNondetSource source;
  InputSource::Missing missing = InputSource::Missing::Error;
  std::mt19937_64 *random = &rng; // this run's stream
  std::map<uint64_t, InputSite> sites;
};

FailureOr<ServeResult> FuzzServerImpl::run(const ServeRequest &req,
                                           std::string &error) {
  // check the whole request before running: a bad one changes no coverage
  Entry preset;
  for (const Assignment &a : req.inputs) {
    if (!a.fn.empty()) {
      std::string kind;
      FailureOr<unsigned> w = ufRowWidth(fuzzer.programOp(), a, error, &kind);
      if (failed(w)) {
        if (kind != "interp.input-fn")
          error += " (" + kind + ")";
        return failure();
      }
      FailureOr<APInt> v = parseBitVector(a.value, *w);
      if (failed(v)) {
        error = "'" + formatAssignment(a) + "': not an i" + std::to_string(*w) +
                " value";
        return failure();
      }
      preset[{0, "", a.cell, a.fn}] = *v;
      continue;
    }
    auto it = sites.find(a.site);
    if (it == sites.end()) {
      error = "'" + formatAssignment(a) + "': the program has no input site " +
              std::to_string(a.site);
      return failure();
    }
    const InputSite &s = it->second;
    if (s.memory == a.cell.empty()) {
      error = "'" + formatAssignment(a) + "': site " + std::to_string(a.site) +
              (s.memory ? " is a memory: give <site>@<addr>=<value>"
                        : " is a value: give <site>=<value>");
      return failure();
    }
    FailureOr<APInt> v = parseBitVector(a.value, s.width);
    if (failed(v)) {
      error = "'" + formatAssignment(a) + "': not an i" +
              std::to_string(s.width) + " value";
      return failure();
    }
    preset[{a.site, a.ctx, a.cell}] = *v;
  }
  missing = req.missing;
  source.freshOrigin =
      missing == InputSource::Missing::Zero ? "zero" : "random";
  std::mt19937_64 own(req.seed.value_or(0));
  random = req.seed ? &own : &rng;
  source.reset(std::move(preset), nullptr);
  ServeResult out;
  out.run = fuzzer.runOn(source);
  random = &rng;
  out.input = Fuzzer::assignmentsOf(source.impl().used);
  const FuzzMap &map = fuzzer.fuzzMap();
  FuzzTrialFeedback fb;
  if (failed(fuzzer.absorb(out.run, fb, error)))
    return failure();
  out.newBlocks = std::move(fb.newBlocks);
  for (unsigned e : fb.newEdges)
    out.newEdges.push_back({map.edges[e].from, map.edges[e].to});
  out.newAssumes = std::move(fb.newAssumes);
  out.blocked = fb.gate;
  return out;
}

FuzzServer::FuzzServer(std::unique_ptr<FuzzServerImpl> impl)
    : impl(std::move(impl)) {}

FailureOr<std::unique_ptr<FuzzServer>>
FuzzServer::create(ProgramOp program, const FuzzOptions &options,
                   std::string &error) {
  FailureOr<FuzzMap> map = FuzzMap::of(program, error);
  if (failed(map))
    return failure();
  return std::unique_ptr<FuzzServer>(new FuzzServer(
      std::make_unique<FuzzServerImpl>(program, std::move(*map), options)));
}

FuzzServer::~FuzzServer() = default;

FailureOr<ServeResult> FuzzServer::run(const ServeRequest &request,
                                       std::string &error) {
  return impl->run(request, error);
}

ServeCoverage FuzzServer::coverage() const { return impl->fuzzer.coverage(); }

} // namespace sea
