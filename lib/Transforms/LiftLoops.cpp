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
// Before the refusals and the lift, the pass drops trivial block
// arguments (every incoming value one value v or the argument itself, as
// a head argument whose back edge passes it unchanged: v), keeping
// loop-closed form and the memory rules below (dropTrivialArgs).
// Otherwise such an argument would be loop state, havocked by a summary,
// though the loop never changes it; upstream canonicalize keeps it when
// it has uses.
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
// The reasons, checked on the input's WTO before anything changes (but
// the trial lift of memory-linearity, on a clone):
//   irreducible     the program's CFG is irreducible (every loop stays);
//   allocation      an op that creates or names an object (sea.alloca,
//                   malloc, ptr.nondet, global, segment) in the loop;
//   site-context    a site op in the loop already has a ctx;
//   seaimp          a seaimp op in the loop (run sea-lower-seaimp first);
//   float-value     a float-typed value (block argument, result or
//                   operand) in the loop: sea-lift-loops is not audited for
//                   floats
//                   (docs/design/FloatingPoint.md, 7.1);
//   not-lcssa       a value defined in the loop is used outside it in a
//                   reachable block (run sea-lcssa first);
//   memory-linearity  a memory input is consumed in the loop or by an op
//                   from which the loop is reached without a feedback edge
//                   (not the current version at entry; also a version that
//                   is both state and input), an exit or feedback edge
//                   passes one version twice, or a version passed by an
//                   exit or feedback edge was consumed earlier on a path
//                   of the same iteration (on the CFG); or, after a trial
//                   lift of a clone, a sea.loop the nest becomes breaks a
//                   memory rule of the sea.loop verifier
//                   (sea::loopMemoryViolation: the in-place rule, last
//                   version), so lifting and verifying cannot disagree;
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
//     refused=<m> trivial-args=<k>).
//
//===----------------------------------------------------------------------===//

#include "sea/Transforms/LiftLoops.h"
#include "PassUtils.h"
#include "sea/Analysis/Wto.h"
#include "sea/Dialect/Sea/FloatingPoint.h"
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
  void nameBlocks();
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

/// True if a block of `from` reaches `to` through the edges of one
/// iteration of every loop (no feedback edge: a sea.loop body is acyclic),
/// reachable blocks only.
bool reachesInIteration(const Wto &w, ArrayRef<Block *> from, Block *to) {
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
}

/// Where a memory consumer's consumption starts: for a branch, the
/// successors of the edges that carry the value (not a feedback edge, which
/// ends the iteration); for another op, its block (in the top region).
SmallVector<Block *> consumptionStarts(Region &top, const Wto &w,
                                       OpOperand &use) {
  SmallVector<Block *> out;
  Operation *o = use.getOwner();
  if (auto br = dyn_cast<BranchOpInterface>(o)) {
    Block *ob = o->getBlock();
    for (unsigned i = 0, e = o->getNumSuccessors(); i < e; ++i)
      if (llvm::is_contained(br.getSuccessorOperands(i).getForwardedOperands(),
                             use.get()) &&
          !(w.contains(ob) && w.contains(o->getSuccessor(i)) &&
            w.isFeedback(ob, o->getSuccessor(i))))
        out.push_back(o->getSuccessor(i));
  } else {
    out.push_back(ancestorIn(top, o->getBlock()));
  }
  return out;
}

/// The (successor, argument index) pairs to which a branch forwards the
/// operand `use`; empty for any other use.
SmallVector<std::pair<Block *, unsigned>> forwardedTo(OpOperand &use) {
  SmallVector<std::pair<Block *, unsigned>> out;
  auto br = dyn_cast<BranchOpInterface>(use.getOwner());
  if (!br)
    return out;
  unsigned k = use.getOperandNumber();
  for (unsigned s = 0, e = use.getOwner()->getNumSuccessors(); s < e; ++s) {
    SuccessorOperands so = br.getSuccessorOperands(s);
    OperandRange fwd = so.getForwardedOperands();
    if (fwd.empty())
      continue;
    unsigned b0 = fwd.getBeginOperandIndex();
    if (k >= b0 && k < b0 + fwd.size())
      out.push_back({use.getOwner()->getSuccessor(s),
                     so.getProducedOperandCount() + (k - b0)});
  }
  return out;
}

