// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- UfAckermannTest.cpp - the Ackermann lowering of UFs ----------------===//
//
// Plain-main driver (no gtest): prints `test: <name> ok` lines and
// `failures: <n>`, exits non-zero if a check fails. Run by
// test/Expr/uf-ackermann.test.
//
// What is tested (include/sea/Expr/UfAckermann.hh,
// docs/design/UninterpretedFunctions.md, section 5):
//  - pairs: the premise-free drops, each by its counter (numeral, offset,
//    residue, leaf, decider), a shared application (equal linear forms of
//    the argument), a kept pair; the lowered query is equisatisfiable with
//    the native-UF one (z3 on both, sat and unsat);
//  - premise-free: a pair whose arguments differ only by object constants
//    with known (layout) values is kept: the lowering has no values, no
//    access origins, no tables (the invariant of section 5);
//  - nested: f(f(x)) lowers the inner application first;
//  - extra: an application added from another source (addApplication) gets
//    its constant and its pairs with the query's;
//  - binder: a query with a lambda is not lowered (binders());
//  - model: UfModel's table at the arguments' values, the default 0 at
//    another argument (defaulted, defaultCell), the evaluation of a term
//    with applications;
//  - nary: an n-ary function (section 7): the drops per component, the
//    congruence premise, each argument named, the model's table keyed by
//    the argument tuple;
//  - names: verifyUniqueNames refuses a constant with the reserved prefix
//    `fn.`;
//  - rewriter: the rules of --simplify and of SeaM take an application for
//    an atom, never for a constant: f(x) - f(y) is not 0, f(x) - f(x) is,
//    and the argument is rewritten.
//
//===----------------------------------------------------------------------===//

#include "sea/Expr/UfAckermann.hh"

#include "sea/Expr/BaseRegistry.hh"
#include "sea/Expr/Expr.hh"
#include "sea/Expr/ExprOpBind.hh"
#include "sea/Expr/ExprOpBv.hh"
#include "sea/Expr/SeaMRules.hh"
#include "sea/Expr/Smt/Z3SolverImpl.hh"
#include "sea/VC/VCGen.h"

#include "llvm/Support/raw_ostream.h"

#include <map>
#include <sstream>
#include <string>

using namespace expr;
using sea::solver::SolverResult;

namespace {
int failures = 0;

#define CHECK(cond, msg)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      ++failures;                                                              \
      llvm::outs() << "FAIL: " << msg << " (" #cond ") line " << __LINE__      \
                   << "\n";                                                    \
    }                                                                          \
  } while (0)

struct Env {
  ExprFactory efac;
  Expr f = uf::bvDecl("f", 8, efac);
  Expr g = uf::bvDecl("g", 8, efac);
  Expr var(const std::string &n) {
    return op::bv::bvConst(mkTerm<std::string>(n, efac), 8);
  }
  Expr num(long v) { return op::bv::bvnum(mpz_class(v), 8, efac); }
  Expr app(const Expr &d, const Expr &x) { return op::bind::fapp(d, x); }
};

SolverResult solve(Env &env, const Expr &q) {
  sea::solver::z3_solver_impl s(env.efac);
  s.add(q);
  return s.check();
}

/// The query \p q lowered, with the stats of \p f's function; also checks
/// the lowered query has no application and is equisatisfiable with \p q
/// (z3, native functions).
Expr lowered(Env &env, const Expr &q, UfAckermann &ua, UfAckermann::Stats &st) {
  Expr l = ua.lower(q);
  st = ua.total();
  CHECK(!UfAckermann().mentions(l), "an application is left");
  CHECK(solve(env, q) == solve(env, l), "not equisatisfiable");
  return l;
}

