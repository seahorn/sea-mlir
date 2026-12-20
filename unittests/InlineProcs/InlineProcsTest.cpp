// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- InlineProcsTest.cpp - seaimp.call vs a hand-inlined program -*- C++ -*-//
//
// Plain-main driver (no gtest). ORACLE (test/README.md): the elaboration of
// procedures (docs/design/Procedures.md, section 3: sea::inlineProcs, then
// sea::lowerSeaImp on the program, what sea-run runs) against a program the
// generator inlines itself, by the rules of the design: the call's block
// split after the call, the callee's entry merged into it, its other blocks
// next in order, each return a branch to the continuation, whose arguments
// are the results; a variable read before any set is a nondet made at the
// copy's start; every copied site a fresh program site from one past the
// program's largest, in call order and within a copy in the callee's order
// (the initial value of a variable first).
//
// Random modules (fixed seeds): 1..3 leaf procedures over i8 (0..2 results,
// 1..3 arguments): random pure ops, a nondet, strong prints, a branch to a
// block that asserts and returns early or joins, a block with a CFG loop
// whose trip count is data dependent or plain ops, a join that may assume
// and returns; an i8 variable set at the entry, on one branch or never and
// read at the join; some procedures always block (assume false, then a
// self loop) and have no return. A program reads three i8 nondets, calls
// procedures in its entry block, in a CFG loop's head and body (1..3
// iterations), prints every result and asserts one against a constant.
//
// For each module M (procedures and calls) and its reference R (the
// generator's inlined program, sea only):
//   - M verifies; inlineProcs(M) inlines every call and drops the
//     procedures; lowerSeaImp of the program leaves no seaimp op; the
//     result verifies;
//   - on the same inputs (a value per site and context from a hash), the
//     interpreter on the elaborated M and on R gives the same status, the
//     same print lines and the same reads (site, context, value).
// Coverage that must occur: assert failures (in a procedure and in the
// program), assume blocks, halts, early returns, procedures without a
// return, loops in a procedure, calls in a loop head, each variable mode.
// --programs=N, --seeds=a,b,c (no coverage checks). Prints `failures: N`.
//
//===----------------------------------------------------------------------===//

#include "sea/Transforms/InlineProcs.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Dialect/SeaImp/SeaImpDialect.h"
#include "sea/Dialect/SeaImp/SeaImpOps.h"
#include "sea/Interp/Interpreter.h"
#include "sea/Transforms/Passes.h"

#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/MLIRContext.h"
#include "mlir/IR/Verifier.h"
#include "mlir/Parser/Parser.h"
#include "llvm/ADT/STLExtras.h"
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

/// How a procedure's variable is used: set at the entry (its initial value
/// unread), set on the early branch only, or never set.
enum class VarMode { None, SetEntry, SetA, Never };

/// The shape of a procedure, fixed by its generator; the body's ops are
/// drawn from an RNG seeded with `seed`, the same draws for the procedure
/// and for each inlined copy.
struct Proc {
  unsigned args, results;
  bool noReturn, earlyReturn, loop, nondet, assertA, assumeJoin;
  VarMode var;
  unsigned seed;
};

/// Text of one random module (procedures + program) and of its reference.
class Gen {
public:
  explicit Gen(unsigned seed) : rng(seed) {}

  void build() {
    unsigned n = 1 + rng() % 3;
    for (unsigned k = 0; k < n; ++k)
      procs.push_back(makeProc());
    for (unsigned k = 0; k < n; ++k)
      module += procText(k);
    program();
  }

  std::string module, reference;
  // coverage
  bool earlyReturn = false, noReturn = false, procLoop = false,
       headCall = false;
  bool varModes[4] = {false, false, false, false};

private:
  std::mt19937 rng;
  std::vector<Proc> procs;

  bool coin(unsigned n) { return rng() % n == 0; }

  Proc makeProc() {
    Proc p;
    p.args = 1 + rng() % 3;
    p.results = rng() % 3;
    p.noReturn = coin(6);
    p.earlyReturn = !p.noReturn && coin(2);
    p.loop = !p.noReturn && coin(2);
    p.nondet = coin(3) != 0;
    p.assertA = coin(2);
    p.assumeJoin = coin(3);
    p.var = p.noReturn ? VarMode::None : VarMode(rng() % 4);
    p.seed = rng();
    noReturn |= p.noReturn;
    earlyReturn |= p.earlyReturn;
    procLoop |= p.loop;
    varModes[unsigned(p.var)] = true;
    return p;
  }

