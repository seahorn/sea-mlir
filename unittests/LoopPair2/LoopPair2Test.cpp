// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- LoopPair2Test.cpp - the pair program of two loops ------------------===//
//
// Plain-main driver (no gtest). ORACLE (test/README.md): the loop write
// rule pair of two loops, pair=<h1>+<h2> (docs/design/LoopWriteRules.md,
// section 4.3, Theorem P2), on sampled runs. For a random program P with
// two loops over one pointer-indexed byte memory, L1 then L2 (L2's
// initial memory is L1's exit memory), where an iteration of L1 writes K1
// memsets of B1 bytes at offsets S1 * i + d1 + B1 * k, either in the body
// (after the head's test) or in the head before the test (so the iteration
// that exits writes too), and an iteration of L2 writes K2 memsets of B2
// bytes at S2 * j + d2 + B2 * k in its body, with the invariants i <= n
// and j <= n2, and for a run R of P on inputs I with T1 iterations of L1
// and T2 of L2 that continue:
//
//   (a) the pair program Q (sea-summarize-loops{pair=1+2}: the prefix,
//       copy A of L1's body from the fresh state a, copy B of L2's from b)
//       on I with A at the head state i = a of L1 (a <= T1, the exiting
//       one included) and B at j = b of L2 (b <= T2) fails
//       sea.pair.disjoint iff iteration a of L1 and iteration b of L2
//       write a common byte (an exiting iteration of L2 writes nothing; an
//       exiting one of L1 writes when L1 writes in its head), else it
//       halts; with A at i = T1 + 1 or B at j = T2 + 1 (outside the
//       invariants) Q blocks;
//   (b) the instrumented program P' (pair=1+2, instrument-only) on I fails
//       sea.loop.once iff R writes a byte twice (in L1, in L2, or in
//       both), else it halts with R's prints (the write-once claim over
//       both loops, threaded through L1's exits into L2);
//   (c) Theorem P2 on R: when neither loop alone writes a byte twice, P'
//       fails sea.loop.once iff Q fails for some pair (a, b) of R.
//
// Coverage that must occur: Q failing and halting, Q failing only with A
// at the exiting iteration of L1 (the exit routed to B is load-bearing),
// P' failing and halting, and (c) on runs where Q fails.
//
// Not covered here: a prefix with earlier loops, invariants that cut the
// head states of a run, invariants of different shapes in the two loops
// (B assuming L2's own: test/VC/loop-rules-pair2.test), L2's state
// continuing from L1's exit values (the VC test), updates between the
// loops, and L1's updates in a block that does not dominate every
// loop.next and loop.exit it reaches (refused,
// test/Transforms/loop-rules-pair2.mlir, with the other refusals).
//
// A third of the programs (by seed) write a shadow memory instead
// (sea.mem.nondet ... shadow; docs/design/LoopWriteRules.md, stage 9):
// the same property must hold for them, and the pair program's fresh
// states of that memory are shadow memories. Coverage that must
// occur: a pair program on a shadow memory that fails and one that halts.
//
// Prints `failures: N`.
//
//===----------------------------------------------------------------------===//

#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Interp/Interpreter.h"
#include "sea/Transforms/SummarizeLoops.h"

#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/MLIRContext.h"
#include "mlir/IR/Verifier.h"
#include "mlir/Parser/Parser.h"
#include "llvm/Support/raw_ostream.h"

#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

using namespace mlir;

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

/// The writes of one loop: K memsets of B bytes at S * i + d + B * k.
struct Tiles {
  int B = 1, K = 1, S = 1, d = 0;
  std::set<int> writes(int i) const {
    std::set<int> w;
    for (int k = 0; k < K; ++k)
      for (int t = 0; t < B; ++t)
        w.insert(S * i + d + B * k + t);
    return w;
  }
  /// the memsets at the insertion point: index %<iv>, memory %<mem>,
  /// results %<pfx><k>; returns the last memory
  std::string emit(std::string &s, const std::string &pfx,
                   const std::string &iv, const std::string &base,
                   std::string mem) const {
    s += "    %" + pfx + "len = sea.const " + std::to_string(B) +
         " : i64\n    %" + pfx + "v = sea.const 1 : i8\n";
    for (int k = 0; k < K; ++k) {
      std::string id = pfx + std::to_string(k);
      int off = d + B * k;
      if (S == 0)
        s += "    %p" + id + " = sea.ptr.index " + base +
             " [] strides [] offset " + std::to_string(off) +
             " : !sea.ptr<64>\n";
      else
        s += "    %p" + id + " = sea.ptr.index " + base + " [" + iv +
             "] strides [" + std::to_string(S) + "] offset " +
             std::to_string(off) + " : !sea.ptr<64>, i32\n";
      s += "    %w" + id + " = sea.memset " + mem + "[%p" + id + "], %" + pfx +
           "v, %" + pfx + "len inplace : !m\n";
      mem = "%w" + id;
    }
    return mem;
  }
};

