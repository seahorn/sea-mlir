// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- Lcssa.cpp - sea-lcssa: loop-closed SSA over the WTO ------*- C++ -*-===//
//
// Loop-closed SSA (docs/design/Unroll.md, "Before unrolling: loop-closed
// SSA"): for every component C of the weak topological order of a
// program's CFG (sea/Analysis/Wto.h), every value defined in C and used in
// a reachable block outside C is passed on C's exit edges into a block
// argument of the exit block, and its outside uses read it. The unroller
// needs this: after unrolling, the copies of a loop's blocks each define a
// copy of the value, none of which dominates a use after the loop; the
// exit edge of each copy passes its own.
//
// One value v defined in block D of C at a time, as one variable whose
// definitions are the exit arguments (on-demand SSA reconstruction, Braun
// et al., "Simple and Efficient Construction of Static Single Assignment
// Form", CC 2013, all blocks sealed: the CFG is complete). The value at the
// start of a block B outside C:
//   - B has a predecessor in C (an exit block): an exit argument of B,
//     fed v by the edges from C and the value at the end of each other
//     predecessor by the others; never removed;
//   - B has one predecessor (edge): the value at its end, which is the
//     value at its start (no definitions inside blocks outside C);
//   - otherwise a join argument, fed the value at the end of each
//     predecessor; removed when its incoming values are one value besides
//     itself (Braun's trivial phi).
// Every block the walk visits is dominated by D: a use outside C is
// dominated by D, and a block that reaches the use without passing D is
// itself dominated by D (else the use would not be). So the walk stays in
// blocks D dominates; it enters C only through an exit edge, where it
// stops, and it never reaches the entry. A predecessor not reachable from
// the entry passes v itself (the verifier does not check dominance in
// unreachable blocks); uses in unreachable blocks are left alone.
//
// Order: components innermost first, in WTO order (post-order of the
// component tree). A value an inner component's exit argument passes on
// is defined in the exit block; if that block is in the outer component
// and the value is used outside it, the outer component closes it in turn.
// Arguments made for C are in blocks D dominates, after C in the WTO or in
// a component that contains C, so a component closed earlier never gets
// new outside uses (the postcondition checks it).
//
// Contract.
//   Accepts: any program; irreducible CFGs too (the argument above needs
//     only dominance). seaimp ops are ordinary ops: it runs before
//     sea-lower-seaimp, and seaimp variables, not being SSA values, never
//     cross a loop boundary (seaimp.var is in the entry block). Memory versions
//     are treated as other values: an exit argument receives a version on each
//     edge, and one edge of a branch runs, so each version is still used once.
//   Produces: loop-closed form (checkLcssa empty: sea-lcssa.postcondition
//     otherwise). Values are unchanged; new block arguments and branch
//     operands only. Deterministic: values and uses are visited in
//     program order, predecessors in block order then successor order.
//   Errors: a value leaving a component that needs a block argument in a
//     block a sea.loop branches to (an exit block, or a join block of the
//     exit arguments) (lcssa.loop-exit): a sea.loop's exit edges take no
//     operands; sea-vc inlines sea.loop first (sea-inline-loops). A
//     sea.loop in a component is otherwise an ordinary block terminator.
//   Reports: kLcssaStatsAttr on the program when it changed it.
//
//===----------------------------------------------------------------------===//

#include "sea/Transforms/Lcssa.h"
#include "sea/Support/Diag.h"

#include "PassUtils.h"
#include "sea/Analysis/Wto.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Support/Log.h"
#include "sea/Transforms/Passes.h"

#include "mlir/IR/Builders.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "mlir/Pass/Pass.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SetVector.h"

using namespace mlir;

namespace sea {

static log::Tag logLcssa("lower.lcssa", 2,
                         "sea-lcssa: values closed, exit / join arguments");

namespace {

/// An incoming edge of a block: the predecessor's terminator and the
/// successor index.
struct InEdge {
  Block *pred;
  unsigned succ;
};

/// Program-order numbers of blocks (region order) and of ops (pre-order
/// walk), fixed at the start: the pass adds no op and no block.
struct Order {
  llvm::DenseMap<Block *, unsigned> block;
  llvm::DenseMap<Operation *, unsigned> op;
  explicit Order(Region &r) {
    unsigned i = 0;
    for (Block &b : r)
      block[&b] = i++;
    unsigned k = 0;
    for (Block &b : r)
      b.walk([&](Operation *o) { op[o] = k++; });
  }
};

class Closer {
public:
  Closer(ProgramOp program)
      : region(program.getBody()), wto(region), order(region) {}

  LogicalResult run(LcssaCounts &n);

private:
  /// The block of `region` that holds `op` (or an ancestor of it).
  Block *blockOf(Operation *op) {
    return region.findAncestorOpInRegion(*op)->getBlock();
  }
  /// The incoming edges of `b`, in block order, then successor order.
  SmallVector<InEdge> inEdges(Block *b);
  void closeComponent(unsigned c, LcssaCounts &n);
  LogicalResult closeValue(unsigned c, Value v, LcssaCounts &n);

