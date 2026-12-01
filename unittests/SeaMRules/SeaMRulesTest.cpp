// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- SeaMRulesTest.cpp - tests of the SeaM rewrite rules ----------------===//
//
// Plain-main driver (no gtest): prints `key: value` lines, exits non-zero if a
// check fails. Run by test/Expr/seam-rules.test.
//
// One test per rule (include/sea/Expr/SeaMRules.hh). Every case checks
//  - the rewritten term (structurally) and that the named counter fired,
//  - soundness with Yices 2 (z3 is slow on these array queries; the VC tests
//  cover z3): `assumptions => in = out`. The assumptions are the
//    layout (obj.k = base) and the bounds of the offset variables (A-INB) for
//    a rule that names A-INB, none for the others,
//  - for a rule that uses A-INB (cmp.diff-base, which only the compare of a
//    ROW step may use: a program compare of pointers into different objects is
//    never decided, and an object of size 0 never counts as different): with
//    the assumption switched off
//    (SeaMOptions::assumePremises = false) cmp.diff-base does not fire and the
//    result is equivalent to the input with no assumption at all.
// A seeded random test rewrites many small memory terms over three objects and
// checks the same, plus that the result is a normal form (rewriting it again
// changes nothing; a RW_n that promises too little breaks this).
//
//===----------------------------------------------------------------------===//

// boost hash templates are only forward-declared by Expr.hh; define them here
// (a Release build does not export the instantiations from libSeaExpr).
#include "sea/Expr/SeaMRules.hh"
#include "sea/Expr/Expr.hh"
#include "sea/Expr/MemOps.hh"
#include "sea/Expr/Smt/Yices2SolverImpl.hh"
#include <boost/functional/hash.hpp>

#include "../Common/SmallStack.h"

#include "llvm/Support/raw_ostream.h"

#include <cstdlib>
#include <functional>
#include <initializer_list>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace expr;

namespace {

/// \p e as the solvers see it: nodes and markers erased (the boundary's
/// expansion; S2c keeps nodes at every position, so a rewritten term may
/// hold them)
Expr erased(const Expr &e) {
  PtrIndexExpander x;
  return x.has(e) ? x.expand(e) : e;
}

int failures = 0;

constexpr unsigned kWidth = 16;
constexpr unsigned long kSize = 0x100;

#define CHECK(cond, msg)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      ++failures;                                                              \
      llvm::errs() << "FAIL: " << msg << " [" #cond "] (line " << __LINE__     \
                   << ")\n";                                                   \
    }                                                                          \
  } while (0)

std::string str(const Expr &e) {
  std::ostringstream os;
  os << *e;
  return os.str();
}

/// The rewrite rules: these cases pin the counters of the read-over-write
/// rules on store chains, which Store-Map (on by default) turns into
/// store-maps (its own test is sea-store-map-test).
SeaMOptions P1() {
  SeaMOptions o;
  o.storeMap = false;
  return o;
}

struct Fixture {
  ExprFactory efac;
  BaseRegistry reg;
  Expr bvSort, ptrSort, memSort;
  Expr o1, o2, o3; // object bases
  Expr o4, o0;  // o4 is adjacent to o1 (o1 + kSize); o0 has size 0, o3's base
  Expr o5;      // a fifth object, used by the ARM tests
  Expr nul;     // the null object: base 0, size 0 (SeaM-null.md)
  Expr x, y, z; // symbolic offsets / values
  Expr p, q;    // pointers that are no object's base (ptr(w) constants)
  Expr a, b, c; // Booleans
  Expr m, m2;   // memories
  Expr t, f;
  ExprVector layout; // obj.k = base, x y < size (A-INB, as the VC states it)
  ExprVector layoutOnly; // obj.k = base

  /// \p segments: the objects are PTR_SEGMENT terms, as OpSem builds them
  /// (docs/design/PtrSegment.md); else pointer constants (free bases). Both
  /// erase to a free bit-vector constant: every check below holds at every
  /// base value unless it states the layout.
  explicit Fixture(bool segments = false)
      : bvSort(op::bv::bvsort(kWidth, efac)),
        ptrSort(op::ptr::ptrsort(kWidth, efac)),
        memSort(sort::arrayTy(ptrSort, bvSort)), t(mk<TRUE>(efac)),
        f(mk<FALSE>(efac)) {
    auto obj = [&](const char *name, unsigned long base,
                   unsigned long size = kSize) {
      // a pointer constant or a segment, with its erased twin as an alias
      Expr e = segments
                   ? op::ptr::segment(name, num(base))
                   : op::ptr::ptrConst(mkTerm<std::string>(name, efac), kWidth);
      reg.add(e, name, "heap", llvm::APInt(kWidth, base),
              llvm::APInt(kWidth, size), 4);
      reg.addAlias(
          segments ? op::ptr::segmentTwin(e)
                   : op::bv::bvConst(mkTerm<std::string>(name, efac), kWidth),
          e);
      layout.push_back(mk<EQ>(mk<ADDR>(e), num(base)));
      layoutOnly.push_back(mk<EQ>(mk<ADDR>(e), num(base)));
      return e;
    };
    o1 = obj("obj1", 0x1000);
    o2 = obj("obj2", 0x2000);
    o3 = obj("obj3", 0x3000);
    o4 = obj("obj4", 0x1000 + kSize);
    o0 = obj("obj0", 0x3000, 0);
    o5 = obj("obj5", 0x5000);
    nul = obj("obj.null", 0, 0);
    p = op::ptr::ptrConst(mkTerm<std::string>("p", efac), kWidth);
    q = op::ptr::ptrConst(mkTerm<std::string>("q", efac), kWidth);
    x = var("x");
    y = var("y");
    z = var("z");
    a = op::bind::boolConst(mkTerm<std::string>("a", efac));
    b = op::bind::boolConst(mkTerm<std::string>("b", efac));
    c = op::bind::boolConst(mkTerm<std::string>("c", efac));
    m = mem("m");
    m2 = mem("m2");
    for (const Expr &v : {x, y})
      layout.push_back(mk<BULT>(v, num(kSize)));
  }

  Expr num(unsigned long n) {
    return op::bv::bvnum(mpz_class(n), kWidth, efac);
  }
  Expr var(const char *n) {
    return op::bv::bvConst(mkTerm<std::string>(n, efac), kWidth);
  }
  Expr mem(const char *n) {
    return op::bind::mkConst(mkTerm<std::string>(n, efac), memSort);
  }
  /// A sum; over a pointer (the first argument), the pointer plus each
  /// offset as OpSem's addr.add builds it (op::ptr::addressPlus, a node).
  Expr add(std::initializer_list<Expr> args) {
    ExprVector v(args);
    if (isPtr(v.front())) {
      Expr p = v.front();
      for (size_t i = 1; i < v.size(); ++i)
        p = op::ptr::addressPlus(p, v[i]);
      return p;
    }
    return mknary<BADD>(v.begin(), v.end());
  }
  /// the strict typing of the pointer sort (PtrSort S2e)
  bool wellTyped(const Expr &e) {
    TypeChecker tc;
    return !isOpX<ERROR_TY>(tc.typeOf(e));
  }
  /// structural (the type checker recurses: a 30000-deep ite chain)
  bool isPtr(Expr e) {
    while (isOpX<ITE>(e))
      e = e->arg(1);
    return op::ptr::isPtrConst(e) || op::ptr::isSegment(e) ||
           op::ptr::isPtrIndex(e) || isOpX<PTR_FROM_BITS>(e) ||
           isOpX<PTR_FROM_INT>(e);
  }
  /// x * 1, y * 1: the summand of an addr.add offset as the rules expand it
  /// without simplify (the lowering's term; --simplify makes it x)
  /// the open compare of a ROW step: an alias question (IS_OVERLAP, D13)
  Expr ov(const Expr &a, const Expr &b) { return op::ptr::overlap(a, 1, b, 1); }
  Expr x1() { return mk<BMUL>(x, num(1)); }
  Expr y1() { return mk<BMUL>(y, num(1)); }
  Expr sel(const Expr &mm, const Expr &i) { return op::array::select(mm, i); }
  Expr st(const Expr &mm, const Expr &i, const Expr &v) {
    return op::array::store(mm, i, v);
  }

  Expr rewrite(const Expr &e, SeaMOptions opts, RewriteStats &stats) {
    CHECK(wellTyped(e), "ill-typed input " << str(e));
    SeaMRewriter rw(efac, reg, opts);
    Expr r = rw.rewrite(e);
    stats = rw.stats();
    return r;
  }

  /// Yices: `assumptions => a = b` is valid
  bool equivalent(const Expr &lhs, const Expr &rhs, bool withLayout) {
    sea::solver::yices_solver_impl s(efac);
    if (withLayout)
      for (const Expr &l : layout)
        s.add(erased(l));
    s.add(erased(mk<NEG>(mk<EQ>(erased(lhs), erased(rhs)))));
    if (getenv("SEAM_TEST_DUMP"))
      s.to_smt_lib(llvm::errs());
    return s.check() == sea::solver::SolverResult::UNSAT;
  }

  /// Yices: `layout and premise => a = b` is valid (the layout facts and a
  /// premise built by the rules, e.g. Rules::inBounds of the accesses, as
  /// --seam-check states it; no offset bounds)
  bool equivalentUnder(const Expr &lhs, const Expr &rhs, const Expr &prem) {
    sea::solver::yices_solver_impl s(efac);
    for (const Expr &l : layoutOnly)
      s.add(erased(l));
    s.add(erased(prem));
    s.add(erased(mk<NEG>(mk<EQ>(erased(lhs), erased(rhs)))));
    return s.check() == sea::solver::SolverResult::UNSAT;
  }
  /// Yices: `layout and premise` is satisfiable (a premise nothing meets
  /// would make every check pass)
  bool satisfiable(const Expr &prem) {
    sea::solver::yices_solver_impl s(efac);
    for (const Expr &l : layoutOnly)
      s.add(erased(l));
    s.add(erased(prem));
    return s.check() == sea::solver::SolverResult::SAT;
  }

  /// The case: \p in rewrites to \p expect, the counters fired, the rewriting
  /// is sound (with the layout assumptions iff \p usesInb), and with A-INB off
  /// it is sound with no assumption and cmp.diff-base does not fire.
  void expect(const char *name, const Expr &in, const Expr &expect,
              std::initializer_list<const char *> counters,
              bool usesInb = false, SeaMOptions opts = P1()) {
    CHECK(wellTyped(in), name << ": ill-typed input " << str(in));
    RewriteStats st;
    Expr out = rewrite(in, opts, st);
    CHECK(out == expect,
          name << ": got " << str(out) << ", expected " << str(expect));
    CHECK(wellTyped(out), name << ": ill-typed output " << str(out));
    for (const char *k : counters)
      CHECK(st.get(k) > 0, name << ": counter " << k << " did not fire");
    CHECK(equivalent(in, out, usesInb),
          name << ": unsound (" << str(in) << " vs " << str(out) << ")");
    if (!usesInb)
      return;
    SeaMOptions noInb = P1();
    noInb.assumePremises = false;
    RewriteStats st2;
    Expr out2 = rewrite(in, noInb, st2);
    CHECK(st2.get("cmp.diff-base") == 0,
          name << ": cmp.diff-base fired with A-INB off");
    CHECK(equivalent(in, out2, false),
          name << ": with A-INB off, not equivalent with no assumption ("
               << str(in) << " vs " << str(out2) << ")");
  }
};

//===----------------------------------------------------------------------===//
// normalize
//===----------------------------------------------------------------------===//

void testAddNormalize() {
  Fixture F;
  // integer sums (PtrSort S2e: no base is a bvadd addend; an address in
  // one is an observation, PTR_TO_INT)
  // flatten
  F.expect("flatten", F.add({F.add({F.z, F.x}), F.y}), F.add({F.z, F.x, F.y}),
           {"add.normalize"});
  // fold numerals into one, last
  F.expect("fold", F.add({F.z, F.num(4), F.add({F.x, F.num(8)})}),
           F.add({F.z, F.x, F.num(12)}), {"add.normalize"});
  // modulo 2^w: -1 + 2 = 1, and a numeral that sums to 2^w is dropped
  F.expect("fold-mod", F.add({F.x, F.num(0xffffUL), F.num(2)}),
           F.add({F.x, F.num(1)}), {"add.normalize"});
  F.expect("fold-zero", F.add({F.x, F.num(0xfffcUL), F.num(4)}), F.x,
           {"add.normalize"});
  // numerals only
  F.expect("fold-all", F.add({F.num(3), F.num(4)}), F.num(7),
           {"add.normalize"});
  // already normal: untouched, nothing counted
  Expr norm = F.add({F.z, F.x, F.num(4)});
  RewriteStats st;
  CHECK(F.rewrite(norm, P1(), st) == norm, "normal form is a fixpoint");
  CHECK(st.get("add.normalize") == 0, "add.normalize counted on a normal sum");
}

void testAddPullIte() {
  Fixture F;
  // a pointer ite: the node over it is pulled through it (S2c: pointer
  // arithmetic is a node; ptrindex.pull-ite)
  F.expect("pull", F.add({mk<ITE>(F.a, F.o1, F.o2), F.num(8)}),
           mk<ITE>(F.a, F.add({F.o1, F.num(8)}), F.add({F.o2, F.num(8)})),
           {"ptrindex.pull-ite"});
  // the ite in the offset of a pointer (a stride-1 index): pulled by the
  // parity rule when the index is an ite summand, which needs simplify (P1
  // has none: the summand is ite * 1); the lifted pull (pullIteIndex) takes
  // any index ite
  {
    Expr po = F.add({F.o1, mk<ITE>(F.a, F.num(4), F.num(8))});
    RewriteStats sp;
    CHECK(F.rewrite(po, P1(), sp) == po,
          "pull-offset: no pull without simplify");
    SeaMOptions simp = P1();
    simp.simplify = true;
    RewriteStats ss;
    Expr outS = F.rewrite(po, simp, ss);
    CHECK(ss.get("ptrindex.pull-ite") == 1 && isOpX<ITE>(outS),
          "pull-offset: parity pull with simplify: " << str(outS));
    // (with simplify, as in the VC: the pulled nodes' numeral indices fold)
    SeaMOptions lift = P1();
    lift.pullIteIndex = true;
    lift.simplify = true;
    // any stride (the parity rule takes stride 1 only): ite(a, 1, 2) * 24
    Expr i24 =
        op::ptr::ptrIndex(op::PtrOpKind::PTR_INDEX, F.o1,
                          {{mk<ITE>(F.a, F.num(1), F.num(2)), 24}}, 0, 0);
    RewriteStats s24;
    Expr o24 = F.rewrite(i24, lift, s24);
    CHECK(s24.get("ptrindex.pull-ite-index") == 1 && isOpX<ITE>(o24) &&
              F.equivalent(i24, o24, false),
          "pull-index stride 24: " << str(o24));
  }
  // an ite that is not a pointer is left alone
  Expr plain = F.add({mk<ITE>(F.a, F.x, F.y), F.num(8)});
  RewriteStats st;
  CHECK(F.rewrite(plain, P1(), st) == plain, "non-pointer ite stays");
  CHECK(st.get("add.pull-ite") == 0, "pull of a non-pointer ite");
  // bounded: three leaves with a limit of two
  Expr deep = F.add({mk<ITE>(F.a, mk<ITE>(F.b, F.o1, F.o2), F.o3), F.num(8)});
  SeaMOptions two = P1();
  two.maxPullLeaves = 2;
  CHECK(F.rewrite(deep, two, st) == deep, "pull is bounded");
  // nested: both ites are pulled (four leaves)
  Expr nest =
      F.add({mk<ITE>(F.a, F.o1, F.o2), mk<ITE>(F.b, F.num(4), F.num(8))});
  RewriteStats st2;
  Expr out = F.rewrite(nest, P1(), st2);
  CHECK(F.equivalent(nest, out, false), "nested pull is sound");
  CHECK(st2.get("ptrindex.pull-ite") >= 1, "nested pull: the base ite");
  CHECK(!isOpX<BADD>(out), "nested pull leaves an ite");
  // off
  SeaMOptions off = P1();
  off.pullIte = false;
  Expr p = F.add({mk<ITE>(F.a, F.o1, F.o2), F.num(8)});
  CHECK(F.rewrite(p, off, st) == p, "pullIte=false");
}

