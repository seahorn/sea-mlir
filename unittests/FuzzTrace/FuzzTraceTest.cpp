// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- FuzzTraceTest.cpp - the fuzz trace -----------------------*- C++ -*-===//
//
// Plain-main driver (no gtest): `sea-fuzz-trace-test [<file.mlir>...]
// [--runs=N]`.
//
// First the bucket and flip-distance functions of include/sea/Interp/
// FuzzTrace.h against reference copies of the fuzzer's functions before
// the trace (cmpBucket and branchDistance over APInt, widths w + 1 and
// w + 2): every predicate, both outcomes, every operand pair at widths 1
// to 6, and random and boundary pairs at widths 31 to 33, 63, 64 (the
// 64-bit fast paths) and 65, 100, 128 (APInt). Prints `functions:`.
//
// Then, for each program of each file, N interpreter runs on random inputs
// (fixed seeds; default 64), with comparison coverage on and off, that
// record into a FuzzTrace (RunOptions::fuzzTrace) and also call the
// hooks: the trace must hold exactly what the hooks saw, the edges and
// passed assumes in first-hit order, the bucket count of every comparison
// evaluated in a CFG block, the flip distance of the last evaluation of
// each comparison with role assume, the path hash. After reset() the
// trace must be clear. Prints `checked:` per program and `failures: N`.
//
//===----------------------------------------------------------------------===//

#include "sea/Interp/FuzzTrace.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Interp/FuzzMap.h"
#include "sea/Interp/Interpreter.h"

#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/MLIRContext.h"
#include "mlir/Parser/Parser.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/raw_ostream.h"

#include <map>
#include <random>
#include <string>
#include <vector>

using namespace mlir;
using llvm::APInt;
using sea::ICmpPredicate;

namespace {

int failures = 0;

#define CHECK(cond, msg)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      ++failures;                                                              \
      llvm::errs() << "FAIL: " << msg << " [" #cond "] (line " << __LINE__     \
                   << ")\n";                                                   \
    }                                                                          \
  } while (0)

//===- References: the fuzzer's functions before the trace
//-----------------===//

bool isSigned(ICmpPredicate p) {
  return p == ICmpPredicate::slt || p == ICmpPredicate::sle ||
         p == ICmpPredicate::sgt || p == ICmpPredicate::sge;
}

unsigned refBucket(ICmpPredicate p, const APInt &a, const APInt &b) {
  unsigned w = a.getBitWidth();
  bool sgn = isSigned(p);
  APInt x = sgn ? a.sext(w + 1) : a.zext(w + 1);
  APInt y = sgn ? b.sext(w + 1) : b.zext(w + 1);
  APInt d = x - y;
  bool neg = d.isNegative();
  APInt m = neg ? -d : d;
  if (m.isZero())
    return 3;
  if (m.isOne())
    return neg ? 2 : 4;
  if (m.ule(16))
    return neg ? 1 : 5;
  return neg ? 0 : 6;
}

ICmpPredicate refInverse(ICmpPredicate p) {
  switch (p) {
  case ICmpPredicate::eq:
    return ICmpPredicate::ne;
  case ICmpPredicate::ne:
    return ICmpPredicate::eq;
  case ICmpPredicate::slt:
    return ICmpPredicate::sge;
  case ICmpPredicate::sle:
    return ICmpPredicate::sgt;
  case ICmpPredicate::sgt:
    return ICmpPredicate::sle;
  case ICmpPredicate::sge:
    return ICmpPredicate::slt;
  case ICmpPredicate::ult:
    return ICmpPredicate::uge;
  case ICmpPredicate::ule:
    return ICmpPredicate::ugt;
  case ICmpPredicate::ugt:
    return ICmpPredicate::ule;
  case ICmpPredicate::uge:
    return ICmpPredicate::ult;
  }
  llvm_unreachable("unknown predicate");
}