  Region &region;
  Wto wto;
  Order order;
  std::string error;
  /// an input the pass refuses was met (an error is reported)
  bool refused = false;
};

SmallVector<InEdge> Closer::inEdges(Block *b) {
  SmallVector<InEdge> edges;
  for (BlockOperand &use : b->getUses())
    edges.push_back({use.getOwner()->getBlock(), use.getOperandNumber()});
  llvm::sort(edges, [&](const InEdge &x, const InEdge &y) {
    unsigned bx = order.block.lookup(x.pred), by = order.block.lookup(y.pred);
    return bx != by ? bx < by : x.succ < y.succ;
  });
  return edges;
}

/// One variable's reconstruction state.
struct Var {
  Value v;
  unsigned comp;
  /// the value at the start of a visited block outside the component
  llvm::DenseMap<Block *, Value> atStart;
  /// arguments made, in order: (block, argument, exit argument?)
  struct Arg {
    Block *block;
    BlockArgument arg;
    bool exit;
    bool removed = false;
  };
  SmallVector<Arg> args;
  /// arguments whose incoming operands are still to be added
  SmallVector<unsigned> pending;
};

LogicalResult Closer::closeValue(unsigned c, Value v, LcssaCounts &n) {
  // the outside uses, in program order
  SmallVector<OpOperand *> uses;
  for (OpOperand &use : v.getUses()) {
    Block *b = blockOf(use.getOwner());
    if (!wto.contains(b) || wto.componentContains(c, b))
      continue;
    uses.push_back(&use);
  }
  if (uses.empty())
    return success();
  llvm::sort(uses, [&](OpOperand *x, OpOperand *y) {
    unsigned ox = order.op.lookup(x->getOwner()),
             oy = order.op.lookup(y->getOwner());
    return ox != oy ? ox < oy : x->getOperandNumber() < y->getOperandNumber();
  });

  Var var{v, c, {}, {}, {}};
  // the value at the start of reachable block `b` outside the component
  auto valueAtStart = [&](Block *b) -> Value {
    SmallVector<Block *> chain;
    Value val;
    Block *cur = b;
    while (true) {
      auto it = var.atStart.find(cur);
      if (it != var.atStart.end()) {
        val = it->second;
        break;
      }
      SmallVector<InEdge> in = inEdges(cur);
      bool exit = llvm::any_of(in, [&](const InEdge &e) {
        return wto.contains(e.pred) && wto.componentContains(c, e.pred);
      });
      if (in.empty()) {
        // the entry: the definition does not dominate the use
        if (error.empty())
          error = "a use of a value whose definition does not dominate it";
        val = v;
        break;
      }
      if (!exit && in.size() == 1 && wto.contains(in.front().pred)) {
        chain.push_back(cur);
        cur = in.front().pred;
        continue;
      }
      BlockArgument a = cur->addArgument(v.getType(), v.getLoc());
      var.atStart[cur] = a;
      var.pending.push_back(var.args.size());
      var.args.push_back({cur, a, exit, false});
      val = a;
      break;
    }
    for (Block *x : chain)
      var.atStart[x] = val;
    return val;
  };

  // the outside uses read the value at the start of their block; set
  // before any branch operand is added (adding one moves the operand
  // storage of its branch, and the operand numbers of a cond_br's false
  // edge)
  for (OpOperand *use : uses)
    use->set(valueAtStart(blockOf(use->getOwner())));
  n.uses += uses.size();
  // the incoming operands of the arguments (which may make more)
  for (unsigned i = 0; i < var.pending.size(); ++i) {
    Var::Arg &a = var.args[var.pending[i]];
    Block *blk = a.block;
    for (const InEdge &e : inEdges(blk)) {
      Value in;
      if (!wto.contains(e.pred) || wto.componentContains(c, e.pred))
        in = v;
      else
        in = valueAtStart(e.pred);
      // a sea.loop's exit edge carries no operands of its own (its exit
      // values come from sea.loop.exit inside): the loop must be inlined
      // first (sea-inline-loops; docs/design/PureLoops.md)
      auto br = dyn_cast<BranchOpInterface>(e.pred->getTerminator());
      if (!br) {
        diag::error("lcssa.loop-exit",
                    "a value leaving a loop needs a block argument in a "
                    "block (an exit or a join) that a sea.loop branches to, "
                    "and a sea.loop's exit edges take no operands: run "
                    "sea-inline-loops first",
                    e.pred->getTerminator()->getLoc());
        refused = true;
        return failure();
      }
      br.getSuccessorOperands(e.succ).append(in);
    }
  }
  if (!error.empty())
    return failure();
  ++n.values;

  // trivial join arguments (not exit arguments) go, to a fixpoint
  bool changed = true;
  while (changed) {
    changed = false;
    for (Var::Arg &a : var.args) {
      if (a.exit || a.removed)
        continue;
      Value same;
      bool trivial = true;
      for (const InEdge &e : inEdges(a.block)) {
        auto br = cast<BranchOpInterface>(e.pred->getTerminator());
        Value in = br.getSuccessorOperands(e.succ)[a.arg.getArgNumber()];
        if (in == a.arg || in == same)
          continue;
        if (same) {
          trivial = false;
          break;
        }
        same = in;
      }
      if (!trivial || !same)
        continue;
      a.arg.replaceAllUsesWith(same);
      unsigned idx = a.arg.getArgNumber();
      for (const InEdge &e : inEdges(a.block)) {
        auto br = cast<BranchOpInterface>(e.pred->getTerminator());
        br.getSuccessorOperands(e.succ).erase(idx);
      }
      a.block->eraseArgument(idx);
      a.removed = true;
      changed = true;
    }
  }
  for (Var::Arg &a : var.args) {
    if (a.exit)
      ++n.exitArgs;
    else if (!a.removed)
      ++n.joinArgs;
  }
  return success();
}

void Closer::closeComponent(unsigned c, LcssaCounts &n) {
  // the values defined in the component, in program order (block
  // arguments, then op results; the arguments made for this component are
  // outside it)
  SmallVector<Value> values;
  for (Block &b : region) {
    if (!wto.contains(&b) || !wto.componentContains(c, &b))
      continue;
    for (BlockArgument a : b.getArguments())
      values.push_back(a);
    for (Operation &op : b)
      for (Value r : op.getResults())
        values.push_back(r);
  }
  for (Value v : values)
    if (failed(closeValue(c, v, n)))
      return;
}

LogicalResult Closer::run(LcssaCounts &n) {
  // post-order of the component tree, in WTO order
  SmallVector<unsigned> post;
  std::function<void(ArrayRef<WtoElement>)> visit =
      [&](ArrayRef<WtoElement> elems) {
        for (const WtoElement &e : elems) {
          if (!e.isComponent())
            continue;
          visit(wto.component(e.getComponent()).body);
          post.push_back(e.getComponent());
        }
      };
  visit(wto.elements());
  for (unsigned c : post) {
    closeComponent(c, n);
    if (refused)
      return failure();
    if (!error.empty())
      return postconditionFailed("sea-lcssa", error, region.getParentOp());
  }
  return success();
}

} // namespace

FailureOr<LcssaCounts> formLcssa(ProgramOp program) {
  LcssaCounts n;
  Closer closer(program);
  if (failed(closer.run(n)))
    return failure();
  std::string bad = checkLcssa(program);
  if (!bad.empty()) {
    (void)postconditionFailed("sea-lcssa", bad, program);
    return failure();
  }
  return n;
}

std::string checkLcssa(ProgramOp program) {
  Region &r = program.getBody();
  Wto wto(r);
  std::string bad;
  auto check = [&](Value v, Block *def) {
    for (OpOperand &use : v.getUses()) {
      Block *b = r.findAncestorOpInRegion(*use.getOwner())->getBlock();
      if (!wto.contains(b))
        continue;
      for (std::optional<unsigned> c = wto.componentOf(def); c;
           c = wto.component(*c).parent)
        if (!wto.componentContains(*c, b)) {
          std::string s;
          llvm::raw_string_ostream os(s);
          os << "a value defined in the component of head ";
          wto.head(*c)->printAsOperand(os);
          os << " is used outside it, by " << use.getOwner()->getName();
          return s;
        }
    }
    return std::string();
  };
  for (Block &b : r) {
    if (!wto.contains(&b))
      continue;
    for (BlockArgument a : b.getArguments())
      if (bad = check(a, &b); !bad.empty())
        return bad;
    for (Operation &op : b)
      for (Value v : op.getResults())
        if (bad = check(v, &b); !bad.empty())
          return bad;
  }
  return bad;
}

namespace {

class LcssaPass : public PassWrapper<LcssaPass, OperationPass<ProgramOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(LcssaPass)

