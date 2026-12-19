// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- PromoteAllocasTest.cpp - private cells vs their variables -*- C++
//-*-===//
//
// Plain-main driver (no gtest). ORACLE (test/README.md): sea-promote-allocas
// against the interpreter (docs/design/PromoteAllocas.md).
//
// Random programs (fixed seeds) on a random CFG of 3..10 blocks (br /
// cond_br / halt, loops), written in seaimp over one byte memory (a nondet
// root, or in a third of the programs a constant root) and lowered by
// sea-lower-seaimp: the program P in sea form. Its objects (sea.alloca):
//   - private cells: a scalar (one slot, i32 or i64) or a struct of three
//     slots (i32 at 0 and 4, i64 at 8) reached by ptr.add and flagged
//     ptr.index of constants; some allocated in a block of the CFG (a new
//     object each time the block runs, in loops too) and accessed there;
//   - decoys, one per escape: the pointer stored (into a sink, which a
//     pointer store keeps), selected between two objects, compared,
//     converted (ptr.base), a memset through it, a symbolic offset, a
//     tracked store and is_modified, two overlapping slots, and (in a
//     sixth of the programs, in one block) a load past the end;
//   - objects allocated in a block of an irreducible CFG stay
//     (irreducible: the interpreter runs it without loop contexts);
//   - in a sixth of the programs a second, non-linear memory (a stale load
//     of a consumed version) with an object of its own; in an eighth a
//     sea.ptr.from_int (every object stays: int-to-ptr).
// Every block decrements a fuel counter, reads an i32 nondet, and stores
// values made from it to random slots or loads and prints them, sometimes
// asserting on a loaded value. A cond_br takes its first target on a
// nondet bit while fuel is left, else the second, on a shortest path to a
// halt.
//
// For each program P:
//   - promoteAllocas(P) then sea-lower-seaimp verifies; every object gets
//     the verdict its kind expects (private: promoted; each decoy its
//     reason; all objects of an int-to-ptr program kept);
//   - on the same inputs the interpreter on P and on the promoted program
//     reaches the same status with the same prints. Inputs: one value per
//     (site, context) from a hash; a memory cell's value a hash of (object,
//     offset); the nondet a promoted slot starts with (made at the alloca)
//     is the little-endian value of the cells the original reads there
//     (the object of that alloca execution), so a read before any write
//     agrees too.
// Coverage that must occur: promoted scalars and structs, objects
// allocated in a loop and read there before a write in a later iteration,
// slots read before any write (nondet and constant roots), every decoy
// reason, assert failures and halts. Prints the counts and `failures: N`.
// --float: some stores of scalar slots write the bits of a float made from
// the nondet and some loads are printed as floats (FloatingPoint.md, "As
// implemented (passes)"); runs with a float print must occur.
// --programs=N: seeds 0 .. N-1 (default 300).
//
//===----------------------------------------------------------------------===//

#include "sea/Transforms/PromoteAllocas.h"
#include "sea/Analysis/Wto.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Dialect/SeaImp/SeaImpDialect.h"
#include "sea/Interp/Interpreter.h"
#include "sea/Transforms/IsolateAllocas.h"
#include "sea/Transforms/Passes.h"

#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/MLIRContext.h"
#include "mlir/IR/Verifier.h"
#include "mlir/Parser/Parser.h"
#include "mlir/Pass/PassManager.h"
#include "llvm/ADT/StringExtras.h"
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

struct Slot {
  int64_t off;
  unsigned width;
};

/// An object of a generated program.
struct Obj {
  std::string kind; // scalar, struct, inloop, or the decoy's reason
  uint64_t site = 0;
  unsigned size = 8;
  std::string ptr;         // the SSA name accesses go through
  std::vector<Slot> slots; // what random accesses use
  int block = 0;           // where it is allocated (0: entry)
  bool random = true;      // takes random accesses
  std::string expected;    // the verdict: "" promoted, else the reason
};

/// The text of one random seaimp program, and its objects. With
/// `isolate`, the objects and verdicts of sea-isolate-allocas (its option
/// symbolic-offsets: `symbolic`); the draws of the promotion mode are the
/// same as without it.
class Gen {
public:
  explicit Gen(unsigned seed, bool isolate = false, bool symbolic = false,
               bool fp = false)
      : isolate(isolate), symbolic(symbolic), fp(fp), rng(seed),
        frng(seed * 131 + 3) {}
  const bool isolate, symbolic;
  /// `--float`: some stores of scalar slots write the bits of a float made
  /// from the nondet (f32 into an i32 slot, f64 into an i64 one), and some
  /// loads are also printed as floats (sometimes asserted `uge 1.0`), so
  /// floats move through the cells the passes rewrite; the float draws
  /// come from a generator of their own, so the default runs are
  /// unchanged
  const bool fp;

  std::vector<Obj> objs;
  bool constRoot = false, intToPtr = false;

