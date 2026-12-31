// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- Z3DivRemTest.cpp - operators given to z3's bit-blaster -------------===//
//
// Plain-main driver (no gtest): prints `test: <name> ok` lines and
// `failures: N`, exits non-zero if a check fails. Run by
// test/Expr/z3-divrem.test.
//
//  probe    z3 knows bvudiv_i, bvurem_i, bvsdiv_i, bvsrem_i and bvsmod_i and
//           its bit-blaster takes them (what a z3 bump can break); the
//           check refuses an unknown name and an operator the bit-blaster
//           refuses (bvudiv), each with a one-line reason; a resource
//           limit in the probe is no refusal
//  config   setQfbvTactic: the bit-blaster's own operators and no leading
//           simplify for aig, bitblast and postblast, the probe only with a
//           division in the query; not for default and a tactic expression
//  form     the term z3 gets, for a symbolic divisor, a zero and a nonzero
//           numeral. The answers alone do not show a missing zero case: the
//           circuits of z3 5.5.0 happen to give SMT-LIB's values for a zero
//           divisor, which z3 does not promise of these operators
//  meaning  each division under each of the three tactics, each other
//           operator under aig, against SMT-LIB's
//           definition computed here on machine integers, not by z3: every
//           pair of operands at widths 1-3, edge values at 8, 32 and 64
//           (32, 64: aig only);
//           divisor symbolic and as a numeral, zero included
//  models   the values of a model, of a division by zero too, from the z3
//           and the arena backend
//  sharing  a chain of divisions that is exponential as a tree gives one
//           internal operator per division
//  native   no operator the bit-blaster has no circuit for reaches it
//  circuit  such an operator over a shared circuit does not double it in
//           the bit-blasted query (z3 rebuilds the arguments' bits)
//  text     to_smt_lib of such a solver has no internal operator
//
//===----------------------------------------------------------------------===//

#include "sea/Expr/Expr.hh"
#include "sea/Expr/ExprOpBinder.hh"
#include "sea/Expr/Smt/ArenaSolver.hh"
#include "sea/Expr/Smt/EZ3.hh"
#include "sea/Expr/Smt/SolverFactory.h"
#include "sea/Expr/Smt/Z3Error.h"

#include "llvm/ADT/StringRef.h"
#include "llvm/Support/raw_ostream.h"

#include <cstdint>
#include <set>
#include <string>
#include <vector>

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

const char *const kTactics[] = {"aig", "bitblast", "postblast"};

enum class Op { UDiv, URem, SDiv, SRem, SMod };
const std::pair<Op, const char *> kOps[] = {{Op::UDiv, "bvudiv"},
                                            {Op::URem, "bvurem"},
                                            {Op::SDiv, "bvsdiv"},
                                            {Op::SRem, "bvsrem"},
                                            {Op::SMod, "bvsmod"}};

Expr mkOp(Op op, Expr x, Expr y) {
  switch (op) {
  case Op::UDiv:
    return mk<BUDIV>(x, y);
  case Op::URem:
    return mk<BUREM>(x, y);
  case Op::SDiv:
    return mk<BSDIV>(x, y);
  case Op::SRem:
    return mk<BSREM>(x, y);
  case Op::SMod:
    return mk<BSMOD>(x, y);
  }
  return Expr();
}

uint64_t maskOf(unsigned w) { return w == 64 ? ~0ull : (1ull << w) - 1; }

/// SMT-LIB's value of the operator on w-bit \p x and \p y
uint64_t reference(Op op, uint64_t x, uint64_t y, unsigned w) {
  const uint64_t m = maskOf(w);
  auto toSigned = [&](uint64_t v) {
    return (v >> (w - 1)) & 1 ? __int128(v) - __int128(m) - 1 : __int128(v);
  };
  const __int128 sx = toSigned(x), sy = toSigned(y);
  switch (op) {
  case Op::UDiv:
    return y ? x / y : m;
  case Op::URem:
    return y ? x % y : x;
  case Op::SDiv:
    return y ? uint64_t(sx / sy) & m : sx < 0 ? 1 : m;
  case Op::SRem:
    return y ? uint64_t(sx % sy) & m : x;
  case Op::SMod: {
    if (!y)
      return x;
    __int128 r = sx % sy; // the sign of the dividend; bvsmod: the divisor's
    if (r != 0 && (r < 0) != (sy < 0))
      r += sy;
    return uint64_t(r) & m;
  }
  }
  return 0;
}

