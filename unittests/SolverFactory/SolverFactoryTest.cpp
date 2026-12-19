// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- SolverFactoryTest.cpp - tests of sea/Expr/Smt/SolverFactory.h ------===//
//
// Plain-main driver (no gtest): prints `key: value` lines, exits non-zero if
// a check fails. Run by test/Tools/solver-factory.test. The lines do not
// depend on which optional backends the build has.
//
//  z3          a default solver decides a small query; rlimit 1 makes a
//              factoring query unknown (z3: resource limit), also when set
//              later (setLimits); timeoutMs 1 makes it unknown too; the
//              seam-check setup (relevancy 0, one push)
//              decides; memMB warns (limit-unsupported); an rlimit over
//              2^32-1 is clamped and warns (limit-clamped)
//  optional    Yices and Bitwuzla: when not built, null and the error
//              <prefix>solver-unavailable; when built, a solver, rlimit
//              warns (limit-unsupported); Yices' bad logic / param: null
//              and <prefix>yices-config / <prefix>yices-param
//  bitwuzla    cores: without SolverConfig::unsatCores a solver still
//              decides check / check_with_assumptions; with it,
//              unsat_core gives a subset of the assumptions holding the
//              one that conflicts. `bitwuzla-core-without-option` (an
//              argument): unsat_core on a solver built without it, which
//              must fail with bitwuzla.unsat-core (a fatal error: its own
//              process)
//  bitwuzla fp the fresh-bits form of FP_TO_BITS (MarshalBitwuzla.hh,
//              bz_fp_bits): its side constraint holds in every context a
//              check sees: in a pushed frame, at the base after a pop that
//              dropped the frame it was first asserted in, after reset,
//              under assumptions; a model reads an asserted one back and
//              completes one it never constrained by the bits of its
//              operand's value (a NaN: a NaN's bits); bf16 is refused
//              (bitwuzla.encode)
//  z3 logic    the logic guard (sea/Expr/Smt/LogicGuard.h): which names
//              parse; a z3 solver made for a logic refuses (add false,
//              <prefix>z3-logic-mismatch) an array term, a function symbol,
//              a quantifier, an Int term, a nonlinear product, an Int /
//              bit-vector conversion outside it,
//              also as an assumption (unknown), and takes the same terms
//              under a logic that admits them; a name without a table: null
//              solver and <prefix>z3-logic
//  nary        SolverConfig::naryBv (sea-vc --solver-nary-sums): z3 gets an
//              n-ary bvadd / bvmul / bvand / bvor / bvxor as one app of
//              all arguments in order (1, 8 and 16 bits), and the query it
//              prints reads back (Z3_parse_smtlib2_string, same context) as
//              the very term it was given; off: the right-nested binary
//              chain. Every built backend decides an n-ary sum with it
//              (Yices: one yices_bvsum)
//  deep        on a small stack, every built backend decides valid
//              queries over deep terms: an ite chain (30000 levels), a
//              store chain over a const array and a chain of memory merges
//              (5000)
//
//===----------------------------------------------------------------------===//

#include "sea/Expr/Smt/SolverFactory.h"
#include "sea/Expr/Expr.hh"
#include "sea/Expr/ExprOpBinder.hh"
#include "sea/Expr/Smt/ArenaSolver.hh"
#include "sea/Expr/Smt/LogicGuard.h"
#include "sea/Expr/Smt/Z3SolverImpl.hh"
#include "sea/Support/Diag.h"

#include "llvm/Support/raw_ostream.h"

#include "../Common/SmallStack.h"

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

struct Terms {
  ExprFactory efac;
  Expr var(const std::string &n, unsigned w) {
    return bv::bvConst(mkTerm<std::string>(n, efac), w);
  }
  Expr num(unsigned long v, unsigned w) {
    return bv::bvnum(mpz_class(v), w, efac);
  }
  /// x + 1 = 3 (sat)
  Expr easy() { return mk<EQ>(mk<BADD>(var("e", 8), num(1, 8)), num(3, 8)); }
  /// x * y = a 64-bit semiprime, both factors > 1 (not decided in a few
  /// resource units)
  Expr hard() {
    Expr x = var("x", 64), y = var("y", 64);
    return mk<AND>(mk<EQ>(mk<BMUL>(x, y), num(1000000016000000063ul, 64)),
                   mk<AND>(mk<BUGT>(x, num(1, 64)), mk<BUGT>(y, num(1, 64))));
  }
};