  std::string program() {
    randomCfg();
    constRoot = coin(3);
    intToPtr = coin(8);
    std::string s = "!m = !sea.mem<!sea.ptr<64>, i8>\n";
    if (fp)
      s += "module attributes {sea.fp_env = {nan = \"canonical\", "
           "denormal = \"ieee\", fp_to_int = \"saturate\"}} {\n";
    s += "sea.program @p {\n";
    s += "  %f = seaimp.var \"f\" [1] : !seaimp.var<i32>\n";
    if (constRoot) {
      s += "  %ini = sea.const " + std::to_string(rng() % 256) + " : i8\n";
      s += "  %mem = seaimp.var \"mem\" init %ini : !seaimp.var<!m>\n";
    } else {
      s += "  %mem = seaimp.var \"mem\" [2] : !seaimp.var<!m>\n";
    }
    s += "  %fuel = sea.const " + std::to_string(3 + rng() % 10) + " : i32\n";
    s += "  seaimp.set %f, %fuel : !seaimp.var<i32>\n";
    s += "  %c0 = sea.const 0 : i64\n";
    s += "  %c1 = sea.const 1 : i64\n";
    s += "  %c4 = sea.const 4 : i64\n";
    s += "  %c8 = sea.const 8 : i64\n";
    s += "  %c16 = sea.const 16 : i64\n";
    if (isolate)
      s += "  %c32 = sea.const 32 : i64\n";
    s += "  %e0 = sea.nondet \"e\" [3] : i32\n";
    makeObjects(s);
    for (unsigned k = 0; k < n; ++k)
      s += block(k);
    return s + (fp ? "}\n}\n" : "}\n");
  }

private:
  std::mt19937 rng;
  std::mt19937 frng; ///< the float draws only
  bool fcoin(unsigned m) { return frng() % m == 0; }
  std::string rounding() {
    static const char *kModes[] = {"to_nearest_even", "downward", "upward",
                                   "toward_zero", "to_nearest_away"};
    return kModes[frng() % std::size(kModes)];
  }
  unsigned n = 0;
  std::vector<std::vector<unsigned>> succ;
  unsigned sites = 10;
  unsigned tmp = 0;
  int oobBlock = -1;

  bool coin(unsigned m) { return rng() % m == 0; }
  std::string site() { return std::to_string(sites++); }
  std::string fresh() { return "%t" + std::to_string(tmp++); }

  Obj &add(std::string kind, std::vector<Slot> slots, unsigned size,
           std::string expected) {
    Obj o;
    o.kind = std::move(kind);
    o.site = sites++;
    o.size = size;
    o.ptr = "%o" + std::to_string(o.site);
    o.slots = std::move(slots);
    o.expected = std::move(expected);
    objs.push_back(o);
    return objs.back();
  }
  std::string alloca(const Obj &o) {
    return "  " + o.ptr + " = seaimp.alloca %mem, %c" + std::to_string(o.size) +
           " align 8 [" + std::to_string(o.site) +
           "] : !seaimp.var<!m>, i64 -> !sea.ptr<64>\n";
  }

