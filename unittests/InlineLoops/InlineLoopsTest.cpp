// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- InlineLoopsTest.cpp - sea.loop vs its CFG form ----------*- C++ -*-===//
//
// Plain-main driver (no gtest). ORACLE (test/README.md): the interpreter's
// sea.loop (contexts c·[n], state rebinding, exits) against the CFG loop
// sea-inline-loops makes of it, whose contexts come from the WTO edge
// rule (docs/design/PureLoops.md, "Minimal first step", 4).
//
// Random structured programs (fixed seeds): a CFG loop (1..2 iterations)
// whose body is a sea.loop that exits straight into the CFG loop's head
// (the edge sea.loop -> head is the CFG loop's feedback edge, so the
// interpreter steps the CFG context on a sea.loop exit), or leaves both
// loops by its break exit. Each sea.loop has an i32 counter, an i32
// accumulator and a memory as state, and an input memory and an i32 as
// `ins` (the CFG counter, or the outer loop's counter). Its body reads an
// i32 nondet, sometimes asserts or assumes on it, loads the input memory
// and stores into the state memory, sometimes passes the state memory on
// one edge of a cond_br only (that edge writes it and ends the iteration,
// the other goes on with the same version), sometimes havocs a cell (a
// memory site in the loop) and reads it back, prints, may run a nested
// sea.loop of the same kind (depth <= 2) that may break out (its break
// exit goes to a block of the outer body that leaves the outer loop by its
// own break exit, or continues it), and may break on a nondet bit. Trip
// counts 1..3, so every run ends.
//
// For each program P:
//   - P verifies, and sea::inlineLoops(P) leaves a verified program with no
//     sea.loop;
//   - on the same inputs, one value per (site, context, cell) from a hash,
//     the interpreter on P and on inline(P) gives the same status, the same
//     print lines and the same reads in order: nondet (site, context,
//     value) and memory cells (site, context, address, value);
//   - sea-lcssa + sea-unroll (bound 6, above every head count) of inline(P)
//     verifies, is loop-free, and runs the same on the same inputs: the
//     unrolled copies carry the contexts the interpreter gives the iterations.
// Coverage that must occur: assert failures, assume blocks, halts by the
// normal and by the break exit, reads in depth-3 contexts (CFG loop and
// two sea.loops), at a sea.loop iteration index 2 and in the second CFG
// iteration, havocked cell reads in a loop, runs through the one-edge
// memory branch.
// --level=abstract: programs of the same shape (other draws, so another
// program for a seed) over !sea.ptr memories: an object from sea.malloc or
// sea.alloca before the loops, passed in as an `ins`, accessed by
// sea.ptr.index in bounds. Each printed value is also compared to a random
// constant by a sea.assert, so the value matters to the status without the
// print; the break exit reads cell 6 of the object. Same checks on status,
// prints and reads (cells by object and offset). --dump writes the program
// without its sea.print ops (they read nothing and change no status) and
// checks the round trip on that text, prints excluded.
// --programs=N, --seeds=a,b,c (no coverage checks), --dump <dir>: see
// test/Transforms/inline-loops-dump.test; --dump writes the corpus.
// --outer=loop: the CFG loop is a sea.loop too (the inner sea.loop exits into
// a block of its body that continues it, so no CFG cycle: contexts stay
// [k, i, ...]); --outer=none: no outer loop (contexts [i, ...]). Either
// with both levels; in these runs the first context entry is the outer
// loop's (or, with none, the first sea.loop's) index.
// Prints `failures: N`.
//
//===----------------------------------------------------------------------===//

#include "sea/Transforms/InlineLoops.h"
#include "sea/Analysis/Wto.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Interp/Fuzz.h"
#include "sea/Interp/Interpreter.h"
#include "sea/Support/WriteFile.h"
#include "sea/Transforms/Lcssa.h"
#include "sea/Transforms/Unroll.h"

#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/MLIRContext.h"
#include "mlir/IR/Verifier.h"
#include "mlir/Parser/Parser.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/raw_ostream.h"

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

