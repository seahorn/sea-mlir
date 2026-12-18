// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- NaryMarshalTest.cpp - argument counts at the solver boundary -------===//
//
// Plain-main driver (no gtest): prints `key: value` lines, exits non-zero if
// a check fails. Run by test/Tools/nary-marshal.test. The lines do not
// depend on which optional backends the build has.
//
//  assoc     every associative operator (AND, OR, XOR, BADD, BMUL, BAND,
//            BOR, BXOR, BCONCAT, PLUS, MULT) and MINUS at arity 1-4 (MINUS
//            2-4) is equivalent to its reference, the left fold of the
//            binary operator (arity 1: the argument). Each built backend
//            (z3 and Yices with SolverConfig::naryBv off and on, Bitwuzla
//            for the Boolean and bit-vector ones) decides `term != ref`
//            unsat. Without this, z3 read two arguments of XOR, Yices
//            stopped at arity 1 and Bitwuzla refused it.
//  roundtrip z3_simplify of every such term, and z3_from_smtlib of its
//            printed form (z3_to_smtlib), give a term z3 finds equivalent
//            to the reference; SMT-LIB text with n-ary xor, =, =>,
//            distinct, -, div, bvxor reads back as the SMT-LIB meaning
//            (left-assoc, chainable, right-assoc, pairwise), checked by z3.
//  table     op::arity::error refuses every fixed-arity operator at every
//            other count 1-4 (EQ, NEQ, IFF, IMPL, BSUB, BNAND, BNOR, BXNOR,
//            DIV, IDIV, MOD, REM, UN_MINUS, ...), MINUS at 1, and admits
//            the associative ones at 1-4.
//  refuse <backend> <op> <arity>  (arguments): add that term to a solver
//            of that backend: the backend refuses it with expr.arity (z3
//            and Yices stop the process; Bitwuzla's add fails), exit 1.
//
//===----------------------------------------------------------------------===//

#include "sea/Expr/Expr.hh"
#include "sea/Expr/ExprArity.hh"
#include "sea/Expr/ExprOpBinder.hh"
#include "sea/Expr/Smt/ExprToZ.hh"
#include "sea/Expr/Smt/SolverFactory.h"
#include "sea/Expr/Smt/Z3.hh"
#include "sea/Support/Diag.h"

#include "llvm/Support/raw_ostream.h"

#include <functional>
#include <string>

namespace {

int failures = 0;

#define CHECK(cond, msg)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      ++failures;                                                              \
      llvm::errs() << "FAIL: " << msg << " [" #cond "] (line " << __LINE__     \
                   << ")\n";                                                   \
    }                                                                          \
  } while (0)

using namespace expr;
using namespace expr::op;
using sea::solver::Backend;
using sea::solver::Limits;
using sea::solver::SolverConfig;
using sea::solver::SolverResult;

ExprFactory efac;

Expr boolVar(const std::string &n) {
  return bind::boolConst(mkTerm<std::string>(n, efac));
}
Expr bvVar(const std::string &n, unsigned w = 4) {
  return bv::bvConst(mkTerm<std::string>(n, efac), w);
}
Expr intVar(const std::string &n) {
  return bind::intConst(mkTerm<std::string>(n, efac));
}
Expr intNum(long v) {
  return mkTerm<expr::mpz_class>(expr::mpz_class(v), efac);
}

enum class Theory { Bool, Bv, Int };

/// An n-ary operator under test: how to build it from a list and the
/// binary operator of its reference fold
struct Case {
  const char *name;
  Theory th;
  unsigned minArity;
  std::function<Expr(const ExprVector &)> nary;
  std::function<Expr(Expr, Expr)> bin;
};

template <typename Op>
Case mkCase(const char *name, Theory th, unsigned minArity = 1) {
  return Case{
      name, th, minArity,
      [](const ExprVector &v) { return mknary<Op>(v.begin(), v.end()); },
      [](Expr a, Expr b) { return mk<Op>(a, b); }};
}

