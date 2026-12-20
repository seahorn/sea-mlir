// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- FuzzMapTest.cpp - the fuzz program map -------------------*- C++ -*-===//
//
// Plain-main driver (no gtest): `sea-fuzz-map-test <file.mlir> [--runs=N]`.
// For each program of the file, prints its FuzzMap (include/sea/Interp/
// FuzzMap.h) one entry per line, naming ops by their `loc("<name>")` (a
// block by its terminator's), so a test pins the ids:
//
//   program: @<p> blocks=<n> edges=<n> gates=<n> cmps=<n> sites=<n>
//   block: <id> <terminator name> loop=<the sea.loop op's name | ->
//   edge: <id> <from> <to>
//   gate: <id> <name> assume=<0|1> axiom=<0|1> before-assert-false=<0|1>
//         cmp=<id | -> negated=<0|1>
//   cmp: <id> <name> pred=<p> width=<w> role=<assume|branch|value>
//   site: <id> <name> site=<n> memory=<0|1> ctx=<static ctx | -> dynamic=<0|1>
//
// Then checks the map against N interpreter runs on random inputs (fixed
// seeds; default 64): every block entry is an edge of the map between
// listed blocks, every assume passed and every gate that blocks a run is a
// gate, every comparison the run evaluates is a comparison, and a site
// read in a non-empty context without a static one is dynamicCtx, and the
// other way round. Also the static shape: block ids are positions,
// Block::loop is the sea.loop of the body region, edge 0 is (-1, 0), no
// (from, to) pair twice, edges grouped by `from` in id order, gates in
// blockingOpsOf order. Prints `checked:` per program and `failures: N`.
//
//===----------------------------------------------------------------------===//

#include "sea/Interp/FuzzMap.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Interp/Interpreter.h"

#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/MLIRContext.h"
#include "mlir/Parser/Parser.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/raw_ostream.h"

#include <set>
#include <string>
#include <utility>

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

std::string nameOf(Operation *op) {
  if (!op)
    return "-";
  if (auto n = dyn_cast<NameLoc>(op->getLoc()))
    return n.getName().str();
  return "?";
}

void print(const sea::FuzzMap &m, sea::ProgramOp p) {
  llvm::outs() << "program: @" << p.getSymName()
               << " blocks=" << m.blocks.size() << " edges=" << m.edges.size()
               << " gates=" << m.gates.size() << " cmps=" << m.cmps.size()
               << " sites=" << m.sites.size() << "\n";
  for (auto [i, b] : llvm::enumerate(m.blocks))
    llvm::outs() << "block: " << i << " " << nameOf(&b.block->back())
                 << " loop=" << (b.loop ? nameOf(b.loop) : "-") << "\n";
  for (auto [i, e] : llvm::enumerate(m.edges))
    llvm::outs() << "edge: " << i << " " << e.from << " " << e.to << "\n";
  for (auto [i, g] : llvm::enumerate(m.gates))
    llvm::outs() << "gate: " << i << " " << nameOf(g.op)
                 << " assume=" << g.assume << " axiom=" << g.axiom
                 << " before-assert-false=" << g.beforeAssertFalse
                 << " cmp=" << (g.cmp ? std::to_string(*g.cmp) : "-")
                 << " negated=" << g.negated << "\n";
  for (auto [i, c] : llvm::enumerate(m.cmps))
    llvm::outs() << "cmp: " << i << " " << nameOf(c.op)
                 << " pred=" << sea::stringifyICmpPredicate(c.pred)
                 << " width=" << c.width
                 << " role=" << sea::stringifyCmpRole(c.role) << "\n";
  for (auto [i, s] : llvm::enumerate(m.sites))
    llvm::outs() << "site: " << i << " " << nameOf(s.site.op)
                 << " site=" << s.site.site << " memory=" << s.site.memory
                 << " ctx="
                 << (s.staticCtx.empty() ? "-" : sea::ctxText(s.staticCtx))
                 << " dynamic=" << s.dynamicCtx << "\n";
}

void checkShape(const sea::FuzzMap &m, sea::ProgramOp p) {
  std::string at = "@" + p.getSymName().str();
  auto cfg = sea::cfgBlocks(p);
  CHECK(cfg.size() == m.blocks.size(), at << ": blocks = cfgBlocks");
  for (auto [i, b] : llvm::enumerate(m.blocks)) {
    CHECK(i < cfg.size() && cfg[i] == b.block, at << ": block " << i);
    CHECK(m.blockId(b.block) == std::optional<unsigned>(i),
          at << ": blockId " << i);
    Operation *parent = b.block->getParentOp();
    CHECK(b.loop == (isa<sea::LoopOp>(parent) ? parent : nullptr),
          at << ": the loop of block " << i);
  }
  CHECK(!m.edges.empty() && m.edges[0].from == -1 && m.edges[0].to == 0,
        at << ": edge 0 is the entry");
  std::set<std::pair<int64_t, unsigned>> pairs;
  int64_t lastFrom = -1;
  for (auto [i, e] : llvm::enumerate(m.edges)) {
    CHECK(pairs.insert({e.from, e.to}).second,
          at << ": edge " << i << " listed twice");
    CHECK(e.from >= lastFrom, at << ": edge " << i << " out of block order");
    lastFrom = e.from;
    CHECK(e.to < m.blocks.size(), at << ": edge " << i << " target");
    CHECK(m.edgeId(e.from, e.to) == std::optional<unsigned>(i),
          at << ": edgeId " << i);
  }
  std::vector<Operation *> blockers = sea::blockingOpsOf(p);
  CHECK(blockers.size() == m.gates.size(), at << ": gates = blockingOpsOf");
  for (auto [i, g] : llvm::enumerate(m.gates)) {
    CHECK(i < blockers.size() && blockers[i] == g.op, at << ": gate " << i);
    CHECK(m.gateId(g.op) == std::optional<unsigned>(i), at << ": gateId");
    CHECK(!g.cmp || m.cmps[*g.cmp].role == sea::CmpRole::Assume,
          at << ": gate " << i << "'s comparison has role assume");
  }
  for (auto [i, c] : llvm::enumerate(m.cmps))
    CHECK(m.cmpId(c.op) == std::optional<unsigned>(i), at << ": cmpId " << i);
}