void testZ3(Terms &T) {
  SolverConfig cfg;
  {
    auto s = sea::solver::makeSolver(T.efac, Backend::Z3);
    CHECK(s && s->add(T.easy()) && s->check() == SolverResult::SAT,
          "z3 default");
  }
  Limits one;
  one.rlimit = 1;
  {
    auto s = sea::solver::makeSolver(T.efac, Backend::Z3, one);
    CHECK(s && s->add(T.hard()) && s->check() == SolverResult::UNKNOWN,
          "z3 rlimit 1");
    CHECK(s && s->reason_unknown().find("resource limit") != std::string::npos,
          "z3 rlimit reason: " << (s ? s->reason_unknown() : ""));
  }
  // timeoutMs reaches z3: 1 ms does not decide the hard query (a limit that
  // never reached z3 would let it run on), at construction and later
  Limits tiny;
  tiny.timeoutMs = 1;
  {
    auto s = sea::solver::makeSolver(T.efac, Backend::Z3, tiny);
    CHECK(s && s->add(T.hard()) && s->check() == SolverResult::UNKNOWN,
          "z3 timeout 1 ms");
  }
  {
    auto s = sea::solver::makeSolver(T.efac, Backend::Z3);
    CHECK(s && s->add(T.hard()), "z3 add");
    sea::solver::setLimits(*s, tiny);
    CHECK(s->check() == SolverResult::UNKNOWN, "z3 setLimits timeout 1 ms");
  }
  {
    auto s = sea::solver::makeSolver(T.efac, Backend::Z3);
    CHECK(s && s->add(T.hard()), "z3 add");
    sea::solver::setLimits(*s, one);
    CHECK(s->check() == SolverResult::UNKNOWN, "z3 setLimits rlimit 1");
  }
  // an rlimit over z3's 32-bit parameter: clamped to its largest, said, not
  // truncated (2^32 + 1 would be 1 in 32 bits); at construction and later
  {
    Limits big;
    big.rlimit = (uint64_t(1) << 32) + 1;
    unsigned before = sea::diag::count("smt.limit-clamped");
    auto s = sea::solver::makeSolver(T.efac, Backend::Z3, big);
    CHECK(sea::diag::count("smt.limit-clamped") == before + 1,
          "z3 rlimit 2^32+1 warns");
    CHECK(s && s->add(T.easy()) && s->check() == SolverResult::SAT,
          "z3 rlimit 2^32+1 decides");
    sea::solver::setLimits(*s, big);
    CHECK(sea::diag::count("smt.limit-clamped") == before + 2,
          "z3 setLimits rlimit 2^32+1 warns");
    CHECK(s->check() == SolverResult::SAT,
          "z3 setLimits rlimit 2^32+1 decides");
    // the largest z3 takes: no warning
    Limits max;
    max.rlimit = 4294967295u;
    auto m = sea::solver::makeSolver(T.efac, Backend::Z3, max);
    CHECK(m && sea::diag::count("smt.limit-clamped") == before + 2,
          "z3 rlimit 2^32-1 does not warn");
  }
  {
    SolverConfig c;
    c.z3Relevancy0Push = true;
    auto s = sea::solver::makeSolver(T.efac, Backend::Z3, Limits(), c);
    // relevancy 0 is not observable here: the Solver interface reads back no
    // parameter value, and the answer does not depend on it; the check is
    // that the setup is accepted and still decides
    CHECK(s && s->add(T.easy()) && s->check() == SolverResult::SAT,
          "z3 relevancy 0 + push");
  }
  {
    Limits mem;
    mem.memMB = 1024;
    unsigned before = sea::diag::count("smt.limit-unsupported");
    auto s = sea::solver::makeSolver(T.efac, Backend::Z3, mem);
    CHECK(s, "z3 with memMB");
    CHECK(sea::diag::count("smt.limit-unsupported") == before + 1,
          "z3 memMB warns");
  }
  llvm::outs() << "z3: ok\n";
}

