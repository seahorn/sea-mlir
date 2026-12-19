// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- LiftLoopsTest.cpp - CFG loops vs their sea.loop form -----*- C++ -*-===//
//
// Plain-main driver (no gtest). ORACLE (test/README.md): sea-lift-loops
// against the interpreter (docs/design/PureLoops.md, section 2, "Lifting
// CFG loops").
//
// Random programs (fixed seeds) on a random CFG of 2..10 blocks (br /
// cond_br / halt; reducible and irreducible, nested loops, exits across
// several levels, `continue` of an outer loop, exits into another loop's
// head, unreachable blocks), written in seaimp and put in the form the pass
// takes by sea-lower-seaimp (Mem2Reg: the loop-carried variables and the
// memory become head arguments) and sea-lcssa. State: a fuel counter, an
// i32 accumulator and a memory; inputs: two i32 nondets, used
// asymmetrically (acc + n + in - in2: swapped inputs of one type change
// the values), a second memory defined before every loop and only read,
// and a sea-form memory read in some blocks. Every block decrements the
// fuel, reads an i32 nondet (sites in loops: contexts), sometimes asserts
// or assumes on it, loads from the memories and prints; two thirds of the
// blocks store into the memory (and sometimes havoc a cell, a memory
// site), the others only read it, so some loops, inner ones in
// particular, read the outer loop's state memory as an input and pass it
// on their exits (the lift's exit block outside the body). In a quarter
// of the programs the sea-form memory's root is consumed in place before
// the loops that read it (a stale read): those loops are refused
// (lift.memory-linearity); a cond_br takes its
// first target on a nondet bit while fuel is left, else the second, which
// is on a shortest path to a halt, so every run ends. A few blocks (1 in
// 40) hold a sea.segment, which the pass refuses (lift.allocation); a
// quarter of the programs keep unreachable blocks (lift.dead-code when
// they touch a loop), the others have none. After the lowering, trivial
// head arguments that the lift drops (addTrivialArgs): an i32 one for the
// input at about half the heads (chains through nested heads), a memory
// one for the sea-form memory at one outermost head in about half the
// programs, half of those with an error path that updates the memory in
// place and halts before the loops.
//
// For each program P (sea form, after the lowering above):
//   - sea::liftLoops(P) succeeds and leaves a verified program; the loops
//     it lifted are sea.loop ops, the refused ones are counted per reason;
//   - on the same inputs, one value per (site, context, cell) from a hash,
//     the interpreter on P, on lift(P) and on sea-inline-loops(lift(P))
//     gives the same status, the same print lines and the same reads in
//     order: nondet (site, context, value) and memory cells (site,
//     context, address, value). So the contexts of the sea.loop
//     iterations are the WTO contexts of the CFG loop;
//   - sea-unroll (bound 3) of P and of sea-lcssa(inline(lift(P))) make the
//     same cuts (head id, context) and run the same: the lift keeps the
//     names sea-unroll gives (head ids, site contexts).
// Coverage that must occur: most loops of reducible programs lifted
// (at least 80%), nested sea.loops, sea.loops with a memory input and
// sea.loops with an exit that passes a memory input, trivial head
// arguments dropped (`trivial-args`, `trivial-args-memory`: programs
// whose threaded memory argument is dropped, some with an error path that
// consumes the memory), runs
// that read in a loop at depth 2 and at iteration index 2, assert
// failures, assume blocks, halts, reached cuts, and refusals for
// allocation, memory linearity, dead code and irreducibility. Prints the counts
// and `failures: N`.
// --float=f32|f64: a float variable too, updated in every block by a random
// sea.fp op (float nondets with special values, or the integer nondet
// converted), printed, asserted or assumed on and converted into x, so the
// loops carry float state (lifted loops with one must occur). The float
// draws have a generator of their own, so the default runs are unchanged;
// a float mode's sites shift later site numbers. --programs=N: seeds
// 0 .. N-1.
//
//===----------------------------------------------------------------------===//

#include "sea/Transforms/LiftLoops.h"
#include "sea/Analysis/Wto.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Dialect/SeaImp/SeaImpDialect.h"
#include "sea/Interp/Interpreter.h"
#include "sea/Transforms/InlineLoops.h"
#include "sea/Transforms/Lcssa.h"
#include "sea/Transforms/Passes.h"
#include "sea/Transforms/Unroll.h"

#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/MLIRContext.h"
#include "mlir/IR/Verifier.h"
#include "mlir/Parser/Parser.h"
#include "mlir/Pass/PassManager.h"
#include "llvm/ADT/APFloat.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/raw_ostream.h"

#include <deque>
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

