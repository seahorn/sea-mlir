// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- LcssaTest.cpp - sea-lcssa on random CFGs -----------------*- C++ -*-===//
//
// Plain-main driver (no gtest). Random sea.program CFGs (fixed seed; 2-12
// blocks, br / cond_br / halt on nondet conditions, unreachable blocks
// allowed, reducible and irreducible), with values: every reachable block
// defines one i32 from a value of a block that strictly dominates it, and
// prints one value of a block that dominates it (itself included); some
// blocks also branch with a dominating value as a block argument. For each
// program, sea::formLcssa must:
//   - leave a verified program;
//   - leave loop-closed form, by a check independent of the pass: every
//     use in a reachable block B of a value defined in block D lies in
//     every WTO component that contains D;
//   - not change what the program does: the interpreter, on the same
//     inputs (several assignments of the conditions; a step limit, since a
//     loop whose conditions do not change runs until it), gives the same
//     status and the same print lines before and after;
//   - be deterministic: two runs on two parses print the same program.
// Then, on reducible CFGs, with the conditions replaced by constants (the
// interpreter does not look up a site in a context yet), for each such
// program that halts: sea::unrollProgram (bound 6) must leave a verified
// loop-free program that runs as the original (a run that halts executes
// each head fewer than 6 times here: its conditions do not change, so a
// loop either exits on its first pass or never). Programs that the passes
// change must occur. Prints `failures: N`.
//
//===----------------------------------------------------------------------===//

#include "sea/Transforms/Lcssa.h"
#include "sea/Analysis/Wto.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Interp/Interpreter.h"
#include "sea/Transforms/Unroll.h"

#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/Dominance.h"
#include "mlir/IR/MLIRContext.h"
#include "mlir/IR/Verifier.h"
#include "mlir/Parser/Parser.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/Support/raw_ostream.h"

#include <random>
#include <string>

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

/// The CFG: per block, its successors (0: halt, 1: br, 2: cond_br).
struct Cfg {
  unsigned n;
  std::vector<std::vector<unsigned>> succ;
  /// blocks with an i32 argument (every edge into one passes a value)
  std::vector<bool> hasArg;
};

Cfg randomCfg(std::mt19937 &rng) {
  Cfg g;
  g.n = 2 + rng() % 11;
  g.succ.resize(g.n);
  g.hasArg.assign(g.n, false);
  for (unsigned k = 0; k < g.n; ++k) {
    auto target = [&] { return 1 + rng() % (g.n - 1); };
    unsigned kind = rng() % 8; // halt 1/8, br 3/8, cond_br 4/8
    if (k == 0 && kind == 0)
      kind = 1;
    if (kind == 0)
      continue;
    g.succ[k].push_back(target());
    if (kind >= 4)
      g.succ[k].push_back(target());
  }
  for (unsigned k = 1; k < g.n; ++k)
    g.hasArg[k] = rng() % 3 == 0;
  return g;
}

/// The skeleton (CFG only; block arguments get a constant) to compute
/// dominance on.
std::string text(const Cfg &g, llvm::function_ref<std::string(unsigned)> body,
                 llvm::function_ref<std::string(unsigned, unsigned)> arg) {
  std::string s = "sea.program @p {\n";
  for (unsigned k = 0; k < g.n; ++k) {
    if (k)
      s += "^b" + std::to_string(k) +
           (g.hasArg[k] ? "(%a" + std::to_string(k) + ": i32)" : "") + ":\n";
    s += body(k);
    auto dest = [&](unsigned i) {
      unsigned t = g.succ[k][i];
      std::string d = "^b" + std::to_string(t);
      if (g.hasArg[t])
        d += "(" + arg(k, i) + " : i32)";
      return d;
    };
    if (g.succ[k].empty())
      s += "  sea.halt\n";
    else if (g.succ[k].size() == 1)
      s += "  sea.br " + dest(0) + "\n";
    else
      s += "  %c" + std::to_string(k) + " = sea.nondet \"c\" [" +
           std::to_string(100 + k) + "] : i1\n  sea.cond_br %c" +
           std::to_string(k) + ", " + dest(0) + ", " + dest(1) + "\n";
  }
  return s + "}\n";
}

