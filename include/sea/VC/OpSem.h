// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- OpSem.h - symbolic execution of sea programs -------------*- C++ -*-===//
//
// The symbolic-execution half of the VC generator (SeaHorn's split): SeaOpSem
// executes sea ops on a symbolic store and records side conditions; VCGen
// (VCGen.h) connects the stores of different blocks. Modeled on SeaHorn's
// OperationalSemantics / OpSemContext (include/seahorn/OperationalSemantics.hh,
// dev18 0cb925cd).
//
// i1 is a bv1 here. Where the VC needs a Bool (branches, assume, assert) it
// converts with toBool; icmp produces a bv1 with fromBool. These two
// functions are the only places that decide the i1 encoding.
//
//===----------------------------------------------------------------------===//

#ifndef SEA_VC_OPSEM_H
#define SEA_VC_OPSEM_H

#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Dialect/Sea/ShadowMemory.h"
#include "sea/Expr/BaseRegistry.hh"
#include "sea/Expr/Expr.hh"
#include "sea/Expr/RewriteTrail.hh"
#include "sea/VC/JoinCases.h"
#include "sea/VC/Names.h"
#include "sea/VC/Origins.h"
#include "sea/VC/SymStore.hh"

#include "llvm/ADT/SmallVector.h"

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>

namespace expr {
class SeaMRewriter;
class PtrIndexExpander;
struct SeaMOptions;
struct RewriteStats;
} // namespace expr

namespace sea {

/// State of a symbolic execution: the store, the side conditions collected
/// so far, the path condition that scopes new facts, and the guarantees
/// (assertions) to be checked.
class OpSemContext {
public:
  OpSemContext(SymStore &values, expr::ExprVector &side);

  SymStore &values() { return store; }
  expr::Expr read(expr::Expr reg) { return store.read(reg); }
  expr::Expr havoc(expr::Expr reg) { return store.havoc(reg); }
  void write(expr::Expr reg, expr::Expr val) {
    store.write(reg, writeHook ? writeHook(reg, val) : val);
  }
  /// Applied to every value written to a register (op results and block
  /// arguments): the per-write simplification of the lambda memory encoding
  /// (docs/design/Lambda.md). Null: none.
  std::function<expr::Expr(expr::Expr reg, expr::Expr val)> writeHook;
  /// Called after the op defining `v` is encoded (SeaOpSem::exec), and
  /// after the block arguments of a block are joined (VCGen), with the
  /// value in the store: case splitting (sea/VC/Split.h) may replace it.
  /// Null: none.
  std::function<void(mlir::Value v)> defHook;
  /// Applied to the guard constant of every block but the entry when VCGen
  /// creates it; the result is the block's guard (case splitting). Null:
  /// none.
  std::function<expr::Expr(mlir::Block *b, expr::Expr guard)> guardHook;
  /// Called by SeaOpSem::exec before each op of a block (the terminator
  /// excluded) is encoded: progress reports (VCGen::setProgress). Null: none.
  std::function<void(mlir::Operation &op)> opHook;

  OpSemContext &pc(expr::Expr cond) {
    pathCond = cond;
    return *this;
  }
  void setPathCond(expr::Expr cond) { pathCond = cond; }
  expr::Expr getPathCond() const { return pathCond; }

  expr::ExprVector &side() { return sideConds; }
  void addSide(expr::Expr e) { sideConds.push_back(e); }
  /// Adds `pathCond => e`.
  void addScopedSide(expr::Expr e);

  /// Adds `pathCond => e` as a property to check.
  void addScopedGuarantee(expr::Expr e);
  const expr::ExprVector &guarantees() const { return guaranteeConds; }
  expr::ExprVector &guarantees() { return guaranteeConds; }

