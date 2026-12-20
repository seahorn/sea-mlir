// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- Replay.cpp - replay a solver model in the interpreter ----*- C++ -*-===//

#include "sea/VC/Replay.h"

#include "sea/Dialect/Sea/FpOps.h"
#include "sea/Expr/ExprAPInt.hh"
#include "sea/Transforms/Passes.h"

#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "llvm/ADT/DenseSet.h"

#include <map>
#include <memory>

using namespace mlir;
using namespace expr;
using namespace expr::op;

namespace sea {

std::optional<llvm::APInt> numeralToAPInt(Expr num, unsigned width) {
  unsigned w;
  if (!num || !bv::isBvNum(num, w) || w != width)
    return std::nullopt;
  // A backend may return a signed numeral: normalize into [0, 2^w).
  mpz_class n = bv::toMpz(num);
  mpz_class mod = mpz_class(1UL) << width;
  n = ((n % mod) + mod) % mod;
  return toAPInt(width, n);
}

FailureOr<llvm::APInt> ModelSource::get(NondetOp op, SiteCtx,
                                        std::string &origin,
                                        std::string &error) {
  unsigned width = op.getType().getIntOrFloatBitWidth();
  Expr t = sem.solverTerm(sem.lookup(op.getResult(), ctx));
  Expr v = t ? model.eval(t, /*complete=*/false) : Expr();
  std::optional<llvm::APInt> val = numeralToAPInt(v, width);
  if (!val) {
    // the model does not constrain it (the evaluation returned a term, not a
    // value): any value is consistent with the model
    if (v && !isOpX<NONDET>(v)) { // NONDET: the evaluation itself failed
      origin = "default";
      return llvm::APInt(width, 0);
    }
    error =
        "model has no numeral for nondet site " + std::to_string(op.getSite());
    return failure();
  }
  origin = "model";
  return *val;
}

FailureOr<llvm::APInt>
ModelSource::getCell(Operation *siteOp, SiteCtx, const llvm::APInt &addr,
                     StringRef object, unsigned cellWidth, std::string &origin,
                     std::string &error) {
  if (!object.empty()) {
    error = "the VC has no model for abstract memories (place first)";
    return failure();
  }
  // The array whose cells the site provides: the region's initial memory,
  // or the fresh array of a memhavoc.
  Expr arr;
  uint64_t site;
  if (auto mn = dyn_cast<MemNondetOp>(siteOp)) {
    arr = sem.lambdaMemory() ? sem.initialArray(mn)
                             : sem.solverTerm(sem.lookup(mn.getResult(), ctx));
    site = mn.getSite();
  } else {
    auto mh = cast<MemHavocOp>(siteOp);
    // the solver's term: with SeaM the array's index sort is ptr(w), erased
    // to bv(w) (PtrSort S2e)
    arr = sem.havocArray(mh);
    if (arr && !sem.lambdaMemory())
      arr = sem.solverTerm(arr);
    site = mh.getSite();
  }
  if (!arr) {
    error = "no VC array for memory site " + std::to_string(site);
    return failure();
  }
  Expr idx = sem.numeral(addr);
  Expr cell = op::array::select(arr, idx);
  Expr cv = model.eval(cell, /*complete=*/false);
  std::optional<llvm::APInt> val = numeralToAPInt(cv, cellWidth);
  if (!val) {
    // unconstrained by the model (a term, not a value): any value
    if (cv && !isOpX<NONDET>(cv)) { // NONDET: the evaluation itself failed
      origin = "default";
      return llvm::APInt(cellWidth, 0);
    }
    error = "model has no numeral for a cell of memory site " +
            std::to_string(site);
    return failure();
  }
  // a numeral may still be a default: a cell no constraint reads (a
  // solver's array `else`, the 0 of a lowering's function); the value is
  // kept, so validation compares the same value
  origin = model.defaultCell(arr, idx) ? "default" : "model";
  return *val;
}

std::optional<llvm::APInt>
ModelSource::peekCell(Operation *siteOp, SiteCtx siteCtx,
                      const llvm::APInt &addr, StringRef object,
                      unsigned cellWidth, std::string &origin) {
  std::string error;
  FailureOr<llvm::APInt> v =
      getCell(siteOp, siteCtx, addr, object, cellWidth, origin, error);
  if (failed(v))
    return std::nullopt;
  return *v;
}

FailureOr<std::optional<llvm::APInt>>
ModelSource::ufValue(Operation *op, ArrayRef<llvm::APInt> args,
                     std::string &origin, std::string &error) {
  // a sea.uf call (no implementation in the module): the table in every
  // run; a math op (isFpMathUf) the table in run A, in run B where its
  // declaration allows the table's value
  const bool modelOnly = isa<CallOp>(op) && ufCallee(op);
  if (!modelOnly && (!sem.fpMathUf() || !isFpMathUf(op) || args.size() != 1))
    return std::optional<llvm::APInt>();
  unsigned width = op->getResult(0).getType().getIntOrFloatBitWidth();
  Expr decl = sem.ufDecl(op);
  SmallVector<Expr> nums;
  for (const llvm::APInt &a : args)
    nums.push_back(sem.numeral(a));
  Expr app = bind::fapp(decl, nums);
  Expr v = model.eval(app, /*complete=*/true);
  std::optional<llvm::APInt> val = numeralToAPInt(v, width);
  if (!val) {
    error =
        "model has no value for " +
        (modelOnly ? "@" + ufNameOf(op) : op->getName().getStringRef().str()) +
        " at its arguments";
    return failure();
  }
  // run B: the model's value of a math op only where its declaration
  // allows it (within the bound of the reference; without ulp: the
  // reference itself), else the reference (FpMath.md, 7.3)
  if (!modelOnly && !ufFromModel) {
    FpBoundCheck c = checkFpBound(op, args[0], *val);
    if (!c.within)
      return std::optional<llvm::APInt>();
    if (*val != c.ref)
      ++tableReads;
  }
  origin = model.defaultCell(decl, app) ? "default" : "model";
  if (modelOnly)
    ++modelOnlyReads;
  return std::optional<llvm::APInt>(*val);
}

RunResult replayPrints(ProgramOp program, solver::Model &model, SeaOpSem &sem,
                       OpSemContext &ctx, const RunOptions &options) {
  ModelSource source(model, sem, ctx);
  RunOptions o = options;
  o.warnEarlierVersion = false; // the validation run counts them
  return interpret(program, source, o);
}

namespace {
/// The concrete pointer companion of a replayed run (PtrIntObservation):
/// address -> bits of the pointer last stored there, one per memory chain
/// (the interpreter runs memory in place: an update hands its chain on).
class PtrIntMonitor {
public:
  explicit PtrIntMonitor(ReplayResult &result) : result(result) {}