/// The program text of one random structured program.
class Gen {
public:
  /// `abstract`: memories of !sea.ptr, objects from sea.malloc / sea.alloca
  /// made before the loops and passed in as an `ins`, accesses by
  /// sea.ptr.index / sea.ptr.add (in bounds), no sea.print (a sea.assert
  /// on the value instead).
  /// `outer`: "cfg" (a CFG loop around the sea.loop), "loop" (a sea.loop
  /// around it: no CFG cycle) or "none".
  /// `prints`: with `abstract`, keep the sea.print ops (next to the
  /// asserts: the same program, the same random draws, so the program of
  /// `prints = false` is the first one without its prints). Placed programs
  /// always print.
  Gen(unsigned seed, bool abstract, std::string outer = "cfg",
      bool prints = true)
      : rng(seed), abstract(abstract), outer(std::move(outer)),
        prints(prints || !abstract) {}

  std::string program() {
    std::string s = std::string("!m = !sea.mem<!sea.") +
                    (abstract ? "ptr" : "addr") +
                    "<64>, i8>\nsea.program @p {\n";
    s += "  %mstart = sea.mem.nondet \"m\" [1] : !m\n";
    s += "  %inm = sea.mem.nondet \"in\" [2] : !m\n";
    s += "  %z = sea.const 0 : i32\n";
    if (abstract) {
      s += "  %osz = sea.const 8 : i64\n";
      s += std::string("  %pa = sea.") + (coin(2) ? "malloc" : "alloca") +
           " %osz align 8 [3] : i64 -> !sea.ptr<64>\n";
    }
    bool brk = coin(2);
    unsigned cfgTrips = 1 + rng() % 2;
    if (outer == "none") {
      s += loop(0, "%z", "%mstart", "%inm", "%z", "%pa", "^nx",
                brk ? "^brk" : "");
      s += "^nx(%nk: i32, %na: i32, %nm: !m):\n"
           "  sea.br ^done(%na, %nm : i32, !m)\n";
    } else if (outer == "loop") {
      // the outer sea.loop (state k, acc, mem); the inner one exits into a
      // block that continues it, its break into one that leaves it
      s += "  sea.loop iter(%z, %z, %mstart : i32, i32, !m) ins(%inm";
      if (abstract)
        s += ", %pa";
      s += std::string(" : !m") + (abstract ? ", !sea.ptr<64>" : "") +
           ") exits [^done" + (brk ? ", ^brk" : "") + "] {\n";
      s += "^oh(%k: i32, %cacc: i32, %cm: !m, %oin: !m";
      if (abstract)
        s += ", %opa: !sea.ptr<64>";
      s += "):\n";
      s += "  %ck = sea.const " + std::to_string(cfgTrips) + " : i32\n";
      s += "  %clt = sea.icmp ult, %k, %ck : i32\n";
      s += "  sea.cond_br %clt, ^cb, ^oexit\n";
      s += "^cb:\n";
      s += loop(0, "%cacc", "%cm", "%oin", "%k", "%opa", "^onext",
                brk ? "^obrk" : "");
      s += "^onext(%nk: i32, %na: i32, %nm: !m):\n"
           "  sea.loop.next %nk, %na, %nm : i32, i32, !m\n"
           "^oexit:\n"
           "  sea.loop.exit 0 (%cacc, %cm : i32, !m)\n";
      if (brk)
        s += "^obrk(%ba: i32, %bm: !m):\n"
             "  sea.loop.exit 1 (%ba, %bm : i32, !m)\n";
      s += "  }\n";
    } else {
      s += "  sea.br ^ch(%z, %z, %mstart : i32, i32, !m)\n";
      s += "^ch(%k: i32, %cacc: i32, %cm: !m):\n";
      s += "  %ck = sea.const " + std::to_string(cfgTrips) + " : i32\n";
      s += "  %clt = sea.icmp ult, %k, %ck : i32\n";
      s += "  sea.cond_br %clt, ^cb, ^done(%cacc, %cm : i32, !m)\n";
      s += "^cb:\n";
      s += loop(0, "%cacc", "%cm", "%inm", "%k", "%pa", "^ch",
                brk ? "^brk" : "");
    }
    s += "^done(%da: i32, %dm: !m):\n";
    s += show("done", "%da", "i32");
    for (unsigned a = 0; a < 4; ++a) {
      std::string n = std::to_string(a);
      s += "  %dk" + n + " = sea.const " + n + " : i64\n";
      if (abstract)
        s += "  %dp" + n + " = sea.ptr.add %pa, %dk" + n +
             " : !sea.ptr<64>, i64\n";
      else
        s += "  %dp" + n + " = sea.addr.from_int %dk" + n +
             " : i64 to !sea.addr<64>\n";
      s += "  %dv" + n + " = sea.load %dm[%dp" + n + "] : !m -> i8\n";
      s += show("cell", "%dv" + n, "i8");
    }
    s += "  sea.halt\n";
    if (brk) {
      s += "^brk(%ba: i32, %bm: !m):\n";
      if (abstract)
        // the only read of cell 6 of the object: marks a halt by the break
        s += "  %bk6 = sea.const 6 : i64\n"
             "  %bp6 = sea.ptr.add %pa, %bk6 : !sea.ptr<64>, i64\n"
             "  %bv6 = sea.load %bm[%bp6] : !m -> i8\n" +
             show("brk6", "%bv6", "i8");
      s += show("brk", "%ba", "i32");
      s += "  sea.halt\n";
    }
    return s + "}\n";
  }

private:
  std::mt19937 rng;
  bool abstract;
  std::string outer;
  bool prints;
  unsigned ids = 0, shows = 0;
  unsigned sites = 10;

