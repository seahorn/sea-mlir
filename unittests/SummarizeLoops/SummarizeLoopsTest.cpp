// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- SummarizeLoopsTest.cpp - a summarized sea.loop simulates the loop --===//
//
// Plain-main driver (no gtest). ORACLE (test/README.md): the simulation
// half of the summary theorem (docs/design/PureLoops.md, "Formal semantics
// and summaries"), on sampled runs. For a run R of the original program P
// with inputs I that ends in iteration n of its loop (an assert fails or an
// assume blocks there) or leaves the loop in iteration n, the summarized
// program S = sea-summarize-loops(P) has a run with the inputs I' of D6:
//   I'(site, [*]) = I(site, [n])          (the body's sites)
//   I'(fresh state site k, [*]) = s_n,k   (the state at iteration n)
//   I'(fresh exit site k, [*]) = v_k      (the values R leaves with)
//   I' = I elsewhere,
// and that run ends with R's status at the same op (same source location),
// with the same prints after the loop. A fresh memory (sea.mem.nondet at
// [*]) is given the contents R's memory has there (its root's cells,
// overwritten by R's stores before iteration n for the state, up to the
// exit for an exit value). An exit value no Post constrains (the
// accumulator) is given another value than R's, where nothing after the
// loop branches on it, and S must print that value: S continues with v',
// not with the body's v. Likewise, in every other run through an exit
// with Post, the cell printed from the fresh exit memory. The summaries are
// true of every run (Inv `true` or `i <= T`; Post_j `true`, `v_i == T` on the
// normal exit, `v_i < T` on the break), so no obligation of S fails on I'; Inv
// `true` with Post `v_i == T` is not inductive in general, which the oracle
// does not need (it checks runs, not the obligations).
//
// Random programs (fixed seeds): one top-level sea.loop with an i32
// counter, an i32 accumulator and a memory as state (in every third
// program an arbitrary shadow memory, `sea.mem.nondet ... shadow`, whose
// fresh values in S must be shadow memories too), an input memory and
// an i32 as `ins`, trip count T in 1..3; its body reads an i32 nondet,
// stores it into the state memory, sometimes asserts or assumes on it,
// loads the input memory, may break on a nondet bit (exit 1); after the
// loop prints of the accumulator and of a cell of the memory, and
// sometimes an assert.
//
// Also: S verifies and holds no sea.loop. Coverage that must occur:
// assert failures in iteration >= 1, assume blocks, halts by both exits,
// summaries with a post on each exit, changed fresh exit values and
// exit memory cells, cells printed after the loop that the loop changed
// (so the memory state's path is observable).
// Second property, the loop write rules (rulesOracle below): P' of
// footprint and distinct (instrument-only) runs as P, or fails the first
// broken rule's assert.
//
// Prints `failures: N`.
//
//===----------------------------------------------------------------------===//

#include "sea/Transforms/SummarizeLoops.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Interp/Interpreter.h"

#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/MLIRContext.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/IR/Verifier.h"
#include "mlir/Parser/Parser.h"
#include "llvm/ADT/APFloat.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/raw_ostream.h"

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

struct Gen {
  std::mt19937_64 rng;
  /// the float draws only, so the default runs are unchanged (a float
  /// mode's sites shift later site numbers)
  std::mt19937_64 frng;
  /// "" (integer state only) or the float type, "f32" / "f64": a float
  /// accumulator in the state between the integer accumulator and the
  /// memory, carried to both exits and printed after the loop
  std::string fl;
  explicit Gen(uint64_t seed, std::string fl = "")
      : rng(seed * 7919 + 13), frng(seed * 6271 + 5), fl(std::move(fl)) {}
  bool coin(unsigned pct) { return rng() % 100 < pct; }
  int pick(int lo, int hi) { return lo + int(rng() % unsigned(hi - lo + 1)); }
  bool fcoin(unsigned n) { return frng() % n == 0; }
  std::string fpick(std::initializer_list<const char *> xs) {
    return *(xs.begin() + frng() % xs.size());
  }
  std::string rounding() {
    return fpick({"to_nearest_even", "downward", "upward", "toward_zero",
                  "to_nearest_away"});
  }
  // the float component's text, empty without `fl`
  /// ", v": in a value list
  std::string FV(const std::string &v) const {
    return fl.empty() ? "" : ", " + v;
  }
  /// ", <fl>": in a type list
  std::string FT() const { return fl.empty() ? "" : ", " + fl; }
  /// ", v: <fl>": in a block's arguments
  std::string FA(const std::string &v) const {
    return fl.empty() ? "" : ", " + v + ": " + fl;
  }
  /// A summary region's yield of `ok`; with `fl` also of a float
  /// tautology on `v` (ordered or unordered), so the region reads the
  /// float with sea.fp ops and stays true of every run.
  std::string yieldWith(const std::string &v) const {
    if (fl.empty())
      return "    sea.yield %ok\n";
    return "    %fo = sea.fp.cmp ord, " + v + ", " + v + " : " + fl +
           "\n    %fu = sea.fp.cmp uno, " + v + ", " + v + " : " + fl +
           "\n    %ft = sea.or %fo, %fu : i1\n"
           "    %okf = sea.and %ok, %ft : i1\n    sea.yield %okf\n";
  }
  /// The float body: the next float state from %f and a float nondet or
  /// the integer nondet converted, by a random sea.fp op; sometimes an
  /// assert or assume on it, sometimes it flows into the integer
  /// accumulator `acc` (a saturating to_si). Returns the new float value.
  std::string floatStep(std::string &s, std::string &acc) {
    std::string y = "%fy";
    if (fcoin(2))
      s += "    %fy = sea.nondet \"y\" [8] : " + fl + "\n";
    else
      s += "    %fy = sea.fp.from_si " + rounding() + " %x : i32 to " + fl +
           "\n";
    std::string op =
        fpick({"add", "sub", "mul", "div", "maximum", "minimumnum"});
    if (op == "maximum" || op == "minimumnum")
      s += "    %f1 = sea.fp." + op + " %f, %fy : " + fl + "\n";
    else
      s += "    %f1 = sea.fp." + op + " " + rounding() + " %f, %fy : " + fl +
           "\n";
    if (fcoin(3)) {
      s += "    %fc = sea.const " +
           fpick({"0.0", "1.0", "-1.0", "0.5", "3.0", "100.0"}) + " : " + fl +
           "\n    %fq = sea.fp.cmp " +
           fpick({"ord", "olt", "ole", "ogt", "uge", "une"}) +
           ", %f1, %fc : " + fl + "\n    sea." +
           (fcoin(2) ? "assert" : "assume") + " %fq\n";
    }
    if (fcoin(2)) {
      s += "    %fk = sea.fp.to_si " + rounding() + " %f1 saturating : " + fl +
           " to i32\n    %xf = sea.add " + acc + ", %fk : i32\n";
      acc = "%xf";
    }
    return "%f1";
  }

