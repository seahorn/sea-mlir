// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- LoopRules.cpp - footprint and distinct on a sea.loop body ----------===//
//
// The loop write rules footprint (docs/design/LoopWriteRules.md, section
// 4.1) and distinct (section 4.3, "distinct"), applied by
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
// update, dominates every sea.loop.next and reaches no sea.loop.exit
// (otherwise summarize.pair-cfg, until a use needs more, Q11).
//
// Contract.
//   Accepts: a top-level sea.loop that the summary refusals accept, with a
//     head id; the requested rules.
//   Produces: on success the instrumented loop and the declarations; on a
//     refusal (an error per rule) nothing changed.
//   Checks: every update loopWrites lists got its asserts (postcondition,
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
/// empty: they are all in one block that dominates every sea.loop.next and
/// from which no sea.loop.exit is reachable.
std::string ghostCfgRefusal(LoopOp loop, const LoopWrites &w, Block *&blk) {
  blk = w.updates.front().op->getBlock();
  for (const LoopWrite &u : w.updates)
    if (u.op->getBlock() != blk)
      return "the updates are in more than one block";
  DominanceInfo dom(loop);
  for (Block &b : loop.getBody())
    if (isa<LoopNextOp>(b.getTerminator()) && !dom.dominates(blk, &b))
      return "the updates' block does not dominate every sea.loop.next";
  SmallVector<Block *> work{blk};
  llvm::SmallPtrSet<Block *, 8> seen{blk};
  while (!work.empty()) {
    Block *b = work.pop_back_val();
    if (isa<LoopExitOp>(b->getTerminator()))
      return "a sea.loop.exit is reachable from the updates' block";
    for (Block *s : b->getSuccessors())
      if (seen.insert(s).second)
        work.push_back(s);
  }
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

  LoopOp loop;
  OpBuilder b;
};

} // namespace

LogicalResult applyLoopRules(ModuleOp module, ProgramOp program, LoopOp loop,
                             StringRef head, const LoopRuleRequest &req,
                             const MemoryRoles &roles, LoopRuleOutcome &out) {
  SmallVector<StringRef, 2> asked;
  if (req.footprint)
    asked.push_back("footprint");
  if (req.distinct)
    asked.push_back("distinct");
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

  // distinct needs offsets and lengths that are functions of the head's
  // arguments (LoopWrite::fromState)
  if (req.distinct)
    for (const LoopWrite &u : writes->updates)
      if (!u.fromState)
        return refuseAll("summarize.write-not-state",
                         "a write's offset or length is not a function of "
                         "the head's arguments (it reads memory, a nondet "
                         "site, a region or a block argument of the body)",
                         u.op, {"distinct"});

  Block *ghostBlock = nullptr;
  if (req.distinct && !writes->updates.empty())
    if (std::string bad = ghostCfgRefusal(loop, *writes, ghostBlock);
        !bad.empty())
      return refuseAll("summarize.pair-cfg",
                       bad + " (the ghost of distinct is threaded through "
                             "one block only; docs/design/LoopWriteRules.md, "
                             "Q11)",
                       loop, {"distinct"});

  std::string base = program.getSymName().str() + ".loop." + head.str();
  std::string loName = base + ".fp.lo", lenName = base + ".fp.len";
  if (req.footprint)
    for (const std::string &n : {loName, lenName})
      if (SymbolTable::lookupSymbolIn(module, n))
        return refuseAll("summarize.rule-name-clash",
                         "the module has a symbol @" + n + " already", loop,
                         {"footprint"});

  // the manifest's writes
  Block &headBlk = loop.getHead();
  const unsigned nIter = loop.getIterInit().size();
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
  Type i1 = b.getI1Type(), i64 = b.getI64Type();
  unsigned asserts = 0;

  if (req.footprint) {
    // declarations and the calls at the top of the head block
    SmallVector<Value> args;
    SmallVector<Type> types;
    json::Array argsJson, omitted;
    for (BlockArgument a : headBlk.getArguments()) {
      bool isState = a.getArgNumber() < nIter;
      unsigned idx = isState ? a.getArgNumber() : a.getArgNumber() - nIter;
      json::Object o{{"from", isState ? "state" : "ins"},
                     {"index", idx},
                     {"type", typeText(a.getType())}};
      if (isa<IntegerType>(a.getType())) {
        args.push_back(a);
        types.push_back(a.getType());
        argsJson.push_back(std::move(o));
      } else {
        omitted.push_back(std::move(o));
      }
    }
    Builder ab(module.getContext());
    b.setInsertionPointToEnd(module.getBody());
    for (auto [name, role] :
         {std::pair<StringRef, StringRef>{loName, "fp.lo"},
          std::pair<StringRef, StringRef>{lenName, "fp.len"}}) {
      auto fn =
          FuncOp::create(b, loc, name, b.getFunctionType(types, {i64}),
                         b.getStringAttr("private"), ArrayAttr(), ArrayAttr());
      fn->setAttr(kSummaryGeneratedAttr,
                  ab.getDictionaryAttr(
                      {ab.getNamedAttr("program", program.getSymNameAttr()),
                       ab.getNamedAttr("head", ab.getStringAttr(head)),
                       ab.getNamedAttr("role", ab.getStringAttr(role))}));
      out.functions.push_back(json::Object{{"name", name.str()},
                                           {"role", role.str()},
                                           {"args", json::Array(argsJson)},
                                           {"omitted", json::Array(omitted)}});
      ++out.declared;
    }
    b.setInsertionPointToStart(&headBlk);
    Value lo = CallOp::create(b, loc, TypeRange{i64}, loName, args, ArrayAttr(),
                              ArrayAttr())
                   .getResult(0);
    Value len = CallOp::create(b, loc, TypeRange{i64}, lenName, args,
                               ArrayAttr(), ArrayAttr())
                    .getResult(0);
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
      Type i8 = b.getI8Type();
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

  size_t want = writes->updates.size() *
                (unsigned(req.footprint) + unsigned(req.distinct));
  if (asserts != want)
    return postconditionFailed("sea-summarize-loops",
                               "a listed update of the written memory got "
                               "no rule assert",
                               loop.getOperation());
  return success();
}

} // namespace sea