  void onOp(Operation &op,
            llvm::function_ref<std::optional<llvm::APInt>(Value)> valueOf) {
    if (isa<MemConstOp, MemNondetOp>(op)) {
      shadows[op.getResult(0)] = fresh();
      return;
    }
    if (auto st = dyn_cast<StoreOp>(op)) {
      std::shared_ptr<Shadow> sh = handOn(st.getMem(), st.getResult());
      if (std::optional<Value> p = storedPointer(st))
        if (auto a = valueOf(st.getAddr()))
          if (auto bits = valueOf(*p))
            (*sh)[*a] = *bits;
      return;
    }
    if (auto mv = dyn_cast<MemMoveOp>(op)) {
      // OpSem: mcopy of the companions for 1-unit cells; else kept
      std::shared_ptr<Shadow> src = shadowOf(mv.getSrc());
      Shadow from = *src; // read before the destination changes
      std::shared_ptr<Shadow> dst = handOn(mv.getMem(), mv->getResult(0));
      auto memTy = cast<MemType>(mv.getMem().getType());
      auto d = valueOf(mv.getAddr()), s = valueOf(mv.getSrcAddr()),
           len = valueOf(mv.getLen());
      if (memTy.getCellUnits() != 1 || !d || !s || !len)
        return;
      llvm::APInt n = len->zextOrTrunc(d->getBitWidth());
      if (len->getActiveBits() > d->getBitWidth())
        n = llvm::APInt::getAllOnes(d->getBitWidth());
      for (auto it = dst->begin(); it != dst->end();) {
        auto cur = it++;
        if ((cur->first - *d).ult(n))
          dst->erase(cur);
      }
      for (auto &[k, v] : from)
        if (llvm::APInt off = k - *s; off.ult(n))
          (*dst)[*d + off] = v;
      return;
    }
    // a fill writes integers: as its expansion's integer stores, kept
    if (isa<MemSetOp, MemHavocOp, MemFillOp, BoxSetOp>(op)) {
      handOn(op.getOperand(0), op.getResult(0)); // kept
      return;
    }
    if (auto br = dyn_cast<BrOp>(op)) {
      bind(br.getDest(), br.getDestOperands());
      return;
    }
    if (auto cbr = dyn_cast<CondBrOp>(op)) {
      std::optional<llvm::APInt> c = valueOf(cbr.getCondition());
      if (!c)
        return;
      if (c->isOne())
        bind(cbr.getTrueDest(), cbr.getTrueDestOperands());
      else
        bind(cbr.getFalseDest(), cbr.getFalseDestOperands());
      return;
    }
    auto fb = dyn_cast<AddrFromBitsOp>(op);
    if (!fb)
      return;
    // OpSem companionLoad: from_bits of a concat whose first byte is a load
    // of a pointer-indexed memory
    Value v = fb.getOperand();
    while (auto cc = v.getDefiningOp<ConcatOp>())
      v = cc.getOperand(1);
    auto ld = v.getDefiningOp<LoadOp>();
    if (!ld || v == fb.getOperand() || !pointerIndexed(ld.getMem()))
      return;
    auto a = valueOf(ld.getAddr());
    auto bits = valueOf(fb.getOperand());
    if (!a || !bits)
      return;
    PtrIntObservation o{&op, ld, *a, *bits, std::nullopt};
    Shadow &sh = *shadowOf(ld.getMem());
    if (auto it = sh.find(*a); it != sh.end())
      o.stored = it->second;
    result.ptrInt.push_back(std::move(o));
  }

private:
  struct KeyLess {
    bool operator()(const llvm::APInt &a, const llvm::APInt &b) const {
      return a.getBitWidth() != b.getBitWidth()
                 ? a.getBitWidth() < b.getBitWidth()
                 : a.ult(b);
    }
  };
  using Shadow = std::map<llvm::APInt, llvm::APInt, KeyLess>;
  static std::shared_ptr<Shadow> fresh() { return std::make_shared<Shadow>(); }