void testSub() {
  Fixture F;
  F.expect("sub-self", mk<BSUB>(F.x, F.x), F.num(0), {"sub.self"});
  // a bvsub is integer arithmetic: a sum, never a node (S2e)
  F.expect("sub-const", mk<BSUB>(F.add({F.x, F.num(12)}), F.num(4)),
           F.add({F.x, F.num(8)}), {"sub.const"});
  F.expect("sub-const-numerals", mk<BSUB>(F.num(3), F.num(5)), F.num(0xfffeUL),
           {"sub.const"});
  // addresses through observations: to_int(o1 + 12) - to_int(o1 + x)
  F.expect("sub-same-base",
           mk<BSUB>(mk<PTR_TO_INT>(F.add({F.o1, F.num(12)})),
                    mk<PTR_TO_INT>(F.add({F.o1, F.x}))),
           mk<BSUB>(F.num(12), F.x1()), {"sub.same-base"});
  // pointers into different objects: no decision, the difference of the
  // addresses (diff.erase)
  Expr d = mk<PTR_DIFF>(F.o1, F.o2);
  RewriteStats st;
  CHECK(F.rewrite(d, P1(), st) == mk<BSUB>(mk<ADDR>(F.o1), mk<ADDR>(F.o2)) &&
            st.get("diff.same-base") == 0,
        "different bases: no rule");
  // diff.ite-same-base: an ite of pointers into one object minus a pointer
  // into it (either side): pushed through the ite, every leaf cancels the
  // base; exact (no layout, no premise)
  {
    SeaMRewriter rw0(F.efac, F.reg, P1());
    const seam::Rules &R = rw0.rules();
    auto baseFree = [&](const Expr &e) { return !R.mentionsBase(e); };
    Expr it = mk<ITE>(F.a, F.add({F.o1, F.x}), F.add({F.o1, F.x, F.num(8)}));
    Expr rhs = F.add({F.o1, F.y});
    for (bool left : {true, false}) {
      Expr in = left ? mk<PTR_DIFF>(it, rhs) : mk<PTR_DIFF>(rhs, it);
      RewriteStats s2;
      Expr out = F.rewrite(in, P1(), s2);
      CHECK(s2.get("diff.ite-same-base") == 1 &&
                s2.get("diff.same-base") == 2 && baseFree(out),
            "sub.ite-same-base (" << (left ? "left" : "right")
                                  << "): base-free: " << str(out));
      CHECK(F.equivalent(in, out, false),
            "sub.ite-same-base: exact without assumptions");
    }
    // a translated read address, s + (j - d), keeps its object
    Expr tr = F.add({F.o2, mk<PTR_DIFF>(it, rhs)});
    RewriteStats s3;
    Expr out = F.rewrite(tr, P1(), s3);
    // (add.pull-ite may then pull o2 into the ite: every leaf into o2)
    auto inO2 = [&](const Expr &e) {
      std::optional<seam::PtrView> v = R.view(e);
      return v && v->base == F.o2;
    };
    CHECK(inO2(out) ||
              (isOpX<ITE>(out) && inO2(out->arg(1)) && inO2(out->arg(2))),
          "translated address: every leaf a pointer into o2: " << str(out));
    CHECK(F.equivalent(tr, out, false), "translated address: exact");
    // a leaf in another object (or null): no rule
    Expr mixed = mk<ITE>(F.a, F.add({F.o1, F.x}), F.add({F.o2, F.x}));
    RewriteStats s4;
    Expr in4 = mk<PTR_DIFF>(mixed, rhs);
    F.rewrite(in4, P1(), s4);
    CHECK(s4.get("diff.ite-same-base") == 0, "leaf in another object: no rule");
    // more leaves than maxPullLeaves: no rule
    Expr wide = it;
    for (unsigned k = 0; k < 4; ++k)
      wide = mk<ITE>(k % 2 ? F.b : F.c, F.add({F.o1, F.num(16 + k)}), wide);
    RewriteStats s5;
    F.rewrite(mk<PTR_DIFF>(wide, rhs), P1(), s5);
    CHECK(s5.get("sub.ite-same-base") == 0, "over the leaf cap: no rule");
  }
}

//===----------------------------------------------------------------------===//
// compare
//===----------------------------------------------------------------------===//

void testCompare() {
  Fixture F;
  F.expect("refl", mk<PTR_EQ>(F.add({F.o1, F.x}), F.add({F.o1, F.x})), F.t,
           {"cmp.refl"});
  F.expect(
      "bvnum-eq",
      mk<EQ>(F.num(0xffffUL), op::bv::bvnum(mpz_class(-1L), kWidth, F.efac)),
      F.t, {"cmp.bvnum"});
  F.expect("bvnum-ne", mk<EQ>(F.num(3), F.num(4)), F.f, {"cmp.bvnum"});
  F.expect("bool", mk<EQ>(F.t, F.f), F.f, {"cmp.bool"});
  // same base, numeral offsets (no assumption)
  F.expect("same-base-num",
           mk<PTR_EQ>(F.add({F.o1, F.num(4)}), F.add({F.o1, F.num(8)})), F.f,
           {"cmp.same-base"});
  F.expect("same-base-obj-off", mk<PTR_EQ>(F.o1, F.add({F.o1, F.num(4)})), F.f,
           {"cmp.same-base"});
  // same base, symbolic offsets: compare the offsets
  F.expect("same-base-sym", mk<PTR_EQ>(F.add({F.o1, F.x}), F.add({F.o1, F.y})),
           mk<EQ>(F.x1(), F.y1()), {"cmp.same-base"});
  F.expect("same-base-sym-0", mk<PTR_EQ>(F.o1, F.add({F.o1, F.y})),
           mk<EQ>(F.num(0), F.y1()), {"cmp.same-base"});
  // different bases: a program compare is never decided by A-INB (a compare
  // is not an access: one past the end of o1 is o4's base, legal C)
  for (const Expr &e : {mk<PTR_EQ>(F.o1, F.o2),
                        mk<PTR_EQ>(F.add({F.o1, F.x}), F.add({F.o2, F.y})),
                        mk<PTR_EQ>(F.add({F.o1, F.num(kSize)}), F.o4),
                        mk<PTR_EQ>(F.o3, F.o0)}) {
    RewriteStats st;
    CHECK(F.rewrite(e, P1(), st) == e, "program compare unchanged: " << str(e));
    CHECK(st.get("cmp.diff-base") == 0, "diff-base on a program compare");
  }
  // cancellation (no assumption)
  F.expect("cancel", mk<EQ>(F.add({F.x, F.num(4)}), F.add({F.y, F.num(4)})),
           mk<EQ>(F.x, F.y), {"cmp.cancel"});
  F.expect("cancel-common", mk<EQ>(F.add({F.x, F.y}), F.add({F.x, F.z})),
           mk<EQ>(F.y, F.z), {"cmp.cancel"});
  F.expect("cancel-const-moves",
           mk<EQ>(F.add({F.x, F.y, F.num(8)}), F.add({F.x, F.z, F.num(4)})),
           mk<EQ>(F.add({F.y, F.num(4)}), F.z), {"cmp.cancel"});
  F.expect("cancel-numerals",
           mk<EQ>(F.add({F.x, F.num(4)}), F.add({F.x, F.num(8)})), F.f,
           {"cmp.cancel"});
  // a - b = a - c is a + (-b) ... through sub.const only for numerals; the
  // general one is cancellation of the common addend:
  F.expect("cancel-mod",
           mk<EQ>(F.add({F.x, F.num(0xfffcUL)}), F.add({F.y, F.num(0xfffcUL)})),
           mk<EQ>(F.x, F.y), {"cmp.cancel"});
  // neq
  F.expect("neq", mk<NEQ>(F.num(3), F.num(4)), F.t, {"cmp.neq", "cmp.bvnum"});
  F.expect("neq-sym", mk<NEQ>(F.x, F.y), mk<NEG>(mk<EQ>(F.x, F.y)),
           {"cmp.neq"});
  // nothing to do
  Expr e = mk<EQ>(F.x, F.y);
  RewriteStats st;
  CHECK(F.rewrite(e, P1(), st) == e, "x = y unchanged");
}

void testCompareIte() {
  Fixture F;
  Expr p = mk<ITE>(F.a, F.o2, F.add({F.o2, F.num(8)})); // ite(a, o2, o2+8)
  // a program compare against an ite of pointers into another object is not
  // decided either (no A-INB): only ROW's compare is (testRow)
  {
    Expr e = mk<PTR_EQ>(F.o1, p);
    RewriteStats st;
    CHECK(F.rewrite(e, P1(), st) == e, "program ite compare stays");
    CHECK(st.get("cmp.diff-base") == 0, "diff-base on a program ite compare");
  }
  // Fig. 3.4: (o2 + 8) = ite(a, o2, o2 + 8) is !a
  F.expect("ite-eq-fig34", mk<PTR_EQ>(F.add({F.o2, F.num(8)}), p), mk<NEG>(F.a),
           {"cmp.ite-push", "cmp.same-base"});
  // one leaf resolves: the other compare stays
  Expr q = mk<ITE>(F.a, F.x, F.num(5));
  F.expect("ite-eq-partial", mk<EQ>(q, F.num(5)),
           mk<ITE>(F.a, mk<EQ>(F.x, F.num(5)), F.t), {"cmp.ite-push"});
  // two ites with the same condition: branch by branch (ITE-EQ-2)
  F.expect("ite-eq-2",
           mk<EQ>(mk<ITE>(F.a, F.num(1), F.num(2)),
                  mk<ITE>(F.a, F.num(1), F.num(3))),
           F.a, {"cmp.ite-push", "ite.bool"});
  // bv1 round trip, as the VC writes a Boolean (fromBool then toBool)
  Expr one = op::bv::bvnum(mpz_class(1UL), 1, F.efac);
  Expr zero = op::bv::bvnum(mpz_class(0UL), 1, F.efac);
  F.expect("bool-roundtrip", mk<EQ>(mk<ITE>(F.a, one, zero), one), F.a,
           {"cmp.ite-push", "ite.bool"});
  // nothing resolves: not pushed (it would only grow)
  Expr e = mk<EQ>(mk<ITE>(F.a, F.x, F.y), F.z);
  RewriteStats st;
  CHECK(F.rewrite(e, P1(), st) == e, "unresolved ite compare stays");
  CHECK(st.get("cmp.ite-push") == 0, "ite-push without a resolved leaf");
  // bounded
  Expr big = mk<PTR_EQ>(mk<ITE>(F.a, F.o1, F.o2), mk<ITE>(F.b, F.o1, F.o3));
  SeaMOptions one2 = P1();
  one2.maxEqLeaves = 2;
  one2.maxDecideLeaves = 2;
  RewriteStats st2;
  Expr out = F.rewrite(big, one2, st2);
  CHECK(st2.get("cmp.ite-push") == 0, "ite-push is bounded");
  CHECK(F.equivalent(big, out, true), "bounded compare is sound");
}

//===----------------------------------------------------------------------===//
// ite and Boolean
//===----------------------------------------------------------------------===//

void testIteBool() {
  Fixture F;
  Expr c = F.a;
  F.expect("ite-true", mk<ITE>(F.t, F.x, F.y), F.x, {"ite.true"});
  F.expect("ite-false", mk<ITE>(F.f, F.x, F.y), F.y, {"ite.false"});
  F.expect("ite-same", mk<ITE>(c, F.x, F.x), F.x, {"ite.same"});
  F.expect("ite-id", mk<ITE>(c, F.t, F.f), c, {"ite.bool"});
  // ite.same over equal values with different promises (PtrIndex.md section
  // 2: a promise holds only on the path that made the node): the branch
  // without a promise, the one promise when both agree, else the ite stays
  {
    using op::PtrOpKind;
    auto node = [&](PtrOpKind k, std::vector<std::pair<Expr, mpz_class>> idx,
                    long cst) {
      return op::ptr::ptrIndex(k, F.o1, idx, mpz_class(cst), mpz_class(0L));
    };
    Expr u = node(PtrOpKind::PTR_INDEX, {{F.x, 3}}, 0);
    Expr n = node(PtrOpKind::PTR_INDEX_NUSW, {{F.x, 3}}, 0);
    for (bool flip : {false, true}) {
      RewriteStats st;
      Expr out =
          F.rewrite(flip ? mk<ITE>(c, u, n) : mk<ITE>(c, n, u), P1(), st);
      CHECK(out == u && st.get("ite.same") == 1,
            "ite-same: the unflagged branch: " << str(out));
    }
    // the same promise, index pairs in another order: one of them
    Expr nxy = node(PtrOpKind::PTR_INDEX_NUSW, {{F.x, 3}, {F.y, 5}}, 4);
    Expr nyx = node(PtrOpKind::PTR_INDEX_NUSW, {{F.y, 5}, {F.x, 3}}, 4);
    RewriteStats sa;
    Expr oa = F.rewrite(mk<ITE>(c, nxy, nyx), P1(), sa);
    CHECK(sa.get("ite.same") == 1 && !isOpX<ITE>(oa),
          "ite-same: agreeing promises: " << str(oa));
    // the operators differ (nusw / nuw), or c only mod 2^n: the ite stays
    Expr w = node(PtrOpKind::PTR_INDEX_NUW, {{F.x, 3}}, 0);
    mpz_class two;
    mpz_ui_pow_ui(two.get_mpz_t(), 2, kWidth);
    Expr cm = op::ptr::ptrIndex(PtrOpKind::PTR_INDEX_NUSW, F.o1, {{F.x, 3}},
                                two - mpz_class(1L), mpz_class(0L));
    Expr cn = node(PtrOpKind::PTR_INDEX_NUSW, {{F.x, 3}}, -1);
    for (const auto &[l, r] : {std::pair<Expr, Expr>{n, w}, {cm, cn}}) {
      RewriteStats sk;
      Expr ok = F.rewrite(mk<ITE>(c, l, r), P1(), sk);
      CHECK(sk.get("ite.same") == 0 && isOpX<ITE>(ok),
            "ite-same: different promises keep the ite: " << str(ok));
    }
  }
  F.expect("ite-neg", mk<ITE>(c, F.f, F.t), mk<NEG>(c), {"ite.bool"});
  F.expect("ite-neg-cond", mk<ITE>(c, F.x, mk<ITE>(mk<NEG>(c), F.y, F.z)),
           mk<ITE>(c, F.x, F.y), {"ite.neg-cond"});
  F.expect("ite-neg-cond-2", mk<ITE>(mk<NEG>(c), F.x, mk<ITE>(c, F.y, F.z)),
           mk<ITE>(mk<NEG>(c), F.x, F.y), {"ite.neg-cond"});
  F.expect("neg-neg", mk<NEG>(mk<NEG>(c)), c, {"bool.neg"});
  F.expect("neg-true", mk<NEG>(F.t), F.f, {"bool.neg"});
  F.expect("neg-false", mk<NEG>(F.f), F.t, {"bool.neg"});
  // NEG-PUSH when a branch is simple
  F.expect("neg-push", mk<NEG>(mk<ITE>(c, F.b, F.t)),
           mk<ITE>(c, mk<NEG>(F.b), F.f), {"bool.neg-ite"});
  // !ite(c, false, true) is c (the ite rule then the NEG rule)
  F.expect("neg-ite-bool", mk<NEG>(mk<ITE>(c, F.f, F.t)), c, {"ite.bool"});
  // not pushed when nothing simplifies
  Expr np = mk<NEG>(mk<ITE>(c, F.b, F.a));
  RewriteStats st;
  CHECK(F.rewrite(np, P1(), st) == np, "neg-push only when it helps");
  // and / or
  ExprVector at{F.t, F.a, F.a};
  F.expect("and-true", mknary<AND>(at.begin(), at.end()), F.a, {"bool.and"});
  ExprVector af{F.a, F.f};
  F.expect("and-false", mknary<AND>(af.begin(), af.end()), F.f, {"bool.and"});
  ExprVector ot{F.a, F.t};
  F.expect("or-true", mknary<OR>(ot.begin(), ot.end()), F.t, {"bool.or"});
  ExprVector of{F.f, F.a, F.b, F.a};
  F.expect("or-false", mknary<OR>(of.begin(), of.end()), mk<OR>(F.a, F.b),
           {"bool.or"});
}

//===----------------------------------------------------------------------===//
// read over write
//===----------------------------------------------------------------------===//