void testPairs() {
  Env e;
  Expr x = e.var("x"), y = e.var("y");
  // f(5) != f(7): numerals, no constraint
  {
    UfAckermann ua;
    UfAckermann::Stats st;
    lowered(e, mk<NEQ>(e.app(e.f, e.num(5)), e.app(e.f, e.num(7))), ua, st);
    CHECK(st.apps == 2 && st.pairs == 1 && st.numeralPairs == 1 &&
              st.constraints == 0,
          "numeral pair");
  }
  // f(x) != f(x + 1): same symbolic part
  {
    UfAckermann ua;
    UfAckermann::Stats st;
    lowered(e, mk<NEQ>(e.app(e.f, x), e.app(e.f, mk<BADD>(x, e.num(1)))), ua,
            st);
    CHECK(st.offsetPairs == 1 && st.constraints == 0, "offset pair");
  }
  // f(2x) != f(2y + 1): residue
  {
    UfAckermann ua;
    UfAckermann::Stats st;
    Expr a = mk<BMUL>(e.num(2), x);
    Expr b = mk<BADD>(mk<BMUL>(e.num(2), y), e.num(1));
    lowered(e, mk<NEQ>(e.app(e.f, a), e.app(e.f, b)), ua, st);
    CHECK(st.residuePairs == 1 && st.constraints == 0, "residue pair");
  }
  // f(ite(c, x, x + 2)) != f(x + 1): leaf by leaf
  {
    UfAckermann ua;
    UfAckermann::Stats st;
    Expr c = op::bind::boolConst(mkTerm<std::string>("c", e.efac));
    Expr a = mk<ITE>(c, x, mk<BADD>(x, e.num(2)));
    lowered(e, mk<NEQ>(e.app(e.f, a), e.app(e.f, mk<BADD>(x, e.num(1)))), ua,
            st);
    CHECK(st.leafPairs + st.deciderPairs == 1 && st.constraints == 0,
          "leaf pair");
  }
  // f(zext(x[3:0]) ) vs f(zext(y[3:0]) + 16): intervals, the decider
  {
    UfAckermann ua;
    UfAckermann::Stats st;
    Expr lo = op::bv::zext(op::bv::extract(3, 0, x), 8);
    Expr hi = mk<BADD>(op::bv::zext(op::bv::extract(3, 0, y), 8), e.num(16));
    lowered(e, mk<NEQ>(e.app(e.f, lo), e.app(e.f, hi)), ua, st);
    CHECK(st.deciderPairs == 1 && st.constraints == 0, "decider pair");
  }
  // f(x) != f((x + 1) - 1): one application
  {
    UfAckermann ua;
    UfAckermann::Stats st;
    Expr b = mk<BSUB>(mk<BADD>(x, e.num(1)), e.num(1));
    Expr l = lowered(e, mk<NEQ>(e.app(e.f, x), e.app(e.f, b)), ua, st);
    CHECK(st.apps == 1 && st.pairs == 0, "shared application");
    CHECK(solve(e, l) == SolverResult::UNSAT, "shared: unsat");
  }
  // x = y and f(x) != f(y): a constraint, unsat; without x = y: sat
  {
    UfAckermann ua;
    UfAckermann::Stats st;
    Expr q = mk<AND>(mk<EQ>(x, y), mk<NEQ>(e.app(e.f, x), e.app(e.f, y)));
    Expr l = lowered(e, q, ua, st);
    CHECK(st.apps == 2 && st.constraints == 1, "kept pair");
    CHECK(solve(e, l) == SolverResult::UNSAT, "congruence: unsat");
  }
  {
    UfAckermann ua;
    UfAckermann::Stats st;
    Expr l = lowered(e, mk<NEQ>(e.app(e.f, x), e.app(e.f, y)), ua, st);
    CHECK(solve(e, l) == SolverResult::SAT, "different arguments: sat");
  }
  // two functions: no pair across them
  {
    UfAckermann ua;
    UfAckermann::Stats st;
    lowered(e, mk<NEQ>(e.app(e.f, x), e.app(e.g, x)), ua, st);
    CHECK(ua.functions().size() == 2 && st.pairs == 0, "two functions");
  }
  if (!failures)
    llvm::outs() << "test: pairs ok\n";
}

void testPremiseFree() {
  Env e;
  // obj.a + 1 vs obj.b: with the layout (obj.a = 16, obj.b = 32) never
  // equal, but the lowering has no layout values: the pair is kept
  Expr a = e.var("obj.a"), b = e.var("obj.b");
  UfAckermann ua;
  UfAckermann::Stats st;
  Expr q = mk<AND>(mk<EQ>(a, e.num(16)), mk<EQ>(b, e.num(32)),
                   mk<NEQ>(e.app(e.f, mk<BADD>(a, e.num(1))), e.app(e.f, b)));
  lowered(e, q, ua, st);
  CHECK(st.constraints == 1, "premise-free: a layout pair is kept");
  if (!failures)
    llvm::outs() << "test: premise-free ok\n";
}