  bool coin(unsigned n) { return rng() % n == 0; }
  /// Makes the value of `v` (type `ty`) observable: a print; in abstract
  /// mode also an assert that it differs from a random constant (so the
  /// value matters to the status when the prints are dropped).
  std::string show(const char *tag, const std::string &v, const char *ty,
                   const std::string &ind = "  ") {
    std::string pr =
        prints ? ind + "sea.print \"" + tag + "\" " + v + " : " + ty + "\n"
               : "";
    if (!abstract)
      return pr;
    std::string n = std::to_string(shows++);
    std::string c = std::to_string(rng() % (StringRef(ty) == "i8" ? 16 : 64));
    return pr + ind + "%oc" + n + " = sea.const " + c + " : " + ty + "\n" +
           ind + "%on" + n + " = sea.icmp ne, " + v + ", %oc" + n + " : " + ty +
           "\n" + ind + "sea.assert %on" + n + "\n";
  }
  std::string site() { return std::to_string(sites++); }

  /// A sea.loop (a terminator) with state (0, acc, mem), inputs `in` (a
  /// memory) and `kin` (an i32), exit 0 to `normal`, exit 1 to `brk` if
  /// not empty. Exit 1 takes (i32, !m); so does exit 0, except at depth 0,
  /// where it goes to the CFG loop's head with (kin + 1, acc, mem).
  std::string loop(unsigned depth, const std::string &acc,
                   const std::string &mem, const std::string &in,
                   const std::string &kin, const std::string &pin,
                   const std::string &normal, const std::string &brk) {
    std::string id = std::to_string(ids++);
    auto v = [&](const char *n) { return "%" + std::string(n) + id; };
    auto b = [&](const char *n) { return "^" + std::string(n) + id; };
    std::string ind(depth * 2 + 2, ' ');
    std::string s;
    s += ind + v("c0_") + " = sea.const 0 : i32\n";
    s += ind + "sea.loop iter(" + v("c0_") + ", " + acc + ", " + mem +
         " : i32, i32, !m) ins(" + in + ", " + kin +
         (abstract ? ", " + pin + " : !m, i32, !sea.ptr<64>" : " : !m, i32") +
         ") exits [" + normal + (brk.empty() ? "" : ", " + brk) + "] {\n";
    s += b("h") + "(" + v("i") + ": i32, " + v("a") + ": i32, " + v("m") +
         ": !m, " + v("in") + ": !m, " + v("kin") + ": i32" +
         (abstract ? ", " + v("pa") + ": !sea.ptr<64>" : "") + "):\n";
    unsigned trips = 1 + rng() % 3;
    s += "  " + v("K") + " = sea.const " + std::to_string(trips) + " : i32\n";
    s += "  " + v("lt") + " = sea.icmp ult, " + v("i") + ", " + v("K") +
         " : i32\n";
    s += "  sea.cond_br " + v("lt") + ", " + b("b") + ", " + b("o") + "\n";
    s += b("b") + ":\n";
    s += "  " + v("x") + " = sea.nondet \"x\" [" + site() + "] : i32\n";
    if (coin(3)) {
      s += "  " + v("q") + " = sea.const 7 : i32\n";
      s += "  " + v("ne") + " = sea.icmp ne, " + v("x") + ", " + v("q") +
           " : i32\n  sea.assert " + v("ne") + "\n";
    }
    if (coin(4)) {
      s += "  " + v("q2_") + " = sea.const 6 : i32\n";
      s += "  " + v("ne2_") + " = sea.icmp ne, " + v("x") + ", " + v("q2_") +
           " : i32\n  sea.assume " + v("ne2_") + "\n";
    }
    s += "  " + v("ii") + " = sea.zext " + v("i") + " : i32 to i64\n";
    s += "  " + v("k3_") + " = sea.const 3 : i64\n";
    s +=
        "  " + v("ai") + " = sea.and " + v("ii") + ", " + v("k3_") + " : i64\n";
    if (abstract)
      s += "  " + v("ad") + " = sea.ptr.index " + v("pa") + " [" + v("ai") +
           "] strides [1] offset 0 inbounds : !sea.ptr<64>, i64\n";
    else
      s += "  " + v("ad") + " = sea.addr.from_int " + v("ai") +
           " : i64 to !sea.addr<64>\n";
    s += "  " + v("old") + " = sea.load " + v("in") + "[" + v("ad") +
         "] : !m -> i8\n";
    s += "  " + v("oldw") + " = sea.zext " + v("old") + " : i8 to i32\n";
    s += "  " + v("s0_") + " = sea.add " + v("a") + ", " + v("x") + " : i32\n";
    s +=
        "  " + v("s") + " = sea.add " + v("s0_") + ", " + v("kin") + " : i32\n";
    std::string accNow = v("acc");
    s += "  " + accNow + " = sea.add " + v("s") + ", " + v("oldw") + " : i32\n";
    s += "  " + v("t") + " = sea.trunc " + accNow + " : i32 to i8\n";
    std::string memNow = v("ms");
    s += "  " + memNow + " = sea.store " + v("m") + "[" + v("ad") + "], " +
         v("t") + " inplace : !m, i8\n";
    if (coin(3)) {
      s += "  " + v("l1_") + " = sea.const 1 : i64\n";
      s += "  " + v("mh") + " = sea.memhavoc " + memNow + "[" + v("ad") +
           "], " + v("l1_") + " [" + site() + "] inplace : !m\n";
      memNow = v("mh");
      s += "  " + v("hv") + " = sea.load " + memNow + "[" + v("ad") +
           "] : !m -> i8\n";
      s += "  " + v("hvw") + " = sea.zext " + v("hv") + " : i8 to i32\n";
      s += "  " + v("acch") + " = sea.add " + accNow + ", " + v("hvw") +
           " : i32\n";
      accNow = v("acch");
    }
    if (coin(3)) {
      // the state memory on one edge only: that edge writes it and ends
      // the iteration; the other goes on with the same version
      s += "  " + v("e") + " = sea.nondet \"e\" [" + site() + "] : i1\n";
      s += "  sea.cond_br " + v("e") + ", " + b("p") + "(" + memNow +
           " : !m), " + b("q") + "\n";
      s += b("p") + "(" + v("pm") + ": !m):\n";
      s += "  " + v("pv") + " = sea.const 2 : i8\n";
      s += "  " + v("pm2_") + " = sea.store " + v("pm") + "[" + v("ad") +
           "], " + v("pv") + " inplace : !m, i8\n";
      s += "  " + v("one_p") + " = sea.const 1 : i32\n";
      s += "  " + v("ip") + " = sea.add " + v("i") + ", " + v("one_p") +
           " : i32\n";
      if (prints)
        s += "  sea.print \"edge\" " + v("ip") + " : i32\n";
      s += "  sea.loop.next " + v("ip") + ", " + accNow + ", " + v("pm2_") +
           " : i32, i32, !m\n";
      s += b("q") + ":\n";
    }
    s += show("acc", accNow, "i32");
    if (depth < 2 && coin(2)) {
      // a nested loop; its break exit leaves this loop by its break exit
      // (if it has one) or continues it
      bool inner = coin(2);
      s += loop(depth + 1, accNow, memNow, v("in"), v("i"), v("pa"), b("c"),
                inner ? b("nb") : "");
      if (inner) {
        s += b("nb") + "(" + v("ba") + ": i32, " + v("bm") + ": !m):\n";
        if (!brk.empty() && coin(2)) {
          s += "  sea.loop.exit 1 (" + v("ba") + ", " + v("bm") +
               " : i32, !m)\n";
        } else {
          s += "  " + v("one_b") + " = sea.const 1 : i32\n";
          s += "  " + v("ib") + " = sea.add " + v("i") + ", " + v("one_b") +
               " : i32\n";
          s += "  sea.loop.next " + v("ib") + ", " + v("ba") + ", " + v("bm") +
               " : i32, i32, !m\n";
        }
      }
      s += b("c") + "(" + v("ca") + ": i32, " + v("cm") + ": !m):\n";
      accNow = v("ca");
      memNow = v("cm");
    }
    if (!brk.empty() && coin(2)) {
      s += "  " + v("bc") + " = sea.nondet \"c\" [" + site() + "] : i1\n";
      s += "  sea.cond_br " + v("bc") + ", " + b("x") + ", " + b("n") + "\n";
      s += b("x") + ":\n  sea.loop.exit 1 (" + accNow + ", " + memNow +
           " : i32, !m)\n";
      s += b("n") + ":\n";
    }
    s += "  " + v("one") + " = sea.const 1 : i32\n";
    s +=
        "  " + v("i1_") + " = sea.add " + v("i") + ", " + v("one") + " : i32\n";
    s += "  sea.loop.next " + v("i1_") + ", " + accNow + ", " + memNow +
         " : i32, i32, !m\n";
    s += b("o") + ":\n";
    if (depth == 0) {
      s += "  " + v("one_k") + " = sea.const 1 : i32\n";
      s += "  " + v("kn") + " = sea.add " + v("kin") + ", " + v("one_k") +
           " : i32\n";
      s += "  sea.loop.exit 0 (" + v("kn") + ", " + v("a") + ", " + v("m") +
           " : i32, i32, !m)\n";
    } else {
      s += "  sea.loop.exit 0 (" + v("a") + ", " + v("m") + " : i32, !m)\n";
    }
    s += ind + "}\n";
    return s;
  }
};

