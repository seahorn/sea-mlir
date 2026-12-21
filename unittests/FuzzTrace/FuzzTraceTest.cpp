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
#include "sea/Interp/FuzzGuidance.h"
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
    if (w <= 64) {
      CHECK(sea::fuzzCmpBucket64(p, a.getZExtValue(), b.getZExtValue(), w) ==
                bucket,
            "bucket64 " << sea::stringifyICmpPredicate(p) << " w=" << w);
      // only the low `width` bits are read: sign-extended operands too
      CHECK(sea::fuzzCmpBucket64(p, a.sext(64).getZExtValue(),
                                 b.sext(64).getZExtValue(), w) == bucket,
            "bucket64 sext " << sea::stringifyICmpPredicate(p) << " w=" << w);
    }
    for (bool holds : {false, true}) {
      uint64_t flip = refFlip(p, a, b, holds);
      CHECK(sea::fuzzFlipDistance(p, a, b, holds) == flip,
            "flip " << sea::stringifyICmpPredicate(p) << " w=" << w
                    << " holds=" << holds);
      if (w <= 64) {
        CHECK(sea::fuzzFlipDistance64(p, a.getZExtValue(), b.getZExtValue(), w,
                                      holds) == flip,
              "flip64 " << sea::stringifyICmpPredicate(p) << " w=" << w
                        << " holds=" << holds);
        CHECK(sea::fuzzFlipDistance64(p, a.sext(64).getZExtValue(),
                                      b.sext(64).getZExtValue(), w,
                                      holds) == flip,
              "flip64 sext " << sea::stringifyICmpPredicate(p) << " w=" << w
                             << " holds=" << holds);
      }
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
  CHECK(t.edgesTaken().vec() == e.edgeOrder, at << ": edges in order");
  CHECK(t.assumesPassed().vec() == e.gateOrder, at << ": assumes in order");
  CHECK(t.pathHash() == e.pathHash, at << ": path hash");
  if (!cmps) {
    CHECK(t.bucketsHit().empty() && t.flipsRecorded().empty(),
          at << ": no comparison events with comparison coverage off");
    return;
  }
  CHECK(t.bucketsHit().size() == e.cmpCount.size(), at << ": buckets touched");
  for (uint32_t slot : t.bucketsHit()) {
    auto it = e.cmpCount.find(slot);
    CHECK(it != e.cmpCount.end() && it->second == t.bucketCount(slot),
          at << ": the count of slot " << slot);
  }
  CHECK(t.flipsRecorded().size() == e.flip.size(), at << ": flips touched");
  for (uint32_t c : t.flipsRecorded()) {
    auto it = e.flip.find(c);
    CHECK(it != e.flip.end() && t.flip(c) == std::optional(it->second),
          at << ": the flip distance of comparison " << c);
  }
}

/// After reset(): nothing touched, every count and flip distance cleared.
void checkClear(const sea::FuzzTrace &t, const std::string &at) {
  bool clear = t.edgesTaken().empty() && t.assumesPassed().empty() &&
               t.bucketsHit().empty() && t.flipsRecorded().empty() &&
               t.pathHash() == sea::kFuzzPathStart;
  if (t.cmps())
    for (unsigned c = 0; c < t.map().cmps.size(); ++c) {
      clear &= !t.flip(c).has_value();
      for (unsigned k = 0; k < sea::kCmpBuckets; ++k)
        clear &= t.bucketCount(c * sea::kCmpBuckets + k) == 0;
    }
  CHECK(clear, at << ": reset clears the trace");
}

void checkRuns(const sea::FuzzMap &m, sea::ProgramOp p, unsigned runs) {
  std::string at = "@" + p.getSymName().str();
  uint64_t events = 0;
  for (bool cmps : {true, false}) {
    sea::FuzzTrace trace(m, cmps);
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
      events += trace.edgesTaken().size() + trace.assumesPassed().size() +
                trace.bucketsHit().size();
    }
    trace.reset();
    checkClear(trace, at);
  }
  llvm::outs() << "checked: @" << p.getSymName() << " runs=" << runs
               << " events=" << events << "\n";
}

//===- The shape checks of FuzzGuidance::absorb
//----------------------------===//

// Gates: 0 an axiom instance, 1 an assume, 2 a sea.unreachable.
// Comparisons: 0 and 1 role assume, 2 role branch. Edges: 0 (-1, 0),
// 1 (0, 1), 2 (0, 2).
const char *kShapeProgram = R"mlir(
sea.program @shape attributes {sea.axioms = ["ax"]} {
  %x = sea.nondet "x" [1] : i8
  %z = sea.const 0 : i8
  %ge = sea.icmp uge, %x, %z : i8
  sea.assume %ge {sea.axiom = "ax"}
  %c = sea.icmp ule, %z, %x : i8
  sea.assume %c
  %b = sea.icmp eq, %x, %z : i8
  sea.cond_br %b, ^u, ^h
^u:
  sea.unreachable
^h:
  sea.halt
}
)mlir";

