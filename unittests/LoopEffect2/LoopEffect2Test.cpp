// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- LoopEffect2Test.cpp - the effect over two loops --------------------===//
//
// Plain-main driver (no gtest). ORACLE (test/README.md): Theorem E-k of
// the loop write rule effect over two loops, effect=<h1>+<h2>
// (docs/design/LoopWriteRules.md, section 4.2, "Several loops"), on
// sampled runs. For a random program P with two loops over one
// pointer-indexed byte memory, L1 then L2 (L2's initial memory is L1's
// exit memory), whose straight-line bodies write interleaved tiles, one
// block at a time out of order, each block by a memset of constant
// length, a memset whose length is a loop input, or an integer store of
// the block's bytes (i8 to i64, the value replicated) (round r: L1's tile at S
// * r, L2's right after it, the next round's L1 tile after that), random rule
// functions (tile.lo / tile.len / rank / trips per loop, one value), and
// for a run R of P on inputs I:
//
//   if the instrumented program P' (sea-summarize-loops{effect=1+2
//   instrument-only}) halts on I, i.e. every obligation (rank.init,
//   within, value, rank.step, adjacent, trips) holds on R, then the
//   summarized program S (sea-summarize-loops{effect=1+2}) halts on the
//   inputs of D6 (I, each loop's fresh state = the state R exits it from)
//   with the prints of R: every byte of the object after L2. The memory
//   after L2 in S is one sea.box.set over L1's initial memory, so this
//   compares the box.set with the memory after both loops, byte by byte,
//   the bytes outside the tiles included.
//
// The rule functions are the ones a client would write (tile.lo_1 = S *
// r, tile.lo_2 = S * r + L1, the lengths, rank = the counter, trips = the
// exit counter, the value a function of the offset); on a program
// without mutation every obligation must hold. A part of the programs
// has a mutation that breaks an obligation on some runs (L2's tiles one
// byte late, an L2 memset one byte out of its tile, a wrong value in
// L2's iteration 1, L1's rank starting at 1, L2's rank stepping by 2, L2
// running one more iteration, L1's trip count off by one, a loop running
// one iteration fewer than its trip count says, a byte between L2's tile
// and L1's next one, an L2 write one byte short of its block). Coverage
// that must occur: runs whose obligations hold with at least two rounds,
// with an offset-dependent value, over a store and over a memset of an
// input length; a failure of each obligation, a short write that fails
// value with the box.set differing from the memory after L2; and runs
// where adjacent or trips fails and the box.set (S with the rule's asserts
// erased) differs from the memory after L2 (those obligations are
// load-bearing). The rank mutations here are caught by rank.init /
// rank.step but leave the box.set right (the tile functions follow the
// counter); that rank.init of L2 and rank.step of L1 are load-bearing is
// shown by test/VC/loop-rules-effect2.test (a second loop that skips round
// 0, a first loop whose rank steps by 2).
//
// Not covered here: loops with other integer state or exit values (the
// trip counts are the counters), invariants that cut the head states,
// refusals (test/Transforms/loop-rules-effect2.mlir).
//
// A third of the programs (by seed) write a shadow memory instead
// (sea.mem.nondet ... shadow; docs/design/LoopWriteRules.md, stage 9):
// the same property must hold for them, Coverage that must
// occur: a run on a shadow memory whose obligations hold with
// at least two iterations.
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
#include "llvm/ADT/DenseMap.h"
#include "llvm/Support/raw_ostream.h"

#include <algorithm>
#include <map>
#include <random>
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

enum Mutation {
  None,
  Shift,
  Far,
  WrongValue,
  RankInit,
  RankStep,
  Trips,
  Count,
  Short,
  Gap,
  ShortWrite
};

const char *mutationName(Mutation m) {
  switch (m) {
  case None:
    return "none";
  case Shift:
    return "shift";
  case Far:
    return "far";
  case WrongValue:
    return "wrong-value";
  case RankInit:
    return "rank-init";
  case RankStep:
    return "rank-step";
  case Trips:
    return "trips";
  case Count:
    return "count";
  case Short:
    return "short";
  case Gap:
    return "gap";
  case ShortWrite:
    return "short-write";
  }
  return "?";
}

uint64_t mix(uint64_t h) {
  h ^= h >> 31;
  h *= 0xD6E8FEB86659FD93ull;
  return h ^ (h >> 32);
}