  void makeObjects(std::string &s) {
    const std::vector<Slot> scalar32{{0, 32}}, scalar64{{0, 64}},
        fields{{0, 32}, {4, 32}, {8, 64}};
    unsigned nPrivate = 1 + rng() % 3;
    for (unsigned i = 0; i < nPrivate; ++i) {
      unsigned k = rng() % 3;
      if (k == 2)
        add("struct", fields, 16, "");
      else
        add("scalar", k ? scalar64 : scalar32, 8, "");
    }
    // an object allocated in a block of the CFG (maybe a loop)
    if (n > 1 && coin(2)) {
      Obj &o = add("inloop", scalar32, 8, "");
      o.block = 1 + rng() % (n - 1);
      o.random = false;
    }
    // decoys: a few per program
    static const char *kDecoys[] = {"stored",    "passed",         "compared",
                                    "converted", "range-op",       "tracked",
                                    "width",     "symbolic-offset"};
    unsigned nDecoys = rng() % 4;
    for (unsigned i = 0; i < nDecoys; ++i)
      add(kDecoys[rng() % std::size(kDecoys)], scalar32, 8, "");
    if (n > 1 && coin(6)) {
      Obj &o = add("out-of-bounds", scalar32, 8, "out-of-bounds");
      oobBlock = 1 + rng() % (n - 1);
      (void)o;
    }
    // isolation only: arrays of 32 bytes accessed at several widths, at
    // symbolic offsets (array) or constant ones (carray)
    if (isolate) {
      unsigned nArrays = 1 + rng() % 2;
      for (unsigned i = 0; i < nArrays; ++i)
        add(coin(3) ? "carray" : "array", {}, 32, "");
    }
    for (Obj &o : objs)
      if (o.kind != "scalar" && o.kind != "struct" && o.kind != "inloop")
        o.expected = o.kind;
    // isolation keeps every access: overlapping slots are no reason, and
    // symbolic offsets only without the option
    if (isolate)
      for (Obj &o : objs) {
        if (o.kind == "width" || o.kind == "carray")
          o.expected = "";
        if (o.kind == "symbolic-offset" || o.kind == "array")
          o.expected = symbolic ? "" : "symbolic-offset";
      }

    // the entry: allocations, then each decoy's escape
    std::vector<Obj> extra;
    for (const Obj &o : objs)
      if (o.block == 0)
        s += alloca(o);
    size_t count = objs.size();
    for (size_t i = 0; i < count; ++i) {
      Obj &o = objs[i];
      if (o.kind == "stored") {
        Obj &sink = add("pointer", {}, 8, "pointer");
        sink.random = false;
        s += alloca(sink);
        s += "  seaimp.store %mem[" + sink.ptr + "], " + objs[i].ptr +
             " : !seaimp.var<!m>, !sea.ptr<64>\n";
        if (isolate) {
          // the escape used: a write through the pointer loaded back
          std::string r = fresh();
          s += "  " + r + " = seaimp.load %mem[" + sink.ptr +
               "] : !seaimp.var<!m> -> !sea.ptr<64>\n";
          s += "  seaimp.store %mem[" + r + "], %e0 : !seaimp.var<!m>, i32\n";
        }
      } else if (o.kind == "passed") {
        // a select between it and a second object (passed as well)
        Obj &other = add("passed", {{0, 32}}, 8, "passed");
        s += alloca(other);
        Obj &me = objs[i];
        std::string sel = "%sel" + std::to_string(me.site);
        s += "  %pb" + std::to_string(me.site) + " = sea.nondet \"pb\" [" +
             site() + "] : i1\n";
        s += "  " + sel + " = sea.select %pb" + std::to_string(me.site) + ", " +
             me.ptr + ", " + other.ptr + " : !sea.ptr<64>\n";
        me.ptr = sel;
      } else if (o.kind == "compared") {
        std::string t = fresh();
        s += "  %nl" + std::to_string(o.site) +
             " = sea.ptr.null : !sea.ptr<64>\n";
        s += "  " + t + " = sea.ptr.cmp eq, " + o.ptr + ", %nl" +
             std::to_string(o.site) + " : !sea.ptr<64>\n";
        s += "  sea.print \"cmp\" " + t + " : i1\n";
      } else if (o.kind == "converted") {
        std::string q = "%pq" + std::to_string(o.site);
        s += "  " + q + " = sea.ptr.add " + o.ptr +
             ", %c4 : !sea.ptr<64>, i64\n";
        s += "  %pbase" + std::to_string(o.site) + " = sea.ptr.base " + q +
             " : !sea.ptr<64>\n";
        objs[i].ptr = "%pbase" + std::to_string(o.site);
      } else if (o.kind == "range-op") {
        s += "  %ms" + std::to_string(o.site) + " = sea.const " +
             std::to_string(rng() % 256) + " : i8\n";
        s += "  seaimp.memset %mem[" + o.ptr + "], %ms" +
             std::to_string(o.site) + ", %c8 : !seaimp.var<!m>\n";
      } else if (o.kind == "tracked") {
        std::string t = fresh();
        s += "  seaimp.store %mem[" + o.ptr +
             "], %e0 tracked : "
             "!seaimp.var<!m>, i32\n";
        s += "  " + t + " = seaimp.is_modified %mem[" + o.ptr +
             "] : !seaimp.var<!m>\n";
        s += "  sea.print \"mod\" " + t + " : i1\n";
      } else if (o.kind == "width") {
        std::string q = fresh(), t = fresh();
        s += "  seaimp.store %mem[" + o.ptr + "], %e0 : !seaimp.var<!m>, i32\n";
        s += "  " + q + " = sea.ptr.add " + o.ptr +
             ", %c1 : !sea.ptr<64>, i64\n";
        s += "  " + t + " = seaimp.load %mem[" + q +
             "] : !seaimp.var<!m> -> i8\n";
        s += "  sea.print \"w\" " + t + " : i8\n";
      } else if (o.kind == "symbolic-offset") {
        std::string w = fresh(), a = fresh(), q = fresh();
        s += "  " + w + " = sea.zext %e0 : i32 to i64\n";
        s += "  %k3" + std::to_string(o.site) + " = sea.const 3 : i64\n";
        s += "  " + a + " = sea.and " + w + ", %k3" + std::to_string(o.site) +
             " : i64\n";
        s += "  " + q + " = sea.ptr.add " + o.ptr + ", " + a +
             " : !sea.ptr<64>, i64\n";
        s += "  %sb" + std::to_string(o.site) + " = sea.const 9 : i8\n";
        s += "  seaimp.store %mem[" + q + "], %sb" + std::to_string(o.site) +
             " : !seaimp.var<!m>, i8\n";
      }
    }
    // every array is accessed once in the entry (in bounds): its verdict
    // does not depend on the random accesses
    for (size_t i = 0; i < objs.size(); ++i)
      if (objs[i].kind == "array" || objs[i].kind == "carray")
        arrayAccess(s, objs[i], "%e0", /*mayLeave=*/false);
    // a second memory, not linear (a load of its consumed root), with an
    // object of its own
    if (coin(6)) {
      Obj &o = add("non-linear", {}, 8, "non-linear");
      o.random = false;
      s += "  %q0 = sea.mem.nondet \"q\" [" + site() + "] : !m\n";
      s += "  " + o.ptr + " = sea.alloca %c8 align 8 [" +
           std::to_string(o.site) + "] : i64 -> !sea.ptr<64>\n";
      s += "  %q1 = sea.store %q0[" + o.ptr + "], %e0 inplace : !m, i32\n";
      s += "  %qr = sea.load %q0[" + o.ptr + "] : !m -> i32\n";
      s += "  sea.print \"q\" %qr : i32\n";
    }
    if (intToPtr) {
      s += "  %ip = sea.ptr.from_int %c0 : i64 to !sea.ptr<64>\n";
      // program-wide reasons come after the per-object ones; int-to-ptr
      // before non-linear
      for (Obj &o : objs)
        if (o.expected.empty() || o.expected == "non-linear")
          o.expected = "int-to-ptr";
    }
  }

