// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- PrintWto.cpp - print the WTO of each program -------------*- C++ -*-===//
//
// sea-print-wto: for each sea.program, in module order, the weak
// topological order of its CFG (sea/Analysis/Wto.h) on stderr, in
// Bourdoncle's notation, as `key: value` lines (stderr, like upstream's
// analysis printers: the module stays alone on stdout):
//
//   wto.program: <name>
//   wto.names: block-ids | printed
//   wto: <element> ...           a block, or `(<head> <element> ...)`
//   wto.cfg: reducible | irreducible block=<b> edge=<u>-><b>
//   wto.loop-info: match         reducible CFGs: heads, depths and
//                                innermost loops equal CFGLoopInfo's
//   wto.unreachable: <n>         only if some block is not reachable
//
// With `edges=true`, also one line per CFG edge of a reachable block (WTO
// order of the source, then successor order), what it does to the
// components, each named by its head (Wto::edge):
//
//   wto.edge: <u>-><v> [feedback=<h>] [exits=<h>,...] [entries=<h>,...]
//
// exits innermost first, entries outermost first.
//
// Block names: the first entry of each block's sea.block_ids
// (kBlockIdsAttr; a merged block's entries are in path order, so the first
// is where edges enter it) if every reachable block has one and they are
// distinct; otherwise MLIR's printed name (^bbN, by region order), with a
// warning if some but not all blocks have ids (wto.block-ids-partial) or two
// blocks share one (wto.block-ids-duplicate).
//
// An irreducible CFG is reported, not refused: the WTO is still printed;
// block= names a block of the offending cycle, the target of the first edge
// that enters a component other than at its head.
//
// Contract.
//   Accepts: any module; programs are read, not changed.
//   Checks: on a reducible CFG, the WTO agrees with mlir::CFGLoopInfo; a
//     disagreement is sea-print-wto.postcondition (a bug in the WTO).
//
//===----------------------------------------------------------------------===//

#include "PassUtils.h"
#include "sea/Analysis/Wto.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Support/Diag.h"
#include "sea/Transforms/Passes.h"

#include "mlir/IR/AsmState.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/Pass/Pass.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Support/raw_ostream.h"

using namespace mlir;

namespace sea {
namespace {

class PrintWtoPass : public PassWrapper<PrintWtoPass, OperationPass<ModuleOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(PrintWtoPass)

  PrintWtoPass() = default;
  PrintWtoPass(const PrintWtoPass &other) : PassWrapper(other) {}

  StringRef getArgument() const final { return "sea-print-wto"; }
  StringRef getDescription() const final {
    return "Print the weak topological order of each program's CFG";
  }

  void runOnOperation() override;

  Option<bool> edges{*this, "edges",
                     llvm::cl::desc("also print each edge's feedback / exits "
                                    "/ entries"),
                     llvm::cl::init(false)};
};

/// The first id of each reachable block, if every one has an id and they
/// are distinct; empty otherwise (warning if the ids are partial or shared).
static llvm::DenseMap<Block *, std::string> blockIdNames(const Wto &wto) {
  llvm::DenseMap<Block *, std::string> names;
  llvm::StringSet<> seen;
  unsigned with = 0;
  bool duplicate = false;
  for (Block *b : wto.order()) {
    ArrayAttr ids = blockIdsOf(b);
    if (!ids || ids.empty())
      continue;
    ++with;
    auto first = dyn_cast<StringAttr>(ids[0]);
    std::string id = first ? first.getValue().str() : std::string();
    if (id.empty() || !seen.insert(id).second)
      duplicate = true;
    names[b] = id;
  }
  if (with == 0)
    return {};
  if (with != wto.order().size()) {
    diag::warn("wto.block-ids-partial",
               "sea-print-wto: some blocks have sea.block_ids and some do "
               "not; printed block names used");
    return {};
  }
  if (duplicate) {
    diag::warn("wto.block-ids-duplicate",
               "sea-print-wto: a first sea.block_ids entry is empty, not a "
               "string, or shared by two blocks; printed block names used");
    return {};
  }
  return names;
}

void PrintWtoPass::runOnOperation() {
  llvm::raw_ostream &os = llvm::errs();
  for (ProgramOp program : getOperation().getOps<ProgramOp>()) {
    Region &region = program.getBody();
    os << "wto.program: " << program.getSymName() << "\n";
    assert(!region.empty() && "a sea.program has an entry block");
    Wto wto(region);
    llvm::DenseMap<Block *, std::string> ids = blockIdNames(wto);
    AsmState state(program);
    auto name = [&](Block *b) -> std::string {
      if (!ids.empty())
        return ids.lookup(b);
      std::string s;
      llvm::raw_string_ostream bs(s);
      b->printAsOperand(bs, state);
      return s;
    };
    os << "wto.names: " << (ids.empty() ? "printed" : "block-ids") << "\n";
    os << "wto: " << wto.str(name) << "\n";
    if (auto e = wto.irreducibleEdge()) {
      os << "wto.cfg: irreducible block=" << name(e->second)
         << " edge=" << name(e->first) << "->" << name(e->second) << "\n";
    } else {
      os << "wto.cfg: reducible\n";
      std::string diff = checkAgainstLoopInfo(wto, region, name);
      if (!diff.empty()) {
        (void)postconditionFailed("sea-print-wto",
                                  "the WTO differs from CFGLoopInfo: " + diff,
                                  program);
        return signalPassFailure();
      }
      os << "wto.loop-info: match\n";
    }
    if (edges)
      for (Block *u : wto.order())
        for (Block *v : u->getSuccessors()) {
          WtoEdge e = wto.edge(u, v);
          os << "wto.edge: " << name(u) << "->" << name(v);
          if (e.feedback)
            os << " feedback=" << name(wto.head(*e.feedback));
          auto list = [&](StringRef key, ArrayRef<unsigned> comps) {
            if (comps.empty())
              return;
            os << " " << key << "=";
            llvm::interleave(
                comps, os, [&](unsigned c) { os << name(wto.head(c)); }, ",");
          };
          list("exits", e.exits);
          list("entries", e.entries);
          os << "\n";
        }
    if (unsigned n = region.getBlocks().size() - wto.order().size())
      os << "wto.unreachable: " << n << "\n";
  }
  os.flush();
}

} // namespace

std::unique_ptr<Pass> createPrintWtoPass() {
  return std::make_unique<PrintWtoPass>();
}

} // namespace sea
