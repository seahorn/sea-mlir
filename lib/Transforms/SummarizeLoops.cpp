// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- SummarizeLoops.cpp - sea.loop -> its summary -----------------------===//
//
// sea-summarize-loops (docs/design/PureLoops.md, "Formal semantics and
// summaries", D6, D8): a sea.loop in block P that carries a summary (Inv
// over (state, ins); Post_j over (ins, s0, v_j) for some exits j) becomes
//
//   P:   ... ; assert Inv(s0, x)                       (sea.summary.init)
//        s := sea.nondet / sea.mem.nondet "sea.summary.state" ctx [*]
//        assume Inv(s, x) ; br ^head(s)
//   the body's blocks, moved into P's region; the inputs replaced by the
//   `ins` operands; every site of the body at context [*];
//   loop.next s'     -> assert Inv(s', x) (sea.summary.step) ; unreachable
//   loop.exit j (v)  -> without Post_j: br ^exit_j(v)
//                       with Post_j:    assert Post_j(x, s0, v)
//                                                   (sea.summary.exit)
//                                       v' := nondet "sea.summary.exit"
//                                             ctx [*]
//                                       assume Post_j(x, s0, v')
//                                       br ^exit_j(v')
//
// The asserts carry NameLocs (sea.summary.init / .step / .exit around the
// loop's location), so a failed obligation is named where the run stops.
// The body's asserts stay (Body safety). The summary's ops are cloned
// once per use (Inv three times, Post_j twice); the verifier made them
// pure integer ops that cannot fail.
//
// Fresh values (D6). The fresh state and v' are sea.nondet (integers) or
// sea.mem.nondet (memories) at new sites, numbered after every site of the
// program (in loop order: the state, then each Post exit's values), with
// the context [*]: c·[*] with c the loop's context, which is empty here
// (below). The body's sites read at [*] too. No execution of the original
// reads a key with `*`, so a model of the summarized program that reads
// one is not an input of the original: its counterexample is unconfirmed
// (sea-vc --summarize-loops: result unknown, exit status 10).
//
// First slice: refusals. A loop with a summary that the pass does not
// handle keeps its summary and stays a sea.loop (sea-vc then inlines and
// unrolls it under --unroll, or refuses it, vc.loop-unlowered); one
// warning per loop, kinds:
//   summarize.nested       the loop is in a sea.loop body or a CFG loop:
//                          its context c is not a constant, so the copy's
//                          sites cannot carry c·[*];
//   summarize.inner-loop   the body holds a sea.loop (its sites would need
//                          the context [*]·[m], which a sea.loop body's
//                          sites cannot carry);
//   summarize.state-type   a state value, or a value of an exit with Post,
//                          is neither an integer nor a memory (no fresh
//                          pointer or struct: sea.ptr.nondet would make an
//                          object, sea.struct.nondet makes null pointers);
//   summarize.mem-pointer-pieces / summarize.mem-tracked (D8)
//                          a memory is havocked (a memory state, or a
//                          memory value of an exit with Post) and the
//                          program may put pointer pieces in a memory (a
//                          sea.store of a non-integer value) or tracked
//                          marks (an op with `tracked`, sea.tracking_on /
//                          off): a fresh memory has neither, so it would
//                          not cover such a state. Program-wide and
//                          conservative; a footprint-restricted havoc is
//                          later work (D8).
//
// Contract.
//   Accepts: any verified sea.program.
//   Produces: no sea.loop with a summary but the refused ones (checked:
//     sea-summarize-loops.postcondition). Loops without a summary are
//     left alone.
//   Reports: the warnings above; the log event lower.summarize-loops
//     (summarized=<n> refused=<m>); kSummarizedAttr on the program (the
//     loops summarized, added up), read by sea-vc: a sat is unconfirmed.
//
//===----------------------------------------------------------------------===//

#include "sea/Transforms/SummarizeLoops.h"
#include "PassUtils.h"
#include "sea/Analysis/Wto.h"
#include "sea/Dialect/Sea/ShadowMemory.h"
#include "sea/Support/Diag.h"
#include "sea/Support/Log.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/IRMapping.h"

