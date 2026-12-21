// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- Interpreter.cpp - concrete interpreter for sea programs --*- C++ -*-===//

#include "sea/Interp/Interpreter.h"
#include "sea/Dialect/Sea/FloatingPoint.h"
#include "sea/Dialect/Sea/FpOps.h"
#include "sea/Dialect/Sea/Semantics.h"
#include "sea/Dialect/Sea/ShadowMemory.h"
#include "sea/Dialect/Sea/Uf.h"
#include "sea/Interp/FuzzTrace.h"
#include "sea/Interp/ParseInput.h"
#include "sea/Support/Diag.h"
#include "sea/Transforms/Passes.h"

#include "mlir/IR/Matchers.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringExtras.h"

#include <map>
#include <memory>
#include <set>

using namespace mlir;
using llvm::APInt;

namespace sea {

NondetSource::~NondetSource() = default;

std::optional<APInt> NondetSource::peekCell(Operation *, SiteCtx, const APInt &,
                                            StringRef, unsigned,
                                            std::string &) {
  return std::nullopt;
}

FailureOr<std::optional<APInt>> NondetSource::ufValue(Operation *,
                                                      ArrayRef<APInt>,
                                                      std::string &,
                                                      std::string &) {
  return std::optional<APInt>();
}

std::optional<std::string> NondetSource::ufRow(StringRef, StringRef) {
  return std::nullopt;
}

std::optional<std::string> InputSource::ufRow(StringRef fn, StringRef args) {
  if (auto it = ufRows.find({fn.str(), args.str()}); it != ufRows.end())
    return it->second;
  return std::nullopt;
}

std::string ufArgsKey(ArrayRef<APInt> args) {
  std::string k;
  for (const APInt &a : args)
    k += (k.empty() ? "" : ",") + llvm::toString(a, 10, /*Signed=*/false);
  return k;
}

LogicalResult checkFpMathRow(Operation *op, const APInt &x, const APInt &y,
                             StringRef row, std::string &error) {
  FpBoundCheck c = checkFpBound(op, x, y);
  if (c.within)
    return success();
  Type t = op->getResult(0).getType();
  auto hex = [](const APInt &v) {
    return "0x" + llvm::toString(v, 16, /*Signed=*/false);
  };
  std::string why;
  if (isFpMathSpecialInput(op, x))
    why = "its argument " + floatValueText(t, x) +
          " is a special input, whose value is the reference";
  else if (c.steps)
    why = "it is " + std::to_string(*c.steps) + " steps from the reference";
  else
    why = "it is a NaN or of the other sign than the reference";
  error = "input '" + row.str() + "' is outside the declared bound of " +
          op->getName().getStringRef().str() + " (ulp " +
          std::to_string(*fpUlpOf(op)) + "): " + why + " " + hex(c.ref) + " (" +
          floatValueText(t, c.ref) + ")";
  return failure();
}

namespace {
/// The function (sea::ufNameOf, one per function) and the argument bits.
std::pair<std::string, std::string> ufKey(Operation *op, ArrayRef<APInt> args) {
  return {ufNameOf(op), ufArgsKey(args)};
}
} // namespace

void InputSource::useUfTable(ArrayRef<UfRead> reads) {
  ufTable = true;
  for (const UfRead &u : reads)
    ufValues.emplace(ufKey(u.op, u.args), u.value);
}

FailureOr<std::optional<APInt>> InputSource::ufValue(Operation *op,
                                                     ArrayRef<APInt> args,
                                                     std::string &origin,
                                                     std::string &error) {
  if (!ufTable && isFpMathUf(op)) {
    // sea-run, a math op the VC abstracts (FpMath.md, 6.2): an op without
    // ulp is computed (its only value is the reference; sea-run refuses a
    // row of it, interp.fp-exact); a bounded op takes its input row,
    // checked against the bound, else under --missing=random a value drawn
    // within the bound, else the reference (computed)
    if (!fpUlpOf(op) || args.size() != 1)
      return std::optional<APInt>();
    auto key = ufKey(op, args);
    if (auto it = ufRows.find(key); it != ufRows.end()) {
      unsigned width = op->getResult(0).getType().getIntOrFloatBitWidth();
      FailureOr<APInt> v = parseBitVector(it->second, width);
      std::string bad;
      if (failed(v) ||
          failed(checkFpMathRow(
              op, args[0], *v,
              "fn." + key.first + "@" + key.second + "=" + it->second, bad))) {
        error = failed(v) ? "input 'fn." + key.first + "@" + key.second + "=" +
                                it->second + "' is not an i" +
                                std::to_string(width) + " value"
                          : bad + " (interp.fp-bound)";
        return failure();
      }
      origin = "input";
      return std::optional<APInt>(*v);
    }
    if (missing != Missing::Random || isFpMathSpecialInput(op, args[0]))
      return std::optional<APInt>();
    origin = "random";
    return std::optional<APInt>(fpMathDrawWithin(op, args[0], rng()));
  }
  if (!ufTable) {
    // sea-run: a sea.uf call takes its input row, else the missing-input
    // policy's value; another op is computed
    if (!ufCallee(op))
      return std::optional<APInt>();
    unsigned width = op->getResult(0).getType().getIntOrFloatBitWidth();
    auto key = ufKey(op, args);
    std::string what = "fn." + key.first + "@" + key.second;
    if (auto it = ufRows.find(key); it != ufRows.end()) {
      FailureOr<APInt> v = parseBitVector(it->second, width);
      if (failed(v)) {
        error = "input '" + what + "=" + it->second + "' is not an i" +
                std::to_string(width) + " value";
        return failure();
      }
      origin = "input";
      return std::optional<APInt>(*v);
    }
    FailureOr<APInt> v = missingValue(width, what, origin, error);
    if (failed(v)) {
      error += " (the value of the sea.uf function @" + key.first +
               " at these arguments: give " + what +
               "=<value>, or --missing=zero|random)";
      return failure();
    }
    return std::optional<APInt>(*v);
  }
  if (ufNameOf(op).empty() || args.empty())
    return std::optional<APInt>();
  auto it = ufValues.find(ufKey(op, args));
  if (it == ufValues.end()) {
    origin = "default";
    return std::optional<APInt>(
        APInt::getZero(op->getResult(0).getType().getIntOrFloatBitWidth()));
  }
  origin = "model";
  return std::optional<APInt>(it->second);
}

/// The key of a cell in InputSource's map: the address in unsigned
/// decimal, or <object>+<offset>.
static std::string cellKeyOf(const APInt &addr, StringRef object) {
  std::string key = llvm::toString(addr, 10, /*Signed=*/false);
  if (!object.empty())
    key = (object + "+" + key).str();
  return key;
}

const std::string *InputSource::cellText(uint64_t site, SiteCtx ctx,
                                         const std::string &key) const {
  if (auto it = cells.find({site, ctxText(ctx), key}); it != cells.end())
    return &it->second;
  if (auto it = cells.find({site, "", key}); it != cells.end())
    return &it->second;
  return nullptr;
}

std::optional<APInt> InputSource::peekCell(Operation *siteOp, SiteCtx ctx,
                                           const APInt &addr, StringRef object,
                                           unsigned cellWidth,
                                           std::string &origin) {
  if (const std::string *t =
          cellText(memSiteOf(siteOp), ctx, cellKeyOf(addr, object))) {
    FailureOr<APInt> v = parseBitVector(*t, cellWidth);
    if (failed(v))
      return std::nullopt;
    origin = "input";
    return *v;
  }
  // a random value would change the draws of the run: none
  if (missing == Missing::Zero) {
    origin = "zero";
    return APInt::getZero(cellWidth);
  }
  return std::nullopt;
}

FailureOr<APInt> parseBitVector(StringRef text, unsigned width) {
  bool negative = text.consume_front("-");
  unsigned radix = 10;
  if (text.consume_front("0x") || text.consume_front("0X"))
    radix = 16;
  if (text.empty())
    return failure();
  APInt mag;
  if (text.getAsInteger(radix, mag))
    return failure();
  // getAsInteger sizes `mag` to its digits; drop leading zero bits.
  unsigned active = std::max(1u, mag.getActiveBits());
  mag = mag.zextOrTrunc(active);
  if (!negative) {
    if (active > width)
      return failure();
    return mag.zext(width);
  }
  // -m fits in w bits iff m <= 2^(w-1).
  APInt m = mag.zext(std::max(active, width) + 1);
  APInt limit = APInt::getOneBitSet(m.getBitWidth(), width - 1);
  if (m.ugt(limit))
    return failure();
  return (-m).trunc(width);
}

FailureOr<APInt> InputSource::missingValue(unsigned width,
                                           const std::string &what,
                                           std::string &origin,
                                           std::string &error) {
  switch (missing) {
  case Missing::Error:
    error = "no input for " + what;
    return failure();
  case Missing::Zero:
    origin = "zero";
    return APInt::getZero(width);
  case Missing::Random: {
    SmallVector<uint64_t> words((width + 63) / 64);
    for (uint64_t &w : words)
      w = rng();
    origin = "random";
    return APInt(width, words);
  }
  }
  llvm_unreachable("unknown missing-input policy");
}

FailureOr<APInt> NondetSource::get(StructNondetOp op, SiteCtx,
                                   std::string &origin, std::string &error) {
  error = "this nondet source has no values for sea.struct.nondet (site " +
          std::to_string(op.getSite()) + ")";
  return failure();
}

/// `site 7`, or `site 7 ctx [3,0]` in a non-empty context.
static std::string siteText(uint64_t site, SiteCtx ctx) {
  std::string s = "site " + std::to_string(site);
  if (!ctx.empty())
    s += " ctx " + ctxText(ctx);
  return s;
}

FailureOr<APInt> InputSource::bySite(uint64_t site, SiteCtx ctx, unsigned width,
                                     std::string &origin, std::string &error,
                                     Type floatType) {
  auto it = inputs.find({site, ctxText(ctx)});
  if (it == inputs.end())
    it = inputs.find({site, ""});
  if (it != inputs.end()) {
    FailureOr<APInt> v = parseBitVector(it->second, width);
    if (failed(v)) {
      error = "input '" + it->second + "' for " + siteText(site, ctx) +
              " is not an i" + std::to_string(width) + " value";
      // a float site takes its bits (docs/design/FloatingPoint.md, 5.1)
      if (floatType) {
        std::string t;
        llvm::raw_string_ostream os(t);
        floatType.print(os);
        error += " (the bits of its " + t + ", e.g. 0x3fc00000 for f32 1.5)";
      }
      return failure();
    }
    origin = "input";
    return v;
  }
  return missingValue(width, "nondet " + siteText(site, ctx), origin, error);
}

FailureOr<APInt> InputSource::get(NondetOp op, SiteCtx ctx, std::string &origin,
                                  std::string &error) {
  Type t = op.getType();
  return bySite(op.getSite(), ctx, t.getIntOrFloatBitWidth(), origin, error,
                isSeaFloat(t) ? t : Type());
}

FailureOr<APInt> InputSource::get(StructNondetOp op, SiteCtx ctx,
                                  std::string &origin, std::string &error) {
  return bySite(op.getSite(), ctx, op.getBitsWidth(), origin, error);
}

uint64_t memSiteOf(Operation *op) {
  if (auto mn = dyn_cast<MemNondetOp>(op))
    return mn.getSite();
  return cast<MemHavocOp>(op).getSite();
}

FailureOr<APInt> InputSource::getCell(Operation *siteOp, SiteCtx ctx,
                                      const APInt &addr, StringRef object,
                                      unsigned cellWidth, std::string &origin,
                                      std::string &error) {
  uint64_t site = memSiteOf(siteOp);
  // Cell inputs are keyed by the address as unsigned decimal, or by
  // <object>+<offset> for abstract memories.
  std::string key = cellKeyOf(addr, object);
  std::string what = "cell " + key + " of memory " + siteText(site, ctx);
  if (const std::string *t = cellText(site, ctx, key)) {
    FailureOr<APInt> v = parseBitVector(*t, cellWidth);
    if (failed(v)) {
      error = "input '" + *t + "' for " + what + " is not an i" +
              std::to_string(cellWidth) + " value";
      return failure();
    }
    origin = "input";
    return v;
  }
  return missingValue(cellWidth, what, origin, error);
}

// The prefix of the messages of the access checks of an abstract program
// (null, out of bounds, freed).
static constexpr const char *kMemorySafety = "memory access ";

bool isMemorySafetyKind(RunErrorKind kind) {
  switch (kind) {
  case RunErrorKind::NullAccess:
  case RunErrorKind::OutOfBounds:
  case RunErrorKind::UseAfterFree:
  case RunErrorKind::DoubleFree:
  case RunErrorKind::BadFree:
    return true;
  case RunErrorKind::None:
  case RunErrorKind::Layout:
  case RunErrorKind::Limit:
    return false;
  }
  llvm_unreachable("unknown run error kind");
}

StringRef stringifyRunErrorKind(RunErrorKind kind) {
  switch (kind) {
  case RunErrorKind::None:
    return "none";
  case RunErrorKind::NullAccess:
    return "null";
  case RunErrorKind::OutOfBounds:
    return "out-of-bounds";
  case RunErrorKind::UseAfterFree:
    return "use-after-free";
  case RunErrorKind::DoubleFree:
    return "double-free";
  case RunErrorKind::BadFree:
    return "bad-free";
  case RunErrorKind::Layout:
    return "layout";
  case RunErrorKind::Limit:
    return "limit";
  }
  llvm_unreachable("unknown run error kind");
}

bool isMemorySafetyError(const RunResult &result) {
  return (result.status == RunStatus::Error ||
          result.status == RunStatus::MemoryError) &&
         isMemorySafetyKind(result.errorKind);
}

bool isOutOfObjectAccess(const RunResult &result) {
  return result.status == RunStatus::Error &&
         (result.errorKind == RunErrorKind::NullAccess ||
          result.errorKind == RunErrorKind::OutOfBounds ||
          result.errorKind == RunErrorKind::UseAfterFree);
}

StringRef stringifyRunStatus(RunStatus status) {
  switch (status) {
  case RunStatus::Halted:
    return "halted";
  case RunStatus::AssertFailed:
    return "assert-failed";
  case RunStatus::AssumeBlocked:
    return "assume-blocked";
  case RunStatus::StepLimit:
    return "step-limit";
  case RunStatus::MemoryError:
    return "memory-error";
  case RunStatus::LemmaViolated:
    return "lemma-violated";
  case RunStatus::Error:
    return "error";
  }
  llvm_unreachable("unknown run status");
}

std::optional<FileLineColLoc> fileLocOf(Location loc) {
  if (auto f = dyn_cast<FileLineColLoc>(loc))
    return f;
  SourcePositions p = positionsOf(loc);
  if (p.empty())
    return std::nullopt;
  return p.front();
}

Value prunedAssertCond(Operation &br) {
  Operation *prev = br.getPrevNode();
  while (prev && isPrintOp(prev))
    prev = prev->getPrevNode();
  auto as = dyn_cast_if_present<AssumeOp>(prev);
  auto x = as ? as.getCond().getDefiningOp<XorOp>() : XorOp();
  if (!x)
    return {};
  APInt k;
  if (matchPattern(x.getRhs(), m_ConstantInt(&k)) && k.isOne())
    return x.getLhs();
  if (matchPattern(x.getLhs(), m_ConstantInt(&k)) && k.isOne())
    return x.getRhs();
  return {};
}

std::optional<std::string> locNameOf(Location loc) {
  auto of = [](Location l) -> std::optional<std::string> {
    if (auto n = dyn_cast<NameLoc>(l)) {
      if (n.getName() != kMergedAssertLocName)
        return n.getName().str();
      return locNameOf(n.getChildLoc());
    }
    // an inlined body: the name is the callee's (the call site is where
    // it was inlined, not the assert)
    if (auto c = dyn_cast<CallSiteLoc>(l))
      return locNameOf(c.getCallee());
    return std::nullopt;
  };
  if (auto r = of(loc))
    return r;
  if (auto f = dyn_cast<FusedLoc>(loc))
    for (Location l : f.getLocations())
      if (auto r = of(l))
        return r;
  return std::nullopt;
}

/// Appends the file positions of `loc` to `out` (positionsOf).
static void collectPositions(Location loc, SourcePositions &out) {
  if (auto f = dyn_cast<FileLineColLoc>(loc)) {
    out.push_back(f);
  } else if (auto n = dyn_cast<NameLoc>(loc)) {
    collectPositions(n.getChildLoc(), out);
  } else if (auto c = dyn_cast<CallSiteLoc>(loc)) {
    collectPositions(c.getCallee(), out);
    collectPositions(c.getCaller(), out);
  } else if (auto fl = dyn_cast<FusedLoc>(loc)) {
    // the first element with a position (fileLocOf's)
    for (Location l : fl.getLocations()) {
      size_t before = out.size();
      collectPositions(l, out);
      if (out.size() != before)
        return;
    }
  } else if (auto o = dyn_cast<OpaqueLoc>(loc)) {
    collectPositions(o.getFallbackLocation(), out);
  }
}

SourcePositions positionsOf(Location loc) {
  SourcePositions out;
  collectPositions(loc, out);
  return out;
}

SmallVector<FileLineColLoc> inlinedAtOf(Location loc) {
  SourcePositions p = positionsOf(loc);
  if (p.empty())
    return {};
  return SmallVector<FileLineColLoc>(p.begin() + 1, p.end());
}

std::string fileLocText(FileLineColLoc loc) {
  std::string t;
  llvm::raw_string_ostream os(t);
  printFileLoc(os, loc);
  return t;
}

void printInlinedAt(llvm::raw_ostream &os, ArrayRef<FileLineColLoc> callSites) {
  for (auto [i, c] : llvm::enumerate(callSites)) {
    os << (i ? "," : " inlined-at=");
    printFileLoc(os, c);
  }
}

void printPositions(llvm::raw_ostream &os, ArrayRef<FileLineColLoc> positions) {
  printFileLoc(os, positions.front());
  printInlinedAt(os, positions.drop_front());
}

std::string jsonCallSites(ArrayRef<FileLineColLoc> callSites) {
  std::vector<std::string> xs;
  for (FileLineColLoc c : callSites)
    xs.push_back(fileLocText(c));
  return out::jstrs(xs);
}

std::string formatLoc(Location loc, StringRef nameKey) {
  SourcePositions p = positionsOf(loc);
  std::optional<std::string> name = locNameOf(loc);
  if (p.empty() && !name)
    return "";
  std::string t;
  llvm::raw_string_ostream os(t);
  if (!p.empty())
    printPositions(os, p);
  else
    os << "-";
  if (name)
    os << " " << nameKey << "=" << *name;
  return t;
}

void addLocFields(out::Record &rec, StringRef key, Location loc) {
  SourcePositions p = positionsOf(loc);
  if (!p.empty())
    rec.str(key, fileLocText(p.front()));
  if (p.size() > 1)
    rec.set((key + "_inlined").str(), jsonCallSites(ArrayRef(p).drop_front()));
  if (std::optional<std::string> name = locNameOf(loc))
    rec.str((key + "_name").str(), *name);
}

void addPathFields(out::Record &rec, ArrayRef<SourcePositions> branchPath) {
  if (branchPath.empty())
    return;
  std::vector<std::string> path;
  std::string inlined = "[";
  bool anyInlined = false;
  for (auto [i, p] : llvm::enumerate(branchPath)) {
    path.push_back(fileLocText(p.front()));
    inlined += (i ? "," : "") + jsonCallSites(ArrayRef(p).drop_front());
    anyInlined |= p.size() > 1;
  }
  rec.set("path", out::jstrs(path));
  if (anyInlined)
    rec.set("path_inlined", inlined + "]");
}

std::optional<Location> stopLocOf(const RunResult &result) {
  if (result.status == RunStatus::AssertFailed && result.assertLoc)
    return result.assertLoc;
  if (result.at)
    return result.at->getLoc();
  return std::nullopt;
}

std::optional<Location> reachedLocOf(const RunResult &result) {
  if (result.status != RunStatus::MemoryError || !result.reachedAt)
    return std::nullopt;
  if (result.reachedStatus == RunStatus::AssertFailed && result.assertLoc)
    return result.assertLoc;
  return result.reachedAt->getLoc();
}

void printFileLoc(llvm::raw_ostream &os, FileLineColLoc loc) {
  os << loc.getFilename().getValue() << ":" << loc.getLine() << ":"
     << loc.getColumn();
}

std::string boxAllFalseText(const RunResult &result) {
  if (!result.boxAllFalse)
    return "";
  std::string text;
  llvm::raw_string_ostream os(text);
  os << "(";
  llvm::interleaveComma(result.boxAllFalse->index, os,
                        [&](const APInt &k) { os << k.getZExtValue(); });
  os << ")";
  return text;
}

void printAssertContext(llvm::raw_ostream &os, StringRef prefix,
                        const RunResult &result) {
  if (std::string l = result.assertLoc ? formatLoc(*result.assertLoc) : "";
      !l.empty())
    os << prefix << "assert-op: " << l << "\n";
  if (!result.assertCtx.empty())
    os << prefix << "assert-ctx: " << ctxText(result.assertCtx) << "\n";
  if (const auto &f = result.boxAllFalse) {
    os << prefix << "box-all-false: index=" << boxAllFalseText(result);
    if (std::string l = formatLoc(f->op->getLoc()); !l.empty())
      os << " op=" << l;
    os << "\n";
  }
  if (result.branchPath.empty())
    return;
  os << prefix << "assert-path:";
  for (auto [i, p] : llvm::enumerate(result.branchPath)) {
    os << (i ? " <- " : " ");
    printPositions(os, p);
  }
  os << "\n";
}

namespace {
/// An abstract pointer: object 0 is null.
struct Ptr {
  unsigned obj = 0;
  APInt off;
  bool operator==(const Ptr &o) const { return obj == o.obj && off == o.off; }
};

/// The id of a set of broken ptr.index promises (Interpreter::poisonSets);
/// 0 is the empty set.
using PoisonId = uint16_t;

/// One leaf of a register value: bits, or a pointer (abstract level);
/// `poison`: its broken ptr.index promises (a struct's leaves carry their
/// own, as LLVM's aggregates do).
struct Leaf {
  APInt bits;
  std::optional<Ptr> ptr;
  PoisonId poison = 0;
};

/// An object: allocated (abstract level; name as in the segment map:
/// stack.<site>, global.<name>, ...) or placed (a sea.segment).
struct Object : ObjectInfo {
  bool heap = false;
};

/// Provenance of placed address bits (docs/design/Print.md): the bits are
/// bits [bit, bit + width) of an address derived from object `obj` (a whole
/// address: bit 0 and the address width).
struct Prov {
  unsigned obj;
  unsigned bit = 0;
};

/// A ptr.index whose promise a run broke (`what`: the part broken, a
/// static string of brokenPtrIndexPromise), and whether the pointer went
/// through memory to get where it is.
struct BrokenPromise {
  Operation *gep;
  StringRef what;
  bool viaMemory = false;
  auto key() const { return std::make_tuple(gep, what.data(), viaMemory); }
  bool operator<(const BrokenPromise &o) const { return key() < o.key(); }
  bool operator==(const BrokenPromise &o) const { return key() == o.key(); }
};

/// A cell's content: bits, or (abstract level) piece `piece` of a pointer
/// that spans several cells; `prov`: placed address bits; `poison`: the
/// broken ptr.index promises the stored value carried (docs/design/
/// PtrIndex.md section 6), read back by a load.
struct CellValue {
  APInt bits;
  std::optional<Ptr> ptr;
  uint16_t piece = 0; // < pointer width / cell width <= 64
  PoisonId poison = 0;
  std::optional<Prov> prov = std::nullopt;
};

/// The storage of one chain of memory versions, updated in place.
///
/// Cells written by the run (or read once from a source and cached) live in
/// `cells`, each stamped with the sequence number of the update that wrote
/// it. A memhavoc adds a layer instead of enumerating its range. A read takes
/// the newest of: the written cell, the havoc layers covering the address,
/// and the base memory. Concrete memories are keyed by the address; abstract
/// ones by (object << W) | offset.
struct Buffer {
  struct Cell {
    CellValue value;
    uint64_t seq;
    bool dflt = false; // read from a source that left it unconstrained
  };
  // the poison mark fits in what `piece` gave up: no cell grows
  static_assert(sizeof(CellValue) == 64 && sizeof(Cell) == 80,
                "a memory cell grew");
  struct Layer {
    Operation *siteOp; // the sea.memhavoc
    APInt start, len;  // keys
    uint64_t seq;
    SmallVector<int64_t, 4> ctx = {}; // the memhavoc's context
  };