  /// Random successors; every block reachable and on a path to a halt.
  void randomCfg() {
    do
      randomSucc();
    while (!allReachable());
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
    n = 3 + rng() % 8;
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

  /// A pointer to `sl` of `o`, made in the current block.
  std::string addrOf(std::string &s, const Obj &o, Slot sl) {
    if (sl.off == 0 && coin(2))
      return o.ptr;
    std::string q = fresh();
    if (o.kind == "struct" && coin(2)) {
      // a flagged GEP of constants: index 1 of stride off (or 2 of off/2)
      std::string i = fresh();
      int64_t idx = sl.off % 2 == 0 && sl.off ? 2 : 1;
      int64_t stride = sl.off ? sl.off / idx : 4;
      if (!sl.off)
        idx = 0;
      s += "  " + i + " = sea.const " + std::to_string(idx) + " : i64\n";
      s += "  " + q + " = sea.ptr.index " + o.ptr + " [" + i + "] strides [" +
           std::to_string(stride) + "] offset 0 inbounds : !sea.ptr<64>, i64\n";
      return q;
    }
    std::string k = fresh();
    s += "  " + k + " = sea.const " + std::to_string(sl.off) + " : i64\n";
    s += "  " + q + " = sea.ptr.add " + o.ptr + ", " + k +
         " : !sea.ptr<64>, i64\n";
    return q;
  }

  /// An access of an array (isolation): a width of 8..64 bits at a
  /// symbolic offset zext(nv) * stride, in bounds for nv < 8 unless the
  /// stride is the out-of-bounds one (5), or at a constant offset (carray).
  void arrayAccess(std::string &s, const Obj &o, const std::string &nv,
                   bool mayLeave = true) {
    static const unsigned kWidths[] = {8, 16, 32, 64};
    unsigned w = kWidths[rng() % 4];
    std::string ty = "i" + std::to_string(w);
    std::string q = fresh(), k = fresh();
    if (o.kind == "carray") {
      s += "  " + k + " = sea.const " +
           std::to_string(rng() % (o.size - w / 8 + 1)) + " : i64\n";
      s += "  " + q + " = sea.ptr.add " + o.ptr + ", " + k +
           " : !sea.ptr<64>, i64\n";
    } else {
      unsigned stride = mayLeave && coin(12)
                            ? 5
                            : (w == 64 ? 1 + rng() % 2 : 1u << (rng() % 3));
      std::string x = fresh();
      s += "  " + x + " = sea.zext " + nv + " : i32 to i64\n";
      s += "  " + k + " = sea.const " + std::to_string(stride) + " : i64\n";
      if (coin(2)) {
        std::string o2 = fresh();
        s += "  " + o2 + " = sea.mul " + x + ", " + k + " : i64\n";
        s += "  " + q + " = sea.ptr.add " + o.ptr + ", " + o2 +
             " : !sea.ptr<64>, i64\n";
      } else {
        s += "  " + q + " = sea.ptr.index " + o.ptr + " [" + x + "] strides [" +
             std::to_string(stride) + "] offset 0 : !sea.ptr<64>, i64\n";
      }
    }
    if (coin(2)) {
      std::string v = nv;
      if (w != 32) {
        v = fresh();
        s += "  " + v + " = sea." + (w < 32 ? "trunc " : "sext ") + nv +
             " : i32 to " + ty + "\n";
      }
      s += "  seaimp.store %mem[" + q + "], " + v + " : !seaimp.var<!m>, " +
           ty + "\n";
    } else {
      std::string l = fresh();
      s += "  " + l + " = seaimp.load %mem[" + q + "] : !seaimp.var<!m> -> " +
           ty + "\n";
      s += "  sea.print \"a" + std::to_string(o.site) + "\" " + l + " : " + ty +
           "\n";
    }
  }

  void access(std::string &s, const Obj &o, const std::string &nv) {
    if (o.kind == "array" || o.kind == "carray")
      return arrayAccess(s, o, nv);
    Slot sl = o.slots[rng() % o.slots.size()];
    std::string a = addrOf(s, o, sl);
    std::string ty = "i" + std::to_string(sl.width);
    if (coin(2)) {
      std::string k = fresh(), v = fresh(), w = fresh();
      s += "  " + k + " = sea.const " + std::to_string(rng() % 5) + " : i32\n";
      s += "  " + v + " = sea.add " + nv + ", " + k + " : i32\n";
      if (sl.width == 64)
        s += "  " + w + " = sea.sext " + v + " : i32 to i64\n";
      else
        w = v;
      if (fp && fcoin(2)) {
        // the bits of the float v (rounded) instead
        std::string fty = sl.width == 64 ? "f64" : "f32";
        std::string ff = fresh(), fb = fresh();
        s += "  " + ff + " = sea.fp.from_si " + rounding() + " " + v +
             " : i32 to " + fty + "\n";
        s += "  " + fb + " = sea.bitcast " + ff + " : " + fty + " to " + ty +
             "\n";
        w = fb;
      }
      s += "  seaimp.store %mem[" + a + "], " + w + " : !seaimp.var<!m>, " +
           ty + "\n";
    } else {
      std::string l = fresh();
      s += "  " + l + " = seaimp.load %mem[" + a + "] : !seaimp.var<!m> -> " +
           ty + "\n";
      s += "  sea.print \"o" + std::to_string(o.site) + "_" +
           std::to_string(sl.off) + "\" " + l + " : " + ty + "\n";
      if (coin(5)) {
        std::string k = fresh(), c = fresh();
        s += "  " + k + " = sea.const 3 : " + ty + "\n";
        s += "  " + c + " = sea.icmp ne, " + l + ", " + k + " : " + ty + "\n";
        s += "  sea.assert " + c + "\n";
      }
      if (fp && fcoin(2)) {
        // the loaded bits as a float: printed, sometimes asserted not
        // below one (fails on most loaded values, never on a NaN)
        std::string fty = sl.width == 64 ? "f64" : "f32";
        std::string lf = fresh();
        s += "  " + lf + " = sea.bitcast " + l + " : " + ty + " to " + fty +
             "\n";
        s += "  sea.print \"f" + std::to_string(o.site) + "_" +
             std::to_string(sl.off) + "\" " + lf + " : " + fty + "\n";
        if (fcoin(4)) {
          std::string one = fresh(), c = fresh();
          s += "  " + one + " = sea.const 1.0 : " + fty + "\n";
          s += "  " + c + " = sea.fp.cmp uge, " + lf + ", " + one + " : " +
               fty + "\n";
          s += "  sea.assert " + c + "\n";
        }
      }
    }
  }

  std::string block(unsigned k) {
    std::string id = std::to_string(k);
    std::string s;
    if (k)
      s += "^b" + id + ":\n";
    std::string fv = "%fv" + id, fn = "%fn" + id, nv = "%n" + id;
    s += "  " + fv + " = seaimp.get %f : !seaimp.var<i32>\n";
    s += "  %one" + id + " = sea.const 1 : i32\n";
    s += "  " + fn + " = sea.sub " + fv + ", %one" + id + " : i32\n";
    s += "  seaimp.set %f, " + fn + " : !seaimp.var<i32>\n";
    s += "  " + nv + " = sea.nondet \"n\" [" + site() + "] : i32\n";
    for (const Obj &o : objs)
      if (o.block == int(k) && k) {
        // allocated here: read (the fresh object), write, read again
        s += alloca(o);
        for (unsigned j = 0; j < 3; ++j) {
          std::string l = fresh();
          if (j == 1) {
            s += "  seaimp.store %mem[" + o.ptr + "], " + nv +
                 " : !seaimp.var<!m>, i32\n";
            continue;
          }
          s += "  " + l + " = seaimp.load %mem[" + o.ptr +
               "] : !seaimp.var<!m> -> i32\n";
          s += "  sea.print \"in" + std::to_string(j) + "\" " + l + " : i32\n";
        }
      }
    std::vector<const Obj *> pool;
    for (const Obj &o : objs)
      if (o.random && o.block == 0)
        pool.push_back(&o);
    unsigned nAcc = pool.empty() ? 0 : 1 + rng() % 3;
    for (unsigned j = 0; j < nAcc; ++j)
      access(s, *pool[rng() % pool.size()], nv);
    if (int(k) == oobBlock)
      for (const Obj &o : objs)
        if (o.kind == "out-of-bounds") {
          std::string q = fresh(), c = fresh(), l = fresh();
          s += "  " + c + " = sea.const 6 : i64\n";
          s += "  " + q + " = sea.ptr.add " + o.ptr + ", " + c +
               " : !sea.ptr<64>, i64\n";
          s += "  " + l + " = seaimp.load %mem[" + q +
               "] : !seaimp.var<!m> -> i32\n";
          s += "  sea.print \"oob\" " + l + " : i32\n";
        }
    if (succ[k].empty())
      return s + "  sea.halt\n";
    if (succ[k].size() == 1)
      return s + "  sea.br ^b" + std::to_string(succ[k][0]) + "\n";
    s += "  %bit" + id + " = sea.nondet \"c\" [" + site() + "] : i1\n";
    s += "  %z" + id + " = sea.const 0 : i32\n";
    s += "  %left" + id + " = sea.icmp sgt, " + fn + ", %z" + id + " : i32\n";
    s += "  %go" + id + " = sea.and %bit" + id + ", %left" + id + " : i1\n";
    return s + "  sea.cond_br %go" + id + ", ^b" + std::to_string(succ[k][0]) +
           ", ^b" + std::to_string(succ[k][1]) + "\n";
  }
};

uint64_t mix(uint64_t h) {
  h ^= h >> 31;
  h *= 0xD6E8FEB86659FD93ull;
  return h ^ (h >> 32);
}

/// Inputs: one value per (site, context); a memory cell a hash of (object,
/// offset); the initial nondet of a promoted slot the cells it stands for.
/// With `rootOf` (isolation), a cell is a hash of (root site, object,
/// offset), and the root of an isolated object's memory (a key of rootOf)
/// reads the cells of the root its object came from.
class HashSource : public sea::NondetSource {
public:
  HashSource(uint64_t seed, const std::map<uint64_t, sea::PromotedSlot> &initOf,
             const std::map<uint64_t, uint64_t> *rootOf = nullptr)
      : seed(seed), initOf(initOf), rootOf(rootOf) {}
  FailureOr<llvm::APInt> get(sea::NondetOp op, sea::SiteCtx ctx,
                             std::string &origin, std::string &) override {
    origin = "hash";
    unsigned w = op.getType().getIntOrFloatBitWidth();
    auto it = initOf.find(op.getSite());
    if (it != initOf.end()) {
      ++initReads;
      initInLoop += !ctx.empty();
      std::string object = "stack." + sea::siteKey(it->second.allocaSite, ctx);
      llvm::APInt v(w, 0);
      for (unsigned j = 0; j < w / 8; ++j)
        v.insertBits(llvm::APInt(8, cell(object, it->second.slot.offset + j)),
                     8 * j);
      return v;
    }
    uint64_t h = seed * 0x9E3779B97F4A7C15ull ^
                 (op.getSite() + 1) * 0xBF58476D1CE4E5B9ull;
    for (int64_t c : ctx)
      h = (h ^ uint64_t(c + 1)) * 0x100000001B3ull;
    h = mix(h);
    return llvm::APInt(w, w == 1 ? h & 1 : h % 8);
  }
  FailureOr<llvm::APInt> getCell(Operation *siteOp, sea::SiteCtx,
                                 const llvm::APInt &addr, StringRef object,
                                 unsigned cellWidth, std::string &origin,
                                 std::string &) override {
    origin = "hash";
    if (!rootOf)
      return llvm::APInt(cellWidth, cell(object, addr.getZExtValue()));
    uint64_t site = 0;
    if (auto ns = dyn_cast<sea::NondetSiteOpInterface>(siteOp))
      site = ns.getSite().value_or(0);
    if (auto it = rootOf->find(site); it != rootOf->end()) {
      site = it->second;
      ++initReads;
    }
    return llvm::APInt(cellWidth,
                       cell(object, addr.getZExtValue()) ^
                           (mix(site * 0xBF58476D1CE4E5B9ull) % 256));
  }
  unsigned initReads = 0, initInLoop = 0;

private:
  uint64_t seed;
  const std::map<uint64_t, sea::PromotedSlot> &initOf;
  const std::map<uint64_t, uint64_t> *rootOf;
  uint64_t cell(StringRef object, uint64_t off) const {
    return mix(seed * 0x9E3779B97F4A7C15ull ^ llvm::xxh3_64bits(object) ^
               (off + 1) * 0x94D049BB133111EBull) %
           256;
  }
};

struct Run {
  std::string status;
  std::vector<std::string> prints;
  std::string message; // isolation: the error (out of bounds) too
  bool operator==(const Run &o) const {
    return status == o.status && prints == o.prints && message == o.message;
  }
};

Run run(sea::ProgramOp p, HashSource &src, bool withMessage = false) {
  sea::RunOptions o;
  o.maxSteps = 100000;
  sea::RunResult r = sea::interpret(p, src, o);
  Run out;
  if (withMessage)
    out.message = r.message;
  out.status = sea::stringifyRunStatus(r.status).str();
  for (const sea::PrintRecord &pr : r.prints)
    out.prints.push_back(pr.text);
  return out;
}

std::string show(const Run &r) {
  std::string s = "status=" + r.status + "\n";
  if (!r.message.empty())
    s += "  message " + r.message + "\n";
  for (const std::string &p : r.prints)
    s += "  print " + p + "\n";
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

LogicalResult lower(MLIRContext &ctx, ModuleOp m) {
  PassManager pm(&ctx);
  pm.nest<sea::ProgramOp>().addPass(sea::createLowerSeaImpPass());
  return pm.run(m);
}

/// `--isolate`: sea-isolate-allocas against the interpreter (half the
/// programs with symbolic-offsets).
int isolateMain(MLIRContext &ctx, bool fp, unsigned kPrograms) {
  const unsigned kInputs = 4;
  unsigned runs = 0, assertFailed = 0, halted = 0, oobRuns = 0, rootReads = 0,
           constRoot = 0, irreducibleIsolated = 0, symbolicIsolated = 0,
           constIsolated = 0, inloops = 0, oobIsolatedRuns = 0, floatPrints = 0;
  std::map<std::string, uint64_t> kept;
  uint64_t isolated = 0, memories = 0;
  for (unsigned seed = 0; seed < kPrograms; ++seed) {
    bool symbolic = seed % 2;
    Gen g(seed, /*isolate=*/true, symbolic, fp);
    std::string text = g.program();
    OwningOpRef<ModuleOp> orig = parseSourceString<ModuleOp>(text, &ctx);
    CHECK(orig && succeeded(lower(ctx, *orig)) && succeeded(verify(*orig)),
          "seed " << seed << ": the generated program does not lower\n"
                  << text);
    if (!orig)
      continue;
    std::string ptext = str(*orig);
    bool irreducible = sea::Wto(programOf(*orig).getBody()).isIrreducible();
    OwningOpRef<ModuleOp> iso = parseSourceString<ModuleOp>(text, &ctx);
    (void)lower(ctx, *iso);
    sea::IsolateOptions io;
    io.symbolicOffsets = symbolic;
    FailureOr<sea::IsolateCounts> ic = sea::isolateAllocas(programOf(*iso), io);
    CHECK(succeeded(ic), "seed " << seed << ": isolateAllocas failed\n"
                                 << ptext);
    if (failed(ic))
      continue;
    CHECK(succeeded(lower(ctx, *iso)) && succeeded(verify(*iso)),
          "seed " << seed << ": the isolated program does not lower\n"
                  << ptext);
    isolated += ic->isolated;
    memories += ic->memories;
    for (const auto &[r, c] : ic->keptBy)
      kept[r] += c;
    // the error text of an out-of-bounds access of an isolated array
    std::vector<std::string> isolatedArrays;
    for (const Obj &o : g.objs) {
      auto it = ic->verdict.find(o.site);
      CHECK(it != ic->verdict.end() && it->second == o.expected,
            "seed " << seed << ": object " << o.site << " (" << o.kind
                    << ") verdict '"
                    << (it == ic->verdict.end() ? "?" : it->second)
                    << "', expected '" << o.expected << "'\n"
                    << ptext);
      if (it != ic->verdict.end() && it->second.empty()) {
        if (o.kind == "array")
          isolatedArrays.push_back(" in stack." + std::to_string(o.site) +
                                   " of size");
        symbolicIsolated += o.kind == "array";
        constIsolated += o.kind == "carray";
        inloops += o.kind == "inloop";
        irreducibleIsolated += irreducible && o.kind == "inloop";
      }
    }
    // the root of an isolated object's memory reads the cells of the root
    // its object came from
    std::map<uint64_t, uint64_t> rootOf;
    for (const sea::IsolatedObject &o : ic->isolatedObjects)
      if (o.varSite && o.rootSite)
        rootOf[*o.varSite] = *o.rootSite;
    std::map<uint64_t, sea::PromotedSlot> none;
    for (unsigned in = 0; in < kInputs; ++in) {
      uint64_t s = seed * 1000 + in;
      HashSource sa(s, none, &rootOf), sb(s, none, &rootOf);
      Run a = run(programOf(*orig), sa, true),
          b = run(programOf(*iso), sb, true);
      ++runs;
      CHECK(a == b, "seed " << seed << " input " << in
                            << ": P vs isolate(P) differ\n--- P\n"
                            << show(a) << "--- isolate(P)\n"
                            << show(b) << ptext << str(*iso));
      CHECK(a.status != "step-limit",
            "seed " << seed << " input " << in << ": " << show(a) << ptext);
      assertFailed += a.status == "assert-failed";
      floatPrints += llvm::any_of(a.prints, [](const std::string &t) {
        return StringRef(t).contains(" : f32 (") ||
               StringRef(t).contains(" : f64 (");
      });
      halted += a.status == "halted";
      oobRuns += StringRef(a.message).contains("out of bounds");
      oobIsolatedRuns +=
          StringRef(a.message).contains("out of bounds") &&
          llvm::any_of(isolatedArrays, [&](const std::string &n) {
            return StringRef(a.message).contains(n);
          });
      rootReads += sb.initReads > 0;
      constRoot += g.constRoot && ic->memories > 0;
    }
  }
  llvm::outs() << "programs: " << kPrograms
               << "\nobjects-isolated: " << isolated
               << "\nmemories: " << memories
               << "\narrays-symbolic-isolated: " << symbolicIsolated
               << "\narrays-constant-isolated: " << constIsolated
               << "\nin-loop-isolated: " << inloops
               << "\nin-loop-irreducible-isolated: " << irreducibleIsolated
               << "\n";
  for (const auto &[k, m] : kept)
    llvm::outs() << "kept." << k << ": " << m << "\n";
  llvm::outs() << "runs: " << runs << "\nhalted: " << halted
               << "\nassert-failed: " << assertFailed
               << "\nruns-out-of-bounds: " << oobRuns
               << "\nruns-out-of-bounds-isolated: " << oobIsolatedRuns
               << "\nruns-root-read: " << rootReads
               << "\nruns-const-root: " << constRoot << "\n";
  CHECK(isolated > 0 && symbolicIsolated > 0 && constIsolated > 0 &&
            inloops > 0 && irreducibleIsolated > 0,
        "coverage of isolation");
  for (const char *r : {"stored", "pointer", "passed", "compared", "converted",
                        "range-op", "tracked", "symbolic-offset",
                        "out-of-bounds", "non-linear", "int-to-ptr"})
    CHECK(kept[r] > 0, "coverage of reason " << r);
  CHECK(oobRuns > 0 && oobIsolatedRuns > 0 && rootReads > 0 && constRoot > 0,
        "coverage of out-of-bounds runs and initial cells");
  CHECK(assertFailed > 0 && halted > 0, "coverage of the outcomes");
  if (fp)
    llvm::outs() << "runs-float-prints: " << floatPrints << "\n";
  CHECK(!fp || floatPrints > 0, "coverage of floats in cells");
  llvm::outs() << "failures: " << failures << "\n";
  return failures ? 1 : 0;
}

} // namespace

int main(int argc, char **argv) {
  MLIRContext ctx;
  ctx.loadDialect<sea::SeaDialect, sea::imp::SeaImpDialect>();
  ctx.printOpOnDiagnostic(true);
  ctx.disableMultithreading();
  bool isolate = false, fp = false;
  unsigned kPrograms = 300;
  for (int i = 1; i < argc; ++i) {
    StringRef a(argv[i]);
    if (a == "--isolate")
      isolate = true;
    else if (a == "--float")
      fp = true;
    else if (a.consume_front("--programs=") && !a.getAsInteger(10, kPrograms))
      continue;
    else {
      llvm::errs() << "unknown argument " << argv[i]
                   << " (--isolate, --float, --programs=N)\n";
      return 2;
    }
  }
  if (isolate)
    return isolateMain(ctx, fp, kPrograms);

  const unsigned kInputs = 4;
  unsigned runs = 0, assertFailed = 0, halted = 0, initRead = 0,
           initReadLoop = 0, constRead = 0, structs = 0, inloops = 0,
           irreducibleProgs = 0, floatPrints = 0;
  std::map<std::string, uint64_t> kept;
  uint64_t promoted = 0;
  for (unsigned seed = 0; seed < kPrograms; ++seed) {
    Gen g(seed, /*isolate=*/false, /*symbolic=*/false, fp);
    std::string text = g.program();
    OwningOpRef<ModuleOp> orig = parseSourceString<ModuleOp>(text, &ctx);
    CHECK(orig && succeeded(lower(ctx, *orig)) && succeeded(verify(*orig)),
          "seed " << seed << ": the generated program does not lower\n"
                  << text);
    if (!orig)
      continue;
    std::string ptext = str(*orig);
    // an object allocated in a block of an irreducible program stays
    if (sea::Wto(programOf(*orig).getBody()).isIrreducible())
      for (Obj &o : g.objs)
        if (o.kind == "inloop") {
          o.expected = "irreducible";
          ++irreducibleProgs;
        }
    OwningOpRef<ModuleOp> prom = parseSourceString<ModuleOp>(text, &ctx);
    (void)lower(ctx, *prom);
    FailureOr<sea::PromoteCounts> pc = sea::promoteAllocas(programOf(*prom));
    CHECK(succeeded(pc), "seed " << seed << ": promoteAllocas failed\n"
                                 << ptext);
    if (failed(pc))
      continue;
    CHECK(succeeded(lower(ctx, *prom)) && succeeded(verify(*prom)),
          "seed " << seed << ": the promoted program does not lower\n"
                  << ptext);
    promoted += pc->promoted;
    for (const auto &[r, c] : pc->keptBy)
      kept[r] += c;
    for (const Obj &o : g.objs) {
      auto it = pc->verdict.find(o.site);
      CHECK(it != pc->verdict.end() && it->second == o.expected,
            "seed " << seed << ": object " << o.site << " (" << o.kind
                    << ") verdict '"
                    << (it == pc->verdict.end() ? "?" : it->second)
                    << "', expected '" << o.expected << "'\n"
                    << ptext);
      if (it != pc->verdict.end() && it->second.empty()) {
        structs += o.kind == "struct";
        inloops += o.kind == "inloop";
      }
    }
    std::map<uint64_t, sea::PromotedSlot> initOf;
    bool hasSplat = false;
    for (const sea::PromotedSlot &ps : pc->promotedSlots) {
      if (ps.initSite)
        initOf[*ps.initSite] = ps;
      hasSplat |= ps.splat.has_value();
    }
    for (unsigned in = 0; in < kInputs; ++in) {
      uint64_t s = seed * 1000 + in;
      HashSource sa(s, initOf), sb(s, initOf);
      Run a = run(programOf(*orig), sa), b = run(programOf(*prom), sb);
      ++runs;
      CHECK(a == b, "seed " << seed << " input " << in
                            << ": P vs promote(P) differ\n--- P\n"
                            << show(a) << "--- promote(P)\n"
                            << show(b) << ptext << str(*prom));
      CHECK(a.status != "step-limit",
            "seed " << seed << " input " << in << ": " << show(a) << ptext);
      assertFailed += a.status == "assert-failed";
      floatPrints += llvm::any_of(a.prints, [](const std::string &t) {
        return StringRef(t).contains(" : f32 (") ||
               StringRef(t).contains(" : f64 (");
      });
      halted += a.status == "halted";
      initRead += sb.initReads > 0;
      initReadLoop += sb.initInLoop > 0;
      constRead += hasSplat;
    }
  }
  llvm::outs() << "programs: " << kPrograms
               << "\nobjects-promoted: " << promoted
               << "\nstructs-promoted: " << structs
               << "\nin-loop-promoted: " << inloops
               << "\nin-loop-irreducible: " << irreducibleProgs << "\n";
  for (const auto &[k, m] : kept)
    llvm::outs() << "kept." << k << ": " << m << "\n";
  llvm::outs() << "runs: " << runs << "\nhalted: " << halted
               << "\nassert-failed: " << assertFailed
               << "\nruns-init-read: " << initRead
               << "\nruns-init-read-in-loop: " << initReadLoop
               << "\nruns-const-root: " << constRead << "\n";
  CHECK(promoted > 0 && structs > 0 && inloops > 0, "coverage of promotion");
  for (const char *r :
       {"stored", "pointer", "passed", "compared", "converted", "range-op",
        "tracked", "width", "symbolic-offset", "out-of-bounds", "non-linear",
        "int-to-ptr", "irreducible"})
    CHECK(kept[r] > 0, "coverage of reason " << r);
  CHECK(initRead > 0 && initReadLoop > 0 && constRead > 0,
        "coverage of initial values");
  CHECK(assertFailed > 0 && halted > 0, "coverage of the outcomes");
  if (fp)
    llvm::outs() << "runs-float-prints: " << floatPrints << "\n";
  CHECK(!fp || floatPrints > 0, "coverage of floats in cells");
  llvm::outs() << "failures: " << failures << "\n";
  return failures ? 1 : 0;
}
