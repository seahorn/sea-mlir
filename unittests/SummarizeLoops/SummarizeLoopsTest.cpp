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
// counter, an i32 accumulator and a memory as state, an input memory and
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
// Prints `failures: N`.
//
//===----------------------------------------------------------------------===//

#include "sea/Transforms/SummarizeLoops.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Interp/Interpreter.h"

#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/MLIRContext.h"
#include "mlir/IR/Verifier.h"
#include "mlir/Parser/Parser.h"
#include "llvm/ADT/StringExtras.h"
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
  explicit Gen(uint64_t seed) : rng(seed * 7919 + 13) {}
  bool coin(unsigned pct) { return rng() % 100 < pct; }
  int pick(int lo, int hi) { return lo + int(rng() % unsigned(hi - lo + 1)); }

  bool post0 = false, post1 = false, doneAssert = false;

  std::string program() {
    std::string t = std::to_string(pick(1, 3));
    std::string s = "!m = !sea.mem<!sea.addr<64>, i8>\nsea.program @p {\n"
                    "  %c = sea.mem.nondet \"c\" [1] : !m\n"
                    "  %k = sea.nondet \"k\" [2] : i32\n"
                    "  %a0 = sea.nondet \"a0\" [3] : i32\n"
                    "  %ms0 = sea.mem.nondet \"ms\" [6] : !m\n"
                    "  %z = sea.const 0 : i32\n"
                    "  sea.loop iter(%z, %a0, %ms0 : i32, i32, !m) "
                    "ins(%c, %k : !m, i32) exits [^done, ^brk] {\n"
                    "  ^h(%i: i32, %a: i32, %sm: !m, %cm: !m, %kk: i32):\n"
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
    s += "    %a1 = sea.add %a, " + acc + " : i32\n";
    s += "    %a2 = sea.add %a1, %kk : i32\n";
    s += "    %one = sea.const 1 : i32\n"
         "    %i1 = sea.add %i, %one : i32\n";
    if (coin(50)) {
      s += "    %bit = sea.trunc %x : i32 to i1\n"
           "    sea.cond_br %bit, ^x, ^n\n"
           "  ^x:\n"
           "    sea.loop.exit 1 (%i, %a2, %sm1 : i32, i32, !m)\n"
           "  ^n:\n";
    }
    s += "    sea.loop.next %i1, %a2, %sm1 : i32, i32, !m\n"
         "  ^o:\n"
         "    sea.loop.exit 0 (%i, %a, %sm : i32, i32, !m)\n"
         "  } inv {\n"
         "  ^bb0(%si: i32, %sa: i32, %ssm: !m, %sc: !m, %sk: i32):\n";
    if (coin(50))
      s += "    %ok = sea.const 1 : i1\n";
    else
      s += "    %st = sea.const " + t +
           " : i32\n    %ok = sea.icmp ule, %si, %st : i32\n";
    s += "    sea.yield %ok\n  }";
    post0 = coin(50);
    post1 = coin(50);
    if (post0)
      s += " post 0 {\n"
           "  ^bb0(%pc: !m, %pk: i32, %pi0: i32, %pa0: i32, %pm0: !m, "
           "%vi: i32, %va: i32, %vm: !m):\n"
           "    %pt = sea.const " +
           t +
           " : i32\n"
           "    %ok = sea.icmp eq, %vi, %pt : i32\n"
           "    sea.yield %ok\n  }";
    if (post1)
      s += " post 1 {\n"
           "  ^bb0(%pc: !m, %pk: i32, %pi0: i32, %pa0: i32, %pm0: !m, "
           "%vi: i32, %va: i32, %vm: !m):\n"
           "    %pt = sea.const " +
           t +
           " : i32\n"
           "    %ok = sea.icmp ult, %vi, %pt : i32\n"
           "    sea.yield %ok\n  }";
    s += "\n^done(%ri: i32, %ra: i32, %rm: !m):\n"
         "  sea.print \"done\" %ra : i32\n"
         "  %d1 = sea.const 1 : i64\n"
         "  %dad = sea.addr.from_int %d1 : i64 to !sea.addr<64>\n"
         "  %dv = sea.load %rm[%dad] : !m -> i8\n"
         "  sea.print \"cell\" %dv : i8\n";
    doneAssert = coin(50);
    if (doneAssert)
      s += "  %y = sea.nondet \"y\" [5] : i32\n"
           "  %ry = sea.add %ra, %y : i32\n"
           "  %kd = sea.const " +
           std::to_string(pick(0, 15)) +
           " : i32\n  %nd = sea.icmp ne, %ry, %kd : i32\n"
           "  sea.assert %nd\n";
    s += "  sea.halt\n"
         "^brk(%bi: i32, %ba: i32, %bm: !m):\n"
         "  sea.print \"brk\" %ba : i32\n"
         "  %b2 = sea.const 2 : i64\n"
         "  %bad = sea.addr.from_int %b2 : i64 to !sea.addr<64>\n"
         "  %bv = sea.load %bm[%bad] : !m -> i8\n"
         "  sea.print \"bcell\" %bv : i8\n"
         "  sea.halt\n}\n";
    return s;
  }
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
    return llvm::APInt(w, w == 1 ? h & 1 : h % 8);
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
Run run(sea::ProgramOp p, Source &src, Block *head,
        std::vector<std::vector<llvm::APInt>> *visits,
        std::vector<llvm::APInt> *exitVals) {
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
      if (arg.getOwner() == head && arg.getArgNumber() < 2) {
        if (arg.getArgNumber() == 0)
          visits->emplace_back();
        visits->back().push_back(val);
      } else if (!isa<sea::LoopOp>(arg.getOwner()->getParentOp()) &&
                 arg.getOwner() != &p.getBody().front() &&
                 isa<IntegerType>(arg.getType())) {
        exitVals->push_back(val);
      }
    };
  sea::RunResult r = sea::interpret(p, src, o);
  Run out;
  out.status = sea::stringifyRunStatus(r.status).str();
  out.at = locText(r.at);
  // the body prints nothing: these are the prints after the loop
  for (const sea::PrintRecord &pr : r.prints)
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

} // namespace

