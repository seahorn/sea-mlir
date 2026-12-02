// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- LcssaTest.cpp - sea-lcssa on random CFGs -----------------*- C++ -*-===//
//
// Plain-main driver (no gtest). Random sea.program CFGs (fixed seed; 2-12
// blocks, br / cond_br / halt on nondet conditions, unreachable blocks
// allowed, reducible and irreducible), with values: every reachable block
// defines one i32 from a value of a block that strictly dominates it, and
// prints one value of a block that dominates it (itself included); some
// blocks also branch with a dominating value as a block argument. On a
// reducible CFG every loop head has a counter argument (0 on entry, + 1
// on a feedback edge) and a branch in a loop tests its head's counter
// against a constant in 1..5, so runs go around loops; elsewhere branches
// read nondet conditions. Every reachable block also reads an i32 nondet
// and prints it, reads a cell of a sea.mem.nondet and of a sea.memhavoc
// of it (memory sites in loops get contexts too) and prints them, and half of
// the branches in a loop also read a nondet bit (the counter test and the bit),
// so a run reads sites in loops, in many contexts, and its path depends on
// them. For each program, sea::formLcssa must:
//   - leave a verified program;
//   - leave loop-closed form, by a check independent of the pass: every
//     use in a reachable block B of a value defined in block D lies in
//     every WTO component that contains D;
//   - not change what the program does: the interpreter, on the same
//     inputs (several assignments of the conditions; a step limit, since a
//     loop whose conditions do not change runs until it), gives the same
//     status and the same print lines before and after;
//   - be deterministic: two runs on two parses print the same program.
// Then, on reducible CFGs, the differential test of the unroller and the
// interpreter's contexts (Unroll.md, "Nondet in a loop and replay"): the
// original program runs on random inputs, one value per (site, context)
// with the contexts the interpreter tracks by the WTO; for each run that
// halts, sea::unrollProgram (bound 2..6, by program) must leave a verified
// loop-free program that, given exactly the values the original run read, each
// for its (site, context) and nothing else (a missing one stops the run), reads
// the same (site, context, value) sequence, prints the same and halts: so every
// site copy sea-unroll made on the path has the context the interpreter gave
// the site. A run that executes a head more than the bound in one context
// (counter limits are 1..5) must instead reach a cut: blocked after a prefix of
// the original's reads (nondet and cell reads each); such runs must occur. Runs
// that go around a loop must occur, and so must reads of one site in several
// contexts. Programs that the passes change must occur. Prints `failures: N`.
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
#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/raw_ostream.h"

#include <functional>
#include <optional>
#include <random>
#include <set>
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

/// Hooks of the program text: the extra block arguments of a block
/// (`, %ctr3: i32`), its condition ops (defining `%c<k>`), the ops before
/// its terminator, and the extra operands of its successor i
/// (`%x : i32`). Empty hooks give the skeleton's form.
struct Hooks {
  std::function<std::string(unsigned)> args = [](unsigned) {
    return std::string();
  };
  std::function<std::string(unsigned)> cond = [](unsigned k) {
    return "  %c" + std::to_string(k) + " = sea.nondet \"c\" [" +
           std::to_string(100 + k) + "] : i1\n";
  };
  std::function<std::string(unsigned)> tail = [](unsigned) {
    return std::string();
  };
  std::function<std::pair<std::string, std::string>(unsigned, unsigned)> extra =
      [](unsigned, unsigned) { return std::pair<std::string, std::string>(); };
};

