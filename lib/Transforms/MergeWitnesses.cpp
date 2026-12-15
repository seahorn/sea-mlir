// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- MergeWitnesses.cpp - witness nondets -> one shared nondet ----------===//
//
// sea-merge-witnesses (docs/design/WitnessMerge.md): nondets whose values
// matter only to asserts share one nondet, and the addresses they index
// become one term.
//
// Witness. A sea.nondet w (an integer) whose forward cone C(w) -- w, and
// the results of every op with an operand in C(w) among: ops without
// memory effects, regions or successors (pure value ops), sea.load, and
// the block arguments a sea.br / sea.cond_br passes a value of C(w) to --
// is used, outside those ops, only as the condition of a sea.assert. Not a
// witness (refused, by the first such use): an assume (`assume`), a
// cond_br condition (`branch`), another terminator (`control`), a strong
// print (`print`), an op with a no-wrap promise (nsw / nuw, a flagged
// ptr.index: `flags`; sea-wrap-flags would turn it into an assume or an
// assert at the merged value), any other op (`effect`: a store, a call,
// an allocation, ...). The cone is checked for every candidate: the mark
// kWitnessAttr (sea-lower-box-all{witness}) only selects the candidates.
//
// Obligations. The condition of each assert, split at i1 sea.and, is a
// conjunction of leaves; the obligations of w are the leaves in C(w).
//
// Merge. Witnesses of one type form classes, greedily in program order: a
// witness joins the first class none of whose members shares an
// obligation with it. A class of two or more gets one nondet c at the
// program's entry (fresh site, callee witness.<k>, marked kWitnessAttr)
// and each member w is replaced by c, or, re-indexed, by c - o_w.
// Exact for the safety query (fails iff the original fails): a run of the
// merged program is a run of the original with the members set to c
// (c - o_w); and if the original first fails at an assert with leaf l
// false, at most one member w of each class is in l's cone, so the merged
// program with c = w's value (+ o_w) runs the same up to that assert
// (witnesses decide nothing but assert conditions) and fails there or
// earlier.
//
// Re-index. A member w used as the offset of `ptr.add q, w` with q a chain
// `ptr.add(... ptr.add(b, o_1) ..., o_m)` (m >= 0), b and the o_i outside
// every witness cone and the o_i dominating w. Its re-index base p is the
// deepest pointer of the chain (b, ptr.add(b, o_1), ...) that every
// re-indexed member of its class with the same b has in its chain (by SSA
// value; q itself for a member alone with its b): with q = ptr.add(...
// ptr.add(p, o_k) ..., o_m), w := c - (o_k + ... + o_m), and every
// `ptr.add q, w` becomes `ptr.add p, c` (one op per base p and class,
// after p's definition): every such address of a class over p is one
// term, and a row base p = ptr.add(b, s) stays in it, so s still cancels
// against the addresses of writes relative to p. c -> c - o is a
// bijection for each state, so the argument above holds with c = w's
// value + o_w.
//
// Contract.
//   Accepts: any sea.program (no region op uses a cone value but through
//     a refusal: a yield is `control`); one whose CFG has a cycle is left
//     as it is (counter cyclic=1): the argument is for loop-free programs,
//     the VC's form.
//   Produces: the merged program; on it kMergeWitnessesStatsAttr (the
//     counters), which sea-split-asserts refuses when merged > 0: turning
//     an assert into an assume makes its witnesses assume-witnesses, for
//     which merging is not exact. Run it on the safety query only (not
//     before a split into asserts, nor for reachability: sea-vc runs it
//     only in its plain job).
//   Refused too (reason `nested`): a nondet in a nested region (a
//     sea.loop body): the shared nondet at the entry would not reach it.
//   Checked: no merged nondet left (by site and context); each shared
//     nondet dominates every use (sea-merge-witnesses.postcondition).
//
//===----------------------------------------------------------------------===//

#include "PassUtils.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Support/Log.h"
#include "sea/Transforms/Passes.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/Dominance.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "mlir/Pass/Pass.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/StringMap.h"

using namespace mlir;

namespace sea {

static log::Tag logMerge("lower.merge-witnesses", 2,
                         "sea-merge-witnesses: the counters of a run (1), "
                         "each refusal and class (2)");

namespace {

class MergeWitnessesPass
    : public PassWrapper<MergeWitnessesPass, OperationPass<ProgramOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(MergeWitnessesPass)