  static std::string i8s(unsigned n) {
    std::string t;
    for (unsigned i = 0; i < n; ++i)
      t += i ? ", i8" : "i8";
    return t;
  }

  /// One rendering of procedure `k`'s body. Procedure form (`copy` < 0):
  /// the seaimp.proc body; copy form: the inlined copy at call `copy` with
  /// the given operands, its sites from `site`, returns branching to
  /// `cont`. Returns the body text; in the copy form the first block's
  /// lines are merged into the caller's block (no label).
  std::string render(unsigned k, int copy, const std::vector<std::string> &ops,
                     uint64_t &site, const std::string &cont) {
    const Proc &p = procs[k];
    std::mt19937 r(p.seed);
    const bool c = copy >= 0;
    const std::string pre = c ? "c" + std::to_string(copy) : "";
    unsigned next = 0;
    auto fresh = [&] { return "%" + pre + "t" + std::to_string(next++); };
    auto lab = [&](const char *l) { return "^" + pre + l; };
    auto pick = [&](const std::vector<std::string> &pool) {
      return pool[r() % pool.size()];
    };
    std::string s;
    std::vector<std::string> pool;
    for (unsigned a = 0; a < p.args; ++a)
      pool.push_back(c ? ops[a] : "%a" + std::to_string(a));
    // proc-local sites: the variable 9, the nondet 4 (any distinct numbers;
    // a copy renumbers in order)
    auto opsOn = [&](unsigned n) {
      static const char *bin[] = {"add", "sub", "mul", "udiv", "urem",
                                  "and", "or",  "xor", "shl",  "lshr"};
      for (unsigned i = 0; i < n; ++i) {
        std::string v = fresh();
        if (r() % 3 == 0)
          s += "  " + v + " = sea.const " + std::to_string(r() % 256) +
               " : i8\n";
        else
          s += "  " + v + " = sea." + bin[r() % 10] + " " + pick(pool) + ", " +
               pick(pool) + " : i8\n";
        pool.push_back(v);
      }
    };
    auto ret = [&](const std::vector<std::string> &vals) {
      std::string list, types = i8s(vals.size());
      for (size_t i = 0; i < vals.size(); ++i)
        list += (i ? ", " : "") + vals[i];
      if (!c)
        return "  seaimp.return" +
               (vals.empty() ? "" : " " + list + " : " + types) + "\n";
      return "  sea.br " + cont +
             (vals.empty() ? "" : "(" + list + " : " + types + ")") + "\n";
    };
    auto results = [&]() {
      std::vector<std::string> vals;
      for (unsigned i = 0; i < p.results; ++i)
        vals.push_back(pick(pool));
      return vals;
    };
    // the variable's initial value: read when the join's get can see it
    const bool initRead = p.var == VarMode::Never || (p.var == VarMode::SetA);
    std::string init;
    if (p.var != VarMode::None) {
      if (!c)
        s += "  %v = seaimp.var \"v\" [9] : !seaimp.var<i8>\n";
      else if (initRead) {
        init = fresh();
        s += "  " + init + " = sea.nondet \"v\" [" + std::to_string(site++) +
             "] : i8\n";
      }
    }
    opsOn(1 + r() % 3);
    if (p.nondet) {
      std::string v = fresh();
      s += "  " + v + " = sea.nondet \"nd\" [" +
           (c ? std::to_string(site++) : std::string("4")) + "] : i8\n";
      pool.push_back(v);
    }
    std::string entryVal;
    if (p.var == VarMode::SetEntry) {
      entryVal = pick(pool);
      if (!c)
        s += "  seaimp.set %v, " + entryVal + " : !seaimp.var<i8>\n";
    }
    s += "  sea.print \"in\" " + pick(pool) + " : i8\n";
    if (p.noReturn) {
      std::string f = fresh();
      s += "  " + f + " = sea.const 0 : i1\n";
      s += "  sea.assume " + f + "\n";
      s += "  sea.br " + lab("spin") + "\n";
      s += lab("spin") + ":\n  sea.br " + lab("spin") + "\n";
      return s;
    }
    std::string cmp = fresh();
    s += "  " + cmp + " = sea.icmp ult, " + pick(pool) + ", " + pick(pool) +
         " : i8\n";
    s += "  sea.cond_br " + cmp + ", " + lab("a") + ", " + lab("b") + "\n";
    // the join's variable argument (copy form, variable set on ^a only and
    // ^a joins)
    const bool varArg = c && p.var == VarMode::SetA && !p.earlyReturn;
    std::vector<std::string> base = pool;
    // ^a
    s += lab("a") + ":\n";
    opsOn(r() % 3);
    std::string aVal;
    if (p.var == VarMode::SetA) {
      aVal = pick(pool);
      if (!c)
        s += "  seaimp.set %v, " + aVal + " : !seaimp.var<i8>\n";
    }
    if (p.assertA) {
      std::string k8 = fresh(), ok = fresh();
      s += "  " + k8 + " = sea.const " + std::to_string(r() % 256) + " : i8\n";
      const char *pred = r() % 2 ? "ult" : "ne";
      s += "  " + ok + " = sea.icmp " + pred + ", " + pick(pool) + ", " + k8 +
           " : i8\n";
      s += "  sea.assert " + ok + "\n";
    }
    if (p.earlyReturn)
      s += ret(results());
    else
      s += "  sea.br " + lab("join") + "(" + pick(pool) +
           (varArg ? ", " + aVal + " : i8, i8)\n" : " : i8)\n");
    pool = base;
    // ^b
    s += lab("b") + ":\n";
    std::string bOut;
    if (p.loop) {
      std::string z = fresh(), three = fresh(), n = fresh();
      s += "  " + z + " = sea.const 0 : i8\n";
      s += "  " + three + " = sea.const 3 : i8\n";
      s += "  " + n + " = sea.and " + pick(pool) + ", " + three + " : i8\n";
      std::string acc0 = pick(pool);
      s += "  sea.br " + lab("h") + "(" + z + ", " + acc0 + " : i8, i8)\n";
      std::string i = fresh(), acc = fresh();
      s += lab("h") + "(" + i + ": i8, " + acc + ": i8):\n";
      std::string lt = fresh();
      s += "  " + lt + " = sea.icmp ult, " + i + ", " + n + " : i8\n";
      s += "  sea.cond_br " + lt + ", " + lab("lb") + ", " + lab("lx") + "\n";
      s += lab("lb") + ":\n";
      std::string one = fresh(), i1 = fresh(), acc1 = fresh();
      s += "  " + one + " = sea.const 1 : i8\n";
      s += "  " + i1 + " = sea.add " + i + ", " + one + " : i8\n";
      s += "  " + acc1 + " = sea.mul " + acc + ", " + pick(pool) + " : i8\n";
      s += "  sea.br " + lab("h") + "(" + i1 + ", " + acc1 + " : i8, i8)\n";
      s += lab("lx") + ":\n";
      bOut = acc;
    } else {
      opsOn(1 + r() % 2);
      bOut = pick(pool);
    }
    s += "  sea.br " + lab("join") + "(" + bOut +
         (varArg ? ", " + init + " : i8, i8)\n" : " : i8)\n");
    pool = base;
    // ^join
    std::string jr = fresh();
    std::string jv = varArg ? fresh() : "";
    s += lab("join") + "(" + jr + ": i8" + (varArg ? ", " + jv + ": i8" : "") +
         "):\n";
    pool.push_back(jr);
    if (p.var != VarMode::None) {
      std::string w;
      if (!c) {
        w = fresh();
        s += "  " + w + " = seaimp.get %v : !seaimp.var<i8>\n";
      } else if (p.var == VarMode::SetEntry) {
        w = entryVal;
      } else if (varArg) {
        w = jv;
      } else {
        w = init;
      }
      pool.push_back(w);
      s += "  sea.print \"v\" " + w + " : i8\n";
    }
    if (p.assumeJoin) {
      std::string k8 = fresh(), ok = fresh();
      s += "  " + k8 + " = sea.const " + std::to_string(r() % 256) + " : i8\n";
      s += "  " + ok + " = sea.icmp ule, " + pick(pool) + ", " + k8 + " : i8\n";
      s += "  sea.assume " + ok + "\n";
    }
    s += ret(results());
    return s;
  }