void testRow() {
  Fixture F;
  Expr v = F.var("v"), w = F.var("w");
  // HIT: same pointer
  F.expect(
      "hit",
      F.sel(F.st(F.m, F.add({F.o1, F.num(4)}), v), F.add({F.o1, F.num(4)})), v,
      {"row.store-hit"});
  // HIT through the normal form: the read pointer is written unnormalized
  F.expect("hit-norm",
           F.sel(F.st(F.m, F.add({F.o1, F.num(4)}), v),
                 F.add({F.add({F.o1, F.num(3)}), F.num(1)})),
           v, {"row.store-hit"});
  // SKIP: same base, different offsets (no assumption)
  F.expect("skip-same-base", F.sel(F.st(F.m, F.o1, v), F.add({F.o1, F.num(4)})),
           F.sel(F.m, F.add({F.o1, F.num(4)})), {"row.store-skip"});
  // SKIP: different base (A-INB), symbolic offsets
  F.expect("skip-diff-base",
           F.sel(F.st(F.m, F.add({F.o1, F.x}), v), F.add({F.o2, F.y})),
           F.sel(F.m, F.add({F.o2, F.y})), {"row.store-skip", "cmp.diff-base"},
           true);
  {
    // with A-INB off: ROW with the compare kept
    SeaMOptions off = P1();
    off.assumePremises = false;
    Expr e = F.sel(F.st(F.m, F.add({F.o1, F.x}), v), F.add({F.o2, F.y}));
    RewriteStats st;
    Expr out = F.rewrite(e, off, st);
    CHECK(out == mk<ITE>(F.ov(F.add({F.o1, F.x}), F.add({F.o2, F.y})), v,
                         F.sel(F.m, F.add({F.o2, F.y}))),
          "ROW without A-INB: " << str(out));
  }
  // the compare of a ROW step is the only one that uses A-INB: here a store
  // address that is an ite, a read of one of its objects
  F.expect(
      "ite-index-diff",
      F.sel(F.st(F.m, mk<ITE>(F.a, F.o2, F.add({F.o2, F.num(8)})), v), F.o1),
      F.sel(F.m, F.o1), {"row.store-skip", "cmp.diff-base"}, true);
  F.expect(
      "ite-index-diff-r",
      F.sel(F.st(F.m, F.o1, v), mk<ITE>(F.a, F.o2, F.add({F.o2, F.num(8)}))),
      F.sel(F.m, mk<ITE>(F.a, F.o2, F.add({F.o2, F.num(8)}))),
      {"row.store-skip", "cmp.diff-base"}, true);
  // one leaf equal, the other in another object: the compare is `a`
  F.expect(
      "ite-index-partial", F.sel(F.st(F.m, mk<ITE>(F.a, F.o1, F.o2), v), F.o1),
      mk<ITE>(F.a, v, F.sel(F.m, F.o1)), {"row.store", "cmp.diff-base"}, true);
  // size-0 object o0 has o3's base: not different by value, but a read (of
  // positive width) in o0 violates A-INB: vacuous under it (SeaM-null.md),
  // a definite violation (sea-vc falls back), and no skip without A-INB
  {
    Expr in = F.sel(F.st(F.m, F.o3, v), F.o0);
    RewriteStats st;
    Expr out = F.rewrite(in, P1(), st);
    CHECK(out == F.sel(F.m, F.o0) && st.get("cmp.size0-vacuous") > 0,
          "size-0: vacuous skip: " << str(out));
    SeaMRewriter rw(F.efac, F.reg, P1());
    bool violated = false;
    CHECK(isOpX<FALSE>(rw.rules().inBounds(F.o0, 1, violated)) && violated,
          "size-0: the read is a definite violation");
    SeaMOptions noInb = P1();
    noInb.assumePremises = false;
    RewriteStats st2;
    Expr out2 = F.rewrite(in, noInb, st2);
    CHECK(out2 == mk<ITE>(F.ov(F.o3, F.o0), v, F.sel(F.m, F.o0)) &&
              st2.get("cmp.size0-vacuous") == 0,
          "size-0 without A-INB: " << str(out2));
    CHECK(F.equivalent(in, out2, false), "size-0 without A-INB: unsound");
  }
  // integer casts: from_int(to_int(o1) + (to_int(o2) - to_int(o1))) is
  // the address o2 with no provenance (PTR_FROM_INT): no view, no skip, no
  // premise. (The same arithmetic as a node over o1, o1 + (o2 - o1), is
  // pointer arithmetic on o1: a pointer into o1, testNodeView.)
  {
    Expr idx = mk<PTR_FROM_INT>(
        mk<BADD>(mk<PTR_TO_INT>(F.o1),
                 mk<BSUB>(mk<PTR_TO_INT>(F.o2), mk<PTR_TO_INT>(F.o1))));
    Expr in = F.sel(F.st(F.m, F.o2, v), idx);
    RewriteStats st;
    Expr out = F.rewrite(in, P1(), st);
    CHECK(st.get("row.store-skip") == 0 && st.get("cmp.diff-base") == 0 &&
              st.get("premise.a-sep") == 0,
          "int-cast: no decision: " << str(out));
    CHECK(F.equivalent(in, out, false), "int-cast: exact");
  }
  // a program compare inside an address survives; the one-past-the-end
  // pointer of o1 is o4's base (their layout is adjacent), so the select
  // below really reads v through the program's own compare
  {
    Expr c = mk<PTR_EQ>(F.add({F.o1, F.num(kSize)}), F.o4);
    Expr in = F.sel(F.st(F.m, F.o4, v), mk<ITE>(c, F.o4, F.o2));
    RewriteStats st;
    Expr out = F.rewrite(in, P1(), st);
    CHECK(F.equivalent(in, out, true), "adjacent: unsound " << str(out));
    std::function<bool(const Expr &)> has = [&](const Expr &e) {
      if (e == c)
        return true;
      for (size_t i = 0; i < e->arity(); ++i)
        if (has(e->arg(i)))
          return true;
      return false;
    };
    CHECK(has(out), "the program compare was dropped: " << str(out));
  }
  // unknown: ROW (Fig. 4.6 first rule), the compare simplified by the offsets
  F.expect("row-sym", F.sel(F.st(F.m, F.p, v), F.q),
           mk<ITE>(F.ov(F.p, F.q), v, F.sel(F.m, F.q)), {"row.store"});
  F.expect("row-same-base-sym",
           F.sel(F.st(F.m, F.add({F.o1, F.x}), v), F.add({F.o1, F.y})),
           mk<ITE>(mk<EQ>(F.x1(), F.y1()), v, F.sel(F.m, F.add({F.o1, F.y}))),
           {"row.store", "cmp.same-base"});
  // a chain: skip, skip, hit; nothing below the hit is looked at
  {
    Expr mem =
        F.st(F.st(F.st(F.m, F.o1, F.num(1)), F.o2, F.num(2)), F.o3, F.num(3));
    F.expect("chain", F.sel(mem, F.o1), F.num(1),
             {"row.store-skip", "row.store-hit"}, true);
    RewriteStats st;
    F.rewrite(F.sel(mem, F.o3), P1(), st);
    CHECK(st.get("row.store-hit") == 1 && st.get("row.store-skip") == 0,
          "hit at the top ends the chain");
    RewriteStats st2;
    Expr deep = F.sel(
        F.st(F.st(F.st(F.m, F.o3, w), F.o2, F.num(2)), F.o1, F.num(1)), F.o3);
    F.rewrite(deep, P1(), st2);
    CHECK(st2.get("row.store-skip") == 2 && st2.get("row.store-hit") == 1,
          "two skips then a hit: " << st2.get("row.store-skip"));
  }
  // a chain that ends in the memory
  F.expect("chain-end", F.sel(F.st(F.m, F.o1, v), F.o2), F.sel(F.m, F.o2),
           {"row.store-skip"}, true);
  // ROW over ite (Fig. 2.6 / 2.1)
  F.expect("row-ite", F.sel(mk<ITE>(F.a, F.m, F.m2), F.q),
           mk<ITE>(F.a, F.sel(F.m, F.q), F.sel(F.m2, F.q)), {"row.ite"});
  // ... with stores below that resolve
  F.expect("row-ite-stores",
           F.sel(mk<ITE>(F.a, F.st(F.m, F.o1, v), F.st(F.m2, F.o2, w)), F.o1),
           mk<ITE>(F.a, v, F.sel(F.m2, F.o1)), {"row.ite", "row.store-hit"},
           true);
  // equal arms
  F.expect("row-ite-same", F.sel(mk<ITE>(F.a, F.m, F.m), F.q), F.sel(F.m, F.q),
           {"ite.same"});
}

// Thesis Fig. 3.1 (P1) and Fig. 3.5 (P2) with word cells: obj8 = o1, obj16 =
// o2.
void testThesisExamples() {
  Fixture F;
  Expr obj8 = F.o1, obj16 = F.o2, p8 = F.add({F.o2, F.num(8)});
  Expr mem0 = F.m;
  // P1: *num = 4; st->a = 21, st->b = 42; p = a ? &st->a : &st->b; *p = 4
  Expr mem1 = F.st(
      F.st(F.st(F.st(mem0, obj8, F.num(4)), obj16, F.num(21)), p8, F.num(42)),
      mk<ITE>(F.a, obj16, p8), F.num(4));
  // Fig. 3.3b: (select mem1 obj8) = 4
  F.expect("fig3.3b", F.sel(mem1, obj8), F.num(4), {"row.store-hit"}, true);
  // Fig. 3.4b: (select mem1 (+ obj16 8)) = ite(!a, 4, 42)
  F.expect("fig3.4b", F.sel(mem1, p8),
           mk<ITE>(mk<NEG>(F.a), F.num(4), F.num(42)),
           {"row.store-hit", "row.store"}, true);
  // P2 (Fig. 3.5): six writes to three cells; reads see the last ones
  Expr n = F.st(mem0, obj16, F.num(21));
  n = F.st(n, obj8, F.num(4));
  n = F.st(n, p8, F.num(42));
  n = F.st(n, obj16, F.num(42));
  n = F.st(n, obj8, F.num(8));
  n = F.st(n, p8, F.num(21));
  F.expect("fig3.5-num", F.sel(n, obj8), F.num(8), {"row.store-hit"}, true);
  F.expect("fig3.5-st-b", F.sel(n, p8), F.num(21), {"row.store-hit"}, true);
  F.expect("fig3.5-st-a", F.sel(n, obj16), F.num(42), {"row.store-hit"}, true);
}

//===----------------------------------------------------------------------===//
// ARM (AddrRangeMap.hh): the compare of a ROW step falls back to disjoint
// address range maps
//===----------------------------------------------------------------------===//

void testArm() {
  Fixture F;
  Expr v = F.var("v");
  // five leaves: over maxPullLeaves (the sum below is not pulled through the
  // ite) and not decided leaf by leaf by the pointer view of a sum over an ite
  Expr big = mk<ITE>(F.a, mk<ITE>(F.b, F.o1, F.o2),
                     mk<ITE>(F.c, F.o3, mk<ITE>(F.b, F.o1, F.o4)));
  Expr store = F.add({big, F.num(8)}); // a pointer into one of o1..o4, +8
  auto run = [&](const Expr &in, SeaMOptions opts, RewriteStats &st) {
    return F.rewrite(in, opts, st);
  };
  // cross bases (A-INB): the ARM of the store address has o1..o4, the read
  // is a pointer into o5: skip, no expansion
  {
    Expr in = F.sel(F.st(F.m, store, v), F.add({F.o5, F.y}));
    F.expect("arm-cross", in, F.sel(F.m, F.add({F.o5, F.y})),
             {"row.store-skip", "arm.skip"}, true);
    // ARM off: the compare stays unknown, ROW expands
    SeaMOptions off = P1();
    off.arm = false;
    RewriteStats st;
    Expr out = run(in, off, st);
    CHECK(st.get("arm.skip") == 0 && st.get("row.store") == 1 &&
              isOpX<ITE>(out),
          "arm off: ROW expands " << str(out));
    CHECK(F.equivalent(in, out, true), "arm off: unsound");
    // A-INB off: different bases are not separated; ARM never uses A-INB then
    SeaMOptions noInb = P1();
    noInb.assumePremises = false;
    RewriteStats st2;
    Expr out2 = run(in, noInb, st2);
    CHECK(st2.get("arm.skip") == 0 && st2.get("cmp.diff-base") == 0 &&
              isOpX<ITE>(out2),
          "A-INB off: no cross-base ARM " << str(out2));
    CHECK(F.equivalent(in, out2, false),
          "A-INB off: not sound with no assumption");
  }
  // too many leaf pairs for decideEq (3 x 3 = 9 > 8): ARM of the whole terms
  {
    Expr l = mk<ITE>(F.a, mk<ITE>(F.b, F.o1, F.o2), F.o3);
    Expr r = mk<ITE>(F.a, mk<ITE>(F.c, F.o5, F.add({F.o5, F.num(8)})),
                     F.add({F.o5, F.num(16)}));
    Expr in = F.sel(F.st(F.m, F.add({l, F.x}), v), F.add({r, F.y}));
    SeaMOptions many = P1();
    many.maxDecideLeaves = 4; // 3 x 3 pairs are over the bound
    RewriteStats st;
    Expr out = run(in, many, st);
    // the store is skipped: a read of m at r + y (its shape: the node pulled
    // through r's ites, ptrindex.pull-ite)
    CHECK(isOpX<SELECT>(out) && out->arg(0) == F.m,
          "whole-term ARM: " << str(out));
    CHECK(st.get("arm.skip") > 0 && st.get("row.store-skip") > 0,
          "whole-term ARM counters");
    CHECK(F.equivalent(in, out, true), "whole-term ARM unsound");
  }
  // same base, intervals that do not meet: no assumption (also with A-INB off)
  {
    // o1 + five-leaf ite of numerals: not decided by the view (offsets are not
    // numerals); [4, 20] against [100, 100]
    Expr offs =
        mk<ITE>(F.a, mk<ITE>(F.b, F.num(4), F.num(8)),
                mk<ITE>(F.c, F.num(12), mk<ITE>(F.b, F.num(16), F.num(20))));
    Expr s1 = F.add({F.o1, offs});
    Expr in = F.sel(F.st(F.m, s1, v), F.add({F.o1, F.num(100)}));
    for (bool inb : {true, false}) {
      SeaMOptions o = P1();
      o.assumePremises = inb;
      RewriteStats st;
      Expr out = run(in, o, st);
      CHECK(out == F.sel(F.m, F.add({F.o1, F.num(100)})),
            "same-base ARM (A-INB " << inb << "): " << str(out));
      CHECK(st.get("arm.skip") > 0, "same-base ARM counter");
      CHECK(st.get("cmp.diff-base") == 0, "same-base ARM: no diff-base");
      CHECK(F.equivalent(in, out, false),
            "same-base ARM: not sound with no assumption");
    }
    // the intervals meet: no decision
    Expr in2 = F.sel(F.st(F.m, s1, v), F.add({F.o1, F.num(12)}));
    RewriteStats st2;
    Expr out2 = run(in2, P1(), st2);
    CHECK(st2.get("arm.skip") == 0 && isOpX<ITE>(out2),
          "meeting intervals: " << str(out2));
    CHECK(F.equivalent(in2, out2, true), "meeting intervals unsound");
  }
  // never a program compare
  {
    Expr offs =
        mk<ITE>(F.a, mk<ITE>(F.b, F.num(4), F.num(8)),
                mk<ITE>(F.c, F.num(12), mk<ITE>(F.b, F.num(16), F.num(20))));
    for (const Expr &e :
         {mk<PTR_EQ>(F.add({F.o1, offs}), F.add({F.o1, F.num(100)})),
          mk<PTR_EQ>(F.add({big, F.num(8)}), F.add({F.o5, F.y}))}) {
      RewriteStats st;
      Expr out = F.rewrite(e, P1(), st);
      CHECK(st.get("arm.skip") == 0 && st.get("cmp.diff-base") == 0,
            "ARM on a program compare: " << str(out));
      CHECK(F.equivalent(e, out, false), "program compare: unsound");
    }
  }
  // not claimed: an absolute part (a number may lie in any object), top (a
  // base mentioned through an integer cast), a size-0 object
  {
    Expr num = mk<ITE>(
        F.a, F.o1, mk<PTR_FROM_INT>(F.num(0x2004))); // a pointer or a number
    Expr cast =
        F.add({F.o1, mk<BSUB>(mk<PTR_TO_INT>(F.o2), mk<PTR_TO_INT>(F.o1))});
    for (const Expr &addr :
         {F.add({num, mk<ITE>(F.b, F.num(4), F.num(8))}),
          F.add({big, mk<BSUB>(mk<PTR_TO_INT>(F.o2), mk<PTR_TO_INT>(F.o1))}),
          cast}) {
      Expr in = F.sel(F.st(F.m, F.add({addr, F.x}), v), F.add({F.o5, F.y}));
      RewriteStats st;
      Expr out = run(in, P1(), st);
      CHECK(st.get("arm.skip") == 0,
            "ARM claimed something it must not: " << str(addr));
      CHECK(F.equivalent(in, out, true), "unsound: " << str(out));
    }
    // size-0 object in the map: its provenance is vacuous under A-INB (an
    // access of positive width), the rest is apart from o3: skip, with
    // cmp.size0-vacuous; sound under the premise (layout and both access
    // conditions), which is satisfiable; without A-INB no skip
    Expr z = F.add({mk<ITE>(F.a, mk<ITE>(F.b, F.o1, F.o2),
                            mk<ITE>(F.c, F.o0, mk<ITE>(F.b, F.o1, F.o2))),
                    F.num(8)});
    Expr in = F.sel(F.st(F.m, z, v), F.add({F.o3, F.y}));
    RewriteStats st;
    Expr out = run(in, P1(), st);
    CHECK(st.get("arm.skip") > 0 && st.get("cmp.size0-vacuous") > 0,
          "size-0 object: vacuous provenance, ARM skip: " << str(out));
    {
      SeaMRewriter rw(F.efac, F.reg, P1());
      bool violated = false;
      Expr prem = mk<AND>(rw.rules().inBounds(rw.rewrite(z), 1, violated),
                          rw.rules().inBounds(F.add({F.o3, F.y}), 1, violated));
      CHECK(!violated, "size-0 provenance: not a definite violation");
      CHECK(F.satisfiable(prem), "size-0 provenance: premise satisfiable");
      CHECK(F.equivalentUnder(in, out, prem),
            "size-0: unsound under the premise");
    }
    SeaMOptions noInb = P1();
    noInb.assumePremises = false;
    RewriteStats st2;
    Expr out2 = run(in, noInb, st2);
    CHECK(st2.get("arm.skip") == 0, "size-0 object: no ARM skip without A-INB");
    CHECK(F.equivalent(in, out2, false), "size-0 without A-INB: unsound");
  }
  // A-INB condition of an access address with no view: per provenance
  {
    bool violated = false;
    RewriteStats st;
    SeaMRewriter rw(F.efac, F.reg);
    Expr addr = rw.rewrite(F.add({big, F.x}));
    Expr cond = rw.rules().inBounds(addr, 4, violated);
    CHECK(!isOpX<TRUE>(cond) && !violated,
          "access condition of a sum over an ite: " << str(cond));
    // the condition is false where the provenance base is out of reach: o1's
    // leaf at offset x with x >= size - 4
    sea::solver::yices_solver_impl s(F.efac);
    for (const Expr &l : F.layout)
      s.add(erased(l));
    s.add(erased(F.a));
    s.add(erased(F.b));
    s.add(erased(mk<EQ>(F.x, F.num(kSize - 2))));
    s.add(erased(cond));
    CHECK(s.check() == sea::solver::SolverResult::UNSAT,
          "the condition holds out of bounds");
    sea::solver::yices_solver_impl s2(F.efac);
    for (const Expr &l : F.layout)
      s2.add(erased(l));
    s2.add(F.a);
    s2.add(F.b);
    s2.add(mk<EQ>(F.x, F.num(8)));
    s2.add(erased(cond));
    CHECK(s2.check() == sea::solver::SolverResult::SAT,
          "the condition fails in bounds");
    // every entry inside its object: nothing to assume
    Expr inside = rw.rewrite(F.add({big, F.num(8)}));
    bool v3 = false;
    CHECK(isOpX<TRUE>(rw.rules().inBounds(inside, 4, v3)) && !v3,
          "in-bounds interval: no condition");
    // wholly outside its object (kSize = 0x100): a definite violation
    Expr outside = rw.rewrite(F.add({big, F.num(0x300)}));
    bool v4 = false;
    Expr c4 = rw.rules().inBounds(outside, 4, v4);
    CHECK(v4 && !isOpX<TRUE>(c4),
          "out-of-bounds interval: violation, condition built");
  }
  // a deep ite chain under a sum: the condition is built iteratively (on a
  // small stack: a walk that recurses per ite level overflows it). The chain
  // in the else branch at every level, in the then branch, and alternating
  // (a walk that loops down one branch recurses on the other).
  enum class Nest { Else, Then, Alternate };
  for (Nest nest : {Nest::Else, Nest::Then, Nest::Alternate})
    sea::test::runOnSmallStack([&] {
      constexpr unsigned kDepth = 30000;
      Expr chain = F.o5;
      for (unsigned k = 0; k < kDepth; ++k) {
        Expr cnd = op::bind::boolConst(
            mkTerm<std::string>("deep" + std::to_string(k), F.efac));
        const Expr &leaf = k % 2 ? F.o1 : F.o2;
        bool inThen = nest == Nest::Then || (nest == Nest::Alternate && k % 2);
        chain = inThen ? mk<ITE>(cnd, chain, leaf) : mk<ITE>(cnd, leaf, chain);
      }
      SeaMRewriter rw(F.efac, F.reg, P1());
      bool v = false;
      Expr cond = rw.rules().inBounds(F.add({chain, F.x}), 4, v);
      CHECK(!isOpX<TRUE>(cond), "deep chain: condition");
      Expr plain = rw.rules().inBounds(chain, 4, v);
      CHECK(isOpX<TRUE>(plain) && !v, "deep chain of bases: nothing to assume");
    });
}