/// How a block is written.
enum Write { MemsetConst, MemsetInput, Store };

/// A random pair of loops: L1's tile of K1 blocks of B1 bytes at S * i,
/// L2's of K2 blocks of B2 bytes at S * j + L1, S = L1 + L2; the value of
/// byte e is V, or V + ((e udiv G) & 1) when `alt` (then B1 = B2 = G).
/// The lengths B1, B2 are also the loops' inputs %l1, %l2 (an input
/// length for a memset).
struct Effect2Gen {
  std::mt19937_64 rng;
  /// the kinds of the writes, the wide blocks and the short write: a
  /// stream of their own
  std::mt19937_64 wrng;
  explicit Effect2Gen(uint64_t seed)
      : rng(seed * 6364136223846793005ull + 7), wrng(mix(seed) + 11) {}
  int pick(int lo, int hi) { return lo + int(rng() % unsigned(hi - lo + 1)); }
  int wpick(int lo, int hi) { return lo + int(wrng() % unsigned(hi - lo + 1)); }
  /// writes of the program by kind
  unsigned stores = 0, inputLengths = 0;

  int G = 1, B1 = 1, K1 = 1, L1 = 1, B2 = 1, K2 = 1, L2 = 1, S = 2, V = 1;
  bool alt = false;
  Mutation mut = None;
  /// Short: which loop runs one iteration fewer while its trip count says
  /// it did not
  bool shortSecond = false;

  /// the memsets of one loop's body: K blocks of B bytes at S * iv + d,
  /// in a random order; the victim block moved (Far) or valued wrong in
  /// iteration 1 (WrongValue) when `mutated`. The last memory in `mem`.
  std::string body(std::string &mem, const std::string &iv,
                   const std::string &pfx, int B, int K, int d, bool mutated) {
    std::vector<int> order(K);
    for (int j = 0; j < K; ++j)
      order[j] = j;
    std::shuffle(order.begin(), order.end(), rng);
    int victim = pick(0, K - 1);
    std::string lin = pfx == "x" ? "%l1_" : "%l2_";
    std::string s = "    %" + pfx + "len = sea.const " + std::to_string(B) +
                    " : i64\n    %" + pfx + "c1 = sea.const 1 : i32\n" +
                    "    %" + pfx + "lshort = sea.const " +
                    std::to_string(B - 1) + " : i64\n    %" + pfx +
                    "one64 = sea.const 1 : i64\n    %" + pfx +
                    "lishort = sea.sub " + lin + ", %" + pfx + "one64 : i64\n";
    mem = "%m";
    for (int q = 0; q < K; ++q) {
      int j = order[q];
      std::string id = pfx + std::to_string(q);
      int off = d + j * B + (mutated && mut == Far && j == victim ? 1 : 0);
      s += "    %p" + id + " = sea.ptr.index %b [" + iv + "] strides [" +
           std::to_string(S) + "] offset " + std::to_string(off) +
           " : !sea.ptr<64>, i32\n";
      // the value of the block (with alt, a block is G bytes)
      int k = off / G;
      std::string v;
      if (alt) {
        // V + ((S * iv + off) / G & 1) = V + ((S / G * iv + k) & 1)
        s += "    %sg" + id + " = sea.const " + std::to_string(S / G) +
             " : i32\n    %si" + id + " = sea.mul " + iv + ", %sg" + id +
             " : i32\n    %kc" + id + " = sea.const " + std::to_string(k) +
             " : i32\n    %ks" + id + " = sea.add %si" + id + ", %kc" + id +
             " : i32\n    %kb" + id + " = sea.and %ks" + id + ", %" + pfx +
             "c1 : i32\n    %kt" + id + " = sea.trunc %kb" + id +
             " : i32 to i8\n    %vv" + id + " = sea.const " +
             std::to_string(V) + " : i8\n    %r" + id + " = sea.add %kt" + id +
             ", %vv" + id + " : i8\n";
      } else {
        s += "    %r" + id + " = sea.const " + std::to_string(V) + " : i8\n";
      }
      if (mutated && mut == WrongValue && j == victim)
        s += "    %wq" + id + " = sea.icmp eq, " + iv + ", %" + pfx +
             "c1 : i32\n    %wc" + id + " = sea.const " +
             std::to_string(V + 5) + " : i8\n    %v" + id +
             " = sea.select %wq" + id + ", %wc" + id + ", %r" + id + " : i8\n";
      else
        v = "%r" + id;
      if (v.empty())
        v = "%v" + id;
      bool shortWrite = mutated && mut == ShortWrite && j == victim;
      Write kind = Write(wpick(0, 2));
      if (kind == Store) {
        // the B bytes of the block, each v: zext(v) * 0x0101...01, one
        // byte short with the mutation
        int bytes = shortWrite ? B - 1 : B;
        std::string ty = "i" + std::to_string(8 * bytes);
        uint64_t ones = 0;
        for (int q2 = 0; q2 < bytes; ++q2)
          ones |= uint64_t(1) << (8 * q2);
        std::string sv = v;
        if (bytes > 1) {
          sv = "%sv" + id;
          s += "    %se" + id + " = sea.zext " + v + " : i8 to " + ty +
               "\n    %sk" + id + " = sea.const " + std::to_string(ones) +
               " : " + ty + "\n    " + sv + " = sea.mul %se" + id + ", %sk" +
               id + " : " + ty + "\n";
        }
        s += "    %w" + id + " = sea.store " + mem + "[%p" + id + "], " + sv +
             " inplace : !m, " + ty + "\n";
        ++stores;
      } else {
        bool input = kind == MemsetInput;
        inputLengths += input;
        std::string len =
            input ? (shortWrite ? "%" + pfx + "lishort" : lin)
                  : (shortWrite ? "%" + pfx + "lshort" : "%" + pfx + "len");
        s += "    %w" + id + " = sea.memset " + mem + "[%p" + id + "], " + v +
             ", " + len + " inplace : !m\n";
      }
      mem = "%w" + id;
    }
    return s;
  }