  expr::ExprFactory &efac() const { return store.getExprFactory(); }

private:
  SymStore &store;
  expr::ExprVector &sideConds;
  expr::ExprVector guaranteeConds;
  expr::Expr pathCond;
};

/// Bit-vector semantics of sea ops over Expr. Must agree with
/// Dialect/Sea/Semantics.cpp (checked by sea-vc's replay validation and the
/// oracles). Memory uses the array encoding (docs/design/Memory.md): load
/// and store; memset, memmove and memhavoc with a constant length become
/// exact chains of stores (as SeaHorn's array representation does for
/// concrete lengths); a symbolic length is refused.
class SeaOpSem {
public:
  /// With \p nativeMulOverflow, sea.umulo / sea.smulo are encoded with the
  /// solver's overflow predicates (z3, Bitwuzla); otherwise they must be
  /// expanded.
  ///
  /// With \p seam (SeaM, docs/design/SeaM.md), a sea.segment result is the
  /// named constant `obj.<name>` with the side constraint `obj.<name> =
  /// <base>`, and the objects are recorded in baseRegistry(). Without it the
  /// result is the numeral base itself: the VC has the shape it had before
  /// segments had results.
  ///
  /// With \p seam every load and store is also rewritten as it is encoded
  /// (include/sea/Expr/SeaMRules.hh): one rewriter and one cache per
  /// SeaOpSem (that is, per VC), configured by \p seamOpts (null: defaults).
  /// With seamOpts->simplify the rewriter exists without \p seam
  /// as well, and only normalizes (simplify(): no memory rules, no
  /// assumption).
  SeaOpSem(expr::ExprFactory &efac, ValueNames &names,
           bool nativeMulOverflow = false, bool seam = false,
           const expr::SeaMOptions *seamOpts = nullptr);
  ~SeaOpSem();