void testZ3Logic(Terms &T) {
  using sea::solver::parseLogic;
  std::string why;
  for (const char *ok :
       {"ALL", "QF_BV", "QF_ABV", "QF_UFBV", "QF_AUFBV", "QF_AX", "BV",
        "AUFLIRA", "QF_NIA", "QF_UFLRA", "QF_FP", "QF_BVFP", "QF_ABVFP"})
    CHECK(parseLogic(ok, why), std::string("logic parses: ") + ok);
  for (const char *bad : {"QF_IDL", "QF_RDL", "QF_FPBV", "QF_S", "HORN", "QF_",
                          "FOO", "QF_BVA", "qf_bv", ""})
    CHECK(!parseLogic(bad, why), std::string("logic refused: ") + bad);
  {
    auto t = parseLogic("QF_AUFBV", why);
    CHECK(t && !t->quantifiers && t->arrays && t->uf && t->bv && !t->ints &&
              !t->reals,
          "QF_AUFBV theories");
  }
  {
    auto t = parseLogic("QF_BVFP", why);
    auto u = parseLogic("QF_BV", why);
    CHECK(t && t->bv && t->fp && u && !u->fp, "QF_BVFP has FP, QF_BV not");
  }
  auto make = [&](const char *logic) {
    SolverConfig c;
    c.z3Logic = logic;
    return sea::solver::makeSolver(T.efac, Backend::Z3, Limits(), c);
  };
  const char *kind = "smt.z3-logic-mismatch";
  auto refuses = [&](const char *logic, const Expr &e, const char *what) {
    auto s = make(logic);
    unsigned before = sea::diag::count(kind);
    CHECK(s && !s->add(e) && sea::diag::count(kind) == before + 1,
          std::string(logic) + " refuses " + what);
  };
  auto takes = [&](const char *logic, const Expr &e, SolverResult r,
                   const char *what) {
    auto s = make(logic);
    unsigned before = sea::diag::count(kind);
    CHECK(s && s->add(e) && sea::diag::count(kind) == before && s->check() == r,
          std::string(logic) + " takes " + what);
  };
  Expr bv8 = bv::bvsort(8, T.efac);
  // select(a, i) = 1 with a an array constant
  Expr a =
      bind::mkConst(mkTerm<std::string>("a", T.efac), sort::arrayTy(bv8, bv8));
  Expr arr = mk<EQ>(mk<SELECT>(a, T.var("i", 8)), T.num(1, 8));
  refuses("QF_BV", arr, "an array term");
  refuses("QF_UFBV", arr, "an array term");
  takes("QF_ABV", arr, SolverResult::SAT, "an array term");
  // f(x) = 1, f a function symbol of arity 1
  Expr f = bind::fdecl(mkTerm<std::string>("f", T.efac),
                       std::array<Expr, 2>{bv8, bv8});
  Expr uf = mk<EQ>(bind::fapp(f, T.var("x", 8)), T.num(1, 8));
  refuses("QF_BV", uf, "a function symbol");
  refuses("QF_ABV", uf, "a function symbol");
  takes("QF_UFBV", uf, SolverResult::SAT, "a function symbol");
  // forall q. q + 0 = q
  Expr q = T.var("q", 8);
  Expr all = bind::abs<FORALL>(q, mk<EQ>(mk<BADD>(q, T.num(0, 8)), q));
  refuses("QF_BV", all, "a quantifier");
  refuses("QF_AUFBV", all, "a quantifier");
  takes("BV", all, SolverResult::SAT, "a quantifier");
  // n > 0 over Int
  Expr n = bind::intConst(mkTerm<std::string>("n", T.efac));
  Expr m = bind::intConst(mkTerm<std::string>("m", T.efac));
  Expr lin = mk<GT>(n, mkTerm<mpz_class>(mpz_class(0UL), T.efac));
  refuses("QF_BV", lin, "an Int term");
  refuses("QF_LRA", lin, "an Int term");
  takes("QF_LIA", lin, SolverResult::SAT, "an Int term");
  Expr nonlin =
      mk<EQ>(mk<MULT>(n, m), mkTerm<mpz_class>(mpz_class(6UL), T.efac));
  refuses("QF_LIA", nonlin, "a nonlinear product");
  takes("QF_NIA", nonlin, SolverResult::SAT, "a nonlinear product");
  {
    // the conversions between bit-vectors and Int carry an Int
    sea::solver::LogicScan bvOnly(*parseLogic("QF_BV", why));
    std::string bad = bvOnly.check(mk<BV2INT>(T.var("c", 8)));
    CHECK(bad.find("conversion") != std::string::npos,
          "QF_BV refuses bv2int: " + bad);
  }
  takes("ALL", mk<AND>(arr, mk<AND>(uf, mk<AND>(all, nonlin))),
        SolverResult::SAT, "everything");
  {
    // a refused term leaves the solver usable for terms inside the logic,
    // also when they share nodes with it
    auto s = make("QF_BV");
    Expr x = T.var("x", 8);
    CHECK(s && !s->add(mk<AND>(mk<EQ>(x, T.num(2, 8)), arr)) &&
              s->add(mk<EQ>(x, T.num(2, 8))) && s->check() == SolverResult::SAT,
          "QF_BV after a refused term");
  }
  {
    // an assumption outside the logic: unknown, and the error
    auto s = make("QF_BV");
    unsigned before = sea::diag::count(kind);
    ExprVector lits{arr};
    CHECK(s && s->add(T.easy()) &&
              s->check_with_assumptions(llvm::make_range(
                  lits.cbegin(), lits.cend())) == SolverResult::UNKNOWN &&
              sea::diag::count(kind) == before + 1,
          "QF_BV refuses an array assumption");
  }
  {
    unsigned before = sea::diag::count("smt.z3-logic");
    CHECK(!make("QF_IDL") && sea::diag::count("smt.z3-logic") == before + 1,
          "a logic without a table: null solver");
  }
  llvm::outs() << "z3 logic: ok\n";
}