  bool post0 = false, post1 = false, doneAssert = false;

  /// the state memory is a shadow memory (not drawn from rng: the other
  /// programs stay those of the seeds without it)
  bool shadow = false;

  std::string program() {
    std::string t = std::to_string(pick(1, 3));
    std::string s =
        "!m = !sea.mem<!sea.addr<64>, i8>\n" + moduleOpen() +
        "sea.program @p {\n"
        "  %c = sea.mem.nondet \"c\" [1] : !m\n"
        "  %k = sea.nondet \"k\" [2] : i32\n"
        "  %a0 = sea.nondet \"a0\" [3] : i32\n" +
        (fl.empty() ? std::string()
                    : "  %f0 = sea.nondet \"f0\" [7] : " + fl + "\n") +
        "  %ms0 = sea.mem.nondet \"ms\" [6]" +
        std::string(shadow ? " shadow" : "") +
        " : !m\n"
        "  %z = sea.const 0 : i32\n"
        "  sea.loop iter(%z, %a0" +
        FV("%f0") + ", %ms0 : i32, i32" + FT() +
        ", !m) "
        "ins(%c, %k : !m, i32) exits [^done, ^brk] {\n"
        "  ^h(%i: i32, %a: i32" +
        FA("%f") +
        ", %sm: !m, %cm: !m, %kk: i32):\n"
        "    %t = sea.const " +
        t +
        " : i32\n"
        "    %lt = sea.icmp ult, %i, %t : i32\n"
        "    sea.cond_br %lt, ^b, ^o\n"
        "  ^b:\n"
        "    %x = sea.nondet \"x\" [4] : i32\n"
        "    %si64 = sea.zext %i : i32 to i64\n"
        "    %s3 = sea.const 3 : i64\n"
        "    %sai = sea.and %si64, %s3 : i64\n"
        "    %sad = sea.addr.from_int %sai : i64 to !sea.addr<64>\n"
        "    %sb = sea.trunc %x : i32 to i8\n"
        "    %sm1 = sea.store %sm[%sad], %sb inplace : !m, i8\n";
    std::string acc = "%x";
    if (coin(50))
      s += "    %ka = sea.const " + std::to_string(pick(0, 7)) +
           " : i32\n    %na = sea.icmp ne, %x, %ka : i32\n"
           "    sea.assert %na\n";
    if (coin(40))
      s += "    %kb = sea.const " + std::to_string(pick(0, 7)) +
           " : i32\n    %nb = sea.icmp ne, %x, %kb : i32\n"
           "    sea.assume %nb\n";
    if (coin(60)) {
      s += "    %x64 = sea.zext %x : i32 to i64\n"
           "    %three = sea.const 3 : i64\n"
           "    %ai = sea.and %x64, %three : i64\n"
           "    %ad = sea.addr.from_int %ai : i64 to !sea.addr<64>\n"
           "    %cv = sea.load %cm[%ad] : !m -> i8\n"
           "    %cw = sea.zext %cv : i8 to i32\n"
           "    %xc = sea.add %x, %cw : i32\n";
      acc = "%xc";
    }
    std::string f1 = fl.empty() ? "" : floatStep(s, acc);
    s += "    %a1 = sea.add %a, " + acc + " : i32\n";
    s += "    %a2 = sea.add %a1, %kk : i32\n";
    s += "    %one = sea.const 1 : i32\n"
         "    %i1 = sea.add %i, %one : i32\n";
    if (coin(50)) {
      s += "    %bit = sea.trunc %x : i32 to i1\n"
           "    sea.cond_br %bit, ^x, ^n\n"
           "  ^x:\n"
           "    sea.loop.exit 1 (%i, %a2" +
           FV(f1) + ", %sm1 : i32, i32" + FT() +
           ", !m)\n"
           "  ^n:\n";
    }
    s += "    sea.loop.next %i1, %a2" + FV(f1) + ", %sm1 : i32, i32" + FT() +
         ", !m\n"
         "  ^o:\n"
         "    sea.loop.exit 0 (%i, %a" +
         FV("%f") + ", %sm : i32, i32" + FT() +
         ", !m)\n"
         "  } inv {\n"
         "  ^bb0(%si: i32, %sa: i32" +
         FA("%sf") + ", %ssm: !m, %sc: !m, %sk: i32):\n";
    if (coin(50))
      s += "    %ok = sea.const 1 : i1\n";
    else
      s += "    %st = sea.const " + t +
           " : i32\n    %ok = sea.icmp ule, %si, %st : i32\n";
    s += yieldWith("%sf") + "  }";
    post0 = coin(50);
    post1 = coin(50);
    std::string postArgs = "  ^bb0(%pc: !m, %pk: i32, %pi0: i32, %pa0: i32" +
                           FA("%pf0") + ", %pm0: !m, %vi: i32, %va: i32" +
                           FA("%vf") + ", %vm: !m):\n";
    if (post0)
      s += " post 0 {\n" + postArgs + "    %pt = sea.const " + t +
           " : i32\n"
           "    %ok = sea.icmp eq, %vi, %pt : i32\n" +
           yieldWith("%vf") + "  }";
    if (post1)
      s += " post 1 {\n" + postArgs + "    %pt = sea.const " + t +
           " : i32\n"
           "    %ok = sea.icmp ult, %vi, %pt : i32\n" +
           yieldWith("%vf") + "  }";
    s += "\n^done(%ri: i32, %ra: i32" + FA("%rf") +
         ", %rm: !m):\n"
         "  sea.print \"done\" %ra : i32\n"
         "  %d1 = sea.const 1 : i64\n"
         "  %dad = sea.addr.from_int %d1 : i64 to !sea.addr<64>\n"
         "  %dv = sea.load %rm[%dad] : !m -> i8\n"
         "  sea.print \"cell\" %dv : i8\n";
    if (!fl.empty())
      s += "  sea.print \"fdone\" %rf : " + fl + "\n";
    doneAssert = coin(50);
    if (doneAssert)
      s += "  %y = sea.nondet \"y\" [5] : i32\n"
           "  %ry = sea.add %ra, %y : i32\n"
           "  %kd = sea.const " +
           std::to_string(pick(0, 15)) +
           " : i32\n  %nd = sea.icmp ne, %ry, %kd : i32\n"
           "  sea.assert %nd\n";
    s += "  sea.halt\n"
         "^brk(%bi: i32, %ba: i32" +
         FA("%bf") +
         ", %bm: !m):\n"
         "  sea.print \"brk\" %ba : i32\n"
         "  %b2 = sea.const 2 : i64\n"
         "  %bad = sea.addr.from_int %b2 : i64 to !sea.addr<64>\n"
         "  %bv = sea.load %bm[%bad] : !m -> i8\n"
         "  sea.print \"bcell\" %bv : i8\n";
    if (!fl.empty())
      s += "  sea.print \"fbrk\" %bf : " + fl + "\n";
    s += "  sea.halt\n}\n" + moduleClose();
    return s;
  }
  /// The module around the program: with `fl`, one with the sea.fp_env the
  /// sea.fp ops need.
  std::string moduleOpen() const { return fl.empty() ? "" : kFpModule; }
  std::string moduleClose() const { return fl.empty() ? "" : "}\n"; }
  static constexpr const char *kFpModule =
      "module attributes {sea.fp_env = {nan = \"canonical\", denormal = "
      "\"ieee\", fp_to_int = \"saturate\"}} {\n";
};