Expr var(const std::string &n, unsigned w) {
  return bv::bvConst(mkTerm<std::string>(n, efac), w);
}
Expr num(uint64_t v, unsigned w) {
  return bv::bvnum(expr::mpz_class(std::to_string(v)), w, efac);
}

std::vector<uint64_t> values(unsigned w) {
  std::vector<uint64_t> v;
  if (w <= 3) {
    for (uint64_t i = 0; i <= maskOf(w); ++i)
      v.push_back(i);
    return v;
  }
  const uint64_t m = maskOf(w), min = 1ull << (w - 1);
  if (w > 8)
    return {0, 1, 7, min, m - 2, m};
  return {0, 1, 3, 8, 100, min - 1, min, min + 1, m - 2, m};
}

/// An operator z3's bit-blaster has no circuit for: how to build it (the
/// result width for BZEXT is 4 more), SMT-LIB's value of it, or for a
/// predicate its truth, and the term z3 gets for 8-bit x and y
struct Other {
  const char *name;
  Expr (*mk)(Expr x, Expr y, unsigned w);
  bool isBool;
  uint64_t (*ref)(uint64_t x, uint64_t y, unsigned w);
  const char *form;
};

__int128 toSigned(uint64_t v, unsigned w) {
  return (v >> (w - 1)) & 1 ? __int128(v) - (__int128(1) << w) : __int128(v);
}
/// \p v in the range of signed w-bit integers: not above, not below
bool notAbove(__int128 v, unsigned w) { return v < (__int128(1) << (w - 1)); }
bool notBelow(__int128 v, unsigned w) { return v >= -(__int128(1) << (w - 1)); }

#define BIN(OP) [](Expr x, Expr y, unsigned) -> Expr { return mk<OP>(x, y); }
#define REF(E)                                                                 \
  [](uint64_t x, uint64_t y, unsigned w) -> uint64_t {                         \
    [[maybe_unused]] const __int128 sx = toSigned(x, w), sy = toSigned(y, w);  \
    [[maybe_unused]] const uint64_t m = maskOf(w);                             \
    return E;                                                                  \
  }
const Other kOthers[] = {
    {"bvult", BIN(BULT), true, REF(x < y), "(not (bvule y x))"},
    {"bvugt", BIN(BUGT), true, REF(x > y), "(not (bvule x y))"},
    {"bvuge", BIN(BUGE), true, REF(x >= y), "(bvule y x)"},
    {"bvslt", BIN(BSLT), true, REF(sx < sy), "(not (bvsle y x))"},
    {"bvsgt", BIN(BSGT), true, REF(sx > sy), "(not (bvsle x y))"},
    {"bvsge", BIN(BSGE), true, REF(sx >= sy), "(bvsle y x)"},
    {"bvneg", [](Expr x, Expr, unsigned) -> Expr { return mk<BNEG>(x); }, false,
     REF((0 - x) & m), "(bvmul #xff x)"},
    {"bvsub", BIN(BSUB), false, REF((x - y) & m), "(bvadd x (bvmul #xff y))"},
    {"bvnand", BIN(BNAND), false, REF(~(x &y) & m), "(bvnot (bvand x y))"},
    {"bvnor", BIN(BNOR), false, REF(~(x | y) & m), "(bvnot (bvor x y))"},
    {"bvxnor", BIN(BXNOR), false, REF(~(x ^ y) & m), "(bvnot (bvxor x y))"},
    {"zero_extend",
     [](Expr x, Expr, unsigned w) -> Expr {
       return mk<BZEXT>(x, bv::bvsort(w + 4, efac));
     },
     false, REF(x), "(concat #x0 x)"},
    {"uadd_noovfl", BIN(UADD_NO_OVERFLOW), true, REF(y <= m - x),
     "(bvule x (bvnot y))"},
    {"sadd_noovfl", BIN(SADD_NO_OVERFLOW), true, REF(notAbove(sx + sy, w)),
     "(=> (and (bvsle #x00 x) (bvsle #x00 y)) (bvsle #x00 (bvadd x y)))"},
    {"sadd_noudfl", BIN(SADD_NO_UNDERFLOW), true, REF(notBelow(sx + sy, w)),
     "(=> (bvsle #x00 (bvadd x y)) (or (bvsle #x00 x) (bvsle #x00 y)))"},
    {"ssub_noovfl", BIN(SSUB_NO_OVERFLOW), true, REF(notAbove(sx - sy, w)),
     "(=> (bvsle #x00 x) (or (bvsle #x00 y) "
     "(bvsle #x00 (bvadd x (bvmul #xff y)))))"},
    {"ssub_noudfl", BIN(SSUB_NO_UNDERFLOW), true, REF(notBelow(sx - sy, w)),
     "(=> (and (bvsle #x00 (bvadd x (bvmul #xff y))) (bvsle #x00 y)) "
     "(bvsle #x00 x))"},
    // z3's C API already makes this one of bvule
    {"usub_noudfl", BIN(USUB_NO_UNDERFLOW), true, REF(x >= y), "(bvule y x)"},
};
#undef BIN
#undef REF