  std::string procText(unsigned k) {
    const Proc &p = procs[k];
    std::string s = "seaimp.proc @f" + std::to_string(k) + "(";
    for (unsigned a = 0; a < p.args; ++a)
      s += (a ? ", %a" : "%a") + std::to_string(a) + ": i8";
    s += ")";
    if (p.results)
      s += " -> (" + i8s(p.results) + ")";
    uint64_t unused = 0;
    s += " {\n" + render(k, -1, {}, unused, "") + "}\n";
    return s;
  }

  // the program, in both forms at once: a value has its name in the
  // module's program and in the reference (the results of a call are the
  // continuation's arguments there)
  struct V {
    std::string m, r;
  };
  unsigned next = 0;
  unsigned calls = 0;
  uint64_t site = 3;
  V fresh() {
    std::string v = "%v" + std::to_string(next++);
    return {v, v};
  }
  const V &pickP(const std::vector<V> &v) { return v[rng() % v.size()]; }

  /// A call of a random procedure on values of `pool`, appended to both
  /// texts (`m`: the module's program, `ref`: the reference); its results
  /// join the pool and are printed.
  void call(std::string &m, std::string &ref, std::vector<V> &pool) {
    unsigned k = rng() % procs.size();
    const Proc &p = procs[k];
    std::vector<V> ops;
    for (unsigned a = 0; a < p.args; ++a)
      ops.push_back(pickP(pool));
    std::string r = "%v" + std::to_string(next++);
    std::string list;
    std::vector<std::string> refOps;
    for (unsigned a = 0; a < p.args; ++a) {
      list += (a ? ", " : "") + ops[a].m;
      refOps.push_back(ops[a].r);
    }
    m += "  " +
         (p.results ? r +
                          (p.results > 1 ? ":" + std::to_string(p.results)
                                         : std::string()) +
                          " = "
                    : std::string()) +
         "seaimp.call @f" + std::to_string(k) + "(" + list + ") : (" +
         i8s(p.args) + ") -> " +
         (p.results == 1 ? std::string("i8") : "(" + i8s(p.results) + ")") +
         "\n";
    unsigned j = calls++;
    std::string cont = "^k" + std::to_string(j);
    ref += render(k, int(j), refOps, site, cont);
    // the continuation: the results as block arguments
    std::string head = cont + "(";
    for (unsigned i = 0; i < p.results; ++i) {
      V v{p.results == 1 ? r : r + "#" + std::to_string(i),
          "%k" + std::to_string(j) + "r" + std::to_string(i)};
      head += (i ? ", " : "") + v.r + ": i8";
      pool.push_back(v);
    }
    ref += (p.results ? head + ")" : cont) + ":\n";
    for (unsigned i = 0; i < p.results; ++i) {
      const V &v = pool[pool.size() - p.results + i];
      m += "  sea.print \"r\" " + v.m + " : i8\n";
      ref += "  sea.print \"r\" " + v.r + " : i8\n";
    }
  }