/// Drops the trivial arguments of the reachable blocks of `top`: an
/// argument `a` of block b whose incoming values are all one value v or
/// `a` itself (a loop head's argument that the back edge passes unchanged)
/// is v on every path, so its uses take v and the argument and its
/// operands go. Exact. Upstream canonicalize's dropRedundantArguments does
/// not count the self-reference as v, so it keeps such an argument when it
/// has uses; the lift would make it loop state (havocked by a summary).
///
/// Kept, so that a drop never makes a liftable loop refused:
///   - loop-closed form: v replaces `a` only if every component that
///     contains v's block contains b (an exit block's argument that carries
///     a value out of a loop stays);
///   - memory rules (a sea.loop reads a memory input, never consumes it).
///     Let C* be the outermost component that contains b and not v's block
///     (usually b is its head and `a` its state; when b is an inner head
///     entered from C*'s body, `a` is state of the inner loop only; v would
///     be an input of C*). With a
///     C*, a memory `a` is dropped only if no other consumer
///     (isMemConsumer) of v, but the edges into b at a's position, is in
///     C* or reaches b in one iteration (the lifter's own rules for an
///     input: a consumer on a path that never enters the loop, an error
///     branch, is fine), and every consumer of `a` but those edges is a
///     branch that leaves C* (an exit). Without a C*, v has no other
///     consumer, so consumptions are those of `a`, at the same places.
/// Repeated to a fixpoint, since a drop can make another argument trivial
/// (chains of heads, an exit argument of an inner loop). The CFG is
/// unchanged, so `w` stays the WTO of `top`. Returns the number of
/// arguments dropped.
uint64_t dropTrivialArgs(Region &top, const Wto &w) {
  // the use is b's argument i on an edge into b
  auto isSlot = [](OpOperand &use, Block *b, unsigned i) {
    auto to = forwardedTo(use);
    return to.size() == 1 && to[0].first == b && to[0].second == i;
  };
  auto memoryOk = [&](BlockArgument a, Value v, Block *b, Block *d) {
    unsigned i = a.getArgNumber();
    // C*: the outermost component that contains b and not d; b is its
    // head or a head nested in it (entered from C*'s body with v)
    std::optional<unsigned> star;
    for (std::optional<unsigned> c = w.componentOf(b);
         c && !w.componentContains(*c, d); c = w.component(*c).parent)
      star = c;
    if (!star) {
      // a is no loop's state: v's consumptions must stay those of a
      for (OpOperand &use : v.getUses())
        if (isMemConsumer(use) && !isSlot(use, b, i))
          return false;
      return true;
    }
    // v becomes an input of C*: as the lifter's rules, no other consumer
    // of v in C* or before it on a path into it (in one iteration of the
    // enclosing loops); dead code is not checked, as there
    for (OpOperand &use : v.getUses()) {
      if (!isMemConsumer(use) || isSlot(use, b, i))
        continue;
      Block *ob = ancestorIn(top, use.getOwner()->getBlock());
      if (!ob || !w.contains(ob))
        continue;
      if (w.componentContains(*star, ob) ||
          reachesInIteration(w, consumptionStarts(top, w, use), b))
        return false;
    }
    // a's consumers but its own edges: branches that leave C* (exits)
    for (OpOperand &use : a.getUses()) {
      if (!isMemConsumer(use) || isSlot(use, b, i))
        continue;
      auto to = forwardedTo(use);
      if (to.empty())
        return false; // an update, or a nested loop's state
      for (auto [s, k] : to)
        if (!w.contains(s) || w.componentContains(*star, s))
          return false;
    }
    return true;
  };
  uint64_t dropped = 0;
  for (bool changed = true; changed;) {
    changed = false;
    for (Block &b : top) {
      if (!w.contains(&b) || b.hasNoPredecessors())
        continue;
      for (unsigned i = b.getNumArguments(); i-- > 0;) {
        BlockArgument a = b.getArgument(i);
        Value v;
        bool trivial = true;
        for (auto it = b.pred_begin(), e = b.pred_end(); it != e && trivial;
             ++it) {
          auto br = dyn_cast<BranchOpInterface>((*it)->getTerminator());
          if (!br) {
            trivial = false;
            break;
          }
          SuccessorOperands so =
              br.getSuccessorOperands(it.getSuccessorIndex());
          if (so.isOperandProduced(i)) {
            trivial = false;
            break;
          }
          Value x = so[i];
          if (x == a)
            continue;
          trivial = !v || x == v;
          v = x;
        }
        if (!trivial || !v)
          continue;
        // v dominates b (every first entry into b passes v); an argument of
        // b itself cannot reach it on an entry edge, so this is defensive
        if (auto va = dyn_cast<BlockArgument>(v); va && va.getOwner() == &b)
          continue;
        Block *d = ancestorIn(top, v.getParentBlock());
        if (!d || !w.contains(d))
          continue;
        if (std::optional<unsigned> c = w.componentOf(d);
            c && !w.componentContains(*c, &b))
          continue; // loop-closed form: a value leaves its loop here
        if (isa<MemType>(a.getType()) && !memoryOk(a, v, &b, d))
          continue;
        a.replaceAllUsesWith(v);
        for (auto it = b.pred_begin(), e = b.pred_end(); it != e; ++it)
          cast<BranchOpInterface>((*it)->getTerminator())
              .getSuccessorOperands(it.getSuccessorIndex())
              .erase(i);
        b.eraseArgument(i);
        ++dropped;
        changed = true;
      }
    }
  }
  return dropped;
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
    for (BlockArgument a : b->getArguments())
      if (containsSeaFloat(a.getType()))
        return {"float-value",
                "a float-typed block argument in the loop: "
                "sea-lift-loops is not audited for floats "
                "(docs/design/FloatingPoint.md, 7.1)",
                b->empty() ? b->getTerminator() : &b->front()};
    b->walk([&](Operation *op) {
      if (llvm::any_of(op->getOperandTypes(), containsSeaFloat) ||
          llvm::any_of(op->getResultTypes(), containsSeaFloat)) {
        r = {"float-value",
             "a float-typed value in the loop: sea-lift-loops is not "
             "audited for floats (docs/design/FloatingPoint.md, 7.1)",
             op};
        return WalkResult::interrupt();
      }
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
    return reachesInIteration(w, from, to);
  };
  auto starts = [&](OpOperand &use) { return consumptionStarts(top, w, use); };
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

  // the state of a lifted loop is its head's arguments: none that is a
  // value of the loop's entry carried through unchanged
  counts.trivialArgs = dropTrivialArgs(top, w);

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
  // where a refusal points when its op is not one of the input's
  llvm::DenseMap<unsigned, Location> whyLoc;
  auto decide = [&] {
    badRoots.clear();
    accepted.clear();
    for (unsigned c = 0; c < w.numComponents(); ++c)
      if (why[c])
        badRoots.insert(rootOf(c));
    for (unsigned c = 0; c < w.numComponents(); ++c)
      if (!badRoots.contains(rootOf(c)))
        accepted.insert(w.head(c));
  };
  decide();

  // the memory rules: lift a clone and check every sea.loop it makes with
  // the verifier's own test (sea::loopMemoryViolation), so the lifter and
  // the verifier cannot disagree; a nest with a loop that breaks one stays
  // a CFG nest (memory-linearity at the loop's head)
  if (!accepted.empty()) {
    IRMapping map;
    auto clone = cast<ProgramOp>(program->clone(map));
    llvm::DenseMap<Block *, Block *> origBlock;
    for (auto [o, c] : map.getBlockMap())
      origBlock[c] = o;
    llvm::DenseMap<Operation *, Operation *> origOp;
    for (auto [o, c] : map.getOperationMap())
      origOp[c] = o;
    Lifter trial(clone);
    for (Block *h : accepted)
      trial.accepted.insert(map.lookup(h));
    trial.nameBlocks();
    LogicalResult lifted = trial.liftRegion(trial.top);
    Operation *unmapped = nullptr;
    if (succeeded(lifted)) {
      llvm::DenseMap<Block *, unsigned> compOf;
      for (unsigned c = 0; c < w.numComponents(); ++c)
        compOf[w.head(c)] = c;
      clone.walk([&](LoopOp l) {
        std::optional<LoopMemoryViolation> v = loopMemoryViolation(l);
        if (!v)
          return;
        auto it = compOf.find(origBlock.lookup(&l.getHead()));
        if (it == compOf.end()) {
          unmapped = l;
          return;
        }
        if (why[it->second])
          return;
        why[it->second] = {"memory-linearity",
                           "the sea.loop it becomes breaks a memory rule of "
                           "the sea.loop verifier: " +
                               v->message,
                           origOp.lookup(v->at)};
        whyLoc.try_emplace(it->second, v->at->getLoc());
      });
    }
    if (unmapped) {
      // reported at the trial loop (its location is the input's), then
      // the clone goes
      (void)postconditionFailed("sea-lift-loops",
                                "a trial sea.loop head maps to no loop of "
                                "the input",
                                unmapped);
      clone->erase();
      return failure();
    }
    clone->erase();
    if (failed(lifted))
      return failure();
    decide();
  }

  for (unsigned c = 0; c < w.numComponents(); ++c) {
    Block *h = w.head(c);
    Location hloc = h->empty() ? program.getLoc() : h->front().getLoc();
    if (!badRoots.contains(rootOf(c)))
      continue;
    std::string head = headName(h);
    if (why[c]) {
      counts.refused[why[c].reason]++;
      diag::warn("lift." + why[c].reason,
                 "sea-lift-loops: the loop at head " + head +
                     " stays a CFG loop: " + why[c].detail,
                 why[c].at              ? why[c].at->getLoc()
                 : whyLoc.count(c) != 0 ? whyLoc.find(c)->second
                                        : hloc);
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

  nameBlocks();
  if (failed(liftRegion(top)))
    return failure();
  counts.lifted = made;
  if (failed(postcondition()))
    return failure();
  return counts;
}

// names: position ids when the program has none (as sea-unroll)
void Lifter::nameBlocks() {
  if (!llvm::any_of(top, [](Block &b) { return bool(blockIdsOf(&b)); })) {
    Builder bld(program.getContext());
    for (auto [i, b] : llvm::enumerate(top))
      b.getTerminator()->setAttr(kBlockIdsAttr,
                                 bld.getStrArrayAttr({std::to_string(i)}));
  }
  namer.emplace(program);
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
    if (n->lifted || refused || n->trivialArgs)
      SEA_LOG(logLiftLoops, log::Flow)
          .kv("lifted", n->lifted)
          .kv("refused", refused)
          .kv("trivial-args", n->trivialArgs);
    if (!n->lifted && !n->trivialArgs)
      markAllAnalysesPreserved();
  }
};
} // namespace

std::unique_ptr<Pass> createLiftLoopsPass() {
  return std::make_unique<LiftLoopsPass>();
}

} // namespace sea