SolverResult solve(const char *tactic, const ExprVector &roots,
                   std::unique_ptr<sea::solver::Solver> &s) {
  SolverConfig cfg;
  sea::solver::setQfbvTactic(cfg, tactic, roots);
  s = sea::solver::makeSolver(efac, Backend::Z3, Limits(), cfg);
  if (!s)
    return SolverResult::ERROR;
  for (const Expr &r : roots)
    s->add(r);
  return s->check();
}

void done(int before, const char *name) {
  if (failures == before)
    llvm::outs() << "test: " << name << " ok\n";
}

void testProbe() {
  int before = failures;
  std::string why;
  auto refused = [&](const char *op) {
    return sea::z3ProbeBitBlastOps({op}, why) == sea::Z3OpSupport::No &&
           !why.empty() && why.find('\n') == std::string::npos;
  };
  for (const auto &row : kOps)
    CHECK(sea::z3ProbeBitBlastOps({(std::string(row.second) + "_i").c_str()},
                                  why) == sea::Z3OpSupport::Yes,
          "this z3 does not bit-blast " + why);
  CHECK(sea::z3CheckDivRemOps(why), "this z3 does not bit-blast " + why);
  CHECK(refused("bvnosuch_i"), "an unknown operator is refused");
  CHECK(refused("bvudiv"), "an operator the bit-blaster refuses is refused");
  // a resource limit of the user's stops the probe: no answer, no refusal
  Z3_global_param_set("rlimit", "1");
  CHECK(sea::z3ProbeBitBlastOps({"bvudiv_i"}, why) == sea::Z3OpSupport::Unknown,
        "a stopped probe is no answer");
  Z3_global_param_set("rlimit", "0");
  done(before, "probe");
}

void testConfig() {
  int before = failures;
  Expr x = var("x", 8), y = var("y", 8);
  const ExprVector plain = {mk<BULT>(x, y)};
  for (const auto &[op, name] : kOps) {
    const ExprVector div = {mk<BULT>(mkOp(op, x, y), y)};
    for (const char *t : kTactics) {
      SolverConfig c;
      sea::solver::setQfbvTactic(c, t, div);
      CHECK(c.z3BlastNative && c.z3NeedsDivRemOps, name << " under " << t);
      CHECK(!llvm::StringRef(c.z3Tactic).starts_with("(then simplify"),
            t << ": no leading simplify");
      sea::solver::setQfbvTactic(c, t, plain);
      CHECK(c.z3BlastNative && !c.z3NeedsDivRemOps, t << " without a division");
    }
    SolverConfig c;
    sea::solver::setQfbvTactic(c, "default", div);
    CHECK(!c.z3BlastNative && c.z3Tactic.empty(), "default is z3's own");
    const char *expr = "(then simplify bit-blast sat)";
    sea::solver::setQfbvTactic(c, expr, div);
    CHECK(!c.z3BlastNative && c.z3Tactic == expr, "an expression is as given");
  }
  done(before, "config");
}