  void program() {
    std::string m = "sea.program @p {\n", r = m;
    auto both = [&](const std::string &line) {
      m += line;
      r += line;
    };
    std::vector<V> pool;
    for (unsigned i = 0; i < 3; ++i) {
      V v = fresh();
      both("  " + v.m + " = sea.nondet \"x\" [" + std::to_string(i) +
           "] : i8\n");
      pool.push_back(v);
    }
    unsigned n = 1 + rng() % 2;
    for (unsigned i = 0; i < n; ++i)
      call(m, r, pool);
    // a CFG loop of 1..3 trips: calls in the head (sometimes) and the body
    V trips = fresh(), zero = fresh();
    both("  " + trips.m + " = sea.const " + std::to_string(1 + rng() % 3) +
         " : i8\n");
    both("  " + zero.m + " = sea.const 0 : i8\n");
    const V &init = pickP(pool);
    m += "  sea.br ^head(" + zero.m + ", " + init.m + " : i8, i8)\n";
    r += "  sea.br ^head(" + zero.r + ", " + init.r + " : i8, i8)\n";
    both("^head(%i: i8, %acc: i8):\n");
    std::vector<V> hpool = pool;
    hpool.push_back({"%i", "%i"});
    hpool.push_back({"%acc", "%acc"});
    if (coin(2)) {
      headCall = true;
      call(m, r, hpool);
    }
    V lt = fresh();
    both("  " + lt.m + " = sea.icmp ult, %i, " + trips.m + " : i8\n");
    both("  sea.cond_br " + lt.m + ", ^body, ^done\n");
    both("^body:\n");
    std::vector<V> bpool = hpool;
    call(m, r, bpool);
    V one = fresh(), i1 = fresh(), acc1 = fresh();
    both("  " + one.m + " = sea.const 1 : i8\n");
    both("  " + i1.m + " = sea.add %i, " + one.m + " : i8\n");
    const V &x = pickP(bpool);
    m += "  " + acc1.m + " = sea.xor %acc, " + x.m + " : i8\n";
    r += "  " + acc1.r + " = sea.xor %acc, " + x.r + " : i8\n";
    both("  sea.br ^head(" + i1.m + ", " + acc1.m + " : i8, i8)\n");
    both("^done:\n");
    both("  sea.print \"acc\" %acc : i8\n");
    V k = fresh(), c = fresh();
    both("  " + k.m + " = sea.const " + std::to_string(rng() % 256) +
         " : i8\n");
    const V &y = pickP(hpool);
    const std::string pred = coin(2) ? "ult" : "ne";
    m += "  " + c.m + " = sea.icmp " + pred + ", " + y.m + ", " + k.m +
         " : i8\n";
    r += "  " + c.r + " = sea.icmp " + pred + ", " + y.r + ", " + k.r +
         " : i8\n";
    both("  sea.assert " + c.m + "\n  sea.halt\n}\n");
    module += m;
    reference = r;
  }
};