//===----------------------------------------------------------------------===//
// the null object and objects of size 0 (docs/design/SeaM-null.md)
//===----------------------------------------------------------------------===//

void testNull() {
  Fixture F;
  SeaMRewriter rw(F.efac, F.reg, P1());
  auto &R = rw.rules();
  Expr nz = F.add({F.nul, F.z}); // null + z, z unbounded
  Expr ox = F.add({F.o1, F.x});
  // guarded aggregation: an impossible leaf is false in the condition, the
  // access is a definite violation only if every alternative is impossible
  {
    bool vio = false;
    Expr mixed = mk<ITE>(F.a, nz, ox);
    Expr cond = R.inBounds(mixed, 4, vio);
    CHECK(!vio, "mixed null / object: no definite violation");
    CHECK(cond == mk<ITE>(F.a, F.f, mk<BULE>(F.x1(), F.num(kSize - 4))),
          "mixed: guarded condition: " << str(cond));
    CHECK(F.satisfiable(cond), "mixed: condition satisfiable");
    CHECK(!F.satisfiable(mk<AND>(cond, F.a)), "mixed: the null leaf is false");
    bool vio2 = false;
    Expr all = mk<ITE>(F.a, nz, F.add({F.o1, F.num(0x300)}));
    CHECK(isOpX<FALSE>(R.inBounds(all, 4, vio2)) && vio2,
          "every alternative impossible: a definite violation");
    // not only null: an ordinary out-of-bounds leaf beside a live one
    bool vio3 = false;
    Expr oob = mk<ITE>(F.a, F.add({F.o1, F.num(0x300)}), F.add({F.o2, F.x}));
    Expr c3 = R.inBounds(oob, 4, vio3);
    CHECK(!vio3 && F.satisfiable(c3), "mixed out-of-bounds leaf: guarded");
    // ARM leaves (no view): a sum over an ite with a null provenance
    Expr deep = F.add({mk<ITE>(F.a, mk<ITE>(F.b, F.o1, F.nul),
                               mk<ITE>(F.c, F.o2, mk<ITE>(F.b, F.nul, F.o5))),
                       F.num(8)});
    Expr dn = rw.rewrite(deep);
    bool vio4 = false;
    Expr c4 = R.inBounds(dn, 4, vio4);
    CHECK(!vio4 && F.satisfiable(c4),
          "ARM: mixed provenance guarded: " << str(c4));
    CHECK(!F.satisfiable(mk<AND>(c4, mk<AND>(F.a, mk<NEG>(F.b)))),
          "ARM: the null provenance is false");
    Expr dz = rw.rewrite(
        F.add({mk<ITE>(F.a, F.nul, mk<ITE>(F.b, F.nul, F.o0)), F.x}));
    bool vio5 = false;
    CHECK(isOpX<FALSE>(R.inBounds(dz, 1, vio5)) && vio5,
          "ARM: only size-0 provenances: a definite violation");
    // ranges: length 0 through null is admitted, positive length is not
    Expr n = F.var("n");
    bool rv = false;
    CHECK(R.rangeInBounds(nz, n, rv) == mk<EQ>(n, F.num(0)) && !rv,
          "range through null: n = 0");
    CHECK(isOpX<TRUE>(R.rangeInBounds(nz, F.num(0), rv)) && !rv,
          "range through null: numeral 0");
    CHECK(isOpX<FALSE>(R.rangeInBounds(nz, F.num(1), rv)) && rv,
          "range through null: numeral 1, a definite violation");
    bool rv2 = false;
    Expr rc = R.rangeInBounds(mixed, F.num(4), rv2);
    CHECK(!rv2 && F.satisfiable(rc), "range through a mixed pointer: guarded");
  }
  // an access compare: read through ite(a, null + z, o1 + x) over a store to
  // o2: every leaf pair decided (cmp.size0-vacuous, cmp.diff-base), skip,
  // valid under the full A-INB premise (satisfiable), not without it
  {
    Expr idx = mk<ITE>(F.a, nz, ox), sa = F.add({F.o2, F.y});
    Expr v = F.var("v");
    Expr in = F.sel(F.st(F.m, sa, v), idx);
    RewriteStats st;
    // the compare itself (addr.prune-size0, which drops the null leaf first,
    // is tested in testPruneSize0)
    SeaMOptions noPrune = P1();
    noPrune.pruneSize0 = false;
    Expr out = F.rewrite(in, noPrune, st);
    CHECK(out == F.sel(F.m, idx), "mixed null read: skip: " << str(out));
    CHECK(st.get("cmp.size0-vacuous") > 0 && st.get("cmp.diff-base") > 0 &&
              st.get("premise.a-sep") > 0 && st.get("premise.a-null") == 0,
          "mixed null read: reasons (A-SEP: two provenances)");
    seam::Decision d;
    CHECK(R.decideEq(sa, idx, d, true) == seam::Tri::No &&
              d.uses(seam::PremASep),
          "decision: no, A-SEP");
    bool recorded = false;
    for (const auto &r : d.reasons)
      recorded = recorded || (std::string(r.rule) == "cmp.size0-vacuous" &&
                              (r.premises & seam::PremASep));
    CHECK(recorded, "cmp.size0-vacuous recorded with A-SEP in the Decision");
    bool vio = false;
    Expr prem = mk<AND>(R.inBounds(idx, 1, vio), R.inBounds(sa, 1, vio));
    CHECK(!vio && F.satisfiable(prem), "premise satisfiable");
    CHECK(F.equivalentUnder(in, out, prem), "valid under the A-INB premise");
    CHECK(!F.equivalentUnder(in, out, F.t), "not valid without the premise");
    // the leaf pair alone: null + z against o2 + y
    seam::Decision d1;
    CHECK(R.decidePair(sa, nz, d1, true) == seam::Tri::No &&
              d1.reasons.size() == 1 &&
              std::string(d1.reasons[0].rule) == "cmp.size0-vacuous",
          "leaf pair: cmp.size0-vacuous");
    // without A-INB: not decided, sound with no assumption
    SeaMOptions noInb = P1();
    noInb.assumePremises = false;
    RewriteStats st2;
    Expr out2 = F.rewrite(in, noInb, st2);
    CHECK(st2.get("cmp.size0-vacuous") == 0 &&
              st2.get("addr.prune-size0") == 0 && out2 != F.sel(F.m, idx),
          "without A-INB: no skip: " << str(out2));
    CHECK(F.equivalent(in, out2, false), "without A-INB: unsound");
    // same base, numeral offsets: premise-free (cmp.same-base), not vacuous
    seam::Decision d2;
    CHECK(R.decidePair(F.add({F.nul, F.num(4)}), F.add({F.nul, F.num(8)}), d2,
                       true) == seam::Tri::No &&
              !d2.uses(seam::PremProgram),
          "null + 4 vs null + 8: same base, no premise");
    // the size-0 decisions that A-SEP does not give: one size-0 base with
    // symbolic offsets (A-NULL), a side without a pointer view (A-NULL);
    // across two bases, A-SEP
    seam::Decision d3;
    CHECK(R.decidePair(F.add({F.nul, F.x}), F.add({F.nul, F.y}), d3, true) ==
                  seam::Tri::No &&
              d3.uses(seam::PremANull) && !d3.uses(seam::PremASep),
          "null + x vs null + y: vacuous by A-NULL");
    seam::Decision d4;
    CHECK(R.decidePair(nz, F.var("abs"), d4, true) == seam::Tri::No &&
              d4.uses(seam::PremANull) && !d4.uses(seam::PremASep),
          "null + z vs a number: vacuous by A-NULL");
    seam::Decision d5;
    CHECK(R.decidePair(nz, ox, d5, true) == seam::Tri::No &&
              d5.uses(seam::PremASep) && !d5.uses(seam::PremANull),
          "null + z vs o1 + x: two provenances, A-SEP");
  }
  // program compares: never by layout or by size 0
  {
    RewriteStats st;
    CHECK(F.rewrite(mk<PTR_EQ>(F.nul, F.nul), P1(), st) == F.t, "null == null");
    for (const Expr &e : {mk<PTR_EQ>(F.o1, F.nul), mk<PTR_EQ>(nz, ox),
                          mk<PTR_EQ>(F.add({F.nul, F.num(0x1004)}), ox),
                          mk<PTR_EQ>(F.o0, F.o3)}) {
      RewriteStats st1;
      Expr out = F.rewrite(e, P1(), st1);
      CHECK(out == e && st1.get("cmp.size0-vacuous") == 0 &&
                st1.get("cmp.diff-base") == 0,
            "program compare not decided: " << str(e) << " -> " << str(out));
      // o1 == null: false by the layout facts, which the solver has (the
      // rewriter's constants are independent without them); the others can
      // hold (null + k may equal obj + j numerically; o0 shares o3's base)
      CHECK(F.satisfiable(e) == (e != mk<PTR_EQ>(F.o1, F.nul)),
            "program compare left to the solver: " << str(e));
    }
  }
  // null + k against obj + j (symbolic): no base decision in a program
  // compare, and none for ROW without A-INB
  {
    Expr in = F.sel(F.st(F.m, ox, F.var("v")), nz);
    SeaMOptions noInb = P1();
    noInb.assumePremises = false;
    RewriteStats st;
    Expr out = F.rewrite(in, noInb, st);
    CHECK(isOpX<ITE>(out), "null + z vs o1 + x without A-INB: undecided");
    seam::Decision d;
    CHECK(R.decidePair(ox, nz, d, false) == seam::Tri::Unknown,
          "null + z vs o1 + x: program compare unknown");
  }
}

//===----------------------------------------------------------------------===//
// shadow memories: object identity, not A-INB (SeaM-null.md)
//===----------------------------------------------------------------------===//

/// addr.prune-size0 at loads and stores (docs/design/SeaM-provenance.md):
/// the ite leaves of an access address in a size-0 object are
/// dropped, valid under that access's own A-INB (inBounds of the original
/// address), not without it; only the access argument changes.
void testPruneSize0() {
  Fixture F;
  SeaMRewriter rw0(F.efac, F.reg, P1());
  const seam::Rules &R = rw0.rules();
  Expr nz = F.add({F.nul, F.z}), ox = F.add({F.o1, F.x});
  Expr idx = mk<ITE>(F.a, nz, ox);
  // a load: the null leaf dropped
  {
    Expr in = F.sel(F.m, idx);
    RewriteStats st;
    Expr out = F.rewrite(in, P1(), st);
    CHECK(out == F.sel(F.m, ox) && st.get("addr.prune-size0") == 1 &&
              st.get("premise.a-null") == 1 && st.get("premise.a-sep") == 0,
          "load: null leaf pruned (A-NULL): " << str(out));
    bool vio = false;
    Expr prem = R.inBounds(idx, 1, vio);
    CHECK(!vio && F.satisfiable(prem), "load: premise satisfiable");
    CHECK(F.equivalentUnder(in, out, prem), "load: valid under A-INB");
    CHECK(!F.equivalentUnder(in, out, F.t), "load: not valid without it");
  }
  // a store: the address of the store pruned, the value untouched (it is the
  // same pointer, stored: never pruned)
  {
    // a stored pointer is its bits (PTR_TO_BITS, as OpSem stores it)
    Expr in = F.st(F.m, idx, mk<PTR_TO_BITS>(idx));
    RewriteStats st;
    Expr out = F.rewrite(in, P1(), st);
    CHECK(out == F.st(F.m, ox, mk<PTR_TO_BITS>(idx)) &&
              st.get("addr.prune-size0") == 1,
          "store: address pruned, value kept: " << str(out));
    bool vio = false;
    Expr prem = R.inBounds(idx, 1, vio);
    Expr k = F.p;
    CHECK(F.equivalentUnder(F.sel(in, k), F.sel(out, k), prem),
          "store: valid under A-INB");
    CHECK(!F.equivalentUnder(F.sel(in, k), F.sel(out, k), F.t),
          "store: not valid without it");
  }
  // nested: only the size-0 leaves go, the other guards stay
  {
    Expr oy = F.add({F.o2, F.y});
    Expr in = F.sel(F.m, mk<ITE>(F.a, ox, mk<ITE>(F.b, nz, oy)));
    RewriteStats st;
    Expr out = F.rewrite(in, P1(), st);
    CHECK(out == F.sel(F.m, mk<ITE>(F.a, ox, oy)),
          "nested: inner null leaf pruned: " << str(out));
  }
  // a numeral leaf is kept (it may be a valid address); a zero-sized
  // allocation (o0) is pruned as null is
  {
    Expr numIdx = mk<ITE>(F.a, mk<PTR_FROM_INT>(F.num(0x40)), ox);
    RewriteStats st;
    Expr out = F.rewrite(F.sel(F.m, numIdx), P1(), st);
    CHECK(out == F.sel(F.m, numIdx) && st.get("addr.prune-size0") == 0,
          "numeral leaf kept: " << str(out));
    RewriteStats st2;
    Expr out2 =
        F.rewrite(F.sel(F.m, mk<ITE>(F.a, F.add({F.o0, F.z}), ox)), P1(), st2);
    CHECK(out2 == F.sel(F.m, ox), "size-0 allocation pruned: " << str(out2));
  }
  // every leaf size 0: a definite violation, not rewritten (the static
  // fallback runs without A-INB)
  {
    Expr allNull = mk<ITE>(F.a, nz, F.add({F.nul, F.num(4)}));
    RewriteStats st;
    Expr out = F.rewrite(F.sel(F.m, allNull), P1(), st);
    CHECK(st.get("addr.prune-size0") == 0,
          "all null: not pruned: " << str(out));
    bool vio = false;
    (void)R.inBounds(allNull, 1, vio);
    CHECK(vio, "all null: a definite violation");
  }
  // a program compare of the same pointer is not an access: not pruned
  {
    Expr cmp = mk<PTR_EQ>(idx, F.p);
    RewriteStats st;
    Expr out = F.rewrite(cmp, P1(), st);
    CHECK(st.get("addr.prune-size0") == 0, "compare: not pruned: " << str(out));
  }
  // off without A-INB, and with the option off
  {
    SeaMOptions noInb = P1();
    noInb.assumePremises = false;
    RewriteStats st;
    Expr out = F.rewrite(F.sel(F.m, idx), noInb, st);
    CHECK(out == F.sel(F.m, idx) && st.get("addr.prune-size0") == 0,
          "no A-INB: not pruned");
    SeaMOptions off = P1();
    off.pruneSize0 = false;
    RewriteStats st2;
    Expr out2 = F.rewrite(F.sel(F.m, idx), off, st2);
    CHECK(out2 == F.sel(F.m, idx), "option off: not pruned");
  }
  // a shadow memory: identity contract, no A-INB: not pruned
  {
    Expr S = F.mem("shadow-prune");
    F.reg.addShadowRoot(S);
    RewriteStats st;
    Expr out = F.rewrite(F.sel(S, idx), P1(), st);
    CHECK(out == F.sel(S, idx) && st.get("addr.prune-size0") == 0,
          "shadow: not pruned: " << str(out));
  }
}