/// The program text of one random seaimp program on a random CFG.
class Gen {
public:
  /// `fl`: "" or a float type ("f32", "f64"): a float variable too, updated
  /// in every block by a sea.fp op (draws from a generator of their own,
  /// so the default runs are unchanged)
  explicit Gen(unsigned seed, std::string fl = "")
      : rng(seed), frng(seed * 31 + 7), fl(std::move(fl)) {}

  std::string program() {
    randomCfg();
    std::string s = "!m = !sea.mem<!sea.addr<64>, i8>\n";
    if (!fl.empty())
      s += "module attributes {sea.fp_env = {nan = \"canonical\", "
           "denormal = \"ieee\", fp_to_int = \"saturate\"}} {\n";
    s += "sea.program @p {\n";
    s += "  %f = seaimp.var \"f\" [1] : !seaimp.var<i32>\n";
    s += "  %x = seaimp.var \"x\" [2] : !seaimp.var<i32>\n";
    s += "  %mem = seaimp.var \"mem\" [3] : !seaimp.var<!m>\n";
    s += "  %inm = seaimp.var \"inm\" [4] : !seaimp.var<!m>\n";
    s += "  %in = sea.nondet \"in\" [5] : i32\n";
    s += "  %in2 = sea.nondet \"in2\" [6] : i32\n";
    // a sea-form memory read in some loops; in some programs its root is
    // consumed (in place) before them: a stale read, which the lift
    // refuses (lift.memory-linearity: not the current version at entry)
    s += "  %q0 = sea.mem.nondet \"q\" [7] : !m\n";
    if (coin(4)) {
      s += "  %qk = sea.const 1 : i64\n";
      s += "  %qa = sea.addr.from_int %qk : i64 to !sea.addr<64>\n";
      s += "  %qv = sea.const 5 : i8\n";
      s += "  %q1 = sea.store %q0[%qa], %qv inplace : !m, i8\n";
    }
    s += "  %fuel = sea.const " + std::to_string(3 + rng() % 10) + " : i32\n";
    s += "  seaimp.set %f, %fuel : !seaimp.var<i32>\n";
    s += "  %zero = sea.const 0 : i32\n";
    s += "  seaimp.set %x, %zero : !seaimp.var<i32>\n";
    if (!fl.empty()) {
      // never set before the blocks: its first read is a float nondet at
      // the variable's site (site 9 is addTrivialArgs' error bit)
      s += "  %g = seaimp.var \"g\" [8] : !seaimp.var<" + fl + ">\n";
    }
    for (unsigned k = 0; k < n; ++k)
      s += block(k);
    return s + (fl.empty() ? "}\n" : "}\n}\n");
  }

private:
  std::mt19937 rng;
  std::mt19937 frng; ///< the float draws only
  std::string fl;
  bool fcoin(unsigned m) { return frng() % m == 0; }
  std::string fpick(std::initializer_list<const char *> xs) {
    return *(xs.begin() + frng() % xs.size());
  }
  std::string rounding() {
    return fpick({"to_nearest_even", "downward", "upward", "toward_zero",
                  "to_nearest_away"});
  }
  /// Block `id`'s float update: g := g op y, y a float nondet or the
  /// block's integer nondet converted; printed; sometimes asserted or
  /// assumed on; sometimes converted (saturating) into the integer
  /// variable x.
  std::string floatPart(const std::string &id) {
    auto v = [&](const char *nm) { return "%" + std::string(nm) + "_" + id; };
    std::string var = "!seaimp.var<" + fl + ">";
    std::string s = "  " + v("gv") + " = seaimp.get %g : " + var + "\n";
    if (fcoin(2))
      s += "  " + v("gy") + " = sea.nondet \"y\" [" + site() + "] : " + fl +
           "\n";
    else
      s += "  " + v("gy") + " = sea.fp.from_si " + rounding() + " " + v("n") +
           " : i32 to " + fl + "\n";
    std::string op =
        fpick({"add", "sub", "mul", "div", "maximum", "minimumnum"});
    if (op == "maximum" || op == "minimumnum")
      s += "  " + v("g1") + " = sea.fp." + op + " " + v("gv") + ", " + v("gy") +
           " : " + fl + "\n";
    else
      s += "  " + v("g1") + " = sea.fp." + op + " " + rounding() + " " +
           v("gv") + ", " + v("gy") + " : " + fl + "\n";
    s += "  seaimp.set %g, " + v("g1") + " : " + var + "\n";
    s += "  sea.print \"g" + id + "\" " + v("g1") + " : " + fl + "\n";
    if (fcoin(5))
      s += "  " + v("gc") + " = sea.const " +
           fpick({"0.0", "1.0", "-1.0", "0.5", "100.0"}) + " : " + fl + "\n  " +
           v("gq") + " = sea.fp.cmp " +
           fpick({"ord", "olt", "ogt", "uge", "une"}) + ", " + v("g1") + ", " +
           v("gc") + " : " + fl + "\n  sea." +
           (fcoin(2) ? "assert " : "assume ") + v("gq") + "\n";
    if (fcoin(3))
      s += "  " + v("gk") + " = sea.fp.to_si " + rounding() + " " + v("g1") +
           " saturating : " + fl + " to i32\n  " + v("x4") + " = sea.add " +
           v("x3") + ", " + v("gk") + " : i32\n  seaimp.set %x, " + v("x4") +
           " : !seaimp.var<i32>\n";
    return s;
  }
  unsigned n = 0;
  std::vector<std::vector<unsigned>> succ;
  unsigned sites = 10;