/// The program text; the skeleton (no values) computes dominance and the
/// WTO.
std::string text(const Cfg &g, llvm::function_ref<std::string(unsigned)> body,
                 llvm::function_ref<std::string(unsigned, unsigned)> arg,
                 const Hooks &h = Hooks()) {
  std::string s = "!mem = !sea.mem<!sea.addr<64>, i8>\nsea.program @p {\n";
  for (unsigned k = 0; k < g.n; ++k) {
    if (k) {
      std::string args =
          (g.hasArg[k] ? "%a" + std::to_string(k) + ": i32" : "");
      std::string more = h.args(k);
      if (!args.empty() && !more.empty())
        args += ", ";
      args += more;
      s += "^b" + std::to_string(k) + (args.empty() ? "" : "(" + args + ")") +
           ":\n";
    }
    s += body(k);
    s += h.tail(k);
    auto dest = [&](unsigned i) {
      unsigned t = g.succ[k][i];
      std::string d = "^b" + std::to_string(t);
      std::string vals, types;
      if (g.hasArg[t]) {
        vals = arg(k, i);
        types = "i32";
      }
      auto [ev, et] = h.extra(k, i);
      if (!ev.empty()) {
        vals += (vals.empty() ? "" : ", ") + ev;
        types += (types.empty() ? "" : ", ") + et;
      }
      if (!vals.empty())
        d += "(" + vals + " : " + types + ")";
      return d;
    };
    if (g.succ[k].empty())
      s += "  sea.halt\n";
    else if (g.succ[k].size() == 1)
      s += "  sea.br " + dest(0) + "\n";
    else
      s += h.cond(k) + "  sea.cond_br %c" + std::to_string(k) + ", " + dest(0) +
           ", " + dest(1) + "\n";
  }
  return s + "}\n";
}

struct Run {
  std::string status;
  std::vector<std::string> prints;
  /// the nondet reads, `<site>@<ctx>=<value>`, and the memory cells read,
  /// `m<site>@<ctx>@<addr>=<value>`, in order (not compared by ==)
  std::vector<std::string> reads;
  bool operator==(const Run &o) const {
    return status == o.status && prints == o.prints;
  }
};

Run run(sea::ProgramOp p, sea::NondetSource &src) {
  sea::RunOptions o;
  o.maxSteps = 400;
  sea::RunResult r = sea::interpret(p, src, o);
  Run out;
  out.status = sea::stringifyRunStatus(r.status).str();
  for (const sea::PrintRecord &pr : r.prints)
    out.prints.push_back(pr.text);
  for (const sea::NondetRead &rd : r.reads)
    out.reads.push_back(std::to_string(rd.site) + "@" + sea::ctxText(rd.ctx) +
                        "=" + llvm::toString(rd.value, 10, /*Signed=*/false));
  for (const sea::CellRead &cr : r.cellReads)
    out.reads.push_back("m" + std::to_string(sea::memSiteOf(cr.siteOp)) + "@" +
                        sea::ctxText(cr.ctx) + "@" +
                        llvm::toString(cr.addr, 10, /*Signed=*/false) + "=" +
                        llvm::toString(cr.value, 10, /*Signed=*/false));
  return out;
}