  static bool pointerIndexed(Value mem) {
    auto memTy = dyn_cast<MemType>(mem.getType());
    return memTy && isa<AddrType>(memTy.getIndex());
  }
  /// OpSem storedPointer: the address value a store writes (whole, or the
  /// offset-0 byte of a split one)
  static std::optional<Value> storedPointer(StoreOp st) {
    Value v = st.getValue();
    if (isa<AddrType>(v.getType()))
      return v;
    if (auto ex = v.getDefiningOp<ExtractOp>())
      if (ex.getLow() == 0)
        if (auto tb = ex.getOperand().getDefiningOp<AddrToBitsOp>())
          return tb.getOperand();
    return std::nullopt;
  }
  /// a memory with no recorded producer: empty (OpSem: a fresh companion)
  std::shared_ptr<Shadow> shadowOf(Value mem) {
    std::shared_ptr<Shadow> &sh = shadows[mem];
    if (!sh)
      sh = fresh();
    return sh;
  }
  std::shared_ptr<Shadow> handOn(Value from, Value to) {
    std::shared_ptr<Shadow> sh = shadowOf(from);
    shadows[to] = sh;
    return sh;
  }
  // Replay runs loop-free BMC programs only, so no edge passes a block's own
  // arguments back permuted and binding one argument at a time is a parallel
  // copy here. Memory arguments only share a shadow (nothing is consumed): a
  // version passed twice is rejected by the interpreter's jump() as it runs.
  void bind(Block *dest, ValueRange operands) {
    for (auto [arg, in] : llvm::zip(dest->getArguments(), operands))
      if (isa<MemType>(in.getType()))
        shadows[arg] = shadowOf(in);
  }

