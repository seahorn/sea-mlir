// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- LoopEffectTest.cpp - the effect's box.set is the loop's memory -----===//
//
// Plain-main driver (no gtest). ORACLE (test/README.md): Lemma E of the
// loop write rule effect (docs/design/LoopWriteRules.md, section 4.2), on
// sampled runs. For a random loop P over a pointer-indexed byte memory
// whose straight-line body writes one tile per iteration, one block at a
// time out of order, each block by a memset of constant length, a memset
// whose length is a loop input (symbolic in the body), or an integer store
// of the block's bytes (i8 to i64, the value replicated: its bytes are
// little-endian, so the value function is the one of the memsets), and
// random rule functions (lo, len, value, count), and for a run R of P on
// inputs I:
//
//   if the instrumented loop P' (sea-summarize-loops{effect
//   instrument-only}) halts on I, i.e. every obligation (within, value,
//   tile, count) holds on R, then the summarized program S
//   (sea-summarize-loops{effect}) halts on the inputs of D6 (I, the fresh
//   state = the state R exits from) with the prints of R: every byte of
//   the object after the loop. The memory after the loop in S is the
//   effect's sea.box.set over the loop's initial memory, so this compares
//   the box.set with the loop's exit memory, byte by byte, the bytes
//   outside the tiles included.
//
// The rule functions are the ones a client would write for the loop (lo =
// S * i + d, len = L, value a function of the offset, count = lo of the
// exit state); on a loop without mutation every obligation must hold. A
// part of the programs has a mutation that breaks an obligation on some
// runs (a write moved onto another's offset or one byte out of its tile,
// a wrong value in iteration 1 only, so that a value assert that checks
// the wrong tile lets it through, a tile stride one too long, a count off
// by one, a write one byte short of its block). Coverage that must occur:
// runs whose obligations hold with at least two iterations and with a
// value that depends on the offset, with a store and with a memset of a
// symbolic length; a failure of each obligation; runs where an obligation
// fails and the box.set differs from the exit memory (the obligations are
// load-bearing), a short write among them.
//
// A third of the programs write a shadow memory (sea.mem.nondet ...
// shadow, docs/design/LoopWriteRules.md, stage 9); half of those key it by
// a base pointer 8 to 40 bytes below offset 2^64 of the object, so that
// tiles reach past it: the keys of an update do not wrap while pointer
// offsets do, so within (over the keys) or sea.loop.nowrap (a tile ending
// at 2^64, the next one starting at offset 0) fails there, also without a
// mutation. Coverage that must occur for them: runs whose obligations
// hold, and a run that fails sea.loop.nowrap on which the box.set differs
// from the exit memory (the obligation is load-bearing).
//
// Masked programs (effect-mask, section 4.2, "Masked tiles"), after the
// others: some blocks of each tile are gaps, not written; mask(e) selects
// the written blocks and the loop's initial memory is the gap function
// gap(e) on the object's 64 bytes (a sea.box.set before the loop), so the
// gap assert after the loop holds and the box.set (mask ? value : gap) is
// compared with the exit memory as above. Two more mutations: a gap block
// written too (sea.loop.mask fails), and one gap byte of the initial
// memory in the first tile flipped, which must fail sea.loop.gap in S on
// every run of one or more iterations. Coverage: masked runs whose
// obligations hold with two or more iterations, on a shadow memory too;
// sea.loop.mask failures; gap-flip runs failing sea.loop.gap; and no run
// fails sea.loop.gap on an initial memory consistent with gap (printed,
// must be 0).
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
  Dup,
  Far,
  WrongValue,
  Stride,
  Count,
  Short,
  // masked programs only: a gap block written too; one gap byte of the
  // loop's initial memory in the first tile not the gap function's
  GapWrite,
  GapFlip
};