  bool seam() const { return seamMode; }
  /// The pointer mode (sea-vc --ptr-mode, PtrSort rev 5 S0), read at the
  /// encoding site (S2f): with SeaM, an addr.from_int is PTR_FROM_INT in
  /// address mode (counted, ptrFromIntOpaque) and the error vc.int-to-ptr in
  /// opaque mode (the tool refuses such a program before; here it is a bug).
  void setAddressMode(bool on) { addressMode = on; }
  bool address() const { return addressMode; }
  /// addr.from_int sites encoded as PTR_FROM_INT: a pointer with no
  /// provenance (D17, no reprovenance), opaque to the object rules.
  unsigned ptrFromIntOpaque() const { return numPtrFromInt; }
  /// The sea.fp ops encoded (docs/design/FloatingPoint.md, 7.3): those
  /// whose result can be a NaN (add, sub, mul, fma, convert), each resting
  /// on the environment's NaN bits (`assume.fp-nan-bits: vc ops=<n>`); the
  /// to_si / to_ui without `saturating`, each resting on the input being in
  /// range (`assume.fp-to-int-in-range: vc ops=<n>`); and every op of the
  /// sea.fp family (the `fp.env:` line).
  unsigned fpNanOps() const { return numFpNanOps; }
  unsigned fpToIntOps() const { return numFpToIntOps; }
  unsigned fpOps() const { return numFpOps; }
  /// sea-vc --fp-math=uf (docs/design/UninterpretedFunctions.md, section 5;
  /// docs/design/FpMath.md, 7.2): a math op without an exact encoding
  /// (isFpMathUf: exp, log, rsqrt; sqrt / reciprocal with `ulp`) is the
  /// application FAPP(<its function>, x) of an uninterpreted function
  /// (bv w) -> (bv w) of its argument bits (the lowering finds the
  /// applications in the solver-facing query; OpSem keeps no list); off
  /// (the default): refused, vc.fp-op-unsupported.
  void setFpMathUf(bool on) { fpMathUfMode = on; }
  bool fpMathUf() const { return fpMathUfMode; }
  /// The declaration of the function math op \p op computes, named once
  /// per (op, type, mode, n) (fpMathFnName: `fn.sea.fp.exp.f32`,
  /// `fn.sea.fp.exp.f32.rne.ulp2`), so applications of one function share
  /// its table across the module.
  expr::Expr fpMathDecl(mlir::Operation *op);
  /// The program has calls of `sea.uf` declarations
  /// (docs/design/UninterpretedFunctions.md, section 7): each one is the
  /// application FAPP(fn.<symbol>, args) of an uninterpreted function of
  /// its argument bits, always (no switch); set by the caller so the
  /// lowering, the model's table and the replays treat the query as one
  /// with uninterpreted functions.
  void setUfCalls(bool on) { ufCallsMode = on; }
  bool ufCalls() const { return ufCallsMode; }
  /// Whether the VC may have uninterpreted functions: --fp-math=uf or
  /// sea.uf calls.
  bool ufAny() const { return fpMathUfMode || ufCallsMode; }
  /// The declaration of the uninterpreted function \p op applies (a
  /// math op under --fp-math=uf (isFpMathUf), a sea.call of a sea.uf
  /// declaration;
  /// fn.<sea::ufNameOf(op)>), null for any other op.
  expr::Expr ufDecl(mlir::Operation *op);
  /// The sea.call ops of sea.uf declarations encoded so far, and their
  /// callees' symbols (assume.uf-function).
  unsigned ufCallOps() const { return numUfCalls; }
  const std::set<std::string> &ufCallFunctions() const { return ufCallNames; }
  /// PtrSort S6 (rev 5 2.4): the pointer companion, opaque mode with SeaM
  /// (sea-vc --ptr-companion). Beside each pointer-indexed memory value M
  /// an Expr-only memory M.ptr : array(ptr(w), ptr(w)) holds the pointer of
  /// a pointer store at its address: written at a pointer store (whole, or
  /// the offset-0 byte of a split one), copied by a memmove (mcopy), kept
  /// by memset / memhavoc / box.set / mem.fill and integer stores (a stale
  /// cell is harmless: see below), joined as an ite (joinCompanions), fresh
  /// where nothing is known (a memory constant, an unrecognized producer). A
  /// split pointer load from_bits(bits) at q of M is
  ///   ite(to_bits(c) = bits, c, from_bits(bits)),  c = select(M.ptr, q)
  /// (ptr.load-resolve-split): address-exact whatever c is (the guard), and
  /// c when the bytes are the stored pointer's.
  /// A-PTRINT (rev 4 D11, a named premise, off unless asked): "a pointer
  /// loaded from memory is the one last stored there": the split load is c,
  /// no guard (counted, companionAssumed; sea-vc reruns a sat answer
  /// without it).
  void setPtrCompanion(bool on, bool assume = false, bool check = false) {
    ptrCompanionOn = on;
    ptrIntAssume = assume;
    ptrIntCheck = check;
  }
  /// The discharge of A-PTRINT (--ptr-companion=check): the exact encoding,
  /// the guard of every split pointer load is the property and the
  /// program's assertions are not (unsat: A-PTRINT holds on every execution,
  /// under A-INB).
  bool ptrIntChecking() const { return ptrCompanion() && ptrIntCheck; }
  unsigned companionChecked() const { return numCompanionChecked; }
  unsigned companionAssumed() const { return numCompanionAssumed; }
  bool ptrCompanion() const {
    return ptrCompanionOn && seamMode && ptrSorted() && !addressMode;
  }
  /// the companions of \p dst's memory arguments: the ite over \p edges of
  /// the incoming companions (VCGen's ite join); with \p cases
  /// (--vc-join-cases) built through a cases term. Fails (reported) only
  /// when \p cases refuses a join.
  mlir::LogicalResult joinCompanions(mlir::Block &dst,
                                     llvm::ArrayRef<mlir::Block *> preds,
                                     llvm::ArrayRef<expr::Expr> edges,
                                     OpSemContext &ctx,
                                     JoinCases *cases = nullptr);
  unsigned companionLoads() const { return numCompanionLoads; }
  unsigned companionStores() const { return numCompanionStores; }
  unsigned companionCopies() const { return numCompanionCopies; }
  unsigned companionFresh() const { return numCompanionFresh; }
  /// The lambda memory encoding (docs/design/Lambda.md, sea-vc
  /// --mem=lambda): a memory value is a unary function `I -> C` (a LAMBDA, an
  /// ite of such, or the coercion `lambda i. select(A, i)` of an array
  /// constant); a load is `fapp(M, p)`; stores and memset / memmove /
  /// memhavoc build lambdas with the circular membership `(i - d) <u n`.
  /// Byte (index-unit) memories only. Not with seam.
  void setLambdaMemory(bool on) { lambdaMode = on; }
  bool lambdaMemory() const { return lambdaMode; }
  /// Is an address a pointer, ptr(w) (PtrSort, D5; S2e with SeaM, S2g
  /// without)? In every VC but the lambda encoding: there z3 simplifies
  /// every written value, and z3 has no pointer sort.
  bool ptrSorted() const { return !lambdaMode; }
  /// Does \p e hold a pointer-sorted term (ptr(w), a node, a marker,
  /// PTR_EQ)? After solverTerm none may be left (vc.ptr-sort-at-boundary).
  bool hasPtrTerms(const expr::Expr &e);
  /// Lambda encoding: \p v (a memory value, possibly as returned by the z3
  /// simplifier: a lambda, an ite of memories, an array term) in the
  /// functional representation; \p reg is the memory register (its array
  /// constant gives the index sort). Null if \p v is not a memory.
  expr::Expr coerceMemory(expr::Expr v, expr::Expr reg);
  /// Is \p reg the register of a memory value (an array constant)?
  static bool isMemoryReg(expr::Expr reg);
  /// Lambda encoding (docs/design/Lambda.md, well-scoped terms): does \p e
  /// mention a bound variable not bound by an enclosing LAMBDA in \p e?
  static bool hasFreeBoundVar(expr::Expr e);
  /// The object bases seen so far (empty unless seam()); in allocation order.
  const expr::BaseRegistry &baseRegistry() const { return bases; }
  /// The per-rule counters of the rewriter (null unless seam() or
  /// simplifies()).
  const expr::RewriteStats *seamStats() const;
  /// seamStats() with the counts a nested rewrite in progress holds aside
  /// (a copy; empty unless seam() or simplifies()): for a report from inside
  /// a rewrite (--mem-trace, the budgets).
  std::optional<expr::RewriteStats> seamStatsTotal() const;
  /// Seconds spent rewriting loads and stores so far (0 unless seam()): the
  /// pre-processing of the thesis' Table 8.4.
  double seamRewriteSeconds() const;
  /// True if simplify() normalizes (SeaMOptions::simplify).
  bool simplifies() const { return simplifying; }
  /// The normal form of a VC term (a side condition, the query) under the
  /// bit-vector and Boolean rules of BvRules.hh, with the cache of the load
  /// and store rewriting; \p e itself unless simplifies().
  expr::Expr simplify(expr::Expr e);
  /// Seconds spent in simplify() so far.
  double simplifySeconds() const;
  /// \p e as a solver (or a model evaluation) can take it: with SeaM, every
  /// store-map expanded into stores (include/sea/Expr/StoreMap.hh); \p e
  /// itself otherwise. The query and every model evaluation must go through
  /// it: memory values of the VC may hold store-maps, which are not SMT terms.
  /// Null (with the error vc.memop-term-at-boundary) if a memory-operation
  /// term is in a position that is not read (MemOps.hh).
  expr::Expr solverTerm(expr::Expr e);
  /// \p e with the pointer operators and sort erased (the last step of the
  /// boundary), from the eraser's memo when the boundary saw \p e; for the
  /// origin table (sea/VC/Origins.h). Null without an eraser.
  expr::Expr erasedImage(const expr::Expr &e);
  /// solverTerm without the diagnostic: null and \p why on a refusal.
  expr::Expr solverTerm(expr::Expr e, std::string &why);
  /// the negated firing `lhs != rhs` of \p f as the solver gets it
  /// (both sides through solverTerm); a memory-valued firing over a
  /// memory-operation term compares the two memories at a fresh index
  /// (extensionality). Null (\p why) if a side cannot be translated.
  expr::Expr firingObligation(const expr::RewriteTrail::Firing &f,
                              std::string &why);