  ReplayResult &result;
  llvm::DenseMap<Value, std::shared_ptr<Shadow>> shadows;
};
} // namespace

ReplayResult replayAndValidate(ProgramOp program, solver::Model &model,
                               SeaOpSem &sem, OpSemContext &ctx,
                               bool addr0IsNull, bool memhavocNullNoop,
                               llvm::StringRef perturbOp) {
  ReplayResult result;
  ModelSource source(model, sem, ctx);
  RunOptions options;
  // prints peek cells through the model: a run of their own (replayPrints),
  // so this run's model evaluations (and their counters) are the same with
  // and without them
  options.prints = false;
  options.addr0IsNull = addr0IsNull;
  options.memhavocNullNoop = memhavocNullNoop;
  options.warnEarlierVersion = false; // counted: interp.earlier-version-*
  options.onValue = [&](Value v, const llvm::APInt &interp) {
    ++result.checked;
    Expr t = sem.solverTerm(sem.lookup(v, ctx));
    Expr m = t ? model.eval(t, /*complete=*/false) : Expr();
    std::optional<llvm::APInt> mv = numeralToAPInt(m, interp.getBitWidth());
    if (mv && !perturbOp.empty() && v.getDefiningOp() &&
        v.getDefiningOp()->getName().getStringRef() == perturbOp)
      mv->flipBit(0);
    // a term rather than a value: the model leaves it unconstrained (the
    // value does not matter): nothing to compare
    if (!mv && m && !isOpX<NONDET>(m)) {
      --result.checked;
      ++result.dontCare;
      return;
    }
    if (!mv || *mv != interp)
      result.mismatches.push_back({v, interp, mv});
    else if (isa_and_present<LoadOp>(v.getDefiningOp()))
      result.matchedLoads.insert(v);
  };
  // the A-PTRINT discharge: its property is the guards, not the asserts
  std::optional<PtrIntMonitor> ptrInt;
  if (sem.ptrIntChecking() && sem.companionChecked()) {
    ptrInt.emplace(result);
    options.onOp = [&](Operation &op, auto valueOf) {
      ptrInt->onOp(op, valueOf);
    };
  }
  // under UFs: the path (run A against run B), and run A's values of the
  // abstracted math ops and sea.uf calls
  if (sem.ufAny()) {
    options.recordUfReads = true;
    auto inner = std::move(options.onOp);
    options.onOp = [&, inner](Operation &op, auto valueOf) {
      if (op.getParentRegion() == &program.getBody() &&
          (result.blocks.empty() || result.blocks.back() != op.getBlock()))
        result.blocks.push_back(op.getBlock());
      if (inner)
        inner(op, valueOf);
    };
  }
  result.run = interpret(program, source, options);
  return result;
}

ReplayResult replayReal(ProgramOp program, solver::Model &model, SeaOpSem &sem,
                        OpSemContext &ctx, bool addr0IsNull,
                        bool memhavocNullNoop) {
  ReplayResult result;
  ModelSource source(model, sem, ctx, /*ufFromModel=*/false);
  RunOptions options;
  options.prints = false;
  // run B's values (the bounded ops' rows of a confirmed sat)
  options.recordUfReads = sem.ufAny();
  options.addr0IsNull = addr0IsNull;
  options.memhavocNullNoop = memhavocNullNoop;
  options.warnEarlierVersion = false;
  options.onOp = [&](Operation &op, auto) {
    if (op.getParentRegion() == &program.getBody() &&
        (result.blocks.empty() || result.blocks.back() != op.getBlock()))
      result.blocks.push_back(op.getBlock());
  };
  result.run = interpret(program, source, options);
  return result;
}

namespace {
/// The inputs of the original program from the model of the lowered one
/// (OriginalReplay).
class OriginalSource : public NondetSource {
public:
  OriginalSource(ProgramOp lowered, solver::Model &model, SeaOpSem &sem,
                 OpSemContext &ctx)
      : inner(model, sem, ctx) {
    // a site is not enough: a pass may reuse the number of an op it
    // dropped (sea-lower-fat-pointers after a dropped memhavoc); the key is
    // the kind, the site, the context and the callee / name. A key two ops
    // share maps to none (unmapped).
    lowered.walk([&](Operation *op) {
      if (auto seg = dyn_cast<SegmentOp>(op)) {
        bases[seg.getName()] = seg.getBase();
        return;
      }
      auto s = dyn_cast<NondetSiteOpInterface>(op);
      if (std::optional<Key> k = keyOf(op, s ? ctxEntries(s.getCtxAttr())
                                             : SmallVector<int64_t, 4>())) {
        auto [it, inserted] = sites.try_emplace(*k, op);
        if (!inserted)
          it->second = nullptr;
      }
    });
  }

  /// A sea.uf call: the model's table, as in the lowered program's replay
  /// (no implementation in the module); sea.fp.exp: computed (the real
  /// exp).
  FailureOr<std::optional<llvm::APInt>> ufValue(Operation *op,
                                                ArrayRef<llvm::APInt> args,
                                                std::string &origin,
                                                std::string &error) override {
    if (!ufCallee(op))
      return std::optional<llvm::APInt>();
    return inner.ufValue(op, args, origin, error);
  }