Run run(sea::ProgramOp p, unsigned inputs, unsigned n) {
  sea::InputSource src(sea::InputSource::Missing::Zero);
  for (unsigned k = 0; k < n; ++k)
    src.set(100 + k, std::to_string((inputs >> k) & 1));
  return run(p, src);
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
  unsigned programs = 0, changed = 0, joins = 0, exitArgs = 0, unrolled = 0,
           iterated = 0, contexts = 0, cutRuns = 0;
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
        s += "  %n" + ks + " = sea.nondet \"n\" [" + std::to_string(200 + k) +
             "] : i32\n  sea.print \"n" + ks + "\" %n" + ks + " : i32\n";
        // memory sites: an initial memory and a havoc of one cell of it,
        // each read and printed (a memory site in a loop has a context)
        std::string a = std::to_string(rng() % 4);
        s += "  %m" + ks + " = sea.mem.nondet \"m\" [" +
             std::to_string(400 + k) + "] : !mem\n  %ai" + ks +
             " = sea.const " + a + " : i64\n  %ad" + ks +
             " = sea.addr.from_int %ai" + ks + " : i64 to !sea.addr<64>\n  %x" +
             ks + " = sea.load %m" + ks + "[%ad" + ks +
             "] : !mem -> i8\n  sea.print \"x" + ks + "\" %x" + ks +
             " : i8\n  %l" + ks + " = sea.const 1 : i64\n  %h" + ks +
             " = sea.memhavoc %m" + ks + "[%ad" + ks + "], %l" + ks + " [" +
             std::to_string(500 + k) + "] inplace : !mem\n  %y" + ks +
             " = sea.load %h" + ks + "[%ad" + ks +
             "] : !mem -> i8\n  sea.print \"y" + ks + "\" %y" + ks + " : i8\n";
      }
      return s;
    };
    auto arg = [&](unsigned k, unsigned) { return pick(avail(k, false)); };
    // loops that iterate: on a reducible CFG every head gets a counter
    // argument (0 on entry edges, + 1 on feedback edges), and a branch in
    // a loop tests its innermost head's counter against a constant in
    // 1..5, so runs take feedback edges a few times and leave
    Hooks hooks;
    bool counters = !swto.isIrreducible() && swto.numComponents();
    std::vector<unsigned> limit(g.n);
    std::vector<bool> withBit(g.n);
    for (unsigned k = 0; k < g.n; ++k) {
      limit[k] = 1 + rng() % 5;
      withBit[k] = rng() % 2;
    }
    auto headOf = [&](unsigned k) -> std::optional<unsigned> {
      if (!swto.contains(blocks[k]))
        return std::nullopt;
      std::optional<unsigned> c = swto.componentOf(blocks[k]);
      if (!c)
        return std::nullopt;
      Block *h = swto.head(*c);
      for (unsigned d = 0; d < g.n; ++d)
        if (blocks[d] == h)
          return d;
      return std::nullopt;
    };
    if (counters) {
      hooks.args = [&](unsigned k) {
        return swto.contains(blocks[k]) && swto.isHead(blocks[k])
                   ? "%ctr" + std::to_string(k) + ": i32"
                   : std::string();
      };
      hooks.cond = [&, base = hooks.cond](unsigned k) {
        std::optional<unsigned> h = headOf(k);
        if (!h)
          return base(k);
        std::string ks = std::to_string(k);
        std::string cmp = "  %t" + ks + " = sea.const " +
                          std::to_string(limit[k]) + " : i32\n  %" +
                          (withBit[k] ? "u" : "c") + ks +
                          " = sea.icmp ult, %ctr" + std::to_string(*h) +
                          ", %t" + ks + " : i32\n";
        if (!withBit[k])
          return cmp;
        // the counter test and a nondet bit of the iteration
        return cmp + "  %r" + ks + " = sea.nondet \"r\" [" +
               std::to_string(300 + k) + "] : i1\n  %c" + ks + " = sea.and %u" +
               ks + ", %r" + ks + " : i1\n";
      };
      hooks.tail = [&](unsigned k) {
        std::string s;
        if (k == 0)
          s += "  %z0 = sea.const 0 : i32\n  %one0 = sea.const 1 : i32\n";
        if (!swto.contains(blocks[k]))
          return s;
        for (unsigned i = 0; i < g.succ[k].size(); ++i) {
          Block *t = blocks[g.succ[k][i]];
          if (swto.isFeedback(blocks[k], t))
            s += "  %inc" + std::to_string(k) + "_" + std::to_string(i) +
                 " = sea.add %ctr" + std::to_string(g.succ[k][i]) +
                 ", %one0 : i32\n";
        }
        return s;
      };
      hooks.extra = [&](unsigned k, unsigned i) {
        unsigned tk = g.succ[k][i];
        Block *t = blocks[tk];
        if (!swto.contains(t) || !swto.isHead(t))
          return std::pair<std::string, std::string>();
        std::string v = "%z0";
        if (!swto.contains(blocks[k]))
          v = "%k0"; // an unreachable source: any value
        else if (swto.isFeedback(blocks[k], t))
          v = "%inc" + std::to_string(k) + "_" + std::to_string(i);
        return std::pair<std::string, std::string>(v, "i32");
      };
    }
    std::string src = text(g, body, arg, hooks);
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
    // the differential test: the original on random inputs, then the
    // unrolled program on exactly the values it read, by (site, context)
    for (unsigned in = 0; in < std::min(nInputs, 8u); ++in) {
      OwningOpRef<ModuleOp> fm = parseSourceString<ModuleOp>(src, &ctx);
      sea::ProgramOp fp = *fm->getOps<sea::ProgramOp>().begin();
      sea::InputSource random(sea::InputSource::Missing::Random, t * 16 + in);
      Run orig = run(fp, random);
      if (orig.status != "halted")
        continue;
      sea::InputSource given(sea::InputSource::Missing::Error);
      std::set<std::string> sitesInCtx;
      // the run executes some head more than 6 times in a context (every
      // reachable block reads a site, so the reads show it): the unrolled
      // program reaches a cut there
      bool beyond = false;
      // bounds 2..6: runs past the bound (counter limits are 1..5) are
      // common, and so are runs within it
      const unsigned bound = 2 + t % 5;
      for (const std::string &rd : orig.reads) {
        StringRef k(rd);
        auto [key, value] = k.split('=');
        bool cell = key.consume_front("m");
        auto [site, rest] = key.split('@');
        auto [c, addr] = rest.split('@');
        uint64_t sn = 0;
        (void)site.getAsInteger(10, sn);
        if (cell)
          given.setCell(sn, addr.str(), value.str(), c == "[]" ? "" : c.str());
        else
          given.set(sn, c == "[]" ? "" : c.str(), value.str());
        if (c != "[]" && !sitesInCtx.insert(site.str()).second)
          ++contexts; // a site read again, in another context
        SmallVector<int64_t, 4> es;
        (void)sea::parseCtxText(c, es);
        beyond |= llvm::any_of(es, [&](int64_t e) { return e >= bound; });
      }
      std::string fctxt = "\n" + src;
      if (failed(sea::formLcssa(fp)))
        continue; // checked above
      FailureOr<sea::UnrollCounts> u = sea::unrollProgram(fp, bound);
      CHECK(succeeded(u), "unrollProgram failed" << fctxt);
      if (failed(u))
        continue;
      if (u->loops)
        ++unrolled;
      // the run went around a loop: some block printed twice
      std::set<std::string> seen;
      if (llvm::any_of(orig.prints, [&](const std::string &p) {
            return !seen.insert(p.substr(0, p.find(' '))).second;
          }))
        ++iterated;
      CHECK(succeeded(verify(*fm)),
            "verifier after unroll" << fctxt << printed(*fm));
      CHECK(sea::Wto(fp.getBody()).numComponents() == 0,
            "a loop after unroll" << fctxt);
      Run unr = run(fp, given);
      if (beyond) {
        // the cut: blocked, after a prefix of the original run
        ++cutRuns;
        // nondet reads and cell reads are kept apart: each a prefix
        auto part = [](const std::vector<std::string> &rs, bool cells) {
          std::vector<std::string> out;
          for (const std::string &r : rs)
            if ((r[0] == 'm') == cells)
              out.push_back(r);
          return out;
        };
        auto prefix = [](const std::vector<std::string> &a,
                         const std::vector<std::string> &b) {
          return a.size() <= b.size() &&
                 std::equal(a.begin(), a.end(), b.begin());
        };
        CHECK(unr.status == "assume-blocked" &&
                  unr.reads.size() < orig.reads.size() &&
                  prefix(part(unr.reads, false), part(orig.reads, false)) &&
                  prefix(part(unr.reads, true), part(orig.reads, true)),
              "a run beyond the bound does not end at a cut after a prefix "
              "of the original, inputs "
                  << in << ": original " << llvm::join(orig.reads, " ")
                  << "; unrolled " << llvm::join(unr.reads, " ") << " ("
                  << unr.status << ")" << fctxt << printed(*fm));
        continue;
      }
      CHECK(unr == orig,
            "unrolled run differs, inputs " << in << fctxt << printed(*fm));
      CHECK(unr.reads == orig.reads,
            "unrolled run reads other (site, context) pairs, inputs "
                << in << ": original " << llvm::join(orig.reads, " ")
                << "; unrolled " << llvm::join(unr.reads, " ") << " ("
                << unr.status << ")" << fctxt << printed(*fm));
    }
  }
  CHECK(changed > 200, "too few programs changed");
  CHECK(joins > 20, "too few join arguments");
  CHECK(unrolled > 200, "too few programs unrolled");
  CHECK(iterated > 100, "too few unrolled runs that iterate a loop");
  CHECK(contexts > 100, "too few sites read in several contexts");
  CHECK(cutRuns > 100, "too few runs past the bound (cut runs)");
  llvm::outs() << "programs: " << programs << "\nchanged: " << changed
               << "\nexit-args: " << exitArgs << "\njoin-args: " << joins
               << "\nunrolled: " << unrolled << "\niterated: " << iterated
               << "\ncontexts: " << contexts << "\ncut-runs: " << cutRuns
               << "\nfailures: " << failures << "\n";
  return failures != 0;
}
