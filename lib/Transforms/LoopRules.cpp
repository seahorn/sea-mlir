// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- LoopRules.cpp - footprint, distinct, effect, pair on a sea.loop ---===//
//
// The loop write rules footprint (docs/design/LoopWriteRules.md, section
// 4.1), distinct (section 4.3, "distinct"), effect of one loop (section
// 4.2) and pair of one loop (section 4.3), applied by
// sea-summarize-loops to the loops a client names, before the loop is
// summarized: the asserts are in the loop body, so they are claims about
// the original loop, checked for one arbitrary iteration once the loop is
// summarized, or on bounded runs of the instrumented program (`P'`,
// instrument-only).
//
// footprint. Declarations @<p>.loop.<h>.fp.lo / .fp.len over the integer
// state components and the integer inputs, returning i64, called once at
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
// @<p>.loop.<h>.effect.value ((e: i64, integer inputs) -> i8) and
// .effect.count.<j> per exit j ((integer inputs, integer exit values of j)
// -> i64), and the obligations of Lemma E (sea-bed, tile_effect):
//
//   at each sea.loop.next (memory m', state s'):
//     assert box.all (t) = (0) to (len)
//              { load m'[ptr.add(b, lo + t)] == value(lo + t, x) }
//                                                     sea.loop.value
//     assert lo(s', x) == lo + len and lo + len uge lo  sea.loop.tile
//   at each sea.loop.exit j (integer values v):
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
// check that every exit passes the head's memory argument
// (summarize.effect-exit-writes); hclean (the tile at next holds no pointer
// pieces) the summary refusal summarize.mem-pointer-pieces (no pointer
// store in the program, so no memory holds pieces) with the updates
// restricted to integer memsets (summarize.effect-write-op); one memory
// component, summarize.effect-other-memory. KeepsTable of the summary (no
// allocation in the body) is the sea.loop verifier's. No fixed trip count
// is needed: the count function is of the exit values.
//
// pair (one loop, section 4.3). A declaration @<p>.loop.<h>.rank over the
// integer state components and the integer inputs (-> i64), called at the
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
// The restrictions of the first stage (section 1.2, use 1): the updates
// are sea.memset of a constant length with offsets that are functions of
// the head's arguments (summarize.write-not-state); every exit passes the
// written memory (summarize.effect-exit-memory otherwise, also for a loop
// that writes none).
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

SmallVector<Value> integersOf(ValueRange vs) {
  SmallVector<Value> out;
  for (Value v : vs)
    if (isa<IntegerType>(v.getType()))
      out.push_back(v);
  return out;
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

} // namespace

Value buildEffectLo0(OpBuilder &b, const LoopEffectPlan &plan, LoopOp loop) {
  SmallVector<Value> args = integersOf(loop.getIterInit());
  llvm::append_range(args, integersOf(loop.getIns()));
  return CallOp::create(b, loop.getLoc(), TypeRange{b.getI64Type()},
                        plan.loName, args, ArrayAttr(), ArrayAttr())
      .getResult(0);
}

Value buildEffectSet(OpBuilder &b, Location loc, const LoopEffectPlan &plan,
                     unsigned exit, Value m0, Value base, Value lo0,
                     ValueRange ins, ValueRange exitValues) {
  Type i64 = b.getI64Type();
  SmallVector<Value> insInts = integersOf(ins);
  SmallVector<Value> args(insInts);
  llvm::append_range(args, integersOf(exitValues));
  Value count = CallOp::create(b, loc, TypeRange{i64}, plan.countNames[exit],
                               args, ArrayAttr(), ArrayAttr())
                    .getResult(0);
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
  YieldOp::create(b, loc, callValue(b, loc, plan.valueName, e, insInts));
  return set.getResult();
}