/// The term of \p text over 8-bit x and y in \p ctx (terms are shared in a
/// context, so equal terms are one)
z3::ast parsed(z3::context &ctx, const std::string &text) {
  const std::string q = "(declare-const x (_ BitVec 8))"
                        "(declare-const y (_ BitVec 8))(assert (= " +
                        text + " " + text + "))";
  z3::ast_vector v(ctx, Z3_parse_smtlib2_string(ctx, q.c_str(), 0, nullptr,
                                                nullptr, 0, nullptr, nullptr));
  z3::ast eq = v[0];
  return z3::ast(ctx, Z3_get_app_arg(ctx, Z3_to_app(ctx, eq), 0));
}

void testForm() {
  int before = failures;
  Expr x = var("x", 8), y = var("y", 8);
  sea::EZ3 z(efac);
  z.setBlastNative(true);
  for (const auto &row : kOps) {
    const Op op = row.first;
    const char *const name = row.second;
    const std::string app = std::string("(") + name + "_i x ";
    const std::string atZero = op == Op::UDiv ? "#xff"
                               : op == Op::SDiv
                                   ? "(ite (bvsle #x00 x) #xff #x01)"
                                   : "x";
    auto same = [&](Expr divisor, const std::string &text) {
      z3::ast got = z.toZ3(mkOp(op, x, divisor));
      z3::ast want = parsed(got.ctx(), text);
      return Z3_is_eq_ast(got.ctx(), got, want);
    };
    CHECK(same(y, "(ite (= y #x00) " + atZero + " " + app + "y))"),
          name << ", symbolic divisor");
    CHECK(
        same(num(0, 8), "(ite (= #x00 #x00) " + atZero + " " + app + "#x00))"),
        name << ", zero");
    CHECK(same(num(7, 8), app + "#x07)"), name << ", nonzero numeral");
  }
  for (const Other &o : kOthers) {
    z3::ast got = z.toZ3(o.mk(x, y, 8));
    z3::ast want = parsed(got.ctx(), o.form);
    CHECK(Z3_is_eq_ast(got.ctx(), got, want), o.name << " is " << o.form);
  }
  done(before, "form");
}

void testMeaning() {
  int before = failures;
  for (unsigned w : {1u, 2u, 3u, 8u, 32u, 64u}) {
    Expr x = var("x", w), y = var("y", w);
    const std::vector<uint64_t> vals = values(w);
    for (const auto &[op, name] : kOps) {
      // some pair of values where the operator is not the reference
      ExprVector symbolic, numeral;
      for (uint64_t a : vals)
        for (uint64_t b : vals) {
          Expr ref = num(reference(op, a & maskOf(w), b & maskOf(w), w), w);
          Expr na = num(a & maskOf(w), w), nb = num(b & maskOf(w), w);
          Expr atA = mk<EQ>(x, na);
          symbolic.push_back(mk<AND>(
              atA, mk<AND>(mk<EQ>(y, nb), mk<NEQ>(mkOp(op, x, y), ref))));
          numeral.push_back(mk<AND>(atA, mk<NEQ>(mkOp(op, x, nb), ref)));
        }
      for (const char *t : kTactics) {
        // the solver's work is in the wide circuits: one tactic there
        if (w >= 32 && std::string(t) != "aig")
          continue;
        for (const ExprVector *cases : {&symbolic, &numeral}) {
          std::unique_ptr<sea::solver::Solver> s;
          SolverResult r =
              solve(t, {mknary<OR>(cases->begin(), cases->end())}, s);
          CHECK(r == SolverResult::UNSAT,
                name << " at width " << w << " under " << t << ", divisor "
                     << (cases == &symbolic ? "symbolic" : "numeral"));
        }
      }
    }
  }
  // the others: one tactic, as only the term differs
  for (unsigned w : {1u, 2u, 3u, 8u, 60u}) {
    Expr x = var("x", w), y = var("y", w);
    const std::vector<uint64_t> vals = values(w);
    for (const Other &o : kOthers) {
      ExprVector cases;
      for (uint64_t a : vals)
        for (uint64_t b : vals) {
          a &= maskOf(w);
          b &= maskOf(w);
          const uint64_t r = o.ref(a, b, w);
          Expr term = o.mk(x, y, w), wrong;
          if (o.isBool)
            wrong = r ? mk<NEG>(term) : term;
          else
            wrong = mk<NEQ>(
                term, num(r, std::string(o.name) == "zero_extend" ? w + 4 : w));
          cases.push_back(
              mk<AND>(mk<EQ>(x, num(a, w)), mk<EQ>(y, num(b, w)), wrong));
        }
      std::unique_ptr<sea::solver::Solver> s;
      SolverResult r =
          solve("aig", {mknary<OR>(cases.begin(), cases.end())}, s);
      CHECK(r == SolverResult::UNSAT, o.name << " at width " << w);
    }
  }
  done(before, "meaning");
}