  expr::ExprFactory &efac() const { return ef; }

  /// The origin table (include/sea/VC/Origins.h): while set, every op
  /// encoded adds the nodes it made to \p o with its location: the
  /// arithmetic nodes (bvmul, bvudiv, bvsdiv, bvurem, bvsrem, the mul
  /// overflow predicates) of mul / div / rem / umulo / smulo / ptr.index,
  /// and the selects of a load's read structure (ite branches, concat,
  /// extract, PTR_FROM_BITS from its result). Null: off.
  void setOrigins(ExprOrigins *o) { origins = o; }

  /// The rule trail (include/sea/Expr/RewriteTrail.hh): every rule
  /// firing of the rewriter is recorded in \p t, with the operation being
  /// encoded as its context. Null: off. No effect without a rewriter.
  void setTrail(expr::RewriteTrail *t);
  /// The context of the next firings when they do not come from an op: a
  /// side condition ("side") or the query ("query").
  void setTrailContext(llvm::StringRef kind);
  /// the premise under which the firing \p f must be valid
  /// (`premise => lhs = rhs`): true for a firing without premises; for one
  /// that uses A-SEP, A-NULL or A-NOWRAP, the layout (obj.k = base for every
  /// object) and the in-bounds condition (A-INB, which implies the three) of
  /// each access address the rule relies on (
  /// Rules::accessAddresses, at the access size of the firing's context);
  /// for one that uses LAYOUT only (a shadow memory), the layout.
  /// Null if the premise cannot be expressed (\p why says why). This states
  /// what the rule claims to rest on; it does not discharge a premise.
  expr::Expr firingPremise(const expr::RewriteTrail &trail,
                           const expr::RewriteTrail::Firing &f,
                           std::string &why);