void testOptional(Terms &T, Backend b) {
  SolverConfig cfg;
  cfg.kindPrefix = "t.";
  const char *name = sea::solver::backendName(b);
  if (!sea::solver::available(b)) {
    unsigned before = sea::diag::count("t.solver-unavailable");
    auto s = sea::solver::makeSolver(T.efac, b, Limits(), cfg);
    CHECK(!s, name << " unavailable: null");
    CHECK(sea::diag::count("t.solver-unavailable") == before + 1,
          name << " unavailable: error");
    llvm::outs() << name << ": ok\n";
    return;
  }
  {
    auto s = sea::solver::makeSolver(T.efac, b, Limits(), cfg);
    CHECK(s && s->add(T.easy()) && s->check() == SolverResult::SAT,
          name << " default");
  }
  {
    Limits l;
    l.rlimit = 1;
    unsigned before = sea::diag::count("t.limit-unsupported");
    auto s = sea::solver::makeSolver(T.efac, b, l, cfg);
    CHECK(s && s->add(T.easy()) && s->check() == SolverResult::SAT,
          name << " rlimit ignored");
    CHECK(sea::diag::count("t.limit-unsupported") == before + 1,
          name << " rlimit warns");
  }
  if (b == Backend::Yices) {
    SolverConfig bad = cfg;
    bad.yicesLogic = "NO_SUCH_LOGIC";
    unsigned before = sea::diag::count("t.yices-config");
    CHECK(!sea::solver::makeSolver(T.efac, b, Limits(), bad),
          "yices bad logic: null");
    CHECK(sea::diag::count("t.yices-config") == before + 1,
          "yices bad logic: error");
    bad = cfg;
    bad.yicesParams = {"no-such-param=1"};
    before = sea::diag::count("t.yices-param");
    CHECK(!sea::solver::makeSolver(T.efac, b, Limits(), bad),
          "yices bad param: null");
    CHECK(sea::diag::count("t.yices-param") == before + 1,
          "yices bad param: error");
  }
  llvm::outs() << name << ": ok\n";
}

void testBitwuzlaCores(Terms &T) {
  if (!sea::solver::available(Backend::Bitwuzla)) {
    llvm::outs() << "bitwuzla cores: ok\n";
    return;
  }
  Expr x = T.var("cx", 8), y = T.var("cy", 8);
  Expr fact = mk<EQ>(x, T.num(1, 8));
  Expr conflict = mk<EQ>(x, T.num(2, 8)), free = mk<EQ>(y, T.num(0, 8));
  ExprVector unsatLits{conflict, free}, satLits{free};
  auto range = [](const ExprVector &v) {
    return llvm::make_range(v.cbegin(), v.cend());
  };
  {
    // no core option: the checks (also with assumptions) still work
    auto s = sea::solver::makeSolver(T.efac, Backend::Bitwuzla);
    CHECK(s && s->add(fact), "bitwuzla no-core add");
    if (!s)
      return;
    CHECK(s->check() == SolverResult::SAT, "bitwuzla no-core check");
    CHECK(s->check_with_assumptions(range(unsatLits)) == SolverResult::UNSAT,
          "bitwuzla no-core assumptions unsat");
    CHECK(s->check_with_assumptions(range(satLits)) == SolverResult::SAT,
          "bitwuzla no-core assumptions sat");
  }
  {
    SolverConfig c;
    c.unsatCores = true;
    auto s = sea::solver::makeSolver(T.efac, Backend::Bitwuzla, Limits(), c);
    CHECK(s && s->add(fact), "bitwuzla core add");
    if (!s)
      return;
    // a core only after unsat (else unsat_core is a fatal error, not a FAIL)
    SolverResult r = s->check_with_assumptions(range(unsatLits));
    CHECK(r == SolverResult::UNSAT, "bitwuzla core assumptions unsat");
    if (r != SolverResult::UNSAT)
      return;
    ExprVector core;
    s->unsat_core(core);
    bool subset = true, hasConflict = false;
    for (Expr e : core) {
      subset &= e == conflict || e == free;
      hasConflict |= e == conflict;
    }
    CHECK(subset && hasConflict, "bitwuzla core: subset with the conflict");
  }
  llvm::outs() << "bitwuzla cores: ok\n";
}