  bool coin(unsigned m) { return rng() % m == 0; }
  std::string site() { return std::to_string(sites++); }

  /// Random successors; then every block gets a path to a halt (the last
  /// block halts), and a cond_br's second target is on a shortest one.
  void randomCfg() {
    // a quarter of the programs keep unreachable blocks (lift.dead-code)
    bool allowDead = coin(4);
    do
      randomSucc();
    while (!allowDead && !allReachable());
    fixExits();
  }
  bool allReachable() {
    std::vector<bool> seen(n, false);
    std::vector<unsigned> work{0};
    while (!work.empty()) {
      unsigned v = work.back();
      work.pop_back();
      if (seen[v])
        continue;
      seen[v] = true;
      for (unsigned t : succ[v])
        work.push_back(t);
    }
    return llvm::all_of(seen, [](bool b) { return b; });
  }
  void randomSucc() {
    n = 3 + rng() % 9;
    succ.assign(n, {});
    for (unsigned k = 0; k + 1 < n; ++k) {
      auto target = [&] { return 1 + rng() % (n - 1); };
      unsigned kind = rng() % 8; // halt 1/8, br 3/8, cond_br 4/8
      if (k == 0 && kind == 0)
        kind = 1;
      if (kind == 0)
        continue;
      succ[k].push_back(target());
      if (kind >= 4)
        succ[k].push_back(target());
    }
  }
  void fixExits() {
    while (true) {
      std::vector<unsigned> dist = distances();
      int bad = -1;
      for (unsigned k = 0; k < n && bad < 0; ++k)
        if (dist[k] == ~0u)
          bad = k;
      if (bad < 0) {
        for (unsigned k = 0; k < n; ++k)
          if (succ[k].size() == 2 && dist[succ[k][1]] >= dist[k])
            std::swap(succ[k][0], succ[k][1]);
        return;
      }
      // a way out: to the last block (a halt)
      if (succ[bad].size() == 2)
        succ[bad][1] = n - 1;
      else
        succ[bad].push_back(n - 1);
    }
  }
  std::vector<unsigned> distances() {
    std::vector<unsigned> dist(n, ~0u);
    std::deque<unsigned> work;
    for (unsigned k = 0; k < n; ++k)
      if (succ[k].empty()) {
        dist[k] = 0;
        work.push_back(k);
      }
    while (!work.empty()) {
      unsigned v = work.front();
      work.pop_front();
      for (unsigned k = 0; k < n; ++k)
        if (dist[k] == ~0u && llvm::is_contained(succ[k], v)) {
          dist[k] = dist[v] + 1;
          work.push_back(k);
        }
    }
    return dist;
  }