void testShadow() {
  Fixture F;
  // a shadow memory: its start is registered (in the VC the const-array of
  // `sea.mem.const ... shadow`; a named array here: Yices has no lambdas)
  Expr S = F.mem("shadow");
  F.reg.addShadowRoot(S);
  Expr v = F.var("v"), w = F.var("w");
  auto noPremise = [&](const RewriteStats &st, const char *name) {
    CHECK(st.get("premise.a-sep") + st.get("premise.a-null") +
                      st.get("premise.a-nowrap") ==
                  0 &&
              st.get("cmp.diff-base") == 0 &&
              st.get("cmp.size0-vacuous") == 0 && st.get("arm.skip") == 0,
          name << ": a premise rule fired in a shadow memory");
  };
  // distinct bases: skip by identity, valid given the layout only
  for (auto [i, j] : {std::pair<Expr, Expr>{F.o1, F.o2},
                      {F.nul, F.o1}, // null has its own shadow cell
                      {F.o1, F.nul},
                      {F.o0, F.o1}}) { // size 0, its own base vs o1
    Expr in = F.sel(F.st(S, i, v), j);
    RewriteStats st;
    Expr out = F.rewrite(in, P1(), st);
    CHECK(out == F.sel(S, j), "shadow skip " << str(in) << " -> " << str(out));
    CHECK(st.get("shadow.distinct-base") > 0 && st.get("premise.layout") > 0,
          "shadow skip: counters");
    noPremise(st, "shadow skip");
    CHECK(F.equivalentUnder(in, out, F.t), "shadow skip: valid under layout");
    CHECK(!F.equivalent(in, out, false), "shadow skip: needs the layout");
    // with A-INB off: the same (LAYOUT is not A-INB)
    SeaMOptions noInb = P1();
    noInb.assumePremises = false;
    RewriteStats st2;
    CHECK(F.rewrite(in, noInb, st2) == out, "shadow skip with A-INB off");
  }
  // a mixed key ite(a, null, o2) against o1: both leaves by identity
  {
    Expr in = F.sel(F.st(S, mk<ITE>(F.a, F.nul, F.o2), v), F.o1);
    RewriteStats st;
    Expr out = F.rewrite(in, P1(), st);
    CHECK(out == F.sel(S, F.o1), "shadow mixed key: " << str(out));
    noPremise(st, "shadow mixed key");
    CHECK(F.equivalentUnder(in, out, F.t), "shadow mixed key: valid");
  }
  // the same key: a hit (premise-free)
  {
    Expr in = F.sel(F.st(S, F.nul, v), F.nul);
    RewriteStats st;
    CHECK(F.rewrite(in, P1(), st) == v, "shadow hit on null");
  }
  // not decided by identity: equal numerals (o0 is placed at o3's base),
  // a nonzero offset (not a key): kept or expanded, valid with no premise
  for (auto [i, j] : {std::pair<Expr, Expr>{F.o3, F.o0},
                      {F.add({F.o1, F.num(4)}), F.o2},
                      {F.add({F.o1, F.x}), F.o2}}) {
    Expr in = F.sel(F.st(S, i, v), j);
    RewriteStats st;
    Expr out = F.rewrite(in, P1(), st);
    CHECK(out != F.sel(S, j) && st.get("shadow.distinct-base") == 0,
          "shadow undecided: " << str(in) << " -> " << str(out));
    noPremise(st, "shadow undecided");
    CHECK(F.equivalent(in, out, false), "shadow undecided: premise-free");
  }
  // control: the same read in a data memory uses A-INB
  {
    RewriteStats st;
    Expr in = F.sel(F.st(F.m, F.o1, v), F.nul);
    CHECK(F.rewrite(in, P1(), st) == F.sel(F.m, F.nul) &&
              st.get("cmp.size0-vacuous") > 0,
          "data memory: cmp.size0-vacuous");
  }
  // through an ite of memories (a join)
  {
    Expr in = F.sel(mk<ITE>(F.a, F.st(S, F.o1, v), S), F.o2);
    RewriteStats st;
    Expr out = F.rewrite(in, P1(), st);
    CHECK(out == F.sel(S, F.o2), "shadow join: " << str(out));
    noPremise(st, "shadow join");
  }
  // WOW-COMMUTE by identity (LAYOUT), into allocation order
  {
    SeaMOptions sm; // Store-Map on (the commutes are its rules)
    Expr in = F.st(F.st(S, F.o2, v), F.o1, w);
    RewriteStats st;
    Expr out = F.rewrite(in, sm, st);
    CHECK(out == F.st(F.st(S, F.o1, w), F.o2, v),
          "shadow commute: " << str(out));
    CHECK(st.get("wow.commute") > 0 && st.get("premise.layout") > 0,
          "shadow commute: counters");
    noPremise(st, "shadow commute");
    CHECK(F.equivalentUnder(in, out, F.t), "shadow commute: valid");
    // equal numerals: no commute
    RewriteStats st2;
    Expr in2 = F.st(F.st(S, F.o3, v), F.o0, w);
    CHECK(F.rewrite(in2, sm, st2) == in2, "shadow: no commute o0 / o3");
  }
  // the Decision: rule and premise recorded
  {
    SeaMRewriter rw(F.efac, F.reg, P1());
    seam::Decision d;
    CHECK(rw.rules().decidePair(F.o1, F.nul, d, false, true) == seam::Tri::No &&
              d.uses(seam::PremLayout) && !d.uses(seam::PremProgram) &&
              d.reasons.size() == 1 &&
              std::string(d.reasons[0].rule) == "shadow.distinct-base",
          "decision: shadow.distinct-base, LAYOUT");
    seam::Decision d2;
    CHECK(rw.rules().decidePair(F.o1, F.nul, d2, false, false) ==
              seam::Tri::Unknown,
          "decision: a program compare is not decided by identity");
    CHECK(rw.rules().shadowMemory(F.st(S, F.o1, v)) &&
              !rw.rules().shadowMemory(F.st(F.m, F.o1, v)),
          "shadowMemory");
  }
}

//===----------------------------------------------------------------------===//
// random terms: sound, and a normal form
//===----------------------------------------------------------------------===//

struct Rng {
  unsigned long s;
  explicit Rng(unsigned long seed) : s(seed) {}
  unsigned next(unsigned n) {
    s = s * 6364136223846793005UL + 1442695040888963407UL;
    return (s >> 33) % n;
  }
};

struct Gen {
  Fixture &F;
  Rng rng;
  /// also pointers that are sums over ites with more than maxPullLeaves
  /// leaves (the ARM case), and ites of numeral offsets
  bool big = false;
  Gen(Fixture &F, unsigned long seed, bool big = false)
      : F(F), rng(seed), big(big) {}

  Expr bigBase(unsigned depth) {
    if (depth == 0 || rng.next(4) == 0) {
      Expr b = rng.next(5) == 0 ? F.o5 : base();
      return rng.next(3) == 0 ? F.add({b, F.num(4 * rng.next(4))}) : b;
    }
    return mk<ITE>(cond(), bigBase(depth - 1), bigBase(depth - 1));
  }
  Expr bigOffset(unsigned depth) {
    if (depth == 0 || rng.next(3) == 0)
      return rng.next(5) == 0 ? F.x : F.num(4 * rng.next(8));
    return mk<ITE>(cond(), bigOffset(depth - 1), bigOffset(depth - 1));
  }

  Expr offset() {
    switch (rng.next(7)) {
    case 0:
      return F.num(0);
    case 1:
      return F.num(4);
    case 2:
      return F.num(8);
    case 3:
      return F.x;
    case 4:
      return F.y;
    case 5:
      return F.add({F.x, F.num(4)});
    default:
      return F.num(12);
    }
  }
  Expr base() {
    switch (rng.next(3)) {
    case 0:
      return F.o1;
    case 1:
      return F.o2;
    default:
      return F.o3;
    }
  }
  Expr cond() {
    switch (rng.next(3)) {
    case 0:
      return F.a;
    case 1:
      return F.b;
    default:
      return F.c;
    }
  }
  Expr ptr(unsigned depth) {
    if (big) {
      switch (rng.next(6)) {
      case 0:
        return F.add({bigBase(3), bigOffset(rng.next(3))});
      case 1:
        return F.add({base(), bigOffset(3)});
      default:
        break;
      }
    }
    unsigned k = rng.next(depth ? 6 : 4);
    switch (k) {
    case 0:
      return base();
    case 1:
    case 2:
      return F.add({base(), offset()});
    case 3:
      return F.add({F.add({base(), offset()}), F.num(4 * rng.next(3))});
    case 4:
      return mk<ITE>(cond(), ptr(depth - 1), ptr(depth - 1));
    default:
      return F.add({mk<ITE>(cond(), base(), base()), offset()});
    }
  }
  Expr value() { return rng.next(3) == 0 ? F.z : F.num(1 + rng.next(5)); }
  Expr mem(unsigned depth) {
    if (depth == 0)
      return rng.next(2) ? F.m : F.m2;
    switch (rng.next(5)) {
    case 0:
      return mk<ITE>(cond(), mem(depth - 1), mem(depth - 1));
    default:
      return F.st(mem(depth - 1), ptr(1), value());
    }
  }
  Expr read() { return F.sel(mem(4), ptr(1)); }
};

/// The pointer atoms (registered bases, pointer constants) of \p e that
/// carry provenance: not below an address observation (ADDR, PTR_TO_INT; a
/// stored pointer's bits, PTR_TO_BITS, are read back by ptr.load-resolve).
void provenanceAtoms(const Expr &e, std::set<Expr> &out, std::set<Expr> &seen) {
  if (!seen.insert(e).second)
    return;
  if (isOpX<ADDR>(e) || isOpX<PTR_TO_INT>(e))
    return;
  if (op::ptr::isPtrConst(e) || op::ptr::isSegment(e)) {
    out.insert(e);
    return;
  }
  for (size_t i = 0; i < e->arity(); ++i)
    provenanceAtoms(e->arg(i), out, seen);
}

/// No rewrite gives provenance back from integer arithmetic: every pointer
/// atom at the root of a node chain of \p out (through ites) carries
/// provenance in \p in (a cast sum from_int(to_int(p) + x) never becomes
/// the node p + x).
bool noCastToNode(const Expr &in, const Expr &out) {
  std::set<Expr> atoms, seen;
  provenanceAtoms(in, atoms, seen);
  bool ok = true;
  std::set<Expr> visited;
  std::function<void(const Expr &)> roots = [&](const Expr &r) {
    if (isOpX<ITE>(r)) {
      roots(r->arg(1));
      roots(r->arg(2));
    } else if (op::ptr::isPtrIndex(r)) {
      roots(op::ptr::base(r));
    } else if ((op::ptr::isPtrConst(r) || op::ptr::isSegment(r)) &&
               !atoms.count(r)) {
      ok = false;
    }
  };
  // (below an observation a node is an address, not a provenance)
  std::function<void(const Expr &)> walk = [&](const Expr &e) {
    if (!visited.insert(e).second || isOpX<ADDR>(e) || isOpX<PTR_TO_INT>(e))
      return;
    if (op::ptr::isPtrIndex(e))
      roots(op::ptr::base(e));
    for (size_t i = 0; i < e->arity(); ++i)
      walk(e->arg(i));
  };
  walk(out);
  return ok;
}

/// The registered bases \p e mentions outside reads and memories (as
/// seam::Rules::mentionsBase reads a term).
void basesOf(const BaseRegistry &reg, const Expr &e, std::set<Expr> &out) {
  std::set<Expr> seen;
  std::function<void(const Expr &)> walk = [&](const Expr &n) {
    if (!seen.insert(n).second)
      return;
    if (reg.isBase(n)) {
      out.insert(n);
      return;
    }
    if (isOpX<SELECT>(n) || isOpX<STORE>(n))
      return;
    for (size_t i = 0; i < n->arity(); ++i)
      walk(n->arg(i));
  };
  walk(e);
}

/// The access and alias positions of \p e (select / store indices, the
/// pointers of IS_OVERLAP / PTR_EQ), each by the leaves of its ite spine.
void addressLeaves(const Expr &e, std::vector<Expr> &out) {
  std::set<Expr> seen;
  std::function<void(const Expr &)> leaves = [&](const Expr &a) {
    if (isOpX<ITE>(a)) {
      leaves(a->arg(1));
      leaves(a->arg(2));
    } else {
      out.push_back(a);
    }
  };
  std::function<void(const Expr &)> walk = [&](const Expr &n) {
    if (!seen.insert(n).second)
      return;
    if (isOpX<SELECT>(n) || isOpX<STORE>(n))
      leaves(n->arg(1));
    if (isOpX<IS_OVERLAP>(n)) {
      leaves(n->arg(0));
      leaves(n->arg(2));
    }
    if (isOpX<PTR_EQ>(n)) {
      leaves(n->arg(0));
      leaves(n->arg(1));
    }
    for (size_t i = 0; i < n->arity(); ++i)
      walk(n->arg(i));
  };
  walk(e);
}

/// No leaf gains a base (docs/design/PtrSegment.md, "The invariant"): every
/// base an address leaf of \p out mentions is one an address leaf of \p in
/// mentions.
bool noLeafGainsBase(const BaseRegistry &reg, const Expr &in, const Expr &out) {
  std::vector<Expr> li, lo;
  addressLeaves(in, li);
  addressLeaves(out, lo);
  std::set<Expr> had;
  for (const Expr &l : li)
    basesOf(reg, l, had);
  for (const Expr &l : lo) {
    std::set<Expr> b;
    basesOf(reg, l, b);
    for (const Expr &x : b)
      if (!had.count(x))
        return false;
  }
  return true;
}

void testRandom(unsigned count, bool big = false, bool segments = false) {
  Fixture F(segments);
  Gen g(F, big ? 20261101 : 20260501, big);
  unsigned unsound = 0, notNormal = 0, noInbUnsound = 0, resolved = 0;
  uint64_t armSkips = 0;
  for (unsigned i = 0; i < count; ++i) {
    Expr in = g.read();
    if (getenv("SEAM_TEST_VERBOSE"))
      llvm::errs() << "random " << i << ": " << str(in) << "\n";
    RewriteStats st;
    Expr out = F.rewrite(in, SeaMOptions(), st);
    armSkips += st.get("arm.skip");
    if (getenv("SEAM_TEST_VERBOSE"))
      llvm::errs() << "  rewritten: " << str(out) << "\n";
    if (!isOpX<SELECT>(out) && !isOpX<ITE>(out))
      ++resolved;
    if (getenv("SEAM_TEST_VERBOSE"))
      llvm::errs() << "  checking\n";
    if (!F.equivalent(in, out, true)) {
      ++unsound;
      llvm::errs() << "FAIL: random " << i << " unsound: " << str(in) << " ~> "
                   << str(out) << "\n";
    }
    if (!noCastToNode(in, out)) {
      ++unsound;
      llvm::errs() << "FAIL: random " << i
                   << " cast became a node: " << str(out) << "\n";
    }
    if (!noLeafGainsBase(F.reg, in, out)) {
      ++unsound;
      llvm::errs() << "FAIL: random " << i
                   << " a leaf gained a base: " << str(out) << "\n";
    }
    if (getenv("SEAM_TEST_VERBOSE"))
      llvm::errs() << "  checked\n";
    RewriteStats st2;
    Expr again = F.rewrite(out, SeaMOptions(), st2);
    if (again != out) {
      ++notNormal;
      if (notNormal <= 3)
        llvm::errs() << "FAIL: random " << i
                     << " not a normal form: " << str(out) << " ~> "
                     << str(again) << "\n";
    }
    if (getenv("SEAM_TEST_VERBOSE"))
      llvm::errs() << "  idempotent\n";
    // a program compare of two pointers: valid over plain bit-vectors (no
    // layout), A-INB never used
    {
      Expr cmp = mk<PTR_EQ>(g.ptr(1), g.ptr(1));
      RewriteStats stc;
      Expr oc = F.rewrite(cmp, SeaMOptions(), stc);
      if (stc.get("cmp.diff-base") != 0 || !F.equivalent(cmp, oc, false)) {
        ++noInbUnsound;
        llvm::errs() << "FAIL: random " << i << " program compare: " << str(cmp)
                     << " ~> " << str(oc) << "\n";
      }
    }
    SeaMOptions noInb;
    noInb.assumePremises = false;
    RewriteStats st3;
    Expr o3 = F.rewrite(in, noInb, st3);
    if (getenv("SEAM_TEST_VERBOSE"))
      llvm::errs() << "  noinb rewritten: " << str(o3) << "\n";
    if (st3.get("cmp.diff-base") != 0 || !F.equivalent(in, o3, false)) {
      ++noInbUnsound;
      llvm::errs() << "FAIL: random " << i << " with A-INB off: " << str(in)
                   << " ~> " << str(o3) << "\n";
    }
  }
  CHECK(!big || armSkips > 0, "random-arm: ARM never fired");
  CHECK(unsound == 0, "random: " << unsound << " unsound rewrites");
  CHECK(noInbUnsound == 0, "random: A-INB off: " << noInbUnsound);
  CHECK(notNormal == 0,
        "random: " << notNormal << " results are not normal forms");
  llvm::outs() << (big ? "random-arm" : "random")
               << (segments ? "-segments" : "") << ": terms=" << count
               << " arm-skips=" << armSkips << " resolved-to-value=" << resolved
               << " unsound=" << unsound << " not-normal=" << notNormal << "\n";
}

} // namespace