/// FP_TO_BITS under Bitwuzla: fresh bits b with `to_fp(b) = r` asserted
/// wherever a check reads b. Over x = 1.0, the bits of x + 1.0 are 2.0, so
/// `bits != 2.0` is unsat exactly when the side constraint holds.
void testBitwuzlaFp(Terms &T) {
  if (!sea::solver::available(Backend::Bitwuzla)) {
    llvm::outs() << "bitwuzla fp: ok\n";
    return;
  }
  fp::Format f32{8, 24};
  Expr x = T.var("fx", 32), one = T.num(0x3f800000, 32),
       two = T.num(0x40000000, 32);
  auto bitsOf = [&](fp::Rm m) {
    return mk<FP_TO_BITS>(mk<FP_ADD>(fp::rm(m, T.efac), fp::fromBits(x, f32),
                                     fp::fromBits(one, f32)));
  };
  Expr isOne = mk<EQ>(x, one);
  Expr rne = bitsOf(fp::Rm::RNE), rtz = bitsOf(fp::Rm::RTZ),
       rtp = bitsOf(fp::Rm::RTP);
  {
    auto s = sea::solver::makeSolver(T.efac, Backend::Bitwuzla);
    if (!s)
      return;
    s->push();
    CHECK(s->add(mk<AND>(isOne, mk<NEQ>(rne, two))), "bitwuzla fp add");
    CHECK(s->check() == SolverResult::UNSAT, "bitwuzla fp: in a frame");
    s->pop();
    // -- the frame that first asserted the constraint is gone; the term is
    // -- still the cache's
    CHECK(s->add(isOne) && s->add(mk<NEQ>(rne, two)), "bitwuzla fp add 2");
    CHECK(s->check() == SolverResult::UNSAT, "bitwuzla fp: after pop");
    s->reset();
    CHECK(s->add(isOne) && s->add(mk<NEQ>(rne, two)), "bitwuzla fp add 3");
    CHECK(s->check() == SolverResult::UNSAT, "bitwuzla fp: after reset");
    s->reset();
    CHECK(s->add(isOne), "bitwuzla fp add 4");
    ExprVector lits{mk<NEQ>(rtz, two)};
    CHECK(s->check_with_assumptions(llvm::make_range(
              lits.cbegin(), lits.cend())) == SolverResult::UNSAT,
          "bitwuzla fp: assumption");
  }
  {
    // -- model read-back: an asserted FP_TO_BITS is fixed; one the check
    // -- never saw is completed by the bits of its operand's value (a model
    // -- extension: they satisfy its constraint), with and without
    // -- completion; of a NaN: a NaN's bits
    auto s = sea::solver::makeSolver(T.efac, Backend::Bitwuzla);
    Expr y = T.var("fy", 32), n = T.var("fn", 32);
    Expr nanIn = T.num(0x7fc00001, 32);
    CHECK(s->add(isOne) && s->add(mk<EQ>(y, rne)) && s->add(mk<EQ>(n, nanIn)),
          "bitwuzla fp add 5");
    CHECK(s->check() == SolverResult::SAT, "bitwuzla fp: sat");
    auto m = s->get_model();
    CHECK(m->eval(y, true) == two, "bitwuzla fp: y read back");
    CHECK(m->eval(rne, true) == two, "bitwuzla fp: asserted bits read back");
    CHECK(m->eval(rtp, false) == two, "bitwuzla fp: unconstrained completed");
    CHECK(m->eval(rtp, true) == two,
          "bitwuzla fp: unconstrained completed (complete)");
    Expr nanBits = m->eval(mk<FP_TO_BITS>(fp::fromBits(n, f32)), false);
    CHECK(nanBits && op::bv::is_bvnum(nanBits), "bitwuzla fp: NaN completed");
    if (nanBits && op::bv::is_bvnum(nanBits)) {
      mpz_class b = op::bv::toMpz(nanBits);
      CHECK((b & 0x7f800000) == 0x7f800000 && (b & 0x7fffff) != 0,
            "bitwuzla fp: NaN completed by a NaN");
    }
    CHECK(isOpX<NONDET>(m->eval(fp::fromBits(y, f32), true)),
          "bitwuzla fp: an FP value is not read back");
  }
  {
    fp::Format bf16{8, 8};
    auto s = sea::solver::makeSolver(T.efac, Backend::Bitwuzla);
    Expr z = T.var("fz", 16);
    unsigned before = sea::diag::count("bitwuzla.encode");
    CHECK(!s->add(mk<FP_IS_NAN>(fp::fromBits(z, bf16))),
          "bitwuzla fp: bf16 refused");
    CHECK(sea::diag::count("bitwuzla.encode") == before + 1,
          "bitwuzla fp: bf16 error");
  }
  llvm::outs() << "bitwuzla fp: ok\n";
}