uint64_t hashOf(uint64_t seed, uint64_t site, sea::SiteCtx ctx, uint64_t addr) {
  uint64_t h =
      seed * 0x9E3779B97F4A7C15ull ^ (site + 1) * 0xBF58476D1CE4E5B9ull;
  h ^= addr * 0x94D049BB133111EBull;
  for (int64_t c : ctx)
    h = (h ^ uint64_t(c + 1)) * 0x100000001B3ull;
  h ^= h >> 31;
  h *= 0xD6E8FEB86659FD93ull;
  return h ^ (h >> 32);
}

/// I for the original; I' for the summarized program when `star` is set:
/// `*` read as iteration `n`, fresh state / exit sites from the run of P.
class Source : public sea::NondetSource {
public:
  Source(uint64_t seed) : seed(seed) {}
  bool star = false;
  int64_t n = 0;
  std::vector<llvm::APInt> state, exitVals;
  /// the stores of the original's loop: (iteration, address, value)
  struct Store {
    int64_t iter;
    uint64_t addr;
    llvm::APInt value;
  };
  std::vector<Store> stores;
  /// a cell of the fresh exit memory given another value than the run's
  std::optional<std::pair<uint64_t, llvm::APInt>> exitCell;

  FailureOr<llvm::APInt> get(sea::NondetOp op, sea::SiteCtx ctx,
                             std::string &origin, std::string &err) override {
    origin = "hash";
    unsigned w = op.getType().getIntOrFloatBitWidth();
    StringRef callee = op.getCallee();
    if (callee == "sea.summary.state" || callee == "sea.summary.exit") {
      const auto &vals = callee == "sea.summary.state" ? state : exitVals;
      unsigned k = position(op);
      if (!star || k >= vals.size()) {
        err = "no value for a fresh site";
        return failure();
      }
      return vals[k];
    }
    SmallVector<int64_t, 4> c(ctx.begin(), ctx.end());
    for (int64_t &e : c)
      if (e == sea::kSummaryCtxEntry)
        e = n;
    uint64_t h = hashOf(seed, op.getSite(), c, 0);
    if (auto ft = dyn_cast<FloatType>(op.getType()))
      return floatValue(ft.getFloatSemantics(), h);
    return llvm::APInt(w, w == 1 ? h & 1 : h % 8);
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
      APFloat half(sem, "0.5");
      if ((h >> 13) & 1)
        f.add(half, APFloat::rmNearestTiesToEven);
      if (neg)
        f.changeSign();
      return f.bitcastToAPInt();
    }
    }
  }
  FailureOr<llvm::APInt> getCell(Operation *siteOp, sea::SiteCtx ctx,
                                 const llvm::APInt &addr, StringRef,
                                 unsigned cellWidth, std::string &origin,
                                 std::string &) override {
    origin = "hash";
    // the fresh state memory: the state memory at the head of iteration n;
    // the fresh exit memory: the memory the run leaves with
    if (auto mn = dyn_cast<sea::MemNondetOp>(siteOp);
        mn && (mn.getName() == "sea.summary.state" ||
               mn.getName() == "sea.summary.exit")) {
      bool exit = mn.getName() == "sea.summary.exit";
      if (exit && exitCell && exitCell->first == addr.getZExtValue())
        return exitCell->second;
      int64_t upTo = exit ? n + 1 : n;
      std::optional<llvm::APInt> last;
      for (const Store &st : stores)
        if (st.iter < upTo && st.addr == addr.getZExtValue())
          last = st.value;
      if (last)
        return *last;
      return initialCell(addr, cellWidth);
    }
    return llvm::APInt(cellWidth, hashOf(seed, sea::memSiteOf(siteOp), ctx,
                                         1 + addr.getZExtValue()) %
                                      16);
  }
  /// a cell of the state memory's root (sea.mem.nondet "ms" [6], ctx [])
  llvm::APInt initialCell(const llvm::APInt &addr, unsigned w) const {
    return llvm::APInt(w, hashOf(seed, 6, {}, 1 + addr.getZExtValue()) % 16);
  }