void testModels() {
  int before = failures;
  constexpr unsigned w = 8;
  Expr x = var("x", w), y = var("y", w), r = var("r", w), q = var("q", w);
  for (const auto &row : kOps)
    for (uint64_t a : {uint64_t(0x85), uint64_t(0x35)})
      for (uint64_t b : {uint64_t(0), uint64_t(0xfb), uint64_t(7)}) {
        const Op op = row.first;
        const char *const name = row.second;
        Expr term = mkOp(op, x, y);
        // the operands by constraints, not equations a rewrite substitutes
        const ExprVector roots = {
            mk<EQ>(r, term),        mk<BULE>(x, num(a, w)),
            mk<BUGE>(x, num(a, w)), mk<BULE>(y, num(b, w)),
            mk<BUGE>(y, num(b, w)),
        };
        Expr ref = num(reference(op, a, b, w), w);
        auto look = [&](sea::solver::Solver &s, const std::string &how) {
          auto m = s.get_model();
          CHECK(m, name << " " << how << ": a model");
          if (!m)
            return;
          CHECK(m->eval(r, true) == ref, name << " " << how << ": the atom");
          CHECK(m->eval(term, true) == ref, name << " " << how << ": the term");
          for (const Expr &e : roots)
            CHECK(isOpX<TRUE>(m->eval(e, true)),
                  name << " " << how << ": the query holds");
          // an atom the query does not have
          Expr qv = m->eval(q, true);
          CHECK(bv::is_bvnum(m->eval(mkOp(op, q, y), true)) && bv::is_bvnum(qv),
                name << " " << how << ": completion");
        };
        for (const char *t : kTactics) {
          std::unique_ptr<sea::solver::Solver> s;
          SolverResult res = solve(t, roots, s);
          CHECK(res == SolverResult::SAT, name << " under " << t);
          if (res == SolverResult::SAT)
            look(*s, t);
          SolverConfig cfg;
          cfg.arenaTactic = t;
          auto arena =
              sea::solver::makeSolver(efac, Backend::Arena, Limits(), cfg);
          for (const Expr &e : roots)
            arena->add(e);
          res = arena->check();
          CHECK(res == SolverResult::SAT, name << " arena under " << t);
          if (res == SolverResult::SAT)
            look(*arena, std::string("arena ") + t);
        }
      }
  done(before, "models");
}

/// The number of apps of \p kind in the DAG of \p root
unsigned countKind(z3::context &ctx, const z3::ast &root, Z3_decl_kind kind) {
  std::set<Z3_ast> seen;
  std::vector<Z3_ast> stack = {root};
  unsigned n = 0;
  while (!stack.empty()) {
    Z3_ast a = stack.back();
    stack.pop_back();
    if (!seen.insert(a).second || Z3_get_ast_kind(ctx, a) != Z3_APP_AST)
      continue;
    Z3_app app = Z3_to_app(ctx, a);
    n += Z3_get_decl_kind(ctx, Z3_get_app_decl(ctx, app)) == kind;
    for (unsigned i = 0, e = Z3_get_app_num_args(ctx, app); i < e; ++i)
      stack.push_back(Z3_get_app_arg(ctx, app, i));
  }
  return n;
}

void testSharing() {
  int before = failures;
  constexpr unsigned depth = 60;
  Expr t = var("x", 8);
  for (unsigned i = 0; i < depth; ++i)
    t = mk<BUDIV>(t, mk<BADD>(t, num(3, 8)));
  sea::EZ3 z(efac);
  z.setBlastNative(true);
  z3::ast a = z.toZ3(t);
  CHECK(countKind(a.ctx(), a, Z3_OP_BUDIV_I) == depth, "one per division");
  CHECK(countKind(a.ctx(), a, Z3_OP_BUDIV) == 0, "no bvudiv left");
  done(before, "sharing");
}