  Value current;                   // the version that may be consumed next
  Operation *baseOp;               // the sea.mem.nondet (or sea.mem.const)
  SmallVector<int64_t, 4> baseCtx; // baseOp's context
  std::optional<APInt> fill; // the value of every base cell (sea.mem.const)
  unsigned cellWidth;
  unsigned units = 1; // index units per cell (k for k-byte words)
  MemLayout layout = MemLayout::exact;
  bool abstract = false;
  /// started at `sea.mem.const ... shadow`: its accesses are no program
  /// accesses (docs/design/ShadowMemories.md): no memory-safety check
  bool shadow = false;
  uint64_t seq = 0;
  llvm::DenseMap<APInt, Cell> cells;
  SmallVector<Layer> layers;
  /// unaligned layout: the start of every cell an access touched (a read,
  /// a write, a cell of a memhavoc), whatever gave its value (a written or
  /// cached cell, the fill of sea.mem.const, a havoc layer): the overlap
  /// check sees them all, so it does not depend on the order of accesses
  llvm::DenseSet<APInt> starts;
  /// Objects written by `tracked` updates (modification tracking).
  llvm::DenseSet<unsigned> modified;
};

class Interpreter {
public:
  Interpreter(ProgramOp program, NondetSource &nondets,
              const RunOptions &options)
      : program(program), nondets(nondets), options(options),
        trace(options.fuzzTrace) {
    Object null;
    null.name = "null";
    null.kind = "null";
    null.size = APInt(1, 0);
    objects.push_back(null); // object 0
    ProgramFacts facts =
        options.facts ? *options.facts : programFactsOf(program);
    wto = facts.wto;
    preparePrints(facts);
  }

  RunResult run();

private:
  /// RunOptions::fuzzTrace: the run entered block `to` from the block of
  /// map id `from` (-1: the entry); returns the id of `to`.
  int64_t traceEnter(int64_t from, Block *to) {
    const FuzzMap &m = trace->map();
    std::optional<unsigned> t = m.blockId(to), e;
    if (t)
      e = m.edgeId(from, *t);
    if (LLVM_UNLIKELY(!e))
      llvm::reportFatalInternalError(
          "fuzz-map.postcondition: a run took an edge the fuzz map lacks");
    trace->enter(*e);
    return *t;
  }

  RunResult &finish(RunStatus status, Operation *at, std::string message = {}) {
    result.status = status;
    result.at = at;
    result.message = std::move(message);
    result.objects.assign(objects.begin(), objects.end());
    // where in the source: the definition of the failing condition, else
    // the last located op before `at` (source locations first, see
    // isSourceLoc); and the recent branches
    result.failLoc = lastSourceLoc  ? lastSourceLoc
                     : lastNamedLoc ? lastNamedLoc
                                    : lastOpLoc;
    if (status == RunStatus::AssertFailed) {
      result.assertLoc = mergedAssertLoc ? *mergedAssertLoc : at->getLoc();
      result.assertOp = mergedAssertLoc ? mergedAssertOp : at;
      // the original assert's context under sea-merge-asserts: the run
      // left the loop on the way to the merged landing block
      if (mergedAssertLoc)
        result.assertCtx = mergedCtx;
      else
        result.assertCtx.assign(runCtx.begin(), runCtx.end());
      // an unrolled copy (loop-free, so no run context): the context
      // sea-unroll gave the assert, on it or on the branch
      // sea-merge-asserts made of it (kAssertCtxAttr)
      if (auto c = result.assertOp ? result.assertOp->getAttrOfType<ArrayAttr>(
                                         kAssertCtxAttr)
                                   : ArrayAttr())
        result.assertCtx = ctxEntries(c);
      Value cond;
      if (mergedAssertLoc)
        cond = mergedCond;
      else if (auto a = dyn_cast<AssertOp>(at))
        cond = a.getCond();
      if (Operation *def = failingConditionDef(cond))
        result.failLoc = def->getLoc();
    }
    // a program with source locations: the path lists only those (a
    // branch without one was resolved, or left out, by noteBranch)
    bool anySource = lastSourceLoc.has_value() ||
                     llvm::any_of(branchLocs, [](const SourcePositions &p) {
                       return isSourceLoc(p.front());
                     });
    for (const SourcePositions &f : llvm::reverse(branchLocs)) {
      if (result.branchPath.size() == RunResult::kBranchPathLength)
        break;
      if (anySource && !isSourceLoc(f.front()))
        continue;
      if (!llvm::is_contained(result.branchPath, f))
        result.branchPath.push_back(f);
    }
    if (status == RunStatus::Error)
      result.errorKind =
          errKind == RunErrorKind::None ? RunErrorKind::Limit : errKind;
    // Deferred violations (RunOptions::deferMemoryErrors): a run that
    // reaches the end or a failing assert past one is a finding, the first
    // violation. It is reported instead of the assert failure: the assert's
    // condition may depend on the substitute values, and the violation came
    // first (fix it, and the rerun shows the assert).
    if (result.deferredCount &&
        (status == RunStatus::Halted || status == RunStatus::AssertFailed)) {
      result.reachedAt = at;
      result.reachedStatus = status;
      result.status = RunStatus::MemoryError;
      result.at = result.deferredAt;
      result.message = result.deferredMessage;
      result.errorKind = result.deferredKind;
    }
    return result;
  }

  /// RunOptions::deferMemoryErrors and a memory-safety error (errKind, the
  /// message in `error`) at `op`: records it (the first one in full) and
  /// returns true; the caller goes on with the op's substitute effect.
  /// Otherwise returns false (the run stops).
  ///
  /// The assumption the classification rests on: past the first violation
  /// any behaviour is allowed (the abstract model leaves it open; its
  /// formal semantics is not settled). The substitutes pick one
  /// continuation, and only decide whether a later assume blocks the run.
  /// A finding means: the violation is reached on an exact prefix of the
  /// model, and some continuation reaches the end. Under that assumption a
  /// blocked run can hide a finding (another continuation might pass the
  /// assume), and a finding is never made up. A finding need not be a
  /// counterexample of a VC with array semantics past the violation: an
  /// out-of-bounds store is dropped here, while sea-vc's arrays read it
  /// back (store 7 out of bounds, load it, assume it is 0: a finding here,
  /// infeasible there). Fixed substitutes (0, null, no effect) keep runs
  /// deterministic, so a finding replays from its input.
  bool deferViolation(Operation &op, std::string &error) {
    if (!options.deferMemoryErrors || !isMemorySafetyKind(errKind))
      return false;
    if (!result.deferredCount++) {
      result.deferredAt = &op;
      result.deferredKind = errKind;
      result.deferredMessage = error;
    }
    errKind = RunErrorKind::None;
    error.clear();
    return true;
  }

  /// Fails (errKind, `error`) unless the range of `len` index units at
  /// `idx` lies in a live object (abstract pointers; nothing to check for
  /// an address or an empty range). The check of the cell keys (cells of
  /// `units` index units), for a whole update at once (deferMemoryErrors:
  /// an update with a violation does nothing). The message is key()'s,
  /// at the first cell out of bounds, as the per-cell loops of store,
  /// memset and memmove report it (memhavoc without the flag reports its
  /// last byte).
  LogicalResult checkRange(Value idx, const APInt &len, uint64_t units,
                           std::string &error);

  /// The op that computed the failing condition `cond` (false on the run):
  /// through a chain of sea.and, the first false conjunct's definition.
  /// None for a constant (an assert of false reached by a branch: the
  /// branch says where), a block argument, or a definition whose location
  /// has neither a file position nor a name.
  Operation *failingConditionDef(Value cond) {
    if (!cond)
      return nullptr;
    while (auto a = cond.getDefiningOp<AndOp>()) {
      Value next;
      for (Value v : {a.getLhs(), a.getRhs()})
        if (auto it = env.find(v); it != env.end() && it->second.isZero()) {
          next = v;
          break;
        }
      if (!next)
        break;
      cond = next;
    }
    Operation *def = cond.getDefiningOp();
    if (!def || isa<ConstOp>(def) ||
        (!fileLocOf(def->getLoc()) && !locNameOf(def->getLoc())))
      return nullptr;
    return def;
  }

  /// A location in the program's source, not one the MLIR parser gave an
  /// op without an explicit location (a position in the .mlir file itself).
  static bool isSourceLoc(FileLineColLoc f) {
    return !f.getFilename().getValue().ends_with(".mlir");
  }

  /// Records the location of an executed op (before the next one runs).
  /// The branches and constants sea-merge-asserts made of an assert are the
  /// assert, not the place it was reached from: skipped.
  void noteOp(Operation &op) {
    // print ops and covers change nothing: never a location of the run
    if (isPrintOp(&op) || isa<CoverOp>(op))
      return;
    if (auto n = dyn_cast<NameLoc>(op.getLoc());
        n && n.getName() == kMergedAssertLocName)
      return;
    std::optional<FileLineColLoc> f = fileLocOf(op.getLoc());
    if (!f || (mergedAssertFile && *f == *mergedAssertFile))
      return;
    lastOpLoc = op.getLoc();
    if (isSourceLoc(*f)) {
      lastSourceLoc = op.getLoc();
      lastSourceOp = &op;
    } else if (locNameOf(op.getLoc()))
      lastNamedLoc = op.getLoc();
  }

  /// Records an executed branch with a file location (consecutive repeats
  /// once; a bounded window, so a long loop does not grow it). A cond_br
  /// without a source location is recorded at decisionSourceOf's, if any.
  void noteBranch(Operation &op) {
    std::optional<FileLineColLoc> f = fileLocOf(op.getLoc());
    // a branch sea-merge-asserts put in an assert's place: the assert, not
    // a branch of the source; it stays the failing assert's location until
    // the run takes another branch
    // (the marker wraps the original assert's whole location, which may
    // be a name without a file position). The landing block's sea.br
    // follows the cond_br that chose it: the cond_br names the assert (a
    // landing block may serve several asserts once identical blocks are
    // merged). A cond_br taken on its true side is an assert that held:
    // nothing stays recorded, so that a later failure whose branch into
    // its landing block is a sea.br (an assert of constant false,
    // sea-merge-asserts) is named, not the held one.
    if (auto n = dyn_cast<NameLoc>(op.getLoc());
        n && n.getName() == kMergedAssertLocName) {
      if (auto cbr = dyn_cast<CondBrOp>(op);
          cbr && !env.lookup(cbr.getCondition()).isZero()) {
        mergedAssertLoc.reset();
        mergedAssertOp = nullptr;
        mergedAssertFile.reset();
        mergedCond = {};
        return;
      }
      if (isa<BrOp>(op) && mergedAssertLoc)
        return;
      mergedAssertLoc = n.getChildLoc();
      mergedAssertOp = &op;
      mergedCtx.assign(runCtx.begin(), runCtx.end());
      mergedAssertFile = f;
      // the original assert's condition, when the cond_br takes its
      // landing (false) side
      mergedCond = {};
      if (auto cbr = dyn_cast<CondBrOp>(op);
          cbr && env.lookup(cbr.getCondition()).isZero())
        mergedCond = cbr.getCondition();
      else if (isa<BrOp>(op))
        mergedCond = sea::prunedAssertCond(op);
      return;
    }
    mergedAssertLoc.reset();
    mergedAssertOp = nullptr;
    mergedAssertFile.reset();
    mergedCond = {};
    if (!f)
      return;
    SourcePositions p = positionsOf(op.getLoc());
    if (!isSourceLoc(p.front()))
      if (std::optional<SourcePositions> s = decisionSourceOf(op))
        p = std::move(*s);
    if (!branchLocs.empty() && branchLocs.back() == p)
      return;
    if (branchLocs.size() >= 256)
      branchLocs.erase(branchLocs.begin(), branchLocs.begin() + 128);
    branchLocs.push_back(std::move(p));
  }

  /// The source positions of a sea.cond_br without one of its own (a
  /// branch the exporter left unlocated, shown at a position in the .mlir
  /// file): its condition's definition, else the last op executed before
  /// it in its block, if either has a source location. None for an
  /// unconditional branch (it decides nothing).
  std::optional<SourcePositions> decisionSourceOf(Operation &op) {
    auto cbr = dyn_cast<CondBrOp>(op);
    if (!cbr)
      return std::nullopt;
    auto source = [](Operation *o) -> std::optional<SourcePositions> {
      SourcePositions p = positionsOf(o->getLoc());
      if (p.empty() || !isSourceLoc(p.front()))
        return std::nullopt;
      return p;
    };
    if (Operation *def = cbr.getCondition().getDefiningOp())
      if (auto p = source(def))
        return p;
    // lastSourceOp ran in this visit of the block: a block's ops run in
    // order, and noteOp has seen every op before the branch
    if (lastSourceOp && lastSourceOp->getBlock() == op.getBlock())
      return source(lastSourceOp);
    return std::nullopt;
  }

  SmallVector<APInt> valuesOf(ValueRange values) {
    SmallVector<APInt> out;
    for (Value v : values)
      out.push_back(env.lookup(v));
    return out;
  }

  void define(Value v, APInt value) {
    if (trackProv)
      prov.erase(v);
    env[v] = value;
    if (options.onValue)
      options.onValue(v, value);
  }

  /// The leaves of a register value (a struct's, flattened in field order;
  /// one for a scalar).
  SmallVector<Leaf> leavesOf(Value v) {
    if (isa<StructType>(v.getType()))
      return structs.lookup(v);
    if (isa<PtrType>(v.getType()))
      return {{APInt(), ptrs.lookup(v), poisonOf(v)}};
    return {{env.lookup(v), std::nullopt, poisonOf(v)}};
  }
  void defineLeaves(Value v, ArrayRef<Leaf> leaves) {
    if (isa<StructType>(v.getType())) {
      structs[v] = SmallVector<Leaf>(leaves);
      return;
    }
    if (isa<PtrType>(v.getType()))
      ptrs[v] = *leaves.front().ptr;
    else
      define(v, leaves.front().bits);
    setPoison(v, leaves.front().poison);
  }
  /// A select of pointers / structs (defined by defineLeaves): the
  /// condition's broken promises poison the result too (LLVM).
  void selectPoison(SelectOp sel) {
    PoisonId c = poisonOf(sel.getCondition());
    if (!c)
      return;
    Value r = sel.getResult();
    if (!isa<StructType>(r.getType())) {
      setPoison(r, unitePoison(c, poisonOf(r)));
      return;
    }
    for (Leaf &l : structs[r])
      l.poison = unitePoison(c, l.poison);
  }
  /// Executes struct.create / extract / insert.
  void execStruct(Operation &op);
  /// Evaluates a sea.box.all over its whole box (docs/design/BoxAll.md):
  /// defines its result; records the first false index
  /// (RunResult::boxAllFalse). On failure, `at` is the body op that
  /// stopped the run and the status says why (Error or StepLimit).
  LogicalResult execBoxAll(BoxAllOp box, std::string &error, Operation *&at,
                           RunStatus &status);
  /// One op of a sea.box.all or sea.box.set body (the ops their verifiers
  /// admit).
  LogicalResult execBodyOp(Operation &op, std::string &error);
  /// The value of a pure op, evalPureOp's; for an op that depends on the
  /// FP environment (docs/design/FloatingPoint.md, 6, 7.2) also the run's
  /// `fp.env:` line, the uses of the named assumptions it over-defines
  /// (fp-nan-bits: a NaN result; fp-to-int-in-range: a saturated
  /// conversion without `saturating`) and the warning
  /// interp.fp-to-int-saturated.
  std::optional<APInt> evalValue(Operation &op, ArrayRef<APInt> operands);
  /// The value of a pure op of a program or body: for a math op the VC may
  /// abstract (isFpMathUf) the source's value when it gives one
  /// (NondetSource::ufValue), else evalValue's; each such op recorded
  /// (RunResult::ufReads). Fails (with
  /// \p error) when the source fails; none when evalValue has none.
  FailureOr<std::optional<APInt>>
  valueOf(Operation &op, ArrayRef<APInt> operands, std::string &error);
  /// One op of a region body (sea.box.all, sea.box.set, sea.func): a
  /// sea.call, or execBodyOp. On failure as execBoxAll.
  LogicalResult execNestedOp(Operation &op, std::string &error, Operation *&at,
                             RunStatus &status);
  /// Evaluates a sea.call (docs/design/PureFunctions.md): the callee's body
  /// on the operands, one step per op; defines the results. No recursion
  /// (the verifier's), so a callee's arguments are bound by one active call
  /// at a time. On failure as execBoxAll.
  LogicalResult execCall(CallOp call, std::string &error, Operation *&at,
                         RunStatus &status);
  /// The body of each called sea.func, by call op (a symbol lookup once).
  llvm::DenseMap<Operation *, Block *> calleeBodies;
  /// the calls of sea.uf declarations met so far (no body to cache)
  llvm::DenseSet<Operation *> ufCalls;
  /// the run's table of sea.uf values: (function, ufArgsKey) -> value and
  /// origin; the source is asked once per key, so every call of one
  /// function at equal arguments gets one value (cleared per run)
  std::map<std::pair<std::string, std::string>, std::pair<APInt, std::string>>
      ufTableOfRun;
  /// the calls of definitions that replaced a sea.uf declaration
  llvm::DenseSet<Operation *> overriddenCalls;
  /// the (function, ufArgsKey) pairs checkFnRow has met
  std::set<std::pair<std::string, std::string>> fnRowsSeen;
  /// After a call of an overridden function (its results defined): the
  /// source's input row at its arguments, if any, recorded in
  /// RunResult::fnRows with the body's value; the first call per
  /// arguments only. Fails when the row is not a value of the result's
  /// type.
  LogicalResult checkFnRow(CallOp call, std::string &error, Operation *&at,
                           RunStatus &status);
  /// A call of a sea.uf declaration: its value from the source
  /// (NondetSource::ufValue; none: an error, the function has a model
  /// only), recorded as a UfRead.
  LogicalResult execUfCall(CallOp call, std::string &error, Operation *&at,
                           RunStatus &status);
  /// Evaluates a sea.apply (docs/design/Lemmas.md, "sea-run"): the
  /// lemma's requires on the operands (0: status AssertFailed at the
  /// apply), then its ensures (0: status LemmaViolated). The body is not
  /// run. On failure as execBoxAll.
  LogicalResult execApply(ApplyOp apply, std::string &error, Operation *&at,
                          RunStatus &status);
  /// execApply's check of \p lemma on \p args at \p site (an apply, or
  /// the application that triggers an axiom).
  LogicalResult checkLemmaAt(LemmaOp lemma, ValueRange args, Operation *site,
                             std::string &error, Operation *&at,
                             RunStatus &status);
  /// After an application of an uninterpreted function outside a lemma's
  /// formulas: each axiom marked `trigger` on that function checked at it,
  /// as an implicit sea.apply (docs/design/UninterpretedFunctions.md, 9.4;
  /// one round: not inside the formulas themselves).
  LogicalResult checkTriggers(Operation &op, std::string &error, Operation *&at,
                              RunStatus &status);
  /// \p v's value as a message shows it: a float as a float, else unsigned
  /// decimal.
  std::string valueText(Value v) {
    const APInt &x = env.lookup(v);
    return isSeaFloat(v.getType()) ? floatValueText(v.getType(), x)
                                   : llvm::toString(x, 10, /*Signed=*/false);
  }
  /// `f(a,b)=r` for the application \p app executed (values from the
  /// environment).
  std::string appText(const UfApplication &app) {
    std::string t = app.fn + "(";
    for (unsigned i = 0; i < app.op->getNumOperands(); ++i)
      t += (i ? "," : "") + valueText(app.op->getOperand(i));
    t += ")";
    if (app.op->getNumResults())
      t += "=" + valueText(app.op->getResult(0));
    return t;
  }
  /// Where an axiom is false, for a message: the application of an
  /// uninterpreted function \p site is, else the arguments of a sea.apply
  /// \p site; empty when neither is known.
  std::string axiomWhere(Operation *site, ValueRange args) {
    if (std::optional<UfApplication> a = ufApplication(site))
      return appText(*a);
    if (args.empty())
      return "";
    std::string t = "arguments (";
    for (size_t i = 0; i < args.size(); ++i)
      t += (i ? ", " : "") + valueText(args[i]);
    return t + ")";
  }
  /// The instance sea-lower-lemmas made (an assume named
  /// `apply.<A>.<k>.implication` at the application's location): its name
  /// and source, as the lowered program has no argument values to show.
  static std::string instanceWhere(AssumeOp assume) {
    std::string name;
    Location src = assume.getLoc();
    if (auto n = dyn_cast<NameLoc>(src)) {
      name = n.getName().str();
      src = n.getChildLoc();
      StringRef base = name;
      base.consume_back(".implication");
      name = base.str();
    }
    std::string t = "instance " + (name.empty() ? "of the axiom" : name);
    if (std::string l = formatLoc(src); !l.empty())
      t += " (" + l + ")";
    return t;
  }
  /// The message of a false axiom: the same for an axiom checked at an
  /// apply or a trigger, and for the instance the lowering made (\p note:
  /// where the values are, when the message has none).
  static std::string axiomViolatedText(StringRef name, const std::string &where,
                                       StringRef note = "") {
    return "axiom violated: @" + name.str() +
           ". Fix the axiom or drop it: its ensures does not hold" +
           (where.empty() ? "" : " at " + where) +
           " while its requires and when do, so the axiom is false for the "
           "function this run computes" +
           (note.empty() ? "" : "; " + note.str());
  }
  /// The trigger axioms of the module by function (built at the first
  /// application).
  std::optional<llvm::StringMap<SmallVector<LemmaOp, 1>>> triggerAxioms;
  /// >0 while a lemma's requires / ensures is evaluated.
  unsigned formulaDepth = 0;
  /// The value of a lemma's requires / ensures region on \p operands.
  FailureOr<APInt> evalLemmaFormula(Region &r, ValueRange operands,
                                    std::string &error, Operation *&at,
                                    RunStatus &status);
  /// Executes a sea.box.set (docs/design/BoxSet.md): the body once per
  /// written cell, t = 0 .. min(n, 2^(w-a)) - 1, cell addr + stride * t.
  /// A data memory checks the whole extent first, as memset (null, bounds,
  /// liveness; nothing when no cell is written); a shadow memory checks
  /// nothing. On failure as execBoxAll.
  LogicalResult execBoxSet(BoxSetOp op, std::string &error, Operation *&at,
                           RunStatus &status);