struct Pair2Gen {
  std::mt19937_64 rng;
  explicit Pair2Gen(uint64_t seed) : rng(seed * 2862933555777941757ull + 3) {}
  int pick(int lo, int hi) { return lo + int(rng() % unsigned(hi - lo + 1)); }

  Tiles t1, t2;
  /// L1 writes in its head, before the test: the exiting iteration writes
  bool headWrites = false;
  /// n2 = n + e2
  int e2 = 0;

  std::string program() {
    t1 = {pick(1, 3), pick(1, 2), pick(0, 6), pick(0, 6)};
    t2 = {pick(1, 3), pick(1, 2), pick(0, 6), pick(0, 20)};
    headWrites = pick(0, 1);
    e2 = pick(0, 1);
    std::string s =
        "!m = !sea.mem<!sea.ptr<64>, i8>\nsea.program @e {\n"
        "  %nn = sea.nondet \"n\" [1] : i32\n"
        "  %three = sea.const 3 : i32\n"
        "  %n = sea.and %nn, %three : i32\n"
        "  %e2 = sea.const " +
        std::to_string(e2) +
        " : i32\n"
        "  %n2 = sea.add %n, %e2 : i32\n"
        "  %sz = sea.const 64 : i64\n"
        "  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>\n"
        "  %m0 = sea.mem.nondet \"m\" [3] : !m\n"
        "  %z = sea.const 0 : i32\n"
        "  sea.loop iter(%z, %m0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) "
        "exits [^mid] {\n"
        "  ^h(%i: i32, %m: !m, %n_: i32, %b: !sea.ptr<64>):\n";
    std::string exitMem = "%m", nextMem;
    if (headWrites) {
      exitMem = nextMem = t1.emit(s, "x", "%i", "%b", "%m");
      s += "    %lt = sea.icmp ult, %i, %n_ : i32\n"
           "    sea.cond_br %lt, ^body, ^o\n"
           "  ^body:\n";
    } else {
      s += "    %lt = sea.icmp ult, %i, %n_ : i32\n"
           "    sea.cond_br %lt, ^body, ^o\n"
           "  ^body:\n";
      nextMem = t1.emit(s, "x", "%i", "%b", "%m");
    }
    s += "    %c1 = sea.const 1 : i32\n"
         "    %i1 = sea.add %i, %c1 : i32\n"
         "    sea.loop.next %i1, " +
         nextMem +
         " : i32, !m\n"
         "  ^o:\n"
         "    sea.loop.exit 0 (" +
         exitMem +
         " : !m)\n"
         "  } inv {\n"
         "  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):\n"
         "    %ok = sea.icmp ule, %si, %sn : i32\n"
         "    sea.yield %ok\n"
         "  }\n"
         "^mid(%mm: !m):\n"
         "  sea.loop iter(%z, %mm : i32, !m) ins(%n2, %a : i32, "
         "!sea.ptr<64>) exits [^done] {\n"
         "  ^h(%j: i32, %m: !m, %n_: i32, %b: !sea.ptr<64>):\n"
         "    %lt = sea.icmp ult, %j, %n_ : i32\n"
         "    sea.cond_br %lt, ^body, ^o\n"
         "  ^body:\n";
    std::string m2 = t2.emit(s, "y", "%j", "%b", "%m");
    s += "    %c1 = sea.const 1 : i32\n"
         "    %j1 = sea.add %j, %c1 : i32\n"
         "    sea.loop.next %j1, " +
         m2 +
         " : i32, !m\n"
         "  ^o:\n"
         "    sea.loop.exit 0 (%m : !m)\n"
         "  } inv {\n"
         "  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):\n"
         "    %ok = sea.icmp ule, %si, %sn : i32\n"
         "    sea.yield %ok\n"
         "  }\n"
         "^done(%rm: !m):\n";
    for (int k = 0; k < 64; ++k) {
      std::string id = std::to_string(k);
      s += "  %q" + id + " = sea.ptr.index %a [] strides [] offset " + id +
           " : !sea.ptr<64>\n  %x" + id + " = sea.load %rm[%q" + id +
           "] : !m -> i8\n  sea.print \"c" + id + "\" %x" + id + " : i8\n";
    }
    s += "  sea.halt\n}\n";
    return s;
  }