private:
  uint64_t seed;
  /// The position of a fresh nondet among the consecutive ones with its
  /// callee (the pass makes one per value, in order).
  static unsigned position(sea::NondetOp op) {
    unsigned k = 0;
    for (Operation *p = op->getPrevNode(); p; p = p->getPrevNode()) {
      auto q = dyn_cast<sea::NondetOp>(p);
      if (!q || q.getCallee() != op.getCallee())
        break;
      ++k;
    }
    return k;
  }
};

/// The number of state components the oracle records per visit: the
/// counter, the accumulator, and with `--float` the float accumulator.
unsigned recordedState = 2;

std::string locText(Operation *op) {
  if (!op)
    return "<none>";
  std::string s;
  llvm::raw_string_ostream os(s);
  os << op->getLoc();
  return s;
}

struct Run {
  std::string status, at;
  std::vector<std::string> prints;
  std::string show() const {
    std::string s = "status=" + status + " at=" + at + "\n";
    for (const std::string &p : prints)
      s += "  print " + p + "\n";
    return s;
  }
};

/// A run; with `head`, the head's state per visit and the exit values.
/// `summarized`: `p` is a program sea-summarize-loops made, whose own
/// replay prints (scopes `loop.<head>.*`, PureLoops.md "Replay prints")
/// the original has no counterpart of: they are left out.
Run run(sea::ProgramOp p, Source &src, Block *head,
        std::vector<std::vector<llvm::APInt>> *visits,
        std::vector<llvm::APInt> *exitVals, bool summarized) {
  sea::RunOptions o;
  o.maxSteps = 100000;
  if (head)
    o.onOp = [&](Operation &op,
                 llvm::function_ref<std::optional<llvm::APInt>(Value)> val) {
      auto st = dyn_cast<sea::StoreOp>(op);
      if (!st || visits->empty())
        return;
      std::optional<llvm::APInt> a = val(st.getAddr()), v = val(st.getValue());
      if (a && v)
        src.stores.push_back(
            {int64_t(visits->size()) - 1, a->getZExtValue(), *v});
    };
  if (head)
    o.onValue = [&](Value v, const llvm::APInt &val) {
      auto arg = dyn_cast<BlockArgument>(v);
      if (!arg)
        return;
      if (arg.getOwner() == head && arg.getArgNumber() < recordedState) {
        if (arg.getArgNumber() == 0)
          visits->emplace_back();
        visits->back().push_back(val);
      } else if (!isa<sea::LoopOp>(arg.getOwner()->getParentOp()) &&
                 arg.getOwner() != &p.getBody().front() &&
                 isa<IntegerType, FloatType>(arg.getType())) {
        exitVals->push_back(val);
      }
    };
  sea::RunResult r = sea::interpret(p, src, o);
  Run out;
  out.status = sea::stringifyRunStatus(r.status).str();
  out.at = locText(r.at);
  // the body prints nothing: these are the prints after the loop (and,
  // in a summarized program, its replay prints, left out)
  for (const sea::PrintRecord &pr : r.prints)
    if (!summarized || !StringRef(pr.path).starts_with("loop."))
      out.prints.push_back(pr.text);
  return out;
}