/// Provenance: a decision over several leaf pairs
/// reports every rule and premise it used, not the first one's. The first
/// pair below is decided by the same base (no assumption), the second needs
/// A-INB (two objects): the Decision must carry both, and the counters of the
/// rewrite that uses it must show the premise.
/// ptr.load-resolve (PtrSort S1.6b): a loaded pointer whose bits are a
/// stored pointer is that pointer; through ites of loaded values within the
/// leaf bound, or over the DAG with resolveIteNodes (S4)
void testLoadResolve() {
  Fixture F;
  auto bits = [&](const Expr &p) { return mk<PTR_TO_BITS>(p); };
  Expr ld = F.sel(F.m, F.q); // a load nothing resolves
  F.expect("load-resolve", mk<PTR_FROM_BITS>(bits(F.add({F.o1, F.num(4)}))),
           F.add({F.o1, F.num(4)}), {"ptr.load-resolve"});
  F.expect("load-resolve-ite", mk<PTR_FROM_BITS>(mk<ITE>(F.a, bits(F.o1), ld)),
           mk<ITE>(F.a, F.o1, mk<PTR_FROM_BITS>(ld)), {"ptr.load-resolve-ite"});
  // six leaves: over the leaf bound (4); a DAG of 5 ites
  Expr conds[] = {F.a, F.b, F.c, F.a, F.b};
  Expr ptrs[] = {F.o1, F.o2, F.o3, F.o5, F.add({F.o1, F.num(8)}), F.o4};
  Expr it = bits(ptrs[5]), want = ptrs[5];
  for (int k = 4; k >= 0; --k) {
    it = mk<ITE>(conds[k], bits(ptrs[k]), it);
    want = mk<ITE>(conds[k], ptrs[k], want);
  }
  Expr in = mk<PTR_FROM_BITS>(it);
  RewriteStats st;
  CHECK(F.rewrite(in, P1(), st) == in, "six leaves: over the leaf bound");
  SeaMOptions dag = P1();
  dag.resolveIteNodes = 8;
  RewriteStats sd;
  Expr out = F.rewrite(in, dag, sd);
  CHECK(sd.get("ptr.load-resolve-ite-dag") == 1 && out == want &&
            F.wellTyped(out) && F.equivalent(in, out, false),
        "dag resolve: " << str(out));
  // over the node bound: unchanged
  dag.resolveIteNodes = 4;
  RewriteStats s4;
  CHECK(F.rewrite(in, dag, s4) == in, "dag resolve: node bound");
}

void testProvenance() {
  Fixture F;
  Expr v = F.var("v");
  Expr near = F.add({F.o1, F.num(4)});
  Expr far = F.add({F.o1, F.num(8)});
  Expr other = F.add({F.o2, F.num(4)});
  auto hasReason = [](const seam::Decision &d, const char *rule,
                      unsigned premises) {
    for (const seam::Decision::Reason &r : d.reasons)
      if (std::string(r.rule) == rule && r.premises == premises)
        return true;
    return false;
  };
  {
    RewriteStats stats;
    seam::Rules rules(F.efac, F.reg, stats, P1());
    // ite(a, o1 + 4, o2 + 4) = o1 + 8: (same base, different numerals), then
    // (different objects)
    Expr l = mk<ITE>(F.a, near, other);
    seam::Decision d;
    CHECK(rules.decideEq(l, far, d, /*diffBase=*/true) == seam::Tri::No,
          "provenance: decided No");
    CHECK(hasReason(d, "cmp.same-base", seam::PremNone) &&
              hasReason(d, "cmp.diff-base", seam::PremASep) &&
              d.reasons.size() == 2,
          "provenance: both leaf pairs reported, " << d.reasons.size());
    CHECK(d.premises == seam::PremASep && d.uses(seam::PremASep),
          "provenance: the premise of the second pair is not lost");
    // the order of the pairs does not matter
    seam::Decision d2;
    CHECK(rules.decideEq(mk<ITE>(F.a, other, near), far, d2, true) ==
                  seam::Tri::No &&
              d2.premises == seam::PremASep && d2.reasons.size() == 2,
          "provenance: pair order");
    // a program compare (diffBase false) does not decide the cross pair
    seam::Decision d3;
    CHECK(rules.decideEq(l, far, d3, /*diffBase=*/false) ==
                  seam::Tri::Unknown &&
              d3.reasons.empty(),
          "provenance: no decision, no reason");
    // one base only: no premise at all
    seam::Decision d4;
    CHECK(rules.decideEq(mk<ITE>(F.a, near, F.add({F.o1, F.num(12)})), far, d4,
                         true) == seam::Tri::No &&
              d4.premises == seam::PremNone && d4.reasons.size() == 1,
          "provenance: same base only needs nothing");
    // a decision without a premise stays separate from one with it: a Yes
    seam::Decision d5;
    CHECK(rules.decideEq(far, far, d5, true) == seam::Tri::Yes &&
              hasReason(d5, "cmp.refl", seam::PremNone) &&
              d5.premises == seam::PremNone,
          "provenance: refl");
  }
  // the counters of the rewrite: every reason, and premise.a-sep once
  {
    Expr l = mk<ITE>(F.a, near, other);
    Expr in = F.sel(F.st(F.m, l, v), far);
    RewriteStats st;
    Expr out = F.rewrite(in, P1(), st);
    CHECK(out == F.sel(F.m, far), "provenance rewrite: " << str(out));
    CHECK(st.get("row.store-skip") == 1 && st.get("cmp.same-base") >= 1 &&
              st.get("cmp.diff-base") >= 1,
          "provenance: every reason counted");
    CHECK(st.get("premise.a-sep") == 1, "provenance: premise counted once");
    CHECK(F.equivalent(in, out, true), "provenance rewrite: unsound");
    // same base only: no premise counted
    Expr in2 = F.sel(F.st(F.m, near, v), far);
    RewriteStats st2;
    Expr out2 = F.rewrite(in2, P1(), st2);
    CHECK(out2 == F.sel(F.m, far) && st2.get("premise.a-sep") == 0,
          "provenance: same-base skip uses no premise");
    // A-INB off: the cross pair is not decided, no premise
    SeaMOptions off = P1();
    off.assumePremises = false;
    RewriteStats st3;
    Expr out3 = F.rewrite(in, off, st3);
    CHECK(st3.get("premise.a-sep") == 0 && st3.get("cmp.diff-base") == 0 &&
              F.equivalent(in, out3, false),
          "provenance: A-INB off, no premise");
  }
  // ARM across bases carries the premise; ARM on one base does not
  {
    Expr big = mk<ITE>(F.a, mk<ITE>(F.b, F.o1, F.o2),
                       mk<ITE>(F.c, F.o3, mk<ITE>(F.b, F.o1, F.o4)));
    Expr sum = F.add({big, F.num(8)});
    RewriteStats stats;
    seam::Rules rules(F.efac, F.reg, stats, P1());
    seam::Decision d;
    CHECK(rules.decideEq(sum, F.add({F.o5, F.y}), d, true) == seam::Tri::No &&
              hasReason(d, "arm.skip", seam::PremASep) &&
              d.premises == seam::PremASep,
          "provenance: ARM across bases uses A-INB");
    // a size-0 provenance dropped by ARM (cmp.size0-vacuous): A-SEP when it
    // faces only other bases, A-NULL when it faces the same size-0 base
    Expr bigN = mk<ITE>(F.a, mk<ITE>(F.b, F.o1, F.nul),
                        mk<ITE>(F.c, F.o3, mk<ITE>(F.b, F.o1, F.o4)));
    Expr sumN = F.add({bigN, F.num(8)});
    seam::Decision dS;
    CHECK(rules.decideEq(sumN, F.add({F.o5, F.y}), dS, true) == seam::Tri::No &&
              hasReason(dS, "cmp.size0-vacuous", seam::PremASep) &&
              !dS.uses(seam::PremANull),
          "provenance: ARM size-0 drop across bases uses A-SEP");
    seam::Decision dN;
    CHECK(rules.decideEq(sumN, F.add({F.nul, F.num(8)}), dN, true) ==
                  seam::Tri::No &&
              hasReason(dN, "cmp.size0-vacuous", seam::PremANull),
          "provenance: ARM size-0 drop against the same size-0 base uses "
          "A-NULL");
    Expr offs =
        mk<ITE>(F.a, mk<ITE>(F.b, F.num(4), F.num(8)),
                mk<ITE>(F.c, F.num(12), mk<ITE>(F.b, F.num(16), F.num(20))));
    seam::Decision d2;
    CHECK(rules.decideEq(F.add({F.o1, offs}), F.add({F.o1, F.num(100)}), d2,
                         true) == seam::Tri::No &&
              hasReason(d2, "arm.skip", seam::PremNone) &&
              d2.premises == seam::PremNone,
          "provenance: ARM on one base needs no assumption");
    RewriteStats st;
    Expr in = F.sel(F.st(F.m, sum, v), F.add({F.o5, F.y}));
    F.rewrite(in, P1(), st);
    CHECK(st.get("arm.skip-diff-base") == 1 && st.get("premise.a-sep") == 1,
          "provenance: cross-base ARM skip counted");
    RewriteStats st2;
    F.rewrite(
        F.sel(F.st(F.m, F.add({F.o1, offs}), v), F.add({F.o1, F.num(100)})),
        P1(), st2);
    CHECK(st2.get("arm.skip") >= 1 && st2.get("arm.skip-diff-base") == 0 &&
              st2.get("premise.a-sep") == 0,
          "provenance: same-base ARM skip uses no premise");
  }
  // the commutes of Store-Map name the premise
  {
    RewriteStats st;
    Expr chain = F.st(F.st(F.m, F.add({F.o2, F.num(4)}), v),
                      F.add({F.o1, F.num(4)}), F.var("w"));
    F.rewrite(chain, SeaMOptions(), st);
    CHECK(st.get("wow.commute") >= 1 &&
              st.get("wow.commute") + st.get("smap.commute") ==
                  st.get("premise.a-sep"),
          "provenance: commute counted as a premise use");
  }
}

/// view.node / view.node-ite: a node chain keeps its pointer operand's
/// provenance whatever its indices mention; an ite operand whose leaves all
/// point into one object gives that object (offset: the ite of the leaves'
/// offsets). Cast sums (from_int) keep no provenance.
void testNodeView() {
  Fixture F;
  Expr v = F.var("v");
  SeaMRewriter rw0(F.efac, F.reg, P1());
  const seam::Rules &R = rw0.rules();
  auto viewBase = [&](const Expr &e) -> Expr {
    std::optional<seam::PtrView> pv = R.view(e);
    return pv ? pv->base : Expr();
  };
  // an index that mentions another base: o1 + (to_int(o2) & 0xf0) is a
  // pointer into o1 (in its bounds whatever o2's address)
  Expr mask = mk<BAND>(mk<PTR_TO_INT>(F.o2), F.num(0xf0));
  Expr pm = F.add({F.o1, mask});
  CHECK(viewBase(pm) == F.o1, "node-view: index mentions o2: into o1");
  // decided by the view under A-SEP; base: no view, ARM top (the mask of a
  // base), undecided
  F.expect("node-view-skip", F.sel(F.st(F.m, F.add({F.o2, F.x}), v), pm),
           F.sel(F.m, pm), {"row.store-skip", "cmp.diff-base"},
           /*usesInb=*/true);
  // o1 + (o2 - o1) as a node: a pointer into o1 (its A-INB fails: the
  // bounds job reports it); the cast-sum form has no view
  Expr cast = mk<BSUB>(mk<PTR_TO_INT>(F.o2), mk<PTR_TO_INT>(F.o1));
  Expr pc = F.add({F.o1, cast});
  CHECK(viewBase(pc) == F.o1, "node-view: o1 + (o2 - o1) is into o1");
  {
    bool violated = false;
    Expr inb = R.inBounds(pc, 1, violated);
    CHECK(!F.satisfiable(inb),
          "node-view: o1 + (o2 - o1) breaks A-INB of o1: " << str(inb));
  }
  Expr fc = mk<PTR_FROM_INT>(mk<BADD>(mk<PTR_TO_INT>(F.o1), cast));
  CHECK(!viewBase(fc), "node-view: from_int keeps no provenance");
  CHECK(!viewBase(F.add({fc, F.x})),
        "node-view: a node over from_int has no view");
  // an ite operand, every leaf into o1 (one leaf's offset mentions o2)
  Expr it = mk<ITE>(F.a, F.add({F.o1, F.num(4)}),
                    mk<ITE>(F.b, F.o1, F.add({F.o1, mask})));
  Expr pi = op::ptr::ptrIndex(op::PtrOpKind::PTR_INDEX, it, {{F.y, 1}}, 0, 0);
  CHECK(viewBase(pi) == F.o1, "node-view: ite operand, leaves into o1");
  // ARM gives it the o1 entry only when no leaf offset mentions a base
  {
    Expr it2 = mk<ITE>(F.a, F.add({F.o1, F.num(4)}), mk<ITE>(F.b, F.o1, F.o1));
    Expr pi2 =
        op::ptr::ptrIndex(op::PtrOpKind::PTR_INDEX, it2, {{F.y, 1}}, 0, 0);
    AddrRangeAnalysis an(F.reg);
    const AddrRangeMap &m2 = an.alpha(pi2);
    CHECK(!m2.isTop() && m2.size() == 1 &&
              m2.entries()[0].first == F.reg.lookup(F.o1)->order,
          "node-view: ARM of the ite node: the o1 entry");
    CHECK(an.alpha(pi).isTop(), "node-view: ARM top with a masked base");
  }
  // (the node is not pulled into its ite here: maxPullLeaves 2 < 3 leaves,
  // as an index ite with many leaves blocks the pull in a VC; a pulled ite
  // under an observation is not cancelled, the open sub.obs-ite case)
  SeaMOptions noPull = P1();
  noPull.maxPullLeaves = 2;
  // a difference of two pointers into o1, one the ite node: base-free, exact
  {
    Expr in = mk<PTR_DIFF>(pi, F.add({F.o1, F.x}));
    RewriteStats st;
    Expr out = F.rewrite(in, noPull, st);
    CHECK(st.get("diff.same-base") >= 1,
          "node-view: diff.same-base: " << str(out));
    CHECK(F.equivalent(in, out, false), "node-view: diff exact");
    Expr in2 = mk<BSUB>(mk<PTR_TO_INT>(pi), mk<PTR_TO_INT>(F.add({F.o1, F.x})));
    RewriteStats st2;
    Expr out2 = F.rewrite(in2, noPull, st2);
    CHECK(st2.get("sub.same-base") >= 1,
          "node-view: sub.same-base: " << str(out2));
    CHECK(F.equivalent(in2, out2, false), "node-view: sub exact");
  }
  // a read through the ite node over a write to o2: skipped (A-SEP)
  F.expect("node-view-ite-skip", F.sel(F.st(F.m, F.add({F.o2, F.x}), v), pi),
           F.sel(F.m, pi), {"row.store-skip", "cmp.diff-base"},
           /*usesInb=*/true, noPull);
  // leaves into different objects: no view
  Expr mixed = op::ptr::ptrIndex(op::PtrOpKind::PTR_INDEX,
                                 mk<ITE>(F.a, F.o1, F.o2), {{F.y, 1}}, 0, 0);
  CHECK(!viewBase(mixed), "node-view: mixed leaves: no view");
  // over the leaf cap (maxDecideLeaves distinct leaves): no view, counted
  {
    Expr wide = F.o1;
    for (unsigned k = 0; k < 9; ++k)
      wide = mk<ITE>(k % 2 ? F.b : F.c, F.add({F.o1, F.num(16 + 4 * k)}), wide);
    Expr pw =
        op::ptr::ptrIndex(op::PtrOpKind::PTR_INDEX, wide, {{F.y, 1}}, 0, 0);
    RewriteStats st;
    seam::Rules rules(F.efac, F.reg, st, P1());
    CHECK(!rules.view(pw) && st.get("view.node-ite-cap") == 1,
          "node-view: over the cap: no view, counted");
  }
  // no rule turns a cast sum into a node: reads at from_int(to_int(p) + x)
  // over stores whose addresses do not mention o1, so o1 has no provenance
  // in the input and any node over it in the output is caught
  for (const Expr &p : {F.o1, F.add({F.o1, F.num(8)}),
                        Expr(mk<ITE>(F.a, F.o1, F.add({F.o1, F.num(4)})))}) {
    Expr idx = mk<PTR_FROM_INT>(mk<BADD>(mk<PTR_TO_INT>(p), F.num(4)));
    for (const Expr &mm :
         {F.st(F.m, F.add({F.o2, F.x}), v), F.st(F.m, F.add({F.o3, F.y}), v)}) {
      Expr in = F.sel(mm, idx);
      // the check itself: the planted rewrite of the cast sum into the node
      // p + 4 is caught
      CHECK(!noCastToNode(in, F.sel(mm, F.add({F.o1, F.num(4)}))),
            "node-view: the cast check misses a planted node");
      RewriteStats st;
      Expr out = F.rewrite(in, SeaMOptions(), st);
      CHECK(noCastToNode(in, out),
            "node-view: a cast sum became a node: " << str(out));
      CHECK(F.equivalent(in, out, false), "node-view: cast read exact");
    }
  }
}

