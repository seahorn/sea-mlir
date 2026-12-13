// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- LoopPairTest.cpp - the pair program on pairs of iterations ---------===//
//
// Plain-main driver (no gtest). ORACLE (test/README.md): the loop write
// rule pair of one loop (docs/design/LoopWriteRules.md, section 4.3), on
// sampled runs. For a random loop P over a pointer-indexed byte memory
// whose straight-line body writes K memsets of B bytes per iteration, out
// of order, at offsets S * i + d + B * j, with the invariant i <= n (it
// holds on every head state) and a rank function, and for a run R of P on
// inputs I with T iterations that continue:
//
//   (a) the pair program Q (sea-summarize-loops{pair}: the program's
//       prefix, copy A from the fresh state a, copy B from the fresh state
//       b) on I with A's state = the head state of iteration a < T and B's
//       = that of iteration b != a, b <= T: if rank(a) <u rank(b), Q fails
//       sea.pair.disjoint iff iterations a and b of R write a common byte
//       (the write sets computed from the generator's offsets: the marks
//       of A are its writes, B's checks cover its writes, a write of an
//       unchanged value counts); otherwise (b before a, or a rank that does
//       not grow) Q blocks at its rank assumptions; and B at i = T + 1 (no
//       head state, outside Inv) blocks at B's Inv;
//   (b) the instrumented loop P' (pair, instrument-only) on I fails
//       sea.loop.rank iff rank does not grow along R, else sea.loop.once
//       iff R writes a byte twice (in two iterations or in one), else it
//       halts with R's prints (the write-once claim and the rank
//       obligation);
//   (c) Theorem P on R: when P' passes sea.loop.rank and no iteration of R
//       writes a byte twice (distinct's part), P' fails sea.loop.once iff
//       Q fails for some pair (a, b) of R.
//
// Mutations (a part of the programs): a tile stride one too short (the
// tiles of consecutive iterations overlap by a byte), a memset one byte
// out of its tile (into the next one), stride 0 (every iteration writes
// the same bytes, with the same value), and a rank that does not grow
// (rank 0) on overlapping tiles. Coverage that must occur: each mutation
// on some run with at least two iterations; Q failing and halting; P'
// failing sea.loop.once and sea.loop.rank; and a run with a double write
// on which Q blocks for every pair (rank 0): the rank obligation is
// load-bearing.
//
// Not covered here: a prefix with earlier loops (summarized in Q) and an
// invariant that cuts the head states of a run; the VC tests cover them
// (test/VC/loop-rules-pair.test).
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
#include "mlir/IR/SymbolTable.h"
#include "mlir/IR/Verifier.h"
#include "mlir/Parser/Parser.h"
#include "llvm/Support/raw_ostream.h"

#include <algorithm>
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

enum Mutation { None, Short, Far, Same, Flat };

const char *mutationName(Mutation m) {
  switch (m) {
  case None:
    return "none";
  case Short:
    return "short-stride";
  case Far:
    return "far";
  case Same:
    return "stride-0";
  case Flat:
    return "flat-rank";
  }
  return "?";
}

/// A random pair loop: per iteration K memsets of B bytes of value V at
/// S * i + d + B * j (j = 0..K-1, a random order); the rank 2 * i + c.
struct PairGen {
  std::mt19937_64 rng;
  explicit PairGen(uint64_t seed) : rng(seed * 6364136223846793005ull + 7) {}
  int pick(int lo, int hi) { return lo + int(rng() % unsigned(hi - lo + 1)); }

  int B = 1, K = 1, L = 1, S = 1, d = 0, V = 1, c = 0;
  int victim = -1; // Far: the block one byte out of its tile
  Mutation mut = None;