/// One value per (site, context[, address]), from a hash and a seed: the
/// same inputs for every program form that asks the same keys.
class HashSource : public sea::NondetSource {
public:
  explicit HashSource(uint64_t seed) : seed(seed) {}
  FailureOr<llvm::APInt> get(sea::NondetOp op, sea::SiteCtx ctx,
                             std::string &origin, std::string &) override {
    origin = "hash";
    unsigned w = op.getType().getIntOrFloatBitWidth();
    // nondet i32 in 0..7 (the asserts / assumes test 7 / 6), bits fair
    uint64_t h = hash(op.getSite(), ctx, 0);
    return llvm::APInt(w, w == 1 ? h & 1 : h % 8);
  }
  FailureOr<llvm::APInt> getCell(Operation *siteOp, sea::SiteCtx ctx,
                                 const llvm::APInt &addr, StringRef object,
                                 unsigned cellWidth, std::string &origin,
                                 std::string &) override {
    origin = "hash";
    uint64_t o = 0; // abstract memories: the object too (0 if none)
    for (char c : object)
      o = (o ^ uint64_t(c)) * 0x100000001B3ull;
    return llvm::APInt(
        cellWidth,
        hash(sea::memSiteOf(siteOp), ctx, 1 + addr.getZExtValue() + o) % 16);
  }

private:
  uint64_t seed;
  uint64_t hash(uint64_t site, sea::SiteCtx ctx, uint64_t addr) const {
    uint64_t h =
        seed * 0x9E3779B97F4A7C15ull ^ (site + 1) * 0xBF58476D1CE4E5B9ull;
    h ^= addr * 0x94D049BB133111EBull;
    for (int64_t c : ctx)
      h = (h ^ uint64_t(c + 1)) * 0x100000001B3ull;
    h ^= h >> 31;
    h *= 0xD6E8FEB86659FD93ull;
    return h ^ (h >> 32);
  }
};