  /// The key of cell `k` of a range starting at index value `idx`, checked
  /// against its object for abstract memories.
  FailureOr<APInt> key(Value idx, uint64_t k, std::string &error,
                       uint64_t span = 1);
  /// The key of cell `k` from `idx` in a shadow memory: an abstract
  /// pointer's (object, offset) as key() makes it, without its checks (null,
  /// freed and out-of-object keys are keys; counted once per access in
  /// RunResult::shadowOutside); off + k is computed in w + 1 bits, as
  /// the VC's pair keys (docs/design/ShadowMemories.md), and a carry out
  /// of them is refused (a Limit error).
  FailureOr<APInt> shadowKey(Value idx, uint64_t k, std::string &error);
  /// The op whose shadow access was counted outside its object in this
  /// execution of it (reset per executed memory op).
  Operation *shadowOutsideOp = nullptr;
  /// The memory op being executed (execMem).
  Operation *memOp = nullptr;
  /// The key of the cell `k` units from `idx` in `b`, checked against the
  /// layout: whole cell in its object; aligned: the address (abstract: the
  /// offset, and the object's alignment) a multiple of the cell; unaligned:
  /// no other cell overlapping it (the matching-access condition).
  FailureOr<APInt> cellKey(Buffer &b, Value idx, uint64_t k,
                           std::string &error);
  /// The number of cells of a range op of `len` units; fails unless it is
  /// whole cells (word layouts) and within the interpreter's limit.
  FailureOr<uint64_t> rangeCells(Buffer &b, const APInt &len, StringRef what,
                                 std::string &error);
  /// Warns (interp.align-promise) if the access `op` at `idx` breaks its
  /// `align` promise (bytes): the address is not a multiple of it, or (before
  /// placement) its object is less aligned, so placement may break it.
  void checkAlign(Operation &op, Value idx, std::optional<uint64_t> align,
                  StringRef name = "align");
  /// The set of broken promises `v` carries (0: none).
  PoisonId poisonOf(Value v) const {
    return poison.empty() ? 0 : poison.lookup(v);
  }
  /// Binds `v` to the set `id` (0 erases it).
  void setPoison(Value v, PoisonId id) {
    if (id)
      poison[v] = id;
    else if (!poison.empty())
      poison.erase(v);
  }
  /// The interned set of `elems` (any order, repeats allowed); 0 if past
  /// RunOptions::maxPoisonSets (poisonOverflow).
  PoisonId internPoison(SmallVector<BrokenPromise, 2> elems);
  /// The stable order of broken promises, independent of addresses: the
  /// GEP's location text, then its position in the program, then the part
  /// broken (`what`), then viaMemory (direct first). Reports and any
  /// "first" choice use it.
  bool stableBefore(const BrokenPromise &a, const BrokenPromise &b);
  PoisonId unitePoison(PoisonId a, PoisonId b);
  /// The set `id` with every element marked as gone through memory.
  PoisonId viaMemory(PoisonId id);
  /// Sets the broken ptr.index promises `to` carries (`poison`): `gep`'s
  /// own, if set, and those of the values in `from` (a ptr.index's base
  /// and indices).
  void passPoison(Value to, ValueRange from, Operation *gep = nullptr,
                  StringRef what = {});
  /// LLVM poison for an op that just defined its scalar result: the union
  /// of its operands' broken promises (a select: its condition's and the
  /// picked operand's). Every value op, pointer ops included; not an
  /// allocation (a fresh object) or ptr.index (passPoison, with its own
  /// promise). Struct results carry marks in their leaves (execStruct; a
  /// pointer / struct select: selectPoison).
  void propagatePoison(Operation &op);
  /// Warns (interp.ptr-index-promise) for each broken promise the address
  /// `addr` of the access `op` carries: the promise is a fact only there.
  void checkPromise(Operation &op, Value addr);
  /// The object name and offset of a key (object empty for concrete).
  std::pair<std::string, APInt> splitKey(const Buffer &b, const APInt &key);

  /// Reads the cell at `key`; fails with a message in `error`.
  FailureOr<CellValue> read(Buffer &b, const APInt &key, std::string &error);
  void write(Buffer &b, const APInt &key, CellValue value) {
    b.cells[key] = {std::move(value), ++b.seq};
  }
  /// Cell `i` of value `v` (an integer, address or pointer), little-endian.
  CellValue cellOf(Value v, unsigned i, unsigned cellWidth) {
    if (isa<PtrType>(v.getType()))
      return {APInt::getZero(cellWidth), ptrs.lookup(v), uint16_t(i),
              poisonOf(v)};
    std::optional<Prov> p;
    if (trackProv)
      if (auto it = prov.find(v); it != prov.end())
        p = Prov{it->second.obj, it->second.bit + i * cellWidth};
    return {env.lookup(v).extractBits(cellWidth, i * cellWidth), std::nullopt,
            0, poisonOf(v), p};
  }

  /// Hands the buffer of version `from` over to version `to`. Fails unless
  /// `from` is the buffer's current version (each version is consumed at
  /// most once).
  FailureOr<Buffer *> consume(Value from, Value to, std::string &error);

  /// Executes a memory op; returns failure (with a message in `error`) if
  /// the run must stop.
  LogicalResult execMem(Operation &op, std::string &error);
  /// Executes an op of the abstract level (allocation, pointers).
  LogicalResult execPtr(Operation &op, std::string &error);
  /// Executes a sea.shadow.key of an abstract (`!sea.ptr`) base: the key
  /// (object, offset), as the abstract shadow cells are keyed (shadowKey).
  /// Refuses a base that is not the start of its object and an object id
  /// that does not fit the key's base bits. The program's ops and box
  /// bodies alike (a placed base is evalPureOp's).
  LogicalResult execShadowKey(ShadowKeyOp sk, std::string &error);

  /// Binds `dest`'s arguments to `operands` (a parallel copy).
  LogicalResult jump(Block *dest, ValueRange operands, std::string &error) {
    return bindArgs(dest->getArguments(), operands, error);
  }
  /// Binds `args` to `operands`, a parallel copy (a branch's edge; also the
  /// state arguments of a sea.loop head on sea.loop.next).
  LogicalResult bindArgs(ArrayRef<BlockArgument> args, ValueRange operands,
                         std::string &error);
  /// Control transfers of sea.loop (docs/design/PureLoops.md): enter the
  /// head with the initial state and the inputs (context c·[0]), the next
  /// iteration (c·[n+1]), and leave to exit successor j (context c, the
  /// inputs' buffers back to the outer versions). Each returns the block
  /// to run next, or null with `error` set.
  Block *enterLoop(LoopOp loop, std::string &error);
  Block *nextIteration(LoopNextOp next, std::string &error);
  Block *exitLoop(LoopExitOp exit, std::string &error);

  unsigned newObject(std::string name, APInt size, bool heap, uint64_t align,
                     StringRef kind, Operation *at) {
    Object o;
    o.name = std::move(name);
    o.size = std::move(size);
    o.heap = heap;
    o.align = align;
    o.kind = kind.str();
    if (at) {
      o.loc = fileLocOf(at->getLoc());
      o.inlinedAt = inlinedAtOf(at->getLoc());
      o.locName = locNameOf(at->getLoc()).value_or("");
      if (auto l = at->getAttrOfType<StringAttr>("label"))
        o.label = l.str();
    }
    objects.push_back(std::move(o));
    return objects.size() - 1;
  }

  //===- Counterexample prints (docs/design/Print.md) ---------------------===//

  /// Sets up names and provenance tracking for the program's prints.
  void preparePrints(const ProgramFacts &facts);
  //===- Contexts (docs/design/Unroll.md, "Nondet in a loop and replay") ===//
  //
  // A program with loops is run with the context of its blocks: the
  // iteration indices of the components of its WTO (sea/Analysis/Wto.h)
  // that contain the current block, outermost first. Each edge u -> v
  // updates it by sea-unroll's rule (Unroll.cpp), without the bound: drop
  // the indices of the components the edge exits, increment the last
  // index on a feedback edge (v heads a component containing u), append 0
  // per entered component. So a site executed in a loop gets the context
  // sea-unroll gives its copy, and the nondet sources are asked by (site,
  // context). A site op of an unrolled copy carries its context (`ctx
  // [3, 0]`) and is in no loop; one with both is refused.

  /// the program's WTO when it has a loop (ProgramFacts::wto)
  std::shared_ptr<const Wto> wto;
  /// the context of the current block (empty without a loop)
  SmallVector<int64_t, 4> runCtx;
  /// Applies the edge rule of u -> v to runCtx.
  void stepCtx(Block *u, Block *v);
  /// The context `op` (a site op) executes in: its own (`ctx [...]`) or
  /// the run's; fails (with `error`) when it has both.
  LogicalResult siteCtxOf(Operation *op, SmallVectorImpl<int64_t> &ctx,
                          std::string &error);
  /// Called once an op's results are defined: binds their names, reports
  /// pointers (RunOptions::onPointer).
  void afterValue(Value v);
  /// Propagates provenance through a pure op that just defined its result.
  void propagateProv(Operation &op, ArrayRef<APInt> operands);
  /// Executes a print op (never fails).
  void execPrint(Operation &op);
  /// The token of a pointer / address value; adds the objects it refers to.
  /// `f`, if given, gets the structured fields of the token (jsonl).
  std::string pointerText(Value v, SmallVectorImpl<unsigned> &refs);
  std::string ptrText(const Ptr &p, SmallVectorImpl<unsigned> &refs,
                      out::Fields *f = nullptr);
  std::string addrText(const APInt &bits, std::optional<Prov> p,
                       SmallVectorImpl<unsigned> &refs,
                       out::Fields *f = nullptr);
  /// The rendering of a leaf of type `t`.
  std::string leafText(Type t, const Leaf &leaf, std::optional<Prov> p,
                       StringRef fmt, SmallVectorImpl<unsigned> &refs,
                       out::Fields *f = nullptr);
  /// One `<name> = <value>` line of a print: its parts and fields.
  struct ValueLine {
    std::string name, value;
    out::Fields fields;
  };
  /// Lines `<tag> = <value>` (one per leaf of a struct) for `v`.
  void valueLines(StringRef tag, Value v, PrintOp print,
                  SmallVectorImpl<ValueLine> &out,
                  SmallVectorImpl<unsigned> &refs);
  void execPrintMem(PrintMemOp op);
  /// A cell's value as a read would see it, without reading the source
  /// (peekCell): none if unknown.
  std::optional<CellValue> peekCell(Buffer &b, const APInt &key, bool &dflt);
  /// One byte of memory for a print: abstract (`obj`, `off`) or placed
  /// (`off` the address; obj ignored).
  struct PeekedByte {
    DumpByte byte;
    std::optional<Ptr> ptr; // abstract pointer piece: pointer byte ptrByte
    unsigned ptrByte = 0;
    std::optional<Prov> prov; // placed address bits: prov.bit is the bit
  };
  PeekedByte peekByte(Buffer &b, unsigned obj, const APInt &off);
  /// Emits a line (and the object records it needs first).
  /// `name`: the left side (PrintRecord::name); `text` the whole line.
  void emitLine(std::string name, std::string text, ArrayRef<unsigned> refs,
                Operation *op, out::Fields fields = {}, std::string jkind = {});
  void emit(PrintRecord::Kind kind, std::string text, Operation *op,
            std::string name = {}, out::Fields fields = {},
            std::string jkind = {});
  /// The most recent definition of `name` on the executed path.
  Value lookupName(StringRef name) { return named.lookup(name); }

  ProgramOp program;
  NondetSource &nondets;
  const RunOptions &options;
  /// RunOptions::fuzzTrace (null: none)
  FuzzTrace *trace;
  RunResult result;
  /// Recent executed branches with a file location, oldest first.
  SmallVector<SourcePositions> branchLocs;
  /// The file location of the last executed op before the current one
  /// (noteOp), and the last such source location.
  std::optional<Location> lastOpLoc, lastSourceLoc;
  /// The op of lastSourceLoc.
  Operation *lastSourceOp = nullptr;
  /// The last such location with a name (NameLoc) but only a .mlir position.
  std::optional<Location> lastNamedLoc;
  Operation *prevOp = nullptr;
  /// The original assert of the last branch taken, if sea-merge-asserts
  /// made it (see noteBranch).
  std::optional<Location> mergedAssertLoc;
  /// The branch it came from.
  Operation *mergedAssertOp = nullptr;
  /// The run context at that branch.
  SmallVector<int64_t, 4> mergedCtx;
  /// Its file location, if any.
  std::optional<FileLineColLoc> mergedAssertFile;
  /// Its condition, when the run took the branch to the merged assert's
  /// failing side.
  Value mergedCond;
  /// The kind of the error being reported (set where it is found).
  RunErrorKind errKind = RunErrorKind::None;
  llvm::DenseMap<Value, APInt> env;
  llvm::DenseMap<Value, Ptr> ptrs;
  llvm::DenseMap<Value, SmallVector<Leaf>> structs;
  llvm::DenseMap<Value, std::shared_ptr<Buffer>> mems;
  std::vector<Object> objects;
  llvm::StringMap<unsigned> namedObjects; // globals and functions
  std::map<std::pair<Operation *, std::string>, unsigned> allocCount;