/// `<name> = <v> : <type>` with another value
std::string withValue(StringRef t, const llvm::APInt &v) {
  size_t eq = t.find(" = "), colon = t.find(" : ");
  return (t.substr(0, eq + 3) + llvm::toString(v, 10, false) + t.substr(colon))
      .str();
}
/// the value of `<name> = <v> : <type>`
uint64_t valueOf(StringRef t) {
  size_t eq = t.find(" = "), colon = t.find(" : ");
  uint64_t v = 0;
  (void)t.substr(eq + 3, colon - eq - 3).getAsInteger(10, v);
  return v;
}

sea::ProgramOp programOf(ModuleOp m) {
  return *m.getOps<sea::ProgramOp>().begin();
}

/// The instrumented loop P' of the loop write rules
/// (docs/design/LoopWriteRules.md, sections 4.1 and 4.3; instrument-only):
/// a random loop over a pointer-indexed byte memory whose straight-line
/// body writes with stores and memsets at `stride * i + c_k`, and a
/// random footprint lo(i) = S * sext(i) + d, len = L. The run of P' on the
/// inputs of a run of P is that run, unless an update of P breaks a rule:
/// then P' fails, at the first such update in execution order, the
/// assert of that rule (distinct before the update, within after it),
/// which the oracle computes from the offsets and lengths of P's updates.
struct RulesGen {
  std::mt19937_64 rng;
  /// "" or the float type: a float accumulator in the state next to the
  /// memory, which the footprint declarations take (after the counter)
  std::string fl;
  explicit RulesGen(uint64_t seed, std::string fl = "")
      : rng(seed * 104729 + 7), fl(std::move(fl)) {}
  std::string FV(const std::string &v) const {
    return fl.empty() ? "" : ", " + v;
  }
  std::string FT() const { return fl.empty() ? "" : ", " + fl; }
  std::string FA(const std::string &v) const {
    return fl.empty() ? "" : ", " + v + ": " + fl;
  }
  int pick(int lo, int hi) { return lo + int(rng() % unsigned(hi - lo + 1)); }

  struct Update {
    bool store; // else memset
    int64_t c;  // offset at i = 0
    int64_t len;
    unsigned line;
  };
  int trips = 1, stride = 4, fpS = 4, fpD = 0, fpLen = 8;
  std::vector<Update> updates;

  std::string program() {
    trips = pick(1, 3);
    stride = pick(2, 8);
    fpS = pick(stride - 1, stride + 1);
    fpD = pick(0, 2);
    fpLen = pick(4, 12);
    unsigned k = unsigned(pick(1, 4));
    // with fl the program text has two lines more before the body's
    // updates (the module and %fz), and one more after them (%f1)
    std::string s =
        "!m = !sea.mem<!sea.ptr<64>, i8>\n" +
        std::string(fl.empty() ? "" : Gen::kFpModule) +
        "sea.program @r {\n"
        "  %sz = sea.const 64 : i64\n"
        "  %a = sea.alloca %sz align 1 [1] : i64 -> !sea.ptr<64>\n"
        "  %m0 = sea.mem.nondet \"m\" [2] : !m\n"
        "  %z = sea.const 0 : i32\n" +
        (fl.empty() ? std::string() : "  %fz = sea.const 0.0 : " + fl + "\n") +
        "  sea.loop iter(%z" + FV("%fz") + ", %m0 : i32" + FT() +
        ", !m) ins(%a : !sea.ptr<64>) "
        "exits [^done] {\n"
        "  ^h(%i: i32" +
        FA("%f") +
        ", %m: !m, %b: !sea.ptr<64>):\n"
        "    %t = sea.const " +
        std::to_string(trips) +
        " : i32\n"
        "    %lt = sea.icmp ult, %i, %t : i32\n"
        "    sea.cond_br %lt, ^body, ^o\n"
        "  ^body:\n"
        "    %one = sea.const 1 : i8\n"
        "    %v16 = sea.const 257 : i16\n";
    // the line of the last op so far (1-based)
    unsigned line = fl.empty() ? 14 : 16;
    std::string mem = "%m";
    updates.clear();
    for (unsigned j = 0; j < k; ++j) {
      Update u;
      u.store = pick(0, 2) == 0;
      u.c = pick(0, 9);
      u.len = u.store ? 2 : pick(0, 4);
      std::string id = std::to_string(j);
      s += "    %p" + id + " = sea.ptr.index %b [%i] strides [" +
           std::to_string(stride) + "] offset " + std::to_string(u.c) +
           " : !sea.ptr<64>, i32\n";
      ++line;
      if (!u.store) {
        s += "    %l" + id + " = sea.const " + std::to_string(u.len) +
             " : i64\n";
        ++line;
      }
      u.line = ++line;
      if (u.store)
        s += "    %m" + id + "x = sea.store " + mem + "[%p" + id +
             "], %v16 inplace : !m, i16\n";
      else
        s += "    %m" + id + "x = sea.memset " + mem + "[%p" + id +
             "], %one, %l" + id + " inplace : !m\n";
      mem = "%m" + id + "x";
      updates.push_back(u);
    }
    if (!fl.empty())
      s += "    %fone = sea.const 1.0 : " + fl +
           "\n    %f1 = sea.fp.add to_nearest_even %f, %fone : " + fl + "\n";
    s += "    %c1 = sea.const 1 : i32\n"
         "    %i1 = sea.add %i, %c1 : i32\n"
         "    sea.loop.next %i1" +
         FV("%f1") + ", " + mem + " : i32" + FT() +
         ", !m\n"
         "  ^o:\n"
         "    sea.loop.exit 0 (%m : !m)\n"
         "  } inv {\n"
         "  ^bb0(%si: i32" +
         FA("%sf") +
         ", %sm: !m, %sb: !sea.ptr<64>):\n"
         "    %ok = sea.const 1 : i1\n"
         "    sea.yield %ok\n"
         "  }\n"
         "^done(%rm: !m):\n";
    for (int c = 0; c < 4; ++c) {
      std::string id = std::to_string(c);
      s += "  %q" + id + " = sea.ptr.index %a [] strides [] offset " +
           std::to_string(pick(0, 30)) + " : !sea.ptr<64>\n  %v" + id +
           " = sea.load %rm[%q" + id + "] : !m -> i8\n  sea.print \"c" + id +
           "\" %v" + id + " : i8\n";
    }
    s += "  sea.halt\n}\n" + std::string(fl.empty() ? "" : "}\n");
    return s;
  }