std::vector<Case> cases() {
  return {mkCase<AND>("and", Theory::Bool),
          mkCase<OR>("or", Theory::Bool),
          mkCase<XOR>("xor", Theory::Bool),
          mkCase<BADD>("bvadd", Theory::Bv),
          mkCase<BMUL>("bvmul", Theory::Bv),
          mkCase<BAND>("bvand", Theory::Bv),
          mkCase<BOR>("bvor", Theory::Bv),
          mkCase<BXOR>("bvxor", Theory::Bv),
          mkCase<BCONCAT>("concat", Theory::Bv),
          mkCase<PLUS>("+", Theory::Int),
          mkCase<MULT>("*", Theory::Int),
          mkCase<MINUS>("-", Theory::Int, 2)};
}

/// The arguments of arity \p n: distinct variables (Int: variables and
/// numerals mixed, so a product stays linear for Yices)
ExprVector argsOf(const Case &c, unsigned n) {
  ExprVector v;
  for (unsigned i = 0; i < n; ++i) {
    std::string nm = std::string("a") + std::to_string(i);
    switch (c.th) {
    case Theory::Bool:
      v.push_back(boolVar(nm));
      break;
    case Theory::Bv:
      v.push_back(bvVar(nm));
      break;
    case Theory::Int:
      if (std::string(c.name) == "*")
        v.push_back(i == 0 ? intVar(nm) : intNum(i + 2));
      else
        v.push_back(i % 2 ? intNum(i + 2) : intVar(nm));
      break;
    }
  }
  return v;
}

Expr leftFold(const Case &c, const ExprVector &v) {
  Expr r = v[0];
  for (size_t i = 1; i < v.size(); ++i)
    r = c.bin(r, v[i]);
  return r;
}

/// a and b differ somewhere: unsat means equivalent
Expr differ(Expr a, Expr b) { return mk<NEQ>(a, b); }

bool equivalentIn(Backend be, const SolverConfig &cfg, Expr a, Expr b) {
  auto s = sea::solver::makeSolver(efac, be, Limits(), cfg);
  return s && s->add(differ(a, b)) && s->check() == SolverResult::UNSAT;
}

bool z3Equivalent(Expr a, Expr b) {
  return equivalentIn(Backend::Z3, SolverConfig(), a, b);
}

void testAssoc() {
  for (const Case &c : cases()) {
    for (unsigned n = c.minArity; n <= 4; ++n) {
      ExprVector v = argsOf(c, n);
      Expr t = c.nary(v), ref = leftFold(c, v);
      for (Backend be : {Backend::Z3, Backend::Yices, Backend::Bitwuzla}) {
        if (!sea::solver::available(be))
          continue;
        if (be == Backend::Bitwuzla && c.th == Theory::Int)
          continue; // no integers in Bitwuzla
        for (bool nary : {false, true}) {
          if (be == Backend::Bitwuzla && nary)
            continue; // not read by Bitwuzla
          SolverConfig cfg;
          cfg.naryBv = nary;
          CHECK(equivalentIn(be, cfg, t, ref), sea::solver::backendName(be)
                                                   << (nary ? " nary " : " ")
                                                   << c.name << "/" << n);
        }
      }
    }
  }
  llvm::outs() << "assoc: ok\n";
}