  MergeWitnessesPass() = default;
  MergeWitnessesPass(const MergeWitnessesPass &other) : PassWrapper(other) {}

  StringRef getArgument() const final { return "sea-merge-witnesses"; }
  StringRef getDescription() const final {
    return "Merge witness nondets (values used only by assert conditions) "
           "of one type into one nondet, no two in one conjunct, and "
           "re-index the addresses they offset to one term "
           "(docs/design/WitnessMerge.md)";
  }

  void runOnOperation() override;

  Option<bool> all{*this, "all",
                   llvm::cl::desc("Candidates: every integer sea.nondet, not "
                                  "only those marked sea.witness (the cone "
                                  "is checked either way)"),
                   llvm::cl::init(false)};
  Option<bool> reindex{
      *this, "reindex",
      llvm::cl::desc("Re-index ptr.add(q, w) to ptr.add(p, c), p the deepest "
                     "base of q's chain the class's members over one object "
                     "share, with w = c - (offsets of q above p)"),
      llvm::cl::init(true)};
};

bool hasWrapPromise(Operation *op) {
  if (op->hasAttr("nsw") || op->hasAttr("nuw"))
    return true;
  if (auto pi = dyn_cast<PtrIndexOp>(op))
    return pi.getInbounds() || pi.getNusw() || pi.getNuw();
  return false;
}

/// The forward cone of a nondet, or the reason it is not a witness.
struct Cone {
  llvm::SetVector<Value> values;
  StringRef refusal; // empty: a witness
  Operation *at = nullptr;
};

Cone coneOf(Value w) {
  Cone c;
  c.values.insert(w);
  for (size_t i = 0; i < c.values.size(); ++i) {
    Value v = c.values[i];
    for (OpOperand &use : v.getUses()) {
      Operation *user = use.getOwner();
      auto refuse = [&](StringRef why) {
        c.refusal = why;
        c.at = user;
      };
      if (isa<AssertOp>(user))
        continue;
      if (auto cbr = dyn_cast<CondBrOp>(user)) {
        if (use.getOperandNumber() == 0) {
          refuse("branch");
          return c;
        }
      }
      if (auto br = dyn_cast<BranchOpInterface>(user)) {
        // a successor operand: the block argument it passes to
        bool found = false;
        for (unsigned s = 0, e = user->getNumSuccessors(); s < e; ++s) {
          SuccessorOperands so = br.getSuccessorOperands(s);
          MutableOperandRange fwd = so.getMutableForwardedOperands();
          for (unsigned k = 0, n = fwd.size(); k < n; ++k)
            if (&fwd[k] == &use) {
              c.values.insert(user->getSuccessor(s)->getArgument(
                  so.getProducedOperandCount() + k));
              found = true;
            }
        }
        if (!found) {
          refuse("control");
          return c;
        }
        continue;
      }
      if (isa<AssumeOp>(user)) {
        refuse("assume");
        return c;
      }
      if (user->hasTrait<OpTrait::IsTerminator>()) {
        refuse("control");
        return c;
      }
      if (isPrintOp(user)) {
        refuse("print");
        return c;
      }
      if (hasWrapPromise(user)) {
        refuse("flags");
        return c;
      }
      if (user->getNumRegions() || user->getNumSuccessors() ||
          !(isa<LoadOp>(user) || isMemoryEffectFree(user))) {
        refuse("effect");
        return c;
      }
      for (Value r : user->getResults())
        c.values.insert(r);
    }
  }
  return c;
}

/// The leaves of an assert's condition split at i1 sea.and.
void leavesOf(Value v, llvm::SetVector<Value> &out) {
  if (auto a = v.getDefiningOp<AndOp>(); a && a.getType().isInteger(1)) {
    leavesOf(a.getLhs(), out);
    leavesOf(a.getRhs(), out);
    return;
  }
  out.insert(v);
}

struct Witness {
  NondetOp op;
  llvm::SmallDenseSet<Value, 4> obligations;
};

} // namespace

/// Whether the program's CFG has a cycle (a block reachable from itself).
static bool hasCycle(Region &region) {
  llvm::DenseMap<Block *, int> state; // 1: on the DFS stack, 2: done
  SmallVector<std::pair<Block *, unsigned>> stack;
  for (Block &root : region) {
    if (state.count(&root))
      continue;
    stack.push_back({&root, 0});
    state[&root] = 1;
    while (!stack.empty()) {
      auto &[b, i] = stack.back();
      if (i < b->getNumSuccessors()) {
        Block *s = b->getSuccessor(i++);
        auto it = state.find(s);
        if (it == state.end()) {
          state[s] = 1;
          stack.push_back({s, 0});
        } else if (it->second == 1) {
          return true;
        }
        continue;
      }
      state[b] = 2;
      stack.pop_back();
    }
  }
  return false;
}