struct Run {
  std::string status;
  std::vector<std::string> prints;
  bool operator==(const Run &o) const {
    return status == o.status && prints == o.prints;
  }
};

Run run(sea::ProgramOp p, unsigned inputs, unsigned n) {
  sea::InputSource src(sea::InputSource::Missing::Zero);
  for (unsigned k = 0; k < n; ++k)
    src.set(100 + k, std::to_string((inputs >> k) & 1));
  sea::RunOptions o;
  o.maxSteps = 400;
  sea::RunResult r = sea::interpret(p, src, o);
  Run out;
  out.status = sea::stringifyRunStatus(r.status).str();
  for (const sea::PrintRecord &pr : r.prints)
    out.prints.push_back(pr.text);
  return out;
}

std::string printed(ModuleOp m) {
  std::string s;
  llvm::raw_string_ostream os(s);
  m.print(os);
  return s;
}

/// Loop-closed form, checked without the pass's own checkLcssa.
bool loopClosed(sea::ProgramOp p, std::string &why) {
  Region &r = p.getBody();
  sea::Wto wto(r);
  auto ok = [&](Value v, Block *def) {
    for (OpOperand &use : v.getUses()) {
      Block *b = r.findAncestorOpInRegion(*use.getOwner())->getBlock();
      if (!wto.contains(b))
        continue;
      for (unsigned c = 0; c < wto.numComponents(); ++c)
        if (wto.componentContains(c, def) && !wto.componentContains(c, b)) {
          why = "use outside the component of its definition";
          return false;
        }
    }
    return true;
  };
  for (Block &b : r) {
    if (!wto.contains(&b))
      continue;
    for (BlockArgument a : b.getArguments())
      if (!ok(a, &b))
        return false;
    for (Operation &op : b)
      for (Value v : op.getResults())
        if (!ok(v, &b))
          return false;
  }
  return true;
}

} // namespace