  /// one loop; `shortLoop`: it tests iv + 1 < n, one iteration fewer
  std::string loop(const std::string &init, const std::string &cmp,
                   const std::string &exitBlk, const std::string &iv,
                   const std::string &pfx, int B, int K, int d, bool mutated,
                   bool shortLoop) {
    std::string mem;
    std::string b = body(mem, iv, pfx, B, K, d, mutated);
    std::string test = iv;
    std::string head;
    if (shortLoop) {
      test = "%" + pfx + "hp";
      head = "    %" + pfx + "h1 = sea.const 1 : i32\n    " + test +
             " = sea.add " + iv + ", %" + pfx + "h1 : i32\n";
    }
    return "  sea.loop iter(%z, " + init +
           " : i32, !m) ins(%n, %l1, %l2, %a : i32, i64, i64, !sea.ptr<64>) "
           "exits [" +
           exitBlk + "] {\n  ^h(" + iv +
           ": i32, %m: !m, %n_: i32, %l1_: i64, %l2_: i64, %b: "
           "!sea.ptr<64>):\n" +
           head + "    %lt = sea.icmp " + cmp + ", " + test +
           ", %n_ : i32\n"
           "    sea.cond_br %lt, ^body, ^o\n"
           "  ^body:\n" +
           b + "    %" + pfx + "i1 = sea.add " + iv + ", %" + pfx +
           "c1 : i32\n    sea.loop.next %" + pfx + "i1, " + mem +
           " : i32, !m\n"
           "  ^o:\n"
           "    sea.loop.exit 0 (" +
           iv +
           ", %m : i32, !m)\n"
           "  } inv {\n"
           "  ^bb0(%si: i32, %sm: !m, %sn: i32, %sl1: i64, %sl2: i64, %sb: "
           "!sea.ptr<64>):\n"
           "    %ok = sea.const 1 : i1\n"
           "    sea.yield %ok\n"
           "  }\n";
  }