  // prints
  bool trackProv = false; // a placed program: address provenance
  llvm::DenseMap<Value, Prov> prov;
  /// docs/design/PtrIndex.md, "Where the promise is a fact": a broken
  /// no-wrap promise is poison in LLVM, UB only when the pointer is the
  /// address of an access. A value's entry is the set of flagged
  /// sea.ptr.index ops whose promise this run broke and whose poison
  /// reaches the value, with the part broken: LLVM poison through every
  /// value op (propagatePoison), block arguments, struct leaves
  /// (Leaf::poison) and memory (CellValue::poison: stores mark cells,
  /// loads take the union). The set is an id into `poisonSets`, interned
  /// (`poisonIds`) so that a cell carries it in 16 bits.
  llvm::DenseMap<Value, PoisonId> poison;
  /// Each set in a stable order (stableBefore), the order checkPromise
  /// reports them in; `poisonIds` keys the same sets in pointer order, for
  /// interning only (stable within a run).
  std::vector<SmallVector<BrokenPromise, 1>> poisonSets{1}; // 0: empty
  /// The GEPs' location text and program order (stableBefore), filled on
  /// first use.
  llvm::DenseMap<Operation *, std::string> poisonLocText;
  llvm::DenseMap<Operation *, unsigned> poisonOpOrder;
  std::map<SmallVector<BrokenPromise, 2>, PoisonId> poisonIds;
  llvm::DenseMap<uint32_t, PoisonId> poisonUnions, poisonViaMemory;
  /// More distinct sets than RunOptions::maxPoisonSets: the run stops
  /// (a Limit error), never drops a mark.
  bool poisonOverflow = false;
  llvm::DenseMap<Operation *, unsigned> segmentObject;
  /// The ops of RunResult::earlierVersionLoads, earlierVersionMemmoves and
  /// earlierVersionIsModified, as one set
  llvm::DenseSet<Operation *> earlierVersionSeen;
  llvm::DenseMap<Value, SmallVector<std::string, 2>> valueNames; // weak prints
  llvm::StringMap<Value> named; // name -> most recent definition
  SmallVector<std::string> scopes;
  llvm::DenseSet<unsigned> listedObjects;
  uint64_t printRecords = 0;
};
} // namespace

FailureOr<APInt> Interpreter::shadowKey(Value idx, uint64_t k,
                                        std::string &error) {
  if (auto kt = dyn_cast<KeyType>(idx.getType())) {
    // a pair key (sea.shadow.key): the step stays in the w + 1 offset bits.
    // A carry into the base bits is refused, not run: it would be (object +
    // 1, ...) here and concat(base + 1, ...) after placement, cells of no
    // object or of another one (docs/design/ShadowMemories.md, 3.1)
    const APInt &key = env.lookup(idx);
    unsigned w = kt.getWidth();
    unsigned m = std::max(w + 2, 66u);
    APInt end = key.trunc(w + 1).zext(m) + APInt(m, k);
    if (end.getActiveBits() > w + 1) {
      errKind = RunErrorKind::Limit;
      error = "shadow key step: offset " +
              llvm::toString(key.trunc(w + 1), 10, false) + " + " +
              std::to_string(k) + " carries out of the key's " +
              std::to_string(w + 1) + " offset bits into its base";
      return failure();
    }
    return key + APInt(key.getBitWidth(), k);
  }
  if (!isa<PtrType>(idx.getType()))
    return env.lookup(idx) + k;
  Ptr p = ptrs.lookup(idx);
  unsigned w = p.off.getBitWidth();
  // A carry out of the w + 1 bits is refused, as for a key's step above: it
  // would wrap to (object, 0 ...) and alias the object's first cells.
  unsigned wide = std::max(w + 2, 66u);
  APInt end = p.off.zext(wide) + APInt(wide, k);
  if (end.getActiveBits() > w + 1) {
    errKind = RunErrorKind::Limit;
    error = "shadow key step: offset " + llvm::toString(p.off, 10, false) +
            " + " + std::to_string(k) + " carries out of the pointer's " +
            std::to_string(w + 1) + " offset bits";
    return failure();
  }
  // off + k in w + 1 bits, as the VC's pair key's spare bit holds it (a
  // carry out of them was refused above)
  APInt off = p.off.zext(w + 1) + APInt(w + 1, k);
  const Object &o = objects[p.obj];
  unsigned m = std::max(w, o.size.getBitWidth());
  m = std::max(m, w + 1);
  bool outside = p.obj == 0 || !o.alive || off.zext(m).uge(o.size.zext(m));
  if (outside && memOp && shadowOutsideOp != memOp) {
    shadowOutsideOp = memOp;
    ++result.shadowOutside;
  }
  return (APInt(w + 33, p.obj) << (w + 1)) | off.zext(w + 33);
}

FailureOr<APInt> Interpreter::key(Value idx, uint64_t k, std::string &error,
                                  uint64_t span) {
  if (isa<KeyType>(idx.getType()))
    return shadowKey(idx, k, error); // a pair key of a data memory alike
  if (!isa<PtrType>(idx.getType()))
    return env.lookup(idx) + k;
  Ptr p = ptrs.lookup(idx);
  if (p.obj == 0) {
    errKind = RunErrorKind::NullAccess;
    error = std::string(kMemorySafety) + "through the null pointer";
    return failure();
  }
  const Object &o = objects[p.obj];
  if (!o.alive) {
    errKind = RunErrorKind::UseAfterFree;
    error = std::string(kMemorySafety) + "to " + o.name + " after it was freed";
    return failure();
  }
  APInt off = p.off + k;
  APInt last = off + (span - 1);
  if (off.uge(o.size.zextOrTrunc(off.getBitWidth())) ||
      last.uge(o.size.zextOrTrunc(off.getBitWidth())) || last.ult(off)) {
    errKind = RunErrorKind::OutOfBounds;
    error = std::string(kMemorySafety) + "out of bounds: offset " +
            llvm::toString(off, 10, false) + " in " + o.name + " of size " +
            llvm::toString(o.size, 10, false);
    return failure();
  }
  unsigned w = off.getBitWidth();
  return (APInt(w + 32, p.obj) << w) | off.zext(w + 32);
}

LogicalResult Interpreter::checkRange(Value idx, const APInt &len,
                                      uint64_t units, std::string &error) {
  if (!isa<PtrType>(idx.getType()) || len.isZero())
    return success();
  Ptr p = ptrs.lookup(idx);
  if (p.obj == 0) {
    errKind = RunErrorKind::NullAccess;
    error = std::string(kMemorySafety) + "through the null pointer";
    return failure();
  }
  const Object &o = objects[p.obj];
  if (!o.alive) {
    errKind = RunErrorKind::UseAfterFree;
    error = std::string(kMemorySafety) + "to " + o.name + " after it was freed";
    return failure();
  }
  // [off, off + len) within [0, size), without wrapping
  unsigned w =
      std::max({p.off.getBitWidth(), len.getBitWidth(), o.size.getBitWidth()}) +
      1;
  APInt off = p.off.zext(w), size = o.size.zext(w);
  if ((off + len.zext(w)).ugt(size)) {
    // the first cell not wholly inside: the start, or the cell that
    // crosses (or starts at) the end
    APInt bad = off;
    if (off.ult(size)) {
      APInt u(w, units);
      bad = off + (size - off).udiv(u) * u;
    }
    errKind = RunErrorKind::OutOfBounds;
    error = std::string(kMemorySafety) + "out of bounds: offset " +
            llvm::toString(bad.trunc(p.off.getBitWidth()), 10, false) + " in " +
            o.name + " of size " + llvm::toString(o.size, 10, false);
    return failure();
  }
  return success();
}

void Interpreter::checkAlign(Operation &op, Value idx,
                             std::optional<uint64_t> align, StringRef name) {
  if (!align || *align == 1)
    return;
  std::string broken;
  if (auto a = dyn_cast<AddrType>(idx.getType())) {
    APInt bits = env.lookup(idx).zext(a.getWidth() + 64) * a.getUnit();
    if (bits.urem(*align * 8) != 0)
      broken = "the address " + llvm::toString(env.lookup(idx), 10, false) +
               " is not a multiple of it";
  } else if (Ptr p = ptrs.lookup(idx); p.obj != 0) {
    const Object &o = objects[p.obj];
    if (o.align % *align != 0)
      broken = o.name + " is aligned to " + std::to_string(o.align) + " only";
    else if (p.off.urem(*align) != 0)
      broken = "offset " + llvm::toString(p.off, 10, false) + " in " + o.name +
               " is not a multiple of it";
  } // null: the access itself fails
  if (!broken.empty())
    diag::warn("interp.align-promise",
               op.getName().getStringRef() + " " + name + " " + Twine(*align) +
                   ": the promise is broken (" + broken + ")",
               op.getLoc());
}

PoisonId Interpreter::internPoison(SmallVector<BrokenPromise, 2> elems) {
  llvm::sort(elems);
  elems.erase(std::unique(elems.begin(), elems.end()), elems.end());
  if (elems.empty())
    return 0;
  if (auto it = poisonIds.find(elems); it != poisonIds.end())
    return it->second;
  // id 0 is the empty set; 16-bit ids
  if (poisonSets.size() - 1 >=
      std::min<uint64_t>(options.maxPoisonSets, UINT16_MAX)) {
    poisonOverflow = true;
    return 0;
  }
  PoisonId id = PoisonId(poisonSets.size());
  SmallVector<BrokenPromise, 1> stable(elems.begin(), elems.end());
  llvm::sort(stable, [&](const BrokenPromise &a, const BrokenPromise &b) {
    return stableBefore(a, b);
  });
  poisonSets.push_back(std::move(stable));
  poisonIds.emplace(std::move(elems), id);
  return id;
}

bool Interpreter::stableBefore(const BrokenPromise &a, const BrokenPromise &b) {
  auto locText = [&](Operation *op) -> const std::string & {
    auto [it, fresh] = poisonLocText.try_emplace(op);
    if (fresh) {
      llvm::raw_string_ostream os(it->second);
      os << op->getLoc();
    }
    return it->second;
  };
  auto order = [&](Operation *op) {
    if (poisonOpOrder.empty()) {
      unsigned n = 0;
      program.walk([&](Operation *o) { poisonOpOrder[o] = n++; });
    }
    return poisonOpOrder.lookup(op);
  };
  if (a.gep != b.gep) {
    const std::string &la = locText(a.gep), &lb = locText(b.gep);
    if (la != lb)
      return la < lb;
    return order(a.gep) < order(b.gep);
  }
  if (a.what != b.what)
    return a.what < b.what;
  return a.viaMemory < b.viaMemory;
}

PoisonId Interpreter::unitePoison(PoisonId a, PoisonId b) {
  if (!a || a == b)
    return b;
  if (!b)
    return a;
  uint32_t key = a < b ? (uint32_t(a) << 16 | b) : (uint32_t(b) << 16 | a);
  if (auto it = poisonUnions.find(key); it != poisonUnions.end())
    return it->second;
  SmallVector<BrokenPromise, 2> elems(poisonSets[a].begin(),
                                      poisonSets[a].end());
  elems.append(poisonSets[b].begin(), poisonSets[b].end());
  PoisonId id = internPoison(std::move(elems));
  if (id)
    poisonUnions[key] = id;
  return id;
}

PoisonId Interpreter::viaMemory(PoisonId id) {
  if (!id)
    return 0;
  if (auto it = poisonViaMemory.find(id); it != poisonViaMemory.end())
    return it->second;
  SmallVector<BrokenPromise, 2> elems(poisonSets[id].begin(),
                                      poisonSets[id].end());
  for (BrokenPromise &b : elems)
    b.viaMemory = true;
  PoisonId r = internPoison(std::move(elems));
  if (r)
    poisonViaMemory[id] = r;
  return r;
}

void Interpreter::passPoison(Value to, ValueRange from, Operation *gep,
                             StringRef what) {
  if (!gep && poison.empty())
    return; // nothing to pass on, no stale entry
  PoisonId id = gep ? internPoison({{gep, what}}) : 0;
  for (Value v : from)
    id = unitePoison(id, poisonOf(v));
  setPoison(to, id);
}

void Interpreter::propagatePoison(Operation &op) {
  if (poison.empty())
    return; // nothing to pass on, no stale entry
  if (op.getNumResults() != 1 ||
      isa<PtrIndexOp, AllocaOp, MallocOp, GlobalOp, FuncAddrOp>(op))
    return;
  Value r = op.getResult(0);
  if (isa<StructType, MemType>(r.getType()))
    return;
  PoisonId id = 0;
  if (auto sel = dyn_cast<SelectOp>(op)) {
    id = unitePoison(poisonOf(sel.getCondition()),
                     poisonOf(env.lookup(sel.getCondition()).isOne()
                                  ? sel.getTrueValue()
                                  : sel.getFalseValue()));
  } else {
    for (Value o : op.getOperands())
      id = unitePoison(id, poisonOf(o));
  }
  setPoison(r, id);
}

void Interpreter::checkPromise(Operation &op, Value addr) {
  PoisonId id = poisonOf(addr);
  if (!id)
    return;
  // poisonSets[id] is in the stable order (stableBefore): its first element
  // is the one RunResult::ptrIndexBroken names for the run's first such
  // access, as the first warning below
  if (!result.ptrIndexBroken) {
    const BrokenPromise &first = poisonSets[id].front();
    result.ptrIndexBrokenAt = first.gep;
    result.ptrIndexBrokenWhat = first.what.str();
    result.ptrIndexBrokenViaMemory = first.viaMemory;
    result.ptrIndexBrokenAccess = &op;
  }
  result.ptrIndexBroken += poisonSets[id].size();
  for (const BrokenPromise &b : poisonSets[id]) {
    std::string gep;
    llvm::raw_string_ostream os(gep);
    os << b.gep->getLoc();
    diag::warn("interp.ptr-index-promise",
               "sea.ptr.index at " + gep + " " + b.what +
                   ": the promise is broken (a poison pointer in LLVM), " +
                   (b.viaMemory ? "the pointer went through memory, " : "") +
                   "and this " + op.getName().getStringRef() +
                   " uses it as its address",
               op.getLoc());
  }
}

FailureOr<APInt> Interpreter::cellKey(Buffer &b, Value idx, uint64_t k,
                                      std::string &error) {
  FailureOr<APInt> at =
      b.shadow ? shadowKey(idx, k, error) : key(idx, k, error, b.units);
  // keyed: a cell per address, independent (no overlap to check)
  if (failed(at) || b.layout == MemLayout::exact ||
      b.layout == MemLayout::keyed)
    return at;
  auto [object, off] = splitKey(b, *at);
  if (b.layout == MemLayout::aligned) {
    if (off.urem(b.units) != 0) {
      errKind = RunErrorKind::Layout;
      error = "aligned " + std::to_string(b.units) +
              "-byte word layout: access at " +
              (object.empty() ? "" : object + "+") +
              llvm::toString(off, 10, false) + " is not word-aligned";
      return failure();
    }
    if (b.abstract) {
      const Object &o = objects[ptrs.lookup(idx).obj];
      if (o.align % b.units != 0) {
        errKind = RunErrorKind::Layout;
        error = "aligned " + std::to_string(b.units) +
                "-byte word layout: " + o.name + " is aligned to " +
                std::to_string(o.align) + " only";
        return failure();
      }
    }
    return at;
  }
  // unaligned: a cell overlapping this one, starting elsewhere, means two
  // accesses to these bytes do not match; every cell touched so far counts
  // (Buffer::starts), so the error does not depend on the order
  for (uint64_t d = 1; d < b.units; ++d)
    for (APInt other : {*at - d, *at + d})
      if (b.starts.count(other)) {
        auto [o2, off2] = splitKey(b, other);
        errKind = RunErrorKind::Layout;
        error = "unaligned word layout: the access at " +
                (object.empty() ? "" : object + "+") +
                llvm::toString(off, 10, false) + " overlaps the " +
                std::to_string(b.units) + "-byte cell at " +
                llvm::toString(off2, 10, false) + " (accesses do not match)";
        return failure();
      }
  b.starts.insert(*at);
  return at;
}

FailureOr<uint64_t> Interpreter::rangeCells(Buffer &b, const APInt &len,
                                            StringRef what,
                                            std::string &error) {
  if (len.urem(b.units) != 0) {
    errKind = RunErrorKind::Layout;
    error = (what + " of " + llvm::toString(len, 10, false) +
             " bytes is not whole " + std::to_string(b.units) + "-byte cells")
                .str();
    return failure();
  }
  APInt n = len.udiv(b.units);
  if (n.ugt(options.maxMemOpCells)) {
    errKind = RunErrorKind::Limit;
    error = (what + " of " + llvm::toString(n, 10, false) +
             " cells exceeds the interpreter limit")
                .str();
    return failure();
  }
  return n.getZExtValue();
}

std::pair<std::string, APInt> Interpreter::splitKey(const Buffer &b,
                                                    const APInt &key) {
  if (!b.abstract)
    return {"", key};
  unsigned w = key.getBitWidth() - 32;
  unsigned obj = key.lshr(w).getZExtValue();
  return {objects[obj].name, key.trunc(w)};
}

FailureOr<CellValue> Interpreter::read(Buffer &b, const APInt &addr,
                                       std::string &error) {
  auto it = b.cells.find(addr);
  uint64_t cellSeq = it == b.cells.end() ? 0 : it->second.seq;
  // The newest havoc layer covering `addr`, if newer than the written cell.
  const Buffer::Layer *layer = nullptr;
  for (const Buffer::Layer &l : llvm::reverse(b.layers))
    if (l.seq > cellSeq && (addr - l.start).ult(l.len)) {
      layer = &l;
      break;
    }
  if (!layer && it != b.cells.end())
    return it->second.value;

  if (!layer && b.fill)
    return CellValue{*b.fill, std::nullopt};
  Operation *siteOp = layer ? layer->siteOp : b.baseOp;
  ArrayRef<int64_t> ctx = layer ? ArrayRef(layer->ctx) : ArrayRef(b.baseCtx);
  auto [object, at] = splitKey(b, addr);
  std::string origin;
  FailureOr<APInt> v =
      nondets.getCell(siteOp, ctx, at, object, b.cellWidth, origin, error);
  if (failed(v))
    return failure();
  result.cellReads.push_back(
      {siteOp, object, at, *v, origin, SmallVector<int64_t, 4>(ctx)});
  // Cache with the stamp of what it came from, so newer writes still win.
  b.cells[addr] = {CellValue{*v, std::nullopt}, layer ? layer->seq : 0,
                   origin == "default"};
  return CellValue{*v, std::nullopt};
}

FailureOr<Buffer *> Interpreter::consume(Value from, Value to,
                                         std::string &error) {
  auto it = mems.find(from);
  assert(it != mems.end() && "memory version without a buffer");
  std::shared_ptr<Buffer> b = it->second;
  if (b->current != from) {
    error = "memory version consumed twice (not the current version of its "
            "chain); the interpreter executes memory in place";
    return failure();
  }
  b->current = to;
  mems[to] = b;
  return b.get();
}

LogicalResult Interpreter::execMem(Operation &op, std::string &error) {
  memOp = &op;
  shadowOutsideOp = nullptr; // one count per executed access
  if (isa<MemNondetOp, MemConstOp>(op)) {
    auto memTy = cast<MemType>(op.getResult(0).getType());
    auto b = std::make_shared<Buffer>();
    b->current = op.getResult(0);
    b->baseOp = &op;
    if (isa<MemNondetOp>(op) && failed(siteCtxOf(&op, b->baseCtx, error)))
      return failure();
    if (auto mc = dyn_cast<MemConstOp>(op))
      b->fill = env.lookup(mc.getValue());
    // a shadow root, constant or arbitrary: no program accesses
    b->shadow = isShadowRoot(&op);
    b->cellWidth = memTy.getCell().getWidth();
    b->units = memTy.getCellUnits();
    b->layout = memTy.getLayout();
    b->abstract = isa<PtrType>(memTy.getIndex());
    mems[op.getResult(0)] = b;
    return success();
  }
  if (auto ld = dyn_cast<LoadOp>(op)) {
    checkAlign(op, ld.getAddr(), ld.getAlign());
    checkPromise(op, ld.getAddr());
    Buffer &buf = *mems.lookup(ld.getMem());
    if (buf.current != ld.getMem() && earlierVersionSeen.insert(&op).second)
      result.earlierVersionLoads.push_back(&op);
    if (buf.current != ld.getMem() && options.warnEarlierVersion)
      diag::warn("interp.load-earlier-version",
                 "load of an earlier memory version: the in-place "
                 "interpreter reads the current contents (correct only if "
                 "the cell was not clobbered since, as Mem-SSA claims)",
                 op.getLoc());
    // The value spans n cells from the address, little-endian.
    unsigned width = bitWidthOf(ld.getType());
    unsigned n = width / buf.cellWidth;
    SmallVector<CellValue> cells;
    for (unsigned i = 0; i < n; ++i) {
      FailureOr<APInt> k = cellKey(buf, ld.getAddr(), i * buf.units, error);
      if (failed(k)) {
        if (!deferViolation(op, error))
          return failure();
        // the substitute: 0, or the null pointer
        setPoison(ld.getResult(), 0);
        if (isa<PtrType>(ld.getType()))
          ptrs[ld.getResult()] = Ptr{0, APInt(width, 0)};
        else
          define(ld.getResult(), APInt::getZero(width));
        return success();
      }
      FailureOr<CellValue> v = read(buf, *k, error);
      if (failed(v))
        return failure();
      cells.push_back(*v);
    }
    // the broken promises of the stored values, gone through memory: any
    // marked cell marks the whole value (a poison byte in LLVM)
    PoisonId loaded = 0;
    for (const CellValue &c : cells)
      if (LLVM_UNLIKELY(c.poison))
        loaded = unitePoison(loaded, c.poison);
    setPoison(ld.getResult(), viaMemory(loaded));
    if (isa<PtrType>(ld.getType())) {
      // addr0-is-null (RunOptions::addr0IsNull): all-zero integer bytes are
      // the null pointer
      if (options.addr0IsNull && llvm::all_of(cells, [](const CellValue &c) {
            return !c.ptr && c.bits.isZero();
          })) {
        ++result.addr0IsNullUses;
        ptrs[ld.getResult()] = Ptr{0, APInt::getZero(width)};
        return success();
      }
      for (unsigned i = 0; i < n; ++i)
        if (!cells[i].ptr || cells[i].piece != i ||
            !(*cells[i].ptr == *cells[0].ptr)) {
          error = "load of a pointer from cells that do not hold one whole "
                  "pointer";
          return failure();
        }
      ptrs[ld.getResult()] = *cells[0].ptr;
      return success();
    }
    SmallVector<APInt, 8> parts;
    bool nullBytes = false; // counted once per load
    for (unsigned i = 0; i < n; ++i) {
      if (cells[i].ptr) {
        // addr0-is-null: the bytes of the null pointer are 0
        if (options.addr0IsNull && cells[i].ptr->obj == 0 &&
            cells[i].ptr->off.isZero()) {
          nullBytes = true;
          parts.push_back(APInt::getZero(buf.cellWidth));
          continue;
        }
        error = "load of a pointer cell as an integer: pointers have no "
                "address before placement";
        return failure();
      }
      parts.push_back(cells[i].bits);
    }
    result.addr0IsNullUses += nullBytes;
    define(ld.getResult(), loadCells(parts));
    if (trackProv && cells[0].prov) {
      bool whole = true;
      for (unsigned i = 1; i < n; ++i)
        whole &= cells[i].prov && cells[i].prov->obj == cells[0].prov->obj &&
                 cells[i].prov->bit == cells[0].prov->bit + i * buf.cellWidth;
      if (whole)
        prov[ld.getResult()] = *cells[0].prov;
    }
    return success();
  }

  // the accesses of sea-check-ptr-index; a range of length 0 accesses
  // nothing
  if (auto st = dyn_cast<StoreOp>(op)) {
    checkAlign(op, st.getAddr(), st.getAlign());
    checkPromise(op, st.getAddr());
  } else if (auto ms = dyn_cast<MemSetOp>(op)) {
    checkAlign(op, ms.getAddr(), ms.getAlign());
    if (!env.lookup(ms.getLen()).isZero())
      checkPromise(op, ms.getAddr());
  } else if (auto mf = dyn_cast<MemFillOp>(op)) {
    checkPromise(op, mf.getAddr()); // at least one cell
  } else if (auto mv = dyn_cast<MemMoveOp>(op)) {
    checkAlign(op, mv.getAddr(), mv.getAlign());
    checkAlign(op, mv.getSrcAddr(), mv.getSrcAlign(), "src_align");
    if (!env.lookup(mv.getLen()).isZero()) {
      checkPromise(op, mv.getAddr());
      checkPromise(op, mv.getSrcAddr());
    }
  }

  if (auto im = dyn_cast<IsModifiedOp>(op)) {
    Buffer &buf = *mems.lookup(im.getMem());
    if (buf.current != im.getMem()) {
      if (earlierVersionSeen.insert(&op).second)
        result.earlierVersionIsModified.push_back(&op);
      if (options.warnEarlierVersion)
        diag::warn("interp.is-modified-earlier-version",
                   "is_modified of an earlier memory version: the in-place "
                   "interpreter reads the current modification set (correct "
                   "only if no tracked update wrote the object since, as "
                   "Mem-SSA claims)",
                   op.getLoc());
    }
    if (!buf.abstract) {
      error = "modification tracking on placed memory is not supported yet";
      return failure();
    }
    Ptr p = ptrs.lookup(im.getPtr());
    define(im.getResult(), APInt(1, buf.modified.contains(p.obj)));
    setPoison(im.getResult(), poisonOf(im.getPtr()));
    return success();
  }

  // Updates: in place only.
  if (!op.hasAttr("inplace")) {
    error = "memory update without inplace; the interpreter executes memory "
            "in place only";
    return failure();
  }
  Value mem = op.getOperand(0);
  // deferMemoryErrors: an update with a violation does nothing (checked
  // before the length limit: a violation is the program's, whatever the
  // length)
  // memhavoc(NULL, n), as after a failed allocation: a no-op under
  // RunOptions::memhavocNullNoop (an open semantics decision, counted and
  // warned), before any range check or limit. Only null itself: null + k
  // is an address computed from null, a different case, and stays an
  // error. A placed program havocs address 0, as the VC does.
  bool nullNoop = false;
  // Not in a shadow memory: null is a key like any other there.
  if (auto mh = dyn_cast<MemHavocOp>(op);
      mh && options.memhavocNullNoop && isa<PtrType>(mh.getAddr().getType()) &&
      !mems.lookup(mh.getMem())->shadow && !env.lookup(mh.getLen()).isZero()) {
    Ptr p = ptrs.lookup(mh.getAddr());
    nullNoop = p.obj == 0 && p.off.getBitWidth() && p.off.isZero();
  }
  bool skip = false;
  // a shadow update is no program access: nothing to defer (a memmove's
  // source is a shadow memory iff its destination is: sea-verify-shadow)
  if (options.deferMemoryErrors && !nullNoop && !mems.lookup(mem)->shadow) {
    LogicalResult inObject = success();
    if (auto st = dyn_cast<StoreOp>(op)) {
      Buffer &b = *mems.lookup(mem);
      unsigned units = bitWidthOf(st.getValue().getType()) / b.cellWidth;
      inObject = checkRange(st.getAddr(), APInt(64, uint64_t(units) * b.units),
                            b.units, error);
    } else if (auto ms = dyn_cast<MemSetOp>(op)) {
      inObject = checkRange(ms.getAddr(), env.lookup(ms.getLen()),
                            mems.lookup(mem)->units, error);
    } else if (auto mf = dyn_cast<MemFillOp>(op)) {
      Buffer &b = *mems.lookup(mem);
      inObject = checkRange(mf.getAddr(), APInt(64, mf.getNumCells() * b.units),
                            b.units, error);
    } else if (auto mv = dyn_cast<MemMoveOp>(op)) {
      inObject = checkRange(mv.getSrcAddr(), env.lookup(mv.getLen()),
                            mems.lookup(mv.getSrc())->units, error);
      if (succeeded(inObject))
        inObject = checkRange(mv.getAddr(), env.lookup(mv.getLen()),
                              mems.lookup(mem)->units, error);
    } else if (auto mh = dyn_cast<MemHavocOp>(op)) {
      inObject = checkRange(mh.getAddr(), env.lookup(mh.getLen()),
                            mems.lookup(mem)->units, error);
    }
    if (failed(inObject)) {
      if (!deferViolation(op, error))
        return failure();
      skip = true;
    }
  }
  // memmove reads its source before the destination is handed over (the
  // source may be the same version). A source that is an earlier version
  // reads the current contents, as a load of one does; a range of length 0
  // reads nothing.
  SmallVector<CellValue> moved;
  if (auto mv = dyn_cast<MemMoveOp>(op);
      mv && !skip && !env.lookup(mv.getLen()).isZero() &&
      mems.lookup(mv.getSrc())->current != mv.getSrc()) {
    if (earlierVersionSeen.insert(&op).second)
      result.earlierVersionMemmoves.push_back(&op);
    if (options.warnEarlierVersion)
      diag::warn("interp.memmove-earlier-version",
                 "memmove from an earlier memory version: the in-place "
                 "interpreter reads the current contents (correct only if "
                 "the source range was not clobbered since, as Mem-SSA "
                 "claims)",
                 op.getLoc());
  }
  if (auto mv = dyn_cast<MemMoveOp>(op); mv && !skip) {
    Buffer &src = *mems.lookup(mv.getSrc());
    FailureOr<uint64_t> n =
        rangeCells(src, env.lookup(mv.getLen()), "memmove", error);
    if (failed(n))
      return failure();
    for (uint64_t k = 0; k < *n; ++k) {
      FailureOr<APInt> from =
          cellKey(src, mv.getSrcAddr(), k * src.units, error);
      if (failed(from))
        return failure();
      FailureOr<CellValue> v = read(src, *from, error);
      if (failed(v))
        return failure();
      moved.push_back(*v);
    }
  }
  FailureOr<Buffer *> b = consume(mem, op.getResult(0), error);
  if (failed(b))
    return failure();
  Buffer &buf = **b;
  if (skip)
    return success(); // the new version is the old contents
  if (nullNoop) {
    ++result.memhavocNullNoopUses;
    diag::warn("interp.memhavoc-null-noop",
               "sea.memhavoc of the null pointer runs as a no-op (an open "
               "semantics decision; --memhavoc-null=error makes it a "
               "memory-safety error)",
               op.getLoc());
    return success(); // the new version is the old contents
  }

  // Modification tracking: a tracked update that writes at least one byte
  // marks its object.
  if (op.hasAttr("tracked") || isa<ResetModifiedOp>(op)) {
    if (!buf.abstract) {
      error = "modification tracking on placed memory is not supported yet";
      return failure();
    }
    unsigned obj = ptrs.lookup(op.getOperand(1)).obj;
    if (isa<ResetModifiedOp>(op)) {
      buf.modified.erase(obj);
      return success();
    }
    Value len; // none for a store or a fill: it always writes
    if (auto ms = dyn_cast<MemSetOp>(op))
      len = ms.getLen();
    else if (auto mv = dyn_cast<MemMoveOp>(op))
      len = mv.getLen();
    else if (auto mh = dyn_cast<MemHavocOp>(op))
      len = mh.getLen();
    if (!len || !env.lookup(len).isZero())
      buf.modified.insert(obj);
  }

  if (auto st = dyn_cast<StoreOp>(op)) {
    unsigned n = bitWidthOf(st.getValue().getType()) / buf.cellWidth;
    for (unsigned i = 0; i < n; ++i) {
      FailureOr<APInt> k = cellKey(buf, st.getAddr(), i * buf.units, error);
      if (failed(k))
        return failure();
      write(buf, *k, cellOf(st.getValue(), i, buf.cellWidth));
    }
    return success();
  }
  if (auto mf = dyn_cast<MemFillOp>(op)) {
    // cell k at addr + k cells (the verifier: the data's cells are the
    // memory's, and they fit the index space)
    if (mf.getNumCells() > options.maxMemOpCells) {
      errKind = RunErrorKind::Limit;
      error = "fill of " + std::to_string(mf.getNumCells()) +
              " cells exceeds the interpreter limit";
      return failure();
    }
    for (auto [k, cell] : llvm::enumerate(mf.getData().getValues<APInt>())) {
      FailureOr<APInt> at = cellKey(buf, mf.getAddr(), k * buf.units, error);
      if (failed(at))
        return failure();
      write(buf, *at, CellValue{cell, std::nullopt, 0});
    }
    return success();
  }
  if (auto ms = dyn_cast<MemSetOp>(op)) {
    FailureOr<uint64_t> n =
        rangeCells(buf, env.lookup(ms.getLen()), "memset", error);
    if (failed(n))
      return failure();
    // the value is one index unit; a word cell holds k copies of it
    APInt unit = env.lookup(ms.getValue());
    CellValue v{unit.getBitWidth() == buf.cellWidth
                    ? unit
                    : APInt::getSplat(buf.cellWidth, unit),
                std::nullopt, 0};
    for (uint64_t k = 0; k < *n; ++k) {
      FailureOr<APInt> at = cellKey(buf, ms.getAddr(), k * buf.units, error);
      if (failed(at))
        return failure();
      write(buf, *at, v);
    }
    return success();
  }
  if (auto mv = dyn_cast<MemMoveOp>(op)) {
    for (auto [k, v] : llvm::enumerate(moved)) {
      FailureOr<APInt> at = cellKey(buf, mv.getAddr(), k * buf.units, error);
      if (failed(at))
        return failure();
      write(buf, *at, v);
    }
    return success();
  }
  if (auto mh = dyn_cast<MemHavocOp>(op)) {
    APInt len = env.lookup(mh.getLen());
    // An empty range touches no cell (its start may be one past the end).
    if (len.isZero())
      return success();
    FailureOr<uint64_t> n = rangeCells(buf, len, "memhavoc", error);
    if (failed(n))
      return failure();
    // every cell of the range: an unaligned cell that overlaps the range's
    // edge is an overlap, not a cell havocked past the range
    for (uint64_t c = 0, e = buf.layout == MemLayout::unaligned ? *n : 1; c < e;
         ++c)
      if (failed(cellKey(buf, mh.getAddr(), c * buf.units, error)))
        return failure();
    FailureOr<APInt> start = buf.shadow ? shadowKey(mh.getAddr(), 0, error)
                                        : key(mh.getAddr(), 0, error);
    if (failed(start))
      return failure();
    if ((buf.abstract || isa<KeyType>(mh.getAddr().getType())) &&
        failed(buf.shadow
                   ? shadowKey(mh.getAddr(), len.getZExtValue() - 1, error)
                   : key(mh.getAddr(), len.getZExtValue() - 1, error)))
      return failure(); // the whole range must lie in the object (data)
    SmallVector<int64_t, 4> ctx;
    if (failed(siteCtxOf(&op, ctx, error)))
      return failure();
    buf.layers.push_back({&op, *start, len.zextOrTrunc(start->getBitWidth()),
                          ++buf.seq, std::move(ctx)});
    return success();
  }
  error = "unsupported memory op";
  return failure();
}

LogicalResult Interpreter::execPtr(Operation &op, std::string &error) {
  auto setPtr = [&](Ptr p) { ptrs[op.getResult(0)] = p; };
  auto ptrOf = [&](Value v) { return ptrs.lookup(v); };
  // Objects are named as in the segment map (sea-place-static): by the
  // site and its context (siteKey); an op executed again in the same
  // context (a loop the run tracks no context of: none) gets #n.
  auto siteName = [&](StringRef kind, uint64_t site) -> FailureOr<std::string> {
    SmallVector<int64_t, 4> ctx;
    if (failed(siteCtxOf(&op, ctx, error)))
      return failure();
    std::string name = (kind + "." + siteKey(site, ArrayRef(ctx))).str();
    unsigned n = ++allocCount[{&op, name}];
    if (n > 1)
      name += "#" + std::to_string(n);
    return name;
  };
  auto alloc = [&](StringRef kind, Value size, uint64_t site, bool heap,
                   uint64_t align) -> LogicalResult {
    FailureOr<std::string> name = siteName(kind, site);
    if (failed(name))
      return failure();
    unsigned w = bitWidthOf(op.getResult(0).getType());
    setPtr({newObject(*name, env.lookup(size), heap, align, kind, &op),
            APInt(w, 0)});
    return success();
  };
  auto named = [&](std::string name, uint64_t size, uint64_t align) {
    unsigned w = bitWidthOf(op.getResult(0).getType());
    auto [it, inserted] = namedObjects.try_emplace(name, 0);
    if (inserted)
      it->second = newObject(name, APInt(w, size), false, align,
                             StringRef(name).split('.').first, &op);
    else if (auto l = op.getAttrOfType<StringAttr>("label");
             l && objects[it->second].label.empty())
      objects[it->second].label = l.str();
    setPtr({it->second, APInt(w, 0)});
  };

  if (auto a = dyn_cast<AllocaOp>(op))
    return alloc("stack", a.getSize(), a.getSite(), false, a.getAlign());
  if (auto m = dyn_cast<MallocOp>(op))
    return alloc("heap", m.getSize(), m.getSite(), true, m.getAlign());
  if (auto pn = dyn_cast<PtrNondetOp>(op)) {
    // a fresh opaque object of size 0: no access of positive length
    // through it is in bounds
    FailureOr<std::string> name = siteName("nondet", pn.getSite());
    if (failed(name))
      return failure();
    unsigned w = bitWidthOf(pn.getType());
    setPtr(
        {newObject(*name, APInt(w, 0), false, 1, "nondet", &op), APInt(w, 0)});
    return success();
  }
  if (auto g = dyn_cast<GlobalOp>(op)) {
    named(("global." + g.getName()).str(), g.getSize(), g.getAlign());
    return success();
  }
  if (auto f = dyn_cast<FuncAddrOp>(op)) {
    named(("func." + f.getName()).str(), 0, 1);
    return success();
  }
  if (auto fr = dyn_cast<FreeOp>(op)) {
    Ptr p = ptrOf(fr.getPtr());
    if (p.obj == 0)
      return success(); // free(NULL) does nothing
    Object &o = objects[p.obj];
    if (!o.alive) {
      errKind = RunErrorKind::DoubleFree;
      error = "double free of " + o.name;
      return deferViolation(op, error) ? success() : failure();
    }
    if (!o.heap || !p.off.isZero()) {
      errKind = RunErrorKind::BadFree;
      error = "free of a pointer that is not the start of a heap object (" +
              o.name + ")";
      return deferViolation(op, error) ? success() : failure();
    }
    o.alive = false;
    return success();
  }
  if (auto pa = dyn_cast<PtrAddOp>(op)) {
    Ptr p = ptrOf(pa.getPtr());
    p.off = p.off + env.lookup(pa.getOffset());
    setPtr(p);
    return success();
  }
  if (auto pi = dyn_cast<PtrIndexOp>(op)) {
    // docs/design/PtrIndex.md: the value is modular; a broken promise makes
    // a poison pointer in LLVM, UB only when it is the address of an
    // access: remembered here, a warning at such an access
    // (checkPromise), never a stop
    SmallVector<APInt> idx = valuesOf(pi.getIndices());
    APInt off = ptrIndexOffset(pi, idx);
    std::optional<APInt> base;
    if (isa<AddrType>(pi.getBase().getType()))
      base = env.lookup(pi.getBase());
    // the base's and the indices' broken promises, and its own
    std::optional<StringRef> broken = brokenPtrIndexPromise(pi, base, idx);
    passPoison(pi.getResult(), pi->getOperands(), broken ? pi : nullptr,
               broken ? *broken : StringRef());
    if (base) {
      define(pi.getResult(), *base + off);
      if (trackProv)
        if (auto it = prov.find(pi.getBase()); it != prov.end())
          prov[pi.getResult()] = it->second;
      return success();
    }
    // an abstract pointer: the offset moves inside the object (P3 needs an
    // address: not checked before placement)
    Ptr p = ptrOf(pi.getBase());
    p.off = p.off + off;
    setPtr(p);
    return success();
  }
  if (auto pd = dyn_cast<PtrDiffOp>(op)) {
    Ptr a = ptrOf(pd.getLhs()), b = ptrOf(pd.getRhs());
    if (a.obj != b.obj) {
      error = "ptr.diff of pointers into different objects";
      return failure();
    }
    define(pd.getResult(), a.off - b.off);
    return success();
  }
  if (auto pc = dyn_cast<PtrCmpOp>(op)) {
    Ptr a = ptrOf(pc.getLhs()), b = ptrOf(pc.getRhs());
    ICmpPredicate pred = pc.getPredicate();
    bool r;
    if (pred == ICmpPredicate::eq || pred == ICmpPredicate::ne) {
      r = (a == b) == (pred == ICmpPredicate::eq);
    } else {
      if (a.obj != b.obj) {
        error = "ordered ptr.cmp of pointers into different objects";
        return failure();
      }
      // Same object. The VC compares addresses (ADDR(p) = base + offset
      // after placement); an abstract object has no base, so the semantics
      // table gets the addresses at a notional base 2^(w-2): offsets in
      // [-2^(w-2), 2^(w-2)) cross neither the unsigned (0) nor the signed
      // (2^(w-1)) boundary, as placement keeps objects off both. Inside the
      // object ([0, size]) every placement orders them the same way;
      // outside it the order depends on where the object is: warned.
      unsigned w = a.off.getBitWidth();
      APInt base = w >= 2 ? APInt::getOneBitSet(w, w - 2) : APInt(w, 0);
      if (a.obj != 0) {
        APInt size = objects[a.obj].size.zextOrTrunc(w);
        if (a.off.ugt(size) || b.off.ugt(size))
          diag::warn("interp.ptr-cmp-outside",
                     "ordered sea.ptr.cmp of a pointer outside its object: "
                     "the order of the addresses depends on the placement "
                     "(taken: no address wraps)",
                     op.getLoc());
      }
      r = evalPureOp(&op, {base + a.off, base + b.off})->isOne();
    }
    define(pc.getResult(), APInt(1, r));
    return success();
  }
  if (isa<PtrNullOp>(op)) {
    setPtr({0, APInt(bitWidthOf(op.getResult(0).getType()), 0)});
    return success();
  }
  if (auto pb = dyn_cast<PtrBaseOp>(op)) {
    Ptr p = ptrOf(pb.getPtr());
    setPtr({p.obj, APInt::getZero(p.off.getBitWidth())});
    return success();
  }
  if (auto pd = dyn_cast<PtrDereferenceableOp>(op)) {
    Ptr p = ptrOf(pd.getPtr());
    APInt len = env.lookup(pd.getLen());
    bool ok = false;
    if (p.obj != 0) {
      APInt size = objects[p.obj].size.zextOrTrunc(p.off.getBitWidth());
      ok = p.off.ule(size) && len.ule(size - p.off);
    }
    define(pd.getResult(), APInt(1, ok));
    return success();
  }
  if (auto ti = dyn_cast<PtrToIntOp>(op)) {
    // addr0-is-null: the address of the null pointer is 0
    Ptr p = ptrOf(ti.getPtr());
    if (options.addr0IsNull && p.obj == 0 && p.off.isZero()) {
      ++result.addr0IsNullUses;
      define(ti.getResult(),
             APInt::getZero(ti.getType().getIntOrFloatBitWidth()));
      return success();
    }
    error = "ptr.to_int: pointers have no address before placement";
    return failure();
  }
  if (auto fi = dyn_cast<PtrFromIntOp>(op)) {
    APInt v = env.lookup(fi.getValue());
    if (!v.isZero()) {
      error = "ptr.from_int of a non-zero value: pointers have no address "
              "before placement";
      return failure();
    }
    setPtr({0, APInt(v.getBitWidth(), 0)});
    return success();
  }
  error = "unsupported pointer op";
  return failure();
}

void Interpreter::execStruct(Operation &op) {
  if (auto c = dyn_cast<StructCreateOp>(op)) {
    SmallVector<Leaf> leaves;
    for (Value f : c.getFields())
      leaves.append(leavesOf(f));
    defineLeaves(c.getResult(), leaves);
    return;
  }
  auto leafRange = [](Value v) {
    return isa<StructType>(v.getType())
               ? cast<StructType>(v.getType()).getNumLeaves()
               : 1u;
  };
  if (auto e = dyn_cast<StructExtractOp>(op)) {
    SmallVector<Leaf> leaves = structs.lookup(e.getInput());
    unsigned at = e.getInput().getType().getLeafOffset(e.getIndex());
    defineLeaves(e.getResult(),
                 ArrayRef<Leaf>(leaves).slice(at, leafRange(e.getResult())));
    return;
  }
  auto ins = cast<StructInsertOp>(op);
  SmallVector<Leaf> leaves = structs.lookup(ins.getInput());
  unsigned at = ins.getInput().getType().getLeafOffset(ins.getIndex());
  SmallVector<Leaf> v = leavesOf(ins.getValue());
  for (unsigned i = 0; i < v.size(); ++i)
    leaves[at + i] = v[i];
  defineLeaves(ins.getResult(), leaves);
}

LogicalResult Interpreter::bindArgs(ArrayRef<BlockArgument> args,
                                    ValueRange operands, std::string &error) {
  // Parallel copy: every incoming value is read before any argument is bound
  // (an edge may pass the block's own arguments back, permuted).
  SmallVector<APInt> vals;
  SmallVector<std::shared_ptr<Buffer>> bufs;
  SmallVector<std::optional<Ptr>> inPtrs;
  SmallVector<std::optional<SmallVector<Leaf>>> inStructs;
  SmallVector<std::optional<Prov>> inProv;
  SmallVector<PoisonId> inPoison; // a phi passes poison on
  llvm::SmallPtrSet<Buffer *, 4> taken;
  for (Value from : operands) {
    Type t = from.getType();
    vals.push_back(isa<MemType, PtrType, StructType>(t) ? APInt()
                                                        : env.lookup(from));
    std::shared_ptr<Buffer> buf;
    if (isa<MemType>(t)) {
      auto it = mems.find(from);
      assert(it != mems.end() && "memory version without a buffer");
      buf = it->second;
      if (buf->current != from || !taken.insert(buf.get()).second) {
        error = "memory version consumed twice (not the current version of "
                "its chain); the interpreter executes memory in place";
        return failure();
      }
    }
    bufs.push_back(buf);
    std::optional<Ptr> ip;
    if (auto it = ptrs.find(from); it != ptrs.end())
      ip = it->second;
    inPtrs.push_back(ip);
    std::optional<SmallVector<Leaf>> is;
    if (auto it = structs.find(from); it != structs.end())
      is = it->second;
    inStructs.push_back(std::move(is));
    std::optional<Prov> pv;
    if (trackProv)
      if (auto it = prov.find(from); it != prov.end())
        pv = it->second;
    inProv.push_back(pv);
    inPoison.push_back(poisonOf(from));
  }
  for (auto [i, arg] : llvm::enumerate(args)) {
    if (isa<MemType>(arg.getType())) {
      bufs[i]->current = arg;
      mems[arg] = bufs[i];
      continue;
    }
    setPoison(arg, inPoison[i]); // a struct's marks are in its leaves
    if (isa<PtrType>(arg.getType())) {
      if (inPtrs[i])
        ptrs[arg] = *inPtrs[i];
      else
        ptrs.erase(arg);
      continue;
    }
    if (isa<StructType>(arg.getType())) {
      if (inStructs[i])
        structs[arg] = std::move(*inStructs[i]);
      else
        structs.erase(arg);
      continue;
    }
    define(arg, vals[i]); // erases the argument's provenance
    if (inProv[i])
      prov[arg] = *inProv[i];
  }
  for (BlockArgument arg : args)
    afterValue(arg);
  return success();
}

Block *Interpreter::enterLoop(LoopOp loop, std::string &error) {
  // A memory input is read in place: it must be the current version of
  // its chain and its buffer no state's, else the body would read updates
  // the semantics does not see (the verifier checks what it can
  // statically: no consumer of an input, no version both state and input).
  llvm::SmallPtrSet<Buffer *, 4> stateBufs;
  for (Value v : loop.getIterInit())
    if (isa<MemType>(v.getType()))
      stateBufs.insert(mems.lookup(v).get());
  for (Value v : loop.getIns()) {
    if (!isa<MemType>(v.getType()))
      continue;
    std::shared_ptr<Buffer> buf = mems.lookup(v);
    assert(buf && "memory version without a buffer");
    if (buf->current != v || stateBufs.contains(buf.get())) {
      error = "a memory input of sea.loop is an earlier version of a chain "
              "(or of the loop's state); the interpreter executes memory in "
              "place (interp.loop-input-version)";
      return nullptr;
    }
  }
  Block &head = loop.getHead();
  if (failed(bindArgs(loop.getStateArgs(), loop.getIterInit(), error)))
    return nullptr;
  for (auto [arg, v] : llvm::zip_equal(loop.getInArgs(), loop.getIns())) {
    if (isa<MemType>(v.getType())) {
      std::shared_ptr<Buffer> buf = mems.lookup(v);
      buf->current = arg;
      mems[arg] = buf;
      afterValue(arg);
      continue;
    }
    if (failed(bindArgs({arg}, ValueRange{v}, error)))
      return nullptr;
  }
  runCtx.push_back(0);
  return &head;
}

Block *Interpreter::nextIteration(LoopNextOp next, std::string &error) {
  auto loop = cast<LoopOp>(next->getParentOp());
  if (failed(bindArgs(loop.getStateArgs(), next.getValues(), error)))
    return nullptr;
  ++runCtx.back();
  return &loop.getHead();
}

Block *Interpreter::exitLoop(LoopExitOp exit, std::string &error) {
  auto loop = cast<LoopOp>(exit->getParentOp());
  Block *dest = loop.getExits()[exit.getExit()];
  if (failed(jump(dest, exit.getValues(), error)))
    return nullptr;
  for (auto [arg, v] : llvm::zip_equal(loop.getInArgs(), loop.getIns()))
    if (isa<MemType>(v.getType()))
      mems.lookup(arg)->current = v;
  runCtx.pop_back();
  // the edge sea.loop -> dest is an edge of the enclosing CFG
  if (wto && loop->getParentRegion() == &program.getBody())
    stepCtx(loop->getBlock(), dest);
  return dest;
}

LogicalResult Interpreter::execShadowKey(ShadowKeyOp sk, std::string &error) {
  unsigned w = sk.getResult().getType().getWidth();
  const Ptr &bp = ptrs.lookup(sk.getBase());
  unsigned obj = bp.obj;
  // the base must point to the start of its object (the op's contract;
  // sea-lower-shadow's base is sea.ptr.base): the abstract key has no room
  // for the base's offset, and the placed key concat(addr(base), offset)
  // would differ from it
  if (!bp.off.isZero()) {
    errKind = RunErrorKind::Limit;
    error = "sea.shadow.key: the base is not the start of an object "
            "(offset " +
            llvm::toString(bp.off, 10, false) + " in " + objects[obj].name +
            ")";
    return failure();
  }
  // the object id fills the key's w base bits: more objects than 2^w have
  // no key (an abstract run of a w-bit program)
  if (w < 32 && obj >> w) {
    errKind = RunErrorKind::Limit;
    error = "sea.shadow.key: object " + std::to_string(obj) +
            " has no key in " + std::to_string(w) + " base bits";
    return failure();
  }
  APInt k(2 * w + 1, obj);
  define(sk.getResult(),
         (k << (w + 1)) | env.lookup(sk.getOffset()).zext(2 * w + 1));
  return success();
}

LogicalResult Interpreter::execBodyOp(Operation &op, std::string &error) {
  if (isa<LoadOp, IsModifiedOp>(op))
    return execMem(op, error);
  // the key of an abstract base names its object, as outside a body (only
  // a sea.box.all body: a sea.box.set body has integer ops only)
  if (auto sk = dyn_cast<ShadowKeyOp>(op);
      sk && isa<PtrType>(sk.getBase().getType()))
    return execShadowKey(sk, error);
  if (isa<PtrAddOp, PtrIndexOp, PtrDiffOp, PtrCmpOp, PtrNullOp, PtrToIntOp,
          PtrFromIntOp, PtrBaseOp, PtrDereferenceableOp>(op)) {
    if (failed(execPtr(op, error)))
      return failure();
    propagatePoison(op);
    return success();
  }
  if (auto sel = dyn_cast<SelectOp>(op);
      sel && isa<PtrType, StructType>(sel.getType())) {
    bool c = env.lookup(sel.getCondition()).isOne();
    defineLeaves(sel.getResult(),
                 leavesOf(c ? sel.getTrueValue() : sel.getFalseValue()));
    selectPoison(sel);
    return success();
  }
  if (isa<StructCreateOp, StructExtractOp, StructInsertOp>(op)) {
    execStruct(op);
    return success();
  }
  SmallVector<APInt> operands = valuesOf(op.getOperands());
  FailureOr<std::optional<APInt>> fv = valueOf(op, operands, error);
  if (failed(fv))
    return failure();
  std::optional<APInt> v = *fv;
  if (std::optional<StringRef> broken = brokenWrapPromise(&op, operands))
    diag::warn("interp.wrap-promise",
               op.getName().getStringRef() + " " + *broken +
                   ": the promise is broken (the value wraps; run "
                   "sea-wrap-flags to assume or assert it)",
               op.getLoc());
  if (!v || op.getNumResults() != 1) {
    error = "unsupported op '" + op.getName().getStringRef().str() + "' in a " +
            op.getParentOp()->getName().getStringRef().str() + " body";
    return failure();
  }
  define(op.getResult(0), *v);
  if (trackProv)
    propagateProv(op, operands);
  propagatePoison(op);
  return success();
}

FailureOr<std::optional<APInt>> Interpreter::valueOf(Operation &op,
                                                     ArrayRef<APInt> operands,
                                                     std::string &error) {
  if (!isFpMathUf(&op))
    return evalValue(op, operands);
  // a value the source gives is kept in the run's table, so every
  // execution at one argument takes it (one function per run, FpMath.md
  // 5.2); the reference is computed each time (its counters)
  auto key = std::make_pair(ufNameOf(&op), ufArgsKey(operands));
  std::string origin;
  std::optional<APInt> v;
  if (auto it = ufTableOfRun.find(key); it != ufTableOfRun.end()) {
    v = it->second.first;
    origin = it->second.second;
  } else {
    FailureOr<std::optional<APInt>> u =
        nondets.ufValue(&op, operands, origin, error);
    if (failed(u))
      return failure();
    v = *u;
    if (v)
      ufTableOfRun.try_emplace(key, *v, origin);
  }
  if (!v) {
    v = evalValue(op, operands);
    origin = "real";
  }
  if (v && options.recordUfReads)
    result.ufReads.push_back(
        {&op, SmallVector<APInt, 1>(operands.begin(), operands.end()), *v,
         origin});
  return v;
}

std::optional<APInt> Interpreter::evalValue(Operation &op,
                                            ArrayRef<APInt> operands) {
  if (!dependsOnFpEnv(&op))
    return evalPureOp(&op, operands);
  if (!result.fpEnv)
    if (std::optional<FpEnv> env = fpEnvOf(&op))
      result.fpEnv = env->text();
  // evalPureOp's value of a sea.fp op, with its flags
  std::optional<FpResult> r = evalFpOp(&op, operands);
  if (!r)
    return std::nullopt;
  if (r->nan)
    ++result.fpNanBitsUses;
  if (r->saturated && !isSaturatingFpToInt(&op)) {
    ++result.fpToIntInRangeUses;
    // The detailed text is built for the first warning only; later ones are
    // counted, and shown only with --log=warn.interp.fp-to-int-saturated:2.
    if (diag::count("interp.fp-to-int-saturated") == 0) {
      Value in = op.getOperand(0);
      std::string what;
      llvm::raw_string_ostream os(what);
      os << op.getName() << " of " << floatValueText(in.getType(), operands[0])
         << " : " << in.getType() << " gives ";
      r->bits.print(os, /*isSigned=*/isa<FpToSIOp>(op));
      diag::warn("interp.fp-to-int-saturated",
                 what + ": NaN or out of range, poison in LLVM; the "
                        "environment saturates (fp_to_int = saturate, NaN to "
                        "0), an over-definition counted in "
                        "assume.fp-to-int-in-range (`saturating` marks a "
                        "source that saturates by definition)",
                 op.getLoc());
    } else {
      diag::warn("interp.fp-to-int-saturated",
                 "a float-to-int conversion saturated (NaN or out of range)",
                 op.getLoc());
    }
  }
  return r->bits;
}

LogicalResult Interpreter::execNestedOp(Operation &op, std::string &error,
                                        Operation *&at, RunStatus &status) {
  if (auto call = dyn_cast<CallOp>(op))
    return execCall(call, error, at, status);
  if (succeeded(execBodyOp(op, error)))
    return checkTriggers(op, error, at, status);
  at = &op;
  status = RunStatus::Error;
  return failure();
}

LogicalResult Interpreter::execUfCall(CallOp call, std::string &error,
                                      Operation *&at, RunStatus &status) {
  SmallVector<APInt> operands = valuesOf(call.getOperands());
  auto key = std::make_pair(ufNameOf(call), ufArgsKey(operands));
  auto it = ufTableOfRun.find(key);
  if (it == ufTableOfRun.end()) {
    std::string origin;
    FailureOr<std::optional<APInt>> u =
        nondets.ufValue(call, operands, origin, error);
    if (succeeded(u) && !*u)
      error = "sea.call of @" + call.getCallee().str() +
              ", a sea.uf declaration: this run's source has no value for "
              "it";
    if (failed(u) || !*u) {
      error += " (interp.uf-value)";
      at = call;
      status = RunStatus::Error;
      return failure();
    }
    it = ufTableOfRun.try_emplace(key, **u, origin).first;
  }
  const APInt &value = it->second.first;
  if (options.recordUfReads)
    result.ufReads.push_back(
        {call, SmallVector<APInt, 1>(operands.begin(), operands.end()), value,
         it->second.second});
  Value r = call.getResult(0);
  define(r, value);
  propagatePoison(*call);
  afterValue(r);
  return success();
}

LogicalResult Interpreter::checkFnRow(CallOp call, std::string &error,
                                      Operation *&at, RunStatus &status) {
  SmallVector<APInt> args = valuesOf(call.getOperands());
  const std::string name =
      ufNameOf(call).empty() ? call.getCallee().str() : ufNameOf(call);
  const std::string key = ufArgsKey(args);
  if (!fnRowsSeen.emplace(name, key).second)
    return success();
  std::optional<std::string> text = nondets.ufRow(name, key);
  if (!text)
    return success();
  const APInt &body = env.lookup(call.getResult(0));
  FailureOr<APInt> row = parseBitVector(*text, body.getBitWidth());
  if (failed(row)) {
    error = "input 'fn." + name + "@" + key + "=" + *text + "' is not an i" +
            std::to_string(body.getBitWidth()) + " value (interp.input-fn)";
    at = call;
    status = RunStatus::Error;
    return failure();
  }
  result.fnRows.push_back(
      {call, SmallVector<APInt, 1>(args.begin(), args.end()), *row, body});
  return success();
}

LogicalResult Interpreter::execCall(CallOp call, std::string &error,
                                    Operation *&at, RunStatus &status) {
  if (ufCalls.contains(call)) {
    if (failed(execUfCall(call, error, at, status)))
      return failure();
    return checkTriggers(*call, error, at, status);
  }
  Block *&body = calleeBodies[call];
  if (!body) {
    auto fn = SymbolTable::lookupNearestSymbolFrom<FuncOp>(
        call, call.getCalleeAttr());
    if (!fn) { // the verifier's: a call names a sea.func
      at = call;
      status = RunStatus::Error;
      error = "sea.call: no sea.func named " + call.getCallee().str();
      return failure();
    }
    if (ufOverriddenCallee(call))
      overriddenCalls.insert(call);
    if (isUfDecl(fn)) {
      calleeBodies.erase(call);
      ufCalls.insert(call);
      if (failed(execUfCall(call, error, at, status)))
        return failure();
      // the axioms marked `trigger` on it, at its value from the run's
      // table (docs/design/UninterpretedFunctions.md, 9.4)
      return checkTriggers(*call, error, at, status);
    }
    if (fn.isExternal()) { // run() refuses it first
      at = call;
      status = RunStatus::Error;
      error = "sea.call of @" + call.getCallee().str() +
              ", a declaration without a definition (interp.call-undefined)";
      return failure();
    }
    body = &fn.getBody().front();
  }
  if (failed(bindArgs(body->getArguments(), call.getOperands(), error))) {
    at = call;
    status = RunStatus::Error;
    return failure();
  }
  for (Operation &op : body->without_terminator()) {
    if (++result.steps > options.maxSteps) {
      at = &op;
      status = RunStatus::StepLimit;
      return failure();
    }
    if (failed(execNestedOp(op, error, at, status)))
      return failure();
  }
  auto ret = cast<ReturnOp>(body->getTerminator());
  for (auto [r, v] : llvm::zip_equal(call.getResults(), ret.getValues())) {
    std::optional<Prov> pv;
    if (trackProv)
      if (auto it = prov.find(v); it != prov.end())
        pv = it->second;
    define(r, env.lookup(v)); // erases r's provenance
    if (pv)
      prov[r] = *pv;
    setPoison(r, poisonOf(v));
    afterValue(r);
  }
  // a definition that replaced a sea.uf declaration: an input row of it is
  // compared with the body's value at these arguments
  if (overriddenCalls.contains(call) && call.getNumResults() == 1)
    if (failed(checkFnRow(call, error, at, status)))
      return failure();
  // then the axioms over it, checked on its body's value
  // (docs/design/UninterpretedFunctions.md, section 9, "As implemented
  // (axioms)")
  return checkTriggers(*call, error, at, status);
}

FailureOr<APInt> Interpreter::evalLemmaFormula(Region &r, ValueRange operands,
                                               std::string &error,
                                               Operation *&at,
                                               RunStatus &status) {
  Block &b = r.front();
  if (failed(bindArgs(b.getArguments(), operands, error))) {
    status = RunStatus::Error;
    return failure();
  }
  for (Operation &op : b.without_terminator()) {
    if (++result.steps > options.maxSteps) {
      at = &op;
      status = RunStatus::StepLimit;
      return failure();
    }
    if (failed(execNestedOp(op, error, at, status)))
      return failure();
  }
  return env.lookup(cast<YieldOp>(b.getTerminator()).getValue());
}

LogicalResult Interpreter::execApply(ApplyOp apply, std::string &error,
                                     Operation *&at, RunStatus &status) {
  at = apply;
  auto lemma = SymbolTable::lookupNearestSymbolFrom<LemmaOp>(
      apply, apply.getLemmaAttr());
  if (!lemma) { // the verifier's
    status = RunStatus::Error;
    error = "sea.apply: no sea.lemma named " + apply.getLemma().str();
    return failure();
  }
  return checkLemmaAt(lemma, apply.getArgs(), apply, error, at, status);
}

LogicalResult Interpreter::checkTriggers(Operation &op, std::string &error,
                                         Operation *&at, RunStatus &status) {
  if (formulaDepth)
    return success();
  std::optional<UfApplication> app = ufApplication(&op);
  if (!app)
    return success();
  if (!triggerAxioms) {
    triggerAxioms.emplace();
    if (auto m = program->getParentOfType<ModuleOp>())
      for (LemmaOp l : m.getOps<LemmaOp>())
        if (l.getTrigger())
          if (std::optional<UfApplication> t = triggerOf(l))
            (*triggerAxioms)[t->fn].push_back(l);
  }
  auto it = triggerAxioms->find(app->fn);
  if (it == triggerAxioms->end())
    return success();
  for (LemmaOp l : it->second)
    if (failed(checkLemmaAt(l, op.getOperands(), &op, error, at, status)))
      return failure();
  return success();
}

LogicalResult Interpreter::checkLemmaAt(LemmaOp lemma, ValueRange args,
                                        Operation *site, std::string &error,
                                        Operation *&at, RunStatus &status) {
  at = site;
  struct Depth {
    unsigned &d;
    explicit Depth(unsigned &d) : d(d) { ++d; }
    ~Depth() { --d; }
  } depth(formulaDepth);
  // requires: the call site's obligation, for a theorem and an axiom alike
  // (a trigger axiom's is the constant true: the verifier)
  FailureOr<APInt> pre =
      evalLemmaFormula(lemma.getPre(), args, error, at, status);
  if (failed(pre))
    return failure();
  if (pre->isZero()) {
    at = site;
    status = RunStatus::AssertFailed;
    return failure();
  }
  // an axiom's instance is R & G -> E, G its guard (`when`); R holds here,
  // so G false makes it true (docs/design/UninterpretedFunctions.md, 9.2)
  if (!lemma.getGuard().empty()) {
    FailureOr<APInt> guard =
        evalLemmaFormula(lemma.getGuard(), args, error, at, status);
    if (failed(guard))
      return failure();
    if (guard->isZero())
      return success();
  }
  FailureOr<APInt> post =
      evalLemmaFormula(lemma.getPost(), args, error, at, status);
  if (failed(post))
    return failure();
  if (post->isZero()) {
    at = site;
    status = RunStatus::LemmaViolated;
    const std::string name = lemma.getSymName().str();
    if (lemma.isAxiom()) {
      error = axiomViolatedText(name, axiomWhere(site, args));
    } else {
      std::string vals;
      for (size_t i = 0; i < args.size(); ++i)
        vals += (i ? ", " : "") + valueText(args[i]);
      error = "lemma ensures violated: @" + name +
              ". Fix the lemma, or the code it states a fact about: its "
              "requires holds at arguments (" +
              vals + ") and its ensures does not";
    }
    return failure();
  }
  return success();
}

LogicalResult Interpreter::execBoxAll(BoxAllOp box, std::string &error,
                                      Operation *&at, RunStatus &status) {
  const unsigned n = box.getNumDims();
  SmallVector<APInt, 2> lo, step, trips;
  bool empty = false;
  for (unsigned d = 0; d < n; ++d) {
    lo.push_back(APInt(64, uint64_t(box.getLowerBounds()[d])));
    step.push_back(APInt(64, uint64_t(box.getSteps()[d])));
    trips.push_back(
        boxTripCount(lo[d], step[d], env.lookup(box.getUpperBounds()[d])));
    empty |= trips[d].isZero();
  }
  Block &body = box.getBodyBlock();
  Value yielded = box.getYielded();
  bool all = true;
  // LLVM poison: the conjunction carries every yielded value's marks and
  // the bounds'
  PoisonId marks = 0;
  for (Value u : box.getUpperBounds())
    marks = unitePoison(marks, poisonOf(u));
  // t: the trip numbers, row-major (the last dimension fastest)
  SmallVector<APInt, 2> t(n, APInt::getZero(64));
  while (!empty) {
    // one step per index, so a body without ops (a lone yield of an outer
    // value) still reaches the step limit on a large box
    if (++result.steps > options.maxSteps) {
      status = RunStatus::StepLimit;
      return failure();
    }
    SmallVector<APInt, 2> index;
    for (unsigned d = 0; d < n; ++d) {
      index.push_back(lo[d] + step[d] * t[d]);
      define(body.getArgument(d), index.back());
    }
    for (Operation &op : body.without_terminator()) {
      if (++result.steps > options.maxSteps) {
        at = &op;
        status = RunStatus::StepLimit;
        return failure();
      }
      if (failed(execNestedOp(op, error, at, status)))
        return failure();
    }
    marks = unitePoison(marks, poisonOf(yielded));
    if (env.lookup(yielded).isZero() && all) {
      all = false;
      if (!result.boxAllFalse)
        result.boxAllFalse = RunResult::BoxAllFalse{box, index};
    }
    // the next index: the odometer; done once the first dimension wraps
    unsigned d = n;
    while (d > 0) {
      --d;
      ++t[d];
      if (t[d] != trips[d])
        break;
      t[d] = APInt::getZero(64);
      if (d == 0)
        empty = true; // every index visited
    }
  }
  define(box.getResult(), APInt(1, all ? 1 : 0));
  setPoison(box.getResult(), marks);
  return success();
}

LogicalResult Interpreter::execBoxSet(BoxSetOp op, std::string &error,
                                      Operation *&at, RunStatus &status) {
  memOp = op;
  shadowOutsideOp = nullptr; // one count per executed op
  if (!op.getInplace()) {
    error = "memory update without inplace; the interpreter executes memory "
            "in place only";
    return failure();
  }
  Value mem = op.getMem();
  Buffer &old = *mems.lookup(mem);
  MemType mt = op.getMem().getType();
  const unsigned a = op.getStrideLog2(), w = mt.getIndexWidth();
  // the cells written: the clamp min(n, 2^(w-a)) (docs/design/BoxSet.md)
  const uint64_t cells = boxSetCells(env.lookup(op.getCount()), a, w);
  if (cells)
    checkPromise(*op, op.getAddr());
  bool skip = false;
  // a data memory: the whole extent first, as memset (no cell written when
  // it is not in its object); a shadow memory is no program access
  if (cells && !old.shadow) {
    // first cell to the end of the last: stride * (cells - 1) + a cell
    APInt extent = APInt(128, cells - 1).shl(a) + APInt(128, old.units);
    if (failed(checkRange(op.getAddr(), extent, old.units, error))) {
      if (!deferViolation(*op, error))
        return failure();
      skip = true;
    }
  }
  if (!skip && cells > options.maxMemOpCells) {
    errKind = RunErrorKind::Limit;
    error = "box.set of " + std::to_string(cells) +
            " cells exceeds the interpreter limit";
    return failure();
  }
  if (!skip && cells > 1 && a + llvm::Log2_64_Ceil(cells) > 63) {
    errKind = RunErrorKind::Limit;
    error = "box.set: offsets beyond 2^63 are not supported by the "
            "interpreter";
    return failure();
  }
  FailureOr<Buffer *> b = consume(mem, op.getResult(), error);
  if (failed(b))
    return failure();
  Buffer &buf = **b;
  if (skip || !cells)
    return success(); // the new version is the old contents
  if (op.getTracked()) {
    if (!buf.abstract) {
      error = "modification tracking on placed memory is not supported yet";
      return failure();
    }
    buf.modified.insert(ptrs.lookup(op.getAddr()).obj);
  }
  Block &body = op.getBodyBlock();
  Value yielded = op.getYielded();
  for (uint64_t t = 0; t < cells; ++t) {
    // one step per cell, so a body without ops still reaches the limit
    if (++result.steps > options.maxSteps) {
      status = RunStatus::StepLimit;
      return failure();
    }
    define(op.getIndexArg(), APInt(64, t));
    for (Operation &bop : body.without_terminator()) {
      if (++result.steps > options.maxSteps) {
        at = &bop;
        status = RunStatus::StepLimit;
        return failure();
      }
      if (failed(execNestedOp(bop, error, at, status)))
        return failure();
    }
    FailureOr<APInt> k = cellKey(buf, op.getAddr(), t << a, error);
    if (failed(k))
      return failure();
    // an integer cell: a pointer piece there is gone, as under memset
    write(buf, *k,
          CellValue{env.lookup(yielded), std::nullopt, 0, poisonOf(yielded)});
  }
  return success();
}

void Interpreter::stepCtx(Block *u, Block *v) {
  WtoEdge e = wto->edge(u, v);
  runCtx.resize(runCtx.size() - e.exits.size());
  if (e.feedback)
    ++runCtx.back();
  runCtx.append(e.entries.size(), 0);
}

LogicalResult Interpreter::siteCtxOf(Operation *op,
                                     SmallVectorImpl<int64_t> &ctx,
                                     std::string &error) {
  ArrayAttr own = cast<NondetSiteOpInterface>(op).getCtxAttr();
  if (own && !runCtx.empty()) {
    error = op->getName().getStringRef().str() + " site " +
            siteKey(cast<NondetSiteOpInterface>(op)) +
            " has a context (an unrolled copy) and is in a loop of the "
            "program: its context is ambiguous (interp.site-context)";
    return failure();
  }
  if (own)
    ctx = ctxEntries(own);
  else
    ctx.assign(runCtx.begin(), runCtx.end());
  return success();
}

RunResult Interpreter::run() {
  Block *block = &program.getBody().front();
  // the shadow-memory refusals, as sea-vc's lowering makes them
  // (sea-verify-shadow): both refuse the same programs
  if (failed(verifyShadowMemories(program)))
    return finish(RunStatus::Error, &block->front(),
                  "the program breaks the shadow-memory contract (the errors "
                  "above)");
  // a call of an undefined declaration anywhere in the module, refused
  // before the run as sea-inline-calls refuses it (call.undefined): one
  // rule for both (sea-run checks once, before its runs)
  Operation *top = program->getParentOfType<ModuleOp>();
  if (failed(checkUndefinedCalls(top ? top : program.getOperation(),
                                 "interp.call-undefined")))
    return finish(RunStatus::Error, &block->front(),
                  "a sea.call of an undefined declaration "
                  "(interp.call-undefined)");
  runCtx.clear();
  ufTableOfRun.clear();
  fnRowsSeen.clear();
  if (wto)
    runCtx.assign(wto->depth(block), 0);
  Block *from = nullptr;
  int64_t traceFrom = -1; // the fuzz map's id of `from`
  while (true) {
    if (options.onBlock)
      options.onBlock(from, block);
    if (trace)
      traceFrom = traceEnter(traceFrom, block);
    Block *next = nullptr;
    bool loopEdge = false;
    for (Operation &op : *block) {
      // print ops and covers change nothing: no step (a program with prints
      // or covers reaches the step limit where its twin without them does)
      if (!isPrintOp(&op) && !isa<CoverOp>(op) &&
          ++result.steps > options.maxSteps)
        return finish(RunStatus::StepLimit, &op);
      if (prevOp) {
        noteOp(*prevOp);
        for (Value r : prevOp->getResults())
          afterValue(r);
        if (LLVM_UNLIKELY(poisonOverflow)) {
          errKind = RunErrorKind::Limit;
          return finish(RunStatus::Error, prevOp,
                        "more than " +
                            std::to_string(std::min<uint64_t>(
                                options.maxPoisonSets, UINT16_MAX)) +
                            " distinct sets of broken ptr.index promises "
                            "(--max-poison-sets, RunOptions::maxPoisonSets)");
        }
      }
      prevOp = &op;
      if (options.onOp)
        options.onOp(op, [&](Value v) -> std::optional<APInt> {
          auto it = env.find(v);
          if (it == env.end())
            return std::nullopt;
          return it->second;
        });
      if (isPrintOp(&op)) {
        if (options.prints)
          execPrint(op);
        continue;
      }

      std::string error;
      // (A sea.segment is the base address of a placed object: evalPureOp.)
      if (isa<HaltOp>(op))
        return finish(RunStatus::Halted, &op);
      if (isa<UnreachableOp>(op))
        return finish(RunStatus::AssumeBlocked, &op);
      if (isa<BrOp, CondBrOp>(op))
        noteBranch(op);
      if (auto br = dyn_cast<BrOp>(op)) {
        if (failed(jump(br.getDest(), br.getDestOperands(), error)))
          return finish(RunStatus::Error, &op, error);
        next = br.getDest();
        break;
      }
      if (auto cbr = dyn_cast<CondBrOp>(op)) {
        bool taken = env.lookup(cbr.getCondition()).isOne();
        next = taken ? cbr.getTrueDest() : cbr.getFalseDest();
        if (failed(jump(next,
                        taken ? cbr.getTrueDestOperands()
                              : cbr.getFalseDestOperands(),
                        error)))
          return finish(RunStatus::Error, &op, error);
        break;
      }
      // sea.loop: the context changes here, not by the WTO edge rule
      if (isa<LoopOp, LoopNextOp, LoopExitOp>(op)) {
        if (auto loop = dyn_cast<LoopOp>(op))
          next = enterLoop(loop, error);
        else if (auto n = dyn_cast<LoopNextOp>(op))
          next = nextIteration(n, error);
        else
          next = exitLoop(cast<LoopExitOp>(op), error);
        if (!next)
          return finish(RunStatus::Error, &op, error);
        loopEdge = true;
        break;
      }
      if (auto assume = dyn_cast<AssumeOp>(op)) {
        // an axiom's instance (sea-lower-lemmas) false: the axiom is false
        // for the function this run computes, not a blocked path
        // (docs/design/UninterpretedFunctions.md, 9.6)
        if (StringAttr axiom = axiomInstanceOf(assume);
            axiom && env.lookup(assume.getCond()).isZero())
          return finish(RunStatus::LemmaViolated, &op,
                        axiomViolatedText(
                            axiom.getValue(), instanceWhere(assume),
                            "run sea-run on the unlowered module to see the "
                            "argument values"));
        if (env.lookup(assume.getCond()).isZero())
          return finish(RunStatus::AssumeBlocked, &op);
        if (options.onAssume)
          options.onAssume(assume);
        if (trace) {
          std::optional<unsigned> g = trace->map().gateId(&op);
          if (LLVM_UNLIKELY(!g))
            llvm::reportFatalInternalError("fuzz-map.postcondition: a run "
                                           "passed a gate the fuzz map lacks");
          trace->passAssume(*g);
        }
        continue;
      }
      if (auto check = dyn_cast<AssertOp>(op)) {
        if (env.lookup(check.getCond()).isZero())
          return finish(RunStatus::AssertFailed, &op);
        continue;
      }
      // a cover goal: counted when its condition is 1; the run goes on
      if (auto cover = dyn_cast<CoverOp>(op)) {
        if (!env.lookup(cover.getCond()).isZero()) {
          auto it = llvm::find_if(
              result.covers, [&](const auto &c) { return c.first == &op; });
          if (it == result.covers.end())
            result.covers.push_back({&op, 1});
          else
            ++it->second;
        }
        continue;
      }
      if (auto call = dyn_cast<CallOp>(op)) {
        Operation *at = &op;
        RunStatus status = RunStatus::Error;
        if (failed(execCall(call, error, at, status)))
          return finish(status, at, error);
        continue;
      }
      if (auto apply = dyn_cast<ApplyOp>(op)) {
        Operation *at = &op;
        RunStatus status = RunStatus::Error;
        if (failed(execApply(apply, error, at, status)))
          return finish(status, at, error);
        continue;
      }
      if (auto box = dyn_cast<BoxAllOp>(op)) {
        Operation *at = &op;
        RunStatus status = RunStatus::Error;
        if (failed(execBoxAll(box, error, at, status)))
          return finish(status, at, error);
        continue;
      }
      if (auto set = dyn_cast<BoxSetOp>(op)) {
        Operation *at = &op;
        RunStatus status = RunStatus::Error;
        if (failed(execBoxSet(set, error, at, status)))
          return finish(status, at, error);
        continue;
      }
      if (isa<TrackingOnOp, TrackingOffOp>(op))
        return finish(RunStatus::Error, &op,
                      "tracking markers must be applied first "
                      "(sea-apply-tracking)");
      if (isa<MemNondetOp, MemConstOp, LoadOp, StoreOp, MemSetOp, MemMoveOp,
              MemHavocOp, MemFillOp, IsModifiedOp, ResetModifiedOp>(op)) {
        if (failed(execMem(op, error)))
          return finish(RunStatus::Error, &op, error);
        continue;
      }

      // a shadow key of an abstract base; a placed base is evalPureOp's
      if (auto sk = dyn_cast<ShadowKeyOp>(op);
          sk && isa<PtrType>(sk.getBase().getType())) {
        if (failed(execShadowKey(sk, error)))
          return finish(RunStatus::Error, &op, error);
        continue;
      }
      if (isa<AllocaOp, MallocOp, GlobalOp, FuncAddrOp, FreeOp, PtrAddOp,
              PtrIndexOp, PtrDiffOp, PtrCmpOp, PtrNullOp, PtrToIntOp,
              PtrFromIntOp, PtrBaseOp, PtrDereferenceableOp, PtrNondetOp>(op)) {
        if (failed(execPtr(op, error)))
          return finish(RunStatus::Error, &op, error);
        propagatePoison(op);
        continue;
      }
      if (auto sel = dyn_cast<SelectOp>(op);
          sel && isa<PtrType, StructType>(sel.getType())) {
        bool c = env.lookup(sel.getCondition()).isOne();
        defineLeaves(sel.getResult(),
                     leavesOf(c ? sel.getTrueValue() : sel.getFalseValue()));
        selectPoison(sel);
        continue;
      }
      if (auto sn = dyn_cast<StructNondetOp>(op)) {
        // One bit-vector for the integer / float / address leaves, low bits
        // first; pointer leaves are null.
        APInt bits;
        if (sn.getBitsWidth()) {
          std::string origin;
          SmallVector<int64_t, 4> ctx;
          if (failed(siteCtxOf(&op, ctx, error)))
            return finish(RunStatus::Error, &op, error);
          FailureOr<APInt> v = nondets.get(sn, ctx, origin, error);
          if (failed(v))
            return finish(RunStatus::Error, &op, error);
          result.reads.push_back(
              {sn, sn.getSite(), sn.getCallee(), *v, origin, ctx});
          bits = *v;
        }
        SmallVector<Type> types;
        std::function<void(Type)> flatten = [&](Type t) {
          if (auto st = dyn_cast<StructType>(t))
            for (Type f : st.getFields())
              flatten(f);
          else
            types.push_back(t);
        };
        flatten(sn.getType());
        SmallVector<Leaf> leaves;
        unsigned at = 0;
        for (Type t : types) {
          if (isa<PtrType>(t)) {
            leaves.push_back({APInt(), Ptr{0, APInt(bitWidthOf(t), 0)}});
            continue;
          }
          unsigned w = bitWidthOf(t);
          leaves.push_back({bits.extractBits(w, at), std::nullopt});
          at += w;
        }
        defineLeaves(sn.getResult(), leaves);
        continue;
      }
      if (isa<StructCreateOp, StructExtractOp, StructInsertOp>(op)) {
        execStruct(op);
        continue;
      }
      if (auto nd = dyn_cast<NondetOp>(op)) {
        std::string origin;
        SmallVector<int64_t, 4> ctx;
        if (failed(siteCtxOf(&op, ctx, error)))
          return finish(RunStatus::Error, &op, error);
        FailureOr<APInt> v = nondets.get(nd, ctx, origin, error);
        if (failed(v))
          return finish(RunStatus::Error, &op, error);
        result.reads.push_back(
            {nd, nd.getSite(), nd.getCallee(), *v, origin, ctx});
        define(nd.getResult(), *v);
        continue;
      }
      SmallVector<APInt> operands = valuesOf(op.getOperands());
      if (options.onCmp) {
        if (auto cmp = dyn_cast<ICmpOp>(op))
          options.onCmp(op, cmp.getPredicate(), operands[0], operands[1]);
        else if (auto cmp = dyn_cast<AddrCmpOp>(op))
          options.onCmp(op, cmp.getPredicate(), operands[0], operands[1]);
      }
      // the comparison's bucket now; with role assume its flip distance
      // once the result is defined
      std::optional<unsigned> traceFlip;
      if (trace && trace->cmps() && isa<ICmpOp, AddrCmpOp>(op)) {
        std::optional<unsigned> c = trace->map().cmpId(&op);
        if (LLVM_UNLIKELY(!c))
          llvm::reportFatalInternalError(
              "fuzz-map.postcondition: a run evaluated a comparison the fuzz "
              "map lacks");
        const FuzzMap::Cmp &mc = trace->map().cmps[*c];
        trace->compare(*c, fuzzCmpBucket(mc.pred, operands[0], operands[1]));
        if (mc.role == CmpRole::Assume)
          traceFlip = c;
      }
      FailureOr<std::optional<APInt>> fv = valueOf(op, operands, error);
      if (failed(fv))
        return finish(RunStatus::Error, &op, error);
      std::optional<APInt> v = *fv;
      if (std::optional<StringRef> broken = brokenWrapPromise(&op, operands))
        diag::warn("interp.wrap-promise",
                   op.getName().getStringRef() + " " + *broken +
                       ": the promise is broken (the value wraps; run "
                       "sea-wrap-flags to assume or assert it)",
                   op.getLoc());
      if (!v)
        return finish(RunStatus::Error, &op,
                      "unsupported op '" + op.getName().getStringRef().str() +
                          "'");
      define(op.getResult(0), *v);
      if (traceFlip)
        trace->distance(*traceFlip,
                        fuzzFlipDistance(trace->map().cmps[*traceFlip].pred,
                                         operands[0], operands[1], v->isOne()));
      if (trackProv)
        propagateProv(op, operands);
      propagatePoison(op);
      {
        Operation *at = &op;
        RunStatus status = RunStatus::Error;
        if (failed(checkTriggers(op, error, at, status)))
          return finish(status, at, error);
      }
    }
    if (!next)
      return finish(RunStatus::Error, block->empty() ? nullptr : &block->back(),
                    "block ended without a terminator");
    // a branch inside a sea.loop body is no edge of the program's WTO (the
    // body is acyclic: no context change)
    if (wto && !loopEdge && block->getParent() == &program.getBody())
      stepCtx(block, next);
    from = block;
    block = next;
  }
}

//===----------------------------------------------------------------------===//
// Counterexample prints (docs/design/Print.md)
//===----------------------------------------------------------------------===//

ProgramFacts programFactsOf(ProgramOp program) {
  ProgramFacts f;
  program.walk([&](Operation *op) {
    if (isa<SegmentOp>(op))
      f.hasSegments = true;
    if (auto p = dyn_cast<PrintOp>(op))
      f.hasWeakPrints |= p.getRef().has_value();
    if (auto p = dyn_cast<PrintMemOp>(op))
      f.hasWeakPrints |= !p.isStrong();
  });
  // a program with a loop: the run tracks contexts by its WTO. Not on an
  // irreducible CFG: sea-unroll refuses it, so there are no copies whose
  // contexts to match (Unroll.md step 6), and a site keeps one value per
  // run there, as before contexts
  if (!program.getBody().empty()) {
    auto wto = std::make_shared<const Wto>(program.getBody());
    if (wto->numComponents() && !wto->isIrreducible())
      f.wto = std::move(wto);
  }
  return f;
}

void Interpreter::preparePrints(const ProgramFacts &facts) {
  trackProv = facts.hasSegments;
  bool weak = facts.hasWeakPrints;
  // the pointer tokens of RunOptions::onPointer need provenance too
  if (!weak || !options.prints)
    return;
  auto add = [&](Value v) {
    SmallVector<std::string, 2> n = printNamesOf(v);
    if (!n.empty())
      valueNames[v] = std::move(n);
  };
  program.walk([&](Operation *op) {
    for (Value r : op->getResults())
      add(r);
    for (Region &r : op->getRegions())
      for (Block &b : r)
        for (BlockArgument a : b.getArguments())
          add(a);
  });
}

void Interpreter::afterValue(Value v) {
  if (!valueNames.empty())
    if (auto it = valueNames.find(v); it != valueNames.end())
      for (const std::string &n : it->second)
        named[n] = v;
  if (!options.onPointer)
    return;
  SmallVector<unsigned> refs;
  if (isa<PtrType>(v.getType())) {
    if (ptrs.count(v))
      options.onPointer(v, nullptr, pointerText(v, refs));
  } else if (isa<AddrType>(v.getType()) && env.count(v)) {
    APInt bits = env.lookup(v);
    options.onPointer(v, &bits, pointerText(v, refs));
  }
}

void Interpreter::propagateProv(Operation &op, ArrayRef<APInt> operands) {
  Value r = op.getResult(0);
  auto from = [&](Value v) -> std::optional<Prov> {
    auto it = prov.find(v);
    if (it == prov.end())
      return std::nullopt;
    return it->second;
  };
  std::optional<Prov> p;
  if (auto seg = dyn_cast<SegmentOp>(op)) {
    auto [it, inserted] = segmentObject.try_emplace(&op, 0);
    if (inserted) {
      it->second =
          newObject(seg.getName().str(), seg.getSize(), seg.getKind() == "heap",
                    seg.getAlign(), seg.getKind(), &op);
      objects[it->second].base = seg.getBase();
    }
    p = Prov{it->second, 0};
  } else if (isa<AddrAddOp, AddrToBitsOp, AddrFromBitsOp>(op)) {
    p = from(op.getOperand(0));
  } else if (auto sel = dyn_cast<SelectOp>(op)) {
    p = from(operands[0].isOne() ? sel.getTrueValue() : sel.getFalseValue());
  } else if (auto ex = dyn_cast<ExtractOp>(op)) {
    if ((p = from(ex.getInput())))
      p->bit += ex.getLow();
  } else if (auto tr = dyn_cast<TruncOp>(op)) {
    p = from(tr.getInput());
  } else if (auto cc = dyn_cast<ConcatOp>(op)) {
    std::optional<Prov> hi = from(cc.getHi()), lo = from(cc.getLo());
    if (hi && lo && hi->obj == lo->obj &&
        hi->bit == lo->bit + bitWidthOf(cc.getLo().getType()))
      p = lo;
  }
  if (p)
    prov[r] = *p;
}

void Interpreter::emit(PrintRecord::Kind kind, std::string text, Operation *op,
                       std::string name, out::Fields fields,
                       std::string jkind) {
  if (kind != PrintRecord::Scope && options.printLimit &&
      printRecords >= options.printLimit) {
    ++result.printsTruncated;
    return;
  }
  if (kind != PrintRecord::Scope)
    ++printRecords;
  PrintRecord r{kind,
                (unsigned)scopes.size(),
                llvm::join(scopes, "."),
                std::move(text),
                op,
                std::move(name),
                std::move(jkind),
                std::move(fields)};
  if (kind == PrintRecord::Scope) // the scope's own line sits outside it
    r.depth = scopes.size() - 1;
  result.prints.push_back(std::move(r));
}

void Interpreter::emitLine(std::string name, std::string text,
                           ArrayRef<unsigned> refs, Operation *op,
                           out::Fields fields, std::string jkind) {
  if (options.printLimit && printRecords >= options.printLimit) {
    ++result.printsTruncated;
    return;
  }
  for (unsigned o : refs)
    if (objects[o].kind != "null" && listedObjects.insert(o).second)
      emit(PrintRecord::Object, formatObject(objects[o]), op, {},
           objectFields(objects[o]));
  emit(PrintRecord::Line, std::move(text), op, std::move(name),
       std::move(fields), std::move(jkind));
}

std::string Interpreter::ptrText(const Ptr &p, SmallVectorImpl<unsigned> &refs,
                                 out::Fields *f) {
  refs.push_back(p.obj);
  if (f) {
    f->push_back({"type", out::jstr("ptr")});
    out::Fields pf = pointerFields(objects[p.obj], p.off);
    f->insert(f->end(), pf.begin(), pf.end());
  }
  return pointerToken(objects[p.obj], p.off);
}

std::string Interpreter::addrText(const APInt &bits, std::optional<Prov> p,
                                  SmallVectorImpl<unsigned> &refs,
                                  out::Fields *f) {
  if (f) {
    f->push_back({"type", out::jstr("addr")});
    f->push_back({"addr", out::jint(bits)});
  }
  if (p && p->bit == 0 && p->obj < objects.size() && objects[p->obj].base) {
    const Object &o = objects[p->obj];
    refs.push_back(p->obj);
    APInt off = bits - o.base->zextOrTrunc(bits.getBitWidth());
    if (f) {
      out::Fields pf = pointerFields(o, off);
      f->insert(f->end(), pf.begin(), pf.end());
    }
    return pointerToken(o, off);
  }
  // no provenance: the number, and the placed object it falls in as a
  // hint (`~`), which also goes to the table
  if (bits.isZero()) {
    if (f)
      f->push_back({"obj", out::jstr("null")});
    return "null";
  }
  std::string t = "0x" + llvm::toString(bits, 16, false);
  for (unsigned i = 0; i < objects.size(); ++i) {
    const Object &o = objects[i];
    if (!o.base || o.kind == "null")
      continue;
    unsigned w = std::max(bits.getBitWidth(), o.base->getBitWidth()) + 1;
    APInt a = bits.zext(w), b = o.base->zext(w);
    if (a.uge(b) && a.ult(b + o.size.zextOrTrunc(w))) {
      refs.push_back(i);
      t += " ~" + o.name + "[" +
           llvm::toString((a - b).trunc(w - 1), 10, false) + "]";
      if (f) {
        f->push_back({"near", out::jstr(o.name)});
        f->push_back({"near_off", out::jint((a - b).trunc(w - 1))});
      }
      break;
    }
  }
  return t;
}

std::string Interpreter::pointerText(Value v, SmallVectorImpl<unsigned> &refs) {
  if (isa<PtrType>(v.getType()))
    return ptrText(ptrs.lookup(v), refs);
  std::optional<Prov> p;
  if (auto it = prov.find(v); it != prov.end())
    p = it->second;
  return addrText(env.lookup(v), p, refs);
}

std::string Interpreter::leafText(Type t, const Leaf &leaf,
                                  std::optional<Prov> p, StringRef fmt,
                                  SmallVectorImpl<unsigned> &refs,
                                  out::Fields *f) {
  if (leaf.ptr)
    return ptrText(*leaf.ptr, refs, f);
  if (isa<AddrType, PtrType>(t))
    return addrText(leaf.bits, p, refs, f);
  if (isSeaFloat(t)) {
    if (f) {
      out::Fields i = printFloatFields(t, leaf.bits);
      f->insert(f->end(), i.begin(), i.end());
    }
    return formatPrintFloat(t, leaf.bits);
  }
  if (f) {
    out::Fields i = printIntFields(leaf.bits, fmt);
    f->insert(f->end(), i.begin(), i.end());
  }
  return formatPrintInt(leaf.bits, fmt);
}

/// Do a print's expected type and a definition's type agree? A pointer and
/// an address of one width do (placement), leaf by leaf in structs.
static bool printTypesAgree(Type expected, Type actual) {
  if (expected == actual)
    return true;
  auto leaves = [](Type t) {
    SmallVector<Type> out;
    std::function<void(Type)> walk = [&](Type t) {
      if (auto st = dyn_cast<StructType>(t))
        for (Type f : st.getFields())
          walk(f);
      else
        out.push_back(t);
    };
    walk(t);
    return out;
  };
  SmallVector<Type> e = leaves(expected), a = leaves(actual);
  if (e.size() != a.size())
    return false;
  for (auto [x, y] : llvm::zip_equal(e, a)) {
    if (x == y)
      continue;
    if (!isa<AddrType, PtrType>(x) || !isa<AddrType, PtrType>(y) ||
        bitWidthOf(x) != bitWidthOf(y))
      return false;
  }
  return true;
}

void Interpreter::valueLines(StringRef tag, Value v, PrintOp print,
                             SmallVectorImpl<ValueLine> &out,
                             SmallVectorImpl<unsigned> &refs) {
  StringRef fmt = print.getFmt() ? *print.getFmt() : "auto";
  if (!isa<StructType>(v.getType())) {
    Leaf leaf;
    if (isa<PtrType>(v.getType()))
      leaf.ptr = ptrs.lookup(v);
    else
      leaf.bits = env.lookup(v);
    std::optional<Prov> p;
    if (auto it = prov.find(v); it != prov.end())
      p = it->second;
    ValueLine l{tag.str(), "", {}};
    l.value = leafText(v.getType(), leaf, p, fmt, refs, &l.fields);
    out.push_back(std::move(l));
    return;
  }
  auto st = cast<StructType>(v.getType());
  SmallVector<Leaf> leaves = structs.lookup(v);
  SmallVector<Type> types;
  std::function<void(Type)> walk = [&](Type t) {
    if (auto s = dyn_cast<StructType>(t))
      for (Type f : s.getFields())
        walk(f);
    else
      types.push_back(t);
  };
  walk(st);
  for (unsigned i = 0; i < leaves.size() && i < types.size(); ++i) {
    std::string name = print.getNames()
                           ? cast<StringAttr>((*print.getNames())[i]).str()
                           : std::to_string(i);
    ValueLine l{(tag + "." + name).str(), "", {}};
    l.value = leafText(types[i], leaves[i], std::nullopt, fmt, refs, &l.fields);
    out.push_back(std::move(l));
  }
}

void Interpreter::execPrint(Operation &op) {
  if (auto sc = dyn_cast<PrintScopeOp>(op)) {
    scopes.push_back(sc.getTag().str());
    emit(PrintRecord::Scope, sc.getTag().str(), &op);
    return;
  }
  if (auto end = dyn_cast<PrintEndOp>(op)) {
    auto it = llvm::find(llvm::reverse(scopes), end.getTag());
    if (it == scopes.rend()) {
      emit(PrintRecord::Note,
           "unmatched sea.print.end \"" + end.getTag().str() + "\"", &op);
      return;
    }
    if (it != scopes.rbegin())
      emit(PrintRecord::Note,
           "sea.print.end \"" + end.getTag().str() +
               "\" closes inner scopes too",
           &op);
    scopes.erase(std::prev(it.base()), scopes.end());
    return;
  }
  if (auto pm = dyn_cast<PrintMemOp>(op)) {
    execPrintMem(pm);
    return;
  }
  auto print = cast<PrintOp>(op);
  std::string tag = print.getTag().str();
  if (!print.getRef() && !print.isStrong()) {
    emitLine(tag, tag, {}, &op);
    return;
  }
  SmallVector<ValueLine> lines;
  SmallVector<unsigned> refs;
  if (print.getRef()) {
    Value v = lookupName(*print.getRef());
    if (!v || !printTypesAgree(*print.getType(), v.getType())) {
      emitLine(tag, tag + " = <dangling: " + print.getRef()->str() + ">", {},
               &op,
               {{"error", out::jstr("dangling")},
                {"ref", out::jstr(*print.getRef())}});
      return;
    }
    valueLines(tag, v, print, lines, refs);
  } else if (print.getArgs().size() == 1 && !print.getType()) {
    valueLines(tag, print.getArgs()[0], print, lines, refs);
  } else {
    // a struct by its leaves (sea-scalarize-structs)
    StringRef fmt = print.getFmt() ? *print.getFmt() : "auto";
    for (auto [i, v] : llvm::enumerate(print.getArgs())) {
      std::string name = print.getNames()
                             ? cast<StringAttr>((*print.getNames())[i]).str()
                             : std::to_string(i);
      Leaf leaf;
      if (isa<PtrType>(v.getType()))
        leaf.ptr = ptrs.lookup(v);
      else
        leaf.bits = env.lookup(v);
      std::optional<Prov> p;
      if (auto it = prov.find(v); it != prov.end())
        p = it->second;
      ValueLine l{tag + "." + name, "", {}};
      l.value = leafText(v.getType(), leaf, p, fmt, refs, &l.fields);
      lines.push_back(std::move(l));
    }
  }
  for (ValueLine &l : lines) {
    l.fields.push_back({"repr", out::jstr(l.value)});
    emitLine(l.name, l.name + " = " + l.value, refs, &op, std::move(l.fields));
  }
}

std::optional<CellValue> Interpreter::peekCell(Buffer &b, const APInt &key,
                                               bool &dflt) {
  dflt = false;
  auto it = b.cells.find(key);
  uint64_t cellSeq = it == b.cells.end() ? 0 : it->second.seq;
  const Buffer::Layer *layer = nullptr;
  for (const Buffer::Layer &l : llvm::reverse(b.layers))
    if (l.seq > cellSeq && (key - l.start).ult(l.len)) {
      layer = &l;
      break;
    }
  if (!layer && it != b.cells.end()) {
    dflt = it->second.dflt;
    return it->second.value;
  }
  if (!layer && b.fill)
    return CellValue{*b.fill, std::nullopt};
  Operation *siteOp = layer ? layer->siteOp : b.baseOp;
  ArrayRef<int64_t> ctx = layer ? ArrayRef(layer->ctx) : ArrayRef(b.baseCtx);
  auto [object, at] = splitKey(b, key);
  std::string origin;
  std::optional<APInt> v =
      nondets.peekCell(siteOp, ctx, at, object, b.cellWidth, origin);
  if (!v)
    return std::nullopt;
  dflt = origin == "default";
  return CellValue{*v, std::nullopt};
}

Interpreter::PeekedByte Interpreter::peekByte(Buffer &b, unsigned obj,
                                              const APInt &off) {
  PeekedByte out;
  // byte-addressed data cells only: a cell is `units` bytes
  if (b.cellWidth != 8 * b.units)
    return out;
  unsigned w = off.getBitWidth();
  // a shadow memory's cells: (object, offset) keys with an offset of w + 1
  // bits (shadowKey), any object, in bounds or not
  if (b.abstract && b.shadow) {
    APInt key = (APInt(w + 33, obj) << (w + 1)) | off.zext(w + 33);
    bool dflt = false;
    std::optional<CellValue> c = peekCell(b, key, dflt);
    if (!c || c->ptr)
      return out;
    out.byte.value = c->bits.extractBitsAsZExtValue(8, 0);
    out.byte.dflt = dflt;
    return out;
  }
  if (b.abstract) {
    const Object &o = objects[obj];
    if (obj == 0 || !o.alive || off.uge(o.size.zextOrTrunc(w)))
      return out;
  }
  uint64_t k = off.urem(b.units);
  APInt start = off - k;
  if (b.layout == MemLayout::unaligned) {
    // a cell may start anywhere: the one written over this byte, if any
    bool found = false;
    for (uint64_t d = 0; d < b.units && !found; ++d) {
      APInt s = off - d;
      APInt key = b.abstract ? (APInt(w + 32, obj) << w) | s.zext(w + 32) : s;
      if (b.cells.count(key)) {
        start = s;
        k = d;
        found = true;
      }
    }
    if (!found && b.units > 1)
      return out;
  }
  APInt key =
      b.abstract ? (APInt(w + 32, obj) << w) | start.zext(w + 32) : start;
  bool dflt = false;
  std::optional<CellValue> c = peekCell(b, key, dflt);
  if (!c)
    return out;
  if (c->ptr) {
    out.ptr = c->ptr;
    out.ptrByte = c->piece * b.cellWidth / 8 + k;
    out.byte.value = 0;
    return out;
  }
  out.byte.value = c->bits.extractBitsAsZExtValue(8, 8 * k);
  out.byte.dflt = dflt;
  if (c->prov)
    out.prov = Prov{c->prov->obj, c->prov->bit + unsigned(8 * k)};
  return out;
}

void Interpreter::execPrintMem(PrintMemOp op) {
  std::string tag = op.getTag().str();
  auto dangling = [&](StringRef name) {
    emitLine(tag, tag + " = <dangling: " + name.str() + ">", {}, op,
             {{"error", out::jstr("dangling")}, {"ref", out::jstr(name)}});
  };
  // the memory, the address, the count
  Value mem = op.getMemValue(), addr = op.getAddrValue(),
        countV = op.getCountValue();
  if (!op.isStrong()) {
    mem = lookupName(*op.getMem());
    if (!mem || !isa<MemType>(mem.getType()) || !mems.count(mem))
      return dangling(*op.getMem());
    addr = lookupName(*op.getAddr());
    if (!addr || !isa<AddrType, PtrType>(addr.getType()))
      return dangling(*op.getAddr());
    if (op.getCountRef()) {
      countV = lookupName(*op.getCountRef());
      if (!countV || !isa<IntegerType>(countV.getType()))
        return dangling(*op.getCountRef());
    }
  }
  Buffer &buf = *mems.lookup(mem);
  if (op.isStrong() && buf.current != mem) {
    // the version was consumed: its contents are gone (in-place memory)
    emitLine(tag, tag + " = <stale: an earlier memory version>", {}, op,
             {{"error", out::jstr("stale")}});
    return;
  }
  uint64_t count = op.getCount() ? *op.getCount() : 1;
  if (countV) {
    APInt c = env.lookup(countV);
    constexpr uint64_t kMaxCount = 1 << 16;
    count = c.getActiveBits() > 32
                ? kMaxCount
                : std::min<uint64_t>(c.getZExtValue(), kMaxCount);
    if (c.ugt(kMaxCount))
      emit(PrintRecord::Note,
           tag + ": count " + llvm::toString(c, 10, false) + " cut to " +
               std::to_string(kMaxCount),
           op);
  }
  Type elemTy = op.getType();
  unsigned elemBytes = bitWidthOf(elemTy) / 8;
  int64_t extra = op.getOffset() ? *op.getOffset() : 0;
  // where: an abstract pointer, or address bits with their provenance
  unsigned obj = 0;
  APInt start;
  std::optional<Prov> p;
  SmallVector<unsigned> refs;
  if (isa<PtrType>(addr.getType())) {
    Ptr ptr = ptrs.lookup(addr);
    obj = ptr.obj;
    start = ptr.off + APInt(ptr.off.getBitWidth(), extra, /*isSigned=*/true);
    refs.push_back(obj);
  } else {
    APInt a = env.lookup(addr);
    start = a + APInt(a.getBitWidth(), extra, /*isSigned=*/true);
    if (auto it = prov.find(addr); it != prov.end() && it->second.bit == 0) {
      p = it->second;
      refs.push_back(p->obj);
    }
  }
  unsigned w = start.getBitWidth();
  // a byte range: `heap.3[8..28]` (`[0x..]` without provenance)
  auto rangeText = [&](uint64_t len) -> std::string {
    if (buf.abstract || p) {
      const Object &o = objects[buf.abstract ? obj : p->obj];
      APInt off = buf.abstract
                      ? start
                      : start - o.base->zextOrTrunc(start.getBitWidth());
      return o.name + "[" + llvm::toString(off, 10, true) + ".." +
             llvm::toString(off + len, 10, true) + "]";
    }
    return "[0x" + llvm::toString(start, 16, false) + "..0x" +
           llvm::toString(start + len, 16, false) + "]";
  };
  // a pair-keyed shadow memory (sea-lower-shadow) named by a weak print
  // with an address: its cells are concat(object base, offset), the object
  // from the address's provenance (docs/design/ShadowMemories.md)
  APInt peekStart = start;
  if (auto kt = dyn_cast<KeyType>(cast<MemType>(mem.getType()).getIndex());
      kt && !isa<KeyType>(addr.getType())) {
    if (!p || !objects[p->obj].base) {
      emitLine(tag,
               tag + " = <no object for a shadow key: the address has "
                     "no provenance>",
               {}, op, {{"error", out::jstr("shadow-key")}});
      return;
    }
    unsigned kw = 2 * kt.getWidth() + 1;
    APInt base = objects[p->obj].base->zextOrTrunc(w);
    peekStart =
        (base.zext(kw) << (kt.getWidth() + 1)) | (start - base).zext(kw);
  }
  unsigned pw = peekStart.getBitWidth();
  SmallVector<PeekedByte> bytes;
  for (uint64_t i = 0; i < count * elemBytes; ++i)
    bytes.push_back(peekByte(buf, obj, peekStart + APInt(pw, i)));

  if (op.getFmt() && *op.getFmt() == "hexdump") {
    SmallVector<DumpByte> dump;
    for (const PeekedByte &b : bytes)
      dump.push_back(b.ptr ? DumpByte{} : b.byte);
    // jsonl: the range, the bytes as hex ("00" where none), the unknown
    // (`??`) and model-default (`..`) byte ranges
    out::Fields f;
    if (buf.abstract || p) {
      const Object &o = objects[buf.abstract ? obj : p->obj];
      APInt off = buf.abstract
                      ? start
                      : start - o.base->zextOrTrunc(start.getBitWidth());
      f.push_back({"obj", out::jstr(o.name)});
      f.push_back({"lo", out::jint(off, /*isSigned=*/true)});
      f.push_back({"hi", out::jint(off + APInt(w, count), /*isSigned=*/true)});
    } else {
      f.push_back({"addr_lo", out::jint(start)});
      f.push_back({"addr_hi", out::jint(start + APInt(w, count))});
    }
    std::string hexBytes;
    auto ranges = [&](auto pred) {
      std::string r = "[";
      for (size_t i = 0; i < dump.size();) {
        if (!pred(dump[i])) {
          ++i;
          continue;
        }
        size_t j = i;
        while (j < dump.size() && pred(dump[j]))
          ++j;
        r += (r.size() > 1 ? ",[" : "[") + std::to_string(i) + "," +
             std::to_string(j) + "]";
        i = j;
      }
      return r + "]";
    };
    for (const DumpByte &b : dump)
      hexBytes +=
          llvm::utohexstr(b.value ? *b.value : 0, /*LowerCase=*/true, 2);
    f.push_back({"bytes", out::jstr(hexBytes)});
    f.push_back(
        {"unknown", ranges([](const DumpByte &b) { return !b.value; })});
    f.push_back({"default",
                 ranges([](const DumpByte &b) { return b.value && b.dflt; })});
    f.push_back({"repr", out::jstr(rangeText(count))});
    emitLine(tag, tag + " = " + rangeText(count), refs, op, std::move(f),
             "print.mem");
    for (const std::string &row : hexDumpRows(dump))
      emitLine(tag, tag + " " + row, {}, op, {{"row", out::jstr(row)}},
               "print.mem.row");
    return;
  }
  StringRef fmt = op.getFmt() ? *op.getFmt() : "auto";
  for (uint64_t e = 0; e < count; ++e) {
    ArrayRef<PeekedByte> el =
        ArrayRef<PeekedByte>(bytes).slice(e * elemBytes, elemBytes);
    SmallVector<unsigned> elRefs;
    std::string text;
    out::Fields f;
    bool unreadable = llvm::any_of(
        el, [](const PeekedByte &b) { return !b.byte.value && !b.ptr; });
    bool anyPtr = llvm::any_of(el, [](const PeekedByte &b) { return b.ptr; });
    bool dflt =
        llvm::any_of(el, [](const PeekedByte &b) { return b.byte.dflt; });
    if (unreadable) {
      text = "?";
      f.push_back({"unknown", "true"});
    } else if (anyPtr) {
      // an abstract pointer, if the bytes are its bytes in order
      bool whole = isa<AddrType, PtrType>(elemTy);
      for (auto [j, b] : llvm::enumerate(el))
        whole &= b.ptr && *b.ptr == *el[0].ptr && b.ptrByte == j;
      if (whole)
        text = ptrText(*el[0].ptr, elRefs, &f);
      else {
        text = "<pointer bytes>";
        f.push_back({"error", out::jstr("pointer-bytes")});
      }
    } else {
      APInt bits(8 * elemBytes, 0);
      for (auto [j, b] : llvm::enumerate(el))
        bits.insertBits(APInt(8, *b.byte.value), 8 * j);
      if (isa<AddrType, PtrType>(elemTy)) {
        std::optional<Prov> ep;
        if (el[0].prov && el[0].prov->bit == 0) {
          ep = el[0].prov;
          for (auto [j, b] : llvm::enumerate(el))
            if (!b.prov || b.prov->obj != ep->obj || b.prov->bit != 8 * j)
              ep.reset();
        }
        if (buf.abstract) {
          text = llvm::toString(bits, 16, false) + " (not a pointer)";
          f.push_back({"error", out::jstr("not-a-pointer")});
          f.push_back({"value", out::jint(bits)});
        } else {
          text = addrText(bits, ep, elRefs, &f);
        }
      } else {
        text = formatPrintInt(bits, fmt);
        out::Fields i = printIntFields(bits, fmt);
        f.insert(f.end(), i.begin(), i.end());
      }
      if (dflt) {
        text += " (default)";
        f.push_back({"default", "true"});
      }
    }
    std::string lhs = count == 1 && !op.getCountRef() && !countV
                          ? tag
                          : tag + "[" + std::to_string(e) + "]";
    elRefs.append(refs.begin(), refs.end());
    f.push_back({"repr", out::jstr(text)});
    emitLine(lhs, lhs + " = " + text, elRefs, op, std::move(f));
  }
}

RunResult interpret(ProgramOp program, NondetSource &nondets,
                    const RunOptions &options) {
  return Interpreter(program, nondets, options).run();
}

} // namespace sea