/// unsat_core on a Bitwuzla solver built without the core option: does not
/// return
int bitwuzlaCoreWithoutOption(Terms &T) {
  auto s = sea::solver::makeSolver(T.efac, Backend::Bitwuzla);
  if (!s)
    return 1;
  Expr x = T.var("cx", 8);
  ExprVector lits{mk<EQ>(x, T.num(2, 8))};
  s->add(mk<EQ>(x, T.num(1, 8)));
  if (s->check_with_assumptions(llvm::make_range(lits.cbegin(), lits.cend())) !=
      SolverResult::UNSAT)
    return 1;
  ExprVector core;
  s->unsat_core(core);
  llvm::outs() << "core size: " << core.size() << "\n";
  return 0;
}

/// The n-ary bit-vector operators of one width under SolverConfig::naryBv
void testNaryBvShape(Terms &T, bool nary, unsigned w) {
  using sea::solver::z3_solver_impl;
  Expr a = T.var("na", w), b = T.var("nb", w), c = T.var("nc", w),
       d = T.var("nd", w), r = T.var("nr", w);
  struct Case {
    const char *name;
    Expr e;
  };
  ExprVector args{a, b, c, d};
  Case cases[] = {
      {"bvadd", mknary<BADD>(args.begin(), args.end())},
      {"bvmul", mknary<BMUL>(args.begin(), args.end())},
      {"bvand", mknary<BAND>(args.begin(), args.end())},
      {"bvor", mknary<BOR>(args.begin(), args.end())},
      {"bvxor", mknary<BXOR>(args.begin(), args.end())},
  };
  SolverConfig cfg;
  cfg.naryBv = nary;
  std::string tag =
      std::string(nary ? "nary" : "chain") + " w=" + std::to_string(w) + " ";
  for (const Case &k : cases) {
    auto s = sea::solver::makeSolver(T.efac, Backend::Z3, Limits(), cfg);
    CHECK(s, tag << k.name << ": solver");
    if (!s)
      continue;
    auto &z = static_cast<z3_solver_impl &>(*s);
    Z3_context ctx = z.get_context().raw_context();
    Expr q = mk<EQ>(k.e, r);
    z3::ast zq = z.get_context().toZ3(q);
    z3::ast ze = z.get_context().toZ3(k.e);
    Z3_app app = Z3_to_app(ctx, ze);
    unsigned n = Z3_get_app_num_args(ctx, app);
    CHECK(n == (nary ? 4u : 2u), tag << k.name << ": " << n << " arguments");
    // in argument order (nary); the first argument, then the chain (off)
    for (unsigned i = 0; i < n; ++i) {
      Z3_ast arg = Z3_get_app_arg(ctx, app, i);
      bool same = Z3_is_eq_ast(ctx, arg, z.get_context().toZ3(args[i]));
      // off: argument 1 is the chain of the others
      CHECK(nary || i == 0 ? same : !same, tag << k.name << ": argument " << i);
    }
    if (!nary)
      continue;
    // the printed query, parsed in the same context, is the same term (z3
    // shares structurally equal terms)
    CHECK(s->add(q), tag << k.name << ": add");
    std::string smt;
    llvm::raw_string_ostream os(smt);
    s->to_smt_lib(os, sea::solver::Smt2Dialect::Native, /*warn=*/false);
    z3::ast_vector parsed(
        zq.ctx(), Z3_parse_smtlib2_string(ctx, os.str().c_str(), 0, nullptr,
                                          nullptr, 0, nullptr, nullptr));
    CHECK(parsed.size() == 1 && Z3_is_eq_ast(ctx, parsed[0], zq),
          tag << k.name << ": the printed query reads back as another term:\n"
              << os.str());
  }
}

void testNaryBv(Terms &T) {
  for (unsigned w : {1u, 8u, 16u}) {
    testNaryBvShape(T, /*nary=*/false, w);
    testNaryBvShape(T, /*nary=*/true, w);
  }
  // every built backend decides an n-ary sum with the switch: 1 + 2 + 3 + d
  // = 10 holds for d = 4 only
  Expr a = T.var("sa", 8), b = T.var("sb", 8), c = T.var("sc", 8),
       d = T.var("sd", 8);
  ExprVector args{a, b, c, d};
  Expr sum = mknary<BADD>(args.begin(), args.end());
  Expr pre =
      mk<AND>(mk<AND>(mk<EQ>(a, T.num(1, 8)), mk<EQ>(b, T.num(2, 8))),
              mk<AND>(mk<EQ>(c, T.num(3, 8)), mk<EQ>(sum, T.num(10, 8))));
  SolverConfig cfg;
  cfg.naryBv = true;
  for (Backend be : {Backend::Z3, Backend::Yices, Backend::Bitwuzla}) {
    if (!sea::solver::available(be))
      continue;
    const char *nm = sea::solver::backendName(be);
    auto s = sea::solver::makeSolver(T.efac, be, Limits(), cfg);
    CHECK(s && s->add(pre) && s->check() == SolverResult::SAT,
          nm << " nary sum sat");
    auto u = sea::solver::makeSolver(T.efac, be, Limits(), cfg);
    CHECK(u && u->add(pre) && u->add(mk<NEQ>(d, T.num(4, 8))) &&
              u->check() == SolverResult::UNSAT,
          nm << " nary sum unsat");
  }
  llvm::outs() << "nary: ok\n";
}

} // namespace