  /// The A-INB premise of the accesses a firing at \p f's lhs looks at,
  /// whatever premises the rule used: the layout, the in-bounds condition of
  /// each access address (Rules::accessAddresses, at the access size of the
  /// firing's context) and of each range (Rules::accessRanges). For the
  /// equality audit (sea-vc --eq-audit, level L2): would A-INB have decided
  /// what the rule left undecided? Null (\p why) if it cannot be stated.
  expr::Expr accessPremise(const expr::RewriteTrail &trail,
                           const expr::RewriteTrail::Firing &f,
                           std::string &why);
  /// The layout: ADDR(PTR_SEGMENT(k, a)) = a for every object, before the
  /// boundary (a tautology there; erased, obj.<k> = a over the twin).
  void layoutConjuncts(expr::ExprVector &out);
  /// The layout, erased: obj.<k> = a for every object
  /// (docs/design/PtrSegment.md, step 1).
  expr::Expr layoutFacts();
  /// The erased \p query with the erased layout conjuncts first: the
  /// boundary states the objects' addresses (no side condition states them
  /// before it, so no rewrite before the boundary can substitute them).
  /// \p query unchanged without objects; false stays false.
  expr::Expr withLayoutFacts(const expr::Expr &query);

  /// The symbolic register of a value (a bit-vector constant of its width)
  /// or of a block (a Bool constant: the block executes).
  expr::Expr mkSymbReg(mlir::Value v);
  expr::Expr mkSymbReg(mlir::Block *b);

  /// The current value of `v` in the store.
  expr::Expr lookup(mlir::Value v, OpSemContext &ctx) {
    return ctx.read(mkSymbReg(v));
  }

  /// Executes the ops of `b` except its terminator. Facts are scoped by the
  /// context's path condition. Fails with a diagnostic on an op it does not
  /// support.
  mlir::LogicalResult exec(mlir::Block &b, OpSemContext &ctx);

  /// Adds `pathCond => <condition under which src branches to dst>`.
  void execBr(mlir::Block &src, mlir::Block &dst, OpSemContext &ctx);

  /// The values src's terminator passes to dst's arguments.
  llvm::SmallVector<expr::Expr> execPhi(mlir::Block &dst, mlir::Block &src,
                                        OpSemContext &ctx);

  /// A bit-vector numeral of v's width.
  expr::Expr numeral(const llvm::APInt &v);

  /// The fresh array holding the havocked cells of a sea.memhavoc (named
  /// nd.<site>), or null if `op` was not executed.
  expr::Expr havocArray(MemHavocOp op) const { return havocs.lookup(op); }
  /// The initial array of a memory site (lambda encoding: the register holds
  /// its coercion `lambda i. select(A, i)`; null in the array encoding,
  /// where the register value is the array itself).
  expr::Expr initialArray(MemNondetOp op) const { return havocs.lookup(op); }

  expr::Expr toBool(expr::Expr bv1);
  expr::Expr fromBool(expr::Expr b);