using namespace mlir;

namespace sea {

static log::Tag logSummarize("lower.summarize-loops", 2,
                             "sea-summarize-loops: loops replaced by their "
                             "summary");

namespace {

/// Facts of the whole program that decide D8.
struct ProgramFacts {
  Operation *pointerStore = nullptr; // a store of a non-integer value
  Operation *tracking = nullptr;     // tracked update or tracking marker
  /// the memory classes: a shadow chain is never replaced by a fresh
  /// sea.mem.nondet, which would make it a data memory
  std::shared_ptr<MemoryRoles> roles;
};

ProgramFacts programFacts(ProgramOp program) {
  ProgramFacts f;
  f.roles = std::make_shared<MemoryRoles>(program.getOperation());
  program.walk([&](Operation *op) {
    if (auto st = dyn_cast<StoreOp>(op);
        st && !isa<IntegerType>(st.getValue().getType()) && !f.pointerStore)
      f.pointerStore = op;
    if ((isa<TrackingOnOp, TrackingOffOp>(op) || op->hasAttr("tracked")) &&
        !f.tracking)
      f.tracking = op;
  });
  return f;
}

bool freshType(Type t) { return isa<IntegerType, MemType>(t); }

/// The refusal kind and message for `loop`, or none.
std::optional<std::pair<std::string, std::string>>
refusal(LoopOp loop, ProgramOp program, const Wto &wto,
        const ProgramFacts &facts) {
  Block *pre = loop->getBlock();
  if (loop->getParentOp() != program.getOperation() ||
      (wto.contains(pre) && wto.depth(pre) > 0))
    return std::make_pair(
        std::string("summarize.nested"),
        std::string("the loop is in a sea.loop body or a CFG loop: its "
                    "context is not a constant (first slice: top-level "
                    "loops only)"));
  if (loop.getBody()
          .walk([](LoopOp) { return WalkResult::interrupt(); })
          .wasInterrupted())
    return std::make_pair(std::string("summarize.inner-loop"),
                          std::string("the body holds a sea.loop (first "
                                      "slice: no nested loops)"));
  bool havocsMem = false;
  auto check = [&](TypeRange ts) {
    for (Type t : ts) {
      if (!freshType(t))
        return false;
      havocsMem |= isa<MemType>(t);
    }
    return true;
  };
  bool typesOk = check(loop.getIterInit().getTypes());
  for (unsigned j = 0, e = loop.getExits().size(); j < e && typesOk; ++j)
    if (loop.getPost(j))
      typesOk = check(loop.getExits()[j]->getArgumentTypes());
  if (!typesOk)
    return std::make_pair(
        std::string("summarize.state-type"),
        std::string("a state value or a value of an exit with post is "
                    "neither an integer nor a memory (no fresh pointer or "
                    "struct in the first slice)"));
  // a shadow memory in the state (or a post exit's values): its fresh
  // value would be a sea.mem.nondet, a data memory (no shadow start), and
  // its accesses would become program accesses
  auto shadowIn = [&](ValueRange vs) {
    return llvm::any_of(vs, [&](Value v) {
      return facts.roles->roleOf(v) != MemoryRoles::Role::Data;
    });
  };
  bool shadowState = shadowIn(loop.getStateArgs());
  for (unsigned j = 0, e = loop.getExits().size(); j < e; ++j)
    if (loop.getPost(j))
      shadowState |= shadowIn(loop.getExits()[j]->getArguments());
  if (shadowState)
    return std::make_pair(
        std::string("summarize.shadow-state"),
        std::string("the summary would havoc a shadow memory (a fresh "
                    "memory is a data memory; docs/design/"
                    "ShadowMemories.md)"));
  if (havocsMem && facts.pointerStore)
    return std::make_pair(
        std::string("summarize.mem-pointer-pieces"),
        std::string("the summary havocs a memory, and the program stores a "
                    "pointer into memory (a fresh memory holds no pointer "
                    "pieces; docs/design/PureLoops.md, D8)"));
  if (havocsMem && facts.tracking)
    return std::make_pair(
        std::string("summarize.mem-tracked"),
        std::string("the summary havocs a memory, and the program tracks "
                    "modifications (a fresh memory has no tracked marks; "
                    "docs/design/PureLoops.md, D8)"));
  return std::nullopt;
}

class Summarizer {
public:
  Summarizer(ProgramOp program) : program(program), b(program.getContext()) {
    program.walk([&](Operation *op) {
      if (auto s = op->getAttrOfType<IntegerAttr>("site"))
        nextSite =
            std::max<uint64_t>(nextSite, s.getValue().getZExtValue() + 1);
    });
    star = b.getArrayAttr({b.getI64IntegerAttr(kSummaryCtxEntry)});
  }