uint64_t refBranchDistance(ICmpPredicate p, const APInt &a, const APInt &b) {
  unsigned w = a.getBitWidth();
  if (p == ICmpPredicate::ne)
    return 1;
  if (p == ICmpPredicate::eq) {
    APInt x = a - b, y = b - a;
    return (x.ult(y) ? x : y).getLimitedValue();
  }
  bool sgn = isSigned(p);
  APInt x = sgn ? a.sext(w + 2) : a.zext(w + 2);
  APInt y = sgn ? b.sext(w + 2) : b.zext(w + 2);
  APInt d = x - y, one(w + 2, 1);
  APInt r;
  switch (p) {
  case ICmpPredicate::slt:
  case ICmpPredicate::ult:
    r = d + one;
    break;
  case ICmpPredicate::sle:
  case ICmpPredicate::ule:
    r = d;
    break;
  case ICmpPredicate::sgt:
  case ICmpPredicate::ugt:
    r = one - d;
    break;
  default:
    r = -d;
    break;
  }
  if (r.isNegative())
    return 0;
  return r.getLimitedValue();
}

bool refHolds(ICmpPredicate p, const APInt &a, const APInt &b) {
  switch (p) {
  case ICmpPredicate::eq:
    return a == b;
  case ICmpPredicate::ne:
    return a != b;
  case ICmpPredicate::slt:
    return a.slt(b);
  case ICmpPredicate::sle:
    return a.sle(b);
  case ICmpPredicate::sgt:
    return a.sgt(b);
  case ICmpPredicate::sge:
    return a.sge(b);
  case ICmpPredicate::ult:
    return a.ult(b);
  case ICmpPredicate::ule:
    return a.ule(b);
  case ICmpPredicate::ugt:
    return a.ugt(b);
  case ICmpPredicate::uge:
    return a.uge(b);
  }
  llvm_unreachable("unknown predicate");
}

/// The flip distance by its definition: the branch distance of the
/// predicate that does not hold.
uint64_t refFlip(ICmpPredicate p, const APInt &a, const APInt &b, bool holds) {
  return refBranchDistance(holds ? refInverse(p) : p, a, b);
}

const ICmpPredicate kPreds[] = {ICmpPredicate::eq,  ICmpPredicate::ne,
                                ICmpPredicate::slt, ICmpPredicate::sle,
                                ICmpPredicate::sgt, ICmpPredicate::sge,
                                ICmpPredicate::ult, ICmpPredicate::ule,
                                ICmpPredicate::ugt, ICmpPredicate::uge};

uint64_t checks = 0;

void checkPair(const APInt &a, const APInt &b) {
  unsigned w = a.getBitWidth();
  for (ICmpPredicate p : kPreds) {
    ++checks;
    unsigned bucket = refBucket(p, a, b);
    CHECK(sea::fuzzCmpBucket(p, a, b) == bucket,
          "bucket " << sea::stringifyICmpPredicate(p) << " w=" << w);
    if (w <= 64)
      CHECK(sea::fuzzCmpBucket64(p, a.getZExtValue(), b.getZExtValue(), w) ==
                bucket,
            "bucket64 " << sea::stringifyICmpPredicate(p) << " w=" << w);
    for (bool holds : {false, true}) {
      uint64_t flip = refFlip(p, a, b, holds);
      CHECK(sea::fuzzFlipDistance(p, a, b, holds) == flip,
            "flip " << sea::stringifyICmpPredicate(p) << " w=" << w
                    << " holds=" << holds);
      if (w <= 64)
        CHECK(sea::fuzzFlipDistance64(p, a.getZExtValue(), b.getZExtValue(), w,
                                      holds) == flip,
              "flip64 " << sea::stringifyICmpPredicate(p) << " w=" << w
                        << " holds=" << holds);
    }
  }
}