void testNested() {
  Env e;
  Expr x = e.var("x"), y = e.var("y");
  UfAckermann ua;
  UfAckermann::Stats st;
  // x = y and f(f(x)) != f(f(y)): unsat through both levels
  Expr q = mk<AND>(mk<EQ>(x, y), mk<NEQ>(e.app(e.f, e.app(e.f, x)),
                                         e.app(e.f, e.app(e.f, y))));
  Expr l = lowered(e, q, ua, st);
  CHECK(st.apps == 4, "nested: four applications");
  CHECK(solve(e, l) == SolverResult::UNSAT, "nested: unsat");
  if (!failures)
    llvm::outs() << "test: nested ok\n";
}

void testExtra() {
  Env e;
  Expr x = e.var("x"), y = e.var("y");
  UfAckermann ua;
  ua.addApplication(e.app(e.f, y));
  Expr q = mk<EQ>(x, y);
  Expr l = ua.lower(mk<AND>(q, mk<EQ>(e.app(e.f, x), e.num(3))));
  UfAckermann::Stats st = ua.total();
  CHECK(st.apps == 2 && st.constraints == 1, "extra: its pair");
  // the extra application's constant is f(y): with f(y) != 3 it is unsat
  Expr fy = ua.image(e.app(e.f, y));
  CHECK(fy && !ua.mentions(fy), "extra: its image");
  CHECK(solve(e, mk<AND>(l, mk<NEQ>(fy, e.num(3)))) == SolverResult::UNSAT,
        "extra: congruent with the query's");
  if (!failures)
    llvm::outs() << "test: extra ok\n";
}

void testBinder() {
  Env e;
  Expr x = e.var("x");
  // lambda i. f(x) + i over an 8-bit index, applied to 0
  Expr idx = op::bv::bvsort(8, e.efac);
  Expr i = bind::bvar(0, idx);
  Expr decl = bind::fname(bind::mkConst(mkTerm<std::string>("i", e.efac), idx));
  Expr lam = mk<LAMBDA>(decl, mk<BADD>(e.app(e.f, x), i));
  UfAckermann ua;
  Expr q = mk<EQ>(op::bind::fapp(lam, e.num(0)), e.num(1));
  Expr l = ua.lower(q);
  CHECK(ua.binders() > 0 && ua.applicationTerms() == 1, "binder: counted");
  CHECK(l == q, "binder: not lowered");
  if (!failures)
    llvm::outs() << "test: binder ok\n";
}

/// A model of fixed values for constants (by name).
class MapModel : public sea::solver::Model {
public:
  MapModel(Env &env) : m_env(env) {}
  std::map<std::string, long> vals;
  Expr eval(Expr e, bool) override {
    sea::solver::z3_solver_impl s(m_env.efac);
    for (const auto &[n, v] : vals)
      s.add(mk<EQ>(m_env.var(n), m_env.num(v)));
    Expr r = op::bv::bvConst(mkTerm<std::string>("r.eval", m_env.efac), 8);
    s.add(mk<EQ>(r, e));
    if (s.check() != SolverResult::SAT)
      return Expr();
    auto m = s.get_model();
    return m->eval(r, true);
  }
  void print(llvm::raw_ostream &) const override {}

private:
  Env &m_env;
};