  std::string block(unsigned k) {
    std::string id = std::to_string(k);
    auto v = [&](const char *nm) { return "%" + std::string(nm) + "_" + id; };
    std::string s;
    if (k)
      s += "^b" + id + ":\n";
    s += "  " + v("fv") + " = seaimp.get %f : !seaimp.var<i32>\n";
    s += "  " + v("one") + " = sea.const 1 : i32\n";
    s +=
        "  " + v("fn") + " = sea.sub " + v("fv") + ", " + v("one") + " : i32\n";
    s += "  seaimp.set %f, " + v("fn") + " : !seaimp.var<i32>\n";
    s += "  " + v("n") + " = sea.nondet \"n\" [" + site() + "] : i32\n";
    if (coin(6)) {
      s += "  " + v("q") + " = sea.const 7 : i32\n";
      s += "  " + v("ne") + " = sea.icmp ne, " + v("n") + ", " + v("q") +
           " : i32\n  sea.assert " + v("ne") + "\n";
    }
    if (coin(8)) {
      s += "  " + v("q6") + " = sea.const 6 : i32\n";
      s += "  " + v("ne6") + " = sea.icmp ne, " + v("n") + ", " + v("q6") +
           " : i32\n  sea.assume " + v("ne6") + "\n";
    }
    s += "  " + v("xv") + " = seaimp.get %x : !seaimp.var<i32>\n";
    s += "  " + v("x1") + " = sea.add " + v("xv") + ", " + v("n") + " : i32\n";
    s += "  " + v("x2") + " = sea.add " + v("x1") + ", %in : i32\n";
    // two i32 inputs used asymmetrically: swapped inputs change the value
    s += "  " + v("x3") + " = sea.sub " + v("x2") + ", %in2 : i32\n";
    s += "  seaimp.set %x, " + v("x3") + " : !seaimp.var<i32>\n";
    s += "  " + v("w") + " = sea.zext " + v("n") + " : i32 to i64\n";
    s += "  " + v("k3") + " = sea.const 3 : i64\n";
    s += "  " + v("ai") + " = sea.and " + v("w") + ", " + v("k3") + " : i64\n";
    s += "  " + v("a") + " = sea.addr.from_int " + v("ai") +
         " : i64 to !sea.addr<64>\n";
    s += "  " + v("t") + " = sea.trunc " + v("x2") + " : i32 to i8\n";
    // a third of the blocks only read the memory: loops (inner ones in
    // particular) that read the outer state memory as an input
    bool writes = !coin(3);
    if (writes)
      s += "  seaimp.store %mem[" + v("a") + "], " + v("t") +
           " : !seaimp.var<!m>, i8\n";
    s += "  " + v("l") + " = seaimp.load %inm[" + v("a") +
         "] : !seaimp.var<!m> -> i8\n";
    s += "  sea.print \"in\" " + v("l") + " : i8\n";
    if (writes && coin(4)) {
      s += "  " + v("c1") + " = sea.const 1 : i64\n";
      s += "  seaimp.memhavoc %mem[" + v("a") + "], " + v("c1") + " [" +
           site() + "] : !seaimp.var<!m>\n";
    }
    s += "  " + v("ki") + " = sea.const " + std::to_string(rng() % 4) +
         " : i64\n";
    s += "  " + v("b") + " = sea.addr.from_int " + v("ki") +
         " : i64 to !sea.addr<64>\n";
    s += "  " + v("r") + " = seaimp.load %mem[" + v("b") +
         "] : !seaimp.var<!m> -> i8\n";
    s += "  sea.print \"m" + id + "\" " + v("r") + " : i8\n";
    s += "  sea.print \"x" + id + "\" " + v("x3") + " : i32\n";
    if (!fl.empty())
      s += floatPart(id);
    if (coin(6)) {
      s += "  " + v("qr") + " = sea.load %q0[" + v("a") + "] : !m -> i8\n";
      s += "  sea.print \"q" + id + "\" " + v("qr") + " : i8\n";
    }
    if (coin(40))
      s += "  " + v("seg") + " = sea.segment \"heap." + id + "\" base " +
           std::to_string(4096 * (k + 1)) +
           " : i64 size 8 : i64 align 8 kind \"heap\" : !sea.addr<64>\n";
    if (succ[k].empty())
      return s + "  sea.halt\n";
    if (succ[k].size() == 1)
      return s + "  sea.br ^b" + std::to_string(succ[k][0]) + "\n";
    s += "  " + v("bit") + " = sea.nondet \"c\" [" + site() + "] : i1\n";
    s += "  " + v("z") + " = sea.const 0 : i32\n";
    s += "  " + v("left") + " = sea.icmp sgt, " + v("fn") + ", " + v("z") +
         " : i32\n";
    s += "  " + v("go") + " = sea.and " + v("bit") + ", " + v("left") +
         " : i1\n";
    return s + "  sea.cond_br " + v("go") + ", ^b" +
           std::to_string(succ[k][0]) + ", ^b" + std::to_string(succ[k][1]) +
           "\n";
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
    uint64_t h = hash(op.getSite(), ctx, 0);
    if (auto ft = dyn_cast<FloatType>(op.getType()))
      return floatValue(ft.getFloatSemantics(), h);
    return llvm::APInt(w, w == 1 ? h & 1 : h % 8);
  }
  FailureOr<llvm::APInt> getCell(Operation *siteOp, sea::SiteCtx ctx,
                                 const llvm::APInt &addr, StringRef,
                                 unsigned cellWidth, std::string &origin,
                                 std::string &) override {
    origin = "hash";
    return llvm::APInt(
        cellWidth,
        hash(sea::memSiteOf(siteOp), ctx, 1 + addr.getZExtValue()) % 16);
  }

