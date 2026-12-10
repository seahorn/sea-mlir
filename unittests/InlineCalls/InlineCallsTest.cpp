// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- InlineCallsTest.cpp - sea.call vs its inlined body ------*- C++ -*-===//
//
// Plain-main driver (no gtest). ORACLE (test/README.md): the interpreter's
// sea.call (execCall: the callee's body on the operand values) against the
// copies sea-inline-calls makes of the bodies (docs/design/PureFunctions.md,
// section 3).
//
// Random modules (fixed seeds): 1..4 macros over i8, each body a random
// sequence of every binary integer op, constants, icmp + select, and calls
// of earlier macros (so some macros call others, up to three deep); one i8
// result, sometimes an i1 too. A program reads three i8 nondets, calls
// macros on them and on earlier results in its entry block, in a CFG loop
// of 1..3 iterations (the same call executed again with new operands) and
// in a sea.box.all body over 1..4 indices and (when a macro has one result)
// in a sea.box.set body over 1..4 cells of an i8 memory, then loads a cell;
// it prints every i8 result,
// sometimes assumes a macro's i1, and asserts a result against a constant.
//
// For each program P:
//   - P verifies, and sea::inlineCalls leaves a verified module whose
//     program has no sea.call (the number inlined counts the nested ones);
//   - on the same inputs (a value per site and context from a hash), the
//     interpreter on P and on the inlined module gives the same status,
//     the same print lines and the same reads.
// Every program has the calls in a block, a loop and a box.all body, and
// most a box.set body. Coverage
// that must occur: assert failures, assume blocks, halts, a macro that
// calls another. --programs=N, --seeds=a,b,c (no coverage checks). Prints
// `failures: N`.
//
//===----------------------------------------------------------------------===//

#include "sea/Transforms/InlineCalls.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Interp/Interpreter.h"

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

struct Macro {
  unsigned args;
  bool flag; ///< a second result, i1
};

/// The text of one random module.
class Gen {
public:
  explicit Gen(unsigned seed) : rng(seed) {}

  std::string module() {
    std::string s;
    unsigned m = 1 + rng() % 4;
    for (unsigned j = 0; j < m; ++j)
      s += macro(j);
    s += program();
    return s;
  }
  bool nestedCall = false; ///< some macro calls another
  bool boxSet = false;     ///< the program has a sea.box.set with a call

private:
  std::mt19937 rng;
  std::vector<Macro> macros;
  unsigned next = 0;

  bool coin(unsigned n) { return rng() % n == 0; }
  std::string fresh() { return "%v" + std::to_string(next++); }
  template <class T>
  const T &pick(const std::vector<T> &v) {
    return v[rng() % v.size()];
  }
  std::string konst(std::string &s, const std::string &ind) {
    std::string c = fresh();
    s += ind + c + " = sea.const " + std::to_string(rng() % 256) + " : i8\n";
    return c;
  }

  /// A call of macro k (< bound) on values of `pool`; pushes its i8 result
  /// into `pool` and its i1 into `flags`.
  void call(std::string &s, const std::string &ind, unsigned bound,
            std::vector<std::string> &pool, std::vector<std::string> &flags) {
    unsigned k = rng() % bound;
    const Macro &mc = macros[k];
    std::string r = fresh();
    s += ind + r + (mc.flag ? ":2" : "") + " = sea.call @f" +
         std::to_string(k) + "(";
    std::string types;
    for (unsigned a = 0; a < mc.args; ++a) {
      s += (a ? ", " : "") + pick(pool);
      types += a ? ", i8" : "i8";
    }
    s += ") : (" + types + ") -> " + (mc.flag ? "(i8, i1)" : "i8") + "\n";
    pool.push_back(mc.flag ? r + "#0" : r);
    if (mc.flag)
      flags.push_back(r + "#1");
  }

  /// One op of a macro body or a program block on `pool`.
  void step(std::string &s, const std::string &ind, unsigned callBound,
            std::vector<std::string> &pool, std::vector<std::string> &flags) {
    static const char *bin[] = {"add",  "sub",  "mul", "udiv", "sdiv",
                                "urem", "srem", "and", "or",   "xor",
                                "shl",  "lshr", "ashr"};
    static const char *pred[] = {"eq", "ne", "ult", "ule", "slt", "sge"};
    switch (rng() % (callBound ? 4 : 3)) {
    case 0: {
      std::string v = fresh();
      s += ind + v + " = sea." + bin[rng() % 13] + " " + pick(pool) + ", " +
           pick(pool) + " : i8\n";
      pool.push_back(v);
      return;
    }
    case 1:
      pool.push_back(konst(s, ind));
      return;
    case 2: {
      std::string c = fresh(), v = fresh();
      s += ind + c + " = sea.icmp " + pred[rng() % 6] + ", " + pick(pool) +
           ", " + pick(pool) + " : i8\n";
      s += ind + v + " = sea.select " + c + ", " + pick(pool) + ", " +
           pick(pool) + " : i8\n";
      pool.push_back(v);
      flags.push_back(c);
      return;
    }
    default:
      call(s, ind, callBound, pool, flags);
      return;
    }
  }