  /// the definitions of the footprint functions (with `fl` they take the
  /// float state after the counter, and ignore it)
  std::string defs() const {
    return "sea.func @r.loop.1.fp.lo(%i: i32" + FA("%f") +
           ") -> i64 {\n"
           "  %w = sea.sext %i : i32 to i64\n"
           "  %s = sea.const " +
           std::to_string(fpS) +
           " : i64\n"
           "  %d = sea.const " +
           std::to_string(fpD) +
           " : i64\n"
           "  %x = sea.mul %w, %s : i64\n"
           "  %y = sea.add %x, %d : i64\n"
           "  sea.return %y : i64\n}\n"
           "sea.func @r.loop.1.fp.len(%i: i32" +
           FA("%f") +
           ") -> i64 {\n"
           "  %l = sea.const " +
           std::to_string(fpLen) + " : i64\n  sea.return %l : i64\n}\n";
  }

  /// The first rule an update of P breaks: (assert name, update line), or
  /// none. All updates run in every iteration (a straight-line body).
  std::optional<std::pair<std::string, unsigned>> firstBreak() const {
    for (int i = 0; i < trips; ++i) {
      std::vector<std::pair<int64_t, int64_t>> marked;
      int64_t lo = int64_t(fpS) * i + fpD;
      for (const Update &u : updates) {
        int64_t o = int64_t(stride) * i + u.c;
        for (auto [mo, ml] : marked)
          if (u.len > 0 && o < mo + ml && mo < o + u.len)
            return std::make_pair(std::string("sea.loop.distinct"), u.line);
        if (u.len > 0)
          marked.push_back({o, u.len});
        if (u.len > 0 && (o < lo || o + u.len > lo + fpLen))
          return std::make_pair(std::string("sea.loop.within"), u.line);
      }
    }
    return std::nullopt;
  }
};

/// The rules oracle; returns the number of programs checked.
unsigned rulesOracle(MLIRContext &ctx, unsigned &broken, unsigned &clean,
                     unsigned &brokenDistinct, const std::string &fl,
                     unsigned kPrograms) {
  for (unsigned seed = 0; seed < kPrograms; ++seed) {
    RulesGen g(seed, fl);
    std::string text = g.program();
    OwningOpRef<ModuleOp> orig = parseSourceString<ModuleOp>(text, &ctx);
    CHECK(orig && succeeded(verify(*orig)),
          "rules seed " << seed << ": the generated program does not verify\n"
                        << text);
    if (!orig)
      continue;
    OwningOpRef<ModuleOp> inst =
        parseSourceString<ModuleOp>(llvm::StringRef(text), ParserConfig(&ctx));
    sea::ProgramOp q = programOf(*inst);
    // the head id the rules name the loop by
    q.walk([&](sea::LoopOp l) {
      Builder b(&ctx);
      l.getHead().getTerminator()->setAttr("sea.block_ids",
                                           b.getStrArrayAttr({"1"}));
    });
    sea::SummarizeOptions opts;
    opts.instrumentOnly = true;
    opts.rules["1"].footprint = true;
    opts.rules["1"].distinct = true;
    FailureOr<sea::SummarizeCounts> n = sea::summarizeLoops(q, opts);
    CHECK(succeeded(n) && n->ruled == 1 && n->ruleErrors == 0 &&
              n->summarized == 0,
          "rules seed " << seed << ": summarizeLoops\n"
                        << text);
    // the declarations -> the definitions
    OwningOpRef<ModuleOp> defs = parseSourceString<ModuleOp>(g.defs(), &ctx);
    for (sea::FuncOp f :
         llvm::make_early_inc_range(defs->getOps<sea::FuncOp>())) {
      if (Operation *decl = SymbolTable::lookupSymbolIn(*inst, f.getSymName()))
        decl->erase();
      f->moveBefore(inst->getBody(), inst->getBody()->end());
    }
    CHECK(succeeded(verify(*inst)), "rules seed " << seed
                                                  << ": P' does not verify\n"
                                                  << text);

    Source src(seed);
    Run a = run(programOf(*orig), src, nullptr, nullptr, nullptr, false);
    Source src2(seed);
    sea::RunOptions o;
    o.maxSteps = 100000;
    sea::RunResult r = sea::interpret(q, src2, o);
    Run b;
    b.status = sea::stringifyRunStatus(r.status).str();
    b.at = locText(r.at);
    for (const sea::PrintRecord &pr : r.prints)
      b.prints.push_back(pr.text);
    CHECK(a.status == "halted", "rules seed " << seed << ": P does not halt\n"
                                              << a.show() << text);
    if (std::optional<std::pair<std::string, unsigned>> want = g.firstBreak()) {
      ++broken;
      brokenDistinct += want->first == "sea.loop.distinct";
      std::string at = r.assertLoc ? sea::formatLoc(*r.assertLoc) : "";
      std::string expect = ":" + std::to_string(want->second) + ":";
      CHECK(b.status == "assert-failed" && StringRef(at).contains(expect) &&
                StringRef(at).ends_with("name=" + want->first),
            "rules seed " << seed << ": P' should fail " << want->first
                          << " at line " << want->second << "\n--- P'\n"
                          << b.show() << "assert: " << at << "\n"
                          << text);
    } else {
      ++clean;
      CHECK(a.status == b.status && a.prints == b.prints,
            "rules seed " << seed << ": P' differs from P\n--- P\n"
                          << a.show() << "--- P'\n"
                          << b.show() << text);
    }
  }
  return kPrograms;
}

} // namespace