void testModel() {
  Env e;
  Expr x = e.var("x"), y = e.var("y");
  UfAckermann ua;
  (void)ua.lower(mk<NEQ>(e.app(e.f, x), e.app(e.f, y)));
  MapModel inner(e);
  // the fresh constants: ack.fn.f.<k>, ack.fn.f.<k>.arg
  inner.vals = {{"x", 1},
                {"y", 2},
                {"ack.fn.f.0", 10},
                {"ack.fn.f.1", 20},
                {"ack.fn.f.0.arg", 1},
                {"ack.fn.f.1.arg", 2}};
  UfModel m(inner, ua);
  bool dflt = false;
  Expr v = m.apply(e.f.get(), e.num(2), dflt);
  CHECK(!dflt && v == e.num(20), "model: f(2) = 20");
  v = m.apply(e.f.get(), e.num(3), dflt);
  CHECK(dflt && v == e.num(0) && m.defaulted() == 1, "model: f(3) default");
  CHECK(m.defaultCell(e.f, e.num(3)) && !m.defaultCell(e.f, e.num(1)),
        "model: defaultCell");
  // f(x) + f(y + 1) evaluates to 10 + 0 (y + 1 = 3: no application there)
  Expr t = mk<BADD>(e.app(e.f, x), e.app(e.f, mk<BADD>(y, e.num(1))));
  Expr r = m.eval(t, true);
  CHECK(r == e.num(10), "model: eval of a term with applications");
  CHECK(m.inconsistent() == 0, "model: consistent");
  // a model that puts both applications at one argument with different
  // values: inconsistent (the constraint was not given to the solver)
  MapModel bad(e);
  bad.vals = {{"x", 1},
              {"y", 1},
              {"ack.fn.f.0", 10},
              {"ack.fn.f.1", 20},
              {"ack.fn.f.0.arg", 1},
              {"ack.fn.f.1.arg", 1}};
  UfModel mb(bad, ua);
  (void)mb.function(0);
  CHECK(mb.inconsistent() == 1, "model: inconsistent");
  if (!failures)
    llvm::outs() << "test: model ok\n";
}

/// n-ary functions (section 7): a tuple per application, a pair kept only
/// when no component is decided apart, its premise the components whose
/// linear forms differ; the model's table keyed by the argument tuple
void testNary() {
  Env e;
  Expr x = e.var("x"), y = e.var("y"), z = e.var("z");
  // h: (bv 8) (bv 16) -> (bv 8)
  Expr h = uf::bvDecl("h", llvm::ArrayRef<unsigned>{8, 16}, 8, e.efac);
  auto n16 = [&](long v) { return op::bv::bvnum(mpz_class(v), 16, e.efac); };
  auto app2 = [&](const Expr &a, const Expr &b) {
    return op::bind::fapp(h, a, b);
  };
  Expr w = op::bv::bvConst(mkTerm<std::string>("w", e.efac), 16);
  // h(x, 1) != h(y, 2): the second component's numerals differ, no
  // constraint, whatever x and y are
  {
    UfAckermann ua;
    UfAckermann::Stats st;
    lowered(e, mk<NEQ>(app2(x, n16(1)), app2(y, n16(2))), ua, st);
    CHECK(st.apps == 2 && st.pairs == 1 && st.numeralPairs == 1 &&
              st.constraints == 0,
          "nary: a numeral component drops the pair");
  }
  // x = y and h(x, w) != h(y, w): unsat by the pair (premise x = y only)
  {
    UfAckermann ua;
    UfAckermann::Stats st;
    Expr q = mk<AND>(mk<EQ>(x, y), mk<NEQ>(app2(x, w), app2(y, w)));
    Expr l = lowered(e, q, ua, st);
    CHECK(st.constraints == 1 && solve(e, l) == SolverResult::UNSAT,
          "nary: congruence");
    std::ostringstream os;
    os << *l;
    CHECK(os.str().find("ack.fn.h.0.arg.1") != std::string::npos,
          "nary: each argument named");
    // the premise is x = y alone: the second components share a form
    CHECK(os.str().find("(!(x=y))||(ack.fn.h.0=ack.fn.h.1)") !=
                  std::string::npos &&
              os.str().find("w=w") == std::string::npos,
          "nary: premise x = y only");
  }
  // h(x, w) and h(x + 0, w): one linear form per component, one
  // application; h(x, w) != h(z, w + 1) with z free: sat, the pair kept
  // unless decided (w vs w + 1: an offset component)
  {
    UfAckermann ua;
    UfAckermann::Stats st;
    lowered(e, mk<NEQ>(app2(x, w), app2(z, mk<BADD>(w, n16(1)))), ua, st);
    CHECK(st.offsetPairs == 1 && st.constraints == 0,
          "nary: an offset component drops the pair");
  }
  // the model: keyed by the tuple (k: (bv 8) (bv 8) -> (bv 8), the
  // widths MapModel evaluates)
  {
    Expr k = uf::bvDecl("k", llvm::ArrayRef<unsigned>{8, 8}, 8, e.efac);
    auto appk = [&](const Expr &a, const Expr &b) {
      return op::bind::fapp(k, a, b);
    };
    UfAckermann ua;
    (void)ua.lower(mk<NEQ>(appk(x, z), appk(y, z)));
    MapModel inner(e);
    inner.vals = {{"x", 1},
                  {"y", 2},
                  {"z", 7},
                  {"ack.fn.k.0", 10},
                  {"ack.fn.k.1", 20},
                  {"ack.fn.k.0.arg.0", 1},
                  {"ack.fn.k.0.arg.1", 7},
                  {"ack.fn.k.1.arg.0", 2},
                  {"ack.fn.k.1.arg.1", 7}};
    UfModel m(inner, ua);
    bool dflt = false;
    Expr v = m.apply(k.get(), {e.num(2), e.num(7)}, dflt);
    CHECK(!dflt && v == e.num(20), "nary model: k(2, 7) = 20");
    v = m.apply(k.get(), {e.num(2), e.num(8)}, dflt);
    CHECK(dflt && v == e.num(0), "nary model: k(2, 8) default");
    CHECK(!m.defaultCell(k, appk(e.num(1), e.num(7))) &&
              m.defaultCell(k, appk(e.num(1), e.num(8))),
          "nary model: defaultCell of an application");
    CHECK(m.eval(appk(x, z), true) == e.num(10), "nary model: eval");
    CHECK(m.inconsistent() == 0, "nary model: consistent");
  }
  if (!failures)
    llvm::outs() << "test: nary ok\n";
}