  /// In-bounds bookkeeping (with SeaM; A-INB is the property that implies
  /// the premises A-SEP, A-NULL, A-NOWRAP): the accesses seen, the ones with
  /// no alternative inside their object (static out-of-object accesses), and
  /// the distinct accesses whose in-bounds condition is not constant (what a
  /// bounds check would have to discharge). Nothing here is asserted.
  unsigned inbAccessCount() const { return inbAccesses; }
  unsigned inbStaticViolationCount() const { return inbStaticViolations; }
  unsigned inbConditionCount() const { return inbSeen.size(); }
  /// The static out-of-object accesses by where they land (seam::Landing),
  /// classified pairwise over all of them (classifyOutOfObject): ask after
  /// the encoding.
  unsigned outOfObjectCount(expr::seam::Landing l);
  /// The static out-of-object accesses, whatever their landing, with a leaf
  /// through an object of size 0 (A-NULL breaks if it executes through it)
  /// / with a leaf whose address wraps (A-NOWRAP).
  unsigned outOfObjectNullCount() const;
  unsigned outOfObjectWrapCount() const;
  /// The first kInbViolationNotes static out-of-object accesses, as
  /// `<file:line:col> <kind>: <reason> lands=<class>[ with=<file:line:col>]`
  /// (with: the access of another provenance a `shared` one meets; sea-vc
  /// prints them as seam.out-of-object-at). Ask after the encoding.
  static constexpr unsigned kInbViolationNotes = 8;
  std::vector<std::string> inbViolationNotes();
  /// The SeaM rewriter (null without --seam).
  expr::SeaMRewriter *seamRewriter() { return seamRw.get(); }
  /// Positions in the side conditions of the sea.assume facts (the
  /// --x-reach-plant=skip-assumes test plant).
  const std::vector<size_t> &assumeSidePositions() const { return assumeSides; }
  /// Positions in the side conditions of the axiom instances (sea.assume
  /// with kAxiomInstanceAttr, guarded by their blocks as any assume:
  /// docs/design/UninterpretedFunctions.md, 9.2): the consistency query
  /// leaves them out to tell a program vacuous under the axioms from a
  /// vacuous program.
  const std::vector<size_t> &axiomSidePositions() const { return axiomSides; }

private:
  expr::Expr bvnum(const llvm::APInt &v);
  /// Encodes memset / memmove / memhavoc with a constant length; fails with
  /// a diagnostic on a symbolic or too large length.
  mlir::LogicalResult execRangeOp(mlir::Operation &op, OpSemContext &ctx);
  /// With SeaM, a range op of a byte memory as one term (MemOps.hh).
  void execRangeTerm(mlir::Operation &op, mlir::Value len, OpSemContext &ctx);
  /// With SeaM, a sea.mem.fill of a byte memory as one mfill term.
  void execFillTerm(MemFillOp op, OpSemContext &ctx);
  /// A sea.box.set under --mem=lambda: its definition as a lambda
  /// (docs/design/BoxSet.md); under --seam an mgen term (execGenTerm); an
  /// error in the array encoding, where the lowering expands it
  /// (sea-expand-box-set).
  mlir::LogicalResult execBoxSet(BoxSetOp op, OpSemContext &ctx);
  /// With SeaM, a sea.box.set as one mgen term (MemOps.hh); \p bodyAt
  /// encodes the body at an index term (null after an error).
  mlir::LogicalResult
  execGenTerm(BoxSetOp op, expr::Expr mem, expr::Expr d, expr::Expr n,
              const std::function<expr::Expr(expr::Expr)> &bodyAt,
              OpSemContext &ctx);
  /// The term of a pure integer op over its operands' terms; null if
  /// `op` is no such op.
  expr::Expr intOpTerm(mlir::Operation &op,
                       const std::function<expr::Expr(unsigned)> &in);
  /// A-INB bookkeeping of the range [d, d + n) of a memory operation on
  /// \p mem (the memory the range is in: a memmove's source memory for its
  /// source); \p write: the range is written (not a memmove's source). A
  /// range of a shadow memory is no program access (docs/design/
  /// ShadowMemories.md): no condition, not counted.
  void accessRange(expr::Expr mem, expr::Expr d, expr::Expr n, bool write,
                   OpSemContext &ctx);

  /// select / store as the VC encodes them: with SeaM, rewritten.
  /// \p units is the size of the access in address units.
  expr::Expr memLoad(expr::Expr mem, expr::Expr ptr, uint64_t units,
                     OpSemContext &ctx);
  expr::Expr memStore(expr::Expr mem, expr::Expr ptr, expr::Expr val,
                      uint64_t units, OpSemContext &ctx);
  /// The address as the access uses it (with SeaM, normalized); records the
  /// A-INB condition of the access, unless it is an access of a shadow
  /// memory (\p mem; SeaM-null.md, "Shadow memories": keyed by object
  /// identity, not a program access, so A-INB says nothing about it).
  /// \p write: a store (the mirror check matches kinds).
  expr::Expr accessAddr(expr::Expr mem, expr::Expr ptr, uint64_t units,
                        bool write, OpSemContext &ctx);