  void summarize(LoopOp loop);

private:
  /// The value the summary region `r` yields on `args` (its ops cloned at
  /// the builder's insertion point).
  Value apply(Region &r, ValueRange args) {
    IRMapping map;
    Block &blk = r.front();
    map.map(blk.getArguments(), args);
    for (Operation &op : blk.without_terminator())
      b.clone(op, map);
    return map.lookup(cast<YieldOp>(blk.getTerminator()).getValue());
  }
  /// A fresh value of type `t` at a new site, context [*].
  Value fresh(Location loc, Type t, StringRef name) {
    IntegerAttr site = b.getI64IntegerAttr(nextSite++);
    if (isa<MemType>(t))
      return MemNondetOp::create(b, loc, t, b.getStringAttr(name), site, star);
    return NondetOp::create(b, loc, t, b.getStringAttr(name), site, star);
  }
  Location named(StringRef what, Location loc) {
    return NameLoc::get(b.getStringAttr(what), loc);
  }

  ProgramOp program;
  OpBuilder b;
  uint64_t nextSite = 0;
  ArrayAttr star;
};

void Summarizer::summarize(LoopOp loop) {
  Location loc = loop.getLoc();
  Block *pre = loop->getBlock();
  Block *head = &loop.getHead();
  const unsigned nIter = loop.getIterInit().size();
  SmallVector<Value> s0(loop.getIterInit());
  SmallVector<Value> x(loop.getIns());
  SmallVector<Block *> exits(loop.getExits().begin(), loop.getExits().end());
  Region &inv = loop.getInv();

  // P: Init, the fresh state, assume Inv
  b.setInsertionPoint(loop);
  SmallVector<Value> args(s0);
  llvm::append_range(args, x);
  AssertOp::create(b, named("sea.summary.init", loc), apply(inv, args));
  SmallVector<Value> s;
  for (Type t : loop.getIterInit().getTypes())
    s.push_back(fresh(loc, t, "sea.summary.state"));
  args.assign(s.begin(), s.end());
  llvm::append_range(args, x);
  AssumeOp::create(b, loc, apply(inv, args));

  // the body: inputs -> operands, sites at [*]
  for (auto [arg, v] : llvm::zip_equal(loop.getInArgs(), x))
    arg.replaceAllUsesWith(v);
  head->eraseArguments(nIter, head->getNumArguments() - nIter);
  loop.getBody().walk([&](NondetSiteOpInterface site) {
    if (site.getSite())
      site->setAttr("ctx", star);
  });
  SmallVector<Operation *> terms;
  for (Block &blk : loop.getBody())
    if (isa<LoopNextOp, LoopExitOp>(blk.getTerminator()))
      terms.push_back(blk.getTerminator());

  // the terminators, while the summary regions still exist
  for (Operation *t : terms) {
    b.setInsertionPoint(t);
    if (auto next = dyn_cast<LoopNextOp>(t)) {
      args.assign(next.getValues().begin(), next.getValues().end());
      llvm::append_range(args, x);
      AssertOp::create(b, named("sea.summary.step", t->getLoc()),
                       apply(inv, args));
      auto u = UnreachableOp::create(b, t->getLoc());
      u->setDiscardableAttrs(t->getDiscardableAttrDictionary());
      t->erase();
      continue;
    }
    auto exit = cast<LoopExitOp>(t);
    unsigned j = exit.getExit();
    SmallVector<Value> v(exit.getValues());
    if (Region *post = loop.getPost(j)) {
      args.assign(x.begin(), x.end());
      llvm::append_range(args, s0);
      llvm::append_range(args, v);
      AssertOp::create(b, named("sea.summary.exit", t->getLoc()),
                       apply(*post, args));
      for (Value &vi : v)
        vi = fresh(t->getLoc(), vi.getType(), "sea.summary.exit");
      args.assign(x.begin(), x.end());
      llvm::append_range(args, s0);
      llvm::append_range(args, v);
      AssumeOp::create(b, t->getLoc(), apply(*post, args));
    }
    auto br = BrOp::create(b, t->getLoc(), v, exits[j]);
    br->setDiscardableAttrs(t->getDiscardableAttrDictionary());
    t->erase();
  }

  Region *outer = pre->getParent();
  outer->getBlocks().splice(std::next(pre->getIterator()),
                            loop.getBody().getBlocks());
  b.setInsertionPoint(loop);
  auto br = BrOp::create(b, loc, s, head);
  br->setDiscardableAttrs(loop->getDiscardableAttrDictionary());
  loop->erase();
}

} // namespace

FailureOr<SummarizeCounts> summarizeLoops(ProgramOp program) {
  SummarizeCounts n;
  SmallVector<LoopOp> loops;
  program.walk<WalkOrder::PreOrder>([&](LoopOp l) {
    if (l.hasSummary())
      loops.push_back(l);
  });
  if (loops.empty())
    return n;
  // decide every loop first: summarizing one loop adds no cycle and moves
  // no other loop, so the decisions stay right while the program changes
  Wto wto(program.getBody());
  ProgramFacts facts = programFacts(program);
  SmallVector<LoopOp> todo;
  for (LoopOp l : loops) {
    if (auto why = refusal(l, program, wto, facts)) {
      diag::warn(why->first,
                 "sea.loop summary not used, the loop stays: " + why->second,
                 l.getLoc());
      ++n.refused;
      continue;
    }
    todo.push_back(l);
  }
  // a refused loop may hold a summarized one only if that one is nested,
  // which is refused too: every loop in todo is top-level, so none is
  // erased by another's rewrite
  Summarizer s(program);
  for (LoopOp l : todo) {
    s.summarize(l);
    ++n.summarized;
  }
  if (n.summarized) {
    auto prev = program->getAttrOfType<IntegerAttr>(kSummarizedAttr);
    program->setAttr(
        kSummarizedAttr,
        IntegerAttr::get(IntegerType::get(program.getContext(), 64),
                         (prev ? prev.getInt() : 0) + n.summarized));
  }
  uint64_t left = 0;
  program.walk([&](LoopOp l) { left += l.hasSummary(); });
  if (left != n.refused)
    return (void)postconditionFailed("sea-summarize-loops",
                                     "a summarized sea.loop is left",
                                     program.getOperation()),
           failure();
  return n;
}

namespace {
class SummarizeLoopsPass
    : public PassWrapper<SummarizeLoopsPass, OperationPass<ProgramOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(SummarizeLoopsPass)

  StringRef getArgument() const final { return "sea-summarize-loops"; }
  StringRef getDescription() const final {
    return "sea.loop with a summary (inv, post) -> the summary and its "
           "obligations (docs/design/PureLoops.md)";
  }
  void runOnOperation() override {
    FailureOr<SummarizeCounts> n = summarizeLoops(getOperation());
    if (failed(n))
      return signalPassFailure();
    if (n->summarized || n->refused)
      SEA_LOG(logSummarize, log::Flow)
          .kv("summarized", n->summarized)
          .kv("refused", n->refused);
  }
};
} // namespace

std::unique_ptr<Pass> createSummarizeLoopsPass() {
  return std::make_unique<SummarizeLoopsPass>();
}

} // namespace sea