  std::string program() {
    B = pick(1, 3);
    K = pick(1, 3);
    L = B * K;
    d = pick(0, 4);
    V = pick(1, 9);
    c = pick(0, 3);
    int r = pick(0, 8);
    mut = r < 4 || r > 7 ? None : Mutation(r - 3);
    if (mut == Short && L < 2)
      mut = None;
    S = mut == Short || mut == Flat ? L - 1 : mut == Same ? 0 : L;
    if (mut == Flat && L < 2)
      S = 0;
    victim = mut == Far ? pick(0, K - 1) : -1;
    std::vector<int> order(K);
    for (int j = 0; j < K; ++j)
      order[j] = j;
    std::shuffle(order.begin(), order.end(), rng);

    std::string s =
        "!m = !sea.mem<!sea.ptr<64>, i8>\nsea.program @e {\n"
        "  %nn = sea.nondet \"n\" [1] : i32\n"
        "  %three = sea.const 3 : i32\n"
        "  %n = sea.and %nn, %three : i32\n"
        "  %sz = sea.const 64 : i64\n"
        "  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>\n"
        "  %m0 = sea.mem.nondet \"m\" [3] : !m\n"
        "  %z = sea.const 0 : i32\n"
        "  sea.loop iter(%z, %m0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) "
        "exits [^done] {\n"
        "  ^h(%i: i32, %m: !m, %n_: i32, %b: !sea.ptr<64>):\n"
        "    %lt = sea.icmp ult, %i, %n_ : i32\n"
        "    sea.cond_br %lt, ^body, ^o\n"
        "  ^body:\n"
        "    %len = sea.const " +
        std::to_string(B) +
        " : i64\n"
        "    %vv = sea.const " +
        std::to_string(V) + " : i8\n";
    std::string mem = "%m";
    for (int q = 0; q < K; ++q) {
      int j = order[q];
      std::string id = std::to_string(q);
      // stride 0: an index-free sea.ptr.index (a stride of 0 is no
      // stride)
      if (S == 0)
        s += "    %p" + id + " = sea.ptr.index %b [] strides [] offset " +
             std::to_string(offsetOf(j)) + " : !sea.ptr<64>\n";
      else
        s += "    %p" + id + " = sea.ptr.index %b [%i] strides [" +
             std::to_string(S) + "] offset " + std::to_string(offsetOf(j)) +
             " : !sea.ptr<64>, i32\n";
      s += "    %w" + id + " = sea.memset " + mem + "[%p" + id +
           "], %vv, %len inplace : !m\n";
      mem = "%w" + id;
    }
    s += "    %c1 = sea.const 1 : i32\n"
         "    %i1 = sea.add %i, %c1 : i32\n"
         "    sea.loop.next %i1, " +
         mem +
         " : i32, !m\n"
         "  ^o:\n"
         "    sea.loop.exit 0 (%i, %m : i32, !m)\n"
         "  } inv {\n"
         "  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):\n"
         "    %ok = sea.icmp ule, %si, %sn : i32\n"
         "    sea.yield %ok\n"
         "  }\n"
         "^done(%ri: i32, %rm: !m):\n";
    for (int k = 0; k < 64; ++k) {
      std::string id = std::to_string(k);
      s += "  %q" + id + " = sea.ptr.index %a [] strides [] offset " + id +
           " : !sea.ptr<64>\n  %x" + id + " = sea.load %rm[%q" + id +
           "] : !m -> i8\n  sea.print \"c" + id + "\" %x" + id + " : i8\n";
    }
    s += "  sea.halt\n}\n";
    return s;
  }

  /// the offset of block j from S * i
  int offsetOf(int j) const { return d + B * j + (j == victim ? 1 : 0); }

  /// the bytes iteration i writes
  std::set<int> writes(int i) const {
    std::set<int> w;
    for (int j = 0; j < K; ++j)
      for (int t = 0; t < B; ++t)
        w.insert(S * i + offsetOf(j) + t);
    return w;
  }
  bool overlap(int a, int b) const {
    std::set<int> wa = writes(a), wb = writes(b);
    return llvm::any_of(wa, [&](int x) { return wb.count(x); });
  }
  /// iteration i writes a byte twice (a block moved into the next one):
  /// the write-once claim sees it, pair does not (distinct's part)
  bool selfOverlap(int i) const {
    std::set<int> w;
    for (int j = 0; j < K; ++j)
      for (int t = 0; t < B; ++t)
        if (!w.insert(S * i + offsetOf(j) + t).second)
          return true;
    return false;
  }
  bool flat() const { return mut == Flat; }
  /// the rank of iteration i: 2 * i + c, or 0
  uint64_t rank(int i) const { return flat() ? 0 : uint64_t(2 * i + c); }

  std::string defs() const {
    std::string s = "sea.func @e.loop.1.rank(%i: i32, %n: i32) -> i64 {\n";
    if (flat())
      s += "  %r = sea.const 0 : i64\n";
    else
      s += "  %w = sea.zext %i : i32 to i64\n"
           "  %two = sea.const 2 : i64\n"
           "  %c = sea.const " +
           std::to_string(c) +
           " : i64\n"
           "  %x = sea.mul %w, %two : i64\n"
           "  %r = sea.add %x, %c : i64\n";
    s += "  sea.return %r : i64\n}\n";
    return s;
  }
};