void MergeWitnessesPass::runOnOperation() {
  ProgramOp program = getOperation();
  MLIRContext *ctx = &getContext();
  // loop-free programs only (the VC's form; the argument counts one
  // execution of each nondet per run): a cycle merges nothing, said by
  // the counter cyclic=1
  if (hasCycle(program.getBody())) {
    auto i64 = IntegerType::get(ctx, 64);
    program->setAttr(
        kMergeWitnessesStatsAttr,
        DictionaryAttr::get(ctx, {NamedAttribute(StringAttr::get(ctx, "cyclic"),
                                                 IntegerAttr::get(i64, 1)),
                                  NamedAttribute(StringAttr::get(ctx, "merged"),
                                                 IntegerAttr::get(i64, 0))}));
    SEA_LOG(logMerge, log::Flow).msg("cyclic").kv("merged", uint64_t(0));
    markAllAnalysesPreserved();
    return;
  }
  // the obligations: every assert's leaves
  llvm::DenseSet<Value> leaves;
  program.walk([&](AssertOp a) {
    llvm::SetVector<Value> ls;
    leavesOf(a.getCond(), ls);
    leaves.insert(ls.begin(), ls.end());
  });

  uint64_t candidates = 0, unused = 0, merged = 0, shared = 0, reindexed = 0;
  llvm::StringMap<uint64_t> refused;
  SmallVector<Witness> witnesses;
  llvm::DenseSet<Value> inCone; // every witness's cone
  program.walk([&](NondetOp nd) {
    if (!isa<IntegerType>(nd.getType()) || (!all && !nd->hasAttr(kWitnessAttr)))
      return;
    ++candidates;
    if (nd->getParentRegion() != &program.getBody()) {
      ++refused["nested"];
      SEA_LOG(logMerge, log::Object)
          .msg("refused")
          .kv("reason", "nested")
          .at(nd.getLoc());
      return;
    }
    Cone c = coneOf(nd.getResult());
    if (!c.refusal.empty()) {
      ++refused[c.refusal];
      SEA_LOG(logMerge, log::Object)
          .msg("refused")
          .kv("reason", c.refusal)
          .kv("user", c.at->getName().getStringRef())
          .at(nd.getLoc());
      return;
    }
    Witness w{nd, {}};
    for (Value v : c.values)
      if (leaves.contains(v))
        w.obligations.insert(v);
    if (w.obligations.empty()) {
      ++unused; // no assert reads it: nothing to merge
      return;
    }
    inCone.insert(c.values.begin(), c.values.end());
    witnesses.push_back(std::move(w));
  });

  // classes per type, greedily in program order
  struct Class {
    SmallVector<Witness *> members;
    llvm::DenseSet<Value> obligations;
  };
  llvm::MapVector<Type, SmallVector<Class>> classes;
  for (Witness &w : witnesses) {
    SmallVector<Class> &cs = classes[w.op.getType()];
    Class *home = nullptr;
    for (Class &c : cs)
      if (llvm::none_of(w.obligations,
                        [&](Value o) { return c.obligations.contains(o); })) {
        home = &c;
        break;
      }
    if (!home)
      home = &cs.emplace_back();
    home->members.push_back(&w);
    home->obligations.insert(w.obligations.begin(), w.obligations.end());
  }

  // the independence check, separately from the classing: no obligation
  // (conjunct of an assert) depends on two members of one class (the cone
  // condition does not imply it: assert(P1(w1) or P2(w2)) has two
  // witnesses, and merging them would need one value failing both)
  for (auto &entryTC : classes)
    for (Class &cl : entryTC.second) {
      llvm::DenseMap<Value, unsigned> uses;
      for (Witness *w : cl.members)
        for (Value o : w->obligations)
          if (++uses[o] > 1) {
            (void)postconditionFailed("sea-merge-witnesses",
                                      "a class with two witnesses in one "
                                      "conjunct of an assert",
                                      w->op);
            return signalPassFailure();
          }
    }

  // fresh sites, after every site of the program
  uint64_t nextSite = 0;
  program.walk([&](Operation *op) {
    if (auto s = op->getAttrOfType<IntegerAttr>("site"))
      nextSite = std::max<uint64_t>(nextSite, s.getValue().getZExtValue() + 1);
  });

  Block &entry = program.getBody().front();
  DominanceInfo dom(program);
  // the re-index plans, all made on the program before any rewrite: an
  // address `ptr.add q, w` whose chain q = ptr.add(... ptr.add(b, o_1)
  // ..., o_m) has its base and offsets outside every witness cone (so no
  // rewrite of another member touches them) and the offsets dominating w.
  // The members of a class with one innermost base b are re-indexed to the
  // deepest pointer of their chains they all share (b, or a row base
  // ptr.add(b, s) all of them start from): re-indexing past it would turn
  // `q + w`, which cancels s against the writes at that row base, into
  // `b + c` and `c - (s + o)`, in which s stays
  struct Plan {
    PtrAddOp addr;
    Value base;
    SmallVector<Value> offs;  // offs[i]: the offset of links[i]
    SmallVector<Value> links; // q = links[0], ..., links[m] = b
  };
  llvm::DenseMap<Operation *, Plan> plans;
  for (auto &entryTC : classes)
    for (Class &cl : entryTC.second) {
      if (cl.members.size() < 2 || !reindex)
        continue;
      for (Witness *w : cl.members) {
        NondetOp nd = w->op;
        Plan plan;
        for (Operation *u : nd->getUsers())
          if (auto pa = dyn_cast<PtrAddOp>(u);
              pa && pa.getOffset() == nd.getResult() &&
              pa.getPtr() != nd.getResult()) {
            plan.addr = pa;
            break;
          }
        if (!plan.addr)
          continue;
        plan.base = plan.addr.getPtr();
        plan.links.push_back(plan.base);
        while (auto pa = plan.base.getDefiningOp<PtrAddOp>()) {
          plan.offs.push_back(pa.getOffset());
          plan.base = pa.getPtr();
          plan.links.push_back(plan.base);
        }
        bool ok = !inCone.contains(plan.base) &&
                  llvm::all_of(plan.offs, [&](Value o) {
                    return !inCone.contains(o) && o.getType() == nd.getType() &&
                           dom.properlyDominates(o, nd);
                  });
        if (ok)
          plans[nd] = std::move(plan);
      }
      // per innermost base, the longest chain prefix (from the base) all
      // members share, by SSA value; each member keeps the offsets above it
      llvm::MapVector<Value, SmallVector<Plan *>> byBase;
      for (Witness *w : cl.members)
        if (auto it = plans.find(w->op); it != plans.end())
          byBase[it->second.base].push_back(&it->second);
      for (auto &entryB : byBase) {
        SmallVector<Plan *> &group = entryB.second;
        // the j-th link above the base, of a plan with at least j links
        auto above = [](Plan *p, size_t j) {
          return p->links[p->links.size() - 1 - j];
        };
        size_t depth = 0; // links shared above the base
        while (llvm::all_of(group, [&](Plan *p) {
          return p->links.size() > depth + 1 &&
                 above(p, depth + 1) == above(group.front(), depth + 1);
        }))
          ++depth;
        for (Plan *p : group) {
          size_t cut = p->links.size() - 1 - depth;
          p->base = p->links[cut];
          p->offs.resize(cut);
        }
      }
    }
  OpBuilder b(ctx);
  Operation *lastShared = nullptr;
  llvm::DenseSet<std::pair<uint64_t, Attribute>> mergedSites;
  for (auto &entryTC : classes) {
    Type type = entryTC.first;
    SmallVector<Class> &cs = entryTC.second;
    for (Class &cl : cs) {
      if (cl.members.size() < 2)
        continue;
      Location loc = cl.members.front()->op.getLoc();
      std::string name = "witness." + std::to_string(shared);
      if (lastShared)
        b.setInsertionPointAfter(lastShared);
      else
        b.setInsertionPointToStart(&entry);
      auto c = NondetOp::create(
          b, NameLoc::get(StringAttr::get(ctx, name), loc), type,
          b.getStringAttr(name), b.getI64IntegerAttr(nextSite++),
          /*ctx=*/ArrayAttr());
      c->setAttr(kWitnessAttr, b.getUnitAttr());
      lastShared = c;
      ++shared;
      // ptr.add(b, c), one per base
      llvm::DenseMap<Value, Value> sharedAddr;
      auto addrOf = [&](Value base) -> Value {
        if (Value a = sharedAddr.lookup(base))
          return a;
        OpBuilder::InsertionGuard g(b);
        if (auto arg = dyn_cast<BlockArgument>(base)) {
          if (arg.getOwner() == &entry)
            b.setInsertionPointAfter(c);
          else
            b.setInsertionPointToStart(arg.getOwner());
        } else {
          b.setInsertionPointAfter(base.getDefiningOp());
        }
        Value a = PtrAddOp::create(b, c.getLoc(), base.getType(), base, c);
        sharedAddr[base] = a;
        return a;
      };
      for (Witness *w : cl.members) {
        NondetOp nd = w->op;
        ++merged;
        const Plan &plan = plans[nd];
        PtrAddOp addr = plan.addr;
        Value base = plan.base;
        ArrayRef<Value> offs = plan.offs;
        b.setInsertionPoint(nd);
        Value x = c;
        if (addr) {
          Value q = addr.getPtr();
          Value off;
          for (Value o : offs)
            off = off ? Value(AddOp::create(b, nd.getLoc(), off, o)) : o;
          if (off)
            x = SubOp::create(b, nd.getLoc(), c, off);
          Value a = addrOf(base);
          SmallVector<PtrAddOp> same;
          for (Operation *u : nd->getUsers())
            if (auto pa = dyn_cast<PtrAddOp>(u);
                pa && pa.getPtr() == q && pa.getOffset() == nd.getResult())
              same.push_back(pa);
          for (PtrAddOp pa : same) {
            pa.getResult().replaceAllUsesWith(a);
            pa.erase();
          }
          ++reindexed;
        }
        nd.getResult().replaceAllUsesWith(x);
        mergedSites.insert({nd.getSite(), nd.getCtxAttr()});
        nd.erase();
      }
      SEA_LOG(logMerge, log::Object)
          .msg("class")
          .kv("members", uint64_t(cl.members.size()))
          .at(c.getLoc());
    }
  }

  // postcondition: the merged nondets are gone, the shared ones dominate
  // their uses
  WalkResult left = program.walk([&](NondetOp nd) {
    return mergedSites.count({nd.getSite(), nd.getCtxAttr()})
               ? WalkResult::interrupt()
               : WalkResult::advance();
  });
  if (left.wasInterrupted()) {
    (void)postconditionFailed("sea-merge-witnesses", "a merged nondet left",
                              program);
    return signalPassFailure();
  }
  WalkResult bad = program.walk([&](NondetOp nd) {
    if (!nd->hasAttr(kWitnessAttr) || nd->getBlock() != &entry)
      return WalkResult::advance();
    for (Operation *u : nd->getUsers())
      if (!dom.dominates(nd.getOperation(), u))
        return WalkResult::interrupt();
    return WalkResult::advance();
  });
  if (bad.wasInterrupted()) {
    (void)postconditionFailed("sea-merge-witnesses",
                              "a shared nondet that does not dominate a use",
                              program);
    return signalPassFailure();
  }

  SmallVector<NamedAttribute> stats;
  auto stat = [&](StringRef key, uint64_t v) {
    stats.push_back(
        NamedAttribute(StringAttr::get(ctx, key),
                       IntegerAttr::get(IntegerType::get(ctx, 64), v)));
  };
  uint64_t refusedAll = 0;
  for (auto &e : refused)
    refusedAll += e.getValue();
  stat("candidates", candidates);
  stat("witnesses", witnesses.size());
  stat("unused", unused);
  stat("merged", merged);
  stat("shared", shared);
  stat("reindexed", reindexed);
  stat("refused", refusedAll);
  for (StringRef why :
       {"assume", "branch", "control", "print", "flags", "effect", "nested"})
    if (uint64_t n = refused.lookup(why))
      stat(("refused-" + why).str(), n);
  program->setAttr(kMergeWitnessesStatsAttr, DictionaryAttr::get(ctx, stats));
  SEA_LOG(logMerge, log::Flow)
      .kv("candidates", candidates)
      .kv("witnesses", uint64_t(witnesses.size()))
      .kv("merged", merged)
      .kv("shared", shared)
      .kv("reindexed", reindexed)
      .kv("refused", refusedAll);
  if (!merged)
    markAllAnalysesPreserved();
}

std::unique_ptr<Pass> createMergeWitnessesPass() {
  return std::make_unique<MergeWitnessesPass>();
}

} // namespace sea