  /// A float nondet's bits: a special value (signed zeros, infinities,
  /// NaNs, extremes, a subnormal) or a small number, from `h`.
  static llvm::APInt floatValue(const llvm::fltSemantics &sem, uint64_t h) {
    using llvm::APFloat;
    bool neg = (h >> 8) & 1;
    switch (h % 12) {
    case 0:
      return APFloat::getZero(sem, neg).bitcastToAPInt();
    case 1:
      return APFloat::getInf(sem, neg).bitcastToAPInt();
    case 2:
      return APFloat::getQNaN(sem, neg).bitcastToAPInt();
    case 3:
      return APFloat::getLargest(sem, neg).bitcastToAPInt();
    case 4:
      return APFloat::getSmallest(sem, neg).bitcastToAPInt();
    default: {
      APFloat f(sem, (h >> 9) % 16);
      if ((h >> 13) & 1)
        f.add(APFloat(sem, "0.5"), APFloat::rmNearestTiesToEven);
      if (neg)
        f.changeSign();
      return f.bitcastToAPInt();
    }
    }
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

struct Run {
  std::string status;
  std::vector<std::string> prints;
  std::vector<std::string> reads;
  unsigned maxDepth = 0;
  int64_t maxIndex = 0;
  bool operator==(const Run &o) const {
    return status == o.status && prints == o.prints && reads == o.reads;
  }
};

Run run(sea::ProgramOp p, uint64_t seed) {
  HashSource src(seed);
  sea::RunOptions o;
  o.maxSteps = 100000;
  sea::RunResult r = sea::interpret(p, src, o);
  Run out;
  out.status = sea::stringifyRunStatus(r.status).str();
  for (const sea::PrintRecord &pr : r.prints)
    out.prints.push_back(pr.text);
  auto note = [&](ArrayRef<int64_t> ctx) {
    out.maxDepth = std::max<unsigned>(out.maxDepth, ctx.size());
    for (int64_t c : ctx)
      out.maxIndex = std::max(out.maxIndex, c);
  };
  for (const sea::NondetRead &rd : r.reads) {
    out.reads.push_back(std::to_string(rd.site) + "@" + sea::ctxText(rd.ctx) +
                        "=" + llvm::toString(rd.value, 10, false));
    note(rd.ctx);
  }
  for (const sea::CellRead &cr : r.cellReads)
    out.reads.push_back("m" + std::to_string(sea::memSiteOf(cr.siteOp)) + "@" +
                        sea::ctxText(cr.ctx) + "@" +
                        llvm::toString(cr.addr, 10, false) + "=" +
                        llvm::toString(cr.value, 10, false));
  return out;
}

std::string show(const Run &r) {
  std::string s = "status=" + r.status + "\n";
  for (const std::string &p : r.prints)
    s += "  print " + p + "\n";
  for (const std::string &p : r.reads)
    s += "  read " + p + "\n";
  return s;
}

std::string str(Operation *op) {
  std::string s;
  llvm::raw_string_ostream os(s);
  op->print(os);
  return s;
}

sea::ProgramOp programOf(ModuleOp m) {
  return *m.getOps<sea::ProgramOp>().begin();
}

/// Trivial head arguments (sea-lift-loops drops them), in reducible
/// programs: at about half the heads, innermost first, an i32 argument that
/// gets the input %in on the entry edges and itself on the feedback edges
/// (an inner head's entry edges then pass the outer head's argument: a
/// chain); and in about half the programs a memory argument the same way
/// for the sea-form memory %q0, at one outermost head (entered at most once
/// on a path: a memory version is consumed once, so not at two sibling
/// heads, nor at an inner head whose outer head passes it back too; not in
/// a stale-read program, which consumes %q0 before the loops). The uses of
/// %in / %q0 in the component take the argument. Exact: each argument is
/// %in / %q0 on every path. In half the programs with the memory argument,
/// an error path before the loops consumes %q0 in place and halts (a new
/// nondet i1 at the end of the entry block chooses it): a consumer that
/// never reaches the loop, so the argument is still dropped. Deterministic
/// in `seed`; `memThreaded`: 0 if %q0 was not threaded, 1 if it was, 2 if
/// with the error path.
void addTrivialArgs(sea::ProgramOp p, unsigned seed, unsigned &memThreaded) {
  memThreaded = 0;
  Region &body = p.getBody();
  sea::Wto w(body);
  if (w.isIrreducible() || w.numComponents() == 0)
    return;
  Value q0, in;
  body.front().walk([&](Operation *op) {
    if (auto nd = dyn_cast<sea::MemNondetOp>(op); nd && nd.getSite() == 7)
      q0 = nd;
    if (auto nd = dyn_cast<sea::NondetOp>(op); nd && nd.getSite() == 5)
      in = nd;
  });
  if (!q0 || !in)
    return;
  // a stale-read program consumes %q0 in place before the loops: passing
  // it on an edge after that is an error in the interpreter
  bool memArg = llvm::none_of(
      q0.getUses(), [](OpOperand &u) { return sea::isMemConsumer(u); });
  std::mt19937 rng(seed * 7919 + 17);
  std::vector<unsigned> comps;
  for (unsigned c = 0; c < w.numComponents(); ++c)
    comps.push_back(c);
  llvm::stable_sort(comps, [&](unsigned a, unsigned b) {
    return w.component(a).depth > w.component(b).depth;
  });
  auto thread = [&](unsigned c, Value v) {
    Block *h = w.head(c);
    BlockArgument a = h->addArgument(v.getType(), v.getLoc());
    for (auto it = h->pred_begin(), e = h->pred_end(); it != e; ++it) {
      Block *u = *it;
      bool feedback = w.contains(u) && w.isFeedback(u, h);
      cast<BranchOpInterface>(u->getTerminator())
          .getSuccessorOperands(it.getSuccessorIndex())
          .append(feedback ? Value(a) : v);
    }
    v.replaceUsesWithIf(a, [&](OpOperand &use) {
      Block *ub = body.findAncestorBlockInRegion(*use.getOwner()->getBlock());
      return ub && w.contains(ub) && w.componentContains(c, ub);
    });
  };
  for (unsigned c : comps)
    if (rng() % 2 == 0)
      thread(c, in);
  std::vector<unsigned> outer;
  for (unsigned c : comps)
    if (w.component(c).depth == 1)
      outer.push_back(c);
  if (memArg && !outer.empty() && rng() % 2 == 0) {
    thread(outer[rng() % outer.size()], q0);
    memThreaded = 1;
    if (rng() % 2 == 0) {
      memThreaded = 2;
      Block *entry = &body.front();
      Operation *term = entry->getTerminator();
      Location loc = term->getLoc();
      Block *cont = entry->splitBlock(term);
      OpBuilder b(p.getContext());
      Block *err = b.createBlock(&body, body.end());
      auto i64 = b.getI64Type(), i8 = b.getI8Type();
      Value k = sea::ConstOp::create(b, loc, i64, b.getI64IntegerAttr(2));
      Value at = sea::AddrFromIntOp::create(
          b, loc, cast<sea::MemType>(q0.getType()).getIndex(), k);
      Value val = sea::ConstOp::create(b, loc, i8, b.getIntegerAttr(i8, 9));
      sea::StoreOp::create(b, loc, q0.getType(), q0, at, val,
                           /*inplace=*/true, IntegerAttr());
      sea::HaltOp::create(b, loc);
      b.setInsertionPointToEnd(entry);
      Value bit =
          sea::NondetOp::create(b, loc, b.getI1Type(), b.getStringAttr("err"),
                                b.getI64IntegerAttr(9), ArrayAttr());
      sea::CondBrOp::create(b, loc, bit, ValueRange(), ValueRange(), err, cont);
    }
  }
}

/// The text parsed and put in the pass's input form: sea-lower-seaimp,
/// sea-lcssa; then trivial head arguments (addTrivialArgs).
OwningOpRef<ModuleOp> prepare(MLIRContext &ctx, const std::string &text,
                              unsigned seed, unsigned *memThreaded = nullptr) {
  OwningOpRef<ModuleOp> m = parseSourceString<ModuleOp>(text, &ctx);
  if (!m)
    return m;
  PassManager pm(&ctx);
  pm.nest<sea::ProgramOp>().addPass(sea::createLowerSeaImpPass());
  if (failed(pm.run(*m)) || failed(sea::formLcssa(programOf(*m))))
    return nullptr;
  unsigned threaded = 0;
  addTrivialArgs(programOf(*m), seed, threaded);
  if (memThreaded)
    *memThreaded = threaded;
  if (failed(verify(*m)))
    return nullptr;
  return m;
}

/// The cuts of an unrolled program, sorted.
std::vector<std::string> cuts(sea::ProgramOp p) {
  std::vector<std::string> out;
  p.walk([&](sea::UnreachableOp u) {
    if (Attribute a = u->getAttr(sea::kUnrollCutAttr)) {
      std::string s;
      llvm::raw_string_ostream os(s);
      a.print(os);
      out.push_back(s);
    }
  });
  llvm::sort(out);
  return out;
}

unsigned countLoops(Operation *op, unsigned *nested = nullptr,
                    unsigned *withMemInput = nullptr,
                    unsigned *memInputExit = nullptr,
                    unsigned *withFloatState = nullptr) {
  unsigned k = 0;
  op->walk([&](sea::LoopOp l) {
    ++k;
    if (withFloatState &&
        llvm::any_of(l.getIterInit().getTypes(), sea::isSeaFloat))
      ++*withFloatState;
    // an exit block that passes a memory input of the loop itself (the
    // lift's block outside the body for such an exit edge)
    if (memInputExit && llvm::any_of(l.getExits(), [&](Block *e) {
          auto br = dyn_cast<sea::BrOp>(e->getTerminator());
          return br && llvm::any_of(br->getOperands(), [&](Value v) {
                   return isa<sea::MemType>(v.getType()) &&
                          llvm::is_contained(l.getIns(), v);
                 });
        }))
      ++*memInputExit;
    if (nested && l->getParentOfType<sea::LoopOp>())
      ++*nested;
    if (withMemInput && llvm::any_of(l.getIns(), [](Value v) {
          return isa<sea::MemType>(v.getType());
        }))
      ++*withMemInput;
  });
  return k;
}

} // namespace

int main(int argc, char **argv) {
  llvm::cl::opt<std::string> floatTy(
      "float", llvm::cl::init("none"),
      llvm::cl::desc("a float variable updated in every block: none "
                     "(default), f32 or f64"));
  llvm::cl::opt<unsigned> programs(
      "programs", llvm::cl::init(300),
      llvm::cl::desc("generate seeds 0 .. N-1 (default 300)"));
  llvm::cl::ParseCommandLineOptions(argc, argv, "sea-lift-loops oracle\n");
  if (floatTy != "none" && floatTy != "f32" && floatTy != "f64") {
    llvm::errs() << "--float: none, f32 or f64\n";
    return 2;
  }
  const std::string fl = floatTy == "none" ? "" : floatTy.getValue();
  MLIRContext ctx;
  ctx.loadDialect<sea::SeaDialect, sea::imp::SeaImpDialect>();
  ctx.printOpOnDiagnostic(true);

  const unsigned kPrograms = programs, kInputs = 4;
  unsigned runs = 0, assertFailed = 0, blocked = 0, halted = 0, depth2 = 0,
           index2 = 0, reachedCut = 0, nested = 0, memInputs = 0,
           memInputExits = 0, irreducibleProgs = 0, floatState = 0;
  uint64_t lifted = 0, reducibleLoops = 0, refusedReducible = 0,
           trivialArgs = 0, trivialMem = 0, trivialMemErr = 0;
  std::map<std::string, uint64_t> refused;
  for (unsigned seed = 0; seed < kPrograms; ++seed) {
    std::string text = Gen(seed, fl).program();
    unsigned memThreaded = 0;
    OwningOpRef<ModuleOp> orig = prepare(ctx, text, seed, &memThreaded);
    CHECK(orig && succeeded(verify(*orig)),
          "seed " << seed << ": the generated program does not lower\n"
                  << text);
    if (!orig)
      continue;
    sea::ProgramOp p = programOf(*orig);
    sea::Wto w(p.getBody());
    unsigned loops = w.numComponents();
    if (w.isIrreducible())
      ++irreducibleProgs;
    else
      reducibleLoops += loops;
    std::string ptext = str(*orig);

    OwningOpRef<ModuleOp> lft = prepare(ctx, text, seed);
    sea::ProgramOp q = programOf(*lft);
    FailureOr<sea::LiftCounts> lc = sea::liftLoops(q);
    CHECK(succeeded(lc) && succeeded(verify(*lft)),
          "seed " << seed << ": liftLoops failed\n"
                  << ptext);
    if (failed(lc))
      continue;
    uint64_t nRefused = 0;
    for (const auto &[k, m] : lc->refused) {
      refused[k] += m;
      nRefused += m;
    }
    lifted += lc->lifted;
    trivialArgs += lc->trivialArgs;
    // the threaded memory argument dropped: %q0 is passed on no branch and
    // is no loop's state
    if (memThreaded) {
      bool passed = false;
      q.walk([&](sea::MemNondetOp nd) {
        if (nd.getSite() == 7)
          for (OpOperand &u : nd->getUses())
            passed |= sea::isMemConsumer(u) &&
                      isa<sea::LoopOp, BranchOpInterface>(u.getOwner());
      });
      trivialMem += !passed;
      trivialMemErr += !passed && memThreaded == 2;
    }
    if (!w.isIrreducible())
      refusedReducible += nRefused;
    CHECK(lc->lifted + nRefused == loops,
          "seed " << seed << ": lifted + refused != loops");
    CHECK(countLoops(q, &nested, &memInputs, &memInputExits, &floatState) ==
              lc->lifted,
          "seed " << seed << ": sea.loop count != lifted");
    CHECK(sea::Wto(q.getBody()).numComponents() == nRefused,
          "seed " << seed << ": CFG loops left != refused");

    OwningOpRef<ModuleOp> inl = prepare(ctx, text, seed);
    sea::ProgramOp r = programOf(*inl);
    bool inlined = succeeded(sea::liftLoops(r)) &&
                   succeeded(sea::inlineLoops(r)) && succeeded(verify(*inl));
    CHECK(inlined && !sea::findLoopOp(r),
          "seed " << seed << ": inline(lift(P)) failed");

    // sea-unroll names: P vs lcssa(inline(lift(P)))
    std::vector<std::string> cutsP, cutsI;
    OwningOpRef<ModuleOp> unrP, unrI;
    bool unrolled = false;
    if (!w.isIrreducible()) {
      unrP = prepare(ctx, text, seed);
      unrI = prepare(ctx, text, seed);
      sea::ProgramOp up = programOf(*unrP), ui = programOf(*unrI);
      unrolled = succeeded(sea::unrollProgram(up, 3)) &&
                 succeeded(sea::liftLoops(ui)) &&
                 succeeded(sea::inlineLoops(ui)) &&
                 succeeded(sea::formLcssa(ui)) &&
                 succeeded(sea::unrollProgram(ui, 3)) &&
                 succeeded(verify(*unrP)) && succeeded(verify(*unrI));
      CHECK(unrolled, "seed " << seed << ": unrolling failed\n" << ptext);
      if (unrolled) {
        cutsP = cuts(up);
        cutsI = cuts(ui);
        CHECK(cutsP == cutsI, "seed " << seed << ": the cuts of unroll(P) and "
                                      << "unroll(inline(lift(P))) differ\n"
                                      << ptext);
      }
    }

    for (unsigned in = 0; in < kInputs; ++in) {
      uint64_t s = seed * 1000 + in;
      Run a = run(p, s), b = run(q, s), c = run(r, s);
      ++runs;
      CHECK(a == b, "seed " << seed << " input " << in
                            << ": P vs lift(P) differ\n--- P\n"
                            << show(a) << "--- lift(P)\n"
                            << show(b) << str(*lft));
      CHECK(a == c, "seed " << seed << " input " << in
                            << ": P vs inline(lift(P)) differ\n--- P\n"
                            << show(a) << "--- inline(lift(P))\n"
                            << show(c) << ptext);
      CHECK(a.status != "error" && a.status != "step-limit",
            "seed " << seed << " input " << in << ": " << show(a) << ptext);
      if (unrolled) {
        Run up = run(programOf(*unrP), s), ui = run(programOf(*unrI), s);
        CHECK(up == ui, "seed " << seed << " input " << in
                                << ": unroll(P) vs unroll(inline(lift(P))) "
                                   "differ\n--- unroll(P)\n"
                                << show(up) << "--- unroll(inline(lift(P)))\n"
                                << show(ui) << ptext);
        reachedCut += a.status != up.status;
      }
      assertFailed += a.status == "assert-failed";
      blocked += a.status == "assume-blocked";
      halted += a.status == "halted";
      depth2 += a.maxDepth >= 2;
      index2 += a.maxIndex >= 2;
    }
  }
  llvm::outs() << "programs: " << kPrograms
               << " (irreducible: " << irreducibleProgs << ")\n"
               << "loops-lifted: " << lifted << "\n"
               << "trivial-args: " << trivialArgs << "\n"
               << "trivial-args-memory: " << trivialMem
               << " (with an error path: " << trivialMemErr << ")\n";
  for (const auto &[k, m] : refused)
    llvm::outs() << "loops-refused." << k << ": " << m << "\n";
  llvm::outs() << "loops-reducible: " << reducibleLoops
               << " (refused: " << refusedReducible << ")\n"
               << "sea-loops-nested: " << nested
               << "\nsea-loops-memory-input: " << memInputs
               << "\nsea-loops-memory-input-exit: " << memInputExits
               << "\nruns: " << runs << "\nhalted: " << halted
               << "\nassert-failed: " << assertFailed
               << "\nassume-blocked: " << blocked << "\nruns-depth2: " << depth2
               << "\nruns-index2: " << index2
               << "\nruns-unrolled-cut: " << reachedCut << "\n";
  if (!fl.empty())
    llvm::outs() << "float: " << fl << "\nsea-loops-float-state: " << floatState
                 << "\n";
  CHECK(fl.empty() || floatState > 0, "coverage of float loop state");
  CHECK(reducibleLoops > 0 && 5 * refusedReducible <= reducibleLoops,
        "fewer than 80% of the loops of reducible programs lifted");
  CHECK(nested > 0 && memInputs > 0 && memInputExits > 0,
        "coverage of the sea.loop forms");
  CHECK(trivialArgs > 0 && trivialMem > 0 && trivialMemErr > 0,
        "coverage of trivial head arguments");
  CHECK(refused["allocation"] > 0 && refused["irreducible"] > 0 &&
            refused["dead-code"] > 0 && refused["memory-linearity"] > 0,
        "coverage of the refusals");
  CHECK(assertFailed > 0 && blocked > 0 && halted > 0 && reachedCut > 0,
        "coverage of the outcomes");
  CHECK(depth2 > 0 && index2 > 0, "coverage of contexts");
  llvm::outs() << "failures: " << failures << "\n";
  return failures ? 1 : 0;
}
