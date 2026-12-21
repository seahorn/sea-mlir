// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- FuzzMap.cpp - the ids of a fuzzed program --------------------------===//
//
// FuzzMap::of (include/sea/Interp/FuzzMap.h; docs/design/FuzzGuidance.md,
// section 3). Contract: the map of a verified sea.program; the lists in
// the orders the header states. Postcondition (fuzz-map.postcondition, a
// bug of the map): every listed block ends in a terminator the map knows,
// whose successors are listed, and every region of an op in a listed block
// is a listed sea.loop body or a skipped region (box bodies, inv / post).
//
//===----------------------------------------------------------------------===//

#include "sea/Interp/FuzzMap.h"

#include "sea/Analysis/Wto.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Dialect/Sea/Uf.h"

#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/Support/raw_ostream.h"

using namespace mlir;

namespace sea {

/// The comparison a condition is, through `sea.xor` with true (`negated`:
/// an odd number of them); null if it is none.
static Operation *conditionCmp(Value cond, bool &negated) {
  negated = false;
  for (unsigned depth = 0; depth < 8; ++depth) {
    Operation *def = cond.getDefiningOp();
    if (!def)
      return nullptr;
    if (isa<ICmpOp, AddrCmpOp>(def))
      return def;
    auto x = dyn_cast<XorOp>(def);
    if (!x || !x.getType().isInteger(1))
      return nullptr;
    auto isTrue = [](Value v) {
      auto c = v.getDefiningOp<ConstOp>();
      auto attr = c ? dyn_cast<IntegerAttr>(c.getValue()) : IntegerAttr();
      return attr && attr.getValue().isOne();
    };
    if (isTrue(x.getRhs()))
      cond = x.getLhs();
    else if (isTrue(x.getLhs()))
      cond = x.getRhs();
    else
      return nullptr;
    negated = !negated;
  }
  return nullptr;
}

/// The width of a comparison operand: an integer's, an address's.
static unsigned cmpWidth(Type t) {
  if (auto a = dyn_cast<AddrType>(t))
    return a.getWidth();
  return cast<IntegerType>(t).getWidth();
}

/// "<op name> at <loc>", for the postcondition's messages.
static std::string where(Operation *op) {
  std::string s;
  llvm::raw_string_ostream os(s);
  os << op->getName() << " at " << op->getLoc();
  return s;
}

FailureOr<FuzzMap> FuzzMap::of(ProgramOp program, std::string &error) {
  FuzzMap m;
  auto fail = [&](const std::string &what, bool unknownOp = true) {
    error =
        "fuzz-map.postcondition: @" + program.getSymName().str() + ": " + what;
    if (unknownOp)
      error += " (a bug of the fuzz map: an op it does not know yet)";
    return failure();
  };

  // blocks
  for (mlir::Block *b : cfgBlocks(program)) {
    Operation *loop = nullptr;
    if (auto l = dyn_cast<LoopOp>(b->getParentOp()))
      loop = l;
    m.blockIndex[b] = m.blocks.size();
    m.blocks.push_back({b, loop});
  }
  if (m.blocks.empty())
    return fail("the program has no block", false);

  // edges: the entry, then per block its terminator's transfers
  auto addEdge = [&](int64_t from, mlir::Block *to) -> LogicalResult {
    auto id = m.blockId(to);
    if (!id)
      return failure();
    if (m.edgeIndex.try_emplace({from, *id}, m.edges.size()).second)
      m.edges.push_back({from, *id});
    return success();
  };
  (void)addEdge(-1, m.blocks.front().block);
  for (auto [i, entry] : llvm::enumerate(m.blocks)) {
    mlir::Block *b = entry.block;
    if (b->empty())
      return fail("block " + std::to_string(i) + " is empty");
    Operation *t = &b->back();
    // every region of an op in the block: a listed loop body or skipped
    for (Operation &op : *b)
      for (Region &r : op.getRegions()) {
        if (r.empty())
          continue;
        auto loop = dyn_cast<LoopOp>(op);
        bool skipped =
            isa<BoxAllOp, BoxSetOp>(op) || (loop && &r != &loop.getBody());
        bool listed =
            loop && &r == &loop.getBody() && m.blockId(&r.front()).has_value();
        if (!skipped && !listed)
          return fail("a region of " + where(&op) +
                      " is neither a sea.loop body nor a skipped region");
      }
    // every successor is listed
    for (mlir::Block *s : t->getSuccessors())
      if (!m.blockId(s))
        return fail("a successor of " + where(t) + " is not listed");
    SmallVector<mlir::Block *, 2> targets;
    if (auto br = dyn_cast<BrOp>(t)) {
      targets.push_back(br.getDest());
    } else if (auto cbr = dyn_cast<CondBrOp>(t)) {
      targets.push_back(cbr.getTrueDest());
      targets.push_back(cbr.getFalseDest());
    } else if (auto loop = dyn_cast<LoopOp>(t)) {
      targets.push_back(&loop.getHead());
    } else if (auto next = dyn_cast<LoopNextOp>(t)) {
      targets.push_back(&cast<LoopOp>(next->getParentOp()).getHead());
    } else if (auto exit = dyn_cast<LoopExitOp>(t)) {
      auto loop = cast<LoopOp>(exit->getParentOp());
      uint64_t j = exit.getExit();
      if (j >= loop.getExits().size())
        return fail(where(t) + " names exit " + std::to_string(j) +
                        " of a loop with " +
                        std::to_string(loop.getExits().size()),
                    false);
      targets.push_back(loop.getExits()[j]);
    } else if (!isa<HaltOp, UnreachableOp>(t)) {
      return fail("block " + std::to_string(i) + " ends in " + where(t) +
                  ", which is no terminator the map knows");
    }
    for (mlir::Block *to : targets)
      if (failed(addEdge(int64_t(i), to)))
        return fail("a target of " + where(t) + " is not listed");
  }

  // comparisons, in walk order
  program.walk([&](Operation *op) {
    if (!isa<ICmpOp, AddrCmpOp>(op))
      return;
    Cmp c;
    c.op = op;
    if (auto i = dyn_cast<ICmpOp>(op))
      c.pred = i.getPredicate();
    else
      c.pred = cast<AddrCmpOp>(op).getPredicate();
    c.width = cmpWidth(op->getOperand(0).getType());
    m.cmpIndex[op] = m.cmps.size();
    m.cmps.push_back(c);
  });
  // roles: a branch condition, then (overriding it) an assume condition
  program.walk([&](CondBrOp br) {
    bool neg;
    if (Operation *c = conditionCmp(br.getCondition(), neg)) {
      Cmp &st = m.cmps[m.cmpIndex.lookup(c)];
      if (st.role == CmpRole::Value)
        st.role = CmpRole::Branch;
    }
  });

  // gates
  for (Operation *op : blockingOpsOf(program)) {
    Gate g;
    g.op = op;
    if (auto a = dyn_cast<AssumeOp>(op)) {
      g.assume = true;
      g.axiom = bool(axiomInstanceOf(op));
      g.beforeAssertFalse = isAssumeBeforeAssertFalse(op);
      if (Operation *c = conditionCmp(a.getCond(), g.negated)) {
        g.cmp = m.cmpIndex.lookup(c);
        m.cmps[*g.cmp].role = CmpRole::Assume;
      }
    }
    m.gateIndex[op] = m.gates.size();
    m.gates.push_back(g);
  }

  // input sites
  ProgramFacts facts = programFactsOf(program);
  for (InputSite &s : inputSitesOf(program)) {
    Site site;
    if (auto n = dyn_cast<NondetSiteOpInterface>(s.op))
      if (ArrayAttr ctx = n.getCtxAttr()) {
        SmallVector<int64_t, 4> e = ctxEntries(ctx);
        site.staticCtx.assign(e.begin(), e.end());
      }
    // the listed block the site runs in
    Operation *op = s.op;
    std::optional<unsigned> id;
    while (op && !(id = m.blockId(op->getBlock())))
      op = op->getParentOp();
    if (id) {
      const Block &b = m.blocks[*id];
      site.dynamicCtx = b.loop || (facts.wto && facts.wto->contains(b.block) &&
                                   facts.wto->depth(b.block) > 0);
    }
    site.site = std::move(s);
    m.sites.push_back(std::move(site));
  }
  return m;
}

std::optional<unsigned> FuzzMap::blockId(mlir::Block *block) const {
  auto it = blockIndex.find(block);
  if (it == blockIndex.end())
    return std::nullopt;
  return it->second;
}

std::optional<unsigned> FuzzMap::edgeId(int64_t from, unsigned to) const {
  auto it = edgeIndex.find({from, to});
  if (it == edgeIndex.end())
    return std::nullopt;
  return it->second;
}

std::optional<unsigned> FuzzMap::gateId(Operation *op) const {
  auto it = gateIndex.find(op);
  if (it == gateIndex.end())
    return std::nullopt;
  return it->second;
}

std::optional<unsigned> FuzzMap::cmpId(Operation *op) const {
  auto it = cmpIndex.find(op);
  if (it == cmpIndex.end())
    return std::nullopt;
  return it->second;
}

} // namespace sea