/// The operators of \p root whose bits z3's bit-blaster (5.5.0,
/// bit_blaster_rewriter.cpp, reduce_app) does not make itself; copied from z3's
/// source: at a z3 bump compare with the cases of reduce_app
std::string notNative(z3::context &ctx, const z3::ast &root) {
  static const std::set<Z3_decl_kind> native = {
      // Boolean structure, atoms, equality
      Z3_OP_TRUE, Z3_OP_FALSE, Z3_OP_AND, Z3_OP_OR, Z3_OP_NOT, Z3_OP_IMPLIES,
      Z3_OP_XOR, Z3_OP_EQ, Z3_OP_IFF, Z3_OP_ITE, Z3_OP_UNINTERPRETED,
      // bit-vectors
      Z3_OP_BNUM, Z3_OP_BADD, Z3_OP_BMUL, Z3_OP_BSDIV_I, Z3_OP_BUDIV_I,
      Z3_OP_BSREM_I, Z3_OP_BUREM_I, Z3_OP_BSMOD_I, Z3_OP_ULEQ, Z3_OP_SLEQ,
      Z3_OP_BAND, Z3_OP_BOR, Z3_OP_BNOT, Z3_OP_BXOR, Z3_OP_CONCAT,
      Z3_OP_SIGN_EXT, Z3_OP_EXTRACT, Z3_OP_BREDOR, Z3_OP_BREDAND, Z3_OP_BSHL,
      Z3_OP_BLSHR, Z3_OP_BASHR, Z3_OP_BUMUL_NO_OVFL, Z3_OP_BSMUL_NO_OVFL,
      Z3_OP_BSMUL_NO_UDFL};
  std::set<Z3_ast> seen;
  std::vector<Z3_ast> stack = {root};
  std::string bad;
  while (!stack.empty()) {
    Z3_ast a = stack.back();
    stack.pop_back();
    if (!seen.insert(a).second || Z3_get_ast_kind(ctx, a) != Z3_APP_AST)
      continue;
    Z3_app app = Z3_to_app(ctx, a);
    Z3_func_decl d = Z3_get_app_decl(ctx, app);
    if (!native.count(Z3_get_decl_kind(ctx, d)))
      bad += std::string(" ") +
             Z3_get_symbol_string(ctx, Z3_get_decl_name(ctx, d));
    for (unsigned i = 0, e = Z3_get_app_num_args(ctx, app); i < e; ++i)
      stack.push_back(Z3_get_app_arg(ctx, app, i));
  }
  return bad;
}

void testNative() {
  int before = failures;
  Expr x = var("x", 8), y = var("y", 8);
  sea::EZ3 z(efac);
  z.setBlastNative(true);
  auto check = [&](Expr e, const std::string &name) {
    z3::ast a = z.toZ3(e);
    const std::string bad = notNative(a.ctx(), a);
    CHECK(bad.empty(), name << " reaches the bit-blaster with" << bad);
  };
  for (const auto &row : kOps) {
    check(mkOp(row.first, x, y), row.second);
    check(mkOp(row.first, x, num(0, 8)), row.second);
  }
  for (const Other &o : kOthers)
    check(o.mk(x, y, 8), o.name);
  // every other bit-vector operator the marshaller takes
  const std::pair<const char *, Expr> rest[] = {
      {"bvadd", mk<BADD>(x, y)},
      {"bvmul", mk<BMUL>(x, y)},
      {"bvand", mk<BAND>(x, y)},
      {"bvor", mk<BOR>(x, y)},
      {"bvxor", mk<BXOR>(x, y)},
      {"bvnot", mk<BNOT>(x)},
      {"bvredor", mk<BREDOR>(x)},
      {"bvredand", mk<BREDAND>(x)},
      {"bvshl", mk<BSHL>(x, y)},
      {"bvlshr", mk<BLSHR>(x, y)},
      {"bvashr", mk<BASHR>(x, y)},
      {"bvule", mk<BULE>(x, y)},
      {"bvsle", mk<BSLE>(x, y)},
      {"concat", mk<BCONCAT>(x, y)},
      {"extract", bv::extract(5, 2, x)},
      {"sign_extend", mk<BSEXT>(x, bv::bvsort(12, efac))},
      {"umul_noovfl", mk<UMUL_NO_OVERFLOW>(x, y)},
      {"smul_noovfl", mk<SMUL_NO_OVERFLOW>(x, y)},
      {"smul_noudfl", mk<SMUL_NO_UNDERFLOW>(x, y)},
      {"=", mk<EQ>(x, y)},
      {"distinct", mk<NEQ>(x, y)},
      {"ite", mk<ITE>(mk<EQ>(x, y), x, y)},
  };
  for (const auto &[name, e] : rest)
    check(e, name);
  done(before, "native");
}