/// The metadata provenance (Rules::prov) and the object view: an object
/// decision reads a view's base only when it is the pointer's provenance
/// (provAgrees), ARM included (armInbGap); ite.same keeps a branch only for
/// one canonical form with the accesses of the other branch.
void testProvGuard() {
  Fixture F;
  using K = seam::Rules::ProvKind;
  Expr v = F.var("v");
  auto toInt = [](const Expr &e) { return Expr(mk<PTR_TO_INT>(e)); };
  // with simplify (as sea-vc --seam): x * 1 is x in the flat forms
  SeaMOptions opts = P1();
  opts.simplify = true;
  {
    RewriteStats st;
    seam::Rules R(F.efac, F.reg, st, opts);
    // prov mirrors the fat-pointer lowering
    CHECK(R.prov(F.o1).kind == K::Obj && R.prov(F.o1).base == F.o1.get(),
          "prov: a base is its own object");
    CHECK(R.prov(F.add({F.o1, toInt(F.o2)})).base == F.o1.get(),
          "prov: a node has its pointer operand's");
    CHECK(R.prov(mk<ITE>(F.a, F.o1, F.add({F.o1, F.x}))).base == F.o1.get(),
          "prov: an ite of one object");
    CHECK(R.prov(mk<ITE>(F.a, F.o1, F.o2)).kind == K::Mixed,
          "prov: an ite of two objects is mixed");
    CHECK(R.prov(mk<PTR_FROM_INT>(F.x)).kind == K::NoObj &&
              R.prov(F.p).kind == K::NoObj,
          "prov: from_int and a pointer constant have no object");
    CHECK(R.prov(mk<PTR_FROM_BITS>(F.sel(F.m2, F.o3))).kind == K::Unknown,
          "prov: a loaded pointer is unknown");
    CHECK(R.prov(toInt(F.o2)).base == F.o2.get(),
          "prov: an observation has its argument's");
    // a node over from_int whose index holds o1: its value reads as a
    // pointer into o1, its object is none: no object view, counted once
    Expr nf = F.add({mk<PTR_FROM_INT>(F.x), toInt(F.o1)});
    std::optional<seam::PtrView> vv = R.valueView(nf);
    CHECK(vv && vv->base == F.o1, "prov: the value view of nf is into o1");
    CHECK(!R.view(nf) && !R.view(nf),
          "prov: no object view of a pointer with no object");
    CHECK(st.get("view.prov-refused") == 1 &&
              st.get("view.prov-refused-noobj") == 1,
          "prov: the refusal counted once, as no object: "
              << st.get("view.prov-refused"));
    // ARM: o1 at [4, 4] is inside o1, yet o1 is not nf4's object
    Expr nf4 = F.add({mk<PTR_FROM_INT>(F.num(4)), toInt(F.o1)});
    CHECK(R.armAllIn(nf4, 1), "prov: ARM reads nf4 inside o1");
    CHECK(R.armInbGap(nf4, 1) && st.get("arm.prov-refused") == 1,
          "prov: ARM refuses a provenance that is not the pointer's");
    CHECK(!R.armInbGap(F.add({F.o1, F.x}), 1),
          "prov: ARM keeps a node's own object");
    // no decision across objects for nf4 against o2 (the store stays)
    Expr in = F.sel(F.st(F.m, nf4, v), F.add({F.o2, F.x}));
    RewriteStats st2;
    Expr out = F.rewrite(in, opts, st2);
    CHECK(st2.get("premise.a-sep") == 0 && st2.get("row.store-skip") == 0,
          "prov: no A-SEP decision for a pointer with no object: " << str(out));
  }
  // ite.same: one value into two objects (erased forms) stays an ite
  {
    Expr t = F.add({F.o1, toInt(F.o2)}), e = F.add({F.o2, toInt(F.o1)});
    Expr in = mk<ITE>(F.a, t, e);
    {
      RewriteStats st0;
      seam::Rules R(F.efac, F.reg, st0, opts);
      CHECK(R.sameAddr(t, e) && R.canon(t) != R.canon(e),
            "ite.same: equal erased forms, two canonical forms");
    }
    RewriteStats st;
    Expr out = F.rewrite(in, opts, st);
    CHECK(isOpX<ITE>(out) && st.get("ite.same") == 0 &&
              st.get("ite.same-erase-refused") >= 1,
          "ite.same: erased forms alone keep the ite: " << str(out));
  }
  // one canonical form without accesses: kept (a node and its flat twin)
  {
    Expr n =
        op::ptr::ptrIndex(op::PtrOpKind::PTR_INDEX, F.o1, {{F.x, 4}}, 0, 0);
    Expr n2 = op::ptr::ptrIndex(op::PtrOpKind::PTR_INDEX,
                                F.add({F.o1, F.num(0)}), {{F.x, 4}}, 0, 0);
    RewriteStats st;
    seam::Rules R(F.efac, F.reg, st, opts);
    CHECK(R.sameAccesses(n, n2), "ite.same: no access, nothing to include");
  }
  // one canonical form, an access of the kept branch the other branch does
  // not make: refused; made by the other branch unguarded: kept
  {
    Expr nf = op::ptr::ptrIndex(op::PtrOpKind::PTR_INDEX_NUSW, F.o1, {{F.x, 4}},
                                0, 0);
    Expr nu =
        op::ptr::ptrIndex(op::PtrOpKind::PTR_INDEX, F.o1, {{F.x, 4}}, 0, 0);
    RewriteStats st;
    seam::Rules R(F.efac, F.reg, st, opts);
    Expr rf = F.sel(F.m2, nf), ru = F.sel(F.m2, nu);
    CHECK(R.canon(rf) == R.canon(ru), "ite.same: one canonical form");
    CHECK(!R.sameAccesses(ru, rf), "ite.same: the read at nu is not rf's");
    Expr both = mk<BADD>(ru, rf);
    CHECK(R.sameAccesses(ru, both), "ite.same: e reads ru, unguarded");
    Expr guarded = mk<BADD>(mk<ITE>(F.a, ru, F.x), rf);
    CHECK(!R.sameAccesses(ru, guarded), "ite.same: e reads ru under an ite");
  }
  // one canonical form, two provenances: canon equates a plain sum o1 + 4x
  // (prov Unknown; a pointer-sorted bvadd, not built under --seam) with the
  // node at its address (prov Obj o1). Keeping the node would give the ite
  // o1's provenance, keeping the sum would drop it: the ite stays
  {
    Expr n =
        op::ptr::ptrIndex(op::PtrOpKind::PTR_INDEX, F.o1, {{F.x, 4}}, 0, 0);
    Expr sum = mk<BADD>(F.o1, mk<BMUL>(F.x, F.num(4)));
    {
      RewriteStats st0;
      seam::Rules R(F.efac, F.reg, st0, opts);
      CHECK(R.canon(n) == R.canon(sum), "ite.same-prov: one canonical form");
      CHECK(R.prov(n).kind == K::Obj && R.prov(sum).kind == K::Unknown,
            "ite.same-prov: the node is in o1, the sum has no provenance");
    }
    for (bool flip : {false, true}) {
      RewriteStats st;
      seam::Rules R(F.efac, F.reg, st, opts);
      Expr in = flip ? mk<ITE>(F.a, sum, n) : mk<ITE>(F.a, n, sum);
      RewriteResult r = R.ite(in);
      CHECK(r.exp == in && st.get("ite.same") == 0 &&
                st.get("ite.same-prov-refused") == 1,
            "ite.same-prov: the ite stays: " << str(r.exp));
    }
  }
  // the same below the root: t = ite(b, node, X), e = ite(b, sum, X), X a
  // loaded pointer (Unknown). prov(t) = prov(e) = Unknown and one canonical
  // form, but keeping t gives the leaf sum o1's provenance on the path
  // where the outer condition is false and b holds: the ite stays. A node
  // chain in place of the sum (one provenance at every position) is kept
  {
    Expr n =
        op::ptr::ptrIndex(op::PtrOpKind::PTR_INDEX, F.o1, {{F.x, 4}}, 0, 0);
    Expr sum = mk<BADD>(F.o1, mk<BMUL>(F.x, F.num(4)));
    Expr X = mk<PTR_FROM_BITS>(F.y);
    Expr tn = mk<ITE>(F.b, n, X), ts = mk<ITE>(F.b, sum, X);
    {
      RewriteStats st0;
      seam::Rules R(F.efac, F.reg, st0, opts);
      CHECK(R.canon(tn) == R.canon(ts) && R.prov(tn) == R.prov(ts) &&
                R.prov(tn).kind == K::Unknown,
            "ite.same-prov-nested: one canonical form, one root provenance");
    }
    for (bool flip : {false, true}) {
      RewriteStats st;
      seam::Rules R(F.efac, F.reg, st, opts);
      Expr in = flip ? mk<ITE>(F.a, ts, tn) : mk<ITE>(F.a, tn, ts);
      RewriteResult r = R.ite(in);
      CHECK(r.exp == in && st.get("ite.same") == 0 &&
                st.get("ite.same-prov-nested-refused") == 1,
            "ite.same-prov-nested: the ite stays: " << str(r.exp));
    }
    Expr inner =
        op::ptr::ptrIndex(op::PtrOpKind::PTR_INDEX, F.o1, {{F.x, 4}}, 0, 0);
    Expr chain = op::ptr::ptrIndex(op::PtrOpKind::PTR_INDEX, inner, {}, 8, 0);
    Expr flat =
        op::ptr::ptrIndex(op::PtrOpKind::PTR_INDEX, F.o1, {{F.x, 4}}, 8, 0);
    Expr tc = mk<ITE>(F.b, chain, X), tf = mk<ITE>(F.b, flat, X);
    RewriteStats st;
    seam::Rules R(F.efac, F.reg, st, opts);
    RewriteResult r = R.ite(mk<ITE>(F.a, tc, tf));
    CHECK(st.get("ite.same") == 1 &&
              st.get("ite.same-prov-nested-refused") == 0,
          "ite.same-prov-nested: a node chain is kept: " << str(r.exp));
  }
  // a node over a plain sum: canon merges node(o1 + 4x, 8) into
  // node(o1, x, 4, 8) (Obj o1), although its provenance is the sum's
  // (Unknown): the ite stays
  {
    Expr sum = mk<BADD>(F.o1, mk<BMUL>(F.x, F.num(4)));
    Expr overSum = op::ptr::ptrIndex(op::PtrOpKind::PTR_INDEX, sum, {}, 8, 0);
    Expr flat =
        op::ptr::ptrIndex(op::PtrOpKind::PTR_INDEX, F.o1, {{F.x, 4}}, 8, 0);
    Expr X = mk<PTR_FROM_BITS>(F.y);
    Expr ts = mk<ITE>(F.b, overSum, X), tf = mk<ITE>(F.b, flat, X);
    {
      RewriteStats st0;
      seam::Rules R(F.efac, F.reg, st0, opts);
      CHECK(R.canon(ts) == R.canon(tf) && R.prov(ts) == R.prov(tf) &&
                R.prov(overSum).kind == K::Unknown,
            "ite.same-prov-nested: node over a sum, one canonical form");
    }
    for (bool flip : {false, true}) {
      RewriteStats st;
      seam::Rules R(F.efac, F.reg, st, opts);
      Expr in = flip ? mk<ITE>(F.a, tf, ts) : mk<ITE>(F.a, ts, tf);
      RewriteResult r = R.ite(in);
      CHECK(r.exp == in && st.get("ite.same") == 0 &&
                st.get("ite.same-prov-nested-refused") == 1,
            "ite.same-prov-nested: node over a sum stays: " << str(r.exp));
    }
  }
}

/// PTR_SEGMENT (docs/design/PtrSegment.md, steps 1 and 2): the term, its
/// erasure to the twin, and the invariant. No rule reads an object's numeral
/// as the value of an observation of it; per leaf, the protected set (the
/// view base, else the mentioned bases) changes only by a decided arm or by
/// same-base cancellation; no leaf gains a base.
void testSegment() {
  Fixture F(/*segments=*/true);
  // the term
  Expr s1 = F.o1, s4 = F.o4, s5 = F.o5;
  CHECK(op::ptr::isSegment(s1), "segment: the fixture's objects");
  {
    TypeChecker tc;
    CHECK(tc.typeOf(s1) == F.ptrSort, "segment: sort ptr(w)");
    Expr sym = mk<PTR_SEGMENT>(mkTerm<std::string>("v", F.efac), F.x);
    CHECK(isOpX<ERROR_TY>(tc.typeOf(sym)), "segment: a symbolic base");
    Expr unnamed = mk<PTR_SEGMENT>(F.num(1), F.num(0x1000));
    CHECK(isOpX<ERROR_TY>(tc.typeOf(unnamed)), "segment: no name");
  }
  CHECK(str(s1) == "segment(obj.obj1, 0x1000)", "segment: printed " << str(s1));
  CHECK(op::ptr::segment("obj1", F.num(0x1000)) == s1,
        "segment: one node per (k, a)");
  // the boundary: the twin, a free constant (the layout binds it)
  CHECK(erased(s1) ==
            op::bv::bvConst(mkTerm<std::string>("obj.obj1", F.efac), kWidth),
        "segment: erased to its twin " << str(erased(s1)));
  CHECK(F.reg.lookup(erased(s1)) == F.reg.lookup(s1),
        "segment: the twin names the object");
  // the ARM leaf: a base at offset 0, not the absolute point of its numeral
  {
    AddrRangeAnalysis an(F.reg);
    const AddrRangeMap &m = an.alpha(s1);
    CHECK(!m.isTop() && m.size() == 1 &&
              m.entries()[0].first == F.reg.lookup(s1)->order,
          "segment: ARM leaf");
  }

  // condition 1: the observations of an object keep it, under every
  // option that reads the numerals (layoutDecide: cmp.layout,
  // mem.in-layout)
  SeaMOptions layout;
  layout.layoutDecide = true;
  layout.assumePremises = false;
  auto keeps = [&](const char *name, const Expr &in,
                   std::initializer_list<Expr> objs) {
    for (const SeaMOptions &o : {SeaMOptions(), layout}) {
      RewriteStats st;
      Expr out = F.rewrite(in, o, st);
      std::set<Expr> b;
      basesOf(F.reg, out, b);
      for (const Expr &x : objs)
        CHECK(b.count(x),
              "segment: " << name << " lost " << str(x) << ": " << str(out));
      CHECK(F.equivalent(in, out, false),
            "segment: " << name << " not exact: " << str(out));
    }
  };
  keeps("addr", mk<ADDR>(s1), {s1});
  keeps("to-int", mk<PTR_TO_INT>(s1), {s1});
  keeps("to-bits", mk<PTR_TO_BITS>(s1), {s1});
  keeps("addr-sum", mk<ADDR>(F.add({s1, F.x})), {s1});
  keeps("to-int-sum", mk<BADD>(mk<PTR_TO_INT>(s1), F.num(4)), {s1});
  keeps("diff", mk<PTR_DIFF>(s1, F.o2), {s1, F.o2});
  keeps("diff-sums", mk<PTR_DIFF>(F.add({s1, F.x}), F.add({F.o2, F.num(4)})),
        {s1, F.o2});
  keeps("sub-casts", mk<BSUB>(mk<PTR_TO_INT>(s1), mk<PTR_TO_INT>(F.o2)),
        {s1, F.o2});
  keeps("eq", mk<PTR_EQ>(s1, F.add({F.o2, F.x})), {s1, F.o2});
  keeps("eq-numeral", mk<EQ>(mk<ADDR>(s1), F.num(0x1000)), {s1});

  // condition 2: a base leaves a term by same-base cancellation only
  {
    Expr in = mk<PTR_DIFF>(F.add({s1, F.x}), F.add({s1, F.num(4)}));
    RewriteStats st;
    Expr out = F.rewrite(in, SeaMOptions(), st);
    std::set<Expr> b;
    basesOf(F.reg, out, b);
    CHECK(b.empty() && st.get("diff.same-base") >= 1,
          "segment: same-base cancellation: " << str(out));
  }

  // per leaf: the shape of the fold case (FoldTopEqs.md, "Pointer
  // observations"): a read at s5 + (addr(ite(c, s4 + 4, s5)) - addr(s4))
  // over a store into s3. The leaf is a node over s5: its view is s5
  // whatever its index mentions (viewNode), so its protected set is {s5}.
  // Every leaf of the result keeps s5 as its view; one that no longer
  // mentions s4 is the c arm after the cancellation of s4, s5 + 4; a leaf
  // that lost its view (a sum form) keeps both bases. The fold bug made
  // the other arm s5 - 64, which none of these admits.
  auto foldLeafOk = [&](const seam::Rules &R, const Expr &l) {
    std::set<Expr> b;
    basesOf(F.reg, l, b);
    std::optional<seam::PtrView> v = R.view(l);
    bool keepsView = v && v->base == s5;
    bool keepsBoth = b.count(s5) && b.count(s4);
    bool cancelled = keepsView && b.size() == 1 &&
                     F.equivalent(l, F.add({s5, F.num(4)}), false);
    return (keepsView && keepsBoth) || cancelled || (!v && keepsBoth);
  };
  {
    Expr q = mk<ITE>(F.c, F.add({s4, F.num(4)}), s5);
    Expr idx = F.add({s5, mk<BSUB>(mk<ADDR>(q), mk<ADDR>(s4))});
    Expr in = F.sel(F.st(F.m, F.add({F.o3, F.y}), F.z), idx);
    SeaMOptions pull = P1();
    pull.maxPullLeaves = 8;
    for (const SeaMOptions &o : {SeaMOptions(), P1(), pull, layout}) {
      RewriteStats st;
      Expr out = F.rewrite(in, o, st);
      CHECK(noLeafGainsBase(F.reg, in, out),
            "segment: fold shape: a leaf gained a base: " << str(out));
      std::vector<Expr> lo;
      addressLeaves(out, lo);
      SeaMRewriter rw(F.efac, F.reg, o);
      for (const Expr &l : lo) {
        std::set<Expr> b;
        basesOf(F.reg, l, b);
        if (!b.count(s5) && b.count(F.o3))
          continue; // the store's address
        CHECK(foldLeafOk(rw.rules(), l),
              "segment: fold shape: leaf " << str(l) << " in " << str(out));
      }
      CHECK(F.equivalent(in, out, o.assumePremises),
            "segment: fold shape unsound: " << str(out));
    }
    // the fold bug's leaf (the not-c arm with the layout substituted, s5
    // 64 bytes down) is refused, the cancelled c arm admitted
    SeaMRewriter rw(F.efac, F.reg, P1());
    CHECK(!foldLeafOk(rw.rules(), F.add({s5, F.num(0x10000 - 64)})),
          "segment: the leaf check admits the fold bug's leaf");
    CHECK(foldLeafOk(rw.rules(), F.add({s5, F.num(4)})),
          "segment: the leaf check refuses the cancelled arm");
  }

  // the cast check sees segments: a cast sum never becomes a node
  {
    Expr idx = mk<PTR_FROM_INT>(mk<BADD>(mk<PTR_TO_INT>(s1), F.num(4)));
    Expr mm = F.st(F.m, F.add({F.o2, F.x}), F.z);
    Expr in = F.sel(mm, idx);
    CHECK(!noCastToNode(in, F.sel(mm, F.add({s1, F.num(4)}))),
          "segment: the cast check misses a planted node");
    RewriteStats st;
    Expr out = F.rewrite(in, SeaMOptions(), st);
    CHECK(noCastToNode(in, out), "segment: a cast became a node " << str(out));
  }
  // and the leaf check catches a planted gain
  {
    Expr in = F.sel(F.m, F.add({F.o2, F.x}));
    CHECK(!noLeafGainsBase(F.reg, in, F.sel(F.m, F.add({s1, F.x}))),
          "segment: the leaf check misses a planted base");
  }
}