void checkFunctions() {
  for (unsigned w = 1; w <= 6; ++w)
    for (uint64_t x = 0; x < (uint64_t(1) << w); ++x)
      for (uint64_t y = 0; y < (uint64_t(1) << w); ++y)
        checkPair(APInt(w, x), APInt(w, y));
  std::mt19937_64 rng(7);
  for (unsigned w : {31u, 32u, 33u, 63u, 64u, 65u, 100u, 128u}) {
    std::vector<APInt> edge = {APInt::getZero(w),
                               APInt(w, 1),
                               APInt(w, 16),
                               APInt(w, 17),
                               APInt::getAllOnes(w),
                               APInt::getSignedMinValue(w),
                               APInt::getSignedMaxValue(w),
                               APInt::getSignedMinValue(w) + 1};
    for (const APInt &a : edge)
      for (const APInt &b : edge)
        checkPair(a, b);
    auto random = [&] {
      llvm::SmallVector<uint64_t, 2> words((w + 63) / 64);
      for (uint64_t &x : words)
        x = rng();
      return APInt(w, words);
    };
    for (unsigned k = 0; k < 2000; ++k) {
      APInt a = random();
      // near pairs too: the small buckets and distances
      APInt b = k % 2 ? random() : a + APInt(w, rng() % 40) - APInt(w, 20);
      checkPair(a, b);
    }
  }
  llvm::outs() << "functions: checked=" << checks << "\n";
}

//===- The interpreter's trace against its hooks
//---------------------------===//

/// What the hooks saw in one run, in the trace's terms.
struct Expected {
  std::vector<uint32_t> edgeOrder, gateOrder;
  std::map<uint32_t, uint64_t> cmpCount; // slot -> evaluations
  std::map<uint32_t, uint64_t> flip;     // cmp -> last flip distance
  uint64_t pathHash = sea::kFuzzPathStart;
};

void compare(const sea::FuzzTrace &t, const Expected &e, bool cmps,
             const std::string &at) {
  CHECK(t.edgesTouched == e.edgeOrder.size(), at << ": edges touched");
  for (uint32_t i = 0; i < t.edgesTouched && i < e.edgeOrder.size(); ++i)
    CHECK(t.edgeOrder[i] == e.edgeOrder[i], at << ": edge order " << i);
  CHECK(t.gatesTouched == e.gateOrder.size(), at << ": gates touched");
  for (uint32_t i = 0; i < t.gatesTouched && i < e.gateOrder.size(); ++i)
    CHECK(t.gateOrder[i] == e.gateOrder[i], at << ": gate order " << i);
  CHECK(t.pathHash == e.pathHash, at << ": path hash");
  if (!cmps) {
    CHECK(t.cmpsTouched == 0 && t.flipsTouched == 0,
          at << ": no comparison events with comparison coverage off");
    return;
  }
  CHECK(t.cmpsTouched == e.cmpCount.size(), at << ": buckets touched");
  for (uint32_t i = 0; i < t.cmpsTouched; ++i) {
    uint32_t slot = t.cmpOrder[i];
    auto it = e.cmpCount.find(slot);
    CHECK(it != e.cmpCount.end() && it->second == t.cmpCount[slot],
          at << ": the count of slot " << slot);
  }
  CHECK(t.flipsTouched == e.flip.size(), at << ": flips touched");
  for (uint32_t i = 0; i < t.flipsTouched; ++i) {
    uint32_t c = t.flipOrder[i];
    auto it = e.flip.find(c);
    CHECK(it != e.flip.end() && it->second == t.flipDistance[c],
          at << ": the flip distance of comparison " << c);
  }
}

void checkClear(const sea::FuzzTrace &t, const std::string &at) {
  bool clear = t.edgesTouched == 0 && t.gatesTouched == 0 &&
               t.cmpsTouched == 0 && t.flipsTouched == 0 &&
               t.pathHash == sea::kFuzzPathStart;
  for (uint8_t s : t.edgeSeen)
    clear &= s == 0;
  for (uint8_t s : t.gateSeen)
    clear &= s == 0;
  for (uint64_t n : t.cmpCount)
    clear &= n == 0;
  for (uint8_t s : t.flipSeen)
    clear &= s == 0;
  CHECK(clear, at << ": reset clears the trace");
}