const char *mutationName(Mutation m) {
  switch (m) {
  case None:
    return "none";
  case Dup:
    return "dup";
  case Far:
    return "far";
  case WrongValue:
    return "wrong-value";
  case Stride:
    return "stride";
  case Count:
    return "count";
  case Short:
    return "short";
  case GapWrite:
    return "gap-write";
  case GapFlip:
    return "gap-flip";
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

/// A random effect loop: tiles of K blocks of B bytes at lo(i) = S * i +
/// d, d = B * dd, written by one update per block in a random order; the
/// value of byte e is V, or V + ((e udiv B) & 1) when `alt`.
struct EffectGen {
  std::mt19937_64 rng;
  /// the kinds of the writes, the wide blocks and the short mutation: a
  /// stream of their own
  std::mt19937_64 wrng;
  explicit EffectGen(uint64_t seed)
      : rng(seed * 6364136223846793005ull + 1), wrng(mix(seed) + 7) {}
  int pick(int lo, int hi) { return lo + int(rng() % unsigned(hi - lo + 1)); }
  int wpick(int lo, int hi) { return lo + int(wrng() % unsigned(hi - lo + 1)); }
  /// the kind of each block's write; a store or memset of a program
  unsigned stores = 0, inputLengths = 0;

  int B = 1, K = 1, L = 1, S = 1, dd = 0, d = 0, V = 1;
  bool alt = false;
  Mutation mut = None;
  /// a shadow written memory; `high`: its base is `high` bytes below
  /// offset 2^64 of the object (0: the object's start). From the seed, so
  /// the random choices of the data programs stay as they were.
  bool shadow = false;
  int high = 0;
  void shape(uint64_t seed) {
    shadow = seed % 3 == 2;
    high = shadow && seed % 6 == 5 ? 8 + int(seed % 33) : 0;
  }
  /// a masked program (effect-mask): the blocks j with row[j] are written,
  /// the others are gaps; the loop's initial memory holds gap(e) =
  /// (GM * e + GC) & 15 on the whole object (a sea.box.set before the
  /// loop), so it is consistent with the gap function unless GapFlip
  bool masked = false;
  std::vector<bool> row;
  int GM = 1, GC = 0;
  /// GapWrite: the gap block written; GapFlip: the gap block of the first
  /// tile whose first byte is flipped
  int gapVictim = 0;
  void maskShape(uint64_t seed) {
    masked = true;
    shadow = seed % 3 == 2;
    high = 0;
  }
  int gapOf(int e) const { return (GM * e + GC) & 15; }

  std::string program() {
    B = pick(1, 4);
    K = pick(1, 4);
    // a quarter of the programs: blocks of 8 bytes (i64 stores), at most
    // two per tile, so the tiles stay in the object
    if (wpick(0, 3) == 0) {
      B = 8;
      K = std::min(K, 2);
    }
    L = B * K;
    dd = pick(0, 2);
    d = B * dd;
    V = pick(1, 9);
    alt = pick(0, 1);
    if (masked && K < 2)
      K = 2;
    L = B * K;
    if (masked) {
      // at least one row and one gap
      row.assign(K, false);
      for (int j = 0; j < K; ++j)
        row[j] = pick(0, 1);
      row[pick(0, K - 1)] = true;
      int g0 = pick(0, K - 1);
      if (llvm::count(row, true) > 1 || !row[g0])
        row[g0] = false;
      else
        row[(g0 + 1) % K] = false;
      GM = pick(1, 7);
      GC = pick(0, 15);
    }
    int r = masked ? pick(0, 11) : pick(0, 9);
    mut = r < 5     ? None
          : r < 10  ? Mutation(r - 4)
          : r == 10 ? GapWrite
                    : GapFlip;
    if (mut == Dup && K < 2)
      mut = None;
    if (mut == None && B >= 2 && wpick(0, 4) == 0)
      mut = Short;
    S = mut == Stride ? L + 1 : L;
    std::vector<int> order(K);
    for (int j = 0; j < K; ++j)
      order[j] = j;
    std::shuffle(order.begin(), order.end(), rng);
    int victim = pick(0, K - 1);
    if (masked) {
      // the victim of a mutation is a row, gapVictim a gap
      std::vector<int> rows, gaps;
      for (int j = 0; j < K; ++j)
        (row[j] ? rows : gaps).push_back(j);
      victim = rows[pick(0, int(rows.size()) - 1)];
      gapVictim = gaps[pick(0, int(gaps.size()) - 1)];
    }
    int other = (victim + 1) % K;
    std::vector<Write> kinds(K);
    for (int j = 0; j < K; ++j)
      kinds[j] = Write(wpick(0, 2));

    std::string s =
        std::string("!m = !sea.mem<!sea.ptr<64>, i8>\nsea.program @e {\n"
                    "  %nn = sea.nondet \"n\" [1] : i32\n"
                    "  %three = sea.const 3 : i32\n"
                    "  %n = sea.and %nn, %three : i32\n"
                    "  %sz = sea.const 64 : i64\n") +
        (high ? "  %a0 = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>\n"
                "  %hb = sea.const " +
                    std::to_string(-high) +
                    " : i64\n"
                    "  %a = sea.ptr.add %a0, %hb : !sea.ptr<64>, i64\n"
              : std::string("  %a = sea.alloca %sz align 1 [2] : i64 -> "
                            "!sea.ptr<64>\n")) +
        (shadow ? "  %m0 = sea.mem.nondet \"m\" [3] shadow : !m\n"
                : "  %m0 = sea.mem.nondet \"m\" [3] : !m\n") +
        initialMemory() + "  %z = sea.const 0 : i32\n  %lb = sea.const " +
        std::to_string(B) +
        " : i64\n"
        "  sea.loop iter(%z, " +
        loopMemory() +
        " : i32, !m) ins(%n, %lb, %a : i32, i64, "
        "!sea.ptr<64>) "
        "exits [^done] {\n"
        "  ^h(%i: i32, %m: !m, %n_: i32, %lb_: i64, %b: !sea.ptr<64>):\n"
        "    %lt = sea.icmp ult, %i, %n_ : i32\n"
        "    sea.cond_br %lt, ^body, ^o\n"
        "  ^body:\n"
        "    %len = sea.const " +
        std::to_string(B) +
        " : i64\n"
        "    %kc = sea.const " +
        std::to_string(K) +
        " : i32\n"
        "    %ki = sea.mul %i, %kc : i32\n"
        "    %c1 = sea.const 1 : i32\n"
        "    %vv = sea.const " +
        std::to_string(V) +
        " : i8\n    %z8 = sea.const 0 : i8\n"
        "    %lshort = sea.const " +
        std::to_string(B - 1) +
        " : i64\n"
        "    %one64 = sea.const 1 : i64\n"
        "    %lbshort = sea.sub %lb_, %one64 : i64\n";
    std::string mem = "%m";
    for (int q = 0; q < K; ++q) {
      int j = order[q];
      std::string id = std::to_string(q);
      // a gap block is not written (unless the mutation writes it)
      if (masked && !row[j] && !(mut == GapWrite && j == gapVictim))
        continue;
      int blk = (mut == Dup && j == victim) ? other : j;
      int off = d + blk * B + ((mut == Far && j == victim) ? 1 : 0);
      s += "    %p" + id + " = sea.ptr.index %b [%i] strides [" +
           std::to_string(S) + "] offset " + std::to_string(off) +
           " : !sea.ptr<64>, i32\n";
      // the value of block j of iteration i: V + ((K * i + dd + j) & 1)
      // the right value in %r<q>
      if (alt) {
        s += "    %jc" + id + " = sea.const " + std::to_string(dd + j) +
             " : i32\n    %js" + id + " = sea.add %ki, %jc" + id +
             " : i32\n    %jb" + id + " = sea.and %js" + id +
             ", %c1 : i32\n    %jt" + id + " = sea.trunc %jb" + id +
             " : i32 to i8\n    %r" + id + " = sea.add %jt" + id +
             ", %vv : i8\n";
      } else {
        // V + V: the value function says 2V (keeps a computed value)
        s += "    %r" + id + " = sea.add %vv, %vv : i8\n";
      }
      // a wrong value in iteration 1 only: a value assert that checks
      // the wrong tile (always the first) misses it
      if (mut == WrongValue && j == victim)
        s += "    %wq" + id + " = sea.icmp eq, %i, %c1 : i32\n    %wc" + id +
             " = sea.const " + std::to_string(V + 5) + " : i8\n    %v" + id +
             " = sea.select %wq" + id + ", %wc" + id + ", %r" + id + " : i8\n";
      else
        s += "    %v" + id + " = sea.add %r" + id + ", %z8 : i8\n";
      bool shortWrite = mut == Short && j == victim;
      if (kinds[j] == Store) {
        // the B bytes of the block, each %v: zext(v) * 0x0101...01, one
        // byte short with the mutation
        int bytes = shortWrite ? B - 1 : B;
        std::string ty = "i" + std::to_string(8 * bytes);
        uint64_t ones = 0;
        for (int k = 0; k < bytes; ++k)
          ones |= uint64_t(1) << (8 * k);
        if (bytes == 1)
          s += "    %sv" + id + " = sea.add %v" + id + ", %z8 : i8\n";
        else
          s += "    %se" + id + " = sea.zext %v" + id + " : i8 to " + ty +
               "\n    %sk" + id + " = sea.const " + std::to_string(ones) +
               " : " + ty + "\n    %sv" + id + " = sea.mul %se" + id + ", %sk" +
               id + " : " + ty + "\n";
        s += "    %w" + id + " = sea.store " + mem + "[%p" + id + "], %sv" +
             id + " inplace : !m, " + ty + "\n";
        ++stores;
      } else {
        bool input = kinds[j] == MemsetInput;
        inputLengths += input;
        std::string len = input ? (shortWrite ? "%lbshort" : "%lb_")
                                : (shortWrite ? "%lshort" : "%len");
        s += "    %w" + id + " = sea.memset " + mem + "[%p" + id + "], %v" +
             id + ", " + len + " inplace : !m\n";
      }
      mem = "%w" + id;
    }
    s += "    %i1 = sea.add %i, %c1 : i32\n"
         "    sea.loop.next %i1, " +
         mem +
         " : i32, !m\n"
         "  ^o:\n"
         "    sea.loop.exit 0 (%i, %m : i32, !m)\n"
         "  } inv {\n"
         "  ^bb0(%si: i32, %sm: !m, %sn: i32, %slb: i64, %sb: !sea.ptr<64>):\n"
         "    %ok = sea.const 1 : i1\n"
         "    sea.yield %ok\n"
         "  }\n"
         "^done(%ri: i32, %rm: !m):\n";
    for (int c = 0; c < 64; ++c) {
      std::string id = std::to_string(c);
      s += "  %q" + id + " = sea.ptr.index %a [] strides [] offset " + id +
           " : !sea.ptr<64>\n  %x" + id + " = sea.load %rm[%q" + id +
           "] : !m -> i8\n  sea.print \"c" + id + "\" %x" + id + " : i8\n";
    }
    s += "  sea.halt\n}\n";
    return s;
  }

  /// the loop's initial memory: %m0, or for a masked program the gap
  /// function on the object's 64 bytes (%mg), one byte flipped with GapFlip
  /// (%mi)
  std::string loopMemory() const {
    return !masked ? "%m0" : mut == GapFlip ? "%mi" : "%mg";
  }
  std::string initialMemory() const {
    if (!masked)
      return "";
    std::string s = "  %gn = sea.const 64 : i64\n"
                    "  %mg = sea.box.set %m0[%a] (%gt) = 0 to %gn {\n" +
                    gapBody("%gt", "    ") + "  } inplace : !m\n";
    if (mut != GapFlip)
      return s;
    int off = d + gapVictim * B;
    return s + "  %fo = sea.const " + std::to_string(off) +
           " : i64\n  %fp = sea.ptr.add %a, %fo : !sea.ptr<64>, i64\n"
           "  %fv = sea.const " +
           std::to_string(gapOf(off) ^ 1) +
           " : i8\n  %mi = sea.store %mg[%fp], %fv inplace : !m, i8\n";
  }
  /// the ops of gap(e) for the i64 value `e`, ending in a yield (box.set
  /// body) or a return (the gap function)
  std::string gapBody(StringRef e, StringRef ind, bool ret = false) const {
    std::string s;
    s += ind.str() + "%gk = sea.const " + std::to_string(GM) + " : i64\n";
    s += ind.str() + "%gx = sea.mul " + e.str() + ", %gk : i64\n";
    s += ind.str() + "%gc = sea.const " + std::to_string(GC) + " : i64\n";
    s += ind.str() + "%gy = sea.add %gx, %gc : i64\n";
    s += ind.str() + "%gf = sea.const 15 : i64\n";
    s += ind.str() + "%gz = sea.and %gy, %gf : i64\n";
    s += ind.str() + "%gv = sea.trunc %gz : i64 to i8\n";
    s += ind.str() + (ret ? "sea.return %gv : i8\n" : "sea.yield %gv : i8\n");
    return s;
  }

  /// the definitions of the rule functions
  std::string defs() const {
    // lo(i), over (i, n, lb) for fp.lo, over (n, lb, i) (inputs, then
    // the exit's integers) for count
    auto lo = [&](StringRef name, int extra, bool exitArgs = false) {
      return "sea.func @" + name.str() +
             (exitArgs ? "(%n: i32, %lb: i64, %i: i32) -> i64 {\n"
                       : "(%i: i32, %n: i32, %lb: i64) -> i64 {\n") +
             "  %w = sea.sext %i : i32 to i64\n"
             "  %s = sea.const " +
             std::to_string(S) +
             " : i64\n"
             "  %d = sea.const " +
             std::to_string(d + extra) +
             " : i64\n"
             "  %x = sea.mul %w, %s : i64\n"
             "  %y = sea.add %x, %d : i64\n"
             "  sea.return %y : i64\n}\n";
    };
    std::string s = lo("e.loop.1.fp.lo", 0);
    s += "sea.func @e.loop.1.fp.len(%i: i32, %n: i32, %lb: i64) -> i64 {\n"
         "  %l = sea.const " +
         std::to_string(L) + " : i64\n  sea.return %l : i64\n}\n";
    s += "sea.func @e.loop.1.effect.value(%e: i64, %n: i32, %lb: i64) -> "
         "i8 {\n"
         "  %vv = sea.const " +
         std::to_string(V) + " : i8\n";
    if (alt)
      s += "  %bb = sea.const " + std::to_string(B) +
           " : i64\n"
           "  %q = sea.udiv %e, %bb : i64\n"
           "  %one = sea.const 1 : i64\n"
           "  %p = sea.and %q, %one : i64\n"
           "  %t = sea.trunc %p : i64 to i8\n"
           "  %r = sea.add %t, %vv : i8\n";
    else
      s += "  %r = sea.add %vv, %vv : i8\n";
    s += "  sea.return %r : i8\n}\n";
    // count_0(n, i) = lo of the exit state (one more with the mutation)
    s += lo("e.loop.1.effect.count.0", mut == Count ? 1 : 0, true);
    if (masked) {
      // mask(e): block ((e - d) udiv B) urem K is a row
      uint64_t bits = 0;
      for (int j = 0; j < K; ++j)
        bits |= uint64_t(row[j]) << j;
      s += "sea.func @e.loop.1.effect.mask(%e: i64, %n: i32, %lb: i64) -> i1 "
           "{\n"
           "  %d = sea.const " +
           std::to_string(d) +
           " : i64\n  %x = sea.sub %e, %d : i64\n  %bb = sea.const " +
           std::to_string(B) +
           " : i64\n  %q = sea.udiv %x, %bb : i64\n  %kk = sea.const " +
           std::to_string(K) +
           " : i64\n  %r = sea.urem %q, %kk : i64\n  %m = sea.const " +
           std::to_string(bits) +
           " : i64\n  %s = sea.lshr %m, %r : i64\n  %one = sea.const 1 : "
           "i64\n  %b = sea.and %s, %one : i64\n  %t = sea.icmp eq, %b, %one "
           ": i64\n  sea.return %t : i1\n}\n";
      s += "sea.func @e.loop.1.effect.gap(%e: i64, %n: i32, %lb: i64) -> i8 "
           "{\n" +
           gapBody("%e", "  ", true) + "}\n";
    }
    return s;
  }
};

/// The inputs: n and the initial memory's cells from the seed; for S, the
/// fresh state (i) of D6.
class Source : public sea::NondetSource {
public:
  explicit Source(uint64_t seed) : seed(seed) {}
  std::optional<llvm::APInt> freshI;

  FailureOr<llvm::APInt> get(sea::NondetOp op, sea::SiteCtx,
                             std::string &origin, std::string &err) override {
    origin = "oracle";
    unsigned w = op.getType().getIntOrFloatBitWidth();
    if (op.getCallee() == "sea.summary.state") {
      if (!freshI) {
        err = "no value for the fresh state";
        return failure();
      }
      return *freshI;
    }
    return llvm::APInt(64, mix(seed * 0x9E3779B97F4A7C15ull + op.getSite()))
        .trunc(w);
  }
  FailureOr<llvm::APInt> getCell(Operation *siteOp, sea::SiteCtx,
                                 const llvm::APInt &addr, StringRef,
                                 unsigned cellWidth, std::string &origin,
                                 std::string &) override {
    origin = "oracle";
    // the fresh state memory of S: any content (the exiting iteration
    // neither reads nor writes it); the initial memory: hashed, 0..15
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
  /// the last value of the head's argument 0 (i): the state the run exits
  /// from
  std::optional<llvm::APInt> lastI;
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
Run run(sea::ProgramOp p, Source &src, Block *head, bool summarized) {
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
    if (!summarized || !llvm::StringRef(pr.path).starts_with("loop."))
      out.prints.push_back(pr.text);
  return out;
}

sea::ProgramOp programOf(ModuleOp m) {
  return *m.getOps<sea::ProgramOp>().begin();
}

/// `text` with the rules applied (effect on head 1; instrument-only or
/// summarized) and the declarations replaced by `defs`; null on failure.
OwningOpRef<ModuleOp> withRules(MLIRContext &ctx, const std::string &text,
                                const std::string &defs, bool instrumentOnly,
                                bool masked, unsigned seed) {
  OwningOpRef<ModuleOp> m = parseSourceString<ModuleOp>(text, &ctx);
  if (!m)
    return nullptr;
  sea::ProgramOp q = programOf(*m);
  Builder b(&ctx);
  q.walk([&](sea::LoopOp l) {
    l.getHead().getTerminator()->setAttr("sea.block_ids",
                                         b.getStrArrayAttr({"1"}));
  });
  sea::SummarizeOptions opts;
  opts.instrumentOnly = instrumentOnly;
  opts.rules["1"].effect = true;
  opts.rules["1"].masked = masked;
  FailureOr<sea::SummarizeCounts> n = sea::summarizeLoops(q, opts);
  CHECK(succeeded(n) && n->ruled == 1 && n->ruleErrors == 0 &&
            n->summarized == (instrumentOnly ? 0u : 1u),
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

  // kPrograms unmasked programs, then kMasked masked ones
  const unsigned kPrograms = 150, kMasked = 90, kInputs = 4;
  unsigned runs = 0, held = 0, heldLong = 0, heldAlt = 0, differs = 0;
  // shadow programs: runs whose obligations hold, runs that fail
  // sea.loop.nowrap with a box.set that differs from the exit memory
  unsigned shadowHeld = 0, shadowHigh = 0, noWrapDiffers = 0;
  // runs whose obligations hold over a store or a memset of an input
  // length, with two or more iterations; short writes broken and differing
  unsigned heldStore = 0, heldInput = 0, shortDiffers = 0;
  // masked programs: runs whose obligations hold with two or more
  // iterations (on a shadow memory); gap-flip runs that fail sea.loop.gap
  // in S; S failing sea.loop.gap on an initial memory consistent with gap
  // (must stay 0)
  unsigned maskedHeld = 0, maskedShadowHeld = 0, gapFlipFails = 0,
           gapConsistentFails = 0;
  std::map<std::string, unsigned> broken;
  std::map<std::string, unsigned> mutations;
  for (unsigned seed = 0; seed < kPrograms + kMasked; ++seed) {
    EffectGen g(seed);
    g.shape(seed);
    if (seed >= kPrograms)
      g.maskShape(seed);
    std::string text = g.program();
    std::string defs = g.defs();
    ++mutations[mutationName(g.mut)];
    OwningOpRef<ModuleOp> orig = parseSourceString<ModuleOp>(text, &ctx);
    CHECK(orig && succeeded(verify(*orig)),
          "seed " << seed << ": the generated program does not verify\n"
                  << text);
    if (!orig)
      continue;
    OwningOpRef<ModuleOp> inst =
        withRules(ctx, text, defs, true, g.masked, seed);
    OwningOpRef<ModuleOp> sum =
        withRules(ctx, text, defs, false, g.masked, seed);
    if (!inst || !sum)
      continue;
    sea::ProgramOp p = programOf(*orig);
    Block *head = nullptr;
    p.walk([&](sea::LoopOp l) { head = &l.getHead(); });
    CHECK(!sea::findLoopOp(programOf(*sum)),
          "seed " << seed << ": a loop is left in S");

    for (unsigned in = 0; in < kInputs; ++in) {
      uint64_t s = seed * 100 + in;
      Source src(s);
      Run a = run(p, src, head, false);
      ++runs;
      CHECK(a.status == "halted" && a.lastI && a.prints.size() == 64,
            "seed " << seed << " input " << in << ": P\n"
                    << a.show() << text);
      if (a.status != "halted" || !a.lastI)
        continue;
      Source src2(s);
      Run b = run(programOf(*inst), src2, nullptr, false);
      // the rule functions of an unmutated program are right: every
      // obligation holds (completeness of the instrumentation on runs)
      // (near 2^64 the tiles may pass it: sea.loop.nowrap, or within,
      // which compares the keys over the integers, fails there)
      // (a gap byte flipped in the initial memory: an obligation of S
      // only, after the loop)
      CHECK((g.mut != None && g.mut != GapFlip) || b.status == "halted" ||
                (g.high && (b.assertName == "sea.loop.nowrap" ||
                            b.assertName == "sea.loop.within")),
            "seed " << seed << " input " << in
                    << ": an obligation fails on a loop without mutation\n"
                    << b.show() << text << defs);
      Source src3(s);
      src3.freshI = *a.lastI;
      Run c = run(programOf(*sum), src3, nullptr, true);
      if (b.status == "halted" && c.status == "assert-failed" &&
          c.assertName == "sea.loop.gap") {
        // the gap assert fails: only on a flipped gap byte, which is in
        // the written range when the loop runs once or more
        ++held;
        gapFlipFails += g.mut == GapFlip;
        gapConsistentFails += g.mut != GapFlip;
        CHECK(g.mut == GapFlip, "seed " << seed << " input " << in
                                        << ": sea.loop.gap fails on an "
                                           "initial memory consistent with "
                                           "gap\n"
                                        << c.show() << text << defs);
        continue;
      }
      CHECK(!(b.status == "halted" && g.mut == GapFlip &&
              a.lastI->getZExtValue() >= 1),
            "seed " << seed << " input " << in
                    << ": a flipped gap byte in the written range passes "
                       "sea.loop.gap\n"
                    << c.show() << text << defs);
      if (b.status == "halted") {
        // every obligation held on the run: the box.set is the exit
        // memory
        ++held;
        shadowHeld += g.shadow && a.lastI->getZExtValue() >= 2;
        shadowHigh += g.high && a.lastI->getZExtValue() >= 1;
        heldLong += a.lastI->getZExtValue() >= 2;
        heldAlt += g.alt && a.lastI->getZExtValue() >= 1;
        heldStore += g.stores && a.lastI->getZExtValue() >= 2;
        heldInput += g.inputLengths && a.lastI->getZExtValue() >= 2;
        maskedHeld += g.masked && a.lastI->getZExtValue() >= 2;
        maskedShadowHeld +=
            g.masked && g.shadow && a.lastI->getZExtValue() >= 2;
        CHECK(b.prints == a.prints, "seed " << seed << " input " << in
                                            << ": P' differs from P\n--- P\n"
                                            << a.show() << "--- P'\n"
                                            << b.show() << text);
        CHECK(c.status == "halted" && c.prints == a.prints,
              "seed " << seed << " input " << in
                      << ": the effect differs from the loop (mutation "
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
      differs += c.status != "halted" || c.prints != a.prints;
      shortDiffers += g.mut == Short && b.assertName == "sea.loop.value" &&
                      (c.status != "halted" || c.prints != a.prints);
      noWrapDiffers += b.assertName == "sea.loop.nowrap" &&
                       (c.status != "halted" || c.prints != a.prints);
      // only a shadow memory keyed near 2^64 can break the no-wrap
      CHECK(b.assertName != "sea.loop.nowrap" || g.high,
            "seed " << seed << " input " << in
                    << ": sea.loop.nowrap fails on a base at offset 0\n"
                    << b.show() << text);
    }
  }
  llvm::outs() << "programs: " << kPrograms << "\nruns: " << runs
               << "\nheld: " << held << " (two or more iterations: " << heldLong
               << ", offset-dependent value: " << heldAlt
               << ")\nbroken-and-differs: " << differs
               << "\nshadow: held with two or more iterations: " << shadowHeld
               << ", held near 2^64: " << shadowHigh
               << ", nowrap broken and differs: " << noWrapDiffers
               << "\nheld with two or more iterations over a store: "
               << heldStore
               << ", over a memset of an input length: " << heldInput
               << "\nshort write broken and differs: " << shortDiffers
               << "\nmasked programs: " << kMasked
               << ", held with two or more iterations: " << maskedHeld
               << " (shadow: " << maskedShadowHeld
               << "), gap-flip fails sea.loop.gap: " << gapFlipFails
               << "\ngap failures on consistent memory: " << gapConsistentFails
               << "\n";
  for (auto &[k, v] : mutations)
    llvm::outs() << "mutation " << k << ": " << v << "\n";
  for (auto &[k, v] : broken)
    llvm::outs() << "broken " << k << ": " << v << "\n";
  CHECK(heldLong > 0 && heldAlt > 0 && differs > 0 &&
            broken["sea.loop.within"] > 0 && broken["sea.loop.value"] > 0 &&
            broken["sea.loop.tile"] > 0 && broken["sea.loop.count"] > 0 &&
            shadowHeld > 0 && shadowHigh > 0 && noWrapDiffers > 0 &&
            heldStore > 0 && heldInput > 0 && shortDiffers > 0 &&
            maskedHeld > 0 && maskedShadowHeld > 0 && gapFlipFails > 0 &&
            broken["sea.loop.mask"] > 0 && gapConsistentFails == 0,
        "coverage");
  llvm::outs() << "failures: " << failures << "\n";
  return failures ? 1 : 0;
}
