// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- OpSem.cpp - symbolic execution of sea programs -----------*- C++ -*-===//

#include "sea/VC/OpSem.h"
#include "sea/Dialect/Sea/FpOps.h"
#include "sea/Dialect/Sea/Semantics.h"
#include "sea/Dialect/Sea/Uf.h"
#include "sea/Expr/ArithShape.hh"
#include "sea/Expr/ExprOpBinder.hh"
#include "sea/Expr/ExprOverflow.hh"
#include "sea/Expr/SeaMRules.hh"
#include "sea/Expr/UfAckermann.hh"
#include "sea/Transforms/Passes.h"
#include "sea/Transforms/WidthDomain.h"
#include "sea/VC/Names.h"

#include "sea/Expr/ExprAPInt.hh"
#include "sea/Expr/ExprMlir.hh"

#include "sea/Support/Diag.h"

#include "llvm/ADT/StringExtras.h"
#include "llvm/ADT/TypeSwitch.h"

using namespace mlir;
using namespace expr;
using namespace expr::op;

namespace sea {

OpSemContext::OpSemContext(SymStore &values, ExprVector &side)
    : store(values), sideConds(side),
      pathCond(mk<TRUE>(values.getExprFactory())) {}

void OpSemContext::addScopedSide(Expr e) {
  sideConds.push_back(boolop::limp(pathCond, e));
}

void OpSemContext::addScopedGuarantee(Expr e) {
  guaranteeConds.push_back(boolop::limp(pathCond, e));
}

SeaOpSem::SeaOpSem(ExprFactory &efac, ValueNames &names, bool nativeMulOverflow,
                   bool seam, const SeaMOptions *seamOpts)
    : ef(efac), names(names), nativeMulOverflow(nativeMulOverflow),
      seamMode(seam), trueE(mk<TRUE>(efac)), falseE(mk<FALSE>(efac)),
      bv1One(bv::bvnum(mpz_class(1UL), 1, efac)),
      bv1Zero(bv::bvnum(mpz_class(0UL), 1, efac)) {
  // one rewriter and cache per VC: SeaM's memory rules (seam), the
  // normalization of every VC term (simplify), or both
  if (seam || (seamOpts && seamOpts->simplify)) {
    SeaMOptions o = seamOpts ? *seamOpts : SeaMOptions();
    // --simplify alone: the plain bit-vector rules, no SeaM rule
    if (!seam)
      o = plainSimplifyOptions(o);
    RewriteOptions ro;
    ro.maxRuleCalls = o.maxRuleCalls;
    seamRw = std::make_unique<SeaMRewriter>(efac, bases, o, ro);
    simplifying = o.simplify;
    wideMode = seam && o.wideAccess;
  }
}

SeaOpSem::~SeaOpSem() = default;

const RewriteStats *SeaOpSem::seamStats() const {
  return seamRw ? &seamRw->stats() : nullptr;
}

std::optional<RewriteStats> SeaOpSem::seamStatsTotal() const {
  if (!seamRw)
    return std::nullopt;
  return seamRw->totalStats();
}

double SeaOpSem::seamRewriteSeconds() const {
  return seamRw ? seamRw->rewriteSeconds() : 0;
}

double SeaOpSem::simplifySeconds() const {
  return seamRw ? seamRw->simplifySeconds() : 0;
}

Expr SeaOpSem::simplify(Expr e) {
  return simplifying ? seamRw->simplify(e) : e;
}

/// The solver boundary (SeaM.md "Meaning of SeaM terms"; StoreMap.hh,
/// MemOps.hh): memory values of the VC may hold store-maps and memory-operation
/// terms, neither an SMT term. Whatever goes to a solver or to a model
/// evaluation passes here: a semantics-only translation (store-maps into
/// stores, each term eliminated by its read equation), no assumption.
Expr SeaOpSem::solverTerm(Expr e, std::string &why) {
  if (seamRw)
    return seamRw->solverTerm(e, why);
  // no rewriter (S2g): only the pointer operators and sort to erase, with
  // the lowering's arithmetic (ExprOpPtr.hh)
  if (!ptrSorted())
    return e;
  if (!plainEraser)
    plainEraser = std::make_unique<PtrIndexExpander>();
  return plainEraser->expand(e);
}

Expr SeaOpSem::erasedImage(const Expr &e) {
  if (seamRw)
    return seamRw->rules().erase(e);
  if (!ptrSorted() || !plainEraser)
    return Expr();
  return plainEraser->expand(e);
}

bool SeaOpSem::hasPtrTerms(const Expr &e) {
  if (seamRw)
    return seamRw->hasPtrIndex(e);
  if (!plainEraser)
    plainEraser = std::make_unique<PtrIndexExpander>();
  return plainEraser->has(e);
}

Expr SeaOpSem::solverTerm(Expr e) {
  std::string why;
  Expr res = solverTerm(e, why);
  if (!res)
    diag::error("vc.memop-term-at-boundary",
                "the solver boundary cannot translate the term: " + why +
                    " (memory-operation terms are translated by their read "
                    "equations only; docs/design/SeaM-memops.md)");
  return res;
}

Expr SeaOpSem::firingObligation(const RewriteTrail::Firing &f,
                                std::string &why) {
  Expr l = f.lhs, r = f.rhs;
  // A memory-valued firing over a memory-operation term: the equality of the
  // two memories, by extensionality, as the equality of their cells at a
  // fresh index (equivalent: some cell differs iff the arrays differ), so
  // that the boundary sees reads only.
  if (seamRw && (seamRw->memOpsMade() || seamRw->wideMade()) &&
      isMemoryHead(l)) {
    TypeChecker tc;
    Expr sort = tc.typeOf(l);
    if (!isOpX<ARRAY_TY>(sort)) {
      why = "a memory-valued firing whose sort is not an array";
      return Expr();
    }
    Expr cell = bind::mkConst(mkTerm<std::string>("seam-check.cell", ef),
                              sort::arrayIndexTy(sort));
    l = op::array::select(l, cell);
    r = op::array::select(r, cell);
  }
  Expr ls = solverTerm(l, why);
  if (!ls)
    return Expr();
  Expr rs = solverTerm(r, why);
  if (!rs)
    return Expr();
  return mk<NEG>(mk<EQ>(ls, rs));
}

void SeaOpSem::setTrail(RewriteTrail *t) {
  if (seamRw)
    seamRw->stats().trail = t;
}

void SeaOpSem::setTrailContext(llvm::StringRef kind) {
  RewriteTrail *t = seamRw ? seamRw->stats().trail : nullptr;
  if (t)
    t->setContext(kind, nullptr, 0, [] { return std::string(); });
}

/// file:line:col of a location (the first file location in it), else its
/// printed form.
static std::string locText(Location loc) {
  if (auto fl = loc->findInstanceOf<FileLineColLoc>())
    return (fl.getFilename().strref() + ":" + Twine(fl.getLine()) + ":" +
            Twine(fl.getColumn()))
        .str();
  std::string s;
  llvm::raw_string_ostream os(s);
  loc.print(os);
  return s;
}

void SeaOpSem::noteInbViolation(Location loc, llvm::StringRef kind, bool write,
                                seam::OutOfObjectSpans spans,
                                llvm::function_ref<std::string()> reason) {
  OutOfObject r;
  r.loc = locText(loc);
  r.kind = kind.str();
  r.write = write;
  // the reason (a walk of the address) only for the notes printed
  if (++inbStaticViolations <= kInbViolationNotes)
    r.reason = reason();
  r.spans = std::move(spans);
  oob.push_back(std::move(r));
  oobClassified = false;
}

void SeaOpSem::noteMixedAccess(Expr addr, uint64_t units, Expr n, bool write) {
  mixed.push_back({addr, n, units, write, curOp->getLoc()});
  oobClassified = false;
}

/// The pairwise step of the static out-of-object report. A-SEP is pairwise:
/// two accesses through different provenances that both leave their objects
/// into the same gap cell break it, though each lands "in no object". So:
///  - Object: some span meets another object;
///  - Shared: a gap span meets a gap span of another access through another
///    provenance, one of the two a write (a read and a read, a memmove's
///    source included, do not break A-SEP); both accesses are Shared, each
///    names the other (with=). The other side of a pair may also be an
///    access that was not flagged (its address an ite with a leaf in its
///    object) through a leaf that is definitely outside its object
///    (Rules::definiteGapSpans); that access is named in with=, not
///    reported itself;
///  - Unknown: some leaf's span is unknown; or a gap span while some access
///    has an unknown leaf (it may reach that cell through any provenance);
///  - Null: some leaf through an object of size 0;
///  - Gap: the rest: no flagged access and no such leaf of another
///    provenance reaches its cells. Best effort, not a proof that A-SEP
///    holds: an access with a symbolic offset may reach them, and so may
///    a leaf the test above leaves out.
/// Only what the encoding saw: accesses that are not definite violations
/// (a symbolic offset that may leave its object) are not in the pairs.
void SeaOpSem::classifyOutOfObject() {
  if (oobClassified)
    return;
  oobClassified = true;
  using seam::Landing;
  using Spans = seam::OutOfObjectSpans;
  bool anyUnknown = false;
  for (const OutOfObject &r : oob)
    anyUnknown = anyUnknown || r.spans.unknown;
  std::vector<bool> shared(oob.size(), false);
  std::vector<std::string> with(oob.size());
  for (size_t i = 0; i < oob.size(); ++i)
    for (size_t j = i + 1; j < oob.size(); ++j) {
      if (!oob[i].write && !oob[j].write)
        continue;
      bool meet = false;
      for (const Spans::Span &a : oob[i].spans.gaps)
        for (const Spans::Span &b : oob[j].spans.gaps)
          meet = meet || (a.base != b.base && Spans::overlap(a, b));
      if (!meet)
        continue;
      if (!shared[i])
        with[i] = oob[j].loc;
      if (!shared[j])
        with[j] = oob[i].loc;
      shared[i] = shared[j] = true;
    }
  // the definite out-of-object leaves of the accesses not flagged, only if
  // some flagged access has a gap span (nothing to pair otherwise)
  bool anyGap = false;
  for (const OutOfObject &r : oob)
    anyGap = anyGap || !r.spans.gaps.empty();
  // the pointer views of the leaves are memoized, except in trail mode,
  // where view() counts again (view.*): the report leaves the counters as
  // the encoding left them
  if (anyGap && seamRw) {
    llvm::StringMap<uint64_t> savedRules = seamRw->stats().rules;
    for (const MixedAccess &m : mixed) {
      std::vector<Spans::Span> leaves =
          seamRw->rules().definiteGapSpans(m.addr, m.units, m.n);
      if (leaves.empty())
        continue;
      for (size_t i = 0; i < oob.size(); ++i) {
        if (shared[i] || (!oob[i].write && !m.write))
          continue;
        bool meet = false;
        for (const Spans::Span &a : oob[i].spans.gaps)
          for (const Spans::Span &b : leaves)
            meet = meet || (a.base != b.base && Spans::overlap(a, b));
        if (meet) {
          shared[i] = true;
          with[i] = locText(m.loc);
        }
      }
    }
    seamRw->stats().rules = std::move(savedRules);
  }
  for (size_t i = 0; i < oob.size(); ++i) {
    OutOfObject &r = oob[i];
    r.with.clear();
    if (r.spans.object)
      r.landing = Landing::Object;
    else if (shared[i]) {
      r.landing = Landing::Shared;
      r.with = with[i];
    } else if (r.spans.unknown || (anyUnknown && !r.spans.gaps.empty()))
      r.landing = Landing::Unknown;
    else if (r.spans.null)
      r.landing = Landing::Null;
    else
      r.landing = Landing::Gap;
  }
}

unsigned SeaOpSem::outOfObjectCount(seam::Landing l) {
  classifyOutOfObject();
  unsigned n = 0;
  for (const OutOfObject &r : oob)
    n += r.landing == l;
  return n;
}

unsigned SeaOpSem::outOfObjectNullCount() const {
  unsigned n = 0;
  for (const OutOfObject &r : oob)
    n += r.spans.null;
  return n;
}

unsigned SeaOpSem::outOfObjectWrapCount() const {
  unsigned n = 0;
  for (const OutOfObject &r : oob)
    n += r.spans.wrap;
  return n;
}

std::vector<std::string> SeaOpSem::inbViolationNotes() {
  classifyOutOfObject();
  std::vector<std::string> notes;
  for (const OutOfObject &r : oob) {
    if (notes.size() == kInbViolationNotes)
      break;
    std::string n = r.loc + " " + r.kind + ": " + r.reason +
                    " lands=" + seam::landingName(r.landing);
    if (!r.with.empty())
      n += " with=" + r.with;
    notes.push_back(std::move(n));
  }
  return notes;
}

void SeaOpSem::trailAccess(const char *kind, uint64_t units) {
  RewriteTrail *t = seamRw ? seamRw->stats().trail : nullptr;
  if (!t)
    return;
  Operation *op = curOp;
  t->setContext(kind, op, units,
                [op] { return op ? locText(op->getLoc()) : std::string(); });
}

Expr SeaOpSem::firingPremise(const RewriteTrail &trail,
                             const RewriteTrail::Firing &f, std::string &why) {
  // composed (SeaM-mixed-width.md rev 5): the premise / LAYOUT part and the
  // ALIGN part (the accesses' `align` annotations: trusted front-end facts).
  // A firing that uses A-SEP, A-NULL or A-NOWRAP is checked under the
  // in-bounds conditions of the accesses it compared (A-INB, which implies
  // all three): a sufficient premise. The separation premise of a cross-
  // object pair would be its conclusion (the two cells differ), so it is not
  // stated that way: the check keeps its teeth for everything but the
  // provenance itself.
  Expr base;
  if (f.premises & seam::PremProgram) {
    base = accessPremise(trail, f, why);
    if (!base)
      return Expr();
  } else if (f.premises & seam::PremLayout) {
    // LAYOUT alone (shadow.distinct-base): the placement equations, a fact
    // of the VC (the boundary states them: layoutFacts), nothing about the
    // program. Erased with the firing, they bind the objects' twins, which
    // are free constants otherwise: a firing without LAYOUT is checked at
    // every base value
    ExprVector conj;
    layoutConjuncts(conj);
    base = mknary<AND>(trueE, conj);
  } else {
    base = trueE;
  }
  if (f.premises & seam::PremPtrIndex) {
    // the promises of the read's address nodes (PtrIndex.md section 5),
    // guarded by the address's ite conditions (the selected leaf's promise).
    // Raw terms, as the rest of the premise and the firing's two sides: a
    // consumer erases the whole statement at once (--seam-check: solverTerm,
    // which expands the PTR_INDEX nodes; sea-seam-export: raw, as is)
    Expr prom = seamRw->rules().accessPtrIndexPremise(f.lhs);
    if (!prom) {
      why = "a PTR_INDEX firing with no promised node at its read";
      return Expr();
    }
    base = mk<AND>(base, prom);
  }
  if (!(f.premises & seam::PremAlign))
    return base;
  llvm::SmallVector<std::pair<Expr, uint64_t>, 2> aligns;
  seamRw->rules().accessAligns(f.lhs, aligns);
  ExprVector conj{base};
  for (const auto &[a, al] : aligns) {
    unsigned w = seamRw->rules().widthOf(a);
    // the mask at w bits: an align above 2^w gives all ones (only address 0
    // is aligned), not a numeral that does not fit
    uint64_t mask = w < 64 ? (al - 1) & ((uint64_t(1) << w) - 1) : al - 1;
    conj.push_back(mk<EQ>(
        mk<BAND>(mk<ADDR>(a), bv::bvnum(mpz_class((unsigned long)mask), w, ef)),
        bv::bvnum(mpz_class(0UL), w, ef)));
  }
  return mknary<AND>(trueE, conj);
}

void SeaOpSem::layoutConjuncts(ExprVector &out) {
  // ADDR(PTR_SEGMENT(k, a)) = a: a tautology before the boundary, which the
  // eraser makes obj.<k> = a over the object's twin (PtrSegment.md, step 1)
  for (const ObjectBase &o : bases.objects())
    out.push_back(mk<EQ>(mk<ADDR>(o.term), bvnum(o.base)));
}

Expr SeaOpSem::layoutFacts() {
  ExprVector conj;
  layoutConjuncts(conj);
  // for a solver: erased (the objects are ptr(w), registered with SeaM only)
  return solverTerm(mknary<AND>(trueE, conj));
}

Expr SeaOpSem::withLayoutFacts(const Expr &query) {
  if (bases.empty())
    return query;
  ExprVector conj;
  layoutConjuncts(conj);
  for (Expr &c : conj)
    c = solverTerm(c);
  // false stays false (a conjunction with false was false before)
  if (isOpX<FALSE>(query))
    return query;
  // first, where the side conditions put them when OpSem stated them
  if (isOpX<AND>(query))
    conj.insert(conj.end(), query->args_begin(), query->args_end());
  else if (!isOpX<TRUE>(query))
    conj.push_back(query);
  return mknary<AND>(trueE, conj);
}

Expr SeaOpSem::accessPremise(const RewriteTrail &trail,
                             const RewriteTrail::Firing &f, std::string &why) {
  // a firing at a memory-operation term itself (addr.prune-size0 over its
  // ranges, SeaM-provenance.md): the premise is the A-INB of the
  // term's original ranges (the lhs, before the rewrite), whatever access
  // the rewriting happened under; the obligation is the equality of the two
  // memories (firingObligation)
  if (isMemOpTerm(f.lhs) || isGenTerm(f.lhs)) {
    ExprVector conj;
    layoutConjuncts(conj);
    llvm::SmallVector<std::pair<Expr, Expr>, 2> ranges;
    seamRw->rules().accessRanges(f.lhs, ranges);
    for (const auto &[d, n] : ranges) {
      bool violated = false;
      Expr inb = seamRw->rules().rangeInBounds(d, n, violated);
      if (violated) {
        why = "a range the firing relies on is statically out of bounds";
        return Expr();
      }
      conj.push_back(inb);
    }
    return mknary<AND>(trueE, conj);
  }
  const RewriteTrail::Context &c = trail.context(f.ctx);
  if (!c.units) {
    why = "premise firing outside a memory access (context " + c.kind + ")";
    return Expr();
  }
  // per-access spans (docs/design/SeaM-mixed-width.md): each address with
  // the width of its own access
  llvm::SmallVector<std::pair<Expr, uint64_t>, 4> spans;
  if (!seamRw->rules().accessSpans(f.lhs, c.units, spans)) {
    why = "premise firing on a term that is not a select, store or wselect, "
          "or an overlap of recorded access bytes";
    return Expr();
  }
  ExprVector conj;
  // the layout: a fact of the VC (the boundary states it), needed to read
  // "different objects" as "different addresses"
  layoutConjuncts(conj);
  for (const auto &[a, units] : spans) {
    bool violated = false;
    Expr inb = seamRw->rules().inBounds(a, units, violated);
    if (violated) {
      why = "an access the firing relies on is statically out of bounds";
      return Expr();
    }
    conj.push_back(inb);
  }
  // the destination range of a memory-operation term below a read
  // (MemOps.hh): every cell of [d, d + n) in d's object
  llvm::SmallVector<std::pair<Expr, Expr>, 2> ranges;
  seamRw->rules().accessRanges(f.lhs, ranges);
  for (const auto &[d, n] : ranges) {
    bool violated = false;
    Expr inb = seamRw->rules().rangeInBounds(d, n, violated);
    if (violated) {
      why = "a range the firing relies on is statically out of bounds";
      return Expr();
    }
    conj.push_back(inb);
  }
  return mknary<AND>(trueE, conj);
}

/// The premises of SeaM (SeaMRules.hh: A-SEP, A-NULL, A-NOWRAP) are
/// assumptions about the program, implied by A-INB (every access address
/// that normalizes to a pointer into object k lies in object k). They are
/// assumed and reported, not discharged (docs/design/SeaM.md, "Soundness
/// stance"). Each access is counted here, with its in-bounds condition; an
/// access whose every leaf is out of its object (a numeral offset out of
/// bounds, an object smaller than the access) is a static out-of-object
/// access: sea-vc reports it, classified by where it lands
/// (seam::Rules::outOfObjectSpans, then pairwise: classifyOutOfObject),
/// and keeps the premises (they fail
/// only if the access executes).
bool SeaOpSem::shadowAccess(const Expr &mem, Value memV) const {
  return seamRw->rules().shadowMemory(mem) && memRoles && memV &&
         memRoles->isShadow(memV);
}

Expr SeaOpSem::accessAddr(Expr mem, Expr ptr, uint64_t units, bool write,
                          OpSemContext &ctx) {
  if (!seamMode)
    return ptr;
  // the address may hold loads of other memories (other access sizes): no
  // access size for its firings (an A-INB firing there is unexpressible)
  trailAccess("addr", 0);
  ptr = seamRw->rewrite(ptr);
  // a shadow access (keyed by object identity or by pair keys,
  // docs/design/ShadowMemories.md) is not a program access: no A-INB
  // condition, no violation
  if (shadowAccess(mem, curOp ? curOp->getOperand(0) : Value())) {
    ++seamRw->stats().rules["shadow.access"];
    return ptr;
  }
  if (keyedAccess()) {
    ++seamRw->stats().rules["companion.access"];
    pendingKeyed.push_back({ptr, write, curOp->getLoc()});
    return ptr;
  }
  (write ? blockStoreAddrs : blockLoadAddrs).insert(ptr);
  seamRw->rules().noteInbAccess(ptr, units);
  ++inbAccesses;
  bool violated = false;
  Expr inb = seamRw->rules().inBounds(ptr, units, violated);
  if (violated)
    noteInbViolation(
        curOp->getLoc(), curOp->getName().stripDialect(), write,
        seamRw->rules().outOfObjectSpans(ptr, units),
        [&] { return seamRw->rules().explainViolation(ptr, units, false); });
  else if (isOpX<ITE>(ptr))
    noteMixedAccess(ptr, units, Expr(), write);
  if (!isOpX<TRUE>(inb))
    inbSeen.insert(mk<AND>(ctx.getPathCond(), boolop::lneg(inb)));
  return ptr;
}

Expr SeaOpSem::mkLambda(Expr idx, const std::function<Expr(Expr)> &body) {
  Expr b0 = bind::bvar(0, idx);
  Expr decl = bind::fname(bind::mkConst(mkTerm<std::string>("i", ef), idx));
  return mk<LAMBDA>(decl, body(b0));
}

bool SeaOpSem::isMemoryReg(Expr reg) { return bind::isArrayConst(reg); }

bool SeaOpSem::hasFreeBoundVar(Expr e) {
  // (node, binder depth) pairs seen; a bound variable with index >= depth
  // is free
  std::set<std::pair<ENode *, unsigned>> seen;
  std::vector<std::pair<Expr, unsigned>> stack{{e, 0}};
  while (!stack.empty()) {
    auto [n, d] = stack.back();
    stack.pop_back();
    if (!seen.insert({n.get(), d}).second)
      continue;
    if (bind::isBVar(n)) {
      if (bind::bvarId(n) >= d)
        return true;
      continue;
    }
    if (isOpX<LAMBDA>(n)) {
      stack.push_back({bind::body(n), d + bind::numBound(n)});
      continue;
    }
    for (unsigned i = 0; i < n->arity(); ++i)
      stack.push_back({n->arg(i), d});
  }
  return false;
}

Expr SeaOpSem::indexSortOf(Expr arrayConst) {
  return sort::arrayIndexTy(bind::rangeTy(bind::fname(arrayConst)));
}

Expr SeaOpSem::coerceMemory(Expr v, Expr reg) {
  if (isOpX<LAMBDA>(v))
    return v;
  if (isOpX<ITE>(v)) {
    // a join of memories: one lambda, as SeaHorn's bind::lite /
    // push_ite_lambda (ExprOpBinder.hh:265-319):
    //   ite(c, L1, L2)  ~>  lambda i. ite(c, fapp(L1, i), fapp(L2, i))
    // (the applications are beta-reduced by the simplifier); z3 does not
    // push a select through an ite of arrays (expand_select_ite is off), so
    // a read of an ite of lambdas would stay unreduced
    Expr t = coerceMemory(v->arg(1), reg), e = coerceMemory(v->arg(2), reg);
    if (!t || !e)
      return Expr();
    Expr c = v->arg(0);
    return mkLambda(indexSortOf(reg), [&](Expr i) {
      return mk<ITE>(c, bind::fapp(t, i), bind::fapp(e, i));
    });
  }
  // an array term (a constant, a store, a const array: what z3's simplifier
  // may return for a lambda): lambda i. select(v, i)
  return mkLambda(indexSortOf(reg),
                  [&](Expr i) { return op::array::select(v, i); });
}

/// The index sort of a memory: a memory indexed by addresses is
/// array(ptr(w), bv(c)) when addresses are pointers (ptrSorted; PtrSort
/// S2e / S2g, D1: the Select / Store typing rule finds an integer at an
/// access position); else bv(w).
static Expr memIndexSort(MemType memTy, bool ptrSorted, ExprFactory &ef) {
  if (ptrSorted && isa<AddrType>(memTy.getIndex()))
    return op::ptr::ptrsort(memTy.getIndexWidth(), ef);
  return bv::bvsort(memTy.getIndexWidth(), ef);
}

/// The index sort of the memory operand of the current op (lambda encoding).
static Expr curIndexSort(Operation *op, ExprFactory &ef) {
  auto memTy = cast<MemType>(op->getOperand(0).getType());
  return bv::bvsort(memTy.getIndexWidth(), ef);
}

Expr SeaOpSem::memLoad(Expr mem, Expr ptr, uint64_t units, OpSemContext &ctx) {
  if (lambdaMode)
    return bind::fapp(mem, ptr);
  ptr = accessAddr(mem, ptr, units, /*write=*/false, ctx);
  trailAccess("load", units);
  Expr sel = op::array::select(mem, ptr);
  if (!seamMode) {
    // a read of a constant memory (sea.mem.const) is its value: the read
    // axiom, exact and premise-free (seam::constArrayCell; with the
    // rewriter, row.const-array). Only a read directly over the const
    // array: a read over stores stays a select (no read-over-write here).
    if (isOpX<CONST_ARRAY>(mem))
      if (Expr v = seam::constArrayCell(sel))
        return v;
    return sel;
  }
  Expr res = seamRw->rewrite(sel);
  // the selects this load leaves at its own address (--narrow-offsets),
  // with the condition under which it executes (the stride rule's model
  // check); not for shadow / companion memories, which are not program
  // accesses
  if (!seamRw->rules().shadowMemory(mem) && !keyedAccess())
    seamRw->rules().noteOwnReads(res, ptr, units, ctx.getPathCond());
  seamRw->settleBoundaryReads();
  return res;
}

Expr SeaOpSem::memStore(Expr mem, Expr ptr, Expr val, uint64_t units,
                        OpSemContext &ctx) {
  if (lambdaMode)
    return mkLambda(curIndexSort(curOp, ef), [&](Expr i) {
      return mk<ITE>(mk<EQ>(i, ptr), val, bind::fapp(mem, i));
    });
  ptr = accessAddr(mem, ptr, units, /*write=*/true, ctx);
  trailAccess("store", units);
  Expr st = op::array::store(mem, ptr, val);
  return seamMode ? seamRw->rewrite(st) : st;
}

static unsigned widthOf(Value v) { return bitWidthOf(v.getType()); }

/// The `align` annotation of the current load / store (0: none).
uint64_t SeaOpSem::curAlign() const {
  if (auto ld = dyn_cast_if_present<LoadOp>(curOp))
    return ld.getAlign().value_or(0);
  if (auto st = dyn_cast_if_present<StoreOp>(curOp))
    return st.getAlign().value_or(0);
  return 0;
}

// Width terms (docs/design/SeaM-mixed-width.md): A-INB is stated on the whole
// span (bits / 8 bytes), as the trail context's access size, so a firing's
// premise is the span of this access (per-access width accounting).
Expr SeaOpSem::memLoadWide(Expr mem, Expr ptr, unsigned bits,
                           OpSemContext &ctx) {
  uint64_t bytes = bits / 8;
  ptr = accessAddr(mem, ptr, bytes, /*write=*/false, ctx);
  trailAccess("load", bytes);
  seamRw->noteWide();
  return seamRw->rewrite(
      op::array::wselect(mem, ptr, bv::bvsort(bits, ef), curAlign()));
}

Expr SeaOpSem::memStoreWide(Expr mem, Expr ptr, Expr val, unsigned bits,
                            OpSemContext &ctx) {
  uint64_t bytes = bits / 8;
  ptr = accessAddr(mem, ptr, bytes, /*write=*/true, ctx);
  trailAccess("store", bytes);
  seamRw->noteWide();
  return seamRw->rewrite(op::array::wstore(mem, ptr, val, curAlign()));
}

/// The address units one access of `op` (a load, store or range op over its
/// first operand's memory) covers: a cell.
static uint64_t unitsOf(Operation &op) {
  return cast<MemType>(op.getOperand(0).getType()).getCellUnits();
}

Expr SeaOpSem::mkSymbReg(Value v) {
  // One Expr per value for the whole VC: building it (the name
  // terminal, the sort, the constant) is a few hash-consed allocations that
  // every read, write and havoc of the value would repeat.
  auto it = symbRegs.find(v);
  if (it != symbRegs.end())
    return it->second;
  Expr name = mkTerm(ValueRef{v, names.name(v)}, ef);
  Expr reg;
  // Array encoding: a memory is an SMT array from addresses to cells.
  if (auto mem = dyn_cast<MemType>(v.getType()))
    reg = bind::mkConst(
        name, sort::arrayTy(memIndexSort(mem, ptrSorted(), ef),
                            bv::bvsort(mem.getCell().getWidth(), ef)));
  // an address is a pointer (PtrSort S2e / S2g): ptr(w)
  else if (ptrSorted() && isa<AddrType>(v.getType()))
    reg = op::ptr::ptrConst(name, widthOf(v));
  else
    reg = bv::bvConst(name, widthOf(v));
  return symbRegs[v] = reg;
}

Expr SeaOpSem::numeral(const llvm::APInt &v) { return bvnum(v); }

Expr SeaOpSem::mkSymbReg(Block *b) {
  auto it = blockRegs.find(b);
  if (it != blockRegs.end())
    return it->second;
  return blockRegs[b] = bind::boolConst(mkTerm(BlockRef{b, names.name(b)}, ef));
}

Expr SeaOpSem::toBool(Expr bv1) { return mk<EQ>(bv1, bv1One); }

Expr SeaOpSem::fromBool(Expr b) { return mk<ITE>(b, bv1One, bv1Zero); }

Expr SeaOpSem::bvnum(const llvm::APInt &v) {
  // toMpz reads its argument as signed; widen by a bit to keep it unsigned.
  return bv::bvnum(toMpz(v.zext(v.getBitWidth() + 1)), v.getBitWidth(), ef);
}

static Expr mkICmp(ICmpPredicate p, Expr a, Expr b) {
  switch (p) {
  case ICmpPredicate::eq:
    return mk<EQ>(a, b);
  case ICmpPredicate::ne:
    return mk<NEQ>(a, b);
  case ICmpPredicate::slt:
    return mk<BSLT>(a, b);
  case ICmpPredicate::sle:
    return mk<BSLE>(a, b);
  case ICmpPredicate::sgt:
    return mk<BSGT>(a, b);
  case ICmpPredicate::sge:
    return mk<BSGE>(a, b);
  case ICmpPredicate::ult:
    return mk<BULT>(a, b);
  case ICmpPredicate::ule:
    return mk<BULE>(a, b);
  case ICmpPredicate::ugt:
    return mk<BUGT>(a, b);
  case ICmpPredicate::uge:
    return mk<BUGE>(a, b);
  }
  llvm_unreachable("unknown icmp predicate");
}

void SeaOpSem::addShadowRoot(Expr start) {
  if (bases.isShadowRoot(start))
    return;
  bases.addShadowRoot(start);
  seamRw->rules().forgetShadowMemo();
}

namespace {
/// The format of a float type (f64, f32, f16, bf16): e exponent bits, p bits of
/// precision with the implicit bit.
op::fp::Format fpFormatOf(Type t) {
  const llvm::fltSemantics &sem = cast<FloatType>(t).getFloatSemantics();
  unsigned p = llvm::APFloat::semanticsPrecision(sem);
  return {llvm::APFloat::semanticsSizeInBits(sem) - p, p};
}

op::fp::Rm fpRmOf(FpRoundingMode m) {
  switch (m) {
  case FpRoundingMode::to_nearest_even:
    return op::fp::Rm::RNE;
  case FpRoundingMode::to_nearest_away:
    return op::fp::Rm::RNA;
  case FpRoundingMode::upward:
    return op::fp::Rm::RTP;
  case FpRoundingMode::downward:
    return op::fp::Rm::RTN;
  case FpRoundingMode::toward_zero:
    return op::fp::Rm::RTZ;
  }
  llvm_unreachable("unknown rounding mode");
}
} // namespace

/// The term of a sea.fp op over its operands' bits
/// (docs/design/FloatingPoint.md, 7.3; the encodings are op::fp's,
/// ExprOpFp.hh): the arithmetic ops and conversions build FP nodes, every
/// float result is `ite(FP_IS_NAN r, <canonical NaN>, FP_TO_BITS r)`;
/// compares and classes are bit-vector logic on the fields. Counts the
/// ops for the ledger and the `fp.env:` line.
Expr SeaOpSem::fpExpDecl(Type t) {
  std::string name;
  llvm::raw_string_ostream os(name);
  os << "sea.fp.exp." << t;
  return uf::bvDecl(name, t.getIntOrFloatBitWidth(), ef);
}

Expr SeaOpSem::ufDecl(Operation *op) {
  if (isa<FpExpOp>(op))
    return fpExpDecl(op->getResult(0).getType());
  FuncOp fn = ufCallee(op);
  if (!fn)
    return Expr();
  SmallVector<unsigned> widths;
  for (Type t : fn.getArgumentTypes())
    widths.push_back(t.getIntOrFloatBitWidth());
  return uf::bvDecl(ufNameOf(op), widths,
                    fn.getResultTypes()[0].getIntOrFloatBitWidth(), ef);
}

Expr SeaOpSem::fpOpTerm(Operation &op,
                        const std::function<Expr(unsigned)> &in) {
  namespace fp = op::fp;
  auto fmt = [&](Value v) { return fpFormatOf(v.getType()); };
  Expr r =
      llvm::TypeSwitch<Operation *, Expr>(&op)
          .Case([&](FpAddOp o) {
            return fp::binary<FP_ADD>(fpRmOf(o.getRoundingmode()), in(0), in(1),
                                      fmt(o.getResult()));
          })
          .Case([&](FpSubOp o) {
            return fp::binary<FP_SUB>(fpRmOf(o.getRoundingmode()), in(0), in(1),
                                      fmt(o.getResult()));
          })
          .Case([&](FpMulOp o) {
            return fp::binary<FP_MUL>(fpRmOf(o.getRoundingmode()), in(0), in(1),
                                      fmt(o.getResult()));
          })
          .Case([&](FpDivOp o) {
            return fp::binary<FP_DIV>(fpRmOf(o.getRoundingmode()), in(0), in(1),
                                      fmt(o.getResult()));
          })
          // FpMath.md, 7.1: exact, no switch
          .Case([&](FpSqrtOp o) {
            return fp::sqrt(fpRmOf(o.getRoundingmode()), in(0),
                            fmt(o.getResult()));
          })
          .Case([&](FpReciprocalOp o) {
            return fp::reciprocal(fpRmOf(o.getRoundingmode()), in(0),
                                  fmt(o.getResult()));
          })
          .Case([&](FpMaximumOp o) {
            return fp::minMaxBits(true, false, in(0), in(1),
                                  fmt(o.getResult()));
          })
          .Case([&](FpMinimumOp o) {
            return fp::minMaxBits(false, false, in(0), in(1),
                                  fmt(o.getResult()));
          })
          .Case([&](FpMaximumNumOp o) {
            return fp::minMaxBits(true, true, in(0), in(1), fmt(o.getResult()));
          })
          .Case([&](FpMinimumNumOp o) {
            return fp::minMaxBits(false, true, in(0), in(1),
                                  fmt(o.getResult()));
          })
          .Case([&](FpFmaOp o) {
            return fp::fma(fpRmOf(o.getRoundingmode()), in(0), in(1), in(2),
                           fmt(o.getResult()));
          })
          .Case([&](FpConvertOp o) {
            return fp::convert(fpRmOf(o.getRoundingmode()), in(0),
                               fmt(o.getInput()), fmt(o.getResult()));
          })
          .Case([&](FpFromSIOp o) {
            return fp::fromInt(true, fpRmOf(o.getRoundingmode()), in(0),
                               fmt(o.getResult()));
          })
          .Case([&](FpFromUIOp o) {
            return fp::fromInt(false, fpRmOf(o.getRoundingmode()), in(0),
                               fmt(o.getResult()));
          })
          .Case([&](FpToSIOp o) {
            return fp::toInt(true, fpRmOf(o.getRoundingmode()), in(0),
                             fmt(o.getInput()), widthOf(o.getResult()));
          })
          .Case([&](FpToUIOp o) {
            return fp::toInt(false, fpRmOf(o.getRoundingmode()), in(0),
                             fmt(o.getInput()), widthOf(o.getResult()));
          })
          .Case([&](FpCmpOp o) {
            return fromBool(
                fp::cmpBits(fcmpOutcomeSet(o), in(0), in(1), fmt(o.getLhs())));
          })
          .Case([&](FpClassOp o) {
            return fromBool(
                fp::classBits(o.getMask(), in(0), fmt(o.getInput())));
          })
          .Default([](Operation *) { return Expr(); });
  if (!r)
    return r;
  ++numFpOps;
  if (isa<FpAddOp, FpSubOp, FpMulOp, FpDivOp, FpFmaOp, FpSqrtOp, FpReciprocalOp,
          FpConvertOp, FpMaximumOp, FpMinimumOp, FpMaximumNumOp,
          FpMinimumNumOp>(op))
    ++numFpNanOps;
  if (isa<FpToSIOp, FpToUIOp>(op) && !isSaturatingFpToInt(&op))
    ++numFpToIntOps;
  return r;
}

/// The term of a pure integer op (the value ops of sea-expand-intrinsics'
/// output: arithmetic, bitwise, shifts, icmp, select, casts, concat,
/// extract, native mul overflow) over its operands' terms `in(i)`; null for
/// any other op. Shared by the op loop and the body of a sea.box.set.
Expr SeaOpSem::intOpTerm(Operation &op,
                         const std::function<Expr(unsigned)> &in) {
  return llvm::TypeSwitch<Operation *, Expr>(&op)
      // a float constant is its bits (docs/design/FloatingPoint.md, 7.3)
      .Case([&](ConstOp c) { return bvnum(constBits(c)); })
      .Case([&](BitcastOp) { return in(0); })
      .Case([&](AddOp) { return mk<BADD>(in(0), in(1)); })
      .Case([&](SubOp) { return mk<BSUB>(in(0), in(1)); })
      .Case([&](MulOp) { return mk<BMUL>(in(0), in(1)); })
      .Case([&](UDivOp) { return mk<BUDIV>(in(0), in(1)); })
      .Case([&](SDivOp) { return mk<BSDIV>(in(0), in(1)); })
      .Case([&](URemOp) { return mk<BUREM>(in(0), in(1)); })
      .Case([&](SRemOp) { return mk<BSREM>(in(0), in(1)); })
      .Case([&](AndOp) { return mk<BAND>(in(0), in(1)); })
      .Case([&](OrOp) { return mk<BOR>(in(0), in(1)); })
      .Case([&](XorOp) { return mk<BXOR>(in(0), in(1)); })
      .Case([&](ShlOp) { return mk<BSHL>(in(0), in(1)); })
      .Case([&](LShrOp) { return mk<BLSHR>(in(0), in(1)); })
      .Case([&](AShrOp) { return mk<BASHR>(in(0), in(1)); })
      .Case([&](ICmpOp c) {
        return fromBool(mkICmp(c.getPredicate(), in(0), in(1)));
      })
      .Case([&](SelectOp) { return mk<ITE>(toBool(in(0)), in(1), in(2)); })
      .Case([&](ZExtOp z) { return bv::zext(in(0), widthOf(z.getResult())); })
      .Case([&](SExtOp s) { return bv::sext(in(0), widthOf(s.getResult())); })
      .Case([&](TruncOp t) {
        return bv::extract(widthOf(t.getResult()) - 1, 0, in(0));
      })
      .Case([&](ConcatOp) { return bv::concat(in(0), in(1)); })
      // Native mul overflow (z3's Z3_mk_bvmul_no_overflow /
      // _no_underflow; SMT-LIB 2.7 bvumulo / bvsmulo).
      .Case([&](UMulOOp) {
        return fromBool(bv::mulOverflows(false, in(0), in(1)));
      })
      .Case([&](SMulOOp) {
        return fromBool(bv::mulOverflows(true, in(0), in(1)));
      })
      .Case([&](ExtractOp e) {
        return bv::extract(e.getLow() + widthOf(e.getResult()) - 1, e.getLow(),
                           in(0));
      })
      .Default([](Operation *) { return Expr(); });
}

LogicalResult SeaOpSem::exec(Block &b, OpSemContext &ctx) {
  // the pointer companion (S6) only where a split pointer load reads it
  if (ptrCompanion() && !companionNeeded) {
    bool any = false;
    b.getParentOp()->walk([&](AddrFromBitsOp fb) {
      any |= fb.getOperand().getDefiningOp<ConcatOp>() != nullptr;
    });
    companionNeeded = any;
  }
  // The shadow memories of the program first (their starts with a constant
  // value), so that no term is classified before its start is known
  // (Rules::shadowMemory is memoized; a data memory with the same start
  // term is then read as shadow from its first access).
  if (seamMode && !shadowScanned) {
    shadowScanned = true;
    memRoles = std::make_unique<MemoryRoles>(b.getParentOp());
    b.getParentOp()->walk([&](MemConstOp mc) {
      auto c = mc.getValue().getDefiningOp<ConstOp>();
      if (!mc.getShadow() || !c)
        return;
      addShadowRoot(op::array::constArray(
          memIndexSort(mc.getType(), ptrSorted(), ef),
          bvnum(cast<IntegerAttr>(c.getValue()).getValue())));
    });
  }
  // companion (keyed) accesses of this block wait for their mirrored
  // program access (see keyedAccess)
  blockLoadAddrs.clear();
  blockStoreAddrs.clear();
  blockReadRanges.clear();
  blockWriteRanges.clear();
  pendingKeyed.clear();
  pendingKeyedRanges.clear();
  // the defHook of the results of the op before (the loop below leaves an
  // op at many places)
  Operation *defined = nullptr;
  auto runDefHook = [&]() {
    if (defined && origins)
      noteOrigins(*defined, ctx);
    if (defined && ctx.defHook)
      for (Value r : defined->getResults())
        ctx.defHook(r);
    defined = nullptr;
  };
  for (Operation &op : b.without_terminator()) {
    runDefHook();
    if (ctx.opHook)
      ctx.opHook(op);
    // prints (weak or strong) encode nothing: no term, no side constraint
    // (docs/design/Print.md); their operands cost what their defs cost
    if (isPrintOp(&op))
      continue;
    // a cover goal is a reach target (sea-split-covers makes it a branch
    // to a marker) or erased before the VC (sea-erase-covers): never here
    if (isa<CoverOp>(op)) {
      diag::error("vc.cover-op",
                  "sea.cover reaches the VC: covers are reach targets "
                  "(sea-vc --reach, sea-split-covers) or erased first "
                  "(sea-erase-covers)",
                  op.getLoc());
      return failure();
    }
    defined = &op;
    curOp = &op;
    auto in = [&](unsigned i) { return lookup(op.getOperand(i), ctx); };
    // A segment is the base address of a placed object. By default it is
    // the numeral. With SeaM it is the object PTR_SEGMENT(name, numeral)
    // (docs/design/PtrSegment.md): the address is in the term, no side
    // condition states it (the boundary does: layoutFacts), and the object
    // goes to the base registry.
    if (auto seg = dyn_cast<SegmentOp>(op)) {
      Expr base = bvnum(seg.getBase());
      if (seamMode) {
        Expr obj = op::ptr::segment(seg.getName().str(), base);
        // The rewriter takes the constants for distinct objects with
        // disjoint address ranges (placement makes them so; a hand-written
        // placed program may not).
        // one name, one object: a second segment of the name (another base
        // gives another node) would share its twin obj.<name>
        if (bases.isBase(obj) || bases.isBase(op::ptr::segmentTwin(obj))) {
          diag::error("vc.seam-segment-duplicate",
                      "two sea.segment ops are named \"" + seg.getName().str() +
                          "\": --seam needs one segment per object",
                      op.getLoc());
          return failure();
        }
        if (const ObjectBase *o =
                bases.overlapping(seg.getBase(), seg.getSize())) {
          diag::error("vc.seam-segment-overlap",
                      "sea.segment \"" + seg.getName().str() +
                          "\" overlaps \"" + o->name +
                          "\": --seam needs disjoint objects (pointers into "
                          "different objects are taken to differ)",
                      op.getLoc());
          return failure();
        }
        bases.add(obj, seg.getName().str(), seg.getKind().str(), seg.getBase(),
                  seg.getSize(), seg.getAlign());
        // its erased twin, the bv(w) constant obj.<name>, names it too
        bases.addAlias(op::ptr::segmentTwin(obj), obj);
        base = obj;
      } else if (ptrSorted()) {
        // no SeaM: the pointer whose address is the numeral (S2g)
        base = mk<PTR_FROM_INT>(base);
      }
      ctx.write(mkSymbReg(seg.getResult()), base);
      continue;
    }
    // Ops whose effect is a fact, not a value.
    if (auto assume = dyn_cast<AssumeOp>(op)) {
      assumeSides.push_back(ctx.side().size());
      // an axiom's instance: a global conjunct, valid for any operands
      // (docs/design/UninterpretedFunctions.md, 9.2); a sea.axiom
      // attribute the lowering did not make is an ordinary assume
      if (axiomInstanceOf(assume)) {
        axiomSides.push_back(ctx.side().size());
        ctx.addSide(toBool(in(0)));
        continue;
      }
      ctx.addScopedSide(toBool(in(0)));
      continue;
    }
    if (auto check = dyn_cast<AssertOp>(op)) {
      // the A-PTRINT discharge checks the premise only
      if (!(ptrIntChecking() && companionNeeded.value_or(false)))
        ctx.addScopedGuarantee(toBool(in(0)));
      continue;
    }
    if (auto nd = dyn_cast<NondetOp>(op)) {
      ctx.havoc(mkSymbReg(nd.getResult()));
      continue;
    }
    if (auto mn = dyn_cast<MemNondetOp>(op)) {
      Expr reg = mkSymbReg(mn.getResult());
      Expr a = ctx.havoc(reg);
      // an arbitrary shadow memory: its start (a fresh array, no other
      // memory's) is a shadow root, read by object identity without a
      // premise as a constant one (docs/design/ShadowMemories.md, 11)
      if (seamMode && mn.getShadow())
        addShadowRoot(a);
      // lambda encoding: the havoced array, coerced to a function (the
      // array is kept for replay: initialArray)
      if (lambdaMode) {
        havocs[&op] = a;
        ctx.write(reg, coerceMemory(a, reg));
      }
      continue;
    }
    if (auto mc = dyn_cast<MemConstOp>(op)) {
      auto memTy = mc.getType();
      Expr start = op::array::constArray(memIndexSort(memTy, ptrSorted(), ef),
                                         lookup(mc.getValue(), ctx));
      // A shadow memory (sea-lower-tracking; SeaM-null.md, "Shadow
      // memories"): its start goes to the registry, and every memory term
      // over it is read by object identity, without a premise. A data memory
      // with the same start term (same sort, same value) is then read the
      // same way: still sound (no assumption is added), less precise;
      // reported.
      if (seamMode) {
        if (mc.getShadow())
          addShadowRoot(start);
        else
          dataConstRoots.insert(start);
        if (bases.isShadowRoot(start) && dataConstRoots.count(start))
          diag::warn("vc.seam-shadow-shared-start",
                     "a data memory starts with the same term as a shadow "
                     "memory (sea.mem.const of one sort and value): its "
                     "accesses are read as shadow accesses, without the "
                     "premises "
                     "(sound, less precise)",
                     op.getLoc());
      }
      if (lambdaMode)
        start = mkLambda(memIndexSort(memTy, ptrSorted(), ef),
                         [&](Expr) { return lookup(mc.getValue(), ctx); });
      ctx.write(mkSymbReg(mc.getResult()), start);
      continue;
    }
    // Wide accesses are split by a pass (sea-split-wide-access), not here;
    // with width terms (SeaMOptions::wideAccess) a wide access of a byte
    // memory is one wselect / wstore (docs/design/SeaM-mixed-width.md).
    if (isa<LoadOp, StoreOp>(op)) {
      Value val = isa<LoadOp>(op) ? op.getResult(0) : op.getOperand(2);
      auto memTy = cast<MemType>(op.getOperand(0).getType());
      unsigned bits = widthOf(val);
      if (wideMode && inWideByteDomain(memTy, bits)) {
        auto in = [&](unsigned i) { return lookup(op.getOperand(i), ctx); };
        curOp = &op;
        // an address value is stored as its bits and loaded as a pointer
        // (PTR_TO_BITS / PTR_FROM_BITS, S1.6b; seamMode: wideMode is SeaM's)
        const bool addrVal = isa<AddrType>(val.getType());
        Expr res = isa<LoadOp>(op)
                       ? memLoadWide(in(0), in(1), bits, ctx)
                       : memStoreWide(in(0), in(1),
                                      addrVal ? mk<PTR_TO_BITS>(in(2)) : in(2),
                                      bits, ctx);
        if (addrVal && isa<LoadOp>(op))
          res = mk<PTR_FROM_BITS>(res);
        ctx.write(mkSymbReg(op.getResult(0)), res);
        continue;
      }
      if (bits != memTy.getCell().getWidth()) {
        diag::error("vc.wide-access",
                    op.getName().getStringRef() +
                        " spans several cells: the VC handles single-cell "
                        "accesses (run sea-split-wide-access, or sea-vc "
                        "--lower)",
                    op.getLoc());
        return failure();
      }
    }
    // The pointer mode at the encoding site (S2f): opaque pointers have no
    // int-to-ptr.
    if (ptrSorted() && !addressMode && isa<AddrFromIntOp>(op)) {
      diag::error("vc.int-to-ptr",
                  "addr.from_int in opaque pointer mode (an int-to-ptr the "
                  "mode classification missed: a bug; use --ptr-mode=address)",
                  op.getLoc());
      return failure();
    }
    // Structs are scalarized by a pass (sea-scalarize-structs).
    if (isa<StructCreateOp, StructExtractOp, StructInsertOp>(op) ||
        llvm::any_of(op.getResultTypes(),
                     [](Type t) { return isa<StructType>(t); })) {
      diag::error("vc.struct",
                  op.getName().getStringRef() +
                      " works on structs: the VC encodes their fields (run "
                      "sea-scalarize-structs, or sea-vc --lower)",
                  op.getLoc());
      return failure();
    }
    // Intrinsics are expanded by a pass (sea-expand-intrinsics), not here;
    // mul overflow only if the solver lacks it.
    bool nativeMul = nativeMulOverflow && isa<UMulOOp, SMulOOp>(op);
    if (!nativeMul && isa<UMinOp, UMaxOp, SMinOp, SMaxOp, AbsOp, BSwapOp,
                          CtPopOp, FShlOp, FShrOp, UAddOOp, SAddOOp, USubOOp,
                          SSubOOp, UMulOOp, SMulOOp, SDivOOp, NegOOp>(op)) {
      diag::error("vc.intrinsic",
                  op.getName().getStringRef() +
                      " is an intrinsic the VC does not encode for this "
                      "solver (run sea-expand-intrinsics, or sea-vc --lower)",
                  op.getLoc());
      return failure();
    }
    if (auto fill = dyn_cast<MemFillOp>(op)) {
      // with SeaM, a fill of a byte memory is one term (MemFill.md, "SeaM");
      // every other fill is expanded by sea-expand-mem-fill first
      if (seamMode && fill.getMem().getType().isByteCells()) {
        execFillTerm(fill, ctx);
        continue;
      }
      diag::error("vc.mem-fill",
                  seamMode
                      ? "sea.mem.fill of a memory that is not a byte memory "
                        "(word layout, keyed): expand it into stores first "
                        "(sea-expand-mem-fill; sea-vc --lower does)"
                      : "sea.mem.fill is not encoded by the VC: expand it "
                        "into stores first (sea-expand-mem-fill; sea-vc "
                        "--lower does)",
                  op.getLoc());
      return failure();
    }
    if (isa<MemSetOp, MemMoveOp, MemHavocOp>(op)) {
      if (failed(execRangeOp(op, ctx)))
        return failure();
      continue;
    }
    if (auto set = dyn_cast<BoxSetOp>(op)) {
      if (failed(execBoxSet(set, ctx)))
        return failure();
      continue;
    }

    // a sea.call of a sea.uf declaration: an uninterpreted function of its
    // argument bits, always (UninterpretedFunctions.md, section 7); any
    // other call is inlined before (VCGen refuses one, vc.call-uninlined)
    if (isa<CallOp>(op))
      if (Expr decl = ufDecl(&op)) {
        SmallVector<Expr> args;
        for (unsigned i = 0; i < op.getNumOperands(); ++i)
          args.push_back(in(i));
        ++numUfCalls;
        ufCallNames.insert(ufNameOf(&op));
        ctx.write(mkSymbReg(op.getResult(0)), bind::fapp(decl, args));
        continue;
      }
    // sea.fp.exp: an uninterpreted function of its argument bits under
    // --fp-exp=uf (UninterpretedFunctions.md, section 5); else sea-run only
    // (FloatingPoint.md, D24): sea-vc refuses it before encoding, this is
    // the backstop of the other callers
    if (fpExpUfMode && isa<FpExpOp>(op) && !fpUlpOf(&op)) {
      Expr decl = fpExpDecl(op.getResult(0).getType());
      Expr app = bind::fapp(decl, in(0));
      ++numFpOps;
      ctx.write(mkSymbReg(op.getResult(0)), app);
      continue;
    }
    if (isa<FpLogOp, FpRsqrtOp>(op) || fpUlpOf(&op)) {
      diag::error("vc.fp-op-unsupported",
                  op.getName().getStringRef().str() +
                      (fpUlpOf(&op) ? " with a declared bound (ulp)" : "") +
                      " is computed by sea-run only; the VC does not encode "
                      "it (docs/design/FpMath.md)",
                  op.getLoc());
      return failure();
    }
    if (isa<FpExpOp>(op)) {
      diag::error("vc.fp-op-unsupported",
                  "sea.fp.exp is computed by sea-run only; the VC does not "
                  "encode it (docs/design/FloatingPoint.md, D24)",
                  op.getLoc());
      return failure();
    }
    Expr val = intOpTerm(op, in);
    if (!val)
      val = fpOpTerm(op, in);
    if (!val)
      val =
          llvm::TypeSwitch<Operation *, Expr>(&op)
              .Case([&](PtrIndexOp p) { return ptrIndexTerm(p, ctx); })
              // Addresses are bit-vectors in the VC.
              .Case([&](AddrAddOp) { return addrAdd(in(0), in(1)); })
              .Case([&](AddrDiffOp) {
                // a PTR_DIFF (SeaM: its diff.* rules), else the bvsub
                return ptrSorted() ? mk<PTR_DIFF>(in(0), in(1))
                                   : mk<BSUB>(in(0), in(1));
              })
              .Case([&](AddrCmpOp c) {
                // an ordered compare observes the addresses (ADDR, S1.6);
                // eq / ne compare pointers (PTR_EQ, PtrSort.md D6)
                ICmpPredicate pr = c.getPredicate();
                bool ordered =
                    pr != ICmpPredicate::eq && pr != ICmpPredicate::ne;
                if (ptrSorted() && ordered)
                  return fromBool(mkICmp(pr, mk<ADDR>(in(0)), mk<ADDR>(in(1))));
                // eq / ne: pointer equality (PTR_EQ, S2d), erased to EQ
                if (ptrSorted())
                  return fromBool(pr == ICmpPredicate::eq
                                      ? mk<PTR_EQ>(in(0), in(1))
                                      : mk<NEG>(mk<PTR_EQ>(in(0), in(1))));
                return fromBool(mkICmp(pr, in(0), in(1)));
              })
              // a shadow key (docs/design/ShadowMemories.md): the base's
              // address (an observation, ADDR: no escape) above the offset
              .Case([&](ShadowKeyOp) {
                Expr a = ptrSorted() ? mk<ADDR>(in(0)) : in(0);
                return bv::concat(a, in(1));
              })
              .Case([&](AddrToIntOp) {
                // an escape (PTR_TO_INT, S1.6c)
                return ptrSorted() ? mk<PTR_TO_INT>(in(0)) : in(0);
              })
              .Case([&](AddrFromIntOp) {
                // provenance lost (PTR_FROM_INT, S1.6d; D17: no
                // reprovenance); address mode only (checked above)
                if (!ptrSorted())
                  return in(0);
                ++numPtrFromInt;
                return Expr(mk<PTR_FROM_INT>(in(0)));
              })
              // a pointer's own bits, split / reassembled (PtrSort.md D2)
              .Case([&](AddrToBitsOp) {
                return ptrSorted() ? mk<PTR_TO_BITS>(in(0)) : in(0);
              })
              .Case([&](AddrFromBitsOp fb) {
                if (!ptrSorted())
                  return in(0);
                if (companionNeeded.value_or(false))
                  if (Expr r = companionLoad(fb, in(0), ctx))
                    return r;
                return Expr(mk<PTR_FROM_BITS>(in(0)));
              })
              .Case([&](LoadOp) {
                Expr r = memLoad(in(0), in(1), unitsOf(op), ctx);
                // a cell holds bits: a loaded address is a pointer built
                // from them (PTR_FROM_BITS; S2e, as the wide path, S1.6b)
                if (r && ptrSorted() &&
                    isa<AddrType>(op.getResult(0).getType()))
                  r = mk<PTR_FROM_BITS>(r);
                return r;
              })
              .Case([&](StoreOp) {
                Expr v = in(2);
                if (ptrSorted() && isa<AddrType>(op.getOperand(2).getType()))
                  v = mk<PTR_TO_BITS>(v); // a stored address: its bits
                return memStore(in(0), in(1), v, unitsOf(op), ctx);
              })
              .Default([](Operation *) { return Expr(); });
    if (!val) {
      diag::error("vc.unsupported-op",
                  op.getName().getStringRef() +
                      " is an op the VC does not encode",
                  op.getLoc());
      return failure();
    }
    // Ops are total, so definitions need no path condition.
    ctx.write(mkSymbReg(op.getResult(0)), val);
  }
  runDefHook();
  settleKeyed(ctx);
  return success();
}

void SeaOpSem::noteOrigins(Operation &op, OpSemContext &ctx) {
  const bool load = isa<LoadOp>(op);
  if (!load &&
      !isa<MulOp, UDivOp, SDivOp, URemOp, SRemOp, UMulOOp, SMulOOp, PtrIndexOp>(
          op))
    return;
  if (load) {
    // the read structure of the result: ite branches, concat parts, extract
    // and PTR_FROM_BITS down to the selects; any other operator ends the
    // walk (a value the load forwards from a store is another op's term).
    // A forwarded value that is itself a bare select (a load's result stored
    // and loaded again) still gets this load's location too.
    llvm::DenseSet<const ENode *> seen;
    std::vector<ENode *> stack;
    if (Expr e = lookup(op.getResult(0), ctx))
      stack.push_back(e.get());
    while (!stack.empty()) {
      ENode *n = stack.back();
      stack.pop_back();
      if (!seen.insert(n).second)
        continue;
      if (isOpX<SELECT>(n)) {
        origins->add(Expr(n), op.getLoc());
      } else if (isOpX<ITE>(n)) {
        stack.push_back(n->arg(1));
        stack.push_back(n->arg(2));
      } else if (isOpX<BCONCAT>(n)) {
        for (size_t i = 0; i < n->arity(); ++i)
          stack.push_back(n->arg(i));
      } else if (isOpX<BEXTRACT>(n)) {
        stack.push_back(n->arg(2));
      } else if (isOpX<PTR_FROM_BITS>(n)) {
        stack.push_back(n->arg(0));
      }
    }
    return;
  }
  // the walk stops at the operands' values (made by other ops) and at the
  // memory of a select / store (earlier memory versions)
  llvm::DenseSet<const ENode *> stops, seen;
  for (Value v : op.getOperands())
    if (Expr e = lookup(v, ctx))
      stops.insert(e.get());
  std::vector<ENode *> stack;
  for (Value r : op.getResults())
    if (Expr e = lookup(r, ctx))
      stack.push_back(e.get());
  while (!stack.empty()) {
    ENode *n = stack.back();
    stack.pop_back();
    if (stops.count(n) || !seen.insert(n).second)
      continue;
    if (isArith(n))
      origins->add(Expr(n), op.getLoc());
    // a node an earlier op walked: its kids are that op's
    if (!originWalked.insert(n).second)
      continue;
    for (size_t i = 0; i < n->arity(); ++i) {
      if (i == 0 && (isOpX<SELECT>(n) || isOpX<STORE>(n)))
        continue;
      stack.push_back(n->arg(i));
    }
  }
}

/// The mirror check of the companion exemption: a keyed access is exempt
/// only if a program access of this block of the same kind has the same
/// address term (a range: the same (d, n), in the same role: a written
/// range by a written one, a memmove's source by a source). The proof rests
/// on that: the data access's A-INB condition, under the same path
/// condition, implies the 1-unit facts the rules on the companion memory
/// use, and a pair of companion accesses the rules separate by A-SEP
/// mirrors a pair of data accesses A-SEP covers. A-SEP exempts a read and a
/// read, so a keyed store needs a data store (a keyed store mirrored by a
/// data load would be separated with no data write to back it). The
/// lowering (sea-lower-fat-pointers) emits mirrors of the data op's kind.
/// An unmirrored one is a program access after all (its own 1-unit
/// condition, counted), with a warning (vc.seam-companion-unmirrored).
void SeaOpSem::settleKeyed(OpSemContext &ctx) {
  auto fallback = [&](Expr inb, Location loc) {
    ++seamRw->stats().rules["companion.unmirrored"];
    diag::warn("vc.seam-companion-unmirrored",
               "a keyed access that no data access of its kind mirrors at "
               "the same address in its block (a fat-pointer companion "
               "always has one): counted as a program access under A-INB; for "
               "metadata, start the memory as a shadow memory: "
               "`sea.mem.nondet ... shadow` for arbitrary cells, "
               "`sea.mem.const %c shadow` for constant ones "
               "(reference/dialect.md, sea.mem.nondet, sea.mem.const)",
               loc);
    ++inbAccesses;
    if (!isOpX<TRUE>(inb))
      inbSeen.insert(mk<AND>(ctx.getPathCond(), boolop::lneg(inb)));
  };
  for (const auto &[p, write, loc] : pendingKeyed)
    if (!(write ? blockStoreAddrs : blockLoadAddrs).count(p)) {
      bool violated = false;
      fallback(seamRw->rules().inBounds(p, 1, violated), loc);
      if (violated) {
        const auto &pe = p;
        noteInbViolation(
            loc, "companion", write, seamRw->rules().outOfObjectSpans(p, 1),
            [&] { return seamRw->rules().explainViolation(pe, 1, false); });
      }
    }
  for (const auto &[dv, nv, write, loc] : pendingKeyedRanges)
    if (!(write ? blockWriteRanges : blockReadRanges).count({dv, nv})) {
      bool violated = false;
      Expr d = seamRw->rewrite(lookup(dv, ctx)),
           n = seamRw->rewrite(lookup(nv, ctx));
      fallback(seamRw->rules().rangeInBounds(d, n, violated), loc);
      if (violated)
        noteInbViolation(
            loc, "companion", write, seamRw->rules().outOfObjectSpans(d, 0, n),
            [&] { return seamRw->rules().explainViolation(d, 0, true, n); });
    }
  pendingKeyed.clear();
  pendingKeyedRanges.clear();
}

/// sea.ptr.index. The lowering's arithmetic (sea-lower-ptr-index, then the
/// encoding of sext / mul / add / addr.add): base + (((sext(x_1) * s_1 +
/// sext(x_2) * s_2) + ...) + c), the constant only when nonzero, base + c with
/// no index. Without SeaM that is the term. With SeaM it is a PTR_INDEX node
/// (ExprOpPtr.hh) over the sign-extended indices, K = 0, the operator from
/// the flags: inbounds / nusw -> PTR_INDEX_NUSW, else nuw -> PTR_INDEX_NUW
/// (both flags: NUSW; [OPEN] an operator with both promises), else
/// PTR_INDEX. Strides and c: signed for NUSW, unsigned n-bit for NUW, mod
/// 2^n for PTR_INDEX. The rules and the boundary read a node through its flat
/// form (SeaMRules.hh), so the VC is the lowered program's.
Expr SeaOpSem::ptrIndexTerm(PtrIndexOp p, OpSemContext &ctx) {
  unsigned n = bitWidthOf(p.getBase().getType());
  Expr base = lookup(p.getBase(), ctx);
  auto cst = [&](int64_t v) {
    APInt a(64, uint64_t(v), /*isSigned=*/true);
    return bvnum(n < 64 ? a.trunc(n) : a);
  };
  std::vector<std::pair<Expr, mpz_class>> idx;
  Expr off;
  bool nusw = p.getInbounds() || p.getNusw(), nuw = p.getNuw();
  auto value = [&](int64_t v) -> mpz_class {
    APInt a(64, uint64_t(v), /*isSigned=*/true);
    if (n < 64)
      a = a.trunc(n);
    mpz_class u = expr::op::bv::toMpz(bvnum(a)); // unsigned, < 2^n
    if (nusw && a.isNegative()) {
      mpz_class m;
      mpz_ui_pow_ui(m.get_mpz_t(), 2, n);
      u = u - m;
    }
    return u;
  };
  for (auto [k, iv] : llvm::enumerate(p.getIndices())) {
    Expr x = lookup(iv, ctx);
    if (bitWidthOf(iv.getType()) < n)
      x = bv::sext(x, n);
    Expr t = mk<BMUL>(x, cst(p.getStrides()[k]));
    off = off ? Expr(mk<BADD>(off, t)) : t;
    idx.push_back({x, value(p.getStrides()[k])});
  }
  if (!off)
    off = cst(p.getOffset());
  else if (p.getOffset() != 0)
    off = mk<BADD>(off, cst(p.getOffset()));
  Expr arith = mk<BADD>(base, off);
  if (!ptrSorted())
    return arith;
  // kept alive with the rewriter (its sum order is by id); without it the
  // boundary builds the same term from the node (ExprOpPtr.hh arith)
  if (seamRw)
    ptrIndexArith.push_back(arith);
  op::PtrOpKind kind = nusw  ? op::PtrOpKind::PTR_INDEX_NUSW
                       : nuw ? op::PtrOpKind::PTR_INDEX_NUW
                             : op::PtrOpKind::PTR_INDEX;
  return op::ptr::ptrIndex(kind, base, idx, value(p.getOffset()),
                           mpz_class(0L));
}

/// addr.add. With the stride rule's K writers (op::ptr::addressPlus, sea-vc
/// --ack-stride), a numeral added to a promised PTR_INDEX node (or an ite of
/// them) is that node with K + k, k signed (sea-split-wide-access makes the
/// bytes of a wide access so; PtrIndex.md 0b). Else bvadd.
Expr SeaOpSem::addrAdd(Expr a, Expr o) {
  // PtrSort rev 5, S1.1: with SeaM every pointer addition is a node, the
  // only pointer-arithmetic constructor (PtrIndex.md rev 6, section 0)
  return ptrSorted() ? op::ptr::addressPlus(a, o) : Expr(mk<BADD>(a, o));
}

/// memset's value (one unit) as a cell of \p memTy: the unit repeated
/// (word layouts: k copies; keyed: the cell's width in units).
Expr SeaOpSem::cellOfUnit(Expr unit, MemType memTy) {
  Expr v = unit;
  for (unsigned i = 1; i < memTy.getUnitCopies(); ++i)
    v = bv::concat(unit, v);
  return v;
}

/// Lengths up to this many cells are expanded into store chains; above it
/// the encoding refuses (the formula would be huge). Shared with
/// sea-expand-box-set.
static constexpr uint64_t kMaxExpandedCells = kVCMaxExpandedCells;
/// Above this many cells, expansion works but warns (large formulas).
static constexpr uint64_t kWarnExpandedCells = kVCWarnExpandedCells;

/// A-INB for the range [d, d + n) of a memory operation (with SeaM): the
/// range is an access (counted, its condition recorded as for a load or a
/// store); a numeral length that does not fit its object is a definite
/// violation. n = 0 is no access.
/// Is the current op's memory keyed (metadata: fat-pointer companions, a
/// cell per address, no objects)? Such an access is not a program access:
/// it states no A-INB condition and is not counted. The rules on its memory
/// may still separate addresses by object (premise A-INB): the facts are
/// the program's, stated by the data access at the same address, which
/// sea-lower-fat-pointers emits next to every companion access.
bool SeaOpSem::keyedAccess() const {
  return curOp && curOp->getNumOperands() &&
         isa<MemType>(curOp->getOperand(0).getType()) &&
         cast<MemType>(curOp->getOperand(0).getType()).isKeyed();
}

void SeaOpSem::accessRange(Expr mem, Expr d, Expr n, bool write,
                           OpSemContext &ctx) {
  // a shadow range (docs/design/ShadowMemories.md) is not a program access,
  // as a shadow load or store (accessAddr): no A-INB condition, not counted
  Value memV = curOp ? curOp->getOperand(0) : Value();
  if (auto mv = dyn_cast_if_present<MemMoveOp>(curOp); mv && !write)
    memV = mv.getSrc();
  if (shadowAccess(mem, memV)) {
    ++seamRw->stats().rules["shadow.access"];
    return;
  }
  // a companion range (memset / memmove of a keyed memory) mirrors the data
  // range op, which states the condition
  if (keyedAccess()) {
    ++seamRw->stats().rules["companion.access"];
    return; // its mirror is checked on the op's operands (execRangeOp)
  }
  // the range's A-INB condition is stated below: a cross-object decision
  // against it names a recorded access (Rules::checkInbPremise; the units:
  // a numeral length, else its first cell; a numeral 0 accesses nothing)
  uint64_t units = 1;
  unsigned nw;
  if (op::bv::isBvNum(n, nw)) {
    mpz_class nv = op::bv::toMpz(n);
    units = mpz_fits_ulong_p(nv.get_mpz_t()) ? nv.get_ui() : ~uint64_t(0);
  }
  if (units)
    seamRw->rules().noteInbAccess(d, units);
  ++inbAccesses;
  bool violated = false;
  Expr inb = seamRw->rules().rangeInBounds(d, n, violated);
  if (violated)
    noteInbViolation(curOp->getLoc(), curOp->getName().stripDialect(), write,
                     seamRw->rules().outOfObjectSpans(d, 0, n), [&] {
                       return seamRw->rules().explainViolation(d, 0, true, n);
                     });
  else if (isOpX<ITE>(d))
    noteMixedAccess(d, 0, n, write);
  if (!isOpX<TRUE>(inb))
    inbSeen.insert(mk<AND>(ctx.getPathCond(), boolop::lneg(inb)));
}

/// Memory-operation terms (docs/design/SeaM-memops.md): with SeaM, a memset /
/// memmove / memhavoc of a byte (index-unit) memory is one term, mset / mcopy /
/// mhavoc (MemOps.hh), whatever its length: no cells, no bound. The rules
/// decide a read over it once (SeaMRules.hh rowMemOp); the boundary translates
/// what is left by the read equations.
void SeaOpSem::execRangeTerm(Operation &op, Value lenV, OpSemContext &ctx) {
  auto in = [&](unsigned i) { return lookup(op.getOperand(i), ctx); };
  seamRw->noteMemOps();
  trailAccess("addr", 0);
  Expr n = seamRw->rewrite(lookup(lenV, ctx));
  Expr mem = in(0);
  Expr dst = seamRw->rewrite(in(1));
  accessRange(mem, dst, n, /*write=*/true, ctx);
  Expr res;
  if (isa<MemSetOp>(op)) {
    res = op::array::memSet(
        mem, dst, n,
        cellOfUnit(in(2), cast<MemType>(op.getOperand(0).getType())));
  } else if (isa<MemMoveOp>(op)) {
    // the source as it was before the op: its own memory version
    Expr from = seamRw->rewrite(in(3));
    accessRange(in(2), from, n, /*write=*/false, ctx);
    res = op::array::memCopy(mem, in(2), dst, from, n);
  } else {
    auto mh = cast<MemHavocOp>(op);
    auto memTy = cast<MemType>(op.getOperand(0).getType());
    Expr h = bind::mkConst(
        mkTerm<std::string>(nondetName(mh), ef),
        sort::arrayTy(memIndexSort(memTy, ptrSorted(), ef),
                      bv::bvsort(memTy.getCell().getWidth(), ef)));
    havocs[&op] = h;
    res = op::array::memHavoc(mem, h, dst, n);
  }
  // the term's own rules (addr.prune-size0 over its ranges); the A-INB of the
  // ranges was recorded above, from the unpruned addresses
  trailAccess("range", 1);
  res = seamRw->rewrite(res);
  ctx.write(mkSymbReg(op.getResult(0)), res);
}

/// With SeaM, a sea.mem.fill of a byte memory is one term, mfill (MemOps.hh;
/// docs/design/MemFill.md, "SeaM"): its destination range [d, d + n) is an
/// access (A-INB, as a memset's), n the number of bytes (< 2^w: the op
/// verifier). The rules decide a read over it (SeaMRules.hh rowFill); the
/// boundary translates what is left by its read equation (MemOps.hh).
void SeaOpSem::execFillTerm(MemFillOp op, OpSemContext &ctx) {
  auto data = op.getData();
  std::vector<uint8_t> bytes;
  bytes.reserve(data.getNumElements());
  for (const llvm::APInt &v : data.getValues<llvm::APInt>())
    bytes.push_back(uint8_t(v.getZExtValue()));
  seamRw->noteMemOps();
  trailAccess("addr", 0);
  Expr mem = lookup(op.getMem(), ctx);
  Expr dst = seamRw->rewrite(lookup(op.getAddr(), ctx));
  unsigned w = bitWidthOf(op.getAddr().getType());
  Expr n = bvnum(llvm::APInt(w, bytes.size()));
  accessRange(mem, dst, n, /*write=*/true, ctx);
  Expr res = op::array::memFill(mem, dst, n, op::array::fillData(bytes, ef));
  // the term's own rules (mem.fill-replicate, addr.prune-size0 over its
  // range)
  trailAccess("range", 1);
  res = seamRw->rewrite(res);
  ctx.write(mkSymbReg(op.getResult()), res);
}

/// docs/design/BoxSet.md: with k = i - d (w bits) and a = log2(stride),
///   lambda i. ite(aligned(k) and idx <u n, body[t := idx], M(i))
/// with idx = k >>u a and aligned(k) = (k[a-1:0] = 0), true for a = 0 (no
/// zero-width extract); idx is compared with the i64 count n in
/// max(w, 64) bits and is the body's i64 index (zero-extended; w > 64:
/// truncated, exact below n). utils/derive-box-set.py derives it.
LogicalResult SeaOpSem::execBoxSet(BoxSetOp op, OpSemContext &ctx) {
  if (!lambdaMode && !seamMode) {
    diag::error("vc.box-set",
                "sea.box.set reaches the VC only under --mem=lambda or "
                "--seam; the lowering expands a constant count into stores "
                "(sea-expand-box-set, sea-vc --lower)",
                op.getLoc());
    return failure();
  }
  MemType mt = op.getMem().getType();
  const unsigned w = mt.getIndexWidth(), a = op.getStrideLog2();
  Expr mem = lookup(op.getMem(), ctx), d = lookup(op.getAddr(), ctx),
       n = lookup(op.getCount(), ctx);
  // the body over the index term `t`, once per encoding; outer values by
  // their terms
  Block &body = op.getBodyBlock();
  for (Operation &bop : body.without_terminator()) {
    if (isa<UMulOOp, SMulOOp>(bop) && !nativeMulOverflow) {
      diag::error("vc.intrinsic",
                  bop.getName().getStringRef() +
                      " in a sea.box.set body is an intrinsic the VC does not "
                      "encode for this solver (run sea-expand-intrinsics, or "
                      "sea-vc --lower)",
                  bop.getLoc());
      return failure();
    }
  }
  bool ok = true;
  auto bodyAt = [&](Expr t) -> Expr {
    llvm::DenseMap<Value, Expr> local;
    local[op.getIndexArg()] = t;
    auto term = [&](Value v) {
      auto it = local.find(v);
      return it != local.end() ? it->second : lookup(v, ctx);
    };
    for (Operation &bop : body.without_terminator()) {
      Expr r =
          intOpTerm(bop, [&](unsigned i) { return term(bop.getOperand(i)); });
      if (!r) {
        diag::error("vc.unsupported-op",
                    bop.getName().getStringRef() +
                        " in a sea.box.set body is an op the VC does not "
                        "encode",
                    bop.getLoc());
        ok = false;
        return Expr();
      }
      local[bop.getResult(0)] = r;
    }
    return term(op.getYielded());
  };
  if (!lambdaMode)
    return execGenTerm(op, mem, d, n, bodyAt, ctx);
  const unsigned m = std::max(w, 64u);
  Expr res = mkLambda(curIndexSort(op, ef), [&](Expr i) {
    Expr k = mk<BSUB>(i, d);
    Expr idx = a ? mk<BLSHR>(k, bvnum(llvm::APInt(w, a))) : k;
    Expr in =
        mk<BULT>(w < m ? bv::zext(idx, m) : idx, m > 64 ? bv::zext(n, m) : n);
    if (a)
      in = mk<AND>(
          mk<EQ>(bv::extract(a - 1, 0, k), bvnum(llvm::APInt::getZero(a))), in);
    Expr t = w < 64   ? bv::zext(idx, 64)
             : w > 64 ? bv::extract(63, 0, idx)
                      : idx;
    Expr v = bodyAt(t);
    if (!v)
      return bind::fapp(mem, i); // an error was reported (ok = false)
    return mk<ITE>(in, v, bind::fapp(mem, i));
  });
  if (!ok)
    return failure();
  ctx.write(mkSymbReg(op.getResult()), res);
  return success();
}

/// With SeaM, a sea.box.set is one term, mgen(M, d, n, a, tv, body)
/// (MemOps.hh; docs/design/BoxSet.md, "SeaM"): the body encoded once over
/// tv, a 64-bit constant of the op's own (`mgen.t.<result>`), free in the
/// body only. sea-expand-box-set (keep-seam) keeps the sets of a shadow
/// memory (address, key or pointer index; a pointer index over pair keys,
/// sea-lower-shadow) and of an exact data memory with an index of at
/// least 64 bits; a data memory's run is a range access of n units
/// from d (A-INB, as a memset's; stride 1: the verifier). The rules decide
/// a read over it (SeaMRules.hh rowGen); the boundary translates what is
/// left by its read equation.
LogicalResult SeaOpSem::execGenTerm(BoxSetOp op, Expr mem, Expr d, Expr n,
                                    const std::function<Expr(Expr)> &bodyAt,
                                    OpSemContext &ctx) {
  MemType mt = op.getMem().getType();
  const unsigned w = mt.getIndexWidth(), a = op.getStrideLog2();
  Expr tv = bind::mkConst(
      mkTerm<std::string>("mgen.t." + names.name(op.getResult()).str(), ef),
      bv::bvsort(64, ef));
  Expr body = bodyAt(tv);
  if (!body)
    return failure();
  seamRw->noteMemOps();
  trailAccess("addr", 0);
  Expr dst = seamRw->rewrite(d);
  Expr cnt = seamRw->rewrite(n);
  // a key-indexed data memory: no A-INB range either. Its cells are pair
  // keys, apart by base (LAYOUT), and a run that may carry into the next
  // base was refused (shadow.key-step), so the run stays in its key's
  // block: nothing to assume (docs/design/BoxSet.md, "SeaM")
  const bool keyIndex = isa<KeyType>(mt.getIndex());
  if (!shadowAccess(mem, op.getMem()) && !keyIndex) {
    if (mt.isKeyed() || a != 0 || w < 64) {
      diag::error("vc.box-set",
                  "sea.box.set of a data memory reaches the SeaM encoding "
                  "only for the exact layout, stride 1, an index of at least "
                  "64 bits (sea-expand-box-set keep-seam expands or refuses "
                  "the others)",
                  op.getLoc());
      return failure();
    }
    accessRange(mem, dst, w == 64 ? cnt : bv::zext(cnt, w), /*write=*/true,
                ctx);
  } else if (!keyIndex) {
    ++seamRw->stats().rules["shadow.access"];
  }
  Expr res = op::array::memGen(mem, dst, cnt, a, tv, body);
  // the term's own rules (mem.gen-const)
  trailAccess("range", 1);
  res = seamRw->rewrite(res);
  ctx.write(mkSymbReg(op.getResult()), res);
  return success();
}

LogicalResult SeaOpSem::execRangeOp(Operation &op, OpSemContext &ctx) {
  Value lenV = llvm::TypeSwitch<Operation *, Value>(&op)
                   .Case([](MemSetOp o) { return o.getLen(); })
                   .Case([](MemMoveOp o) { return o.getLen(); })
                   .Case([](MemHavocOp o) { return o.getLen(); });
  // the mirror check of companion ranges (settleKeyed), on the operands;
  // not for a shadow memory, whose ranges are no program accesses: neither
  // companions to mirror nor mirrors of one (docs/design/ShadowMemories.md)
  if (seamMode &&
      !shadowAccess(lookup(op.getOperand(0), ctx), op.getOperand(0))) {
    // (address, written): the destination is written, a memmove's source
    // read
    SmallVector<std::pair<Value, bool>, 2> addrs{{op.getOperand(1), true}};
    if (auto mv = dyn_cast<MemMoveOp>(op))
      addrs.push_back({mv.getSrcAddr(), false});
    if (auto mh = dyn_cast<MemHavocOp>(op))
      addrs = {{mh.getAddr(), true}};
    for (auto [a, write] : addrs) {
      if (keyedAccess())
        pendingKeyedRanges.push_back({a, lenV, write, op.getLoc()});
      else
        (write ? blockWriteRanges : blockReadRanges).insert({a, lenV});
    }
  }
  if (lambdaMode) {
    // docs/design/Lambda.md: lambda i. ite((i - d) <u n, <hit>, M(i)), the
    // circular membership of SeaM-memops.md; any length, symbolic too.
    // A word memory (sea-widen-memory: aligned k-byte cells keyed by their
    // first byte) has k-aligned addresses and a constant length that is a
    // multiple of k (the pass's contract), so the same membership over cell
    // addresses is exact; memset's byte is repeated per word.
    auto in = [&](unsigned i) { return lookup(op.getOperand(i), ctx); };
    Expr mem = in(0), d = in(1), n = lookup(lenV, ctx);
    Expr idx = curIndexSort(&op, ef);
    Expr res;
    if (isa<MemSetOp>(op)) {
      Expr v = cellOfUnit(in(2), cast<MemType>(op.getOperand(0).getType()));
      res = mkLambda(idx, [&](Expr i) {
        return mk<ITE>(mk<BULT>(mk<BSUB>(i, d), n), v, bind::fapp(mem, i));
      });
    } else if (isa<MemMoveOp>(op)) {
      // operands: memory, destination, source memory, source address
      Expr src = in(2), s = in(3);
      res = mkLambda(idx, [&](Expr i) {
        Expr k = mk<BSUB>(i, d);
        return mk<ITE>(mk<BULT>(k, n), bind::fapp(src, mk<BADD>(s, k)),
                       bind::fapp(mem, i));
      });
    } else {
      auto mh = cast<MemHavocOp>(op);
      auto memTy = cast<MemType>(op.getOperand(0).getType());
      Expr h = bind::mkConst(
          mkTerm<std::string>(nondetName(mh), ef),
          sort::arrayTy(memIndexSort(memTy, ptrSorted(), ef),
                        bv::bvsort(memTy.getCell().getWidth(), ef)));
      havocs[&op] = h;
      res = mkLambda(idx, [&](Expr i) {
        return mk<ITE>(mk<BULT>(mk<BSUB>(i, d), n), op::array::select(h, i),
                       bind::fapp(mem, i));
      });
    }
    ctx.write(mkSymbReg(op.getResult(0)), res);
    return success();
  }
  if (seamMode && unitsOf(op) == 1) {
    execRangeTerm(op, lenV, ctx);
    return success();
  }
  auto lenOp = lenV.getDefiningOp<ConstOp>();
  std::optional<llvm::APInt> lenNum;
  if (lenOp) {
    lenNum = cast<IntegerAttr>(lenOp.getValue()).getValue();
  } else if (seamMode) {
    // --seam does not run sea-expand-memset, which folds lengths computed
    // from constants: a numeral after normalization is a constant length
    trailAccess("addr", 0);
    Expr n = seamRw->rewrite(lookup(lenV, ctx));
    unsigned nw;
    if (bv::isBvNum(n, nw))
      lenNum = toAPInt(nw, seam::Rules::numVal(n));
  }
  if (!lenNum) {
    diag::error("vc.mem-op-symbolic-length",
                op.getName().getStringRef() +
                    " with a symbolic length: the array encoding cannot "
                    "express it (needs an expansion pass or the lambda "
                    "encoding)",
                op.getLoc());
    return failure();
  }
  llvm::APInt len = *lenNum;
  // Lengths are in index units; a word layout has k-unit cells, keyed by
  // their first byte (the array encoding is the same for aligned and
  // unaligned words: alignment is proved by the pass that chose the layout,
  // or assumed, for unaligned).
  auto memTy = cast<MemType>(op.getOperand(0).getType());
  uint64_t units = memTy.getCellUnits();
  if (len.urem(units) != 0) {
    diag::error("vc.mem-op-partial-word",
                op.getName().getStringRef() + " of " +
                    llvm::toString(len, 10, false) + " bytes is not whole " +
                    llvm::Twine(units) + "-byte cells",
                op.getLoc());
    return failure();
  }
  len = len.udiv(units);
  if (len.ugt(kMaxExpandedCells)) {
    diag::error("vc.mem-op-too-long",
                op.getName().getStringRef() + " of " +
                    llvm::toString(len, 10, false) +
                    " cells is too long to expand into stores (limit " +
                    llvm::Twine(kMaxExpandedCells) + ")",
                op.getLoc());
    return failure();
  }
  uint64_t n = len.getZExtValue();
  if (n > kWarnExpandedCells)
    diag::warn("vc.mem-op-expanded-large",
               op.getName().getStringRef() + " of " + llvm::Twine(n) +
                   " cells expanded into " + llvm::Twine(n) + " stores",
               op.getLoc());

  auto in = [&](unsigned i) { return lookup(op.getOperand(i), ctx); };
  unsigned w = len.getBitWidth();
  auto at = [&](Expr base, uint64_t k) {
    k *= units;
    return k == 0 ? base : addrAdd(base, numeral(llvm::APInt(w, k)));
  };

  Expr mem = in(0), dst = in(1);
  if (auto ms = dyn_cast<MemSetOp>(op)) {
    // the value is one byte (one unit); a word or keyed cell is copies of it
    Expr v = cellOfUnit(in(2), memTy);
    for (uint64_t k = 0; k < n; ++k)
      mem = memStore(mem, at(dst, k), v, units, ctx);
  } else if (isa<MemMoveOp>(op)) {
    // Reads come from the source version as it was before the op.
    Expr src = in(2), from = in(3);
    for (uint64_t k = 0; k < n; ++k)
      mem = memStore(mem, at(dst, k), memLoad(src, at(from, k), units, ctx),
                     units, ctx);
  } else {
    auto mh = cast<MemHavocOp>(op);
    Expr h = bind::mkConst(
        mkTerm<std::string>(nondetName(mh), ef),
        sort::arrayTy(memIndexSort(memTy, ptrSorted(), ef),
                      bv::bvsort(memTy.getCell().getWidth(), ef)));
    havocs[&op] = h;
    for (uint64_t k = 0; k < n; ++k)
      mem = memStore(mem, at(dst, k), memLoad(h, at(dst, k), units, ctx), units,
                     ctx);
  }
  ctx.write(mkSymbReg(op.getResult(0)), mem);
  return success();
}

void SeaOpSem::execBr(Block &src, Block &dst, OpSemContext &ctx) {
  Operation *term = src.getTerminator();
  if (auto cbr = dyn_cast<CondBrOp>(term)) {
    // The form check guarantees distinct targets.
    Expr c = toBool(lookup(cbr.getCondition(), ctx));
    ctx.addScopedSide(cbr.getTrueDest() == &dst ? c : boolop::lneg(c));
  }
  // sea.br: the edge has no condition.
}

SmallVector<Expr> SeaOpSem::execPhi(Block &dst, Block &src, OpSemContext &ctx) {
  auto br = cast<BranchOpInterface>(src.getTerminator());
  SmallVector<Expr> vals;
  for (unsigned i = 0, e = br->getNumSuccessors(); i < e; ++i) {
    if (br->getSuccessor(i) != &dst)
      continue;
    for (Value v : br.getSuccessorOperands(i).getForwardedOperands())
      vals.push_back(lookup(v, ctx));
    break;
  }
  return vals;
}

//===----------------------------------------------------------------------===//
// The pointer companion (PtrSort S6, rev 5 2.4; see OpSem.h ptrCompanion)
//===----------------------------------------------------------------------===//

Expr SeaOpSem::storedPointer(StoreOp st, OpSemContext &ctx) {
  Value v = st.getValue();
  if (isa<AddrType>(v.getType()))
    return lookup(v, ctx);
  // the offset-0 byte of a split pointer store (sea-split-wide-access:
  // extract(addr.to_bits(p), 0) at the store's address)
  if (auto ex = v.getDefiningOp<ExtractOp>())
    if (ex.getLow() == 0)
      if (auto tb = ex.getOperand().getDefiningOp<AddrToBitsOp>())
        return lookup(tb.getOperand(), ctx);
  return Expr();
}

Expr SeaOpSem::companionOf(Value mem, OpSemContext &ctx) {
  auto memTy = dyn_cast<MemType>(mem.getType());
  if (!memTy || !isa<AddrType>(memTy.getIndex()))
    return Expr();
  // the chain back to a value with a companion or a root, then forward
  // (iterative: VC memories are deep chains)
  SmallVector<Operation *> chain;
  Value v = mem;
  Expr c;
  while (true) {
    auto it = companions.find(v);
    if (it != companions.end()) {
      c = it->second;
      break;
    }
    Operation *def = v.getDefiningOp();
    if (def &&
        isa<StoreOp, MemSetOp, MemHavocOp, MemMoveOp, BoxSetOp, MemFillOp>(
            def)) {
      chain.push_back(def);
      v = def->getOperand(0);
      continue;
    }
    // a root: a memory constant, a block argument no join reached, an
    // unrecognized producer: fresh (any companion is exact, by the guard)
    Expr ps = op::ptr::ptrsort(memTy.getIndexWidth(), ef);
    c = bind::mkConst(mkTerm<std::string>("ptrc." + names.name(v).str() + "." +
                                              std::to_string(numCompanionFresh),
                                          ef),
                      sort::arrayTy(ps, ps));
    ++numCompanionFresh;
    companions[v] = c;
    break;
  }
  for (Operation *op : llvm::reverse(chain)) {
    if (auto st = dyn_cast<StoreOp>(op)) {
      if (Expr p = storedPointer(st, ctx)) {
        c = op::array::store(c, lookup(st.getAddr(), ctx), p);
        ++numCompanionStores;
      }
    } else if (auto mv = dyn_cast<MemMoveOp>(op)) {
      // operands: memory, destination, source memory, source address, length
      Expr src = companionOf(op->getOperand(2), ctx);
      if (src && seamMode && unitsOf(*op) == 1) {
        c = mknary<MEM_COPY>(ExprVector{c, src, lookup(op->getOperand(1), ctx),
                                        lookup(op->getOperand(3), ctx),
                                        lookup(mv.getLen(), ctx)});
        ++numCompanionCopies;
      }
    }
    // memset / memhavoc / box.set / mem.fill / an integer store: the
    // companion is kept (a stale cell fails the guard; box.set and mem.fill
    // write integers only, so their stride and a symbolic count need no
    // range here)
    companions[op->getResult(0)] = c;
  }
  return c;
}

LogicalResult SeaOpSem::joinCompanions(Block &dst, ArrayRef<Block *> preds,
                                       ArrayRef<Expr> edges, OpSemContext &ctx,
                                       JoinCases *cases) {
  if (!ptrCompanion() || !companionNeeded.value_or(false))
    return success();
  for (BlockArgument arg : dst.getArguments()) {
    if (!isa<MemType>(arg.getType()))
      continue;
    SmallVector<Expr> vals;
    for (Block *src : preds) {
      auto br = cast<BranchOpInterface>(src->getTerminator());
      for (unsigned i = 0, e = br->getNumSuccessors(); i < e; ++i) {
        if (br->getSuccessor(i) != &dst)
          continue;
        Value in = br.getSuccessorOperands(i)
                       .getForwardedOperands()[arg.getArgNumber()];
        vals.push_back(companionOf(in, ctx));
        break;
      }
    }
    if (vals.empty() || !vals.back())
      continue;
    if (cases) {
      // the same join as below, through a cases term (--vc-join-cases)
      std::string why;
      Expr val = cases->join(edges, vals, JoinKind::Companion, why);
      if (!val) {
        diag::error("vc.cases-join", "join of a pointer companion: " + why,
                    arg.getLoc());
        return failure();
      }
      companions[arg] = val;
      continue;
    }
    // VCGen's ite join: the last edge is the default
    Expr val = vals.back();
    for (unsigned j = vals.size() - 1; j > 0; --j)
      if (vals[j - 1] != val)
        val = boolop::lite(edges[j - 1], vals[j - 1], val);
    companions[arg] = val;
  }
  return success();
}

Expr SeaOpSem::companionLoad(AddrFromBitsOp fb, Expr bits, OpSemContext &ctx) {
  // the split load's first byte (sea-split-wide-access: concat(byte_k,
  // concat(..., load(M, q))))
  Value v = fb.getOperand();
  while (auto cc = v.getDefiningOp<ConcatOp>())
    v = cc.getOperand(1);
  auto ld = v.getDefiningOp<LoadOp>();
  if (!ld || v == fb.getOperand())
    return Expr();
  Expr comp = companionOf(ld.getMem(), ctx);
  if (!comp)
    return Expr();
  ++numCompanionLoads;
  Expr c = op::array::select(comp, lookup(ld.getAddr(), ctx));
  if (ptrIntAssume) {
    ++numCompanionAssumed; // uses: A-PTRINT
    return c;
  }
  Expr guard = mk<EQ>(mk<PTR_TO_BITS>(c), bits);
  if (ptrIntCheck) {
    ++numCompanionChecked;
    ctx.addScopedGuarantee(guard);
  }
  return mk<ITE>(guard, c, mk<PTR_FROM_BITS>(bits));
}

} // namespace sea