  /// the bytes head state a of L1 writes (T1: the exiting one)
  std::set<int> writes1(int a, int T1) const {
    return a < T1 || headWrites ? t1.writes(a) : std::set<int>();
  }
  /// the bytes head state b of L2 writes (T2: the exiting one, none)
  std::set<int> writes2(int b, int T2) const {
    return b < T2 ? t2.writes(b) : std::set<int>();
  }
};

bool meet(const std::set<int> &x, const std::set<int> &y) {
  return llvm::any_of(x, [&](int v) { return y.count(v); });
}

uint64_t mix(uint64_t h) {
  h ^= h >> 31;
  h *= 0xD6E8FEB86659FD93ull;
  return h ^ (h >> 32);
}

/// The inputs: n and the initial memory's cells from the seed; for Q, the
/// fresh states of A and B (i, j; their memories: any content).
class Source : public sea::NondetSource {
public:
  explicit Source(uint64_t seed) : seed(seed) {}
  std::optional<uint64_t> aI, bI;

  FailureOr<llvm::APInt> get(sea::NondetOp op, sea::SiteCtx,
                             std::string &origin, std::string &err) override {
    origin = "oracle";
    unsigned w = op.getType().getIntOrFloatBitWidth();
    std::optional<uint64_t> fresh;
    if (op.getCallee() == "sea.pair.a.state")
      fresh = aI;
    else if (op.getCallee() == "sea.pair.b.state")
      fresh = bI;
    else
      return llvm::APInt(64, mix(seed * 0x9E3779B97F4A7C15ull + op.getSite()))
          .trunc(w);
    if (!fresh) {
      err = "no value for a pair state";
      return failure();
    }
    return llvm::APInt(w, *fresh);
  }
  FailureOr<llvm::APInt> getCell(Operation *siteOp, sea::SiteCtx,
                                 const llvm::APInt &addr, StringRef,
                                 unsigned cellWidth, std::string &origin,
                                 std::string &) override {
    origin = "oracle";
    uint64_t tag = isa<sea::MemNondetOp>(siteOp) &&
                           cast<sea::MemNondetOp>(siteOp).getName() != "m"
                       ? 77
                       : 0;
    // a shadow memory's cell key is wider than 64 bits (object, offset)
    uint64_t at = addr.getBitWidth() > 64 ? uint64_t(llvm::hash_value(addr))
                                          : addr.getZExtValue();
    return llvm::APInt(cellWidth, mix(seed * 31 + tag + 1000 * at) % 16);
  }

private:
  uint64_t seed;
};

struct Run {
  std::string status, assertName;
  std::vector<std::string> prints;
  /// the last value of each loop head's argument 0: the state it exits
  /// from
  std::optional<llvm::APInt> last1, last2;
  std::string show() const {
    std::string s = "status=" + status + " assert=" + assertName + "\n";
    for (const std::string &p : prints)
      s += "  " + p + "\n";
    return s;
  }
};

Run run(sea::ProgramOp p, Source &src, Block *head1, Block *head2) {
  sea::RunOptions o;
  o.maxSteps = 200000;
  Run out;
  if (head1)
    o.onValue = [&](Value v, const llvm::APInt &val) {
      if (auto arg = dyn_cast<BlockArgument>(v);
          arg && arg.getArgNumber() == 0) {
        if (arg.getOwner() == head1)
          out.last1 = val;
        if (arg.getOwner() == head2)
          out.last2 = val;
      }
    };
  sea::RunResult r = sea::interpret(p, src, o);
  out.status = sea::stringifyRunStatus(r.status).str();
  if (r.assertLoc)
    if (auto n = sea::locNameOf(*r.assertLoc))
      out.assertName = *n;
  for (const sea::PrintRecord &pr : r.prints)
    out.prints.push_back(pr.text);
  return out;
}

sea::ProgramOp programNamed(ModuleOp m, StringRef name) {
  for (sea::ProgramOp p : m.getOps<sea::ProgramOp>())
    if (p.getSymName() == name)
      return p;
  return nullptr;
}