/// Random runs: what the interpreter does is in the map.
void checkRuns(const sea::FuzzMap &m, sea::ProgramOp p, unsigned runs) {
  std::string at = "@" + p.getSymName().str();
  llvm::DenseMap<Operation *, const sea::FuzzMap::Site *> siteOf;
  for (const sea::FuzzMap::Site &s : m.sites)
    siteOf[s.site.op] = &s;
  uint64_t transitions = 0, reads = 0, cmps = 0, assumes = 0;
  llvm::DenseSet<unsigned> edgesTaken;
  sea::RunOptions opts;
  opts.maxSteps = 10000;
  opts.prints = false;
  opts.onBlock = [&](Block *from, Block *to) {
    ++transitions;
    std::optional<unsigned> t = m.blockId(to);
    CHECK(t, at << ": a run entered an unlisted block");
    std::optional<unsigned> f;
    if (from) {
      f = m.blockId(from);
      CHECK(f, at << ": a run left an unlisted block");
    }
    if (!t || (from && !f))
      return;
    std::optional<unsigned> e = m.edgeId(f ? int64_t(*f) : -1, *t);
    CHECK(e, at << ": a run took the unlisted edge " << (f ? int64_t(*f) : -1)
                << " -> " << *t);
    if (e)
      edgesTaken.insert(*e);
  };
  opts.onAssume = [&](sea::AssumeOp a) {
    ++assumes;
    std::optional<unsigned> g = m.gateId(a);
    CHECK(g && m.gates[*g].assume, at << ": a passed assume is a gate");
  };
  opts.onCmp = [&](Operation &op, sea::ICmpPredicate pred, const llvm::APInt &,
                   const llvm::APInt &) {
    ++cmps;
    std::optional<unsigned> c = m.cmpId(&op);
    CHECK(c && m.cmps[*c].pred == pred,
          at << ": an evaluated comparison is listed with its predicate");
  };
  for (unsigned k = 0; k < runs; ++k) {
    sea::InputSource src(sea::InputSource::Missing::Random, 1000 + k);
    sea::RunResult r = sea::interpret(p, src, opts);
    if (r.status == sea::RunStatus::AssumeBlocked)
      CHECK(r.at && m.gateId(r.at), at << ": a blocking op is a gate");
    for (const sea::NondetRead &rd : r.reads) {
      ++reads;
      const sea::FuzzMap::Site *s = siteOf.lookup(rd.op);
      CHECK(s, at << ": a read site is listed");
      if (!s)
        continue;
      bool runCtx = !rd.ctx.empty() && s->staticCtx.empty();
      CHECK(runCtx == s->dynamicCtx,
            at << ": site " << s->site.site << " read in context "
               << sea::ctxText(rd.ctx) << ", dynamic=" << s->dynamicCtx);
    }
  }
  llvm::outs() << "checked: @" << p.getSymName() << " runs=" << runs
               << " edges-taken=" << edgesTaken.size() << " assumes=" << assumes
               << " cmps=" << cmps << " reads=" << reads << "\n";
}

} // namespace

int main(int argc, char **argv) {
  llvm::cl::opt<std::string> file(llvm::cl::Positional, llvm::cl::Required,
                                  llvm::cl::desc("<file.mlir>"));
  llvm::cl::opt<unsigned> runs(
      "runs", llvm::cl::init(64),
      llvm::cl::desc("interpreter runs per program (default 64)"));
  llvm::cl::ParseCommandLineOptions(argc, argv, "fuzz program map test\n");
  MLIRContext ctx;
  ctx.loadDialect<sea::SeaDialect>();
  OwningOpRef<ModuleOp> module = parseSourceFile<ModuleOp>(file, &ctx);
  if (!module) {
    llvm::errs() << "cannot parse " << file << "\n";
    return 2;
  }
  for (sea::ProgramOp p : module->getOps<sea::ProgramOp>()) {
    std::string error;
    FailureOr<sea::FuzzMap> m = sea::FuzzMap::of(p, error);
    if (failed(m)) {
      llvm::outs() << "error: " << error << "\n";
      ++failures;
      continue;
    }
    print(*m, p);
    checkShape(*m, p);
    checkRuns(*m, p, runs);
  }
  llvm::outs() << "failures: " << failures << "\n";
  return failures ? 1 : 0;
}
