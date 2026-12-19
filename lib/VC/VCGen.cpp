// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- VCGen.cpp - VC generation for loop-free sea programs -----*- C++ -*-===//

#include "sea/VC/VCGen.h"

#include "sea/Expr/ExprAPInt.hh"
#include "sea/Expr/UfAckermann.hh"
#include "sea/Support/Diag.h"

#include "mlir/IR/RegionGraphTraits.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/PostOrderIterator.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/ADT/StringMap.h"

#include <sstream>
#include <unordered_map>

using namespace mlir;
using namespace expr;
using namespace expr::op;

namespace sea {

LogicalResult verifyBmcForm(ProgramOp program) {
  bool ok = true;
  Region &body = program.getBody();

  // Unaligned word memory is encoded as if every access matched the cell
  // stored there (the ignore-alignment model): an assumption, so say so.
  // The memory roots are sea.mem.nondet and sea.mem.const.
  program.walk([&](Operation *op) {
    if (!isa<MemNondetOp, MemConstOp>(op))
      return;
    if (cast<MemType>(op->getResult(0).getType()).getLayout() ==
        MemLayout::unaligned)
      diag::warn("vc.unaligned-layout",
                 "unaligned word memory: the VC assumes every access matches "
                 "the cell stored at its address (accesses that overlap "
                 "differently are not modeled)",
                 op->getLoc());
  });

  // a claim over an index box is encoded only by its lowering
  WalkResult box = program.walk([&](BoxAllOp op) {
    diag::error("vc.box-all-unlowered",
                "sea.box.all needs the lowering (sea-vc --lower, or "
                "sea-opt --sea-lower-box-all; docs/design/BoxAll.md)",
                op.getLoc());
    return WalkResult::interrupt();
  });
  if (box.wasInterrupted())
    return failure();

  // a macro call is encoded only through its inlined body; a call of a
  // sea.uf declaration is an application (OpSem)
  WalkResult call = program.walk([&](CallOp op) {
    if (ufCallee(op))
      return WalkResult::advance();
    diag::error("vc.call-uninlined",
                "sea.call needs inlining (sea-vc does it first; sea-opt "
                "--sea-inline-calls; docs/design/PureFunctions.md)",
                op.getLoc());
    return WalkResult::interrupt();
  });
  if (call.wasInterrupted())
    return failure();

  // a structured loop is encoded only through its CFG form, unrolled
  WalkResult loop = program.walk([&](LoopOp op) {
    diag::error("vc.loop-unlowered",
                "sea.loop needs the lowering (sea-vc --lower --unroll=k, "
                "which inlines it into a CFG loop first; sea-opt "
                "--sea-inline-loops; docs/design/PureLoops.md)",
                op.getLoc());
    return WalkResult::interrupt();
  });
  if (loop.wasInterrupted())
    return failure();

  SmallVector<HaltOp> halts;
  program.walk([&](HaltOp h) { halts.push_back(h); });
  SmallVector<AssertOp> asserts;
  program.walk([&](AssertOp a) { asserts.push_back(a); });
  // no halt and no assert: every path ends in sea.unreachable (folding
  // blocked them all), so the assertion cannot fail; the statically safe
  // form (isStaticallySafe)
  const bool blocked = halts.empty() && asserts.empty();
  if (halts.size() != 1 && !blocked) {
    program.emitError("BMC form: expected exactly one sea.halt, found ")
        << halts.size();
    ok = false;
  }

  if (asserts.size() != 1 && !blocked) {
    program.emitError("BMC form: expected exactly one sea.assert, found ")
        << asserts.size();
    ok = false;
  } else if (halts.size() == 1 &&
             nextNonPrintOp(asserts.front()) != halts.front().getOperation()) {
    asserts.front().emitError(
        "BMC form: sea.assert must be immediately before sea.halt");
    ok = false;
  }

  for (Block &b : body) {
    if (auto cbr = dyn_cast<CondBrOp>(b.getTerminator()))
      if (cbr.getTrueDest() == cbr.getFalseDest()) {
        cbr.emitError("BMC form: sea.cond_br targets must be distinct");
        ok = false;
      }
    // A critical edge goes from a block with several successors to a block
    // with several predecessors.
    unsigned npreds = std::distance(b.pred_begin(), b.pred_end());
    if (npreds > 1)
      for (Block *p : b.getPredecessors())
        if (p->getNumSuccessors() > 1) {
          p->getTerminator()->emitError("BMC form: critical edge to a block "
                                        "with several predecessors");
          ok = false;
        }
  }

  // Loop-free: no edge closes a cycle (DFS colors). Iterative: a path of
  // the program is as long as its unrolling. A frame is a block on the DFS
  // path and the index of its next successor.
  if (!body.empty()) {
    llvm::DenseMap<Block *, int> color; // 1 on stack, 2 done
    SmallVector<std::pair<Block *, unsigned>> path{{&body.front(), 0}};
    color[&body.front()] = 1;
    while (!path.empty()) {
      auto &[b, next] = path.back();
      if (next == b->getNumSuccessors()) {
        color[b] = 2;
        path.pop_back();
        continue;
      }
      Block *s = b->getSuccessor(next++);
      if (color.lookup(s) == 1) {
        b->getTerminator()->emitError(
            "BMC form: the program has a loop (sea-vc --lower --unroll=k "
            "unrolls it)");
        ok = false;
        break;
      }
      if (!color.count(s)) {
        color[s] = 1;
        path.push_back({s, 0}); // invalidates b, next
      }
    }
  }

  return success(ok);
}

bool isStaticallySafe(ProgramOp program) {
  Region &body = program.getBody();
  if (body.empty())
    return true;
  llvm::DenseSet<Block *> reached;
  SmallVector<Block *> work{&body.front()};
  while (!work.empty()) {
    Block *b = work.pop_back_val();
    if (!reached.insert(b).second)
      continue;
    if (isa<HaltOp>(b->getTerminator()))
      return false;
    for (Block *s : b->getSuccessors())
      work.push_back(s);
  }
  return true;
}

Expr VCGen::computePathCondForBb(Block &bb,
                                 const llvm::DenseSet<Block *> &reached,
                                 OpSemContext &ctx) {
  ExprFactory &efac = ctx.efac();
  // -- predecessors reachable from the entry (others never execute)
  SmallVector<Block *> preds;
  for (Block *p : bb.getPredecessors())
    if (reached.contains(p))
      preds.push_back(p);

  ExprVector edges;
  for (Block *pred : preds)
    edges.push_back(ctx.read(sem.mkSymbReg(pred)));

  // -- update constant representing current bb
  Expr bbV = ctx.havoc(sem.mkSymbReg(&bb));
  // -- case splitting may fix the guard (sea/VC/Split.h): the successors
  // -- read it from the store
  if (ctx.guardHook) {
    Expr g = ctx.guardHook(&bb, bbV);
    if (g != bbV) {
      bbV = g;
      ctx.values().write(sem.mkSymbReg(&bb), bbV);
    }
  }

  // -- an edge into bb is (SRC && DST). SeaHorn's VCGen also introduces an
  // -- edge variable for critical edges; BMC form has none (verifyBmcForm),
  // -- so every edge into a join leaves a block with one successor.
  for (unsigned i = 0, sz = preds.size(); i < sz; ++i) {
    assert((sz == 1 || preds[i]->getNumSuccessors() == 1) &&
           "critical edge: the program is not in BMC form");
    edges[i] = mk<AND>(bbV, edges[i]);
  }

  // -- b_j -> (b1 & e_{1,j} | b2 & e_{2,j} | ...)
  ctx.addSide(mk<IMPL>(bbV, boolop::lor(edges, efac)));

  // -- relate predecessors and conditions under which control flows from them
  for (unsigned i = 0, sz = preds.size(); i < sz; ++i) {
    Expr savedPc = ctx.getPathCond();
    ctx.setPathCond(edges[i]);
    sem.execBr(*preds[i], bb, ctx);
    ctx.setPathCond(savedPc);
  }

  // -- block arguments (PHI nodes): new values
  if (bb.getNumArguments() > 0) {
    std::vector<SmallVector<Expr>> vals;
    for (unsigned j = 0, sz = preds.size(); j < sz; ++j) {
      vals.push_back(sem.execPhi(bb, *preds[j], ctx));
      assert(vals.back().size() == bb.getNumArguments());
    }
    for (BlockArgument arg : bb.getArguments()) {
      unsigned i = arg.getArgNumber();
      Expr reg = sem.mkSymbReg(arg);
      if (join == JoinEncoding::Ite && cases) {
        // -- the same join as below, through a cases term (--vc-join-cases)
        SmallVector<Expr> col;
        for (auto &v : vals)
          col.push_back(v[i]);
        std::string why;
        Expr val = cases->join(edges, col,
                               isa<MemType>(arg.getType()) ? JoinKind::Memory
                                                           : JoinKind::Value,
                               why);
        if (!val) {
          diag::error("vc.cases-join", "join of a block argument: " + why,
                      bb.getParentOp()->getLoc());
          return Expr();
        }
        ctx.write(reg, val);
      } else if (join == JoinEncoding::Ite) {
        // -- the edges are disjoint and one holds whenever bb executes:
        // -- the last edge is the default
        Expr val = vals.back()[i];
        for (unsigned j = preds.size() - 1; j > 0; --j)
          val = boolop::lite(edges[j - 1], vals[j - 1][i], val);
        ctx.write(reg, val);
      } else {
        Expr phi = ctx.havoc(reg);
        // a pointer joins by pointer equality (S2g; Equality refuses ptr(w))
        const bool ptrArg = sem.ptrSorted() && isa<AddrType>(arg.getType());
        for (unsigned j = 0, sz = preds.size(); j < sz; ++j)
          ctx.addSide(
              boolop::limp(edges[j], ptrArg ? Expr(mk<PTR_EQ>(phi, vals[j][i]))
                                            : Expr(mk<EQ>(phi, vals[j][i]))));
      }
    }
  }
  // -- the pointer companions of memory arguments (PtrSort S6), joined
  // -- like the memories (ite)
  if (bb.getNumArguments() > 0 && join == JoinEncoding::Ite)
    if (failed(sem.joinCompanions(bb, preds, edges, ctx, cases.get())))
      return Expr();
  if (ctx.defHook)
    for (BlockArgument arg : bb.getArguments())
      ctx.defHook(arg);
  return bbV;
}

LogicalResult VCGen::genVc(ProgramOp program, OpSemContext &ctx) {
  // A read can be pushed through a join only if the joined memory is an ite
  // (docs/design/SeaM.md, "Depends on the ite join encoding").
  if (sem.seam() && join != JoinEncoding::Ite) {
    diag::error("vc.seam-join",
                "SeaM needs --vc-join=ite: under eq a joined memory is a "
                "fresh constant and the rewriter cannot read through it",
                program.getLoc());
    return failure();
  }
  Block *entry = &program.getBody().front();
  llvm::ReversePostOrderTraversal<Block *> rpot(entry);
  llvm::DenseSet<Block *> reached(rpot.begin(), rpot.end());
  Expr trueE = mk<TRUE>(ctx.efac());

  // -- progress (setProgress): count the work, report through the op hook
  EncodeProgress prog;
  std::function<void(Operation &)> savedOpHook;
  if (progress) {
    for (Block *bb : rpot) {
      ++prog.blocksTotal;
      prog.opsTotal += std::distance(bb->without_terminator().begin(),
                                     bb->without_terminator().end());
    }
    savedOpHook = std::move(ctx.opHook);
    ctx.opHook = [this, &prog, &savedOpHook](Operation &op) {
      if (savedOpHook)
        savedOpHook(op);
      ++prog.ops;
      prog.op = &op;
      progress(prog);
    };
  }
  llvm::scope_exit restoreOpHook([&] {
    if (progress)
      ctx.opHook = std::move(savedOpHook);
  });
  bool isEntry = true;
  for (Block *bb : rpot) {
    Expr bbV;
    if (isEntry) {
      // -- initialize bb-exec register; the entry block is unconditional
      bbV = ctx.havoc(sem.mkSymbReg(bb));
      ctx.setPathCond(trueE);
      TimeScope exec(execTimer);
      if (failed(sem.exec(*bb, ctx)))
        return failure();
    } else {
      {
        TimeScope join(joinTimer);
        bbV = computePathCondForBb(*bb, reached, ctx);
      }
      if (!bbV) // a refused cases join (--vc-join-cases), reported
        return failure();
      TimeScope exec(execTimer);
      if (failed(sem.exec(*bb, ctx.pc(bbV))))
        return failure();
    }
    isEntry = false;
    guards[bb] = bbV;
    if (progress) {
      ++prog.blocks;
      prog.op = nullptr;
      progress(prog);
    }
    // -- reachability (setReach): neither end of a path constrains the
    // -- blocks before it
    if (reach)
      continue;
    // -- the unique exit is asserted to always be reachable
    if (isa<HaltOp>(bb->getTerminator()))
      ctx.addSide(bbV);
    // -- a block ending in sea.unreachable cannot execute
    if (isa<UnreachableOp>(bb->getTerminator()))
      ctx.addSide(boolop::lneg(bbV));
  }
  return success();
}

Expr mkQuery(OpSemContext &ctx) {
  ExprFactory &efac = ctx.efac();
  ExprVector conj(ctx.side().begin(), ctx.side().end());
  ExprVector props(ctx.guarantees().begin(), ctx.guarantees().end());
  conj.push_back(boolop::lneg(boolop::land(props, efac)));
  return boolop::land(conj, efac);
}

namespace {
/// True by identity alone, without a solver: `true`, `x = x` (hash-consed
/// terms: one node), `ite(c, t, e)` read as t when c is, and the Boolean
/// connectives over such terms. Exact (each rule is an identity); not
/// complete. Memoized: the terms are DAGs.
class TrivialTruth {
public:
  bool isTrue(const Expr &e) {
    if (auto it = memo.find(e.get()); it != memo.end())
      return it->second;
    bool v = compute(e);
    memo[e.get()] = v;
    return v;
  }

private:
  /// \p e with every leading ite whose condition is trivially true
  /// replaced by its then-branch
  Expr resolve(Expr e) {
    while (isOpX<ITE>(e) && isTrue(e->arg(0)))
      e = e->arg(1);
    return e;
  }
  bool isFalse(const Expr &e) {
    return isOpX<FALSE>(e) || (isOpX<NEG>(e) && isTrue(e->arg(0)));
  }
  bool compute(const Expr &e) {
    if (isOpX<TRUE>(e))
      return true;
    if (isOpX<NEG>(e))
      return isOpX<FALSE>(e->arg(0));
    if (isOpX<EQ>(e) || isOpX<IFF>(e))
      return e->arity() == 2 && resolve(e->arg(0)) == resolve(e->arg(1));
    if (isOpX<IMPL>(e))
      return isTrue(e->arg(1)) || isFalse(e->arg(0));
    if (isOpX<AND>(e))
      return llvm::all_of(llvm::make_range(e->args_begin(), e->args_end()),
                          [&](const Expr &a) { return isTrue(a); });
    if (isOpX<OR>(e))
      return llvm::any_of(llvm::make_range(e->args_begin(), e->args_end()),
                          [&](const Expr &a) { return isTrue(a); });
    if (isOpX<ITE>(e))
      return isTrue(e->arg(0)) ? isTrue(e->arg(1))
                               : isTrue(e->arg(1)) && isTrue(e->arg(2));
    return false;
  }
  std::unordered_map<const ENode *, bool> memo;
};
} // namespace

const char *goalConstantCause(const OpSemContext &ctx) {
  if (ctx.guarantees().empty())
    return "no-assert";
  TrivialTruth t;
  if (llvm::all_of(ctx.guarantees(),
                   [&](const Expr &g) { return t.isTrue(g); }))
    return "folded";
  return nullptr;
}

LogicalResult verifyUniqueNames(Expr e, std::string &clash, bool *reserved) {
  if (reserved)
    *reserved = false;
  ExprSet consts;
  filter(e, bind::IsConst(), std::inserter(consts, consts.begin()));
  llvm::StringMap<Expr> byName;
  for (Expr c : consts) {
    std::ostringstream os;
    os << *bind::fname(bind::fname(c));
    if (llvm::StringRef(os.str()).starts_with(uf::kPrefix)) {
      clash = os.str();
      if (reserved)
        *reserved = true;
      return failure();
    }
    auto [it, inserted] = byName.try_emplace(os.str(), c);
    if (!inserted && it->second != c) {
      clash = os.str();
      return failure();
    }
  }
  // the uninterpreted functions: one declaration per name
  ExprSet apps;
  filter(
      e, [](Expr x) { return uf::isApp(x.get()); },
      std::inserter(apps, apps.begin()));
  for (Expr a : apps) {
    Expr d(a->first());
    auto [it, inserted] = byName.try_emplace(uf::declName(d.get()), d);
    if (!inserted && it->second != d) {
      clash = uf::declName(d.get());
      return failure();
    }
  }
  return success();
}

} // namespace sea