LogicalResult applyLoopRules(ModuleOp module, ProgramOp program, LoopOp loop,
                             StringRef head, const LoopRuleRequest &request,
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
  std::optional<LoopWrites> writes = loopWrites(loop, roles, why);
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

  // distinct and effect need offsets and lengths that are functions of
  // the head's arguments (LoopWrite::fromState)
  SmallVector<StringRef, 2> needState;
  if (req.distinct)
    needState.push_back("distinct");
  if (req.effect)
    needState.push_back("effect");
  if (req.pair)
    needState.push_back("pair");
  if (!needState.empty())
    for (const LoopWrite &u : writes->updates)
      if (!u.fromState)
        return refuseAll("summarize.write-not-state",
                         "a write's offset or length is not a function of "
                         "the head's arguments (it reads memory, a nondet "
                         "site, a region or a block argument of the body)",
                         u.op, needState);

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
      if (!isa<MemSetOp>(u.op) || !u.constantLength)
        return refuseAll(
            "summarize.effect-write-op",
            "an update other than a sea.memset of constant length (" +
                u.op->getName().getStringRef() +
                "; the first stage takes the tiled fill of "
                "docs/design/LoopWriteRules.md, section 1.2, use 1)",
            u.op, {"effect"});
    for (unsigned k = 0; k < nIter; ++k)
      if (k != *writes->memory &&
          isa<MemType>(headBlk.getArgument(k).getType()))
        return refuseAll("summarize.effect-other-memory",
                         "state component " + Twine(k) +
                             " is a memory besides the written one "
                             "(component " +
                             Twine(*writes->memory) + ")",
                         loop, {"effect"});
    Value mem = headBlk.getArgument(*writes->memory);
    for (const LoopWriteExit &e : writes->exits) {
      if (!e.operand)
        return refuseAll("summarize.effect-exit-memory",
                         "a sea.loop.exit passes no version of the written "
                         "memory (the effect replaces that value)",
                         e.op, {"effect"});
      if (e.op->getOperand(*e.operand) != mem)
        return refuseAll("summarize.effect-exit-writes",
                         "a sea.loop.exit passes a written version of the "
                         "memory, not the head's argument: the exiting "
                         "iteration writes",
                         e.op, {"effect"});
    }
  }

  std::string base = program.getSymName().str() + ".loop." + head.str();
  std::string loName = base + ".fp.lo", lenName = base + ".fp.len";
  std::string valueName = base + ".effect.value";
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

  // the manifest's writes
  if (writes->memory) {
    out.hasWrites = true;
    out.writes["memory"] = *writes->memory;
    if (!writes->updates.empty())
      out.writes["base"] = writes->base;
    json::Array ups;
    for (const LoopWrite &u : writes->updates) {
      json::Object o{{"op", u.op->getName().getStringRef().str()}};
      addLoc(o, u.op->getLoc());
      ups.push_back(std::move(o));
    }
    out.writes["updates"] = std::move(ups);
  }

  Instrumenter ins(loop);
  OpBuilder &b = ins.b;
  Location loc = loop.getLoc();
  Type i1 = b.getI1Type(), i64 = b.getI64Type(), i8 = b.getI8Type();
  unsigned asserts = 0;
  size_t want = writes->updates.size() *
                (unsigned(req.footprint) + unsigned(req.distinct));

  // the integer head arguments (state, then inputs) and their manifest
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
    if (isa<IntegerType>(a.getType())) {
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
      Value d = SubOp::create(b, ul, o, lo, UnitAttr());
      Value zero = ICmpOp::create(b, ul, ICmpPredicate::eq, l, ins.c64(ul, 0));
      Value start = ICmpOp::create(b, ul, ICmpPredicate::ule, d, len);
      Value room = SubOp::create(b, ul, len, d, UnitAttr());
      Value fits = ICmpOp::create(b, ul, ICmpPredicate::ule, l, room);
      Value both = AndOp::create(b, ul, start, fits);
      Value ok = OrOp::create(b, ul, zero, both);
      auto a = AssertOp::create(
          b, NameLoc::get(b.getStringAttr(kLoopWithinName), ul), ok);
      out.assertRoles[a] = "within";
      ++asserts;
    }
    out.rules.push_back(ruleJson("footprint", "applied"));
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
        auto a = AssertOp::create(
            b, NameLoc::get(b.getStringAttr(kLoopDistinctName), ul),
            box.getResult());
        out.assertRoles[a] = "distinct";
        ++asserts;
        ghost = MemSetOp::create(b, ul, memTy, ghost, u.ptr, one8, l,
                                 b.getUnitAttr(), IntegerAttr(), UnitAttr())
                    .getResult();
      }
    }
    json::Object o = ruleJson("distinct", "applied");
    // Theorem D's no-wrap premise: each update's range check, A-INB of
    // this program (sea-vc --check-inb on it)
    o["rests_on"] = json::Array{json::Object{
        {"program", program.getSymName().str()}, {"check", "check-inb"}}};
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
        if (isa<IntegerType>(t)) {
          ct.push_back(t);
          cargs.push_back(std::move(o));
        } else {
          commit.push_back(std::move(o));
        }
      }
      declare(name, "effect.count", ct, i64, std::move(cargs),
              std::move(commit), unsigned(j));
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
          YieldOp::create(b, tl, eq);
        }
        auto va = AssertOp::create(
            b, NameLoc::get(b.getStringAttr(kLoopValueName), tl),
            box.getResult());
        out.assertRoles[va] = "value";
        // tile: the next tile starts where this one ends, without wrap
        SmallVector<Value> nextArgs = integersOf(next.getValues());
        llvm::append_range(nextArgs, insInts);
        Value lo1 = ins.call(tl, loName, nextArgs);
        Value end = AddOp::create(b, tl, lo, len, UnitAttr());
        Value adj = ICmpOp::create(b, tl, ICmpPredicate::eq, lo1, end);
        Value nw = ICmpOp::create(b, tl, ICmpPredicate::uge, end, lo);
        Value ok = AndOp::create(b, tl, adj, nw);
        auto ta = AssertOp::create(
            b, NameLoc::get(b.getStringAttr(kLoopTileName), tl), ok);
        out.assertRoles[ta] = "tile";
        asserts += 2;
        want += 2;
        continue;
      }
      auto exit = cast<LoopExitOp>(t);
      SmallVector<Value> cargs(insInts);
      llvm::append_range(cargs, integersOf(exit.getValues()));
      Value cnt = ins.call(tl, countNames[exit.getExit()], cargs);
      Value ok = ICmpOp::create(b, tl, ICmpPredicate::eq, cnt, lo);
      auto ca = AssertOp::create(
          b, NameLoc::get(b.getStringAttr(kLoopCountName), tl), ok);
      out.assertRoles[ca] = "count";
      ++asserts;
      ++want;
    }

    LoopEffectPlan plan;
    plan.memory = *writes->memory;
    plan.base = writes->base;
    plan.loName = loName;
    plan.valueName = valueName;
    plan.countNames = countNames;
    for (const LoopWriteExit &e : writes->exits)
      plan.exitOperand[e.op] = *e.operand;
    out.effect = std::move(plan);
    json::Object o = ruleJson("effect", "applied");
    // the box.set's range check (Sea.boxSet's guard): sea-vc --check-inb
    // of this program checks the box.set at the exit as an access of its
    // own, so a Post_j that does not fix count_j fails that part
    o["rests_on"] = json::Array{json::Object{
        {"program", program.getSymName().str()}, {"check", "check-inb"}}};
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
      SmallVector<Value> nextArgs = integersOf(next.getValues());
      llvm::append_range(nextArgs, insInts);
      Value rank1 = ins.call(tl, rankName, nextArgs);
      Value lt = ICmpOp::create(b, tl, ICmpPredicate::ult, rank, rank1);
      auto ra = AssertOp::create(
          b, NameLoc::get(b.getStringAttr(kLoopRankName), tl), lt);
      out.assertRoles[ra] = "rank";
      ++asserts;
      ++want;
    }
    LoopPairPlan plan;
    plan.programName = pairName;
    plan.rankName = rankName;
    for (const LoopWrite &u : writes->updates) {
      LoopPairUpdate pu;
      pu.op = u.op;
      pu.ptr = u.ptr;
      pu.length = u.length;
      pu.constantLength = u.constantLength.value_or(0);
      plan.updates.push_back(pu);
    }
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
      loop.getIterInitMutable().append(w0);
      Value w = headBlk.insertArgument(nIter, memTy, loc);
      // the summary regions take the state too: (state, ins) for inv,
      // (ins, s0, exit values) for post j
      const unsigned nIns = loop.getIns().size();
      loop.getInv().front().insertArgument(nIter, memTy, loc);
      for (unsigned j = 0, e = loop.getExits().size(); j < e; ++j)
        if (Region *post = loop.getPost(j))
          post->front().insertArgument(nIns + nIter, memTy, loc);
      if (pairBlock) {
        b.setInsertionPointToStart(pairBlock);
        Value z8 = ConstOp::create(b, loc, i8, IntegerAttr::get(i8, 0));
        Value one8 = ConstOp::create(b, loc, i8, IntegerAttr::get(i8, 1));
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
            Value x = LoadOp::create(b, ul, i8, w, q, IntegerAttr());
            Value e = ICmpOp::create(b, ul, ICmpPredicate::eq, x, z8);
            YieldOp::create(b, ul, e);
          }
          auto a = AssertOp::create(
              b, NameLoc::get(b.getStringAttr(kLoopOnceName), ul),
              box.getResult());
          out.assertRoles[a] = "once";
          ++asserts;
          ++want;
          w = MemSetOp::create(b, ul, memTy, w, u.ptr, one8, l, b.getUnitAttr(),
                               IntegerAttr(), UnitAttr())
                  .getResult();
        }
      }
      // every loop.next passes W: the last mark (the block of the updates
      // dominates every loop.next), or the head's W without updates
      for (LoopNextOp next : nexts)
        next.getValuesMutable().append(w);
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
  return success();
}