/// \p Ctx: a z3 context with one of the two unmarshallers
template <typename Ctx>
void testRoundTrip(const char *um) {
  for (const Case &c : cases()) {
    for (unsigned n = c.minArity; n <= 4; ++n) {
      ExprVector v = argsOf(c, n);
      Expr t = c.nary(v), ref = leftFold(c, v);
      for (bool nary : {false, true}) {
        Ctx z3(efac);
        z3.setNaryBv(nary);
        Expr simp = sea::z3_simplify(z3, t);
        CHECK(simp && z3Equivalent(simp, ref), um << " z3_simplify "
                                                  << (nary ? "nary " : "")
                                                  << c.name << "/" << n);
        // a Boolean term reads back as the assertion; another one as the
        // equation that names it
        Expr out = mk<EQ>(
            c.th == Theory::Bool ? boolVar("o")
            : c.th == Theory::Int
                ? intVar("o")
                : bvVar("o", c.name == std::string("concat") ? 4 * n : 4),
            t);
        Expr outRef = mk<EQ>(out->left(), ref);
        std::string smt = z3.toSmtLibDecls(out) + "(assert " +
                          sea::z3_to_smtlib(z3, out) + ")\n";
        Expr back = sea::z3_from_smtlib(z3, smt);
        CHECK(back && z3Equivalent(back, outRef),
              um << " z3_from_smtlib " << (nary ? "nary " : "") << c.name << "/"
                 << n << ": " << smt);
      }
    }
  }

  // SMT-LIB's n-ary forms as z3 reads them, unmarshalled
  Expr a = boolVar("a0"), b = boolVar("a1"), cc = boolVar("a2"),
       d = boolVar("a3");
  Expr x = intVar("x"), y = intVar("y"), z = intVar("z");
  Expr u = bvVar("u"), w = bvVar("w"), t = bvVar("t");
  const char *decls = "(declare-const a0 Bool)(declare-const a1 Bool)"
                      "(declare-const a2 Bool)(declare-const a3 Bool)"
                      "(declare-const x Int)(declare-const y Int)"
                      "(declare-const z Int)(declare-const u (_ BitVec 4))"
                      "(declare-const w (_ BitVec 4))"
                      "(declare-const t (_ BitVec 4))";
  struct Text {
    const char *assertion;
    Expr ref;
  };
  std::vector<Text> texts = {
      {"(xor a0 a1 a2 a3)", mk<XOR>(mk<XOR>(mk<XOR>(a, b), cc), d)},
      {"(= a0 a1 a2)", mk<AND>(mk<EQ>(a, b), mk<EQ>(b, cc))},
      {"(= x y z)", mk<AND>(mk<EQ>(x, y), mk<EQ>(y, z))},
      {"(=> a0 a1 a2)", mk<IMPL>(a, mk<IMPL>(b, cc))},
      {"(distinct x y z)",
       mk<AND>(mk<AND>(mk<NEQ>(x, y), mk<NEQ>(x, z)), mk<NEQ>(y, z))},
      {"(distinct u w)", mk<NEQ>(u, w)},
      {"(distinct x)", mk<TRUE>(efac)},
      {"(= x (- y z 3))", mk<EQ>(x, mk<MINUS>(mk<MINUS>(y, z), intNum(3)))},
      {"(= x (div y z 3))", mk<EQ>(x, mk<IDIV>(mk<IDIV>(y, z), intNum(3)))},
      {"(= u (bvxor u w t))", mk<EQ>(u, mk<BXOR>(mk<BXOR>(u, w), t))},
      {"(< x y z)", mk<AND>(mk<LT>(x, y), mk<LT>(y, z))},
  };
  for (const Text &tx : texts) {
    Ctx z3(efac);
    Expr back = sea::z3_from_smtlib(z3, std::string(decls) + "(assert " +
                                            tx.assertion + ")");
    CHECK(back && z3Equivalent(back, tx.ref), um << " smtlib " << tx.assertion);
    // and the unmarshalled term marshals back to the same meaning
    if (back)
      CHECK(z3Equivalent(sea::z3_simplify(z3, back), tx.ref),
            um << " smtlib simplify " << tx.assertion);
  }
  llvm::outs() << "roundtrip " << um << ": ok\n";
}

/// Fixed-arity operators with a reachable n-ary form, by name (also the
/// names of the `refuse` mode)
Expr fixedOf(const std::string &op, unsigned n) {
  ExprVector bo, bvs, ints;
  for (unsigned i = 0; i < n; ++i) {
    bo.push_back(boolVar("r" + std::to_string(i)));
    bvs.push_back(bvVar("r" + std::to_string(i)));
    ints.push_back(intVar("r" + std::to_string(i)));
  }
  auto B = [&](auto tag) {
    using Op = decltype(tag);
    return mknary<Op>(bo.begin(), bo.end());
  };
  auto V = [&](auto tag) {
    using Op = decltype(tag);
    return mknary<Op>(bvs.begin(), bvs.end());
  };
  auto I = [&](auto tag) {
    using Op = decltype(tag);
    return mknary<Op>(ints.begin(), ints.end());
  };
  if (op == "eq")
    return V(EQ());
  if (op == "neq")
    return V(NEQ());
  if (op == "iff")
    return B(IFF());
  if (op == "impl")
    return B(IMPL());
  if (op == "neg")
    return B(NEG());
  if (op == "bvsub")
    return V(BSUB());
  if (op == "bvnand")
    return V(BNAND());
  if (op == "bvnor")
    return V(BNOR());
  if (op == "bvxnor")
    return V(BXNOR());
  if (op == "bvudiv")
    return V(BUDIV());
  if (op == "bvult")
    return V(BULT());
  if (op == "bvshl")
    return V(BSHL());
  if (op == "bvnot")
    return V(BNOT());
  if (op == "div")
    return I(DIV());
  if (op == "idiv")
    return I(IDIV());
  if (op == "mod")
    return I(MOD());
  if (op == "rem")
    return I(REM());
  if (op == "uminus")
    return I(UN_MINUS());
  if (op == "minus")
    return I(MINUS());
  if (op == "leq")
    return I(LEQ());
  return Expr();
}