/// A non-unit IS_OVERLAP at the boundary: the circular interval test with
/// the widths as numerals; a width of 2^w units covers every address
void testOverlapWidth() {
  Fixture F;
  Expr two = erased(op::ptr::overlap(F.p, 2, F.q, 1));
  Expr expect = mk<OR>(mk<BULT>(mk<BSUB>(F.q, F.p), F.num(2)),
                       mk<BULT>(mk<BSUB>(F.p, F.q), F.num(1)));
  CHECK(str(two) == str(expect), "overlap(p, 2, q, 1): " << str(two));
  Expr full = erased(op::ptr::overlap(F.p, 1UL << kWidth, F.q, 1));
  CHECK(isOpX<TRUE>(full), "overlap(p, 2^w, q, 1): " << str(full));
  Expr fullQ = erased(op::ptr::overlap(F.p, 1, F.q, 1UL << kWidth));
  CHECK(isOpX<TRUE>(fullQ), "overlap(p, 1, q, 2^w): " << str(fullQ));
  Expr big = erased(op::ptr::overlap(F.p, (1UL << kWidth) + 5, F.q, 1));
  CHECK(isOpX<TRUE>(big), "overlap(p, 2^w + 5, q, 1): " << str(big));
}

/// BaseRegistry::alignedTo / ownsSlot (sea-place-static slots=aligned):
/// facts read from the bases, whatever placed them.
void testSlots() {
  ExprFactory efac;
  BaseRegistry reg;
  auto add = [&](const char *name, unsigned long base,
                 unsigned long size) -> const ObjectBase & {
    Expr e = op::ptr::ptrConst(mkTerm<std::string>(name, efac), kWidth);
    return reg.add(e, name, "heap", llvm::APInt(kWidth, base),
                   llvm::APInt(kWidth, size), 1);
  };
  auto get = [&](const char *name) -> const ObjectBase & {
    return *reg.lookup(
        op::ptr::ptrConst(mkTerm<std::string>(name, efac), kWidth));
  };
  add("null", 0, 0);
  add("a", 0x1000, 0x100);  // s 9: [0x1000, 0x1200)
  add("b", 0x1200, 0x10);   // s 5: [0x1200, 0x1220)
  add("c", 0x1300, 0);      // size 0, s 1: [0x1300, 0x1302)
  add("e", 0x1404, 4);      // s 3, base not a multiple of 8
  add("f", 0x8000, 0x7fff); // s 15: the slot ends at 2^16
  add("g", 0x4000, 0x4000); // s 15, base 0x4000 not a multiple of 2^15
  CHECK(BaseRegistry::alignedTo(get("a"), 12), "0x1000 at 12");
  CHECK(!BaseRegistry::alignedTo(get("a"), 13), "0x1000 not at 13");
  CHECK(BaseRegistry::alignedTo(get("null"), kWidth), "0 at the width");
  CHECK(!BaseRegistry::alignedTo(get("a"), kWidth), "0x1000 not at 16");
  CHECK(BaseRegistry::slotBits(get("a")) == 9, "slot of 0x100: 2^9");
  CHECK(BaseRegistry::slotBits(get("b")) == 5, "slot of 0x10: 2^5");
  CHECK(BaseRegistry::slotBits(get("c")) == 1, "slot of size 0: 2^1");
  CHECK(BaseRegistry::slotBits(get("e")) == 3, "slot of 4: 2^3");
  CHECK(reg.ownsSlot(get("a")), "a owns its slot");
  CHECK(reg.ownsSlot(get("b")), "b owns its slot");
  CHECK(reg.ownsSlot(get("c")), "c (size 0) owns its slot");
  CHECK(!reg.ownsSlot(get("e")), "e is not aligned to its slot");
  CHECK(reg.ownsSlot(get("f")), "f's slot ends at 2^w");
  CHECK(!reg.ownsSlot(get("g")), "g is not aligned to its slot");
  // an object of size 0 inside a's slot, one at c's second address
  add("in_a", 0x1100, 0);
  add("in_c", 0x1301, 0);
  CHECK(!reg.ownsSlot(get("a")), "a size-0 object in a's slot");
  CHECK(!reg.ownsSlot(get("c")), "a size-0 object in c's slot");
  CHECK(reg.ownsSlot(get("b")), "b still owns its slot");
  // an object below b's slot that reaches into it
  add("h", 0x1500, 0x100);
  add("i", 0x1580, 0x10); // s 5 at 0x1580: inside h's range
  CHECK(!reg.ownsSlot(get("i")), "i's slot is in h's range");
}

/// mfill (docs/design/MemFill.md, "SeaM"): a read of another object over a
/// fill is skipped under A-SEP in a data memory and never by a premise in a
/// shadow memory; a read at an ite address is split into its leaves, each
/// decided (a data byte, a skip). Checked after the boundary translation.
void testFill() {
  Fixture F;
  // byte memories (a fill is a byte-memory term)
  Expr byteMem = sort::arrayTy(F.ptrSort, op::bv::bvsort(8, F.efac));
  auto mem = [&](const char *n) {
    return op::bind::mkConst(mkTerm<std::string>(n, F.efac), byteMem);
  };
  Expr M = mem("bytes");
  Expr S = mem("shadow-bytes");
  F.reg.addShadowRoot(S);
  auto fill = [&](const Expr &m, const Expr &d) {
    return op::array::memFill(m, d, F.num(3),
                              op::array::fillData({1, 2, 3}, F.efac));
  };
  auto translated = [&](const Expr &e) {
    MemOpTranslator tr;
    std::string why;
    Expr r = tr.translate(e, why);
    CHECK(r, "translation refused: " << why);
    return r;
  };
  Expr ox = F.add({F.o1, F.x});
  // data memory: another object, A-SEP; valid under the A-INB of the read and
  // of the fill's range
  {
    SeaMRewriter rw(F.efac, F.reg, P1());
    Expr in = F.sel(fill(M, ox), F.o2);
    Expr out = rw.rewrite(in);
    CHECK(out == F.sel(M, F.o2) &&
              rw.stats().get("row.mfill-skip-disjoint") == 1 &&
              rw.stats().get("premise.a-sep") == 1,
          "mfill data skip: " << str(out));
    bool vio = false;
    Expr prem = mk<AND>(rw.rules().inBounds(F.o2, 1, vio),
                        rw.rules().rangeInBounds(ox, F.num(3), vio));
    CHECK(!vio && F.satisfiable(prem), "mfill skip premise satisfiable");
    CHECK(F.equivalentUnder(translated(in), out, prem),
          "mfill data skip: valid under its premise");
  }
  // shadow memory: no premise rule; the result is valid without one
  {
    RewriteStats st;
    Expr in = F.sel(fill(S, ox), F.o2);
    Expr out = F.rewrite(in, P1(), st);
    CHECK(st.get("premise.a-sep") + st.get("premise.a-null") == 0 &&
              st.get("row.mfill-skip-disjoint") == 0,
          "mfill shadow: a premise rule fired: " << str(out));
    CHECK(F.equivalent(translated(in), translated(out), true),
          "mfill shadow: premise-free");
  }
  // an ite address: o1 + 1 (byte 1 of the data) or o2 (another object)
  {
    SeaMRewriter rw(F.efac, F.reg, P1());
    Expr idx = mk<ITE>(F.a, F.add({F.o1, F.num(1)}), F.o2);
    Expr in = F.sel(fill(M, F.o1), idx);
    Expr out = rw.rewrite(in);
    CHECK(rw.stats().get("row.mfill-hit") == 1 &&
              rw.stats().get("row.mfill-skip-disjoint") == 1 &&
              rw.stats().get("row.mfill-expand") == 0,
          "mfill ite address, per leaf: " << str(out));
    CHECK(F.equivalent(translated(in), out, true), "mfill ite address exact");
    // both leaves in the data, at different offsets: two bytes
    SeaMRewriter rw2(F.efac, F.reg, P1());
    Expr idx2 = mk<ITE>(F.a, F.add({F.o1, F.num(1)}), F.add({F.o1, F.num(2)}));
    Expr in2 = F.sel(fill(M, F.o1), idx2);
    Expr out2 = rw2.rewrite(in2);
    CHECK(rw2.stats().get("row.mfill-hit") == 2 &&
              rw2.stats().get("row.mfill-expand") == 0 && isOpX<ITE>(out2) &&
              op::bv::is_bvnum(out2->arg(1)) && op::bv::is_bvnum(out2->arg(2)),
          "mfill ite address, both in the data: " << str(out2));
    CHECK(F.equivalent(translated(in2), out2, true),
          "mfill ite address in the data exact");
  }
}

//===----------------------------------------------------------------------===//
// const-array reads
//===----------------------------------------------------------------------===//

/// row.const-array / wide.const-array: a read of a constant array is its
/// value, a wide read the value per cell; with the memory rules and with
/// simplify alone; never a premise.
void testConstRead() {
  Fixture F;
  Expr k = F.num(7);
  Expr ca = op::array::constArray(F.ptrSort, k);
  F.expect("const-array", F.sel(ca, F.p), k, {"row.const-array"});
  // a value that is a term; an ite address (no prune, no premise)
  Expr cz = op::array::constArray(F.ptrSort, F.z);
  {
    Expr in = F.sel(cz, mk<ITE>(F.a, F.p, F.q));
    F.expect("const-array-term", in, F.z, {"row.const-array"});
    RewriteStats st;
    F.rewrite(in, P1(), st);
    CHECK(st.get("premise.a-sep") + st.get("premise.a-null") +
                  st.get("premise.a-nowrap") ==
              0,
          "const-array-term: a premise was counted");
  }
  // simplify alone (sea-vc --simplify: memory rules off)
  SeaMOptions simp = P1();
  simp.memoryRules = false;
  simp.simplify = true;
  F.expect("const-array-simplify", F.sel(ca, F.p), k, {"row.const-array"},
           false, simp);
  // a value with a pointer marker (sea.mem.const of sea.addr.to_bits p) is
  // refused: the pointer load of it must not resolve to p
  {
    Expr cb = op::array::constArray(F.ptrSort, mk<PTR_TO_BITS>(F.p));
    Expr in = mk<PTR_FROM_BITS>(F.sel(cb, F.q));
    for (bool simpOnly : {false, true}) {
      SeaMOptions o = P1();
      if (simpOnly) {
        o.memoryRules = false;
        o.simplify = true;
      }
      RewriteStats st;
      Expr out = F.rewrite(in, o, st);
      CHECK(st.get("row.const-array") == 0 &&
                st.get("row.const-array-ptr-refused") > 0 &&
                st.get("ptr.load-resolve") == 0,
            "const-array of pointer bits: folded " << str(out));
      CHECK(out != F.p, "const-array of pointer bits: resolved to p");
    }
  }
  // below a store: the read past the store reaches the const array, and no
  // select over it is left
  {
    RewriteStats st;
    Expr in = F.sel(F.st(ca, F.p, F.num(1)), F.q);
    Expr out = F.rewrite(in, P1(), st);
    std::vector<Expr> left;
    expr::filter(
        out, [](Expr e) { return isOpX<CONST_ARRAY>(e); },
        std::back_inserter(left));
    CHECK(left.empty(), "store over const-array: " << str(out));
    CHECK(st.get("row.const-array") > 0, "store over const-array: no fold");
    CHECK(st.get("premise.a-sep") + st.get("premise.a-null") +
                  st.get("premise.a-nowrap") ==
              0,
          "store over const-array: a premise was counted");
    CHECK(F.equivalent(in, out, false), "store over const-array: unsound");
  }
  // wide reads of a byte memory: v repeated, little endian
  Expr bv32 = op::bv::bvsort(32, F.efac);
  auto wide = [&](const char *name, const Expr &v, const Expr &expect,
                  SeaMOptions opts) {
    Expr in =
        op::array::wselect(op::array::constArray(F.ptrSort, v), F.p, bv32, 4);
    RewriteStats st;
    Expr out = F.rewrite(in, opts, st);
    CHECK(out == expect,
          name << ": got " << str(out) << ", expected " << str(expect));
    CHECK(st.get("wide.const-array") == 1, name << ": no wide.const-array");
    WideExpander wx;
    CHECK(F.equivalent(wx.expand(in), out, false), name << ": unsound");
  };
  wide("wide-const-num", op::bv::bvnum(mpz_class(0xabUL), 8, F.efac),
       op::bv::bvnum(mpz_class(0xababababUL), 32, F.efac), P1());
  Expr v8 = op::bv::bvConst(mkTerm<std::string>("v8", F.efac), 8);
  ExprVector four(4, v8);
  wide("wide-const-term", v8, mknary<BCONCAT>(four.begin(), four.end()), P1());
  SeaMOptions seamSimp = P1();
  seamSimp.memoryRules = false;
  seamSimp.simplify = true;
  wide("wide-const-term-simplify", v8,
       mknary<BCONCAT>(four.begin(), four.end()), seamSimp);
}

int main(int argc, char **argv) {
  unsigned randomCount = 300;
  if (argc > 1)
    randomCount = std::atoi(argv[1]);
  struct Test {
    const char *name;
    void (*fn)();
  } tests[] = {{"add-normalize", testAddNormalize},
               {"add-pull-ite", testAddPullIte},
               {"sub", testSub},
               {"compare", testCompare},
               {"compare-ite", testCompareIte},
               {"ite-bool", testIteBool},
               {"row", testRow},
               {"thesis-examples", testThesisExamples},
               {"arm", testArm},
               {"provenance", testProvenance},
               {"node-view", testNodeView},
               {"prov-guard", testProvGuard},
               {"load-resolve", testLoadResolve},
               {"null", testNull},
               {"prune-size0", testPruneSize0},
               {"shadow", testShadow},
               {"overlap-width", testOverlapWidth},
               {"slots", testSlots},
               {"segment", testSegment},
               {"fill", testFill},
               {"const-read", testConstRead}};
  for (const Test &t : tests) {
    int before = failures;
    t.fn();
    llvm::outs() << "test: " << t.name << " "
                 << (failures == before ? "ok" : "FAILED") << "\n";
  }
  int before = failures;
  testRandom(randomCount);
  llvm::outs() << "test: random " << (failures == before ? "ok" : "FAILED")
               << "\n";
  before = failures;
  testRandom(randomCount / 2, /*big=*/true);
  llvm::outs() << "test: random-arm " << (failures == before ? "ok" : "FAILED")
               << "\n";
  // the objects as OpSem builds them (PTR_SEGMENT; erased to free twins as
  // the pointer constants are, so fewer terms: what differs is the rules'
  // handling of the term)
  before = failures;
  testRandom(randomCount / 2, /*big=*/false, /*segments=*/true);
  llvm::outs() << "test: random-segments "
               << (failures == before ? "ok" : "FAILED") << "\n";
  before = failures;
  testRandom(randomCount / 4, /*big=*/true, /*segments=*/true);
  llvm::outs() << "test: random-arm-segments "
               << (failures == before ? "ok" : "FAILED") << "\n";
  llvm::outs() << "failures: " << failures << "\n";
  return failures ? 1 : 0;
}