  std::string macro(unsigned j) {
    Macro mc{1 + unsigned(rng() % 3), coin(2)};
    std::string s = "sea.func @f" + std::to_string(j) + "(";
    std::vector<std::string> pool, flags;
    for (unsigned a = 0; a < mc.args; ++a) {
      std::string v = fresh();
      s += (a ? ", " : "") + v + ": i8";
      pool.push_back(v);
    }
    s += std::string(") -> ") + (mc.flag ? "(i8, i1)" : "i8") + " {\n";
    unsigned ops = 2 + rng() % 6;
    for (unsigned i = 0; i < ops; ++i) {
      size_t before = s.size();
      step(s, "  ", j, pool, flags);
      nestedCall |= s.find("sea.call", before) != std::string::npos;
    }
    if (mc.flag && flags.empty()) {
      std::string c = fresh();
      s += "  " + c + " = sea.icmp ult, " + pick(pool) + ", " + pick(pool) +
           " : i8\n";
      flags.push_back(c);
    }
    s += "  sea.return " + pool.back();
    if (mc.flag)
      s += ", " + pick(flags) + " : i8, i1\n";
    else
      s += " : i8\n";
    s += "}\n";
    macros.push_back(mc);
    return s;
  }

  std::string program() {
    unsigned m = macros.size();
    std::string s = "sea.program @p {\n";
    std::vector<std::string> pool, flags;
    for (unsigned i = 0; i < 3; ++i) {
      std::string v = fresh();
      s += "  " + v + " = sea.nondet \"x\" [" + std::to_string(i) + "] : i8\n";
      pool.push_back(v);
    }
    auto print = [&](const std::string &ind, const std::string &v) {
      s += ind + "sea.print \"r\" " + v + " : i8\n";
    };
    unsigned calls = 1 + rng() % 3;
    for (unsigned i = 0; i < calls; ++i) {
      call(s, "  ", m, pool, flags);
      print("  ", pool.back());
    }
    // a sea.box.all over 1..4 indices: a macro on the index
    std::string n = fresh(), all = fresh();
    s +=
        "  " + n + " = sea.const " + std::to_string(1 + rng() % 4) + " : i64\n";
    s += "  " + all + " = sea.box.all (%t) = (0) to (" + n + ") {\n";
    {
      std::string t8 = fresh();
      s += "    " + t8 + " = sea.trunc %t : i64 to i8\n";
      std::vector<std::string> bpool = pool, bflags;
      bpool.push_back(t8);
      call(s, "    ", m, bpool, bflags);
      std::string c = fresh(), k = konst(s, "    ");
      s +=
          "    " + c + " = sea.icmp ne, " + bpool.back() + ", " + k + " : i8\n";
      s += "    sea.yield " + c + "\n  }\n";
    }
    s += "  sea.print \"all\" " + all + " : i1\n";
    // a sea.box.set over 1..4 cells of an i8 memory: a one-result macro on
    // the index (a box.set body takes ops with one result), then a load
    std::vector<unsigned> single;
    for (unsigned k = 0; k < m; ++k)
      if (!macros[k].flag)
        single.push_back(k);
    if (!single.empty()) {
      boxSet = true;
      const std::string mty = "!sea.mem<!sea.addr<8>, i8>";
      std::string z = fresh(), m0 = fresh(), seg = fresh(), cnt = fresh(),
                  m1 = fresh(), ld = fresh();
      s += "  " + z + " = sea.const 0 : i8\n";
      s += "  " + m0 + " = sea.mem.const " + z + " : " + mty + "\n";
      s += "  " + seg +
           " = sea.segment \"s\" base 8 : i8 size 8 : i8 align 1 "
           "kind \"stack\" : !sea.addr<8>\n";
      s += "  " + cnt + " = sea.const " + std::to_string(1 + rng() % 4) +
           " : i64\n";
      s += "  " + m1 + " = sea.box.set " + m0 + "[" + seg + "] (%t) = 0 to " +
           cnt + " {\n";
      std::string t8 = fresh();
      s += "    " + t8 + " = sea.trunc %t : i64 to i8\n";
      unsigned k = single[rng() % single.size()];
      std::string r = fresh();
      s += "    " + r + " = sea.call @f" + std::to_string(k) + "(";
      std::string types;
      for (unsigned a = 0; a < macros[k].args; ++a) {
        s += (a ? ", " : "") + (a == 0 ? t8 : pick(pool));
        types += a ? ", i8" : "i8";
      }
      s += ") : (" + types + ") -> i8\n";
      s += "    sea.yield " + r + " : i8\n  } inplace : " + mty + "\n";
      s += "  " + ld + " = sea.load " + m1 + "[" + seg + "] : " + mty +
           " -> i8\n";
      print("  ", ld);
    }
    // a CFG loop: the same call, once per iteration
    std::string trips = fresh(), zero = fresh();
    s += "  " + trips + " = sea.const " + std::to_string(1 + rng() % 3) +
         " : i8\n";
    s += "  " + zero + " = sea.const 0 : i8\n";
    s += "  sea.br ^head(" + zero + ", " + pool.back() + " : i8, i8)\n";
    s += "^head(%i: i8, %acc: i8):\n";
    std::string lt = fresh();
    s += "  " + lt + " = sea.icmp ult, %i, " + trips + " : i8\n";
    s += "  sea.cond_br " + lt + ", ^body, ^done\n^body:\n";
    {
      std::vector<std::string> lpool = pool, lflags;
      lpool.push_back("%i");
      lpool.push_back("%acc");
      call(s, "  ", m, lpool, lflags);
      print("  ", lpool.back());
      std::string one = fresh(), i1 = fresh();
      s += "  " + one + " = sea.const 1 : i8\n";
      s += "  " + i1 + " = sea.add %i, " + one + " : i8\n";
      s += "  sea.br ^head(" + i1 + ", " + lpool.back() + " : i8, i8)\n";
    }
    s += "^done:\n";
    print("  ", "%acc");
    pool.push_back("%acc");
    if (!flags.empty() && coin(3))
      s += "  sea.assume " + pick(flags) + "\n";
    std::string c = fresh(), k = konst(s, "  ");
    s += "  " + c + " = sea.icmp " + (coin(2) ? "ult" : "ne") + ", " +
         pick(pool) + ", " + k + " : i8\n";
    s += "  sea.assert " + c + "\n  sea.halt\n}\n";
    return s;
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
  llvm::cl::ParseCommandLineOptions(argc, argv, "sea.call random oracle\n");
  MLIRContext ctx;
  ctx.loadDialect<sea::SeaDialect>();
  ctx.printOpOnDiagnostic(true);
  const unsigned kInputs = 8;
  unsigned ran = 0, runs = 0, assertFailed = 0, blocked = 0, halted = 0,
           nested = 0, inlined = 0, boxSets = 0;
  for (unsigned seed = 0; seed < programs; ++seed) {
    if (!only.empty() && !llvm::is_contained(only, seed))
      continue;
    ++ran;
    Gen gen(seed);
    std::string text = gen.module();
    nested += gen.nestedCall;
    boxSets += gen.boxSet;
    OwningOpRef<ModuleOp> orig = parseSourceString<ModuleOp>(text, &ctx);
    CHECK(orig && succeeded(verify(*orig)),
          "seed " << seed << ": the generated module does not verify\n"
                  << text);
    if (!orig)
      continue;
    OwningOpRef<ModuleOp> inl = parseSourceString<ModuleOp>(text, &ctx);
    FailureOr<uint64_t> n = sea::inlineCalls(*inl);
    CHECK(succeeded(n) && succeeded(verify(*inl)) &&
              !sea::findCallOp(programOf(*inl)),
          "seed " << seed << ": inlineCalls failed / call left\n"
                  << text);
    if (failed(n))
      continue;
    inlined += *n;
    for (unsigned in = 0; in < kInputs; ++in) {
      uint64_t s = seed * 1000 + in;
      Run a = run(programOf(*orig), s), b = run(programOf(*inl), s);
      ++runs;
      CHECK(a == b, "seed " << seed << " input " << in
                            << ": calls vs inlined differ\n--- calls\n"
                            << show(a) << "--- inlined\n"
                            << show(b) << text);
      CHECK(a.status != "error" && a.status != "step-limit",
            "seed " << seed << " input " << in << ": " << show(a) << text);
      assertFailed += a.status == "assert-failed";
      blocked += a.status == "assume-blocked";
      halted += a.status == "halted";
    }
  }
  llvm::outs() << "programs: " << ran << " (a macro calling another " << nested
               << ")\nbox-sets: " << boxSets << "\ncalls-inlined: " << inlined
               << "\nruns: " << runs << "\nhalted: " << halted
               << "\nassert-failed: " << assertFailed
               << "\nassume-blocked: " << blocked << "\n";
  if (only.empty())
    CHECK(assertFailed > 0 && blocked > 0 && halted > 0 && nested > 0 &&
              boxSets > 0,
          "coverage of the outcomes, of nested calls and of box.set calls");
  llvm::outs() << "failures: " << failures << "\n";
  return failures ? 1 : 0;
}