  FailureOr<llvm::APInt> get(NondetOp op, SiteCtx siteCtx, std::string &origin,
                             std::string &error) override {
    return bySite(op.getSite(), siteCtx, op.getCallee(),
                  op.getType().getIntOrFloatBitWidth(), origin, error);
  }
  FailureOr<llvm::APInt> get(StructNondetOp op, SiteCtx siteCtx,
                             std::string &origin, std::string &error) override {
    // sea-scalarize-structs: one sea.nondet of the same site and bits
    return bySite(op.getSite(), siteCtx, op.getCallee(), op.getBitsWidth(),
                  origin, error);
  }

  FailureOr<llvm::APInt> getCell(Operation *siteOp, SiteCtx siteCtx,
                                 const llvm::APInt &addr, StringRef object,
                                 unsigned cellWidth, std::string &origin,
                                 std::string &error) override {
    Operation *low = lookup(siteOp, siteCtx);
    // a memhavoc the lowering dropped (sea-drop-fresh-memhavoc): the lowered
    // program reads these cells from the chain's initial memory, in the
    // root's context (rootCtx); a root whose context is not known from the
    // memhavoc's is unmapped (the replay then decides nothing)
    if (!low && isa<MemHavocOp>(siteOp))
      if (Operation *root = chainRoot(siteOp->getOperand(0)))
        if (std::optional<SiteCtx> rc = rootCtx(root, siteOp, siteCtx))
          low = lookup(root, *rc);
    if (!low)
      return unmapped(cellWidth, origin);
    auto memTy = cast<MemType>(low->getResult(0).getType());
    // a shadow memory with pair keys (sea-lower-shadow): the cell (object,
    // offset) is the key concat(object's base, (w + 1)-bit offset)
    if (auto kt = dyn_cast<KeyType>(memTy.getIndex())) {
      unsigned w = kt.getWidth(), kw = 2 * w + 1;
      auto it = bases.find(object);
      if (object.empty() || it == bases.end())
        return unmapped(cellWidth, origin); // never accessed after lowering
      llvm::APInt at = (it->second.zextOrTrunc(kw) << (w + 1)) |
                       addr.zextOrTrunc(w + 1).zext(kw);
      if (memTy.getCell().getWidth() != cellWidth) {
        error =
            "cell of memory site " + std::to_string(memSiteOf(siteOp)) + ": i" +
            std::to_string(cellWidth) + " in the original program, i" +
            std::to_string(memTy.getCell().getWidth()) + " in the lowered one";
        return failure();
      }
      return inner.getCell(low, siteCtx, at, "", cellWidth, origin, error);
    }
    auto idxTy = dyn_cast<AddrType>(memTy.getIndex());
    if (!idxTy) {
      error = "the lowered memory of site " +
              std::to_string(memSiteOf(siteOp)) + " is not address-indexed";
      return failure();
    }
    llvm::APInt at = addr.zextOrTrunc(idxTy.getWidth());
    if (!object.empty()) {
      auto it = bases.find(object);
      if (it == bases.end())
        return unmapped(cellWidth, origin); // never accessed after lowering
      at = it->second.zextOrTrunc(idxTy.getWidth()) + at;
    }
    unsigned lowWidth = memTy.getCell().getWidth();
    if (lowWidth == cellWidth)
      return inner.getCell(low, siteCtx, at, "", cellWidth, origin, error);
    // sea-widen-memory: aligned k-byte words over byte cells
    if (memTy.getLayout() != MemLayout::aligned || lowWidth % cellWidth) {
      error = "cell of memory site " + std::to_string(memSiteOf(siteOp)) +
              ": i" + std::to_string(cellWidth) +
              " in the original program, i" + std::to_string(lowWidth) +
              " in the lowered one (not an aligned word of such cells)";
      return failure();
    }
    unsigned k = lowWidth / cellWidth;
    uint64_t byte = at.urem(k);
    FailureOr<llvm::APInt> word =
        inner.getCell(low, siteCtx, at - byte, "", lowWidth, origin, error);
    if (failed(word))
      return failure();
    return word->extractBits(cellWidth, byte * cellWidth);
  }

private:
  using Key = std::tuple<StringRef, std::string, std::string>;
  /// the op kind (a sea.struct.nondet: the sea.nondet it becomes), site
  /// and context (siteKey) and callee / name of a nondet site
  static std::optional<Key> keyOf(Operation *op, SiteCtx siteCtx) {
    if (auto nd = dyn_cast<NondetOp>(op))
      return Key{NondetOp::getOperationName(), siteKey(nd.getSite(), siteCtx),
                 nd.getCallee().str()};
    if (auto mn = dyn_cast<MemNondetOp>(op))
      return Key{MemNondetOp::getOperationName(),
                 siteKey(mn.getSite(), siteCtx), mn.getName().str()};
    if (auto mh = dyn_cast<MemHavocOp>(op))
      return Key{MemHavocOp::getOperationName(), siteKey(mh.getSite(), siteCtx),
                 ""};
    return std::nullopt;
  }
  Operation *lookup(Operation *origOp, SiteCtx siteCtx) {
    std::optional<Key> k = keyOf(origOp, siteCtx);
    return k ? find(*k) : nullptr;
  }
  /// The context of `root` (a chain root, an op of the original program)
  /// when `siteOp`, executed in context `siteCtx`, reads through it: its
  /// own context, if it has one; else, when every loop around root also
  /// contains siteOp (the innermost one does), the prefix of siteCtx of
  /// root's loop depth: the iteration root ran in is the one siteOp runs
  /// in. Otherwise (root in a loop siteOp is outside of: the iteration
  /// root last ran in is not in siteCtx) none.
  std::optional<SiteCtx> rootCtx(Operation *root, Operation *siteOp,
                                 SiteCtx siteCtx) {
    if (auto s = dyn_cast<NondetSiteOpInterface>(root); s && s.getCtxAttr()) {
      ownCtx = ctxEntries(s.getCtxAttr());
      return SiteCtx(ownCtx);
    }
    if (!wto)
      wto = std::make_unique<Wto>(*root->getParentRegion());
    Block *b = root->getBlock();
    if (!wto->contains(b))
      return SiteCtx();
    if (std::optional<unsigned> c = wto->componentOf(b);
        c && (!wto->contains(siteOp->getBlock()) ||
              !wto->componentContains(*c, siteOp->getBlock())))
      return std::nullopt;
    unsigned d = wto->depth(b);
    if (d > siteCtx.size())
      return std::nullopt;
    return siteCtx.take_front(d);
  }
  Operation *find(const Key &k) {
    auto it = sites.find(k);
    return it == sites.end() ? nullptr : it->second;
  }
  FailureOr<llvm::APInt> bySite(uint64_t site, SiteCtx siteCtx,
                                StringRef callee, unsigned width,
                                std::string &origin, std::string &error) {
    auto low = dyn_cast_or_null<NondetOp>(find(Key{
        NondetOp::getOperationName(), siteKey(site, siteCtx), callee.str()}));
    if (!low || low.getType().getIntOrFloatBitWidth() != width)
      return unmapped(width, origin);
    return inner.get(low, siteCtx, origin, error);
  }
  static FailureOr<llvm::APInt> unmapped(unsigned width, std::string &origin) {
    origin = "unmapped";
    return llvm::APInt(width, 0);
  }
  /// the sea.mem.nondet a memory version descends from through its
  /// updates and the incoming values of block arguments (as
  /// sea-drop-fresh-memhavoc walks them); none if the paths reach
  /// different roots or anything else (a sea.mem.const)
  static Operation *chainRoot(Value mem) {
    Operation *root = nullptr;
    llvm::DenseSet<Value> seen;
    SmallVector<Value> work{mem};
    while (!work.empty()) {
      Value v = work.pop_back_val();
      if (!seen.insert(v).second)
        continue;
      if (auto arg = dyn_cast<BlockArgument>(v)) {
        Block *b = arg.getOwner();
        if (b->hasNoPredecessors())
          return nullptr;
        for (auto p = b->pred_begin(); p != b->pred_end(); ++p) {
          auto br = dyn_cast<BranchOpInterface>((*p)->getTerminator());
          Value in = br ? br.getSuccessorOperands(
                              p.getSuccessorIndex())[arg.getArgNumber()]
                        : Value();
          if (!in)
            return nullptr;
          work.push_back(in);
        }
        continue;
      }
      Operation *def = v.getDefiningOp();
      if (isa<MemNondetOp>(def)) {
        if (root && root != def)
          return nullptr;
        root = def;
        continue;
      }
      if (!isa<StoreOp, MemSetOp, MemMoveOp, MemHavocOp, MemFillOp, BoxSetOp,
               ResetModifiedOp>(def))
        return nullptr;
      work.push_back(def->getOperand(0));
    }
    return root;
  }