void testTable() {
  struct Fixed {
    const char *op;
    unsigned arity;
  };
  for (Fixed f : std::vector<Fixed>{{"eq", 2},
                                    {"neq", 2},
                                    {"iff", 2},
                                    {"impl", 2},
                                    {"neg", 1},
                                    {"bvsub", 2},
                                    {"bvnand", 2},
                                    {"bvnor", 2},
                                    {"bvxnor", 2},
                                    {"bvudiv", 2},
                                    {"bvult", 2},
                                    {"bvshl", 2},
                                    {"bvnot", 1},
                                    {"div", 2},
                                    {"idiv", 2},
                                    {"mod", 2},
                                    {"rem", 2},
                                    {"uminus", 1},
                                    {"leq", 2}}) {
    for (unsigned n = 1; n <= 4; ++n) {
      Expr e = fixedOf(f.op, n);
      bool refused = arity::error(e).has_value();
      CHECK(refused == (n != f.arity), "table " << f.op << "/" << n);
    }
  }
  CHECK(arity::error(fixedOf("minus", 1)).has_value(), "table minus/1");
  for (unsigned n = 2; n <= 4; ++n)
    CHECK(!arity::error(fixedOf("minus", n)), "table minus/" << n);
  for (const Case &c : cases())
    for (unsigned n = c.minArity; n <= 4; ++n)
      CHECK(!arity::error(c.nary(argsOf(c, n))),
            "table " << c.name << "/" << n);
  llvm::outs() << "table: ok\n";
}

int refuse(const std::string &backend, const std::string &op, unsigned n) {
  Backend be = backend == "z3"      ? Backend::Z3
               : backend == "yices" ? Backend::Yices
                                    : Backend::Bitwuzla;
  Expr e = fixedOf(op, n);
  if (!e) {
    llvm::errs() << "unknown operator " << op << "\n";
    return 2;
  }
  // a Boolean query over it: an equation for a non-Boolean term
  Expr q = isOpX<IDIV>(e) || isOpX<DIV>(e) || isOpX<MOD>(e) || isOpX<REM>(e) ||
                   isOpX<UN_MINUS>(e) || isOpX<MINUS>(e)
               ? mk<EQ>(intVar("o"), e)
           : isOpX<BSUB>(e) || isOpX<BNAND>(e) || isOpX<BNOR>(e) ||
                   isOpX<BXNOR>(e) || isOpX<BUDIV>(e) || isOpX<BSHL>(e) ||
                   isOpX<BNOT>(e)
               ? mk<EQ>(bvVar("o"), e)
               : e;
  auto s = sea::solver::makeSolver(efac, be);
  if (!s)
    return 2;
  if (!s->add(q))
    return 1;
  llvm::outs() << "accepted: " << static_cast<int>(s->check()) << "\n";
  return 0;
}

} // namespace

int main(int argc, char **argv) {
  if (argc == 5 && std::string(argv[1]) == "refuse")
    return refuse(argv[2], argv[3], std::stoul(argv[4]));
  testTable();
  testAssoc();
  testRoundTrip<sea::ZContext<sea::ExprToZ, sea::ZToExprNoRec>>("norec");
  testRoundTrip<sea::ZContext<sea::ExprToZ, sea::ZToExpr>>("rec");
  llvm::outs() << "failures: " << failures << "\n";
  return failures ? 1 : 0;
}