  std::string program() {
    alt = pick(0, 1);
    G = pick(1, 3);
    // an offset-dependent value is one value per block: blocks of G bytes
    B1 = alt ? G : pick(1, 3);
    K1 = pick(1, 2);
    B2 = alt ? G : pick(1, 3);
    K2 = pick(1, 2);
    // a quarter of the programs without an offset-dependent value: blocks
    // of 8 bytes (i64 stores), one per tile, so the tiles stay in the
    // object
    if (!alt && wpick(0, 3) == 0) {
      B1 = B2 = 8;
      K1 = K2 = 1;
    }
    L1 = B1 * K1;
    L2 = B2 * K2;
    V = pick(1, 9);
    int r = pick(0, 15);
    mut = r < 6 ? None : Mutation(r - 5 > Gap ? Gap : r - 5);
    shortSecond = pick(0, 1);
    if (mut == None && B2 >= 2 && wpick(0, 4) == 0)
      mut = ShortWrite;
    // Shift: L2's tiles start one byte late (its tile functions follow)
    // Gap: L1's next tile one byte after L2's (both follow the stride)
    S = L1 + L2 + (mut == Shift || mut == Gap ? 1 : 0);
    std::string s = "!m = !sea.mem<!sea.ptr<64>, i8>\nsea.program @e {\n"
                    "  %nn = sea.nondet \"n\" [1] : i32\n"
                    "  %three = sea.const 3 : i32\n"
                    "  %n = sea.and %nn, %three : i32\n"
                    "  %sz = sea.const 64 : i64\n"
                    "  %a = sea.alloca %sz align 1 [2] : i64 -> "
                    "!sea.ptr<64>\n"
                    "  %m0 = sea.mem.nondet \"m\" [3] : !m\n"
                    "  %z = sea.const 0 : i32\n"
                    "  %l1 = sea.const " +
                    std::to_string(B1) + " : i64\n  %l2 = sea.const " +
                    std::to_string(B2) + " : i64\n";
    s += loop("%m0", "ult", "^mid", "%i", "x", B1, K1, 0, false,
              mut == Short && !shortSecond);
    s += "^mid(%ri: i32, %mm: !m):\n";
    s += loop("%mm", mut == Trips ? "ule" : "ult", "^done", "%j", "y", B2, K2,
              L1 + (mut == Shift ? 1 : 0), true, mut == Short && shortSecond);
    s += "^done(%rj: i32, %rm: !m):\n";
    for (int c = 0; c < 64; ++c) {
      std::string id = std::to_string(c);
      s += "  %q" + id + " = sea.ptr.index %a [] strides [] offset " + id +
           " : !sea.ptr<64>\n  %x" + id + " = sea.load %rm[%q" + id +
           "] : !m -> i8\n  sea.print \"c" + id + "\" %x" + id + " : i8\n";
    }
    s += "  sea.halt\n}\n";
    return s;
  }

  /// the definitions of the rule functions
  std::string defs() const {
    auto fn = [](const std::string &name, const std::string &args,
                 const std::string &ret, const std::string &body) {
      return "sea.func @" + name + "(" + args + ") -> " + ret + " {\n" + body +
             "}\n";
    };
    auto c64 = [](const std::string &v, int x) {
      return "  " + v + " = sea.const " + std::to_string(x) + " : i64\n";
    };
    auto lo = [&](const std::string &name, int d) {
      return fn(name, "%r: i64, %n: i32, %l1: i64, %l2: i64", "i64",
                c64("%s", S) + c64("%d", d) +
                    "  %x = sea.mul %r, %s : i64\n"
                    "  %y = sea.add %x, %d : i64\n"
                    "  sea.return %y : i64\n");
    };
    auto len = [&](const std::string &name, int l) {
      return fn(name, "%r: i64, %n: i32, %l1: i64, %l2: i64", "i64",
                c64("%l", l) + "  sea.return %l : i64\n");
    };
    // rank: the counter (+ 1, or * 2, with the mutations)
    auto rank = [&](const std::string &name, bool plus1, bool times2) {
      std::string b = "  %w = sea.zext %i : i32 to i64\n";
      if (plus1)
        b += c64("%o", 1) + "  %u = sea.add %w, %o : i64\n";
      else if (times2)
        b += "  %u = sea.add %w, %w : i64\n";
      else
        b += c64("%o", 0) + "  %u = sea.add %w, %o : i64\n";
      return fn(name, "%i: i32, %n: i32, %l1: i64, %l2: i64", "i64",
                b + "  sea.return %u : i64\n");
    };
    auto trips = [&](const std::string &name, int extra) {
      return fn(name, "%n: i32, %l1: i64, %l2: i64, %i: i32", "i64",
                "  %w = sea.zext %i : i32 to i64\n" + c64("%o", extra) +
                    "  %u = sea.add %w, %o : i64\n  sea.return %u : i64\n");
    };
    std::string s = lo("e.loop.1.tile.lo", 0) + len("e.loop.1.tile.len", L1) +
                    lo("e.loop.2.tile.lo", L1 + (mut == Shift ? 1 : 0)) +
                    len("e.loop.2.tile.len", L2) +
                    rank("e.loop.1.rank", mut == RankInit, false) +
                    rank("e.loop.2.rank", false, mut == RankStep) +
                    trips("e.loop.1.trips.0",
                          mut == Count || (mut == Short && !shortSecond)) +
                    trips("e.loop.2.trips.0", mut == Short && shortSecond);
    std::string v = "  %vv = sea.const " + std::to_string(V) + " : i8\n";
    if (alt)
      v += c64("%g", G) + "  %q = sea.udiv %e, %g : i64\n" + c64("%one", 1) +
           "  %p = sea.and %q, %one : i64\n"
           "  %t = sea.trunc %p : i64 to i8\n"
           "  %r = sea.add %t, %vv : i8\n";
    else
      v += "  %r = sea.add %vv, %vv : i8\n  %r2 = sea.sub %r, %vv : i8\n";
    v += alt ? "  sea.return %r : i8\n" : "  sea.return %r2 : i8\n";
    s += fn("e.loop.1.effect.value", "%e: i64, %n: i32, %l1: i64, %l2: i64",
            "i8", v);
    return s;
  }
};