  ModelSource inner;
  std::map<Key, Operation *> sites;
  std::unique_ptr<Wto> wto; // of the original program (rootCtx)
  SmallVector<int64_t, 4> ownCtx;
  llvm::StringMap<llvm::APInt> bases;
};
} // namespace

void tagAsserts(ProgramOp program) {
  uint64_t n = 0;
  Builder b(program.getContext());
  program.walk(
      [&](AssertOp a) { a->setAttr(kAssertIdAttr, b.getI64IntegerAttr(n++)); });
}

std::optional<uint64_t> assertIdOf(const RunResult &run) {
  if (!run.assertOp)
    return std::nullopt;
  auto id = run.assertOp->getAttrOfType<IntegerAttr>(kAssertIdAttr);
  if (!id)
    return std::nullopt;
  return id.getInt();
}

OriginalReplay replayOriginal(ProgramOp original, ProgramOp lowered,
                              solver::Model &model, SeaOpSem &sem,
                              OpSemContext &ctx, bool addr0IsNull,
                              bool memhavocNullNoop) {
  OriginalSource source(lowered, model, sem, ctx);
  RunOptions options;
  options.prints = false;
  options.deferMemoryErrors = true;
  options.addr0IsNull = addr0IsNull;
  options.memhavocNullNoop = memhavocNullNoop;
  options.warnEarlierVersion = false; // counted: RunResult::earlierVersion*
  OriginalReplay r;
  r.run = interpret(original, source, options);
  auto count = [&](StringRef origin) {
    r.defaulted += origin == "default";
    r.unmapped += origin == "unmapped";
  };
  for (const NondetRead &rd : r.run.reads) {
    ++r.nondets;
    count(rd.origin);
  }
  for (const CellRead &cr : r.run.cellReads) {
    ++r.cells;
    count(cr.origin);
  }
  return r;
}

SmallVector<Operation *> noClobberSuspects(const ReplayResult &replay) {
  SmallVector<Operation *> suspects;
  const RunResult &run = replay.run;
  if (replay.mismatches.empty() ||
      (run.earlierVersionLoads.empty() && run.earlierVersionMemmoves.empty()))
    return suspects;
  llvm::DenseSet<Operation *> earlier;
  earlier.insert(run.earlierVersionLoads.begin(),
                 run.earlierVersionLoads.end());
  earlier.insert(run.earlierVersionMemmoves.begin(),
                 run.earlierVersionMemmoves.end());
  llvm::DenseSet<Operation *> hit;
  // the backward slice of the mismatched values
  llvm::DenseSet<Value> seen;
  SmallVector<Value> work;
  for (const ValueMismatch &m : replay.mismatches) {
    if (Operation *d = m.value.getDefiningOp(); d && earlier.contains(d))
      hit.insert(d); // its own value differs
    if (seen.insert(m.value).second)
      work.push_back(m.value);
  }
  while (!work.empty()) {
    Value v = work.pop_back_val();
    auto push = [&](Value u) {
      if (seen.insert(u).second)
        work.push_back(u);
    };
    if (auto arg = dyn_cast<BlockArgument>(v)) {
      Block *b = arg.getOwner();
      for (auto it = b->pred_begin(), e = b->pred_end(); it != e; ++it) {
        auto br = dyn_cast<BranchOpInterface>((*it)->getTerminator());
        if (!br)
          continue;
        SuccessorOperands so = br.getSuccessorOperands(it.getSuccessorIndex());
        if (Value in = so[arg.getArgNumber()])
          push(in);
      }
      continue;
    }
    Operation *d = v.getDefiningOp();
    if (!d)
      continue;
    if (earlier.contains(d) && !replay.matchedLoads.contains(v))
      hit.insert(d);
    for (Value o : d->getOperands())
      push(o);
  }
  for (auto *ops : {&run.earlierVersionLoads, &run.earlierVersionMemmoves})
    for (Operation *op : *ops)
      if (hit.contains(op))
        suspects.push_back(op);
  return suspects;
}

} // namespace sea