uint64_t mix(uint64_t h) {
  h ^= h >> 31;
  h *= 0xD6E8FEB86659FD93ull;
  return h ^ (h >> 32);
}

/// The inputs: n and the initial memory's cells from the seed; for Q, the
/// fresh states of A and B (i; their memories: any content).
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
  /// the last value of the head's argument 0 (i): the state the run exits
  /// from, T
  std::optional<llvm::APInt> lastI;
  std::string show() const {
    std::string s = "status=" + status + " assert=" + assertName + "\n";
    for (const std::string &p : prints)
      s += "  " + p + "\n";
    return s;
  }
};

Run run(sea::ProgramOp p, Source &src, Block *head) {
  sea::RunOptions o;
  o.maxSteps = 200000;
  Run out;
  if (head)
    o.onValue = [&](Value v, const llvm::APInt &val) {
      if (auto arg = dyn_cast<BlockArgument>(v);
          arg && arg.getOwner() == head && arg.getArgNumber() == 0)
        out.lastI = val;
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

/// `text` with pair on head 1 (instrument-only, or summarized with the
/// pair program) and the declarations replaced by `defs`; null on failure.
OwningOpRef<ModuleOp> withRules(MLIRContext &ctx, const std::string &text,
                                const std::string &defs, bool instrumentOnly,
                                unsigned seed) {
  OwningOpRef<ModuleOp> m = parseSourceString<ModuleOp>(text, &ctx);
  if (!m)
    return nullptr;
  sea::ProgramOp q = programNamed(*m, "e");
  Builder b(&ctx);
  q.walk([&](sea::LoopOp l) {
    l.getHead().getTerminator()->setAttr("sea.block_ids",
                                         b.getStrArrayAttr({"1"}));
  });
  sea::SummarizeOptions opts;
  opts.instrumentOnly = instrumentOnly;
  opts.stripMarkers = !instrumentOnly;
  opts.rules["1"].pair = true;
  FailureOr<sea::SummarizeCounts> n = sea::summarizeLoops(q, opts);
  CHECK(succeeded(n) && n->ruled == 1 && n->ruleErrors == 0 &&
            n->summarized == (instrumentOnly ? 0u : 1u) &&
            n->pairPrograms == (instrumentOnly ? 0u : 1u),
        "seed " << seed << ": summarizeLoops (instrument-only="
                << instrumentOnly << ")\n"
                << text);
  if (failed(n))
    return nullptr;
  OwningOpRef<ModuleOp> d = parseSourceString<ModuleOp>(defs, &ctx);
  for (sea::FuncOp f : llvm::make_early_inc_range(d->getOps<sea::FuncOp>())) {
    if (Operation *decl = SymbolTable::lookupSymbolIn(*m, f.getSymName()))
      decl->erase();
    f->moveBefore(m->getBody(), m->getBody()->end());
  }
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
  unsigned invBlocked = 0, runs = 0, pairs = 0, pairFails = 0, pairHalts = 0,
           pairBlocked = 0, blindRuns = 0;
  std::map<std::string, unsigned> claim;
  std::map<std::string, unsigned> mutations, mutationsLong;
  for (unsigned seed = 0; seed < kPrograms; ++seed) {
    PairGen g(seed);
    std::string text = g.program();
    // a third of the programs write a shadow memory (from the seed: the
    // generator's choices stay those of the data programs)
    const bool shadow = seed % 3 == 2;
    if (shadow) {
      std::string from = "sea.mem.nondet \"m\" [3] : !m";
      text.replace(text.find(from), from.size(),
                   "sea.mem.nondet \"m\" [3] shadow : !m");
    }
    std::string defs = g.defs();
    ++mutations[mutationName(g.mut)];
    OwningOpRef<ModuleOp> orig = parseSourceString<ModuleOp>(text, &ctx);
    CHECK(orig && succeeded(verify(*orig)),
          "seed " << seed << ": the generated program does not verify\n"
                  << text);
    if (!orig)
      continue;
    OwningOpRef<ModuleOp> inst = withRules(ctx, text, defs, true, seed);
    OwningOpRef<ModuleOp> sum = withRules(ctx, text, defs, false, seed);
    if (!inst || !sum)
      continue;
    sea::ProgramOp p = programNamed(*orig, "e");
    sea::ProgramOp pq = programNamed(*sum, "e.pair.1");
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
    Block *head = nullptr;
    p.walk([&](sea::LoopOp l) { head = &l.getHead(); });

    for (unsigned in = 0; in < kInputs; ++in) {
      uint64_t s = seed * 100 + in;
      Source src(s);
      Run r = run(p, src, head);
      ++runs;
      CHECK(r.status == "halted" && r.lastI && r.prints.size() == 64,
            "seed " << seed << " input " << in << ": P\n"
                    << r.show() << text);
      if (r.status != "halted" || !r.lastI)
        continue;
      int T = int(r.lastI->getZExtValue());
      mutationsLong[mutationName(g.mut)] += T >= 2;
      bool rankGrows = true, doubleWrite = false, someFails = false,
           selfWrite = false;
      for (int a = 0; a < T; ++a)
        selfWrite |= g.selfOverlap(a);
      for (int a = 0; a + 1 <= T; ++a)
        rankGrows &= g.rank(a) < g.rank(a + 1);
      // (a) every pair of iterations of R
      for (int a = 0; a < T; ++a)
        for (int b = 0; b <= T + 1; ++b) {
          if (b == a)
            continue;
          bool common = b < T && g.overlap(a, b);
          doubleWrite |= common;
          Source qs(s);
          qs.aI = uint64_t(a);
          qs.bI = uint64_t(b);
          Run q = run(pq, qs, nullptr);
          ++pairs;
          // b = T + 1 is no head state of R: Inv (i <= n) excludes it
          if (b == T + 1) {
            CHECK(q.status == "assume-blocked",
                  "seed " << seed << " input " << in << " pair (" << a << ", "
                          << b << "): Q passes a B state outside Inv\n"
                          << q.show() << text);
            ++invBlocked;
            continue;
          }
          if (g.rank(a) >= g.rank(b)) {
            CHECK(q.status == "assume-blocked",
                  "seed " << seed << " input " << in << " pair (" << a << ", "
                          << b << "): Q passes a pair with rank(a) >= "
                          << "rank(b)\n"
                          << q.show() << text);
            ++pairBlocked;
            continue;
          }
          bool fails = q.status == "assert-failed";
          someFails |= fails;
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
                                         << "byte=" << common << " (mutation "
                                         << mutationName(g.mut) << ")\n"
                                         << q.show() << text << defs);
        }
      blindRuns += doubleWrite && !someFails;
      // (b) the instrumented loop
      Source src2(s);
      Run c = run(programNamed(*inst, "e"), src2, nullptr);
      std::string want = !rankGrows                 ? "sea.loop.rank"
                         : doubleWrite || selfWrite ? "sea.loop.once"
                                                    : "";
      if (want.empty())
        CHECK(c.status == "halted" && c.prints == r.prints,
              "seed " << seed << " input " << in << ": P' differs from P\n"
                      << c.show() << "--- P\n"
                      << r.show() << text);
      else
        CHECK(c.status == "assert-failed" && c.assertName == want,
              "seed " << seed << " input " << in << ": P' should fail " << want
                      << "\n"
                      << c.show() << text);
      ++claim[c.assertName.empty() ? c.status : c.assertName];
      // (c) Theorem P on the run
      if (rankGrows && !selfWrite)
        CHECK(someFails == (c.assertName == "sea.loop.once"),
              "seed " << seed << " input " << in
                      << ": Q fails on a pair of R iff P' fails "
                      << "sea.loop.once\n"
                      << c.show() << text);
    }
  }
  llvm::outs() << "programs: " << kPrograms << "\nruns: " << runs
               << "\npairs: " << pairs << " (fail: " << pairFails
               << ", halt: " << pairHalts << ", rank-blocked: " << pairBlocked
               << ", inv-blocked: " << invBlocked
               << ")\ndouble-write-unseen-by-q: " << blindRuns << "\n";
  for (auto &[k, v] : mutations)
    llvm::outs() << "mutation " << k << ": " << v
                 << " (runs with two or more iterations: " << mutationsLong[k]
                 << ")\n";
  for (auto &[k, v] : claim)
    llvm::outs() << "instrumented " << k << ": " << v << "\n";
  bool eachMutation = true;
  for (Mutation m : {Short, Far, Same, Flat})
    eachMutation &= mutationsLong[mutationName(m)] > 0;
  CHECK(eachMutation && pairFails > 0 && pairHalts > 0 && blindRuns > 0 &&
            claim["sea.loop.once"] > 0 && claim["sea.loop.rank"] > 0 &&
            claim["halted"] > 0 && invBlocked > 0 && shadowFails > 0 &&
            shadowHalts > 0,
        "coverage");
  llvm::outs() << "shadow: pair fails: " << shadowFails
               << ", halts: " << shadowHalts << "\n";
  llvm::outs() << "failures: " << failures << "\n";
  return failures ? 1 : 0;
}