int main() {
  MLIRContext ctx;
  ctx.loadDialect<sea::SeaDialect>();
  ctx.printOpOnDiagnostic(true);

  const unsigned kPrograms = 300, kInputs = 8;
  unsigned runs = 0, assertLater = 0, blocked = 0, haltDone = 0, haltBrk = 0,
           withPost0 = 0, withPost1 = 0, viaPost = 0, perturbed = 0,
           cellReads = 0, exitCells = 0;
  for (unsigned seed = 0; seed < kPrograms; ++seed) {
    Gen g(seed);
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

    for (unsigned in = 0; in < kInputs; ++in) {
      uint64_t s = seed * 1000 + in;
      Source src(s);
      std::vector<std::vector<llvm::APInt>> visits;
      std::vector<llvm::APInt> exitVals;
      Run a = run(p, src, head, &visits, &exitVals);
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
          exitVals.size() == 2) {
        src2.exitVals[1] = exitVals[1] + 1;
        want.front() = withValue(want.front(), src2.exitVals[1]);
        ++perturbed;
      }
      // the memory an exit with Post leaves with is fresh in S: in every
      // other such run, give the printed cell another value
      bool viaPostExit = (done && g.post0) || (brk && g.post1);
      if (viaPostExit && want.size() == 2 && in % 2 == 0) {
        uint64_t addr = done ? 1 : 2;
        llvm::APInt v(8, (valueOf(want[1]) + 1) % 256);
        src2.exitCell = std::make_pair(addr, v);
        want[1] = withValue(want[1], v);
        ++exitCells;
      }
      Run b = run(q, src2, nullptr, nullptr, nullptr);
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
      if (a.status == "halted" && a.prints.size() == 2) {
        llvm::APInt init = src.initialCell(llvm::APInt(64, done ? 1 : 2), 8);
        cellReads += valueOf(a.prints[1]) != init.getZExtValue();
      }
      haltDone += a.status == "halted" && done;
      haltBrk += a.status == "halted" && brk;
      viaPost += (done && g.post0) || (brk && g.post1);
    }
  }
  llvm::outs() << "programs: " << kPrograms << " (post 0: " << withPost0
               << ", post 1: " << withPost1 << ")\nruns: " << runs
               << "\nassert-failed-iteration>=1: " << assertLater
               << "\nassume-blocked: " << blocked << "\nhalted: done "
               << haltDone << ", brk " << haltBrk
               << "\nruns-through-post: " << viaPost
               << "\nruns-fresh-exit-value-changed: " << perturbed
               << "\nruns-memory-cell-changed-by-loop: " << cellReads
               << "\nruns-fresh-exit-memory-changed: " << exitCells << "\n";
  CHECK(assertLater > 0 && blocked > 0 && haltDone > 0 && haltBrk > 0 &&
            viaPost > 0 && perturbed > 0 && cellReads > 0 && exitCells > 0,
        "coverage");
  llvm::outs() << "failures: " << failures << "\n";
  return failures ? 1 : 0;
}
