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
// with the same prints after the loop. The summaries are true of every run
// (Inv `true` or `i <= T`; Post_j `true`, `v_i == T` on the normal exit,
// `v_i < T` on the break), so no obligation of S fails on I'; Inv `true`
// with Post `v_i == T` is not inductive in general, which the oracle does
// not need (it checks runs, not the obligations).
//
// Random programs (fixed seeds): one top-level sea.loop with an i32
// counter and an i32 accumulator as state, an input memory and an i32 as
// `ins`, trip count T in 1..3; its body reads an i32 nondet, sometimes
// asserts or assumes on it, loads the input memory, may break on a
// nondet bit (exit 1); after the loop a print and sometimes an assert.
//
// Also: S verifies and holds no sea.loop. Coverage that must occur:
// assert failures in iteration >= 1, assume blocks, halts by both exits,
// summaries with a post on each exit.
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

  bool post0 = false, post1 = false;

  std::string program() {
    std::string t = std::to_string(pick(1, 3));
    std::string s = "!m = !sea.mem<!sea.addr<64>, i8>\nsea.program @p {\n"
                    "  %c = sea.mem.nondet \"c\" [1] : !m\n"
                    "  %k = sea.nondet \"k\" [2] : i32\n"
                    "  %a0 = sea.nondet \"a0\" [3] : i32\n"
                    "  %z = sea.const 0 : i32\n"
                    "  sea.loop iter(%z, %a0 : i32, i32) ins(%c, %k : !m, i32) "
                    "exits [^done, ^brk] {\n"
                    "  ^h(%i: i32, %a: i32, %cm: !m, %kk: i32):\n"
                    "    %t = sea.const " +
                    t +
                    " : i32\n"
                    "    %lt = sea.icmp ult, %i, %t : i32\n"
                    "    sea.cond_br %lt, ^b, ^o\n"
                    "  ^b:\n"
                    "    %x = sea.nondet \"x\" [4] : i32\n";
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
           "    sea.loop.exit 1 (%i, %a2 : i32, i32)\n"
           "  ^n:\n";
    }
    s += "    sea.loop.next %i1, %a2 : i32, i32\n"
         "  ^o:\n"
         "    sea.loop.exit 0 (%i, %a : i32, i32)\n"
         "  } inv {\n"
         "  ^bb0(%si: i32, %sa: i32, %sc: !m, %sk: i32):\n";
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
           "  ^bb0(%pc: !m, %pk: i32, %pi0: i32, %pa0: i32, %vi: i32, "
           "%va: i32):\n"
           "    %pt = sea.const " +
           t +
           " : i32\n"
           "    %ok = sea.icmp eq, %vi, %pt : i32\n"
           "    sea.yield %ok\n  }";
    if (post1)
      s += " post 1 {\n"
           "  ^bb0(%pc: !m, %pk: i32, %pi0: i32, %pa0: i32, %vi: i32, "
           "%va: i32):\n"
           "    %pt = sea.const " +
           t +
           " : i32\n"
           "    %ok = sea.icmp ult, %vi, %pt : i32\n"
           "    sea.yield %ok\n  }";
    s += "\n^done(%ri: i32, %ra: i32):\n"
         "  sea.print \"done\" %ra : i32\n";
    if (coin(50))
      s += "  %y = sea.nondet \"y\" [5] : i32\n"
           "  %ry = sea.add %ra, %y : i32\n"
           "  %kd = sea.const " +
           std::to_string(pick(0, 15)) +
           " : i32\n  %nd = sea.icmp ne, %ry, %kd : i32\n"
           "  sea.assert %nd\n";
    s += "  sea.halt\n"
         "^brk(%bi: i32, %ba: i32):\n"
         "  sea.print \"brk\" %ba : i32\n"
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
    return llvm::APInt(cellWidth, hashOf(seed, sea::memSiteOf(siteOp), ctx,
                                         1 + addr.getZExtValue()) %
                                      16);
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
           withPost0 = 0, withPost1 = 0, viaPost = 0;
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
      Run b = run(q, src2, nullptr, nullptr, nullptr);
      // R's prints after the loop are S's (the body prints nothing)
      CHECK(a.status == b.status && a.at == b.at && a.prints == b.prints,
            "seed " << seed << " input " << in
                    << ": the summarized run differs (n=" << src2.n
                    << ")\n--- original\n"
                    << a.show() << "--- summarized\n"
                    << b.show() << text);
      assertLater += a.status == "assert-failed" && src2.n >= 1;
      blocked += a.status == "assume-blocked";
      bool done =
          !a.prints.empty() && StringRef(a.prints.back()).starts_with("done");
      bool brk =
          !a.prints.empty() && StringRef(a.prints.back()).starts_with("brk");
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
               << "\nruns-through-post: " << viaPost << "\n";
  CHECK(assertLater > 0 && blocked > 0 && haltDone > 0 && haltBrk > 0 &&
            viaPost > 0,
        "coverage");
  llvm::outs() << "failures: " << failures << "\n";
  return failures ? 1 : 0;
}
