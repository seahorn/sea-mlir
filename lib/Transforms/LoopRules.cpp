// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- LoopRules.cpp - footprint, distinct, effect, pair on a sea.loop ---===//
//
// The loop write rules footprint (docs/design/LoopWriteRules.md, section
// 4.1), distinct (section 4.3, "distinct"), effect of one loop (section
// 4.2) and pair of one loop and of two loops (section 4.3), applied by
// sea-summarize-loops to the loops a client names, before the loop is
// summarized: the asserts are in the loop body, so they are claims about
// the original loop, checked for one arbitrary iteration once the loop is
// summarized, or on bounded runs of the instrumented program (`P'`,
// instrument-only). The declarations take the loop's scalar components
// (isDeclArgType: integers and floats; docs/design/FloatingPoint.md, 7.1
// item 8); memories and pointers are left out (the manifest's `omitted`).
//
// footprint. Declarations @<p>.loop.<h>.fp.lo / .fp.len over the scalar
// state components and the scalar inputs, returning i64, called once at
// the top of the head block. After each update u of the written memory
// (sea::loopWrites), offset o and length L (i64 terms of the body):
//
//   assert L == 0 or ((o - lo) ule len and L ule len - (o - lo))
//
// named sea.loop.within: the cells o + j, j <u L, lie in lo + j', j' <u
// len, modulo 2^64 (derived with z3, utils/derive-loop-within.py). The
// assert follows the update, so it runs exactly on the paths that run it.
//
// distinct. A ghost D = sea.mem.const 0 shadow of the written memory's
// type (pointer-indexed, i8 cells) at the top of the block that holds
// every update, and before each update, pointer p, length L:
//
//   assert box.all (t) = (0) to (L) { load D[ptr.add(p, t)] == 0 }
//   D := sea.memset D[p], 1, L
//
// named sea.loop.distinct. D is local to one iteration (it starts
// unmarked in each), so it is no loop state. Theorem D (sea-bed,
// distinct_of_ghost) needs, besides the unmarked start: no wrap, p.off +
// L <= 2^64 per update, which the update's own range check gives (A-INB:
// the iteration program's --check-inb, recorded in the manifest as
// rests_on); and the check of each update run to the end (sea-lower-box-all
// is exact; the memset on D is one term under --seam, and without it a
// symbolic length is expanded under the assume.memset-bound premise that
// sea-vc reports). Threading of D: only through one block that holds every
// update (otherwise summarize.pair-cfg, until a use needs more, Q11); D is
// local to that block, so its place in the body's CFG does not matter.
//
// effect (one loop). Footprint's within asserts, declarations
// @<p>.loop.<h>.effect.value ((e: i64, scalar inputs) -> i8) and
// .effect.count.<j> per exit j ((scalar inputs, scalar exit values of j)
// -> i64), and the obligations of Lemma E (sea-bed, tile_effect):
//
//   at each sea.loop.next (memory m', state s'):
//     assert box.all (t) = (0) to (len)
//              { load m'[ptr.add(b, lo + t)] == value(lo + t, x) }
//                                                     sea.loop.value
//     assert lo(s', x) == lo + len and lo + len uge lo  sea.loop.tile
//   at each sea.loop.exit j (scalar values v):
//     assert count_j(x, v) == lo                        sea.loop.count
//
// (derived with z3, utils/derive-loop-effect.py). The summarizer then
// replaces the written memory's value at each exit by
//
//   sea.box.set m0[ptr.add(b, lo0)] (t) = 0 to (count_j(x, v') - lo0)
//     { value(lo0 + t, x) } inplace
//
// (buildEffectLo0, buildEffectSet), m0 the loop's initial memory, lo0 =
// lo(s0, x) before the loop, v' the exit values (fresh under Post_j). Which
// premise of tile_effect each part discharges: hinit / hind the summary's
// init and step asserts; hwithin the within asserts (Frame: the marks are
// kept, since a tracked update is refused, summarize.write-op /
// mem-tracked); hvalue the value assert; htile the tile assert, its
// second conjunct the no-wrap premise; hexit the count assert and the
// check that every exit passes the head's memory argument, directly or
// forwarded through body block arguments with no consumer of it reaching
// the exit (LoopWriteExit::source, the form sea-lift-loops makes)
// (summarize.effect-exit-writes); hclean (the tile at next holds no pointer
// pieces) through tile_effect_noPtr: the summary refusal
// summarize.mem-pointer-pieces (no pointer store in the program, so no memory
// holds pieces, the fresh one included) with the updates restricted to
// integer stores and memsets of any length (summarize.effect-write-op), which
// keep a memory free of pieces (noPtr_run'_store, noPtr_run'_memset). Other
// memory state components, written or not, are loop state: Lemma E's state is
// any type, and its premises and conclusion speak of the written memory's
// projection only; the summary havocs the others at the exits (section 3, "The
// claimed memory"). KeepsTable of the summary (no allocation in the body) is
// the sea.loop verifier's. No fixed trip count is needed: the count function is
// of the exit values.
//
// effect with a mask (effect-mask=, one loop; section 4.2, "Masked
// tiles"): a tile with gaps (rows of a pitched block). Declarations
// .effect.mask ((e: i64, scalar inputs) -> i1) and .effect.gap ((e: i64,
// scalar inputs) -> i8);
// after each update's within assert, offset o and length L:
//
//   assert box.all (t) = (0) to (L) { mask(o + t, x) }   sea.loop.mask
//
// the value assert holds on masked offsets only (`not mask(lo + t, x) or
// load ... == value(lo + t, x)`), and the summarizer, at each exit before
// the box.set, asserts that the unmasked offsets of [lo0, count_j) hold
// gap in the loop's initial memory m0 (buildEffectGap, sea.loop.gap); the
// box.set's body is select(mask(e), value(e), gap(e)), e = lo0 + t.
// sea-bed's masked_tile_effect (_noPtr, _shadow): hwithin is within and
// mask together (an update changes only bytes it writes), hvalue the
// masked value assert, the gap condition of the exit taken the gap
// assert, the rest as for effect.
//
// pair (one loop, section 4.3). A declaration @<p>.loop.<h>.rank over the
// scalar state components and the scalar inputs (-> i64), called at the
// top of the head block, and at each sea.loop.next (state s'):
//
//   assert rank ult rank(s', x)                         sea.loop.rank
//
// The pair program @<p>.pair.<h> (buildPairProgram, completed by the
// summarizer): a copy of P' in which the loop is replaced by copy A of the
// body from a fresh state with Inv, which marks its writes in a ghost G
// (sea.mem.const 0 shadow; G := sea.memset G[p], 1, L after each update),
// continuing at loop.next into copy B from a fresh state with Inv and
// rank(s_a) <u rank(s_b), which asserts before each update
//
//   assert box.all (t) = (0) to (L) { load G[ptr.add(q, t)] == 0 }
//                                                       sea.pair.disjoint
//
// A's exits are unreachable (an exiting iteration has no later one); B
// halts. Theorem P (pending in sea-bed: write sets, Head) needs the
// iteration program's asserts (Init, Step, rank, the other rules', the
// body's), which the pair program assumes (manifest rests_on), and the
// no-wrap of the marks, the updates' range check (--check-inb of the
// iteration program). The ghost leaves the iteration, so the updates must
// lie in one block that dominates every sea.loop.next and reaches no
// sea.loop.exit (summarize.pair-cfg; Q11). With instrument-only, the
// write-once claim instead: a shadow memory W appended to the loop state,
// checked (sea.loop.once) and marked before each update, for bounded runs.
//
// pair of two loops, L1 then L2 (section 4.3, Theorem P2; checkLoopPair,
// addPairWriteOnce). No rank. The pair program @<p>.pair.<h1>.<h2>: A is
// L1's body, B L2's (L2's fresh state, Inv and inputs); A's sea.loop.exit
// branches to B as its sea.loop.next does (the exiting iteration of L1
// may write, and L2 runs after it), each with the last mark of G or the
// unmarked G, so L1's updates lie in one block that dominates or does not
// reach each sea.loop.next and sea.loop.exit (summarize.pair-cfg). L2's
// written memory is L1's exit memory (summarize.pair-chain) and its
// inputs are defined before L1 (summarize.pair-operands). With
// instrument-only one write-once claim runs through both loops: W leaves
// L1 at its exits (an exit block argument) and enters L2's state.
//
// The restrictions of effect (section 4.2): the updates are sea.store of
// an integer or sea.memset of any length; every exit passes the written
// memory (summarize.effect-exit-memory otherwise, also for a loop that
// writes none).
//
// Offsets and lengths of any source (section 3, "Offsets of any source"):
// no rule looks at what an offset is computed from; the asserts use the
// update's own pointer and length. The manifest's writes record each
// update's sources (LoopWrite::offsetSources), and a read of a memory
// state component (written or not) is warned about,
// summarize.write-from-state-memory: the iteration and pair programs start
// from an arbitrary state, so such an offset is unconstrained there
// (incomplete, not unsound).
//
// Contract.
//   Accepts: a top-level sea.loop that the summary refusals accept, with a
//     head id; the requested rules.
//   Produces: on success the instrumented loop and the declarations; on a
//     refusal (an error per rule) nothing changed.
//   Checks: every update loopWrites lists got its asserts, and every
//     sea.loop.next its rank assert (postcondition,
//     sea-summarize-loops.postcondition).
//
//===----------------------------------------------------------------------===//

#include "sea/Transforms/LoopRules.h"
#include "PassUtils.h"
#include "sea/Interp/Interpreter.h"
#include "sea/Support/Diag.h"
#include "sea/Transforms/LoopWrites.h"
#include "sea/Transforms/SummarizeLoops.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/Dominance.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/IR/SymbolTable.h"
#include "llvm/ADT/SmallPtrSet.h"

using namespace mlir;
namespace json = llvm::json;

namespace sea {

namespace {

std::string typeText(Type t) {
  std::string s;
  llvm::raw_string_ostream os(s);
  t.print(os);
  return s;
}

void addLoc(json::Object &o, Location loc) {
  SourcePositions p = positionsOf(loc);
  if (!p.empty())
    o["at"] = fileLocText(p.front());
  if (p.size() > 1) {
    json::Array calls;
    for (FileLineColLoc c : ArrayRef(p).drop_front())
      calls.push_back(fileLocText(c));
    o["at_inlined"] = std::move(calls);
  }
}

json::Object ruleJson(StringRef rule, StringRef status) {
  return json::Object{{"rule", rule.str()}, {"status", status.str()}};
}

/// Why the updates admit no straight-line ghost (summarize.pair-cfg), or
/// empty: they are all in one block. D is local to that block, so the
/// updates are a straight-line list of one iteration (distinct_of_ghost);
/// where the block sits in the body's CFG does not matter (a rotated loop
/// writes, then branches to sea.loop.next or sea.loop.exit). Pair's ghost,
/// which leaves the iteration, needs more (section 4.3).
/// An update the effect rule takes (docs/design/LoopWriteRules.md, section
/// 4.2): a sea.store of an integer or a sea.memset of any length. Both
/// write plain bits, so a memory with no pointer piece keeps none
/// (sea-bed's noPtr_run'_store, noPtr_run'_memset), which with the summary
/// refusal summarize.mem-pointer-pieces gives Lemma E's hclean
/// (tile_effect_noPtr). A memmove copies its source's pieces; memhavoc,
/// sea.mem.fill and box.set have no use yet.
bool effectWriteOp(const LoopWrite &u) {
  if (auto st = dyn_cast<StoreOp>(u.op))
    return isa<IntegerType>(st.getValue().getType());
  return isa<MemSetOp>(u.op);
}

std::string ghostCfgRefusal(const LoopWrites &w, Block *&blk) {
  blk = w.updates.front().op->getBlock();
  for (const LoopWrite &u : w.updates)
    if (u.op->getBlock() != blk)
      return "the updates are in more than one block";
  return "";
}

class Instrumenter {
public:
  Instrumenter(LoopOp loop) : loop(loop), b(loop.getContext()) {}

  Value c64(Location loc, uint64_t v) {
    Type i64 = b.getI64Type();
    return ConstOp::create(b, loc, i64, IntegerAttr::get(i64, v));
  }