  /// the trail context of a memory access of the op being executed
  void trailAccess(const char *kind, uint64_t units);
  /// the op exec() is executing (the trail's context)
  mlir::Operation *curOp = nullptr;
  /// setOrigins; the nodes already walked by noteOrigins
  ExprOrigins *origins = nullptr;
  llvm::DenseSet<const expr::ENode *> originWalked;
  /// adds the nodes \p op made (its results' values, down to its operands'
  /// values) to the origin table
  void noteOrigins(mlir::Operation &op, OpSemContext &ctx);

  llvm::DenseMap<mlir::Operation *, expr::Expr> havocs;
  /// mkSymbReg's results (one Expr per value / block for the VC).
  llvm::DenseMap<mlir::Value, expr::Expr> symbRegs;
  llvm::DenseMap<mlir::Block *, expr::Expr> blockRegs;
  expr::BaseRegistry bases;
  /// the start terms of the memories of sea.mem.const without `shadow`
  /// (data): one that is also a shadow root is reported (vc.seam-shadow-
  /// shared-start)
  expr::ExprSet dataConstRoots;
  /// the program's shadow starts were registered (exec, first call)
  bool shadowScanned = false;
  /// The program's memory classes (sea/Dialect/Sea/ShadowMemory.h), built
  /// with the scan: an access is a shadow access (no program access) only
  /// if its term is over a shadow start (Rules::shadowMemory) and its
  /// memory operand's class is a shadow chain. A data memory whose start
  /// term equals a shadow start (vc.seam-shadow-shared-start) is read
  /// without premises but keeps its A-INB accounting.
  std::unique_ptr<MemoryRoles> memRoles;
  /// Is the access of \p mem (its term) through the memory value \p memV a
  /// shadow access?
  bool shadowAccess(const expr::Expr &mem, mlir::Value memV) const;
  /// registers a shadow memory start (BaseRegistry::addShadowRoot)
  void addShadowRoot(expr::Expr start);
  unsigned inbAccesses = 0, inbStaticViolations = 0;
  /// one static out-of-object access
  struct OutOfObject {
    std::string loc, kind;
    std::string reason; ///< the first kInbViolationNotes only
    bool write;         ///< a store or a written range (not a memmove's source)
    expr::seam::OutOfObjectSpans spans;
    expr::seam::Landing landing = expr::seam::Landing::Gap;
    std::string with; ///< Shared: the location of the other access
  };
  std::vector<OutOfObject> oob;
  /// an access the static check did not flag whose address is an ite: the
  /// pairwise step pairs the gap cells of the flagged accesses with its
  /// leaves that are definitely outside their object (best effort,
  /// Rules::definiteGapSpans; computed only if some flagged access has a
  /// gap span). It is not reported itself.
  struct MixedAccess {
    expr::Expr addr, n; ///< n: the length of a range (units 0)
    uint64_t units;
    bool write;
    mlir::Location loc;
  };
  std::vector<MixedAccess> mixed;
  bool oobClassified = false;
  /// records a static out-of-object access (a definite A-INB violation)
  /// with its placement facts \p spans (\p loc, the access \p kind,
  /// \p write: it writes (a read and a read never break A-SEP), the reason
  /// for the first ones)
  void noteInbViolation(mlir::Location loc, llvm::StringRef kind, bool write,
                        expr::seam::OutOfObjectSpans spans,
                        llvm::function_ref<std::string()> reason);
  /// records an access not flagged whose address \p addr is an ite
  /// (MixedAccess)
  void noteMixedAccess(expr::Expr addr, uint64_t units, expr::Expr n,
                       bool write);
  /// the pairwise step: each access's Landing (seam::Landing)
  void classifyOutOfObject();
  expr::ExprSet inbSeen;
  std::vector<size_t> assumeSides;
  std::vector<size_t> axiomSides;
  /// sea.ptr.index (docs/design/PtrIndex.md): with
  /// SeaM a PTR_INDEX node, else the arithmetic of the lowering
  expr::Expr ptrIndexTerm(PtrIndexOp p, OpSemContext &ctx);
  /// memset's value as a cell of \p memTy (see OpSem.cpp)
  expr::Expr cellOfUnit(expr::Expr unit, MemType memTy);
  /// the current op's memory is keyed (see OpSem.cpp)
  bool keyedAccess() const;
  /// the mirror check of a block's keyed accesses (see OpSem.cpp)
  void settleKeyed(OpSemContext &ctx);
  /// this block's program access addresses / ranges by kind (load /
  /// store), and its keyed accesses waiting for a mirror of their kind
  expr::ExprSet blockLoadAddrs, blockStoreAddrs;
  /// range ops: their (address, length) operands, written (a memset's, a
  /// memhavoc's, a memmove's destination) / read (a memmove's source); a
  /// companion range op has the data op's own Values
  /// (sea-lower-fat-pointers), whatever encoding (term or store chain) each
  /// side gets
  llvm::DenseSet<std::pair<mlir::Value, mlir::Value>> blockReadRanges,
      blockWriteRanges;
  std::vector<std::tuple<expr::Expr, bool, mlir::Location>> pendingKeyed;
  std::vector<std::tuple<mlir::Value, mlir::Value, bool, mlir::Location>>
      pendingKeyedRanges;
  /// addr.add (see OpSem.cpp)
  expr::Expr addrAdd(expr::Expr a, expr::Expr o);
  /// with SeaM, the lowering's arithmetic of each node, kept alive: its
  /// terms keep the ids the lowered program gave them, so the rewriter's
  /// sum order (by id) of a node's flat form is the old one
  std::vector<expr::Expr> ptrIndexArith;