namespace {

/// The value the summary region `r` (one block, pure integer ops, a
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
  IRMapping pmap;
  auto q = cast<ProgramOp>(program->clone(pmap));
  q.setSymName(plan.programName);
  module.getBody()->getOperations().insertAfter(program->getIterator(), q);
  auto L = cast<LoopOp>(pmap.lookup(loop.getOperation()));
  Region &region = q.getBody();
  Block *pre = L->getBlock();
  Block *lhead = &L.getHead();
  Location loc = L.getLoc();
  OpBuilder b(q.getContext());
  Type i8 = b.getI8Type(), i64 = b.getI64Type(), i1 = b.getI1Type();
  SmallVector<Value> x(L.getIns());
  SmallVector<Value> xInts = integersOf(x);

  uint64_t nextSite = 0;
  q.walk([&](NondetSiteOpInterface s) {
    if (std::optional<uint64_t> n = s.getSite())
      nextSite = std::max<uint64_t>(nextSite, *n + 1);
  });
  // the body's site ops, in order: renumbered in each copy
  SmallVector<Operation *> bodySiteOps;
  L.getBody().walk([&](NondetSiteOpInterface s) {
    if (std::optional<uint64_t> n = s.getSite()) {
      bodySiteOps.push_back(s);
      info.bodySites.push_back(*n);
    }
  });
  auto fresh = [&](StringRef name, std::vector<uint64_t> &sites) {
    SmallVector<Value> st;
    for (Type t : L.getIterInit().getTypes()) {
      sites.push_back(nextSite);
      IntegerAttr site = b.getI64IntegerAttr(nextSite++);
      if (isa<MemType>(t))
        st.push_back(MemNondetOp::create(b, loc, t, b.getStringAttr(name), site,
                                         ArrayAttr()));
      else
        st.push_back(NondetOp::create(b, loc, t, b.getStringAttr(name), site,
                                      ArrayAttr()));
    }
    return st;
  };
  auto invOf = [&](ValueRange s) {
    SmallVector<Value> args(s);
    llvm::append_range(args, x);
    return applyRegion(b, L.getInv(), args);
  };
  // a copy of the body at the end of the program's region, its sites
  // renumbered; the copy's head
  auto copyBody = [&](IRMapping &map, std::vector<uint64_t> &sites) {
    L.getBody().cloneInto(&region, region.end(), map);
    for (Operation *op : bodySiteOps) {
      sites.push_back(nextSite);
      map.lookup(op)->setAttr("site", b.getI64IntegerAttr(nextSite++));
    }
    return map.lookup(lhead);
  };
  auto copyOf = [&](IRMapping &map, Value v) {
    return map.lookupOrDefault(pmap.lookupOrDefault(v));
  };
  auto lengthOf = [&](IRMapping &map, const LoopPairUpdate &u, Location ul) {
    if (!u.length)
      return Value(
          ConstOp::create(b, ul, i64, IntegerAttr::get(i64, u.constantLength)));
    Value l = copyOf(map, u.length);
    if (l.getType() != i64)
      l = ZExtOp::create(b, ul, i64, l);
    return l;
  };
  auto terminatorsOf = [&](IRMapping &map) {
    SmallVector<Operation *> ts;
    for (Block &blk : L.getBody())
      if (isa<LoopNextOp, LoopExitOp>(blk.getTerminator()))
        ts.push_back(map.lookup(&blk)->getTerminator());
    return ts;
  };