  /// The offset of `w` from the base as an i64 value at the insertion
  /// point: constant + sum(scale * sext64(value)).
  Value offset(const LoopWrite &w, Location loc) {
    Type i64 = b.getI64Type();
    Value sum;
    for (const LoopWriteTerm &t : w.terms) {
      Value v = t.value;
      if (v.getType() != i64)
        v = SExtOp::create(b, loc, i64, v);
      if (t.scale != 1)
        v = MulOp::create(b, loc, v, c64(loc, uint64_t(t.scale)), UnitAttr());
      sum = sum ? Value(AddOp::create(b, loc, sum, v, UnitAttr())) : v;
    }
    if (w.constant != 0 || !sum) {
      Value c = c64(loc, uint64_t(w.constant));
      sum = sum ? Value(AddOp::create(b, loc, sum, c, UnitAttr())) : c;
    }
    return sum;
  }

  /// The length of `w` in bytes as an i64 value.
  Value length(const LoopWrite &w, Location loc) {
    if (w.length) {
      if (w.length.getType() == b.getI64Type())
        return w.length;
      return ZExtOp::create(b, loc, b.getI64Type(), w.length);
    }
    return c64(loc, *w.constantLength);
  }

  Value call(Location loc, StringRef name, ValueRange args) {
    return CallOp::create(b, loc, TypeRange{b.getI64Type()}, name, args,
                          ArrayAttr(), ArrayAttr())
        .getResult(0);
  }