int main(int argc, char **argv) {
  llvm::cl::opt<std::string> floatTy(
      "float", llvm::cl::init("none"),
      llvm::cl::desc("a float accumulator in the loop state (and in the "
                     "rules' loops): none (default), f32 or f64"));
  llvm::cl::opt<unsigned> programs(
      "programs", llvm::cl::init(300),
      llvm::cl::desc("generate seeds 0 .. N-1, of each oracle (default "
                     "300)"));
  llvm::cl::ParseCommandLineOptions(argc, argv,
                                    "sea-summarize-loops random oracle\n");
  if (floatTy != "none" && floatTy != "f32" && floatTy != "f64") {
    llvm::errs() << "--float: none, f32 or f64\n";
    return 2;
  }
  const std::string fl = floatTy == "none" ? "" : floatTy.getValue();
  recordedState = fl.empty() ? 2 : 3;

  MLIRContext ctx;
  ctx.loadDialect<sea::SeaDialect>();
  ctx.printOpOnDiagnostic(true);
  Type flType;
  if (fl == "f32")
    flType = Float32Type::get(&ctx);
  else if (fl == "f64")
    flType = Float64Type::get(&ctx);

  const unsigned kPrograms = programs, kInputs = 8;
  unsigned runs = 0, assertLater = 0, blocked = 0, haltDone = 0, haltBrk = 0,
           withPost0 = 0, withPost1 = 0, viaPost = 0, perturbed = 0,
           cellReads = 0, exitCells = 0, shadowPrograms = 0, shadowFresh = 0,
           floatPerturbed = 0, floatStateSpecial = 0;
  for (unsigned seed = 0; seed < kPrograms; ++seed) {
    Gen g(seed, fl);
    g.shadow = seed % 3 == 2;
    shadowPrograms += g.shadow;
    std::string text = g.program();
    OwningOpRef<ModuleOp> orig = parseSourceString<ModuleOp>(text, &ctx);
    CHECK(orig && succeeded(verify(*orig)),
          "seed " << seed << ": the generated program does not verify\n"
                  << text);
    if (!orig)
      continue;
    sea::ProgramOp p = programOf(*orig);
    Block *head = nullptr;
    p.walk([&](sea::LoopOp l) { head = &l.getHead(); });
    withPost0 += g.post0;
    withPost1 += g.post1;

    OwningOpRef<ModuleOp> sum = parseSourceString<ModuleOp>(text, &ctx);
    sea::ProgramOp q = programOf(*sum);
    FailureOr<sea::SummarizeCounts> n = sea::summarizeLoops(q);
    CHECK(succeeded(n) && n->summarized == 1 && n->refused == 0,
          "seed " << seed << ": summarizeLoops");
    CHECK(succeeded(verify(*sum)) && !sea::findLoopOp(q),
          "seed " << seed << ": summarized program not verified / loop left");
    // a fresh memory has the role of the memory it stands for
    q.walk([&](sea::MemNondetOp mn) {
      if (!mn.getName().starts_with("sea.summary."))
        return;
      shadowFresh += mn.getShadow();
      CHECK(mn.getShadow() == g.shadow,
            "seed " << seed << ": fresh memory " << mn.getName()
                    << (g.shadow ? " is no shadow memory" : " is shadow")
                    << "\n"
                    << text);
    });

    for (unsigned in = 0; in < kInputs; ++in) {
      uint64_t s = seed * 1000 + in;
      Source src(s);
      std::vector<std::vector<llvm::APInt>> visits;
      std::vector<llvm::APInt> exitVals;
      Run a = run(p, src, head, &visits, &exitVals, false);
      ++runs;
      CHECK(a.status != "error" && a.status != "step-limit",
            "seed " << seed << " input " << in << ": " << a.show() << text);
      if (visits.empty())
        continue; // ended before the loop (assume of a0: none today)
      Source src2(s);
      src2.star = true;
      src2.n = int64_t(visits.size()) - 1;
      src2.state = visits.back();
      src2.exitVals = exitVals;
      src2.stores = src.stores;
      bool done =
          !a.prints.empty() && StringRef(a.prints.front()).starts_with("done");
      bool brk =
          !a.prints.empty() && StringRef(a.prints.front()).starts_with("brk");
      // an exit value no Post constrains (the accumulator) is fresh in S:
      // give it another value, which S must print (catches a v' not used);
      // only where nothing after the loop branches on it
      std::vector<std::string> want = a.prints;
      if (((done && g.post0 && !g.doneAssert) || (brk && g.post1)) &&
          exitVals.size() == recordedState) {
        src2.exitVals[1] = exitVals[1] + 1;
        want.front() = withValue(want.front(), src2.exitVals[1]);
        ++perturbed;
        // the float exit value too: other bits (the low bit flipped),
        // printed last after the loop
        if (!fl.empty() && want.size() == 3) {
          llvm::APInt fb = exitVals[2];
          fb.flipBit(0);
          src2.exitVals[2] = fb;
          want[2] = (done ? "fdone = " : "fbrk = ") +
                    sea::formatPrintFloat(flType, fb);
          ++floatPerturbed;
        }
      }
      // the fresh float state: a NaN, an infinity or a zero at iteration n
      if (!fl.empty() && src2.state.size() == 3) {
        llvm::APFloat f(cast<FloatType>(flType).getFloatSemantics(),
                        src2.state[2]);
        floatStateSpecial += f.isNaN() || f.isInfinity() || f.isZero();
      }
      // the memory an exit with Post leaves with is fresh in S: in every
      // other such run, give the printed cell another value
      bool viaPostExit = (done && g.post0) || (brk && g.post1);
      if (viaPostExit && want.size() >= 2 && in % 2 == 0) {
        uint64_t addr = done ? 1 : 2;
        llvm::APInt v(8, (valueOf(want[1]) + 1) % 256);
        src2.exitCell = std::make_pair(addr, v);
        want[1] = withValue(want[1], v);
        ++exitCells;
      }
      Run b = run(q, src2, nullptr, nullptr, nullptr, true);
      // R's prints after the loop are S's (the body prints nothing)
      CHECK(a.status == b.status && a.at == b.at && want == b.prints,
            "seed " << seed << " input " << in
                    << ": the summarized run differs (n=" << src2.n
                    << ")\n--- original\n"
                    << a.show() << "--- summarized\n"
                    << b.show() << text);
      assertLater += a.status == "assert-failed" && src2.n >= 1;
      blocked += a.status == "assume-blocked";
      // the cell printed after the loop differs from its root's: the
      // memory state's path (fresh memory at [*] in S) is observable
      if (a.status == "halted" && a.prints.size() >= 2) {
        llvm::APInt init = src.initialCell(llvm::APInt(64, done ? 1 : 2), 8);
        cellReads += valueOf(a.prints[1]) != init.getZExtValue();
      }
      haltDone += a.status == "halted" && done;
      haltBrk += a.status == "halted" && brk;
      viaPost += (done && g.post0) || (brk && g.post1);
    }
  }
  if (!fl.empty())
    llvm::outs() << "float: " << fl
                 << "\nruns-fresh-float-exit-changed: " << floatPerturbed
                 << "\nruns-float-state-special: " << floatStateSpecial << "\n";
  llvm::outs() << "programs: " << kPrograms << " (post 0: " << withPost0
               << ", post 1: " << withPost1 << ")\nruns: " << runs
               << "\nassert-failed-iteration>=1: " << assertLater
               << "\nassume-blocked: " << blocked << "\nhalted: done "
               << haltDone << ", brk " << haltBrk
               << "\nruns-through-post: " << viaPost
               << "\nruns-fresh-exit-value-changed: " << perturbed
               << "\nruns-memory-cell-changed-by-loop: " << cellReads
               << "\nruns-fresh-exit-memory-changed: " << exitCells
               << "\nshadow-state-programs: " << shadowPrograms
               << " (fresh shadow memories: " << shadowFresh << ")\n";
  CHECK(assertLater > 0 && blocked > 0 && haltDone > 0 && haltBrk > 0 &&
            viaPost > 0 && perturbed > 0 && cellReads > 0 && exitCells > 0 &&
            shadowFresh > shadowPrograms,
        "coverage");
  CHECK(fl.empty() || (floatPerturbed > 0 && floatStateSpecial > 0),
        "float coverage");
  unsigned broken = 0, clean = 0, brokenDistinct = 0;
  unsigned rulesPrograms =
      rulesOracle(ctx, broken, clean, brokenDistinct, fl, kPrograms);
  llvm::outs() << "rules-programs: " << rulesPrograms
               << "\nrules-broken: " << broken
               << " (distinct: " << brokenDistinct
               << ")\nrules-clean: " << clean << "\n";
  CHECK(brokenDistinct > 0 && broken > brokenDistinct && clean > 0,
        "rules coverage");
  llvm::outs() << "failures: " << failures << "\n";
  return failures ? 1 : 0;
}