/// The expressions after bit-blast of the query \p e
unsigned blasted(Expr e, bool native) {
  sea::EZ3 z(efac);
  z.setBlastNative(native);
  z3::ast a = z.toZ3(e);
  z3::context &ctx = a.ctx();
  z3::goal g(ctx);
  Z3_goal_assert(ctx, g, a);
  z3::apply_result r = z3::tactic(ctx, "bit-blast")(g);
  std::set<Z3_ast> seen;
  std::vector<Z3_ast> stack;
  z3::goal out = r[0];
  for (unsigned i = 0; i < out.size(); ++i)
    stack.push_back(Z3_goal_formula(ctx, out, i));
  while (!stack.empty()) {
    Z3_ast t = stack.back();
    stack.pop_back();
    if (!seen.insert(t).second || Z3_get_ast_kind(ctx, t) != Z3_APP_AST)
      continue;
    Z3_app app = Z3_to_app(ctx, t);
    for (unsigned i = 0, n = Z3_get_app_num_args(ctx, app); i < n; ++i)
      stack.push_back(Z3_get_app_arg(ctx, app, i));
  }
  return seen.size();
}

void testCircuit() {
  int before = failures;
  // two uses of a large circuit t: bvule, which z3 blasts itself, and the
  // operator; t must not be in the result twice
  Expr x = var("x", 24), y = var("y", 24), u = var("u", 24);
  Expr t = mk<BADD>(mk<BMUL>(x, y), mk<BADD>(x, y));
  Expr base = mk<BULE>(t, mk<BXOR>(u, y));
  const unsigned alone = blasted(base, true);
  for (const Other &o : kOthers) {
    // the overflow predicates and the rest have a sum of their own at most
    Expr e = o.mk(t, u, 24);
    if (!o.isBool)
      e = mk<EQ>(e, var("r", std::string(o.name) == "zero_extend" ? 28 : 24));
    const unsigned both = blasted(mk<AND>(base, e), true);
    CHECK(both < alone + alone / 4,
          o.name << " over a shared circuit of " << alone << ": " << both);
  }
  // the defect is there without the option (z3 5.5.0); when a new z3 has
  // circuits of its own for these, this check goes, the forms may stay
  const unsigned plain = blasted(mk<AND>(base, mk<BULT>(t, u)), false);
  CHECK(plain > alone + alone / 2,
        "this z3 no longer rebuilds the circuit under bvult ("
            << plain << " of " << alone
            << "): not a sea-mlir bug, drop this check");
  done(before, "circuit");
}

void testText() {
  int before = failures;
  Expr x = var("x", 8), y = var("y", 8);
  for (const auto &[op, name] : kOps) {
    std::unique_ptr<sea::solver::Solver> s;
    solve("aig", {mk<EQ>(mkOp(op, x, y), num(1, 8))}, s);
    std::string text;
    llvm::raw_string_ostream os(text);
    s->to_smt_lib(os, sea::solver::Smt2Dialect::Native, true);
    CHECK(text.find("_i ") == std::string::npos &&
              text.find(name) != std::string::npos,
          name << " in the printed query: " << text);
  }
  done(before, "text");
}

} // namespace

int main() {
  testProbe();
  testConfig();
  testForm();
  testMeaning();
  testModels();
  testSharing();
  testNative();
  testCircuit();
  testText();
  llvm::outs() << "failures: " << failures << "\n";
  return failures ? 1 : 0;
}