/// absorb of a trace that `record` builds and of `end` is refused with
/// `fuzz.trace-invalid: <tag>:`, or accepted when `tag` is empty.
void expectAbsorb(sea::FuzzGuidance &g, const sea::FuzzTrace &t,
                  const sea::FuzzTrialEnd &end, const std::string &tag,
                  const std::string &what) {
  std::string error;
  FailureOr<sea::FuzzTrialFeedback> fb = g.absorb(t, end, error);
  if (tag.empty()) {
    CHECK(succeeded(fb), what << ": accepted, got '" << error << "'");
    return;
  }
  CHECK(failed(fb) && llvm::StringRef(error).starts_with(
                          "fuzz.trace-invalid: " + tag + ":"),
        what << ": refused as " << tag << ", got '" << error << "'");
}

void checkShapes(MLIRContext &ctx) {
  OwningOpRef<ModuleOp> module =
      parseSourceString<ModuleOp>(kShapeProgram, &ctx);
  CHECK(module, "the shape program parses");
  if (!module)
    return;
  sea::ProgramOp p = *module->getOps<sea::ProgramOp>().begin();
  std::string error;
  FailureOr<sea::FuzzMap> m = sea::FuzzMap::of(p, error),
                          other = sea::FuzzMap::of(p, error);
  CHECK(succeeded(m) && succeeded(other) && m->gates.size() == 3 &&
            m->cmps.size() == 3 && m->edges.size() == 3 && m->gates[0].axiom &&
            m->gates[1].assume && !m->gates[2].assume &&
            m->cmps[2].role == sea::CmpRole::Branch,
        "the shape program's map");
  if (failed(m) || failed(other))
    return;
  sea::FuzzGuidance g(*m, {/*cmpCoverage=*/true, sea::kKeepBlocks});
  auto endOf = [](sea::RunStatus st, std::optional<unsigned> gate) {
    sea::FuzzTrialEnd e;
    e.status = st;
    e.gate = gate;
    return e;
  };
  sea::FuzzTrialEnd halted = endOf(sea::RunStatus::Halted, std::nullopt);
  {
    sea::FuzzTrace t(*other, true);
    t.enter(0);
    expectAbsorb(g, t, halted, "map", "a trace of another map");
  }
  {
    sea::FuzzTrace t(*m, false);
    t.enter(0);
    expectAbsorb(g, t, halted, "cmps", "comparison coverage off");
  }
  sea::FuzzTrace t(*m, true);
  expectAbsorb(g, t, halted, "entry", "no block entered, halted");
  t.enter(1);
  expectAbsorb(g, t, halted, "entry", "the first edge is not 0");
  t.reset();
  t.enter(0);
  t.passAssume(2);
  expectAbsorb(g, t, halted, "pass", "a sea.unreachable gate passed");
  t.reset();
  t.enter(0);
  t.distance(2, 5);
  expectAbsorb(g, t, halted, "distance", "a branch comparison's distance");
  t.reset();
  t.enter(0);
  expectAbsorb(g, t, endOf(sea::RunStatus::Halted, 1u), "gate",
               "a gate for halted");
  expectAbsorb(g, t, endOf(sea::RunStatus::AssumeBlocked, std::nullopt), "gate",
               "no gate for assume-blocked");
  expectAbsorb(g, t, endOf(sea::RunStatus::AssumeBlocked, 3u), "gate",
               "a gate out of range");
  expectAbsorb(g, t, endOf(sea::RunStatus::AssumeBlocked, 0u), "gate",
               "an axiom instance blocking");
  // nothing was read so far: the first accepted trial is trial 1 and
  // reaches block 0 first
  sea::FuzzReport before;
  g.fillReport(before);
  CHECK(before.blocksHit == 0 && before.paths == 0,
        "a refused trace changes nothing");
  // well-formed: a sea.unreachable gate blocks; an error before the entry
  // block enters none
  t.reset();
  t.enter(0);
  t.passAssume(0);
  t.passAssume(1);
  t.distance(1, 7);
  t.enter(1);
  expectAbsorb(g, t, endOf(sea::RunStatus::AssumeBlocked, 2u), "",
               "blocked at sea.unreachable");
  t.reset();
  expectAbsorb(g, t, endOf(sea::RunStatus::Error, std::nullopt), "",
               "an error before the entry block");
  sea::FuzzReport after;
  g.fillReport(after);
  CHECK(after.blocksHit == 2 && after.frontierTrial == 1 &&
            after.frontierDeepest == 2 && after.gates[2].blocked == 1,
        "the accepted traces are read");
  llvm::outs() << "shapes: checked\n";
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
  checkShapes(ctx);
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