/// A value per (site, context) from a hash of the seed.
class HashSource : public sea::NondetSource {
public:
  explicit HashSource(uint64_t seed) : seed(seed) {}
  FailureOr<llvm::APInt> get(sea::NondetOp op, sea::SiteCtx ctx,
                             std::string &origin, std::string &) override {
    origin = "hash";
    uint64_t h = (seed + 1) * 0x9E3779B97F4A7C15ull ^ op.getSite();
    for (int64_t c : ctx)
      h = (h ^ uint64_t(c)) * 0x100000001B3ull;
    h ^= h >> 29;
    unsigned w = op.getType().getIntOrFloatBitWidth();
    return llvm::APInt(w, w >= 64 ? h * 31 : (h * 31) & ((1ull << w) - 1));
  }
  FailureOr<llvm::APInt> getCell(Operation *, sea::SiteCtx, const llvm::APInt &,
                                 StringRef, unsigned, std::string &,
                                 std::string &error) override {
    error = "no memory in these programs";
    return failure();
  }

private:
  uint64_t seed;
};

struct Run {
  std::string status;
  bool inProc = false; ///< the failing assert is in an inlined copy
  std::vector<std::string> prints, reads;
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
  out.inProc = r.assertLoc && isa<CallSiteLoc>(*r.assertLoc);
  for (const sea::PrintRecord &pr : r.prints)
    out.prints.push_back(pr.text);
  for (const sea::NondetRead &rd : r.reads)
    out.reads.push_back(std::to_string(rd.site) + "@" + sea::ctxText(rd.ctx) +
                        "=" + llvm::toString(rd.value, 10, false));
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

sea::ProgramOp programOf(ModuleOp m) {
  return *m.getOps<sea::ProgramOp>().begin();
}

} // namespace