void checkRuns(const sea::FuzzMap &m, sea::ProgramOp p, unsigned runs) {
  std::string at = "@" + p.getSymName().str();
  uint64_t events = 0;
  for (bool cmps : {true, false}) {
    sea::FuzzTrace trace;
    trace.allocate(m, cmps);
    Expected e;
    sea::RunOptions opts;
    opts.maxSteps = 200;
    opts.prints = false;
    opts.fuzzTrace = &trace;
    opts.onBlock = [&](Block *from, Block *to) {
      unsigned t = *m.blockId(to);
      int64_t f = from ? int64_t(*m.blockId(from)) : -1;
      unsigned edge = *m.edgeId(f, t);
      e.pathHash = sea::fuzzPathStep(e.pathHash, t);
      if (!llvm::is_contained(e.edgeOrder, edge))
        e.edgeOrder.push_back(edge);
    };
    opts.onAssume = [&](sea::AssumeOp a) {
      unsigned g = *m.gateId(a);
      if (!llvm::is_contained(e.gateOrder, g))
        e.gateOrder.push_back(g);
    };
    opts.onCmp = [&](Operation &op, ICmpPredicate pred, const APInt &a,
                     const APInt &b) {
      unsigned c = *m.cmpId(&op);
      if (!cmps)
        return;
      ++e.cmpCount[c * sea::kCmpBuckets + refBucket(pred, a, b)];
      if (m.cmps[c].role == sea::CmpRole::Assume)
        e.flip[c] = refFlip(pred, a, b, refHolds(pred, a, b));
    };
    for (unsigned k = 0; k < runs; ++k) {
      e = Expected();
      trace.reset();
      checkClear(trace, at);
      sea::InputSource src(sea::InputSource::Missing::Random, 2000 + k);
      sea::RunResult r = sea::interpret(p, src, opts);
      std::string where = at + " run " + std::to_string(k) +
                          (cmps ? " cmp" : " nocmp") + " status " +
                          sea::stringifyRunStatus(r.status).str();
      compare(trace, e, cmps, where);
      events += trace.edgesTouched + trace.gatesTouched + trace.cmpsTouched;
    }
    trace.reset();
    checkClear(trace, at);
  }
  llvm::outs() << "checked: @" << p.getSymName() << " runs=" << runs
               << " events=" << events << "\n";
}

} // namespace

int main(int argc, char **argv) {
  llvm::cl::list<std::string> files(llvm::cl::Positional,
                                    llvm::cl::desc("<file.mlir>..."));
  llvm::cl::opt<unsigned> runs(
      "runs", llvm::cl::init(64),
      llvm::cl::desc("interpreter runs per program (default 64)"));
  llvm::cl::ParseCommandLineOptions(argc, argv, "fuzz trace test\n");
  checkFunctions();
  MLIRContext ctx;
  ctx.loadDialect<sea::SeaDialect>();
  for (const std::string &file : files) {
    OwningOpRef<ModuleOp> module = parseSourceFile<ModuleOp>(file, &ctx);
    if (!module) {
      llvm::errs() << "cannot parse " << file << "\n";
      return 2;
    }
    for (sea::ProgramOp p : module->getOps<sea::ProgramOp>()) {
      std::string error;
      FailureOr<sea::FuzzMap> m = sea::FuzzMap::of(p, error);
      if (failed(m)) {
        llvm::outs() << "error: " << error << "\n";
        ++failures;
        continue;
      }
      checkRuns(*m, p, runs);
    }
  }
  llvm::outs() << "failures: " << failures << "\n";
  return failures ? 1 : 0;
}