int main() {
  MLIRContext ctx;
  ctx.loadDialect<sea::SeaDialect>();
  std::mt19937 rng(20261202);
  unsigned programs = 0, changed = 0, joins = 0, exitArgs = 0, unrolled = 0;
  for (unsigned t = 0; t < 2000; ++t) {
    Cfg g = randomCfg(rng);
    // dominance on the skeleton
    std::string skel = text(
        g, [](unsigned) { return std::string(); },
        [](unsigned, unsigned) { return std::string("%k0"); });
    skel.insert(skel.find("{\n") + 2, "  %k0 = sea.const 7 : i32\n");
    OwningOpRef<ModuleOp> sm = parseSourceString<ModuleOp>(skel, &ctx);
    if (!sm) {
      llvm::errs() << "FAIL: parse skeleton\n" << skel;
      return 1;
    }
    sea::ProgramOp sp = *sm->getOps<sea::ProgramOp>().begin();
    std::vector<Block *> blocks;
    for (Block &b : sp.getBody())
      blocks.push_back(&b);
    DominanceInfo dom(sp);
    sea::Wto swto(sp.getBody());
    // the values a block may use: %k0, and %v<d> (and %a<d>) of each
    // reachable block d that dominates it (strictly for the definition)
    auto avail = [&](unsigned k, bool strict) {
      std::vector<std::string> vals{"%k0"};
      if (!swto.contains(blocks[k]))
        return vals;
      for (unsigned d = 0; d < g.n; ++d) {
        if (!swto.contains(blocks[d]))
          continue;
        bool dominates = strict ? dom.properlyDominates(blocks[d], blocks[k])
                                : dom.dominates(blocks[d], blocks[k]);
        if (!dominates && !(strict == false && d == k))
          continue;
        if (d != 0)
          vals.push_back("%v" + std::to_string(d));
        if (g.hasArg[d])
          vals.push_back("%a" + std::to_string(d));
      }
      return vals;
    };
    auto pick = [&](const std::vector<std::string> &v) {
      return v[rng() % v.size()];
    };
    auto body = [&](unsigned k) {
      std::string s;
      if (k == 0)
        s += "  %k0 = sea.const 7 : i32\n";
      std::string ks = std::to_string(k);
      if (k != 0 && swto.contains(blocks[k])) {
        std::vector<std::string> before = avail(k, true);
        if (g.hasArg[k])
          before.push_back("%a" + ks);
        s += "  %v" + ks + " = sea.add " + pick(before) + ", %k0 : i32\n";
        s +=
            "  sea.print \"p" + ks + "\" " + pick(avail(k, false)) + " : i32\n";
      }
      return s;
    };
    auto arg = [&](unsigned k, unsigned) { return pick(avail(k, false)); };
    std::string src = text(g, body, arg);
    OwningOpRef<ModuleOp> m = parseSourceString<ModuleOp>(src, &ctx);
    if (!m) {
      llvm::errs() << "FAIL: parse\n" << src;
      return 1;
    }
    ++programs;
    sea::ProgramOp p = *m->getOps<sea::ProgramOp>().begin();
    std::string ctxt = "\n" + src;
    unsigned nInputs = 1u << std::min(g.n, 4u);
    std::vector<Run> before;
    for (unsigned in = 0; in < nInputs; ++in)
      before.push_back(run(p, in * 2654435761u >> 4, g.n));

    FailureOr<sea::LcssaCounts> r = sea::formLcssa(p);
    CHECK(succeeded(r), "formLcssa failed" << ctxt);
    if (failed(r))
      continue;
    CHECK(succeeded(verify(*m)), "verifier" << ctxt << printed(*m));
    std::string why;
    CHECK(loopClosed(p, why), why << ctxt << printed(*m));
    for (unsigned in = 0; in < nInputs; ++in)
      CHECK(run(p, in * 2654435761u >> 4, g.n) == before[in],
            "run differs, inputs " << in << ctxt << printed(*m));
    if (r->values)
      ++changed;
    joins += r->joinArgs;
    exitArgs += r->exitArgs;

    OwningOpRef<ModuleOp> again = parseSourceString<ModuleOp>(src, &ctx);
    sea::ProgramOp p2 = *again->getOps<sea::ProgramOp>().begin();
    (void)sea::formLcssa(p2);
    CHECK(printed(*again) == printed(*m), "determinism" << ctxt);

    if (sea::Wto(p.getBody()).isIrreducible())
      continue;
    // the interpreter does not look up a site in a context yet (Unroll.md
    // step 4): the conditions become constants, one program per input
    for (unsigned in = 0; in < std::min(nInputs, 4u); ++in) {
      unsigned bits = in * 2654435761u >> 4;
      std::string fixed = src;
      for (unsigned k = 0; k < g.n; ++k) {
        std::string nd = "sea.nondet \"c\" [" + std::to_string(100 + k) + "]";
        size_t at = fixed.find(nd);
        if (at != std::string::npos)
          fixed.replace(at, nd.size(),
                        "sea.const " + std::to_string((bits >> k) & 1));
      }
      OwningOpRef<ModuleOp> fm = parseSourceString<ModuleOp>(fixed, &ctx);
      if (!fm) {
        llvm::errs() << "FAIL: parse\n" << fixed;
        return 1;
      }
      sea::ProgramOp fp = *fm->getOps<sea::ProgramOp>().begin();
      Run orig = run(fp, 0, 0);
      if (orig.status != "halted")
        continue;
      std::string fctxt = "\n" + fixed;
      if (failed(sea::formLcssa(fp)))
        continue; // checked above
      FailureOr<sea::UnrollCounts> u = sea::unrollProgram(fp, 6);
      CHECK(succeeded(u), "unrollProgram failed" << fctxt);
      if (failed(u))
        continue;
      if (u->loops)
        ++unrolled;
      CHECK(succeeded(verify(*fm)),
            "verifier after unroll" << fctxt << printed(*fm));
      CHECK(sea::Wto(fp.getBody()).numComponents() == 0,
            "a loop after unroll" << fctxt);
      CHECK(run(fp, 0, 0) == orig,
            "unrolled run differs" << fctxt << printed(*fm));
    }
  }
  CHECK(changed > 200, "too few programs changed");
  CHECK(joins > 20, "too few join arguments");
  CHECK(unrolled > 200, "too few programs unrolled");
  llvm::outs() << "programs: " << programs << "\nchanged: " << changed
               << "\nexit-args: " << exitArgs << "\njoin-args: " << joins
               << "\nunrolled: " << unrolled << "\nfailures: " << failures
               << "\n";
  return failures != 0;
}