/// A cell as sea-run's input syntax names it: `<addr>`, or for an abstract
/// memory `<object>+<offset>`.
std::string cellAddr(const sea::CellRead &cr) {
  std::string a = llvm::toString(cr.addr, 10, false);
  return cr.object.empty() ? a : cr.object + "+" + a;
}

struct Run {
  std::string status;
  std::vector<std::string> prints;
  std::vector<std::string> reads;
  std::vector<std::string> keys; ///< reads as sea-run --input-file lines
  unsigned maxDepth = 0;
  int64_t maxIndex = 0; ///< a sea.loop index (context entries after the first)
  int64_t maxCfgIndex = 0; ///< the CFG loop's index (the first entry)
  bool edge = false;       ///< ran the one-edge memory branch
  bool havocRead = false;
  bool brkRead = false;  ///< read cell 6: only the abstract break block does
  bool atInLoop = false; ///< the op that ended the run is in a sea.loop
  bool operator==(const Run &o) const {
    return status == o.status && prints == o.prints && reads == o.reads;
  }
};

/// The run of `p` on `src`; `keys`: also the keys it read, as sea-run's
/// --input-file lines.
Run runOn(sea::ProgramOp p, sea::NondetSource &src, bool keys) {
  sea::RunOptions o;
  o.maxSteps = 100000;
  sea::RunResult r = sea::interpret(p, src, o);
  Run out;
  out.status = sea::stringifyRunStatus(r.status).str();
  out.atInLoop = r.at && r.at->getParentOfType<sea::LoopOp>();
  for (const sea::PrintRecord &pr : r.prints) {
    out.prints.push_back(pr.text);
    out.edge |= StringRef(pr.text).starts_with("edge");
  }
  auto note = [&](ArrayRef<int64_t> ctx) {
    out.maxDepth = std::max<unsigned>(out.maxDepth, ctx.size());
    if (!ctx.empty())
      out.maxCfgIndex = std::max(out.maxCfgIndex, ctx.front());
    for (int64_t c : ctx.drop_front(std::min<size_t>(1, ctx.size())))
      out.maxIndex = std::max(out.maxIndex, c);
  };
  for (const sea::NondetRead &rd : r.reads) {
    std::string kv = std::to_string(rd.site) + "@" + sea::ctxText(rd.ctx) +
                     "=" + llvm::toString(rd.value, 10, false);
    out.reads.push_back(kv);
    if (keys)
      out.keys.push_back(kv);
    note(rd.ctx);
  }
  for (const sea::CellRead &cr : r.cellReads) {
    std::string site = std::to_string(sea::memSiteOf(cr.siteOp));
    std::string tail = "@" + sea::ctxText(cr.ctx) + "@" + cellAddr(cr) + "=" +
                       llvm::toString(cr.value, 10, false);
    out.reads.push_back("m" + site + tail);
    if (keys)
      out.keys.push_back(site + tail);
    out.brkRead |= cr.addr == 6;
    if (isa<sea::MemHavocOp>(cr.siteOp) && !cr.ctx.empty())
      out.havocRead = true;
  }
  return out;
}