/// `text` with pair=1+2 (instrument-only, or summarized with the pair
/// program); null on failure.
OwningOpRef<ModuleOp> withRules(MLIRContext &ctx, const std::string &text,
                                bool instrumentOnly, unsigned seed) {
  OwningOpRef<ModuleOp> m = parseSourceString<ModuleOp>(text, &ctx);
  if (!m)
    return nullptr;
  sea::ProgramOp q = programNamed(*m, "e");
  Builder b(&ctx);
  unsigned k = 0;
  q.walk<WalkOrder::PreOrder>([&](sea::LoopOp l) {
    l.getHead().getTerminator()->setAttr(
        "sea.block_ids", b.getStrArrayAttr({std::to_string(++k)}));
  });
  sea::SummarizeOptions opts;
  opts.instrumentOnly = instrumentOnly;
  opts.stripMarkers = !instrumentOnly;
  opts.pairs.push_back({"1", "2"});
  FailureOr<sea::SummarizeCounts> n = sea::summarizeLoops(q, opts);
  CHECK(succeeded(n) && n->ruled == 2 && n->ruleErrors == 0 &&
            n->summarized == (instrumentOnly ? 0u : 2u) &&
            n->pairPrograms == (instrumentOnly ? 0u : 1u),
        "seed " << seed << ": summarizeLoops (instrument-only="
                << instrumentOnly << ")\n"
                << text);
  if (failed(n))
    return nullptr;
  CHECK(succeeded(verify(*m)), "seed " << seed << ": the rewritten program "
                                       << "does not verify\n"
                                       << text);
  return m;
}

} // namespace