/// Deep terms on a small stack (the marshallers and Yices' const-array
/// rewrite are iterative): every built backend gets an ite chain nested in
/// both branches (kDepth levels), and a read of a store chain over a const
/// array (Yices: rewritten into an ite cascade) and of chains of memory
/// merges, ite(c, store(m, i, w), m), over a free memory and over a const
/// array (kArrayDepth levels; each merge shares its memory between the
/// branches: Yices looks for a const-array, and for a const-array leaf, once
/// per node; a walk without its memo takes 2^kArrayDepth steps). The free
/// merges are also read at an index read from a const array: the select
/// has a const-array, its memory has no const-array leaf.
void testDeep(Terms &T) {
  constexpr unsigned kDepth = 30000, kArrayDepth = 5000;
  ExprFactory &ef = T.efac;
  auto boolVar = [&](const std::string &n) {
    return bind::boolConst(mkTerm<std::string>(n, ef));
  };
  Expr ite = T.num(0, 8);
  for (unsigned k = 0; k < kDepth; ++k) {
    Expr c = boolVar("dc" + std::to_string(k));
    Expr x = mk<BADD>(T.var("dx" + std::to_string(k), 8), T.num(1, 8));
    ite = k % 2 ? mk<ITE>(c, ite, x) : mk<ITE>(c, x, ite);
  }
  Expr isort = bv::bvsort(16, ef);
  Expr stores = array::constArray(isort, T.num(0, 8));
  Expr merges = bind::mkConst(mkTerm<std::string>("dm", ef),
                              sort::arrayTy(isort, bv::bvsort(8, ef)));
  Expr constMerges = array::constArray(isort, T.num(0, 8));
  for (unsigned k = 0; k < kArrayDepth; ++k) {
    Expr i = T.var("di" + std::to_string(k), 16);
    Expr w = T.var("dw" + std::to_string(k), 8);
    stores = array::store(stores, i, w);
    merges = mk<ITE>(boolVar("dg" + std::to_string(k)),
                     array::store(merges, i, w), merges);
    constMerges = mk<ITE>(boolVar("dg" + std::to_string(k)),
                          array::store(constMerges, i, w), constMerges);
  }
  // each term compared with itself: valid, decided before any search (Yices'
  // own internalization of a formula recurses on deep terms). What is tested
  // is that the terms get to the solver: our side of the boundary.
  Expr j = T.var("dj", 16);
  Expr rs = array::select(stores, j), rm = array::select(merges, j),
       rc = array::select(constMerges, j);
  Expr k = array::select(
      array::store(array::constArray(isort, T.num(0, 16)), j, j), j);
  Expr rk = array::select(merges, k);
  Expr queries[] = {mk<EQ>(ite, ite), mk<EQ>(rs, rs), mk<EQ>(rm, rm),
                    mk<EQ>(rc, rc), mk<EQ>(rk, rk)};
  const char *what[] = {"ite chain", "store chain", "memory merges",
                        "const memory merges", "memory merges, const index"};
  for (Backend b : {Backend::Z3, Backend::Yices, Backend::Bitwuzla}) {
    if (!sea::solver::available(b))
      continue;
    for (unsigned q = 0; q < 5; ++q)
      sea::test::runOnSmallStack([&] {
        auto s = sea::solver::makeSolver(ef, b, Limits(), SolverConfig());
        CHECK(s && s->add(queries[q]) && s->check() == SolverResult::SAT,
              sea::solver::backendName(b) << " deep " << what[q]);
      });
  }
  llvm::outs() << "deep: ok\n";
}