void testNames() {
  Env e;
  std::string clash;
  Expr fn = op::bv::bvConst(mkTerm<std::string>("fn.x", e.efac), 8);
  bool reserved = false;
  CHECK(mlir::failed(
            sea::verifyUniqueNames(mk<EQ>(fn, e.num(1)), clash, &reserved)) &&
            clash == "fn.x" && reserved,
        "names: fn. is reserved");
  // a plain clash is not a reserved name
  Expr x16 = op::bv::bvConst(mkTerm<std::string>("x", e.efac), 16);
  CHECK(mlir::failed(sea::verifyUniqueNames(
            mk<AND>(mk<EQ>(e.var("x"), e.num(1)),
                    mk<EQ>(x16, op::bv::bvnum(mpz_class(1UL), 16, e.efac))),
            clash, &reserved)) &&
            clash == "x" && !reserved,
        "names: a plain clash");
  CHECK(mlir::succeeded(sea::verifyUniqueNames(
            mk<EQ>(e.app(e.f, e.var("x")), e.num(1)), clash)),
        "names: a UF application passes");
  // a constant with the name of a function: clash
  Expr g8 = op::bv::bvConst(mkTerm<std::string>("fn.f", e.efac), 8);
  CHECK(mlir::failed(
            sea::verifyUniqueNames(mk<EQ>(e.app(e.f, e.var("x")), g8), clash)),
        "names: a constant named as a function");
  if (!failures)
    llvm::outs() << "test: names ok\n";
}

void testRewriter() {
  Env e;
  Expr x = e.var("x"), y = e.var("y");
  BaseRegistry reg;
  for (bool simplifyOnly : {true, false}) {
    SeaMOptions o;
    o.simplify = simplifyOnly;
    SeaMRewriter rw(e.efac, reg, o);
    Expr fx = e.app(e.f, x), fy = e.app(e.f, y);
    Expr d = rw.simplify(mk<BSUB>(fx, fy));
    CHECK(d != e.num(0), "rewriter: f(x) - f(y) is not 0");
    CHECK(rw.simplify(mk<BSUB>(fx, fx)) == e.num(0),
          "rewriter: f(x) - f(x) is 0");
    Expr q = rw.simplify(mk<EQ>(fx, fy));
    CHECK(!isOpX<TRUE>(q) && !isOpX<FALSE>(q), "rewriter: f(x) = f(y) open");
    // the argument is rewritten, the application kept
    Expr a = rw.simplify(e.app(e.f, mk<BADD>(x, e.num(0))));
    CHECK(a == fx, "rewriter: the argument is rewritten");
  }
  if (!failures)
    llvm::outs() << "test: rewriter ok\n";
}
} // namespace

int main() {
  testPairs();
  testPremiseFree();
  testNested();
  testExtra();
  testBinder();
  testModel();
  testNary();
  testNames();
  testRewriter();
  llvm::outs() << "failures: " << failures << "\n";
  return failures ? 1 : 0;
}
