// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- LiftLoops.cpp - CFG loop -> sea.loop -------------------------------===//
//
// sea-lift-loops (docs/design/PureLoops.md, section 2, "Lifting CFG
// loops"): the inverse of sea-inline-loops. Every loop of a program, a
// component of the weak topological order of its region (sea/Analysis/
// Wto.h), becomes a sea.loop. For a component C with head h in region R:
//   - a new block P (the preheader) with h's argument types takes every
//     edge into h from outside C, and ends with
//     `sea.loop iter(P's arguments) ins(...) exits [...]`;
//   - C's blocks move into the loop's region, h first (its entry block),
//     the others in region order; the state is h's arguments, and the
//     values C uses that are defined outside it are the inputs (`ins`,
//     new arguments of h after the state), except constants, which are
//     cloned into h (rematerialized);
//   - a feedback edge u -> h becomes `sea.loop.next`, an exit edge to a
//     block s outside C `sea.loop.exit j` with exit successor j = s (exits
//     numbered in WTO order of their first edge). A `sea.br` (always a
//     feedback edge) is replaced in place; another terminator's edge (cond_br,
//     a nested sea.loop's exit) goes through a new block of the body that takes
//     the edge's values and does the next / exit;
//   - an exit edge that passes a memory input of C goes to a new block W
//     of R instead, which branches to s with that input itself (the body
//     must not consume a memory input: the sea.loop verifier); the body
//     passes only the values it defines;
//     A `continue` of an outer loop that passes the outer state memory,
//     which the inner loop only reads, takes this path. (A block of C never
//     ends in an enclosing loop's next / exit, nor in a `sea.br` that leaves
//     C: such a block has one successor, outside C, so it lies on no cycle
//     of C. Both are internal errors.)
// Components are lifted outermost first; the pass then lifts the
// components of each new region, by that region's WTO (the same blocks:
// removing the feedback edges of C leaves the inner components as they
// were). New blocks get block ids derived from the block they come from
// (`<id>.p<k>` for P, `.e<k>` for an edge block of the body, `.w<k>` for
// W); a program with no ids gets position ids first (as sea-unroll does),
// so heads keep their ids and sea-unroll(sea-inline-loops(lift(P))) names
// cuts and copies as sea-unroll(P).
//
// Meaning. A context of the interpreter for a CFG loop comes from the WTO
// edge rule (Unroll.md): entering a component appends 0, a feedback edge
// increments the last index, an exit edge drops one index per component
// left. For the sea.loop: entering pushes 0 (the edge into P changes
// nothing, P is outside every component of the remaining CFG),
// `loop.next` increments, every `loop.exit` pops one index; an edge that
// leaves k loops is k nested exits, through the one-op blocks, and
// `continue` of an outer loop is an inner exit followed by the outer next;
// the exit of a sea.loop in the program's region also takes the WTO edge
// rule of P -> s (entering a head that stays a CFG head appends 0). So
// every (site, context) is the same, and the body reads the same values:
// its inputs are the values it read before (they dominate h, so P), its
// state the head's arguments. Memory: the state's versions are passed as
// before (each consumed once); a memory input is read in place, as in the
// CFG loop.
//
// Refusals. Each loop that is not lifted stays a CFG loop and gets one
// warning `lift.<reason>`: a loop is lifted only with its whole nest (all
// or none per outermost component), so no CFG cycle is inside a sea.loop
// (the verifier) and no sea.loop inside a CFG loop comes from this pass.
// The reasons, checked on the input's WTO before anything changes:
//   irreducible     the program's CFG is irreducible (every loop stays);
//   allocation      an op that creates or names an object (sea.alloca,
//                   malloc, ptr.nondet, global, segment) in the loop;
//   site-context    a site op in the loop already has a ctx;
//   seaimp          a seaimp op in the loop (run sea-lower-seaimp first);
//   not-lcssa       a value defined in the loop is used outside it in a
//                   reachable block (run sea-lcssa first);
//   memory-linearity  a memory input is consumed in the loop or by an op
//                   from which the loop is reached without a feedback edge
//                   (not the current version at entry; also a version that
//                   is both state and input), an exit or feedback edge
//                   passes one version twice, or a version passed by an
//                   exit or feedback edge was consumed earlier on a path
//                   of the same iteration, or a version an `inplace`
//                   update consumes has another consumer on a path of the
//                   iteration, through forwarded block arguments too, an
//                   edge into an inner head counting as an in-place update
//                   when the inner loop updates that argument in place
//                   and as a forward to the arguments its exit edges pass
//                   it unchanged to, and an inner loop's exit edge that
//                   passes a value of the loop as a forwarding branch (the
//                   sea.loop verifier's rules, on the CFG);
//   dead-code       an unreachable block uses a value defined in the loop
//                   (sea-lcssa leaves those uses) or branches into the
//                   loop at a block other than its head: the moved blocks
//                   would be referenced from outside their region;
//   terminator      a block of the loop ends in a terminator other than
//                   br, cond_br, sea.loop, loop.next, loop.exit (none is
//                   known; kept so that a new terminator is refused);
//   nest            another loop of its nest was refused.
// sea.halt and sea.unreachable end blocks without successors, which are
// never in a component: they stay exit blocks.
//
// Contract.
//   Accepts: any verified sea.program; meant for sea form after
//     sea-lower-seaimp and sea-lcssa (docs/design/PureLoops.md, D4).
//   Produces: every loop not refused is a sea.loop (nested ones in the
//     region of the enclosing one); refused loops stay CFG loops with
//     their nests; the program verifies. Checked
//     (sea-lift-loops.postcondition): the program verifies, the CFG loops
//     left are exactly the refused ones, and the number of sea.loop ops
//     made is the number of loops accepted. The WTO is cross-checked
//     against CFGLoopInfo first (same error kind).
//   Errors: none other.
//   Reports: the warnings above; the log event lift.loops (lifted=<n>
//     refused=<m>).
//
//===----------------------------------------------------------------------===//