  LoopOp loop;
  OpBuilder b;
};

/// The components of `vs` a declaration takes (isDeclArgType: integers and
/// floats), in order.
SmallVector<Value> declArgsOf(ValueRange vs) {
  SmallVector<Value> out;
  for (Value v : vs)
    if (isDeclArgType(v.getType()))
      out.push_back(v);
  return out;
}

/// Why a ghost marked in the block `u` of the updates cannot be passed on by
/// the body's sea.loop.next (and, with `exits`, sea.loop.exit) ops, or
/// empty: each is in a block that `u` dominates (it passes the last mark)
/// or that `u` does not reach (it passes the unmarked ghost). The body has
/// no back edge (sea.loop.next is the loop's), so "reaches" is a DAG walk.
std::string routeRefusal(LoopOp loop, Block *u, bool exits) {
  DominanceInfo dom(loop);
  llvm::SmallPtrSet<Block *, 8> reach{u};
  SmallVector<Block *> work{u};
  while (!work.empty())
    for (Block *succ : work.pop_back_val()->getSuccessors())
      if (reach.insert(succ).second)
        work.push_back(succ);
  for (Block &blk : loop.getBody()) {
    Operation *t = blk.getTerminator();
    bool routed = isa<LoopNextOp>(t) || (exits && isa<LoopExitOp>(t));
    if (routed && reach.contains(&blk) && !dom.dominates(u, &blk))
      return (Twine("a ") + t->getName().getStringRef() +
              " is reached from the block of the updates without that "
              "block dominating it (a join of marked and unmarked paths)")
          .str();
  }
  return "";
}

/// The length of `u` as an i64 at the builder's insertion point.
Value pairLength(OpBuilder &b, const LoopPairUpdate &u, Location loc) {
  Type i64 = b.getI64Type();
  if (!u.length)
    return ConstOp::create(b, loc, i64,
                           IntegerAttr::get(i64, u.constantLength));
  if (u.length.getType() == i64)
    return u.length;
  return ZExtOp::create(b, loc, i64, u.length);
}

/// The write-once claim W through `loop` (section 4.3), `w0` its initial
/// value: W is appended to the loop's state (the head's argument after
/// the other state components; the inv region and each post region get it
/// too, as part of s0); before each update of `updates` (all in one block
/// U), pointer p, length L:
///   assert box.all (t) = (0) to (L) { load W[ptr.add(p, t)] == 0 }
///                                                   (sea.loop.once)
///   W := sea.memset W[p], 1, L
/// Each sea.loop.next passes the last mark when U dominates it, the head's
/// W otherwise (routeRefusal holds); with `exits` each sea.loop.exit
/// passes W likewise, as a new last argument of its exit block and of the
/// exit's post region. Returns the number of asserts added.
unsigned threadWriteOnce(LoopOp loop, ArrayRef<LoopPairUpdate> updates,
                         Value w0, bool exits, LoopRuleOutcome &out) {
  OpBuilder b(loop.getContext());
  Location loc = loop.getLoc();
  Type i1 = b.getI1Type(), i8 = b.getI8Type(), i64 = b.getI64Type();
  auto memTy = cast<MemType>(w0.getType());
  Block &headBlk = loop.getHead();
  const unsigned nIter = loop.getIterInit().size();
  const unsigned nIns = loop.getIns().size();
  loop.getIterInitMutable().append(w0);
  Value wHead = headBlk.insertArgument(nIter, memTy, loc);
  // the summary regions take the state too: (state, ins) for inv,
  // (ins, s0, exit values) for post j
  loop.getInv().front().insertArgument(nIter, memTy, loc);
  for (unsigned j = 0, e = loop.getExits().size(); j < e; ++j)
    if (Region *post = loop.getPost(j)) {
      post->front().insertArgument(nIns + nIter, memTy, loc);
      if (exits)
        post->front().addArgument(memTy, loc);
    }
  if (exits) {
    llvm::SmallPtrSet<Block *, 4> done;
    for (Block *dest : loop.getExits())
      if (done.insert(dest).second)
        dest->addArgument(memTy, loc);
  }
  Value w = wHead;
  Block *u = updates.empty() ? nullptr : updates.front().op->getBlock();
  unsigned asserts = 0;
  if (u) {
    b.setInsertionPointToStart(u);
    Value z8 = ConstOp::create(b, loc, i8, IntegerAttr::get(i8, 0));
    Value one8 = ConstOp::create(b, loc, i8, IntegerAttr::get(i8, 1));
    for (const LoopPairUpdate &up : updates) {
      Location ul = up.op->getLoc();
      b.setInsertionPoint(up.op);
      Value l = pairLength(b, up, ul);
      auto box = BoxAllOp::create(b, ul, i1, ValueRange{l},
                                  b.getDenseI64ArrayAttr({0}),
                                  b.getDenseI64ArrayAttr({1}));
      Block *body = new Block;
      box.getBody().push_back(body);
      Value t = body->addArgument(i64, ul);
      {
        OpBuilder::InsertionGuard g(b);
        b.setInsertionPointToStart(body);
        Value q = PtrAddOp::create(b, ul, up.ptr.getType(), up.ptr, t);
        Value x = LoadOp::create(b, ul, i8, w, q, IntegerAttr());
        Value e = ICmpOp::create(b, ul, ICmpPredicate::eq, x, z8);
        YieldOp::create(b, ul, e);
      }
      auto a = AssertOp::create(b, obligationLoc(kLoopOnceName, ul),
                                box.getResult());
      out.assertRoles[a] = "once";
      ++asserts;
      w = MemSetOp::create(b, ul, memTy, w, up.ptr, one8, l, b.getUnitAttr(),
                           IntegerAttr(), UnitAttr())
              .getResult();
    }
  }
  DominanceInfo dom(loop);
  for (Block &blk : loop.getBody()) {
    Operation *t = blk.getTerminator();
    Value wt = u && dom.dominates(u, &blk) ? w : wHead;
    if (auto next = dyn_cast<LoopNextOp>(t))
      next.getValuesMutable().append(wt);
    else if (auto ex = dyn_cast<LoopExitOp>(t); ex && exits)
      ex.getValuesMutable().append(wt);
  }
  return asserts;
}

/// off(p), the pointer's offset in its object, as an i64 at the builder's
/// insertion point: sea.ptr.diff(p, sea.ptr.base(p)), the offset half of
/// p's shadow key (sea-lower-shadow keys an access the same way)
Value ptrOffset(OpBuilder &b, Location loc, Value p) {
  Value base = PtrBaseOp::create(b, loc, p);
  return PtrDiffOp::create(b, loc, b.getI64Type(), p, base);
}

/// The tile's no-wrap on a shadow written memory, an i1 at the builder's
/// insertion point: off(b + lo) + len < 2^64 over the integers, the
/// absolute premise of sea-bed's shadow effect theorems (htile of
/// tile_effect_shadow, the adjacency of two_loop_effect_count_shadow):
///   t0 == 0 or len ult 0 - t0,  t0 = off(b + lo)
/// (utils/derive-loop-shadow.py, nowrap-exact). The tile's keys are then
/// its cells modulo 2^64, each next tile starts right after it without
/// passing 2^64, and the box.set from b + lo0 over the union of the tiles
/// writes the keys the loop wrote.
Value tileNoWrap(OpBuilder &b, Location loc, Value base, Value lo, Value len) {
  Type i64 = b.getI64Type();
  Value zero = ConstOp::create(b, loc, i64, IntegerAttr::get(i64, 0));
  Value q = PtrAddOp::create(b, loc, base.getType(), base, lo);
  Value t0 = ptrOffset(b, loc, q);
  Value atZero = ICmpOp::create(b, loc, ICmpPredicate::eq, t0, zero);
  Value room = SubOp::create(b, loc, zero, t0, UnitAttr());
  Value fits = ICmpOp::create(b, loc, ICmpPredicate::ult, len, room);
  return OrOp::create(b, loc, atZero, fits);
}

/// The within test of an update (offset o from the base b, length l,
/// pointer p) against the tile (lo, len), an i1 at the builder's insertion
/// point. A data memory: footprint's modular test
///   l == 0 or ((o - lo) ule len and l ule len - (o - lo))
/// (utils/derive-loop-within.py). A shadow memory, whose keys do not wrap:
/// the same test on the keys' offsets, k0 = off(p) and t0 = off(b + lo),
///   l == 0 or (k0 uge t0 and (k0 - t0) ule len and l ule len - (k0 - t0))
/// the update's keys k0 + j lie in the tile's t0 + j' over the integers
/// (utils/derive-loop-shadow.py, within-exact; sea-bed's ShadowTile).
Value withinTest(OpBuilder &b, Location loc, Value o, Value l, Value lo,
                 Value len, bool shadow, Value base, Value p) {
  Type i64 = b.getI64Type();
  Value from = o, at = lo;
  if (shadow) {
    from = ptrOffset(b, loc, p);
    at = ptrOffset(b, loc, PtrAddOp::create(b, loc, base.getType(), base, lo));
  }
  Value d = SubOp::create(b, loc, from, at, UnitAttr());
  Value zero = ConstOp::create(b, loc, i64, IntegerAttr::get(i64, 0));
  Value empty = ICmpOp::create(b, loc, ICmpPredicate::eq, l, zero);
  Value start = ICmpOp::create(b, loc, ICmpPredicate::ule, d, len);
  Value room = SubOp::create(b, loc, len, d, UnitAttr());
  Value fits = ICmpOp::create(b, loc, ICmpPredicate::ule, l, room);
  Value both = AndOp::create(b, loc, start, fits);
  if (shadow)
    both = AndOp::create(
        b, loc, ICmpOp::create(b, loc, ICmpPredicate::uge, from, at), both);
  return OrOp::create(b, loc, empty, both);
}

/// value(e, x) as an i8, at the builder's insertion point
Value callValue(OpBuilder &b, Location loc, StringRef name, Value e,
                ValueRange insInts) {
  SmallVector<Value> args{e};
  llvm::append_range(args, insInts);
  return CallOp::create(b, loc, TypeRange{b.getI8Type()}, name, args,
                        ArrayAttr(), ArrayAttr())
      .getResult(0);
}

/// fn(e, x) of type `res`, at the builder's insertion point (the mask's
/// i1, the gap's i8)
Value callOffsetFn(OpBuilder &b, Location loc, StringRef name, Type res,
                   Value e, ValueRange insInts) {
  SmallVector<Value> args{e};
  llvm::append_range(args, insInts);
  return CallOp::create(b, loc, TypeRange{res}, name, args, ArrayAttr(),
                        ArrayAttr())
      .getResult(0);
}

} // namespace

bool hasDataAccess(ProgramOp program) {
  MemoryRoles roles(program.getOperation());
  auto data = [&](Value m) { return !roles.isShadow(m); };
  return program
      .walk([&](Operation *op) {
        if (auto mv = dyn_cast<MemMoveOp>(op))
          if (data(mv.getMem()) || data(mv.getSrc()))
            return WalkResult::interrupt();
        if (isa<LoadOp, StoreOp, MemSetOp, MemFillOp, MemHavocOp, BoxSetOp>(
                op) &&
            data(op->getOperand(0)))
          return WalkResult::interrupt();
        return WalkResult::advance();
      })
      .wasInterrupted();
}

json::Array loopRulesCheckInb(ProgramOp program) {
  json::Array a;
  if (hasDataAccess(program))
    a.push_back(json::Object{{"program", program.getSymName().str()},
                             {"check", "check-inb"}});
  return a;
}

json::Object loopWritesJson(const LoopWrites &w) {
  json::Object out;
  if (!w.memory)
    return out;
  out["memory"] = *w.memory;
  out["memory_by"] = w.claimed ? "option" : "writes";
  json::Array other;
  for (unsigned k : w.otherWritten)
    other.push_back(k);
  out["other_written"] = std::move(other);
  if (!w.updates.empty())
    out["base"] = w.base;
  json::Array ups;
  for (const LoopWrite &u : w.updates) {
    json::Object o{{"op", u.op->getName().getStringRef().str()}};
    addLoc(o, u.op->getLoc());
    json::Array off, len;
    for (StringRef n : writeSourceNames(u.offsetSources))
      off.push_back(n.str());
    for (StringRef n : writeSourceNames(u.lengthSources))
      len.push_back(n.str());
    o["offset_sources"] = std::move(off);
    o["length_sources"] = std::move(len);
    ups.push_back(std::move(o));
  }
  out["updates"] = std::move(ups);
  return out;
}

void warnStateMemorySources(ProgramOp program, StringRef head,
                            const LoopWrites &w) {
  Operation *first = nullptr;
  unsigned written = 0, unwritten = 0;
  for (const LoopWrite &u : w.updates) {
    unsigned src = u.offsetSources | u.lengthSources;
    written += bool(src & write_source::WrittenMemory);
    unwritten += bool(src & write_source::StateMemory);
    if (!first &&
        (src & (write_source::WrittenMemory | write_source::StateMemory)))
      first = u.op;
  }
  if (!first)
    return;
  diag::warn("summarize.write-from-state-memory",
             "sea-summarize-loops: loop " + head + " of program @" +
                 program.getSymName() +
                 ": writes with an offset or length "
                 "read from a memory state component of the loop (" +
                 Twine(written) + " from the written memory, " +
                 Twine(unwritten) +
                 " from another one); the rules apply, but the "
                 "iteration and pair programs start from an arbitrary "
                 "state, so such an offset is unconstrained there and an "
                 "obligation may fail on a correct loop (incomplete, not "
                 "unsound; the manifest's writes give each source; a "
                 "counter kept in a private cell: sea-promote-allocas)",
             first->getLoc());
}

static SmallVector<LoopPairUpdate> pairUpdates(const LoopWrites &w) {
  SmallVector<LoopPairUpdate> ups;
  for (const LoopWrite &u : w.updates) {
    LoopPairUpdate pu;
    pu.op = u.op;
    pu.ptr = u.ptr;
    pu.length = u.length;
    pu.constantLength = u.constantLength.value_or(0);
    ups.push_back(pu);
  }
  return ups;
}

Value buildEffectLo0(OpBuilder &b, const LoopEffectPlan &plan, LoopOp loop) {
  SmallVector<Value> args = declArgsOf(loop.getIterInit());
  llvm::append_range(args, declArgsOf(loop.getIns()));
  return CallOp::create(b, loop.getLoc(), TypeRange{b.getI64Type()},
                        plan.loName, args, ArrayAttr(), ArrayAttr())
      .getResult(0);
}

Value buildEffectCount(OpBuilder &b, Location loc, const LoopEffectPlan &plan,
                       unsigned exit, ValueRange ins, ValueRange exitValues) {
  SmallVector<Value> args = declArgsOf(ins);
  llvm::append_range(args, declArgsOf(exitValues));
  return CallOp::create(b, loc, TypeRange{b.getI64Type()},
                        plan.countNames[exit], args, ArrayAttr(), ArrayAttr())
      .getResult(0);
}

Value buildEffectSet(OpBuilder &b, Location loc, const LoopEffectPlan &plan,
                     unsigned exit, Value m0, Value base, Value lo0,
                     ValueRange ins, ValueRange exitValues, Value count) {
  Type i64 = b.getI64Type();
  SmallVector<Value> insInts = declArgsOf(ins);
  if (plan.multiEnd) {
    // several loops: every operand computed before the loops
    m0 = plan.multiM0;
    base = plan.multiBase;
    lo0 = plan.multiLo0;
    insInts.assign(plan.multiIns.begin(), plan.multiIns.end());
    count = plan.multiEnd;
  } else if (!count) {
    count = buildEffectCount(b, loc, plan, exit, ins, exitValues);
  }
  Value n = SubOp::create(b, loc, count, lo0, UnitAttr());
  Value p = PtrAddOp::create(b, loc, base.getType(), base, lo0);
  auto set = BoxSetOp::create(b, loc, m0.getType(), m0, p, n, uint64_t(1),
                              /*inplace=*/true, /*tracked=*/false);
  Block *body = new Block;
  set.getBody().push_back(body);
  Value t = body->addArgument(i64, loc);
  OpBuilder::InsertionGuard g(b);
  b.setInsertionPointToStart(body);
  Value e = AddOp::create(b, loc, lo0, t, UnitAttr());
  Value v = callValue(b, loc, plan.valueName, e, insInts);
  if (!plan.maskName.empty()) {
    // a masked effect: value on the masked offsets, gap on the others
    Value m = callOffsetFn(b, loc, plan.maskName, b.getI1Type(), e, insInts);
    Value g = callOffsetFn(b, loc, plan.gapName, b.getI8Type(), e, insInts);
    v = SelectOp::create(b, loc, b.getI8Type(), m, v, g);
  }
  YieldOp::create(b, loc, v);
  return set.getResult();
}

Operation *buildEffectGap(OpBuilder &b, Location loc,
                          const LoopEffectPlan &plan, Value m0, Value base,
                          Value lo0, Value count, ValueRange ins) {
  Type i1 = b.getI1Type(), i8 = b.getI8Type(), i64 = b.getI64Type();
  SmallVector<Value> insInts = declArgsOf(ins);
  Value n = SubOp::create(b, loc, count, lo0, UnitAttr());
  auto box =
      BoxAllOp::create(b, loc, i1, ValueRange{n}, b.getDenseI64ArrayAttr({0}),
                       b.getDenseI64ArrayAttr({1}));
  Block *body = new Block;
  box.getBody().push_back(body);
  Value t = body->addArgument(i64, loc);
  {
    OpBuilder::InsertionGuard g(b);
    b.setInsertionPointToStart(body);
    Value e = AddOp::create(b, loc, lo0, t, UnitAttr());
    Value m = callOffsetFn(b, loc, plan.maskName, i1, e, insInts);
    Value q = PtrAddOp::create(b, loc, base.getType(), base, e);
    Value x = LoadOp::create(b, loc, i8, m0, q, IntegerAttr());
    Value gv = callOffsetFn(b, loc, plan.gapName, i8, e, insInts);
    Value eq = ICmpOp::create(b, loc, ICmpPredicate::eq, x, gv);
    YieldOp::create(b, loc, OrOp::create(b, loc, m, eq));
  }
  return AssertOp::create(b, obligationLoc(kLoopGapName, loc), box.getResult());
}

LogicalResult applyLoopRules(ModuleOp module, ProgramOp program,
                             StringRef prefix, LoopOp loop, StringRef head,
                             const LoopRuleRequest &request,
                             const MemoryRoles &roles, LoopRuleOutcome &out) {
  // effect's first obligation is footprint's within
  LoopRuleRequest req = request;
  req.footprint |= req.effect;
  SmallVector<StringRef, 3> asked;
  if (req.footprint)
    asked.push_back("footprint");
  if (req.distinct)
    asked.push_back("distinct");
  if (req.effect)
    asked.push_back("effect");
  if (req.pair)
    asked.push_back("pair");
  // one error per requested rule; the manifest records each
  auto refuseAll = [&](StringRef kind, const Twine &msg, Operation *at,
                       ArrayRef<StringRef> rules) {
    for (StringRef r : rules) {
      diag::error(kind,
                  "sea-summarize-loops{" + r + "}: loop " + head +
                      " of program @" + program.getSymName() +
                      " refused: " + msg,
                  at->getLoc());
      json::Object o = ruleJson(r, "refused");
      o["refusal"] = kind.str();
      out.rules.push_back(std::move(o));
    }
    // the other requested rules are not applied either: the loop is left
    // as it is
    for (StringRef r : asked)
      if (!llvm::is_contained(rules, r))
        out.rules.push_back(ruleJson(r, "skipped"));
    return failure();
  };

  LoopWritesRefusal why;
  std::optional<LoopWrites> writes = loopWrites(loop, roles, why, req.memory);
  if (!writes)
    return refuseAll(why.kind, why.message, why.at, asked);

  // pair: the prefix of the pair program summarizes every loop before this
  // one; one it cannot summarize is refused (Q15)
  if (req.pair && req.pairPrefixLoop)
    return refuseAll("summarize.pair-prefix-loop",
                     "a sea.loop before it has no summary, or one that "
                     "sea-summarize-loops refuses: the pair program's "
                     "prefix cannot summarize it (docs/design/"
                     "LoopWriteRules.md, Q15)",
                     req.pairPrefixLoop, {"pair"});

  Block *ghostBlock = nullptr;
  if (req.distinct && !writes->updates.empty())
    if (std::string bad = ghostCfgRefusal(*writes, ghostBlock); !bad.empty())
      return refuseAll("summarize.pair-cfg",
                       bad + " (the ghost of distinct is threaded through "
                             "one block only; docs/design/LoopWriteRules.md, "
                             "Q11)",
                       loop, {"distinct"});

  // pair: the ghost G leaves the iteration (A's loop.next branches to B
  // with it), so the block of the updates must dominate every loop.next;
  // and no update may lie on a path to a loop.exit (section 4.3)
  Block *pairBlock = nullptr;
  if (req.pair && !writes->updates.empty()) {
    std::string bad = ghostCfgRefusal(*writes, pairBlock);
    if (bad.empty()) {
      DominanceInfo dom(loop);
      for (Block &blk : loop.getBody())
        if (isa<LoopNextOp>(blk.getTerminator()) &&
            !dom.dominates(pairBlock, &blk)) {
          bad = "the block of the updates does not dominate every "
                "sea.loop.next";
          break;
        }
    }
    if (bad.empty()) {
      SmallVector<Block *> work{pairBlock};
      llvm::SmallPtrSet<Block *, 8> seen{pairBlock};
      while (!work.empty() && bad.empty()) {
        Block *blk = work.pop_back_val();
        if (isa<LoopExitOp>(blk->getTerminator()))
          bad = "an update lies on a path to a sea.loop.exit";
        for (Block *succ : blk->getSuccessors())
          if (seen.insert(succ).second)
            work.push_back(succ);
      }
    }
    if (!bad.empty())
      return refuseAll("summarize.pair-cfg",
                       bad + " (the ghost of pair is threaded through one "
                             "block only; docs/design/LoopWriteRules.md, "
                             "section 4.3, Q11)",
                       loop, {"pair"});
  }

  Block &headBlk = loop.getHead();
  const unsigned nIter = loop.getIterInit().size();

  // effect: the shape of section 4.2 (Lemma E's premises that are checks
  // on the IR) and the first stage's restrictions
  if (req.effect) {
    if (!writes->memory)
      return refuseAll("summarize.effect-exit-memory",
                       "the loop writes no memory (the effect is a "
                       "sea.box.set of the written memory)",
                       loop, {"effect"});
    for (const LoopWrite &u : writes->updates)
      if (!effectWriteOp(u))
        return refuseAll("summarize.effect-write-op",
                         "an update other than a sea.store of an integer or "
                         "a sea.memset (" +
                             u.op->getName().getStringRef() +
                             "; docs/design/LoopWriteRules.md, section 4.2)",
                         u.op, {"effect"});
    Value mem = headBlk.getArgument(*writes->memory);
    for (const LoopWriteExit &e : writes->exits) {
      if (!e.operand)
        return refuseAll("summarize.effect-exit-memory",
                         "a sea.loop.exit passes no version of the written "
                         "memory (the effect replaces that value)",
                         e.op, {"effect"});
      if (e.source != mem)
        return refuseAll("summarize.effect-exit-writes",
                         "a sea.loop.exit passes a written version of the "
                         "memory, not the head's argument: the exiting "
                         "iteration writes",
                         e.op, {"effect"});
    }
  }

  std::string base = prefix.str() + ".loop." + head.str();
  std::string loName = base + ".fp.lo", lenName = base + ".fp.len";
  std::string valueName = base + ".effect.value";
  std::string maskName = base + ".effect.mask", gapName = base + ".effect.gap";
  const bool masked = req.effect && req.masked;
  std::string rankName = base + ".rank";
  std::string pairName = program.getSymName().str() + ".pair." + head.str();
  SmallVector<std::string> countNames;
  if (req.effect)
    for (unsigned j = 0, e = loop.getExits().size(); j < e; ++j)
      countNames.push_back(base + ".effect.count." + std::to_string(j));
  // a name the module has already: every rule that declares functions
  // is refused (footprint's are effect's too)
  {
    SmallVector<std::string> names;
    if (req.footprint)
      names.append({loName, lenName});
    if (req.effect) {
      names.push_back(valueName);
      llvm::append_range(names, countNames);
    }
    if (masked)
      names.append({maskName, gapName});
    if (req.pair)
      names.append({rankName, pairName});
    SmallVector<StringRef, 3> declaring;
    if (req.footprint)
      declaring.push_back("footprint");
    if (req.effect)
      declaring.push_back("effect");
    if (req.pair)
      declaring.push_back("pair");
    for (const std::string &n : names)
      if (SymbolTable::lookupSymbolIn(module, n))
        return refuseAll("summarize.rule-name-clash",
                         "the module has a symbol @" + n + " already", loop,
                         declaring);
  }

  // the manifest's writes, with each update's sources
  if (writes->memory) {
    out.hasWrites = true;
    out.writes = loopWritesJson(*writes);
  }

  Instrumenter ins(loop);
  OpBuilder &b = ins.b;
  Location loc = loop.getLoc();
  Type i1 = b.getI1Type(), i64 = b.getI64Type(), i8 = b.getI8Type();
  unsigned asserts = 0;
  size_t want =
      writes->updates.size() *
      (unsigned(req.footprint) + unsigned(req.distinct) + unsigned(masked));
  // a shadow written memory (docs/design/LoopWriteRules.md, stage 9): its
  // keys do not wrap; within compares them over the integers, effect's
  // tile gets the absolute no-wrap (sea.loop.nowrap); its accesses need
  // no --check-inb (the program's data accesses do: loopRulesCheckInb)
  const bool shadow =
      writes->memory && roles.roleOf(headBlk.getArgument(*writes->memory)) ==
                            MemoryRoles::Role::Shadow;
  // the iteration program's --check-inb when it accesses a data memory
  // (on a data written memory always: the premises of distinct and
  // effect it discharges); none for shadow accesses only
  auto checkInb = [&] { return loopRulesCheckInb(program); };

  // the scalar head arguments (state, then inputs) and their manifest
  // entries
  SmallVector<Value> args, insInts;
  SmallVector<Type> types, insTypes;
  json::Array argsJson, omitted, insJson;
  for (BlockArgument a : headBlk.getArguments()) {
    bool isState = a.getArgNumber() < nIter;
    unsigned idx = isState ? a.getArgNumber() : a.getArgNumber() - nIter;
    json::Object o{{"from", isState ? "state" : "ins"},
                   {"index", idx},
                   {"type", typeText(a.getType())}};
    if (isDeclArgType(a.getType())) {
      args.push_back(a);
      types.push_back(a.getType());
      if (!isState) {
        insInts.push_back(a);
        insTypes.push_back(a.getType());
        insJson.push_back(json::Object(o));
      }
      argsJson.push_back(std::move(o));
    } else {
      omitted.push_back(std::move(o));
    }
  }
  Builder ab(module.getContext());
  auto declare = [&](StringRef name, StringRef role, ArrayRef<Type> in,
                     Type res, json::Array fnArgs, json::Array fnOmitted,
                     std::optional<unsigned> exit) {
    OpBuilder::InsertionGuard g(b);
    b.setInsertionPointToEnd(module.getBody());
    auto fn =
        FuncOp::create(b, loc, name, b.getFunctionType(in, {res}),
                       b.getStringAttr("private"), ArrayAttr(), ArrayAttr());
    SmallVector<NamedAttribute> tag{
        ab.getNamedAttr("program", program.getSymNameAttr()),
        ab.getNamedAttr("head", ab.getStringAttr(head)),
        ab.getNamedAttr("role", ab.getStringAttr(role))};
    if (exit)
      tag.push_back(ab.getNamedAttr("exit", ab.getI64IntegerAttr(*exit)));
    fn->setAttr(kSummaryGeneratedAttr, ab.getDictionaryAttr(tag));
    json::Object o{{"name", name.str()},
                   {"role", role.str()},
                   {"args", std::move(fnArgs)},
                   {"omitted", std::move(fnOmitted)}};
    if (exit)
      o["exit"] = *exit;
    out.functions.push_back(std::move(o));
    ++out.declared;
  };

  Value lo, len;
  // the within assert of each update, in the order of writes->updates (a
  // masked effect's mask assert follows it)
  SmallVector<Operation *> withinAsserts;
  if (req.footprint) {
    // declarations and the calls at the top of the head block
    declare(loName, "fp.lo", types, i64, json::Array(argsJson),
            json::Array(omitted), std::nullopt);
    declare(lenName, "fp.len", types, i64, json::Array(argsJson),
            json::Array(omitted), std::nullopt);
    b.setInsertionPointToStart(&headBlk);
    lo = ins.call(loc, loName, args);
    len = ins.call(loc, lenName, args);
    // the within asserts, after each update
    for (const LoopWrite &u : writes->updates) {
      Location ul = u.op->getLoc();
      b.setInsertionPointAfter(u.op);
      Value o = ins.offset(u, ul);
      Value l = ins.length(u, ul);
      Value ok = withinTest(b, ul, o, l, lo, len, shadow,
                            headBlk.getArgument(nIter + writes->base), u.ptr);
      auto a = AssertOp::create(b, obligationLoc(kLoopWithinName, ul), ok);
      out.assertRoles[a] = "within";
      withinAsserts.push_back(a);
      ++asserts;
    }
    json::Object o = ruleJson("footprint", "applied");
    // no premise of its own (Theorem F, over keys on a shadow memory);
    // the program's data accesses assume A-INB under --seam
    o["rests_on"] = checkInb();
    out.rules.push_back(std::move(o));
  }

  if (req.distinct) {
    if (ghostBlock) {
      auto memTy =
          cast<MemType>(headBlk.getArgument(*writes->memory).getType());
      b.setInsertionPointToStart(ghostBlock);
      Value z8 = ConstOp::create(b, loc, i8, IntegerAttr::get(i8, 0));
      Value one8 = ConstOp::create(b, loc, i8, IntegerAttr::get(i8, 1));
      Value ghost =
          MemConstOp::create(b, loc, memTy, z8, b.getUnitAttr()).getResult();
      for (const LoopWrite &u : writes->updates) {
        Location ul = u.op->getLoc();
        b.setInsertionPoint(u.op);
        Value l = ins.length(u, ul);
        auto box = BoxAllOp::create(b, ul, i1, ValueRange{l},
                                    b.getDenseI64ArrayAttr({0}),
                                    b.getDenseI64ArrayAttr({1}));
        Block *body = new Block;
        box.getBody().push_back(body);
        Value t = body->addArgument(i64, ul);
        {
          OpBuilder::InsertionGuard g(b);
          b.setInsertionPointToStart(body);
          Value q = PtrAddOp::create(b, ul, u.ptr.getType(), u.ptr, t);
          Value x = LoadOp::create(b, ul, i8, ghost, q, IntegerAttr());
          Value e = ICmpOp::create(b, ul, ICmpPredicate::eq, x, z8);
          YieldOp::create(b, ul, e);
        }
        auto a = AssertOp::create(b, obligationLoc(kLoopDistinctName, ul),
                                  box.getResult());
        out.assertRoles[a] = "distinct";
        ++asserts;
        ghost = MemSetOp::create(b, ul, memTy, ghost, u.ptr, one8, l,
                                 b.getUnitAttr(), IntegerAttr(), UnitAttr())
                    .getResult();
      }
    }
    json::Object o = ruleJson("distinct", "applied");
    // Theorem D's no-wrap premise on a data memory: each update's range
    // check, A-INB of this program (sea-vc --check-inb on it); on a
    // shadow memory no premise (distinct_of_ghost_shadow), but the
    // program's other data accesses, if any, still assume A-INB
    o["rests_on"] = checkInb();
    out.rules.push_back(std::move(o));
  }

  if (req.effect) {
    // declarations: value (e, inputs) and count_j (inputs, exit values)
    SmallVector<Type> valueTypes{i64};
    llvm::append_range(valueTypes, insTypes);
    json::Array valueArgs{json::Object{{"from", "offset"}, {"type", "i64"}}};
    for (const json::Value &v : insJson)
      valueArgs.push_back(v);
    json::Array insOmitted;
    for (const json::Value &v : omitted)
      if (v.getAsObject()->getString("from") == "ins")
        insOmitted.push_back(v);
    declare(valueName, "effect.value", valueTypes, i8, std::move(valueArgs),
            json::Array(insOmitted), std::nullopt);
    for (auto [j, name] : llvm::enumerate(countNames)) {
      SmallVector<Type> ct(insTypes);
      json::Array cargs(insJson), commit(insOmitted);
      for (auto [k, t] :
           llvm::enumerate(loop.getExits()[j]->getArgumentTypes())) {
        json::Object o{
            {"from", "exit"}, {"index", unsigned(k)}, {"type", typeText(t)}};
        if (isDeclArgType(t)) {
          ct.push_back(t);
          cargs.push_back(std::move(o));
        } else {
          commit.push_back(std::move(o));
        }
      }
      declare(name, "effect.count", ct, i64, std::move(cargs),
              std::move(commit), unsigned(j));
    }
    if (masked) {
      // mask (e, inputs) -> i1 and gap (e, inputs) -> i8, value's arguments
      json::Array fnArgs{json::Object{{"from", "offset"}, {"type", "i64"}}};
      for (const json::Value &v : insJson)
        fnArgs.push_back(v);
      declare(maskName, "effect.mask", valueTypes, i1, json::Array(fnArgs),
              json::Array(insOmitted), std::nullopt);
      declare(gapName, "effect.gap", valueTypes, i8, std::move(fnArgs),
              json::Array(insOmitted), std::nullopt);
      // after each update's within assert: every byte it writes is at an
      // offset the mask selects (hwithin of masked_tile_effect, with
      // within: the update changes only the masked tile)
      for (auto [u, wa] : llvm::zip_equal(writes->updates, withinAsserts)) {
        Location ul = u.op->getLoc();
        b.setInsertionPointAfter(wa);
        Value o = ins.offset(u, ul);
        Value l = ins.length(u, ul);
        auto box = BoxAllOp::create(b, ul, i1, ValueRange{l},
                                    b.getDenseI64ArrayAttr({0}),
                                    b.getDenseI64ArrayAttr({1}));
        Block *body = new Block;
        box.getBody().push_back(body);
        Value tv = body->addArgument(i64, ul);
        {
          OpBuilder::InsertionGuard g(b);
          b.setInsertionPointToStart(body);
          Value e = AddOp::create(b, ul, o, tv, UnitAttr());
          YieldOp::create(b, ul, callOffsetFn(b, ul, maskName, i1, e, insInts));
        }
        auto ma = AssertOp::create(b, obligationLoc(kLoopMaskName, ul),
                                   box.getResult());
        out.assertRoles[ma] = "mask";
        ++asserts;
      }
    }

    Value bArg = headBlk.getArgument(nIter + writes->base);
    SmallVector<Operation *> terms;
    for (Block &blk : loop.getBody())
      if (isa<LoopNextOp, LoopExitOp>(blk.getTerminator()))
        terms.push_back(blk.getTerminator());
    for (Operation *t : terms) {
      Location tl = t->getLoc();
      b.setInsertionPoint(t);
      if (auto next = dyn_cast<LoopNextOp>(t)) {
        // a shadow memory: the tile's keys stay below offset 2^64, first
        // (the value assert reads the tile through ptr.add, which wraps)
        if (shadow) {
          auto na = AssertOp::create(b, obligationLoc(kLoopNoWrapName, tl),
                                     tileNoWrap(b, tl, bArg, lo, len));
          out.assertRoles[na] = "nowrap";
          ++asserts;
          ++want;
        }
        // value: every byte of the tile holds value(lo + t)
        Value m1 = next.getValues()[*writes->memory];
        auto box = BoxAllOp::create(b, tl, i1, ValueRange{len},
                                    b.getDenseI64ArrayAttr({0}),
                                    b.getDenseI64ArrayAttr({1}));
        Block *body = new Block;
        box.getBody().push_back(body);
        Value tv = body->addArgument(i64, tl);
        {
          OpBuilder::InsertionGuard g(b);
          b.setInsertionPointToStart(body);
          Value e = AddOp::create(b, tl, lo, tv, UnitAttr());
          Value q = PtrAddOp::create(b, tl, bArg.getType(), bArg, e);
          Value x = LoadOp::create(b, tl, i8, m1, q, IntegerAttr());
          Value want8 = callValue(b, tl, valueName, e, insInts);
          Value eq = ICmpOp::create(b, tl, ICmpPredicate::eq, x, want8);
          // a masked effect: only the offsets the mask selects hold value
          if (masked) {
            Value m = callOffsetFn(b, tl, maskName, i1, e, insInts);
            Value one = ConstOp::create(b, tl, i1, IntegerAttr::get(i1, 1));
            Value notM = XorOp::create(b, tl, m, one);
            eq = OrOp::create(b, tl, notM, eq);
          }
          YieldOp::create(b, tl, eq);
        }
        auto va = AssertOp::create(b, obligationLoc(kLoopValueName, tl),
                                   box.getResult());
        out.assertRoles[va] = "value";
        // tile: the next tile starts where this one ends, without wrap
        SmallVector<Value> nextArgs = declArgsOf(next.getValues());
        llvm::append_range(nextArgs, insInts);
        Value lo1 = ins.call(tl, loName, nextArgs);
        Value end = AddOp::create(b, tl, lo, len, UnitAttr());
        Value adj = ICmpOp::create(b, tl, ICmpPredicate::eq, lo1, end);
        Value nw = ICmpOp::create(b, tl, ICmpPredicate::uge, end, lo);
        Value ok = AndOp::create(b, tl, adj, nw);
        auto ta = AssertOp::create(b, obligationLoc(kLoopTileName, tl), ok);
        out.assertRoles[ta] = "tile";
        asserts += 2;
        want += 2;
        continue;
      }
      auto exit = cast<LoopExitOp>(t);
      SmallVector<Value> cargs(insInts);
      llvm::append_range(cargs, declArgsOf(exit.getValues()));
      Value cnt = ins.call(tl, countNames[exit.getExit()], cargs);
      Value ok = ICmpOp::create(b, tl, ICmpPredicate::eq, cnt, lo);
      auto ca = AssertOp::create(b, obligationLoc(kLoopCountName, tl), ok);
      out.assertRoles[ca] = "count";
      ++asserts;
      ++want;
    }

    LoopEffectPlan plan;
    plan.memory = *writes->memory;
    plan.base = writes->base;
    plan.loName = loName;
    plan.valueName = valueName;
    if (masked) {
      plan.maskName = maskName;
      plan.gapName = gapName;
    }
    plan.countNames = countNames;
    for (const LoopWriteExit &e : writes->exits)
      plan.exitOperand[e.op] = *e.operand;
    out.effect = std::move(plan);
    json::Object o = ruleJson("effect", "applied");
    if (masked)
      o["masked"] = true;
    // the box.set's range check (Sea.boxSet's guard): sea-vc --check-inb
    // of this program checks the box.set at the exit as an access of its
    // own, so a Post_j that does not fix count_j fails that part. On a
    // shadow memory the set has no range check; its keys are the cells of
    // the tiles by the sea.loop.nowrap asserts of this program; its
    // --check-inb stays when the program accesses a data memory
    o["rests_on"] = checkInb();
    out.rules.push_back(std::move(o));
  }

  if (req.pair) {
    declare(rankName, "rank", types, i64, json::Array(argsJson),
            json::Array(omitted), std::nullopt);
    // rank(s) at the top of the head block, after footprint's calls
    if (len)
      b.setInsertionPointAfter(len.getDefiningOp());
    else
      b.setInsertionPointToStart(&headBlk);
    Value rank = ins.call(loc, rankName, args);
    // rank grows strictly along the iterations: at each loop.next
    SmallVector<LoopNextOp> nexts;
    for (Block &blk : loop.getBody())
      if (auto next = dyn_cast<LoopNextOp>(blk.getTerminator()))
        nexts.push_back(next);
    for (LoopNextOp next : nexts) {
      Location tl = next.getLoc();
      b.setInsertionPoint(next);
      SmallVector<Value> nextArgs = declArgsOf(next.getValues());
      llvm::append_range(nextArgs, insInts);
      Value rank1 = ins.call(tl, rankName, nextArgs);
      Value lt = ICmpOp::create(b, tl, ICmpPredicate::ult, rank, rank1);
      auto ra = AssertOp::create(b, obligationLoc(kLoopRankName, tl), lt);
      out.assertRoles[ra] = "rank";
      ++asserts;
      ++want;
    }
    LoopPairPlan plan;
    plan.programName = pairName;
    plan.rankName = rankName;
    plan.updates = pairUpdates(*writes);
    out.pair = std::move(plan);

    // instrument-only: the write-once claim, a shadow memory W in the
    // loop's state (the last component), marked by every update
    if (req.writeOnce && writes->memory) {
      auto memTy =
          cast<MemType>(headBlk.getArgument(*writes->memory).getType());
      b.setInsertionPoint(loop);
      Value z8o = ConstOp::create(b, loc, i8, IntegerAttr::get(i8, 0));
      Value w0 =
          MemConstOp::create(b, loc, memTy, z8o, b.getUnitAttr()).getResult();
      asserts += threadWriteOnce(loop, out.pair->updates, w0,
                                 /*exits=*/false, out);
      want += out.pair->updates.size();
    }
    json::Object o = ruleJson("pair", "applied");
    // instrument-only makes no pair program
    if (!req.writeOnce)
      o["pair_program"] = pairName;
    out.rules.push_back(std::move(o));
  }

  if (asserts != want)
    return postconditionFailed("sea-summarize-loops",
                               "a listed update of the written memory got "
                               "no rule assert",
                               loop.getOperation());
  // applied: a read of a memory state component is warned about (the
  // updates are the ones loopWrites found before the instrumentation)
  warnStateMemorySources(program, head, *writes);
  return success();
}

LogicalResult checkLoopPair(ModuleOp module, ProgramOp program, LoopOp first,
                            StringRef h1, LoopOp second, StringRef h2,
                            Operation *prefixLoop, bool writeOnce,
                            const MemoryRoles &roles,
                            std::optional<unsigned> claim1,
                            std::optional<unsigned> claim2,
                            LoopPairOutcome &out) {
  std::string heads = (h1 + "+" + h2).str();
  out.rule = json::Object{{"rule", "pair"},
                          {"heads", json::Array{h1.str(), h2.str()}}};
  auto refuse = [&](StringRef kind, const Twine &msg, Operation *at) {
    diag::error(kind,
                "sea-summarize-loops{pair}: loops " + heads + " of program @" +
                    program.getSymName() + " refused: " + msg,
                at->getLoc());
    out.rule["status"] = "refused";
    out.rule["refusal"] = kind.str();
    return failure();
  };
  LoopWritesRefusal why;
  std::optional<LoopWrites> w1 = loopWrites(first, roles, why, claim1);
  if (!w1)
    return refuse(why.kind, why.message, why.at);
  std::optional<LoopWrites> w2 = loopWrites(second, roles, why, claim2);
  if (!w2)
    return refuse(why.kind, why.message, why.at);

  if (prefixLoop)
    return refuse("summarize.pair-prefix-loop",
                  "a sea.loop before the first loop has no summary, or one "
                  "that sea-summarize-loops refuses: the pair program's "
                  "prefix cannot summarize it (docs/design/"
                  "LoopWriteRules.md, Q15)",
                  prefixLoop);

  // pair-chain: one memory, L2's written memory is L1's exit memory
  // (through memory updates between the loops)
  if (!w1->memory || !w2->memory)
    return refuse("summarize.pair-chain",
                  Twine("the ") + (w1->memory ? "second" : "first") +
                      " loop writes no memory (a pair of loops compares the "
                      "bytes both write in one memory)",
                  w1->memory ? second : first);
  Type memTy = first.getHead().getArgument(*w1->memory).getType();
  Value v = second.getIterInit()[*w2->memory];
  if (v.getType() != memTy)
    return refuse("summarize.pair-chain",
                  "the loops write memories of different types", second);
  while (Operation *d = v.getDefiningOp()) {
    Value prev;
    unsigned mems = 0;
    for (Value o : d->getOperands())
      if (isa<MemType>(o.getType())) {
        prev = o;
        ++mems;
      }
    if (mems != 1 || d->getNumResults() != 1)
      return refuse("summarize.pair-chain",
                    "the second loop's written memory does not descend from "
                    "the first loop's exit memory (" +
                        d->getName().getStringRef() + ")",
                    d);
    v = prev;
  }
  auto arg = cast<BlockArgument>(v);
  Block *exitBlk = arg.getOwner();
  bool onlyFirst = !exitBlk->hasNoPredecessors() &&
                   llvm::all_of(exitBlk->getPredecessors(), [&](Block *p) {
                     return p->getTerminator() == first.getOperation();
                   });
  bool passes = onlyFirst;
  for (const LoopWriteExit &e : w1->exits) {
    auto ex = cast<LoopExitOp>(e.op);
    if (first.getExits()[ex.getExit()] == exitBlk &&
        (!e.operand || *e.operand != arg.getArgNumber()))
      passes = false;
  }
  if (!passes)
    return refuse("summarize.pair-chain",
                  "the second loop's written memory does not descend from "
                  "the first loop's exit memory (a block argument of an "
                  "exit block of the first loop that only it reaches, "
                  "passed the written memory by every sea.loop.exit to it)",
                  second);

  // pair-operands: L2's inputs, which B's Inv and body use, are computed
  // before L1 (Theorem P2's x2); its initial state is not used (B's state
  // is fresh)
  {
    DominanceInfo dom(program);
    for (Value o : second.getIns())
      if (!dom.properlyDominates(o, first))
        return refuse("summarize.pair-operands",
                      "an input of the second loop is defined after the "
                      "first loop (the pair program's second iteration "
                      "takes it from before the first loop)",
                      o.getDefiningOp() ? o.getDefiningOp()
                                        : second.getOperation());
  }

  // pair-cfg: G (and W) leave L1 at its sea.loop.next and sea.loop.exit
  // ops; W also leaves L2 at its sea.loop.next ops and enters it from the
  // block L1's exits reach
  auto cfg = [&](const LoopWrites &w, LoopOp l, bool exits) -> std::string {
    if (w.updates.empty())
      return "";
    Block *u = nullptr;
    std::string bad = ghostCfgRefusal(w, u);
    if (bad.empty())
      bad = routeRefusal(l, u, exits);
    return bad;
  };
  if (std::string bad = cfg(*w1, first, true); !bad.empty())
    return refuse("summarize.pair-cfg",
                  "the first loop: " + bad +
                      " (the ghost of pair is threaded through one block "
                      "only; docs/design/LoopWriteRules.md, section 4.3, "
                      "Q11)",
                  first);
  if (writeOnce) {
    if (std::string bad = cfg(*w2, second, false); !bad.empty())
      return refuse("summarize.pair-cfg",
                    "the second loop: " + bad +
                        " (the write-once claim is threaded through one "
                        "block only)",
                    second);
    if (second->getBlock() != exitBlk)
      return refuse("summarize.pair-cfg",
                    "the second loop is not in the block the first loop "
                    "exits to (the write-once claim passes from one loop "
                    "to the other directly)",
                    second);
    for (Block *dest : first.getExits())
      if (!llvm::all_of(dest->getPredecessors(), [&](Block *p) {
            return p->getTerminator() == first.getOperation();
          }))
        return refuse("summarize.pair-cfg",
                      "an exit block of the first loop has another "
                      "predecessor (the write-once claim adds an argument "
                      "to it)",
                      first);
  }

  std::string name = (program.getSymName() + ".pair." + h1 + "." + h2).str();
  if (SymbolTable::lookupSymbolIn(module, name))
    return refuse("summarize.rule-name-clash",
                  "the module has a symbol @" + name + " already", first);

  LoopPairPlan plan;
  plan.programName = name;
  plan.updates = pairUpdates(*w1);
  plan.second = second;
  plan.secondUpdates = pairUpdates(*w2);
  out.plan = std::move(plan);
  out.rule["status"] = "applied";
  out.writes1 = loopWritesJson(*w1);
  out.writes2 = loopWritesJson(*w2);
  warnStateMemorySources(program, h1, *w1);
  warnStateMemorySources(program, h2, *w2);
  // instrument-only makes no pair program
  if (!writeOnce)
    out.rule["pair_program"] = name;
  return success();
}

LogicalResult
checkLoopEffects(ModuleOp module, ProgramOp program, StringRef prefix,
                 LoopOp first, StringRef h1, LoopOp second, StringRef h2,
                 const MemoryRoles &roles, std::optional<unsigned> claim1,
                 std::optional<unsigned> claim2, LoopEffectsOutcome &out) {
  std::string heads = (h1 + "+" + h2).str();
  out.rule = json::Object{{"rule", "effect"},
                          {"heads", json::Array{h1.str(), h2.str()}}};
  auto refuse = [&](StringRef kind, const Twine &msg, Operation *at) {
    diag::error(kind,
                "sea-summarize-loops{effect}: loops " + heads +
                    " of program @" + program.getSymName() + " refused: " + msg,
                at->getLoc());
    out.rule["status"] = "refused";
    out.rule["refusal"] = kind.str();
    return failure();
  };
  LoopWritesRefusal why;
  std::optional<LoopWrites> w1 = loopWrites(first, roles, why, claim1);
  if (!w1)
    return refuse(why.kind, why.message, why.at);
  std::optional<LoopWrites> w2 = loopWrites(second, roles, why, claim2);
  if (!w2)
    return refuse(why.kind, why.message, why.at);

  // each loop: the shape of the effect of one loop (Lemma E's IR checks
  // and the first stage's restrictions)
  for (auto [l, w, which] :
       {std::make_tuple(first, &*w1, "the first loop"),
        std::make_tuple(second, &*w2, "the second loop")}) {
    if (!w->memory)
      return refuse("summarize.effect-exit-memory",
                    Twine(which) + " writes no memory", l);
    for (const LoopWrite &u : w->updates) {
      if (!effectWriteOp(u))
        return refuse("summarize.effect-write-op",
                      "an update other than a sea.store of an integer or a "
                      "sea.memset (" +
                          u.op->getName().getStringRef() + ")",
                      u.op);
    }
    Value mem = l.getHead().getArgument(*w->memory);
    for (const LoopWriteExit &e : w->exits) {
      if (!e.operand)
        return refuse("summarize.effect-exit-memory",
                      "a sea.loop.exit passes no version of the written "
                      "memory",
                      e.op);
      if (e.source != mem)
        return refuse("summarize.effect-exit-writes",
                      "a sea.loop.exit passes a written version of the "
                      "memory, not the head's argument: the exiting "
                      "iteration writes",
                      e.op);
    }
    if (l.getExits().size() != 1 || w->exits.empty())
      return refuse("summarize.effect-loops-chain",
                    Twine(which) +
                        " has not exactly one exit, left by a sea.loop.exit "
                        "(the first stage takes one exit per loop: the trip "
                        "count and the chain pass there)",
                    l);
  }

  // the chain: L2's initial written memory is L1's exit memory itself,
  // used by L2 only
  Block *exitBlk = first.getExits()[0];
  Value m2 = second.getIterInit()[*w2->memory];
  auto arg = dyn_cast<BlockArgument>(m2);
  bool chain = arg && arg.getOwner() == exitBlk && m2.hasOneUse() &&
               llvm::all_of(exitBlk->getPredecessors(), [&](Block *p) {
                 return p->getTerminator() == first.getOperation();
               });
  if (chain)
    for (const LoopWriteExit &e : w1->exits)
      chain &= *e.operand == arg.getArgNumber();
  if (!chain)
    return refuse("summarize.effect-loops-chain",
                  "the second loop's initial written memory is not the first "
                  "loop's exit memory (the argument of its exit block, which "
                  "only the first loop reaches), or that memory has another "
                  "use",
                  second);
  Block *exit2 = second.getExits()[0];
  if (!llvm::all_of(exit2->getPredecessors(), [&](Block *p) {
        return p->getTerminator() == second.getOperation();
      }))
    return refuse("summarize.effect-loops-chain",
                  "the second loop's exit block has another predecessor (the "
                  "trip counts are compared there)",
                  second);

  // L2's operands are computed before L1 (Theorem E-k's x2 and s02): its
  // inputs and every initial state value but the written memory, the
  // other memory components included (Lean's L2 starts from init₂ m, a
  // function of L1's exit memory m only)
  {
    DominanceInfo dom(program);
    SmallVector<Value> ops(second.getIns());
    for (auto [k, iv] : llvm::enumerate(second.getIterInit()))
      if (k != *w2->memory)
        ops.push_back(iv);
    for (Value o : ops)
      if (!dom.properlyDominates(o, first))
        return refuse("summarize.pair-operands",
                      "an input or an initial state value (other than the "
                      "written memory) of the second loop is defined after "
                      "the first loop (Theorem E-k: the second loop's start "
                      "depends on the written memory only)",
                      o.getDefiningOp() ? o.getDefiningOp()
                                        : second.getOperation());
  }
  // one base b for all tiles, and one value function: the same scalar
  // inputs
  if (!w1->updates.empty() && !w2->updates.empty() &&
      first.getIns()[w1->base] != second.getIns()[w2->base])
    return refuse("summarize.effect-loops-base",
                  "the loops' bases are not one SSA value (the tiles of both "
                  "loops are offsets from one base pointer)",
                  second);
  {
    SmallVector<Value> x1 = declArgsOf(first.getIns());
    SmallVector<Value> x2 = declArgsOf(second.getIns());
    if (x1 != x2)
      return refuse("summarize.effect-loops-inputs",
                    "the loops' integer and float inputs are not the same "
                    "values in the same order (value, the tile functions and "
                    "the trip counts of both loops are functions of one "
                    "input)",
                    second);
  }

  // names (a generated rank of the loop is shared, e.g. with pair)
  std::string p = prefix.str();
  for (auto [l, h] : {std::make_pair(first, h1), std::make_pair(second, h2)}) {
    std::string base = p + ".loop." + h.str();
    for (const char *sfx : {".tile.lo", ".tile.len", ".trips.0"})
      if (SymbolTable::lookupSymbolIn(module, base + sfx))
        return refuse("summarize.rule-name-clash",
                      "the module has a symbol @" + base + sfx + " already", l);
    if (Operation *r = SymbolTable::lookupSymbolIn(module, base + ".rank")) {
      auto tag = r->getAttrOfType<DictionaryAttr>(kSummaryGeneratedAttr);
      auto role = tag ? tag.getAs<StringAttr>("role") : StringAttr();
      if (!role || role.getValue() != "rank")
        return refuse("summarize.rule-name-clash",
                      "the module has a symbol @" + base + ".rank already", l);
    }
  }
  if (SymbolTable::lookupSymbolIn(module,
                                  p + ".loop." + h1.str() + ".effect.value"))
    return refuse("summarize.rule-name-clash",
                  "the module has a symbol @" + p + ".loop." + h1 +
                      ".effect.value already",
                  first);

  bool shadow = roles.roleOf(first.getHead().getArgument(*w1->memory)) ==
                MemoryRoles::Role::Shadow;
  out.plan = LoopEffectsPlan{first, second, h1.str(), h2.str(), w1, w2, shadow};
  out.rule["status"] = "applied";
  out.writes1 = loopWritesJson(*w1);
  out.writes2 = loopWritesJson(*w2);
  warnStateMemorySources(program, h1, *w1);
  warnStateMemorySources(program, h2, *w2);
  // the box.set's range check (Sea.boxSet's guard) on a data memory and
  // the program's A-INB under --seam: --check-inb of the program when it
  // accesses a data memory, as for one loop (a shadow written memory's
  // tiles: the sea.loop.nowrap asserts)
  out.rule["rests_on"] = loopRulesCheckInb(program);
  return success();
}

LogicalResult applyLoopEffects(ModuleOp module, ProgramOp program,
                               StringRef prefix, const LoopEffectsPlan &plan,
                               bool summarize, LoopRuleOutcome &out1,
                               LoopRuleOutcome &out2) {
  LoopOp first = plan.first, second = plan.second;
  OpBuilder b(module.getContext());
  Builder ab(module.getContext());
  Type i1 = b.getI1Type(), i8 = b.getI8Type(), i64 = b.getI64Type();
  std::string p = prefix.str();
  auto call = [&](Location loc, StringRef name, Type res, ValueRange args) {
    return CallOp::create(b, loc, TypeRange{res}, name, args, ArrayAttr(),
                          ArrayAttr())
        .getResult(0);
  };
  auto c64 = [&](Location loc, uint64_t v) {
    return ConstOp::create(b, loc, i64, IntegerAttr::get(i64, v)).getResult();
  };
  auto named = [&](StringRef n, Location loc) { return obligationLoc(n, loc); };
  // the manifest's arguments of a value list
  auto argsJson = [&](StringRef from, ValueRange vs) {
    json::Array a;
    for (auto [k, v] : llvm::enumerate(vs))
      if (isDeclArgType(v.getType()))
        a.push_back(json::Object{{"from", from.str()},
                                 {"index", unsigned(k)},
                                 {"type", typeText(v.getType())}});
    return a;
  };
  auto declare = [&](LoopRuleOutcome &out, StringRef head, StringRef name,
                     StringRef role, ArrayRef<Type> in, Type res,
                     json::Array fnArgs, std::optional<unsigned> exit) {
    OpBuilder::InsertionGuard g(b);
    b.setInsertionPointToEnd(module.getBody());
    auto fn =
        FuncOp::create(b, program.getLoc(), name, b.getFunctionType(in, {res}),
                       b.getStringAttr("private"), ArrayAttr(), ArrayAttr());
    SmallVector<NamedAttribute> tag{
        ab.getNamedAttr("program", program.getSymNameAttr()),
        ab.getNamedAttr("head", ab.getStringAttr(head)),
        ab.getNamedAttr("role", ab.getStringAttr(role))};
    if (exit)
      tag.push_back(ab.getNamedAttr("exit", ab.getI64IntegerAttr(*exit)));
    fn->setAttr(kSummaryGeneratedAttr, ab.getDictionaryAttr(tag));
    json::Object o{{"name", name.str()},
                   {"role", role.str()},
                   {"args", std::move(fnArgs)},
                   {"omitted", json::Array()}};
    if (exit)
      o["exit"] = *exit;
    out.functions.push_back(std::move(o));
    ++out.declared;
  };

  struct Loop {
    LoopOp l;
    std::string head, base;
    const LoopWrites *w;
    LoopRuleOutcome *out;
  };
  Loop loops[2] = {{first, plan.h1, p + ".loop." + plan.h1, &*plan.w1, &out1},
                   {second, plan.h2, p + ".loop." + plan.h2, &*plan.w2, &out2}};
  // x: the scalar inputs (one list for both loops, checked)
  SmallVector<Value> xOut = declArgsOf(first.getIns());
  SmallVector<Type> xTypes;
  for (Value v : xOut)
    xTypes.push_back(v.getType());
  std::string valueName = loops[0].base + ".effect.value";
  auto tileLo = [&](unsigned j) { return loops[j].base + ".tile.lo"; };
  auto tileLen = [&](unsigned j) { return loops[j].base + ".tile.len"; };
  auto rankOf = [&](unsigned j) { return loops[j].base + ".rank"; };
  auto tripsOf = [&](unsigned j) { return loops[j].base + ".trips.0"; };

  // declarations
  {
    json::Array insArgs = argsJson("ins", first.getIns());
    json::Array rArgs{json::Object{{"from", "rank"}, {"type", "i64"}}};
    for (const json::Value &v : insArgs)
      rArgs.push_back(v);
    SmallVector<Type> rTypes{i64};
    llvm::append_range(rTypes, xTypes);
    json::Array vArgs{json::Object{{"from", "offset"}, {"type", "i64"}}};
    for (const json::Value &v : insArgs)
      vArgs.push_back(v);
    declare(out1, plan.h1, valueName, "effect.value", rTypes, i8,
            std::move(vArgs), std::nullopt);
    for (unsigned j = 0; j < 2; ++j) {
      Loop &L = loops[j];
      declare(*L.out, L.head, tileLo(j), "tile.lo", rTypes, i64,
              json::Array(rArgs), std::nullopt);
      declare(*L.out, L.head, tileLen(j), "tile.len", rTypes, i64,
              json::Array(rArgs), std::nullopt);
      if (!SymbolTable::lookupSymbolIn(module, rankOf(j))) {
        SmallVector<Type> st;
        json::Array sArgs = argsJson("state", L.l.getIterInit());
        for (Value v : declArgsOf(L.l.getIterInit()))
          st.push_back(v.getType());
        llvm::append_range(st, xTypes);
        for (const json::Value &v : insArgs)
          sArgs.push_back(v);
        declare(*L.out, L.head, rankOf(j), "rank", st, i64, std::move(sArgs),
                std::nullopt);
      }
      SmallVector<Type> tt(xTypes);
      json::Array tArgs(insArgs);
      for (auto [k, t] : llvm::enumerate(L.l.getExits()[0]->getArgumentTypes()))
        if (isDeclArgType(t)) {
          tt.push_back(t);
          tArgs.push_back(json::Object{
              {"from", "exit"}, {"index", unsigned(k)}, {"type", typeText(t)}});
        }
      declare(*L.out, L.head, tripsOf(j), "trips", tt, i64, std::move(tArgs),
              0u);
    }
  }

  // before each loop: rank(s0) == 0; before L1 also lo0, before L2 the
  // end of the range (T = trips_1(x, v1))
  Block *exitBlk = first.getExits()[0];
  SmallVector<Value> v1 = declArgsOf(exitBlk->getArguments());
  Value lo0, end;
  for (unsigned j = 0; j < 2; ++j) {
    Loop &L = loops[j];
    Location loc = L.l.getLoc();
    b.setInsertionPoint(L.l);
    SmallVector<Value> a = declArgsOf(L.l.getIterInit());
    llvm::append_range(a, xOut);
    Value r0 = call(loc, rankOf(j), i64, a);
    Value ok = ICmpOp::create(b, loc, ICmpPredicate::eq, r0, c64(loc, 0));
    auto ra = AssertOp::create(b, named(kLoopRankInitName, loc), ok);
    L.out->outerAsserts.push_back({ra, "rank.init"});
    if (j == 0) {
      if (summarize) {
        SmallVector<Value> la{c64(loc, 0)};
        llvm::append_range(la, xOut);
        lo0 = call(loc, tileLo(0), i64, la);
      }
    } else {
      SmallVector<Value> ta(xOut);
      llvm::append_range(ta, v1);
      Value T = call(loc, tripsOf(0), i64, ta);
      SmallVector<Value> ea{T};
      llvm::append_range(ea, xOut);
      if (summarize)
        end = call(loc, tileLo(0), i64, ea);
      // after L2: its trip count is L1's (L2's exit block, which only L2
      // reaches, sees L1's exit values)
      Block *exit2 = L.l.getExits()[0];
      b.setInsertionPointToStart(exit2);
      Location el = L.l.getLoc();
      SmallVector<Value> t2(xOut);
      llvm::append_range(t2, declArgsOf(exit2->getArguments()));
      Value T2 = call(el, tripsOf(1), i64, t2);
      Value same = ICmpOp::create(b, el, ICmpPredicate::eq, T2, T);
      auto ta2 = AssertOp::create(b, named(kLoopTripsName, el), same);
      L.out->outerAsserts.push_back({ta2, "trips"});
    }
  }

  // in each body
  for (unsigned j = 0; j < 2; ++j) {
    Loop &L = loops[j];
    LoopOp l = L.l;
    Location loc = l.getLoc();
    Block &hb = l.getHead();
    SmallVector<Value> x = declArgsOf(l.getInArgs());
    Value bArg = l.getInArgs()[L.w->base];
    b.setInsertionPointToStart(&hb);
    SmallVector<Value> sa = declArgsOf(l.getStateArgs());
    llvm::append_range(sa, x);
    Value r = call(loc, rankOf(j), i64, sa);
    auto tileAt = [&](unsigned k, Location at, Value rr) {
      SmallVector<Value> ta{rr};
      llvm::append_range(ta, x);
      return std::make_pair(call(at, tileLo(k), i64, ta),
                            call(at, tileLen(k), i64, ta));
    };
    auto [lo, len] = tileAt(j, loc, r);
    // within, after each update (footprint's formula)
    Instrumenter ins(l);
    for (const LoopWrite &u : L.w->updates) {
      Location ul = u.op->getLoc();
      ins.b.setInsertionPointAfter(u.op);
      OpBuilder &ib = ins.b;
      Value o = ins.offset(u, ul);
      Value ln = ins.length(u, ul);
      Value ok = withinTest(ib, ul, o, ln, lo, len, plan.shadow, bArg, u.ptr);
      auto a = AssertOp::create(ib, named(kLoopWithinName, ul), ok);
      L.out->assertRoles[a] = "within";
    }
    SmallVector<Operation *> terms;
    for (Block &blk : l.getBody())
      if (isa<LoopNextOp, LoopExitOp>(blk.getTerminator()))
        terms.push_back(blk.getTerminator());
    for (Operation *t : terms) {
      Location tl = t->getLoc();
      b.setInsertionPoint(t);
      if (auto next = dyn_cast<LoopNextOp>(t)) {
        if (plan.shadow && j == 0) {
          // a shadow memory: both tiles of round r stay below offset
          // 2^64, absolutely (the adjacency premise of
          // two_loop_effect_count_shadow), checked at L1's sea.loop.next
          // as adjacency is, before the value assert reads the tile
          auto [lo2, len2] = tileAt(1, tl, r);
          auto na = AssertOp::create(
              b, named(kLoopNoWrapName, tl),
              AndOp::create(b, tl, tileNoWrap(b, tl, bArg, lo, len),
                            tileNoWrap(b, tl, bArg, lo2, len2)));
          L.out->assertRoles[na] = "nowrap";
        }
        // value: every byte of the tile holds value(lo + t)
        Value m1 = next.getValues()[*L.w->memory];
        auto box = BoxAllOp::create(b, tl, i1, ValueRange{len},
                                    b.getDenseI64ArrayAttr({0}),
                                    b.getDenseI64ArrayAttr({1}));
        Block *body = new Block;
        box.getBody().push_back(body);
        Value tv = body->addArgument(i64, tl);
        {
          OpBuilder::InsertionGuard g(b);
          b.setInsertionPointToStart(body);
          Value e = AddOp::create(b, tl, lo, tv, UnitAttr());
          Value q = PtrAddOp::create(b, tl, bArg.getType(), bArg, e);
          Value xv = LoadOp::create(b, tl, i8, m1, q, IntegerAttr());
          Value want8 = callValue(b, tl, valueName, e, x);
          YieldOp::create(b, tl,
                          ICmpOp::create(b, tl, ICmpPredicate::eq, xv, want8));
        }
        auto va =
            AssertOp::create(b, named(kLoopValueName, tl), box.getResult());
        L.out->assertRoles[va] = "value";
        // exact numbering: rank(s') == r + 1, without wrap
        SmallVector<Value> na = declArgsOf(next.getValues());
        llvm::append_range(na, x);
        Value r1 = call(tl, rankOf(j), i64, na);
        Value rp = AddOp::create(b, tl, r, c64(tl, 1), UnitAttr());
        Value step = AndOp::create(
            b, tl, ICmpOp::create(b, tl, ICmpPredicate::eq, r1, rp),
            ICmpOp::create(b, tl, ICmpPredicate::ugt, rp, r));
        auto sa2 = AssertOp::create(b, named(kLoopRankStepName, tl), step);
        L.out->assertRoles[sa2] = "rank.step";
        if (j == 0) {
          // adjacency: L1(r), L2(r), L1(r + 1), each sum without wrap
          auto [lo2, len2] = tileAt(1, tl, r);
          SmallVector<Value> na1{rp};
          llvm::append_range(na1, x);
          Value loN = call(tl, tileLo(0), i64, na1);
          Value e1 = AddOp::create(b, tl, lo, len, UnitAttr());
          Value e2 = AddOp::create(b, tl, lo2, len2, UnitAttr());
          Value c1 = AndOp::create(
              b, tl, ICmpOp::create(b, tl, ICmpPredicate::eq, lo2, e1),
              ICmpOp::create(b, tl, ICmpPredicate::uge, e1, lo));
          Value c2 = AndOp::create(
              b, tl, ICmpOp::create(b, tl, ICmpPredicate::eq, loN, e2),
              ICmpOp::create(b, tl, ICmpPredicate::uge, e2, lo2));
          auto aa = AssertOp::create(b, named(kLoopAdjacentName, tl),
                                     AndOp::create(b, tl, c1, c2));
          L.out->assertRoles[aa] = "adjacent";
        }
        continue;
      }
      auto exit = cast<LoopExitOp>(t);
      SmallVector<Value> ta(x);
      llvm::append_range(ta, declArgsOf(exit.getValues()));
      Value T = call(tl, tripsOf(j), i64, ta);
      auto tr =
          AssertOp::create(b, named(kLoopTripsName, tl),
                           ICmpOp::create(b, tl, ICmpPredicate::eq, r, T));
      L.out->assertRoles[tr] = "trips";
    }
  }

  if (!summarize)
    return success();
  // the summarizer's box.set at L2's exit
  LoopEffectPlan ep;
  ep.memory = *plan.w2->memory;
  ep.base = plan.w2->base;
  ep.valueName = valueName;
  // the exit ops as they are now (a per-loop rule may have rebuilt them;
  // the operand of the written memory is unchanged: checked, one exit)
  unsigned memOperand = *plan.w2->exits.front().operand;
  for (Block &blk : second.getBody())
    if (isa<LoopExitOp>(blk.getTerminator()))
      ep.exitOperand[blk.getTerminator()] = memOperand;
  ep.multiM0 = first.getIterInit()[*plan.w1->memory];
  ep.multiBase = first.getIns()[plan.w1->base];
  ep.multiLo0 = lo0;
  ep.multiEnd = end;
  ep.multiIns = xOut;
  out2.effect = std::move(ep);
  return success();
}

LogicalResult addPairWriteOnce(LoopOp first, const LoopPairPlan &plan,
                               LoopRuleOutcome &out1, LoopRuleOutcome &out2) {
  LoopOp second = plan.second;
  if (plan.updates.empty())
    return postconditionFailed("sea-summarize-loops",
                               "a pair of loops without updates of the first",
                               first.getOperation());
  OpBuilder b(first);
  Location loc = first.getLoc();
  Type i8 = b.getI8Type();
  Type memTy = plan.updates.front().op->getResult(0).getType();
  Value z8 = ConstOp::create(b, loc, i8, IntegerAttr::get(i8, 0));
  Value w0 = MemConstOp::create(b, loc, memTy, z8, b.getUnitAttr()).getResult();
  unsigned n1 = threadWriteOnce(first, plan.updates, w0, /*exits=*/true, out1);
  Value w1 = second->getBlock()->getArguments().back();
  unsigned n2 =
      threadWriteOnce(second, plan.secondUpdates, w1, /*exits=*/false, out2);
  if (n1 != plan.updates.size() || n2 != plan.secondUpdates.size())
    return postconditionFailed("sea-summarize-loops",
                               "a listed update of the written memory got "
                               "no write-once assert",
                               first.getOperation());
  return success();
}

namespace {

/// The value the summary region `r` (one block, pure integer and float ops, a
/// sea.yield) gives on `args`, its ops cloned at the builder's insertion
/// point.
Value applyRegion(OpBuilder &b, Region &r, ValueRange args) {
  IRMapping map;
  Block &blk = r.front();
  map.map(blk.getArguments(), args);
  for (Operation &op : blk.without_terminator())
    b.clone(op, map);
  return map.lookup(cast<YieldOp>(blk.getTerminator()).getValue());
}

} // namespace

FailureOr<ProgramOp> buildPairProgram(ModuleOp module, ProgramOp program,
                                      LoopOp loop, const LoopPairPlan &plan,
                                      PairProgramInfo &info) {
  const bool two = bool(plan.second);
  IRMapping pmap;
  auto q = cast<ProgramOp>(program->clone(pmap));
  q.setSymName(plan.programName);
  module.getBody()->getOperations().insertAfter(program->getIterator(), q);
  auto L = cast<LoopOp>(pmap.lookup(loop.getOperation()));
  // B's loop: the same one, or L2 (only L1's exits reach it: it goes with
  // them)
  auto L2 =
      two ? cast<LoopOp>(pmap.lookup(LoopOp(plan.second).getOperation())) : L;
  const SmallVector<LoopPairUpdate> &bUpdates =
      two ? plan.secondUpdates : plan.updates;
  Region &region = q.getBody();
  Block *pre = L->getBlock();
  Location loc = L.getLoc();
  OpBuilder b(q.getContext());
  Type i8 = b.getI8Type(), i64 = b.getI64Type(), i1 = b.getI1Type();
  SmallVector<Value> x(L.getIns()), x2(L2.getIns());
  SmallVector<Value> xInts = declArgsOf(x);

  uint64_t nextSite = 0;
  q.walk([&](NondetSiteOpInterface s) {
    if (std::optional<uint64_t> n = s.getSite())
      nextSite = std::max<uint64_t>(nextSite, *n + 1);
  });
  // the body's site ops, in order: renumbered in each copy
  auto siteOpsOf = [&](LoopOp l, std::vector<uint64_t> &sites) {
    SmallVector<Operation *> ops;
    l.getBody().walk([&](NondetSiteOpInterface s) {
      if (std::optional<uint64_t> n = s.getSite()) {
        ops.push_back(s);
        sites.push_back(*n);
      }
    });
    return ops;
  };
  SmallVector<Operation *> aSiteOps = siteOpsOf(L, info.bodySites);
  SmallVector<Operation *> bSiteOps =
      two ? siteOpsOf(L2, info.secondBodySites) : aSiteOps;
  // the roles of the copied state: a Shadow component gets an arbitrary
  // shadow memory, as the summary's havoc (docs/design/ShadowMemories.md,
  // section 11); the copy keeps every class's role
  MemoryRoles roles(program.getOperation());
  auto fresh = [&](LoopOp l, StringRef name, std::vector<uint64_t> &sites) {
    SmallVector<Value> st;
    // l is the copy's loop; the original's state args carry the roles
    LoopOp orig = l == L ? loop : LoopOp(plan.second);
    for (auto [k, t] : llvm::enumerate(l.getIterInit().getTypes())) {
      sites.push_back(nextSite);
      IntegerAttr site = b.getI64IntegerAttr(nextSite++);
      if (isa<MemType>(t)) {
        auto mn = MemNondetOp::create(b, loc, t, b.getStringAttr(name), site,
                                      ArrayAttr());
        if (roles.roleOf(orig.getStateArgs()[k]) == MemoryRoles::Role::Shadow)
          mn.setShadow(true);
        st.push_back(mn);
      } else
        st.push_back(NondetOp::create(b, loc, t, b.getStringAttr(name), site,
                                      ArrayAttr()));
    }
    return st;
  };
  auto invOf = [&](LoopOp l, ValueRange s, ValueRange ins) {
    SmallVector<Value> args(s);
    llvm::append_range(args, ins);
    return applyRegion(b, l.getInv(), args);
  };
  // a copy of the body at the end of the program's region, its sites
  // renumbered; the copy's head
  auto copyBody = [&](LoopOp l, ArrayRef<Operation *> siteOps, IRMapping &map,
                      std::vector<uint64_t> &sites) {
    l.getBody().cloneInto(&region, region.end(), map);
    for (Operation *op : siteOps) {
      sites.push_back(nextSite);
      map.lookup(op)->setAttr("site", b.getI64IntegerAttr(nextSite++));
    }
    return map.lookup(&l.getHead());
  };
  auto copyOf = [&](IRMapping &map, Value v) {
    return map.lookupOrDefault(pmap.lookupOrDefault(v));
  };
  auto lengthOf = [&](IRMapping &map, const LoopPairUpdate &up, Location ul) {
    LoopPairUpdate c = up;
    if (up.length)
      c.length = copyOf(map, up.length);
    return pairLength(b, c, ul);
  };
  // the copy's sea.loop.next and sea.loop.exit ops, with the blocks of
  // `l` they end
  auto terminatorsOf = [&](LoopOp l, IRMapping &map) {
    SmallVector<std::pair<Block *, Operation *>> ts;
    for (Block &blk : l.getBody())
      if (isa<LoopNextOp, LoopExitOp>(blk.getTerminator()))
        ts.push_back({&blk, map.lookup(&blk)->getTerminator()});
    return ts;
  };

  // A: a fresh state with Inv, one iteration that marks its writes in G
  b.setInsertionPoint(L);
  SmallVector<Value> sa = fresh(L, "sea.pair.a.state", info.aFresh);
  AssumeOp::create(b, loc, invOf(L, sa, x));
  IRMapping amap;
  Block *aHead = copyBody(L, aSiteOps, amap, info.aSites);
  {
    SmallVector<Value> ops(sa);
    llvm::append_range(ops, x);
    // the loop's block keeps its ids (on the loop op, its terminator)
    BrOp::create(b, loc, ops, aHead)
        ->setDiscardableAttrs(L->getDiscardableAttrDictionary());
  }
  // G: unmarked at the top of A, the last mark after the updates (in one
  // block U of the body)
  Value g0, g;
  Block *u = nullptr;
  if (!plan.updates.empty()) {
    Operation *first =
        copyOf(amap, plan.updates.front().op->getResult(0)).getDefiningOp();
    auto memTy = cast<MemType>(first->getResult(0).getType());
    u = pmap.lookup(plan.updates.front().op->getBlock());
    b.setInsertionPointToStart(aHead);
    Value z8 = ConstOp::create(b, loc, i8, IntegerAttr::get(i8, 0));
    g0 = g = MemConstOp::create(b, loc, memTy, z8, b.getUnitAttr()).getResult();
    b.setInsertionPointToStart(first->getBlock());
    Value one8 = ConstOp::create(b, loc, i8, IntegerAttr::get(i8, 1));
    for (const LoopPairUpdate &up : plan.updates) {
      Operation *op = copyOf(amap, up.op->getResult(0)).getDefiningOp();
      Location ul = op->getLoc();
      b.setInsertionPointAfter(op);
      Value l = lengthOf(amap, up, ul);
      g = MemSetOp::create(b, ul, memTy, g, copyOf(amap, up.ptr), one8, l,
                           b.getUnitAttr(), IntegerAttr(), UnitAttr())
              .getResult();
    }
  }

  // B: a fresh state with Inv (and, for the same loop, a larger rank), one
  // iteration whose writes are checked against G
  Block *bEntry = new Block;
  region.push_back(bEntry);
  Value gb = g ? bEntry->addArgument(g.getType(), loc) : Value();
  {
    DominanceInfo dom(L);
    for (auto [blk, t] : terminatorsOf(L, amap)) {
      b.setInsertionPoint(t);
      Operation *nt;
      if (isa<LoopNextOp>(t) || two) {
        // the marks reach it (U dominates it) or none does (routeRefusal)
        SmallVector<Value> gs;
        if (g)
          gs.push_back(dom.dominates(u, blk) ? g : g0);
        nt = BrOp::create(b, t->getLoc(), gs, bEntry);
      } else {
        // an exiting iteration has no later one
        nt = UnreachableOp::create(b, t->getLoc());
      }
      nt->setDiscardableAttrs(t->getDiscardableAttrDictionary());
      t->erase();
    }
  }
  b.setInsertionPointToEnd(bEntry);
  SmallVector<Value> sb = fresh(L2, "sea.pair.b.state", info.bFresh);
  AssumeOp::create(b, loc, invOf(L2, sb, x2));
  if (!two) {
    auto rankOf = [&](ValueRange s) {
      SmallVector<Value> args = declArgsOf(s);
      llvm::append_range(args, xInts);
      return CallOp::create(b, loc, TypeRange{i64}, plan.rankName, args,
                            ArrayAttr(), ArrayAttr())
          .getResult(0);
    };
    Value ra = rankOf(sa);
    Value rb = rankOf(sb);
    AssumeOp::create(b, loc,
                     ICmpOp::create(b, loc, ICmpPredicate::ult, ra, rb));
  }
  IRMapping bmap;
  Block *bHead = copyBody(L2, bSiteOps, bmap, info.bSites);
  Operation *entryBr = nullptr;
  {
    b.setInsertionPointToEnd(bEntry);
    SmallVector<Value> ops(sb);
    llvm::append_range(ops, x2);
    entryBr = BrOp::create(b, loc, ops, bHead);
  }
  for (const LoopPairUpdate &up : bUpdates) {
    if (!gb)
      break;
    Operation *op = copyOf(bmap, up.op->getResult(0)).getDefiningOp();
    Location ul = op->getLoc();
    b.setInsertionPoint(op);
    Value l = lengthOf(bmap, up, ul);
    Value ptr = copyOf(bmap, up.ptr);
    auto box =
        BoxAllOp::create(b, ul, i1, ValueRange{l}, b.getDenseI64ArrayAttr({0}),
                         b.getDenseI64ArrayAttr({1}));
    Block *body = new Block;
    box.getBody().push_back(body);
    Value t = body->addArgument(i64, ul);
    {
      OpBuilder::InsertionGuard guard(b);
      b.setInsertionPointToStart(body);
      Value z8 = ConstOp::create(b, ul, i8, IntegerAttr::get(i8, 0));
      Value qp = PtrAddOp::create(b, ul, ptr.getType(), ptr, t);
      Value v = LoadOp::create(b, ul, i8, gb, qp, IntegerAttr());
      Value e = ICmpOp::create(b, ul, ICmpPredicate::eq, v, z8);
      YieldOp::create(b, ul, e);
    }
    auto a = AssertOp::create(b, obligationLoc(kPairDisjointName, ul),
                              box.getResult());
    info.disjoint.push_back(a);
  }
  for (auto [blk, t] : terminatorsOf(L2, bmap)) {
    b.setInsertionPoint(t);
    HaltOp::create(b, t->getLoc())
        ->setDiscardableAttrs(t->getDiscardableAttrDictionary());
    t->erase();
  }
  // block ids (when the program has them): A's blocks keep the body's
  // (the loop goes), B's get derived ones, `<id>.b`, and B's entry one
  // derived from the loop's block
  if (llvm::any_of(region, [](Block &blk) { return bool(blockIdsOf(&blk)); })) {
    BlockIdNamer namer(q);
    BlockIdNamer::set(entryBr, namer.derive(pre, "pb"));
    for (Block &blk : L2.getBody()) {
      Operation *t = bmap.lookup(&blk)->getTerminator();
      ArrayAttr ids = blockIdsOf(t->getBlock());
      if (!ids)
        continue;
      SmallVector<Attribute> renamed;
      for (Attribute id : ids)
        renamed.push_back(
            namer.fresh((cast<StringAttr>(id).getValue() + ".b").str()));
      t->setAttr(kBlockIdsAttr, ArrayAttr::get(q.getContext(), renamed));
    }
  }

  // the loop goes; so do the blocks that only its exits reach (L2 among
  // them, for two loops)
  b.setInsertionPoint(L);
  L->erase();
  llvm::SmallPtrSet<Block *, 32> reach;
  SmallVector<Block *> work{&region.front()};
  reach.insert(&region.front());
  while (!work.empty())
    for (Block *succ : work.pop_back_val()->getSuccessors())
      if (reach.insert(succ).second)
        work.push_back(succ);
  SmallVector<Block *> dead;
  for (Block &blk : region)
    if (!reach.contains(&blk))
      dead.push_back(&blk);
  for (Block *blk : dead)
    blk->dropAllReferences();
  for (Block *blk : dead) {
    blk->dropAllDefinedValueUses();
    blk->erase();
  }
  return q;
}

} // namespace sea