  // A: a fresh state with Inv, one iteration that marks its writes in G
  b.setInsertionPoint(L);
  SmallVector<Value> sa = fresh("sea.pair.a.state", info.aFresh);
  AssumeOp::create(b, loc, invOf(sa));
  IRMapping amap;
  Block *aHead = copyBody(amap, info.aSites);
  {
    SmallVector<Value> ops(sa);
    llvm::append_range(ops, x);
    // the loop's block keeps its ids (on the loop op, its terminator)
    BrOp::create(b, loc, ops, aHead)
        ->setDiscardableAttrs(L->getDiscardableAttrDictionary());
  }
  Value g;
  if (!plan.updates.empty()) {
    Operation *first =
        copyOf(amap, plan.updates.front().op->getResult(0)).getDefiningOp();
    auto memTy = cast<MemType>(first->getResult(0).getType());
    b.setInsertionPointToStart(first->getBlock());
    Value z8 = ConstOp::create(b, loc, i8, IntegerAttr::get(i8, 0));
    Value one8 = ConstOp::create(b, loc, i8, IntegerAttr::get(i8, 1));
    g = MemConstOp::create(b, loc, memTy, z8, b.getUnitAttr()).getResult();
    for (const LoopPairUpdate &u : plan.updates) {
      Operation *op = copyOf(amap, u.op->getResult(0)).getDefiningOp();
      Location ul = op->getLoc();
      b.setInsertionPointAfter(op);
      Value l = lengthOf(amap, u, ul);
      g = MemSetOp::create(b, ul, memTy, g, copyOf(amap, u.ptr), one8, l,
                           b.getUnitAttr(), IntegerAttr(), UnitAttr())
              .getResult();
    }
  }