int main() {
  MLIRContext ctx;
  ctx.loadDialect<sea::SeaDialect>();
  ctx.printOpOnDiagnostic(true);

  const unsigned kPrograms = 150, kInputs = 4;
  unsigned shadowFails = 0, shadowHalts = 0;
  unsigned runs = 0, pairs = 0, pairFails = 0, pairHalts = 0, blocked = 0,
           exitOnly = 0, theorem = 0;
  std::map<std::string, unsigned> claim;
  for (unsigned seed = 0; seed < kPrograms; ++seed) {
    Pair2Gen g(seed);
    std::string text = g.program();
    // a third of the programs write a shadow memory (from the seed: the
    // generator's choices stay those of the data programs)
    const bool shadow = seed % 3 == 2;
    if (shadow) {
      std::string from = "sea.mem.nondet \"m\" [3] : !m";
      text.replace(text.find(from), from.size(),
                   "sea.mem.nondet \"m\" [3] shadow : !m");
    }
    OwningOpRef<ModuleOp> orig = parseSourceString<ModuleOp>(text, &ctx);
    CHECK(orig && succeeded(verify(*orig)),
          "seed " << seed << ": the generated program does not verify\n"
                  << text);
    if (!orig)
      continue;
    OwningOpRef<ModuleOp> inst = withRules(ctx, text, true, seed);
    OwningOpRef<ModuleOp> sum = withRules(ctx, text, false, seed);
    if (!inst || !sum)
      continue;
    sea::ProgramOp p = programNamed(*orig, "e");
    sea::ProgramOp pq = programNamed(*sum, "e.pair.1.2");
    // the fresh states of the written memory: a shadow memory iff it is one
    if (pq)
      pq.walk([&](sea::MemNondetOp mn) {
        if (mn.getName().starts_with("sea.pair."))
          CHECK(mn.getShadow() == shadow,
                "seed " << seed << ": a fresh state of the pair program is "
                        << (shadow ? "no" : "a") << " shadow memory");
      });
    CHECK(pq && !sea::findLoopOp(pq),
          "seed " << seed << ": no pair program, or a loop left in it");
    if (!pq)
      continue;
    SmallVector<Block *> heads;
    p.walk<WalkOrder::PreOrder>(
        [&](sea::LoopOp l) { heads.push_back(&l.getHead()); });

    for (unsigned in = 0; in < kInputs; ++in) {
      uint64_t s = seed * 100 + in;
      Source src(s);
      Run r = run(p, src, heads[0], heads[1]);
      ++runs;
      CHECK(r.status == "halted" && r.last1 && r.last2 && r.prints.size() == 64,
            "seed " << seed << " input " << in << ": P\n"
                    << r.show() << text);
      if (r.status != "halted" || !r.last1 || !r.last2)
        continue;
      int T1 = int(r.last1->getZExtValue());
      int T2 = int(r.last2->getZExtValue());
      // double writes of R: within L1, within L2, between them
      bool twice1 = false, twice2 = false, across = false;
      {
        std::set<int> seen;
        for (int a = 0; a <= T1; ++a)
          for (int x : g.writes1(a, T1))
            twice1 |= !seen.insert(x).second;
        // one iteration of a loop writes disjoint memsets (d + B * k)
        std::set<int> seen2;
        for (int b = 0; b <= T2; ++b)
          for (int x : g.writes2(b, T2)) {
            twice2 |= !seen2.insert(x).second;
            across |= seen.count(x) > 0;
          }
      }
      bool someFails = false, failsBeforeExit = false;
      // (a) every pair of head states, and one past each
      for (int a = 0; a <= T1 + 1; ++a)
        for (int b = 0; b <= T2 + 1; ++b) {
          Source qs(s);
          qs.aI = uint64_t(a);
          qs.bI = uint64_t(b);
          Run q = run(pq, qs, nullptr, nullptr);
          ++pairs;
          if (a == T1 + 1 || b == T2 + 1) {
            CHECK(q.status == "assume-blocked",
                  "seed " << seed << " input " << in << " pair (" << a << ", "
                          << b << "): Q passes a state outside Inv\n"
                          << q.show() << text);
            ++blocked;
            continue;
          }
          bool common = meet(g.writes1(a, T1), g.writes2(b, T2));
          bool fails = q.status == "assert-failed";
          someFails |= fails;
          failsBeforeExit |= fails && a < T1;
          pairFails += fails;
          pairHalts += q.status == "halted";
          shadowFails += shadow && fails;
          shadowHalts += shadow && q.status == "halted";
          CHECK((fails && q.assertName == "sea.pair.disjoint") ||
                    (!fails && q.status == "halted"),
                "seed " << seed << " input " << in << " pair (" << a << ", "
                        << b << "): Q ends other than at its assert or halt\n"
                        << q.show() << text);
          CHECK(fails == common, "seed " << seed << " input " << in << " pair ("
                                         << a << ", " << b
                                         << "): Q fails=" << fails
                                         << ", the iterations write a common "
                                         << "byte=" << common << "\n"
                                         << q.show() << text);
        }
      exitOnly += someFails && !failsBeforeExit;
      // (b) the instrumented program
      Source src2(s);
      Run c = run(programNamed(*inst, "e"), src2, nullptr, nullptr);
      bool twice = twice1 || twice2 || across;
      if (!twice)
        CHECK(c.status == "halted" && c.prints == r.prints,
              "seed " << seed << " input " << in << ": P' differs from P\n"
                      << c.show() << "--- P\n"
                      << r.show() << text);
      else
        CHECK(c.status == "assert-failed" && c.assertName == "sea.loop.once",
              "seed " << seed << " input " << in
                      << ": P' should fail sea.loop.once\n"
                      << c.show() << text);
      ++claim[c.assertName.empty() ? c.status : c.assertName];
      // (c) Theorem P2 on the run
      if (!twice1 && !twice2) {
        CHECK(someFails == (c.assertName == "sea.loop.once"),
              "seed " << seed << " input " << in
                      << ": Q fails on a pair of R iff P' fails "
                      << "sea.loop.once\n"
                      << c.show() << text);
        theorem += someFails;
      }
    }
  }
  llvm::outs() << "programs: " << kPrograms << "\nruns: " << runs
               << "\npairs: " << pairs << " (fail: " << pairFails
               << ", halt: " << pairHalts << ", blocked: " << blocked
               << ")\nfails only at L1's exit: " << exitOnly
               << "\ntheorem runs with a failing pair: " << theorem << "\n";
  for (auto &[k, v] : claim)
    llvm::outs() << "instrumented " << k << ": " << v << "\n";
  CHECK(pairFails > 0 && pairHalts > 0 && blocked > 0 && exitOnly > 0 &&
            theorem > 0 && claim["sea.loop.once"] > 0 && claim["halted"] > 0 &&
            shadowFails > 0 && shadowHalts > 0,
        "coverage");
  llvm::outs() << "shadow: pair fails: " << shadowFails
               << ", halts: " << shadowHalts << "\n";
  llvm::outs() << "failures: " << failures << "\n";
  return failures ? 1 : 0;
}