/// The inputs: n and the initial memory's cells from the seed; for S, the
/// fresh state of each loop (D6), by the nondet op.
class Source : public sea::NondetSource {
public:
  explicit Source(uint64_t seed) : seed(seed) {}
  llvm::DenseMap<Operation *, llvm::APInt> fresh;

  FailureOr<llvm::APInt> get(sea::NondetOp op, sea::SiteCtx,
                             std::string &origin, std::string &err) override {
    origin = "oracle";
    unsigned w = op.getType().getIntOrFloatBitWidth();
    if (op.getCallee() == "sea.summary.state") {
      auto it = fresh.find(op);
      if (it == fresh.end()) {
        err = "no value for a fresh state";
        return failure();
      }
      return it->second;
    }
    return llvm::APInt(64, mix(seed * 0x9E3779B97F4A7C15ull + op.getSite()))
        .trunc(w);
  }
  FailureOr<llvm::APInt> getCell(Operation *siteOp, sea::SiteCtx,
                                 const llvm::APInt &addr, StringRef,
                                 unsigned cellWidth, std::string &origin,
                                 std::string &) override {
    origin = "oracle";
    // the fresh state memories of S: any content; the initial memory:
    // hashed, 0..15
    uint64_t tag =
        isa<sea::MemNondetOp>(siteOp) &&
                cast<sea::MemNondetOp>(siteOp).getName() == "sea.summary.state"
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
  /// the last value of each loop's counter: the states the run exits
  /// them from
  std::optional<llvm::APInt> last[2];
  std::string show() const {
    std::string s = "status=" + status + " assert=" + assertName + "\n";
    for (const std::string &p : prints)
      s += "  " + p + "\n";
    return s;
  }
};

/// `summarized`: `p` is a program sea-summarize-loops made; its replay
/// prints (scopes `loop.<head>.*`, PureLoops.md "Replay prints"), which
/// the original has no counterpart of, are left out.
Run run(sea::ProgramOp p, Source &src, Block *heads[2], bool summarized) {
  sea::RunOptions o;
  o.maxSteps = 200000;
  Run out;
  if (heads)
    o.onValue = [&, heads](Value v, const llvm::APInt &val) {
      if (auto arg = dyn_cast<BlockArgument>(v); arg && arg.getArgNumber() == 0)
        for (int k = 0; k < 2; ++k)
          if (arg.getOwner() == heads[k])
            out.last[k] = val;
    };
  sea::RunResult r = sea::interpret(p, src, o);
  out.status = sea::stringifyRunStatus(r.status).str();
  if (r.assertLoc)
    if (auto n = sea::locNameOf(*r.assertLoc))
      out.assertName = *n;
  for (const sea::PrintRecord &pr : r.prints)
    if (!summarized || !llvm::StringRef(pr.path).starts_with("loop."))
      out.prints.push_back(pr.text);
  return out;
}

sea::ProgramOp programOf(ModuleOp m) {
  return *m.getOps<sea::ProgramOp>().begin();
}

/// `text` with the rule applied (effect=1+2; instrument-only or
/// summarized) and the declarations replaced by `defs`; null on failure.
OwningOpRef<ModuleOp> withRules(MLIRContext &ctx, const std::string &text,
                                const std::string &defs, bool instrumentOnly,
                                unsigned seed) {
  OwningOpRef<ModuleOp> m = parseSourceString<ModuleOp>(text, &ctx);
  if (!m)
    return nullptr;
  sea::ProgramOp q = programOf(*m);
  Builder b(&ctx);
  int k = 0;
  q.walk([&](sea::LoopOp l) {
    l.getHead().getTerminator()->setAttr(
        "sea.block_ids", b.getStrArrayAttr({std::to_string(++k)}));
  });
  sea::SummarizeOptions opts;
  opts.instrumentOnly = instrumentOnly;
  opts.effects = {{"1", "2"}};
  FailureOr<sea::SummarizeCounts> n = sea::summarizeLoops(q, opts);
  CHECK(succeeded(n) && n->ruled == 2 && n->ruleErrors == 0 &&
            n->summarized == (instrumentOnly ? 0u : 2u),
        "seed " << seed << ": summarizeLoops (instrument-only="
                << instrumentOnly << ")\n"
                << text);
  if (failed(n))
    return nullptr;
  OwningOpRef<ModuleOp> d = parseSourceString<ModuleOp>(defs, &ctx);
  CHECK(d, "seed " << seed << ": the definitions do not parse\n" << defs);
  if (!d)
    return nullptr;
  for (sea::FuncOp f : llvm::make_early_inc_range(d->getOps<sea::FuncOp>())) {
    Operation *decl = SymbolTable::lookupSymbolIn(*m, f.getSymName());
    CHECK(decl, "seed " << seed << ": no declaration @" << f.getSymName());
    if (decl)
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

  const unsigned kPrograms = 200, kInputs = 4;
  unsigned runs = 0, held = 0, heldLong = 0, heldAlt = 0, differs = 0;
  unsigned shadowHeld = 0;
  // runs whose obligations hold with two or more rounds over a store or a
  // memset of an input length; short writes broken at value and differing
  unsigned heldStore = 0, heldInput = 0, shortWriteDiffers = 0;
  std::map<std::string, unsigned> broken, brokenDiffers;
  std::map<std::string, unsigned> mutations;
  for (unsigned seed = 0; seed < kPrograms; ++seed) {
    Effect2Gen g(seed);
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
    // S without the rule's asserts: the box.set whatever the obligations
    OwningOpRef<ModuleOp> bare = withRules(ctx, text, defs, false, seed);
    if (!inst || !sum || !bare)
      continue;
    programOf(*bare).walk([&](sea::AssertOp a) {
      if (auto n = sea::locNameOf(a.getLoc());
          n && StringRef(*n).starts_with("sea.loop."))
        a.erase();
    });
    sea::ProgramOp p = programOf(*orig);
    Block *heads[2] = {nullptr, nullptr};
    int k = 0;
    p.walk([&](sea::LoopOp l) { heads[k++] = &l.getHead(); });
    CHECK(!sea::findLoopOp(programOf(*sum)),
          "seed " << seed << ": a loop is left in S");
    // the fresh state nondets of S, in program order: L1's, then L2's
    auto freshOf = [](ModuleOp m) {
      SmallVector<Operation *> ops;
      programOf(m).walk([&](sea::NondetOp op) {
        if (op.getCallee() == "sea.summary.state")
          ops.push_back(op);
      });
      return ops;
    };
    SmallVector<Operation *> freshOps = freshOf(*sum), bareOps = freshOf(*bare);
    CHECK(freshOps.size() == 2 && bareOps.size() == 2,
          "seed " << seed << ": S has " << freshOps.size()
                  << " fresh counters, not 2");
    if (freshOps.size() != 2 || bareOps.size() != 2)
      continue;

    for (unsigned in = 0; in < kInputs; ++in) {
      uint64_t s = seed * 100 + in;
      Source src(s);
      Run a = run(p, src, heads, false);
      ++runs;
      CHECK(a.status == "halted" && a.last[0] && a.last[1] &&
                a.prints.size() == 64,
            "seed " << seed << " input " << in << ": P\n"
                    << a.show() << text);
      if (a.status != "halted" || !a.last[0] || !a.last[1])
        continue;
      Source src2(s);
      Run b = run(programOf(*inst), src2, nullptr, false);
      // the rule functions of an unmutated program are right: every
      // obligation holds (completeness of the instrumentation on runs)
      CHECK(g.mut != None || b.status == "halted",
            "seed " << seed << " input " << in
                    << ": an obligation fails on a program without "
                       "mutation\n"
                    << b.show() << text << defs);
      Source src3(s);
      src3.fresh[freshOps[0]] = *a.last[0];
      src3.fresh[freshOps[1]] = *a.last[1];
      Run c = run(programOf(*sum), src3, nullptr, true);
      if (b.status == "halted") {
        // every obligation held on the run: the box.set is the memory
        // after both loops
        ++held;
        shadowHeld += shadow && a.last[0]->getZExtValue() >= 2;
        heldLong += a.last[0]->getZExtValue() >= 2;
        heldAlt += g.alt && a.last[0]->getZExtValue() >= 1;
        heldStore += g.stores && a.last[0]->getZExtValue() >= 2;
        heldInput += g.inputLengths && a.last[0]->getZExtValue() >= 2;
        CHECK(b.prints == a.prints, "seed " << seed << " input " << in
                                            << ": P' differs from P\n--- P\n"
                                            << a.show() << "--- P'\n"
                                            << b.show() << text);
        CHECK(c.status == "halted" && c.prints == a.prints,
              "seed " << seed << " input " << in
                      << ": the effect differs from the loops (mutation "
                      << mutationName(g.mut) << ")\n--- P\n"
                      << a.show() << "--- S\n"
                      << c.show() << text << defs);
        continue;
      }
      CHECK(b.status == "assert-failed" &&
                StringRef(b.assertName).starts_with("sea.loop."),
            "seed " << seed << " input " << in
                    << ": P' fails other than at a rule assert\n"
                    << b.show() << text);
      ++broken[b.assertName];
      // the box.set without the obligations: does it differ from the
      // memory after the loops?
      Source src4(s);
      src4.fresh[bareOps[0]] = *a.last[0];
      src4.fresh[bareOps[1]] = *a.last[1];
      Run d = run(programOf(*bare), src4, nullptr, true);
      if (d.status != "halted" || d.prints != a.prints) {
        ++differs;
        ++brokenDiffers[b.assertName];
        shortWriteDiffers +=
            g.mut == ShortWrite && b.assertName == "sea.loop.value";
      }
    }
  }
  llvm::outs() << "programs: " << kPrograms << "\nruns: " << runs
               << "\nheld: " << held << " (two or more rounds: " << heldLong
               << ", offset-dependent value: " << heldAlt
               << ")\nbroken-and-differs: " << differs << "\n";
  for (auto &[k, v] : mutations)
    llvm::outs() << "mutation " << k << ": " << v << "\n";
  for (auto &[k, v] : broken)
    llvm::outs() << "broken " << k << ": " << v
                 << " (box.set differs: " << brokenDiffers[k] << ")\n";
  CHECK(heldLong > 0 && heldAlt > 0 && differs > 0 &&
            brokenDiffers["sea.loop.adjacent"] > 0 &&
            brokenDiffers["sea.loop.trips"] > 0 &&
            broken["sea.loop.within"] > 0 && broken["sea.loop.value"] > 0 &&
            broken["sea.loop.adjacent"] > 0 &&
            broken["sea.loop.rank.init"] > 0 &&
            broken["sea.loop.rank.step"] > 0 && broken["sea.loop.trips"] > 0 &&
            shadowHeld > 0 && heldStore > 0 && heldInput > 0 &&
            shortWriteDiffers > 0,
        "coverage");
  llvm::outs() << "shadow: held with two or more iterations: " << shadowHeld
               << "\nheld with two or more rounds over a store: " << heldStore
               << ", over a memset of an input length: " << heldInput
               << "\nshort write broken at value and differs: "
               << shortWriteDiffers << "\n";
  llvm::outs() << "failures: " << failures << "\n";
  return failures ? 1 : 0;
}