Run run(sea::ProgramOp p, uint64_t seed, bool keys = false) {
  HashSource src(seed);
  return runOn(p, src, keys);
}

std::string show(const Run &r) {
  std::string s = "status=" + r.status + "\n";
  for (const std::string &p : r.prints)
    s += "  print " + p + "\n";
  for (const std::string &p : r.reads)
    s += "  read " + p + "\n";
  return s;
}

/// Writes `text` to `dir/name`.
void writeFile(const std::string &dir, const std::string &name,
               const std::string &text) {
  std::string err;
  CHECK(succeeded(sea::writeFileAtomic(
            dir + "/" + name,
            [&](llvm::raw_ostream &os) {
              os << text;
              return success();
            },
            err)),
        err);
}

/// The --dump files of one input of seed n, and the round trip check: `q`,
/// the dumped program (the oracle's without its prints, in abstract mode)
/// on the written input file runs as `a`, the run on the hash source (its
/// prints excluded, which the dumped program has not).
void dumpInput(const std::string &dir, unsigned seed, unsigned in,
               sea::ProgramOp q, Run a, bool abstract) {
  std::string input =
      "# seed " + std::to_string(seed) + " input " + std::to_string(in) + "\n";
  std::set<std::string> seen;
  for (const std::string &k : a.keys)
    if (seen.insert(k).second)
      input += k + "\n";
  if (abstract)
    a.prints.clear();
  std::string expect = "status: " + a.status + "\n";
  for (const std::string &s : a.prints)
    expect += "print: " + s + "\n";
  for (const std::string &s : a.reads)
    expect += "read: " + s + "\n";
  std::string stem = "seed-" + std::to_string(seed);
  writeFile(dir, stem + ".input-" + std::to_string(in) + ".txt", input);
  writeFile(dir, stem + ".expect-" + std::to_string(in) + ".txt", expect);
  sea::CorpusEntryText e;
  std::string err;
  sea::InputSource src;
  if (failed(sea::parseCorpusText(input, e, err))) {
    CHECK(false, "dumped input does not parse: " << err);
    return;
  }
  sea::addAssignments(src, e.assignments);
  Run f = runOn(q, src, false);
  CHECK(a == f, "seed " << seed << " input " << in
                        << ": the dumped input gives another run\n--- hash\n"
                        << show(a) << "--- input file\n"
                        << show(f));
}