  expr::ExprFactory &ef;
  ValueNames &names;
  bool nativeMulOverflow;
  bool seamMode;
  bool addressMode = false;
  unsigned numPtrFromInt = 0;
  unsigned numFpNanOps = 0, numFpToIntOps = 0, numFpOps = 0;
  bool fpMathUfMode = false, ufCallsMode = false;
  unsigned numUfCalls = 0;
  std::set<std::string> ufCallNames;
  /// the term of a sea.fp op over its operands' bits (null for another op)
  expr::Expr fpOpTerm(mlir::Operation &op,
                      const std::function<expr::Expr(unsigned)> &in);
  /// the pointer companion (S6; see ptrCompanion)
  bool ptrCompanionOn = false;
  bool ptrIntAssume = false, ptrIntCheck = false;
  unsigned numCompanionAssumed = 0, numCompanionChecked = 0;
  /// the program has a split pointer load (exec, first call); else no
  /// companion is built
  std::optional<bool> companionNeeded;
  llvm::DenseMap<mlir::Value, expr::Expr> companions;
  unsigned numCompanionLoads = 0, numCompanionStores = 0,
           numCompanionCopies = 0, numCompanionFresh = 0;
  /// M.ptr of memory value \p mem (null: not a pointer-indexed memory)
  expr::Expr companionOf(mlir::Value mem, OpSemContext &ctx);
  /// the pointer a store writes (whole, or the offset-0 byte of a split
  /// pointer store), else null
  expr::Expr storedPointer(StoreOp st, OpSemContext &ctx);
  /// a split pointer load: the companion form of from_bits(bits)
  expr::Expr companionLoad(AddrFromBitsOp op, expr::Expr bits,
                           OpSemContext &ctx);
  bool lambdaMode = false;
  /// width terms for wide accesses of byte memories (SeaMOptions::wideAccess)
  bool wideMode = false;
  /// the `align` annotation of the current load / store (0: none)
  uint64_t curAlign() const;
  /// a wide load / store of a byte memory as a width term (\p bits > 8)
  expr::Expr memLoadWide(expr::Expr mem, expr::Expr ptr, unsigned bits,
                         OpSemContext &ctx);
  expr::Expr memStoreWide(expr::Expr mem, expr::Expr ptr, expr::Expr val,
                          unsigned bits, OpSemContext &ctx);
  bool simplifying = false;
  /// lambda encoding: `lambda i. body(i)` over index sort \p idx
  expr::Expr mkLambda(expr::Expr idx,
                      const std::function<expr::Expr(expr::Expr)> &body);
  /// lambda encoding: the index sort of a memory register / value
  expr::Expr indexSortOf(expr::Expr arrayConst);
  expr::Expr trueE, falseE, bv1One, bv1Zero;
  // declared last: destroyed first (its cache holds terms of ef)
  std::unique_ptr<expr::SeaMRewriter> seamRw;
  /// the solver boundary of a VC without the rewriter (S2g): erases the
  /// pointer operators and sort with the lowering's arithmetic
  std::unique_ptr<expr::PtrIndexExpander> plainEraser;
};

} // namespace sea

#endif // SEA_VC_OPSEM_H