/// Backend::Arena (ArenaSolver.hh): the arena rewrite in front of z3. Each
/// check solves its whole assertion set anew (push / pop, several checks,
/// assumptions); a model is of the asserted query, also for an atom the
/// rewrite removed or drop-def dropped; a query outside the bit-vector
/// layer is an error, never solved another way.
void testArena(Terms &T) {
  SolverConfig cfg;
  cfg.kindPrefix = "t.";
  auto stats = std::make_shared<sea::solver::ArenaStats>();
  cfg.arenaStats = stats;
  auto num = [](const Expr &v) { return bv::toMpz(v); };
  CHECK(sea::solver::available(Backend::Arena), "arena available");
  {
    // y ^ y = 0: y leaves the query; any value of it is a model
    auto s = sea::solver::makeSolver(T.efac, Backend::Arena, Limits(), cfg);
    Expr x = T.var("ax", 8), y = T.var("ay", 8);
    CHECK(s && s->add(mk<EQ>(mk<BADD>(x, mk<BXOR>(y, y)), T.num(5, 8))),
          "arena add");
    CHECK(s->check() == SolverResult::SAT, "arena sat");
    auto m = s->get_model();
    CHECK(m && num(m->eval(x, true)).get_ui() == 5, "arena model of x");
    CHECK(m && bv::is_bvnum(m->eval(y, true)), "arena model completes y");
    // push / pop: each check solves the assertions of its frame
    s->push();
    CHECK(s->add(mk<EQ>(x, T.num(6, 8))), "arena add in frame");
    CHECK(s->check() == SolverResult::UNSAT, "arena unsat in frame");
    s->pop();
    CHECK(s->check() == SolverResult::SAT, "arena sat after pop");
    Expr lit = mk<EQ>(x, T.num(7, 8));
    ExprVector lits{lit};
    CHECK(s->check_with_assumptions(llvm::make_range(
              lits.cbegin(), lits.cend())) == SolverResult::UNSAT,
          "arena unsat under an assumption");
    unsigned before = sea::diag::count("t.arena-unsat-core");
    ExprVector core;
    s->unsat_core(core);
    CHECK(core.empty() && sea::diag::count("t.arena-unsat-core") == before + 1,
          "arena: no unsat core, an error");
    CHECK(s->check() == SolverResult::SAT, "arena sat again");
    unsigned p0 = sea::diag::count("t.arena-pop");
    s->pop();
    CHECK(sea::diag::count("t.arena-pop") == p0 + 1,
          "arena pop without push: error");
  }
  {
    // drop-def: d = x + 1 is dropped (d has no other use); its value comes
    // from the definition
    SolverConfig dc = cfg;
    dc.arenaDropDefs = true;
    auto s = sea::solver::makeSolver(T.efac, Backend::Arena, Limits(), dc);
    Expr x = T.var("dx", 8), d = T.var("dd", 8);
    const uint64_t dropped = stats->dropped;
    CHECK(s->add(mk<EQ>(d, mk<BADD>(x, T.num(1, 8)))) &&
              s->add(mk<BUGT>(x, T.num(200, 8))),
          "drop-def add");
    CHECK(s->check() == SolverResult::SAT, "drop-def sat");
    CHECK(stats->dropped > dropped, "drop-def dropped the definition");
    auto m = s->get_model();
    const unsigned long xv = num(m->eval(x, true)).get_ui(),
                        dv = num(m->eval(d, true)).get_ui();
    CHECK(xv > 200 && dv == (xv + 1) % 256, "drop-def model of d");
  }
  {
    // an array: outside the layer the arena takes
    auto s = sea::solver::makeSolver(T.efac, Backend::Arena, Limits(), cfg);
    Expr a = bind::mkConst(
        mkTerm<std::string>("arr", T.efac),
        sort::arrayTy(bv::bvsort(8, T.efac), bv::bvsort(8, T.efac)));
    unsigned before = sea::diag::count("t.arena-unsupported");
    CHECK(s->add(mk<EQ>(op::array::select(a, T.num(0, 8)), T.num(1, 8))),
          "array add");
    CHECK(s->check() == SolverResult::ERROR, "array: error");
    CHECK(sea::diag::count("t.arena-unsupported") == before + 1,
          "array: arena-unsupported");
  }
  {
    // a tactic z3 rejects: null solver
    SolverConfig bad = cfg;
    bad.arenaTactic = "(then";
    unsigned before = sea::diag::count("t.z3-tactic");
    CHECK(!sea::solver::makeSolver(T.efac, Backend::Arena, Limits(), bad),
          "arena bad tactic: null");
    CHECK(sea::diag::count("t.z3-tactic") == before + 1,
          "arena bad tactic: error");
  }
  CHECK(stats->checks == 7 && stats->rewrites == 6,
        "arena counts: checks=" << stats->checks
                                << " rewrites=" << stats->rewrites);
  llvm::outs() << "arena: ok\n";
}

int main(int argc, char **argv) {
  Terms T;
  if (argc > 1 && std::string(argv[1]) == "bitwuzla-core-without-option")
    return bitwuzlaCoreWithoutOption(T);
  testZ3(T);
  testZ3Logic(T);
  testOptional(T, Backend::Yices);
  testOptional(T, Backend::Bitwuzla);
  testBitwuzlaCores(T);
  testBitwuzlaFp(T);
  testArena(T);
  testNaryBv(T);
  testDeep(T);
  llvm::outs() << "failures: " << failures << "\n";
  return failures ? 1 : 0;
}