  StringRef getArgument() const final { return "sea-lcssa"; }
  StringRef getDescription() const final {
    return "Loop-closed SSA: values that leave a WTO component go through "
           "block arguments of its exit blocks";
  }

  void runOnOperation() override {
    ProgramOp program = getOperation();
    FailureOr<LcssaCounts> r = formLcssa(program);
    if (failed(r))
      return signalPassFailure();
    if (!r->values)
      return markAllAnalysesPreserved();
    MLIRContext *ctx = &getContext();
    auto i64 = IntegerType::get(ctx, 64);
    SmallVector<NamedAttribute> stats;
    auto stat = [&](StringRef key, uint64_t v) {
      stats.push_back(
          NamedAttribute(StringAttr::get(ctx, key), IntegerAttr::get(i64, v)));
    };
    stat("values", r->values);
    stat("exit-args", r->exitArgs);
    stat("join-args", r->joinArgs);
    stat("uses", r->uses);
    program->setAttr(kLcssaStatsAttr, DictionaryAttr::get(ctx, stats));
    SEA_LOG(logLcssa, log::Flow)
        .kv("values", r->values)
        .kv("exit-args", r->exitArgs)
        .kv("join-args", r->joinArgs)
        .kv("uses", r->uses);
  }
};

} // namespace

std::unique_ptr<Pass> createLcssaPass() {
  return std::make_unique<LcssaPass>();
}

} // namespace sea