  // B: a fresh state with Inv and a larger rank, one iteration whose
  // writes are checked against G
  Block *bEntry = new Block;
  region.push_back(bEntry);
  for (Operation *t : terminatorsOf(amap)) {
    b.setInsertionPoint(t);
    Operation *nt;
    if (isa<LoopNextOp>(t))
      nt = BrOp::create(b, t->getLoc(), ValueRange{}, bEntry);
    else
      // an exiting iteration has no later one
      nt = UnreachableOp::create(b, t->getLoc());
    nt->setDiscardableAttrs(t->getDiscardableAttrDictionary());
    t->erase();
  }
  b.setInsertionPointToEnd(bEntry);
  SmallVector<Value> sb = fresh("sea.pair.b.state", info.bFresh);
  AssumeOp::create(b, loc, invOf(sb));
  auto rankOf = [&](ValueRange s) {
    SmallVector<Value> args = integersOf(s);
    llvm::append_range(args, xInts);
    return CallOp::create(b, loc, TypeRange{i64}, plan.rankName, args,
                          ArrayAttr(), ArrayAttr())
        .getResult(0);
  };
  Value ra = rankOf(sa);
  Value rb = rankOf(sb);
  AssumeOp::create(b, loc, ICmpOp::create(b, loc, ICmpPredicate::ult, ra, rb));
  IRMapping bmap;
  Block *bHead = copyBody(bmap, info.bSites);
  Operation *entryBr = nullptr;
  {
    b.setInsertionPointToEnd(bEntry);
    SmallVector<Value> ops(sb);
    llvm::append_range(ops, x);
    entryBr = BrOp::create(b, loc, ops, bHead);
  }
  for (const LoopPairUpdate &u : plan.updates) {
    Operation *op = copyOf(bmap, u.op->getResult(0)).getDefiningOp();
    Location ul = op->getLoc();
    b.setInsertionPoint(op);
    Value l = lengthOf(bmap, u, ul);
    Value ptr = copyOf(bmap, u.ptr);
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
      Value v = LoadOp::create(b, ul, i8, g, qp, IntegerAttr());
      Value e = ICmpOp::create(b, ul, ICmpPredicate::eq, v, z8);
      YieldOp::create(b, ul, e);
    }
    auto a = AssertOp::create(
        b, NameLoc::get(b.getStringAttr(kPairDisjointName), ul),
        box.getResult());
    info.disjoint.push_back(a);
  }
  for (Operation *t : terminatorsOf(bmap)) {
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
    for (Block &blk : L.getBody()) {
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

  // the loop goes; so do the blocks that only its exits reach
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