int main(int argc, char **argv) {
  llvm::cl::list<unsigned> only(
      "seeds", llvm::cl::CommaSeparated,
      llvm::cl::desc("run these seeds only (the coverage checks are "
                     "skipped)"));
  llvm::cl::opt<unsigned> programs(
      "programs", llvm::cl::init(400),
      llvm::cl::desc("generate seeds 0 .. N-1 (default 400)"));
  llvm::cl::opt<bool> dump("dump",
                           llvm::cl::desc("print each module and reference"));
  llvm::cl::ParseCommandLineOptions(argc, argv, "seaimp.call random oracle\n");
  MLIRContext ctx;
  ctx.loadDialect<sea::SeaDialect, sea::imp::SeaImpDialect>();
  ctx.printOpOnDiagnostic(true);
  const unsigned kInputs = 8;
  unsigned ran = 0, runs = 0, assertFailed = 0, procAssert = 0, blocked = 0,
           halted = 0, inlined = 0, early = 0, noRet = 0, loops = 0, heads = 0;
  unsigned varModes[4] = {0, 0, 0, 0};
  for (unsigned seed = 0; seed < programs; ++seed) {
    if (!only.empty() && !llvm::is_contained(only, seed))
      continue;
    ++ran;
    Gen gen(seed);
    gen.build();
    early += gen.earlyReturn;
    noRet += gen.noReturn;
    loops += gen.procLoop;
    heads += gen.headCall;
    for (unsigned i = 0; i < 4; ++i)
      varModes[i] += gen.varModes[i];
    const std::string both = gen.module + "// --- reference\n" + gen.reference;
    if (dump)
      llvm::outs() << "// seed " << seed << "\n" << both;
    OwningOpRef<ModuleOp> mod = parseSourceString<ModuleOp>(gen.module, &ctx);
    CHECK(mod && succeeded(verify(*mod)),
          "seed " << seed << ": the generated module does not verify\n"
                  << gen.module);
    OwningOpRef<ModuleOp> ref =
        parseSourceString<ModuleOp>(gen.reference, &ctx);
    CHECK(ref && succeeded(verify(*ref)),
          "seed " << seed << ": the reference does not verify\n"
                  << gen.reference);
    if (!mod || !ref)
      continue;
    // what sea-run runs: the procedures inlined, the program lowered
    FailureOr<uint64_t> n = sea::inlineProcs(*mod);
    bool ok = succeeded(n) && succeeded(sea::lowerSeaImp(programOf(*mod))) &&
              succeeded(verify(*mod)) && !sea::imp::findSeaImpOp(*mod);
    CHECK(ok, "seed " << seed << ": elaboration failed / seaimp left\n"
                      << both);
    if (!ok)
      continue;
    inlined += *n;
    for (unsigned in = 0; in < kInputs; ++in) {
      uint64_t s = seed * 1000 + in;
      Run a = run(programOf(*mod), s), b = run(programOf(*ref), s);
      ++runs;
      CHECK(a == b, "seed " << seed << " input " << in
                            << ": elaborated vs reference differ\n"
                               "--- elaborated\n"
                            << show(a) << "--- reference\n"
                            << show(b) << both);
      CHECK(a.status != "error" && a.status != "step-limit",
            "seed " << seed << " input " << in << ": " << show(a) << both);
      assertFailed += a.status == "assert-failed";
      procAssert += a.status == "assert-failed" && a.inProc;
      blocked += a.status == "assume-blocked";
      halted += a.status == "halted";
    }
  }
  llvm::outs() << "programs: " << ran << " (early return " << early
               << ", no return " << noRet << ", loop in a procedure " << loops
               << ", call in a loop head " << heads << ")\nvariables: none "
               << varModes[0] << " set-entry " << varModes[1] << " set-branch "
               << varModes[2] << " never-set " << varModes[3]
               << "\ncalls-inlined: " << inlined << "\nruns: " << runs
               << "\nhalted: " << halted << "\nassert-failed: " << assertFailed
               << " (in a procedure " << procAssert << ")"
               << "\nassume-blocked: " << blocked << "\n";
  if (only.empty())
    CHECK(assertFailed > procAssert && procAssert > 0 && blocked > 0 &&
              halted > 0 && early > 0 && noRet > 0 && loops > 0 && heads > 0 &&
              varModes[0] > 0 && varModes[1] > 0 && varModes[2] > 0 &&
              varModes[3] > 0,
          "coverage of the outcomes and of the shapes");
  llvm::outs() << "failures: " << failures << "\n";
  return failures ? 1 : 0;
}