#include "sea/Transforms/LiftLoops.h"
#include "PassUtils.h"
#include "sea/Analysis/Wto.h"
#include "sea/Support/Diag.h"
#include "sea/Support/Log.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/IR/Verifier.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SetVector.h"

#include <optional>

using namespace mlir;

namespace sea {

static log::Tag logLiftLoops("lift.loops", 2,
                             "sea-lift-loops: CFG loops lifted / refused");

namespace {

struct Refusal {
  std::string reason; // the kind's suffix; empty: none
  std::string detail;
  Operation *at = nullptr;
  explicit operator bool() const { return !reason.empty(); }
};

class Lifter {
public:
  explicit Lifter(ProgramOp program)
      : program(program), top(program.getBody()) {}

  FailureOr<LiftCounts> run();

private:
  ProgramOp program;
  Region &top;
  LiftCounts counts;
  /// heads of the components to lift (every level)
  llvm::DenseSet<Block *> accepted;
  std::optional<BlockIdNamer> namer;
  uint64_t made = 0;

  std::string headName(Block *h);
  Refusal refusal(const Wto &w, unsigned c);
  LogicalResult liftRegion(Region &r);
  FailureOr<LoopOp> liftOne(Region &r, const Wto &w, unsigned c);
  LogicalResult postcondition();
};

/// The block of `region` that holds `b` (b itself or an ancestor), or null.
Block *ancestorIn(Region &region, Block *b) {
  return b ? region.findAncestorBlockInRegion(*b) : nullptr;
}

bool isObjectOp(Operation *op) {
  return isa<AllocaOp, MallocOp, PtrNondetOp, GlobalOp, SegmentOp>(op);
}

} // namespace

std::string Lifter::headName(Block *h) {
  if (ArrayAttr ids = blockIdsOf(h); ids && !ids.empty())
    if (auto s = dyn_cast<StringAttr>(ids[0]))
      return s.str();
  unsigned pos = 0;
  for (Block &b : top) {
    if (&b == h)
      break;
    ++pos;
  }
  return "#" + std::to_string(pos);
}

Refusal Lifter::refusal(const Wto &w, unsigned c) {
  Block *h = w.head(c);
  auto inC = [&](Block *b) {
    return b && w.contains(b) && w.componentContains(c, b);
  };
  auto blockOf = [&](Operation *op) { return ancestorIn(top, op->getBlock()); };
  auto definedInC = [&](Value v) {
    return inC(ancestorIn(top, v.getParentBlock()));
  };
  SmallVector<Block *> blocks;
  for (Block *b : w.order())
    if (inC(b))
      blocks.push_back(b);

  // ops: objects, contexts, seaimp; terminators
  for (Block *b : blocks) {
    Refusal r;
    b->walk([&](Operation *op) {
      if (isObjectOp(op)) {
        r = {"allocation",
             "'" + op->getName().getStringRef().str() +
                 "' creates or names an object in the loop (not in a "
                 "sea.loop body: docs/design/PureLoops.md, D3)",
             op};
        return WalkResult::interrupt();
      }
      if (auto site = dyn_cast<NondetSiteOpInterface>(op))
        if (site.getCtxAttr()) {
          r = {"site-context",
               "a site in the loop already has a context (an unrolled copy)",
               op};
          return WalkResult::interrupt();
        }
      if (op->getDialect() && op->getDialect()->getNamespace() == "seaimp") {
        r = {"seaimp", "a seaimp op in the loop: run sea-lower-seaimp first",
             op};
        return WalkResult::interrupt();
      }
      return WalkResult::advance();
    });
    if (r)
      return r;
    Operation *t = b->getTerminator();
    if (!isa<BrOp, CondBrOp, LoopOp, LoopNextOp, LoopExitOp>(t))
      return {"terminator",
              "unexpected terminator '" + t->getName().getStringRef().str() +
                  "' in the loop",
              t};
  }

  // loop-closed form, dead code
  const char *deadWhy =
      "an unreachable block uses a value of the loop or branches into it "
      "other than at its head (remove unreachable blocks first, e.g. "
      "--canonicalize)";
  for (Block *b : blocks) {
    auto check = [&](Value v) -> Refusal {
      for (OpOperand &use : v.getUses()) {
        Block *ub = blockOf(use.getOwner());
        if (inC(ub))
          continue;
        if (!w.contains(ub))
          return {"dead-code", deadWhy, use.getOwner()};
        return {"not-lcssa",
                "a value defined in the loop is used outside it: run "
                "sea-lcssa first",
                use.getOwner()};
      }
      return {};
    };
    for (BlockArgument a : b->getArguments())
      if (Refusal r = check(a))
        return r;
    for (Operation &op : *b)
      for (Value v : op.getResults())
        if (Refusal r = check(v))
          return r;
    if (b != h)
      for (Block *p : b->getPredecessors())
        if (!inC(p))
          return {"dead-code", deadWhy, p->getTerminator()};
  }

  // memory. Reachability without feedback edges (the edges of one
  // iteration of every loop: a sea.loop body is acyclic)
  auto dagReaches = [&](ArrayRef<Block *> from, Block *to) {
    llvm::SmallPtrSet<Block *, 16> seen;
    SmallVector<Block *> work(from.begin(), from.end());
    while (!work.empty()) {
      Block *x = work.pop_back_val();
      if (!w.contains(x) || !seen.insert(x).second)
        continue;
      if (x == to)
        return true;
      for (Block *s : x->getSuccessors())
        if (w.contains(s) && !w.isFeedback(x, s))
          work.push_back(s);
    }
    return false;
  };
  // where a consumer's consumption starts: a branch on the edges that
  // carry the value (not a feedback edge, which ends the iteration), another
  // op in its block
  auto starts = [&](OpOperand &use) {
    SmallVector<Block *> out;
    Operation *o = use.getOwner();
    if (auto br = dyn_cast<BranchOpInterface>(o)) {
      Block *ob = o->getBlock();
      for (unsigned i = 0, e = o->getNumSuccessors(); i < e; ++i)
        if (llvm::is_contained(
                br.getSuccessorOperands(i).getForwardedOperands(), use.get()) &&
            !(w.contains(ob) && w.contains(o->getSuccessor(i)) &&
              w.isFeedback(ob, o->getSuccessor(i))))
          out.push_back(o->getSuccessor(i));
    } else {
      out.push_back(blockOf(o));
    }
    return out;
  };
  const char *memWhy = "";
  Operation *memAt = nullptr;
  auto memRefuse = [&](const char *why, Operation *at) {
    memWhy = why;
    memAt = at;
  };
  llvm::SetVector<Value> liveIns;
  for (Block *b : blocks)
    b->walk([&](Operation *op) {
      for (Value v : op->getOperands())
        if (!definedInC(v))
          liveIns.insert(v);
    });
  for (Value v : liveIns) {
    if (!isa<MemType>(v.getType()) || memAt)
      continue;
    for (OpOperand &use : v.getUses()) {
      if (!isMemConsumer(use))
        continue;
      Operation *o = use.getOwner();
      Block *ob = blockOf(o);
      if (!w.contains(ob))
        continue; // dead code
      if (inC(ob)) {
        // allowed only on edges that leave C (they go through a block
        // outside the body)
        bool inside = true;
        if (auto br = dyn_cast<BranchOpInterface>(o)) {
          inside = false;
          for (unsigned i = 0, e = o->getNumSuccessors(); i < e; ++i)
            inside |= inC(o->getSuccessor(i)) &&
                      llvm::is_contained(
                          br.getSuccessorOperands(i).getForwardedOperands(), v);
        }
        if (inside) {
          memRefuse("a memory input of the loop is consumed in it (an "
                    "update or a branch inside the loop)",
                    o);
          break;
        }
      } else if (dagReaches(starts(use), h)) {
        memRefuse("a memory input of the loop is consumed before the loop "
                  "is entered (not the current version at entry; also a "
                  "version that is both state and input)",
                  o);
        break;
      }
    }
  }
  // exit and feedback edges: the passed versions are the last ones
  for (Block *b : blocks) {
    if (memAt)
      break;
    Operation *t = b->getTerminator();
    auto br = dyn_cast<BranchOpInterface>(t);
    if (!br)
      continue; // a nested sea.loop passes nothing on its edges
    for (unsigned i = 0, e = t->getNumSuccessors(); i < e && !memAt; ++i) {
      Block *s = t->getSuccessor(i);
      if (s != h && inC(s))
        continue;
      llvm::SmallPtrSet<Value, 4> seenMem;
      for (Value v : br.getSuccessorOperands(i).getForwardedOperands()) {
        if (!isa<MemType>(v.getType()))
          continue;
        if (!seenMem.insert(v).second) {
          memRefuse("an exit or feedback edge passes one memory version "
                    "twice",
                    t);
          break;
        }
        // an input: on an exit, passed by a block outside the body; on the
        // feedback edge, consumed in the loop (refused above)
        if (!definedInC(v))
          continue;
        for (OpOperand &use : v.getUses()) {
          if (use.getOwner() == t || !isMemConsumer(use))
            continue;
          if (dagReaches(starts(use), b)) {
            memRefuse("an exit or feedback edge passes a memory version "
                      "that an earlier op of the iteration consumed",
                      t);
            break;
          }
        }
        if (memAt)
          break;
      }
    }
  }
  // in place (Memory.md), the verifier's rule on the body the loop
  // becomes: the blocks of C outside its inner loops (those become nested
  // sea.loops, whose bodies their own components check), one iteration
  // (no feedback edge), edges that stay in C. An edge into an inner head is
  // the nested loop's `iter`: it updates in place when a consumer of the
  // head's argument, or of an argument forwarded from it inside the inner
  // loop, does. An exit edge of an inner loop into a block of C that passes
  // a value of C is a forwarding branch of the body (lifted, it goes
  // through a `.w` block that passes the value on). An exit or feedback
  // edge of C passes its values to loop.exit / loop.next
  if (!memAt) {
    auto level = [&](Block *b) { return inC(b) && w.componentOf(b) == c; };
    auto innerHead = [&](Block *u, Block *v) -> std::optional<unsigned> {
      std::optional<unsigned> k = w.componentHeadedBy(v);
      if (!k || *k == c || !inC(v) || w.componentContains(*k, u))
        return std::nullopt;
      return k;
    };
    MemIteration it(
        [&](OpOperand &use) {
          Block *ob = use.getOwner()->getBlock();
          if (!inC(ob))
            return false;
          if (w.componentOf(ob) == c)
            return true;
          // an inner loop's exit edge into a block of C's own level
          auto br = dyn_cast<BranchOpInterface>(use.getOwner());
          if (!br)
            return false;
          std::optional<BlockArgument> a =
              br.getSuccessorBlockArgument(use.getOperandNumber());
          return a && level(a->getOwner());
        },
        [&](Block *b) { return w.position(b); },
        [&](Block *u, Block *v) {
          return inC(u) && inC(v) && !w.isFeedback(u, v);
        },
        [&](OpOperand &use) -> std::optional<MemIteration::Nested> {
          auto br = dyn_cast<BranchOpInterface>(use.getOwner());
          if (!br)
            return std::nullopt;
          std::optional<BlockArgument> a =
              br.getSuccessorBlockArgument(use.getOperandNumber());
          if (!a)
            return std::nullopt;
          std::optional<unsigned> k =
              innerHead(use.getOwner()->getBlock(), a->getOwner());
          if (!k)
            return std::nullopt;
          // the inner loop's blocks (its own inner loops included): an
          // in-place consumer of the head's argument or an alias; an exit
          // edge that passes one into a block of C's own level (lifted:
          // the inner loop.exit's operand, an argument of its exit block)
          MemIteration::Nested out;
          llvm::DenseSet<Value> seen;
          llvm::SmallPtrSet<Value, 4> passed;
          SmallVector<Value> work{*a};
          while (!work.empty()) {
            Value v = work.pop_back_val();
            if (!seen.insert(v).second)
              continue;
            for (OpOperand &u : v.getUses()) {
              Block *ub = blockOf(u.getOwner());
              if (!isMemConsumer(u) || !w.contains(ub) ||
                  !w.componentContains(*k, ub))
                continue;
              Operation *o = u.getOwner();
              if (auto ib = dyn_cast<BranchOpInterface>(o)) {
                std::optional<BlockArgument> t =
                    ib.getSuccessorBlockArgument(u.getOperandNumber());
                if (!t || !w.contains(t->getOwner()))
                  continue;
                if (w.componentContains(*k, t->getOwner()))
                  work.push_back(*t);
                else if (level(t->getOwner()) && passed.insert(*t).second)
                  out.passes.push_back(*t);
                continue;
              }
              if (!o->hasTrait<OpTrait::IsTerminator>() &&
                  o->hasAttr("inplace"))
                out.inPlace = true;
            }
          }
          return out;
        });
    SmallVector<Block *> lv;
    for (Block *b : blocks)
      if (level(b))
        lv.push_back(b);
    if (std::optional<MemIteration::Conflict> k = it.findInPlaceConflict(lv))
      memRefuse("a memory version that an `inplace` update consumes has "
                "another consumer on a path of the same iteration (also "
                "through block arguments a branch binds to it, and nested "
                "loops that update it in place)",
                k->later);
  }
  if (memAt)
    return {"memory-linearity", memWhy, memAt};
  return {};
}

FailureOr<LiftCounts> Lifter::run() {
  if (top.empty())
    return counts;
  Wto w(top);
  if (w.numComponents() == 0)
    return counts;
  if (w.isIrreducible()) {
    Block *at = w.irreducibleEdge()->second;
    diag::warn("lift.irreducible",
               "sea-lift-loops: the CFG is irreducible; its " +
                   std::to_string(w.numComponents()) + " loops stay CFG loops",
               at->empty() ? program.getLoc() : at->front().getLoc());
    counts.refused["irreducible"] += w.numComponents();
    return counts;
  }
  std::string mismatch =
      checkAgainstLoopInfo(w, top, [&](Block *b) { return headName(b); });
  if (!mismatch.empty())
    return (void)postconditionFailed(
               "sea-lift-loops",
               "the WTO differs from CFGLoopInfo: " + mismatch, program),
           failure();

  // per component, then per nest (outermost component)
  SmallVector<Refusal> why(w.numComponents());
  for (unsigned c = 0; c < w.numComponents(); ++c)
    why[c] = refusal(w, c);
  auto rootOf = [&](unsigned c) {
    while (w.component(c).parent)
      c = *w.component(c).parent;
    return c;
  };
  llvm::DenseSet<unsigned> badRoots;
  for (unsigned c = 0; c < w.numComponents(); ++c)
    if (why[c])
      badRoots.insert(rootOf(c));
  for (unsigned c = 0; c < w.numComponents(); ++c) {
    Block *h = w.head(c);
    Location hloc = h->empty() ? program.getLoc() : h->front().getLoc();
    if (!badRoots.contains(rootOf(c))) {
      accepted.insert(h);
      continue;
    }
    std::string head = headName(h);
    if (why[c]) {
      counts.refused[why[c].reason]++;
      diag::warn("lift." + why[c].reason,
                 "sea-lift-loops: the loop at head " + head +
                     " stays a CFG loop: " + why[c].detail,
                 why[c].at ? why[c].at->getLoc() : hloc);
    } else {
      counts.refused["nest"]++;
      diag::warn("lift.nest",
                 "sea-lift-loops: the loop at head " + head +
                     " stays a CFG loop: another loop of its nest is not "
                     "lifted",
                 hloc);
    }
  }
  if (accepted.empty())
    return counts;

  // names: position ids when the program has none (as sea-unroll)
  if (!llvm::any_of(top, [](Block &b) { return bool(blockIdsOf(&b)); })) {
    Builder bld(program.getContext());
    for (auto [i, b] : llvm::enumerate(top))
      b.getTerminator()->setAttr(kBlockIdsAttr,
                                 bld.getStrArrayAttr({std::to_string(i)}));
  }
  namer.emplace(program);
  if (failed(liftRegion(top)))
    return failure();
  counts.lifted = made;
  if (failed(postcondition()))
    return failure();
  return counts;
}

LogicalResult Lifter::liftRegion(Region &r) {
  SmallVector<LoopOp> mine;
  while (true) {
    Wto w(r);
    std::optional<unsigned> next;
    for (const WtoElement &e : w.elements())
      if (e.isComponent() && accepted.contains(w.head(e.getComponent()))) {
        next = e.getComponent();
        break;
      }
    if (!next)
      break;
    FailureOr<LoopOp> l = liftOne(r, w, *next);
    if (failed(l))
      return failure();
    mine.push_back(*l);
    ++made;
  }
  for (LoopOp l : mine)
    if (failed(liftRegion(l.getBody())))
      return failure();
  return success();
}

FailureOr<LoopOp> Lifter::liftOne(Region &r, const Wto &w, unsigned c) {
  MLIRContext *ctx = program.getContext();
  Block *h = w.head(c);
  auto inC = [&](Block *b) {
    return b && w.contains(b) && w.componentContains(c, b);
  };
  llvm::SmallPtrSet<Block *, 16> body; // C and the new edge blocks
  SmallVector<Block *> order;          // C in WTO order
  for (Block *b : w.order())
    if (inC(b)) {
      order.push_back(b);
      body.insert(b);
    }
  auto definedIn = [&](Value v) {
    return body.contains(ancestorIn(r, v.getParentBlock()));
  };
  OpBuilder bld(ctx);

  // the preheader
  auto *pre = new Block();
  r.getBlocks().insert(h->getIterator(), pre);
  for (BlockArgument a : h->getArguments())
    pre->addArgument(a.getType(), a.getLoc());
  for (BlockOperand &use : llvm::make_early_inc_range(h->getUses()))
    if (!body.contains(use.getOwner()->getBlock()))
      use.set(pre);

  SmallVector<Block *> exits;
  llvm::DenseMap<Block *, unsigned> exitIdx;
  auto exitOf = [&](Block *s) {
    auto [it, fresh] = exitIdx.try_emplace(s, exits.size());
    if (fresh)
      exits.push_back(s);
    return it->second;
  };
  Block *wAfter = pre; // W blocks follow the preheader, in creation order
  auto newW = [&]() {
    auto *wb = new Block();
    r.getBlocks().insert(std::next(wAfter->getIterator()), wb);
    wAfter = wb;
    return wb;
  };
  // W's arguments: the values `vals` defined in C (once each); `map` maps
  // them to the arguments; `inside` lists them
  auto bindInside = [&](Block *wb, ValueRange vals, Location loc,
                        IRMapping &map, SmallVectorImpl<Value> &inside) {
    for (Value v : vals)
      if (definedIn(v) && !map.contains(v)) {
        map.map(v, wb->addArgument(v.getType(), loc));
        inside.push_back(v);
      }
  };
  auto replaceBy = [&](Operation *t, Operation *n) {
    n->setDiscardableAttrs(t->getDiscardableAttrDictionary());
    t->erase();
  };
  auto setId = [&](Block *nb, Block *from, StringRef role) {
    BlockIdNamer::set(nb->getTerminator(), namer->derive(from, role));
  };

  for (Block *b : order) {
    Operation *t = b->getTerminator();
    Location loc = t->getLoc();
    // An enclosing loop's next / exit ends no block of C: such a block
    // came from a `sea.br` that left the enclosing component, so it has
    // one successor outside C and lies on no cycle of C.
    if (isa<LoopNextOp, LoopExitOp>(t))
      return (void)postconditionFailed(
                 "sea-lift-loops",
                 "a block of a loop ends in the next / exit of the "
                 "enclosing sea.loop",
                 t),
             failure();
    for (unsigned i = 0, e = t->getNumSuccessors(); i < e; ++i) {
      Block *s = t->getSuccessor(i);
      bool feedback = s == h;
      if (!feedback && inC(s))
        continue;
      auto br = dyn_cast<BranchOpInterface>(t);
      SmallVector<Value> ops;
      if (br)
        ops =
            llvm::to_vector(br.getSuccessorOperands(i).getForwardedOperands());
      bool memInput = llvm::any_of(ops, [&](Value v) {
        return isa<MemType>(v.getType()) && !definedIn(v);
      });
      Block *target = s;
      SmallVector<Value> pass = ops;
      Block *wb = nullptr;
      if (!feedback && memInput) {
        // exit through W, which passes the memory input itself
        wb = newW();
        IRMapping map;
        pass.clear();
        bindInside(wb, ops, loc, map, pass);
        bld.setInsertionPointToEnd(wb);
        SmallVector<Value> fwd;
        for (Value v : ops)
          fwd.push_back(map.lookupOrDefault(v));
        BrOp::create(bld, loc, fwd, s);
        target = wb;
      }
      auto makeEnd = [&](ValueRange vals) -> Operation * {
        if (feedback)
          return LoopNextOp::create(bld, loc, vals);
        return LoopExitOp::create(bld, loc, exitOf(target), vals);
      };
      if (isa<BrOp>(t)) {
        // a block of C that ends in `sea.br` lies on a cycle of C, so its
        // one edge is internal or the feedback edge
        if (!feedback)
          return (void)postconditionFailed("sea-lift-loops",
                                           "a `sea.br` in a loop leaves it", t),
                 failure();
        bld.setInsertionPoint(t);
        replaceBy(t, makeEnd(pass));
        break;
      }
      // through a new block of the body
      auto *eb = new Block();
      r.getBlocks().insert(std::next(b->getIterator()), eb);
      body.insert(eb);
      SmallVector<Value> args;
      if (br) {
        for (Value v : pass)
          args.push_back(eb->addArgument(v.getType(), loc));
        if (pass.size() != ops.size()) {
          SuccessorOperands so = br.getSuccessorOperands(i);
          so.erase(0, so.size());
          so.append(pass);
        }
      } else {
        for (Type ty : s->getArgumentTypes())
          args.push_back(eb->addArgument(ty, loc));
      }
      bld.setInsertionPointToEnd(eb);
      makeEnd(args);
      t->setSuccessor(eb, i);
      setId(eb, b, "e");
      if (wb)
        setId(wb, b, "w");
    }
  }

  // inputs: the values the body uses that it does not define
  llvm::SetVector<Value> liveIns;
  for (Block &b : r)
    if (body.contains(&b))
      b.walk([&](Operation *op) {
        for (Value v : op->getOperands())
          if (!definedIn(v))
            liveIns.insert(v);
      });
  SmallVector<Value> ins;
  SmallVector<Operation *> consts;
  for (Value v : liveIns) {
    Operation *d = v.getDefiningOp();
    if (d && d->hasTrait<OpTrait::ConstantLike>() && d->getNumOperands() == 0 &&
        d->getNumRegions() == 0)
      consts.push_back(d);
    else
      ins.push_back(v);
  }

  bld.setInsertionPointToEnd(pre);
  Location hloc = h->empty() ? program.getLoc() : h->front().getLoc();
  auto loop = LoopOp::create(bld, hloc, pre->getArguments(), ins, exits,
                             /*postsCount=*/0);
  BlockIdNamer::set(loop, namer->derive(h, "p"));
  Region &lr = loop.getBody();
  SmallVector<Block *> move;
  for (Block &b : r)
    if (body.contains(&b) && &b != h)
      move.push_back(&b);
  lr.getBlocks().splice(lr.end(), r.getBlocks(), h->getIterator());
  for (Block *b : move)
    lr.getBlocks().splice(lr.end(), r.getBlocks(), b->getIterator());
  auto insideLoop = [&](OpOperand &use) {
    return loop->isProperAncestor(use.getOwner());
  };
  for (Value v : ins)
    v.replaceUsesWithIf(h->addArgument(v.getType(), v.getLoc()), insideLoop);
  bld.setInsertionPointToStart(h);
  for (Operation *d : consts)
    d->getResult(0).replaceUsesWithIf(bld.clone(*d)->getResult(0), insideLoop);
  return loop;
}

LogicalResult Lifter::postcondition() {
  if (failed(verify(program)))
    return postconditionFailed("sea-lift-loops", "the program does not verify",
                               program);
  Wto w(top);
  for (unsigned c = 0; c < w.numComponents(); ++c)
    if (accepted.contains(w.head(c)))
      return postconditionFailed("sea-lift-loops",
                                 "a loop accepted for lifting is still a "
                                 "CFG loop",
                                 w.head(c)->getTerminator());
  uint64_t refused = 0;
  for (const auto &[k, n] : counts.refused)
    refused += n;
  if (w.numComponents() != refused || made != accepted.size())
    return postconditionFailed(
        "sea-lift-loops",
        "loops left / made (" + std::to_string(w.numComponents()) + " / " +
            std::to_string(made) + ") differ from loops refused / accepted (" +
            std::to_string(refused) + " / " + std::to_string(accepted.size()) +
            ")",
        program);
  return success();
}

FailureOr<LiftCounts> liftLoops(ProgramOp program) {
  return Lifter(program).run();
}

namespace {
class LiftLoopsPass
    : public PassWrapper<LiftLoopsPass, OperationPass<ProgramOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(LiftLoopsPass)

  StringRef getArgument() const final { return "sea-lift-loops"; }
  StringRef getDescription() const final {
    return "CFG loops (WTO components) -> sea.loop ops; refused loops stay "
           "CFG loops with a warning lift.<reason> "
           "(docs/design/PureLoops.md)";
  }
  void runOnOperation() override {
    FailureOr<LiftCounts> n = liftLoops(getOperation());
    if (failed(n))
      return signalPassFailure();
    uint64_t refused = 0;
    for (const auto &[k, m] : n->refused)
      refused += m;
    if (n->lifted || refused)
      SEA_LOG(logLiftLoops, log::Flow)
          .kv("lifted", n->lifted)
          .kv("refused", refused);
    if (!n->lifted)
      markAllAnalysesPreserved();
  }
};
} // namespace

std::unique_ptr<Pass> createLiftLoopsPass() {
  return std::make_unique<LiftLoopsPass>();
}

} // namespace sea