sea::ProgramOp programOf(ModuleOp m) {
  return *m.getOps<sea::ProgramOp>().begin();
}

} // namespace

int main(int argc, char **argv) {
  llvm::cl::opt<std::string> dump(
      "dump",
      llvm::cl::desc("write each program, its inputs and expected "
                     "results to this directory"),
      llvm::cl::value_desc("dir"));
  llvm::cl::list<unsigned> only(
      "seeds", llvm::cl::CommaSeparated,
      llvm::cl::desc("run these seeds only (default: all; the coverage "
                     "checks are skipped)"));
  llvm::cl::opt<unsigned> programs(
      "programs", llvm::cl::init(400),
      llvm::cl::desc("generate seeds 0 .. N-1 (default 400)"));
  llvm::cl::opt<std::string> outer(
      "outer", llvm::cl::init("cfg"),
      llvm::cl::desc("the loop around the sea.loop: a CFG loop (cfg), a "
                     "sea.loop (loop) or none"));
  llvm::cl::opt<std::string> level(
      "level", llvm::cl::init("placed"),
      llvm::cl::desc("placed (addresses, prints) or abstract (objects, "
                     "pointers; --dump drops the prints)"));
  llvm::cl::ParseCommandLineOptions(argc, argv, "sea.loop random oracle\n");
  if (level != "placed" && level != "abstract") {
    llvm::errs() << "--level: placed or abstract\n";
    return 2;
  }
  if (outer != "cfg" && outer != "loop" && outer != "none") {
    llvm::errs() << "--outer: cfg, loop or none\n";
    return 2;
  }
  const bool abstract = level == "abstract";
  if (!dump.empty()) {
    std::error_code ec = llvm::sys::fs::create_directories(dump);
    if (ec) {
      llvm::errs() << "cannot create " << dump << ": " << ec.message() << "\n";
      return 2;
    }
  }
  MLIRContext ctx;
  ctx.loadDialect<sea::SeaDialect>();
  ctx.printOpOnDiagnostic(true);

  const unsigned kPrograms = programs, kInputs = 8;
  for (unsigned sd : only)
    if (sd >= kPrograms) {
      llvm::errs() << "--seeds: " << sd << " is not below --programs ("
                   << kPrograms << ")\n";
      return 2;
    }
  unsigned ran = 0, assertAtK1 = 0, runs = 0, assertFailed = 0, blocked = 0,
           halted = 0, brkHalts = 0, depth3 = 0, index2 = 0, cfgIndex1 = 0,
           havocReads = 0, edges = 0, nested = 0;
  for (unsigned seed = 0; seed < kPrograms; ++seed) {
    if (!only.empty() && !llvm::is_contained(only, seed))
      continue;
    ++ran;
    std::string text = Gen(seed, abstract, outer).program();
    OwningOpRef<ModuleOp> orig = parseSourceString<ModuleOp>(text, &ctx);
    CHECK(orig && succeeded(verify(*orig)),
          "seed " << seed << ": the generated program does not verify\n"
                  << text);
    if (!orig)
      continue;
    sea::ProgramOp p = programOf(*orig);
    // the dumped program: in abstract mode the oracle's without its prints
    // (they read nothing and change no status)
    std::string dumped = text;
    OwningOpRef<ModuleOp> dumpedMod;
    if (!dump.empty() && abstract) {
      dumped = Gen(seed, abstract, outer, false).program();
      std::string stripped;
      for (StringRef l : llvm::split(text, '\n'))
        if (!l.contains("sea.print"))
          stripped += l.str() + "\n";
      CHECK(stripped == dumped + "\n" || stripped == dumped,
            "seed " << seed << ": the print-free program differs");
    }
    if (!dump.empty()) {
      writeFile(dump, "seed-" + std::to_string(seed) + ".mlir", dumped);
      dumpedMod = parseSourceString<ModuleOp>(dumped, &ctx);
      CHECK(dumpedMod && succeeded(verify(*dumpedMod)),
            "seed " << seed << ": the dumped program does not verify\n"
                    << dumped);
    }
    unsigned loops = 0;
    p.walk([&](sea::LoopOp) { ++loops; });
    nested += loops > (outer == "loop" ? 2 : 1); // an inner nesting

    OwningOpRef<ModuleOp> inl = parseSourceString<ModuleOp>(text, &ctx);
    sea::ProgramOp q = programOf(*inl);
    FailureOr<uint64_t> n = sea::inlineLoops(q);
    CHECK(succeeded(n) && *n == loops, "seed " << seed << ": inlineLoops");
    CHECK(succeeded(verify(*inl)) && !sea::findLoopOp(q),
          "seed " << seed << ": inlined program not verified / loop left");

    OwningOpRef<ModuleOp> unr = parseSourceString<ModuleOp>(text, &ctx);
    sea::ProgramOp u = programOf(*unr);
    bool unrolled = succeeded(sea::inlineLoops(u)) &&
                    succeeded(sea::formLcssa(u)) &&
                    succeeded(sea::unrollProgram(u, 6));
    CHECK(unrolled && succeeded(verify(*unr)),
          "seed " << seed << ": inline + lcssa + unroll failed");
    CHECK(sea::Wto(u.getBody()).numComponents() == 0,
          "seed " << seed << ": the unrolled program has a loop");

    for (unsigned in = 0; in < kInputs; ++in) {
      uint64_t s = seed * 1000 + in;
      Run a = run(p, s, !dump.empty()), b = run(q, s), c = run(u, s);
      ++runs;
      if (dumpedMod)
        dumpInput(dump, seed, in, programOf(*dumpedMod), a, abstract);
      CHECK(a == b, "seed " << seed << " input " << in
                            << ": sea.loop vs inlined differ\n--- sea.loop\n"
                            << show(a) << "--- inlined\n"
                            << show(b) << text);
      CHECK(a == c, "seed " << seed << " input " << in
                            << ": sea.loop vs unrolled differ\n--- sea.loop\n"
                            << show(a) << "--- unrolled\n"
                            << show(c) << text);
      assertFailed += a.status == "assert-failed";
      blocked += a.status == "assume-blocked";
      halted += a.status == "halted";
      brkHalts +=
          a.status == "halted" &&
          ((!a.prints.empty() && StringRef(a.prints.back()).contains("brk")) ||
           a.brkRead);
      depth3 += a.maxDepth >= 3;
      index2 += a.maxIndex >= 2;
      cfgIndex1 += a.maxCfgIndex >= 1;
      assertAtK1 +=
          a.status == "assert-failed" && a.atInLoop && a.maxCfgIndex >= 1;
      havocReads += a.havocRead;
      edges += a.edge;
      CHECK(a.status != "error" && a.status != "step-limit",
            "seed " << seed << " input " << in << ": " << show(a) << text);
    }
  }
  llvm::outs() << "programs: " << ran << " (nested " << nested
               << ")\nruns: " << runs << "\nhalted: " << halted
               << " (by the break exit " << brkHalts
               << ")\nassert-failed: " << assertFailed
               << "\nassume-blocked: " << blocked << "\nruns-depth3: " << depth3
               << "\nruns-index2: " << index2
               << "\nruns-cfg-index1: " << cfgIndex1
               << "\nruns-havoc-read: " << havocReads
               << "\nruns-one-edge-memory: " << edges << "\n";
  if (outer != "cfg")
    llvm::outs() << "runs-assert-failed-at-outer-index1: " << assertAtK1
                 << "\n";
  if (only.empty()) {
    CHECK(outer == "cfg" || assertAtK1 > 0, "no failure at outer index 1");
    CHECK(nested > 0, "no nested loops");
    CHECK(assertFailed > 0 && blocked > 0 && halted > 0 && brkHalts > 0,
          "coverage of the outcomes");
    CHECK(depth3 > 0 && index2 > 0 && cfgIndex1 > 0 && havocReads > 0 &&
              edges > 0,
          "coverage of contexts and paths");
  }
  llvm::outs() << "failures: " << failures << "\n";
  return failures ? 1 : 0;
}
