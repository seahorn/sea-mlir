// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- sea-expr-eval.cpp - evaluate bit-vector terms through Expr -*- C++
//-*-===//
//
// Test utility for the Expr port. Reads one closed bit-vector term per line,
// builds it as an Expr, and evaluates all of them with one solver call: each
// term t_i gets a fresh constant x_i with the assertion x_i = t_i, and the
// value of x_i is read from the model. This exercises Expr construction and
// the solver marshalling (Expr -> z3 / Yices / Bitwuzla -> model -> Expr).
//
// Input lines (values are unsigned decimal):
//   bin <smt-op> <w> <a> <b>     bvadd, bvsub, ..., bvashr
//   cmp <smt-op> <w> <a> <b>     =, distinct, bvult, ...; result is 0/1
//   zext|sext <w> <w2> <a>       extend a from w to w2 bits
//   trunc <w> <w2> <a>           low w2 bits of a
//   ite <w> <c> <a> <b>          c is 0/1
//   concat <w> <w2> <a> <b>      a above b (w + w2 bits)
//   extract <w> <low> <ew> <a>   ew bits of a from bit low
//   mulo u|s <w> <a> <b>         the VC's native mul overflow; result 0/1
// The encodings of the sea.fp ops over bits (op::fp in ExprOpFp.hh, what
// the VC builds; <fmt> f64 | f32 | f16 | bf16, <rm> RNE | RNA | RTP | RTN |
// RTZ, values the operands' bits):
//   fpbin fp.add|fp.sub|fp.mul|fp.div <fmt> <rm> <a> <b>    result bits
//   fpminmax max|min num|nan <fmt> <a> <b>   sea.fp.maximumnum (max num),
//                                    maximum (max nan), minimumnum, minimum
//   fpfma <fmt> <rm> <a> <b> <c>
//   fpun sqrt|recip <fmt> <rm> <a>   sea.fp.sqrt, sea.fp.reciprocal
//   fpconv <rm> <src fmt> <dst fmt> <a>
//   fpfromint s|u <rm> <w> <fmt> <a>                  a: an integer of w bits
//   fptoint s|u <rm> <fmt> <w> <a>                    result: w bits
//   fpcmp <outcomes> <fmt> <a> <b>   outcomes: the set, bit 0 less, 1 equal,
//                                    2 greater, 3 unordered; result 0/1
//   fpclass <mask> <fmt> <a>         the llvm.is.fpclass mask; result 0/1
// An operand written ?<name> is a free bit-vector constant <name> of the
// operand's width (names other than x<n>, the line results).
// Output: one unsigned decimal value per input line, in order; with --smt2,
// the assertions x<n> = <term of line n> as SMT-LIB (z3 only), not solved
// (utils/check-semantics.py --exhaustive-fp proves the compare and class
// encodings over free operands with it).
//
//===----------------------------------------------------------------------===//

#include "sea/Expr/Expr.hh"
#include "sea/Expr/ExprAPInt.hh"
#include "sea/Expr/ExprOpFp.hh"
#include "sea/Expr/ExprOverflow.hh"
#include "sea/Expr/Smt/SolverFactory.h"
#include "sea/Support/AgentGuide.h"
#include "sea/Support/Diag.h"
#include "sea/Support/Log.h"
#include "sea/Support/Version.h"

#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSwitch.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/InitLLVM.h"
#include "llvm/Support/LineIterator.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/raw_ostream.h"

#include <memory>

using namespace expr;
using namespace expr::op;
using namespace llvm;

static cl::opt<std::string> inputFilename(cl::Positional, cl::desc("<input>"),
                                          cl::init("-"));

using sea::solver::Backend;
static cl::opt<Backend>
    backend("solver", cl::desc("Solver to evaluate with"),
            cl::init(Backend::Z3),
            cl::values(clEnumValN(Backend::Z3, "z3", "z3"),
                       clEnumValN(Backend::Yices, "yices", "Yices 2"),
                       clEnumValN(Backend::Bitwuzla, "bitwuzla",
                                  "Bitwuzla (if built with BITWUZLA_ROOT)"),
                       clEnumValN(Backend::Arena, "arena",
                                  "the arena rewriter in front of z3 "
                                  "(docs/design/QfbvDriver.md)")));

static cl::opt<bool> agent("agent",
                           cl::desc("Print a terse guide for agents and exit"),
                           cl::init(false));

static cl::opt<bool>
    smt2("smt2",
         cl::desc("Print the assertions x<n> = <line n> as SMT-LIB and exit "
                  "without solving (z3 only)"),
         cl::init(false));

static const char *const agentGuide =
    R"(sea-expr-eval agent guide (plain, terse)

WHAT: test utility for the Expr port. Builds closed bit-vector terms as
Expr, solves them with z3, Yices or Bitwuzla through sea's marshalling, and
prints the model values. utils/check-semantics.py compares its output with z3's
own SMT-LIB evaluation and with sea-run.

TYPICAL:
  printf 'bin bvadd 8 200 100\n' | sea-expr-eval --solver=yices   # 44
  (--solver=bitwuzla works only if built with -DBITWUZLA_ROOT=<install>;
  --solver=arena rewrites the equations with the arena first, then z3)

INPUT (one term per line, unsigned decimal values):
  bin <bvadd|bvsub|...|bvashr> <w> <a> <b>
  cmp <=|distinct|bvult|...> <w> <a> <b>     (prints 0 or 1)
  zext|sext <w> <w2> <a>    trunc <w> <w2> <a>    ite <w> <c> <a> <b>
  the sea.fp encodings (z3 and Bitwuzla for the FP nodes, Bitwuzla not
  bf16; fpcmp / fpclass / fpminmax are bit-vector logic):
  fpbin fp.add <fmt> <rm> <a> <b>, fpfma, fpun sqrt|recip, fpconv,
  fpfromint, fptoint,
  fpcmp <outcomes> <fmt> <a> <b>, fpminmax max|min num|nan <fmt> <a> <b>,
  fpclass <mask> <fmt> <a>  (see the source header)
  an operand ?<name>: a free constant (then use --smt2)

OUTPUT: one unsigned decimal value per input line, in order (stdout).
--smt2: the assertions x<n> = <line n> as SMT-LIB instead (z3 only).
stderr: `tool.version: ...` first, then diagnostics.
STATUS CODES: 0 ok; 1 bad input or solver did not return sat.
)";

static int fail(const Twine &msg) {
  errs() << "sea-expr-eval: " << msg << "\n";
  return 1;
}

namespace {
struct TermBuilder {
  ExprFactory &efac;
  Expr trueE, falseE;
  /// Width of each free constant; a name reused at another width is an error.
  StringMap<unsigned> freeWidth;
  bool hasFree = false;
  /// Set by num() on a bad operand; build() callers check it.
  bool bad = false;

  explicit TermBuilder(ExprFactory &efac)
      : efac(efac), trueE(mk<TRUE>(efac)), falseE(mk<FALSE>(efac)) {}

  /// A numeral, or for ?<name> the free constant <name>.
  Expr num(StringRef text, unsigned w) {
    if (text.consume_front("?")) {
      // x<n> names the result constants; a free name must not collide.
      bool clash = text.empty();
      if (text.size() > 1 && text[0] == 'x' &&
          text.drop_front().find_first_not_of("0123456789") == StringRef::npos)
        clash = true;
      auto ins = freeWidth.try_emplace(text, w);
      if (clash || ins.first->second != w) {
        bad = true;
        return bv::bvnum(mpz_class(std::string("0")), w, efac);
      }
      hasFree = true;
      return bv::bvConst(mkTerm<std::string>(text.str(), efac), w);
    }
    return bv::bvnum(mpz_class(text.str()), w, efac);
  }

  /// Returns the term and its result width, or nullptr on bad input.
  Expr build(StringRef line, unsigned &width) {
    SmallVector<StringRef> f;
    line.split(f, ' ', -1, /*KeepEmpty=*/false);
    auto u = [&](size_t i) {
      unsigned v = 0;
      return i < f.size() && !f[i].getAsInteger(10, v) ? v : 0u;
    };
    if (f.size() == 5 && f[0] == "bin") {
      unsigned w = width = u(2);
      Expr a = num(f[3], w), b = num(f[4], w);
      static const StringMap<std::function<Expr(Expr, Expr)>> ops = {
          {"bvadd", [](Expr a, Expr b) { return mk<BADD>(a, b); }},
          {"bvsub", [](Expr a, Expr b) { return mk<BSUB>(a, b); }},
          {"bvmul", [](Expr a, Expr b) { return mk<BMUL>(a, b); }},
          {"bvudiv", [](Expr a, Expr b) { return mk<BUDIV>(a, b); }},
          {"bvsdiv", [](Expr a, Expr b) { return mk<BSDIV>(a, b); }},
          {"bvurem", [](Expr a, Expr b) { return mk<BUREM>(a, b); }},
          {"bvsrem", [](Expr a, Expr b) { return mk<BSREM>(a, b); }},
          {"bvand", [](Expr a, Expr b) { return mk<BAND>(a, b); }},
          {"bvor", [](Expr a, Expr b) { return mk<BOR>(a, b); }},
          {"bvxor", [](Expr a, Expr b) { return mk<BXOR>(a, b); }},
          {"bvshl", [](Expr a, Expr b) { return mk<BSHL>(a, b); }},
          {"bvlshr", [](Expr a, Expr b) { return mk<BLSHR>(a, b); }},
          {"bvashr", [](Expr a, Expr b) { return mk<BASHR>(a, b); }},
      };
      auto it = ops.find(f[1]);
      return it == ops.end() ? Expr() : it->second(a, b);
    }
    if (f.size() == 5 && f[0] == "mulo" && (f[1] == "u" || f[1] == "s")) {
      unsigned w = u(2);
      width = 1;
      return mk<ITE>(bv::mulOverflows(f[1] == "s", num(f[3], w), num(f[4], w)),
                     num("1", 1), num("0", 1));
    }
    if (f.size() == 5 && f[0] == "cmp") {
      unsigned w = u(2);
      width = 1;
      Expr a = num(f[3], w), b = num(f[4], w);
      static const StringMap<std::function<Expr(Expr, Expr)>> ops = {
          {"=", [](Expr a, Expr b) { return mk<EQ>(a, b); }},
          {"distinct", [](Expr a, Expr b) { return mk<NEQ>(a, b); }},
          {"bvult", [](Expr a, Expr b) { return mk<BULT>(a, b); }},
          {"bvule", [](Expr a, Expr b) { return mk<BULE>(a, b); }},
          {"bvugt", [](Expr a, Expr b) { return mk<BUGT>(a, b); }},
          {"bvuge", [](Expr a, Expr b) { return mk<BUGE>(a, b); }},
          {"bvslt", [](Expr a, Expr b) { return mk<BSLT>(a, b); }},
          {"bvsle", [](Expr a, Expr b) { return mk<BSLE>(a, b); }},
          {"bvsgt", [](Expr a, Expr b) { return mk<BSGT>(a, b); }},
          {"bvsge", [](Expr a, Expr b) { return mk<BSGE>(a, b); }},
      };
      auto it = ops.find(f[1]);
      if (it == ops.end())
        return Expr();
      // A Bool result, returned as a bv1 so every line has a bit-vector value.
      return mk<ITE>(it->second(a, b), num("1", 1), num("0", 1));
    }
    if (f.size() == 4 && (f[0] == "zext" || f[0] == "sext")) {
      unsigned w = u(1);
      width = u(2);
      Expr a = num(f[3], w);
      return f[0] == "zext" ? bv::zext(a, width) : bv::sext(a, width);
    }
    if (f.size() == 4 && f[0] == "trunc") {
      unsigned w = u(1);
      width = u(2);
      return bv::extract(width - 1, 0, num(f[3], w));
    }
    if (f.size() == 5 && f[0] == "concat") {
      unsigned w = u(1), w2 = u(2);
      width = w + w2;
      return bv::concat(num(f[3], w), num(f[4], w2));
    }
    if (f.size() == 5 && f[0] == "extract") {
      unsigned w = u(1), low = u(2);
      width = u(3);
      return bv::extract(low + width - 1, low, num(f[4], w));
    }
    // the sea.fp encodings
    auto fmt = [](StringRef n) -> std::optional<fp::Format> {
      if (n == "f64")
        return fp::Format{11, 53};
      if (n == "f32")
        return fp::Format{8, 24};
      if (n == "f16")
        return fp::Format{5, 11};
      if (n == "bf16")
        return fp::Format{8, 8};
      return std::nullopt;
    };
    auto rm = [](StringRef n) -> std::optional<fp::Rm> {
      return llvm::StringSwitch<std::optional<fp::Rm>>(n)
          .Case("RNE", fp::Rm::RNE)
          .Case("RNA", fp::Rm::RNA)
          .Case("RTP", fp::Rm::RTP)
          .Case("RTN", fp::Rm::RTN)
          .Case("RTZ", fp::Rm::RTZ)
          .Default(std::nullopt);
    };
    auto b1 = [&](Expr c) { return mk<ITE>(c, num("1", 1), num("0", 1)); };
    if (f.size() == 6 && f[0] == "fpbin") {
      auto F = fmt(f[2]);
      auto m = rm(f[3]);
      if (!F || !m)
        return Expr();
      width = F->width();
      Expr a = num(f[4], width), b = num(f[5], width);
      if (f[1] == "fp.add")
        return fp::binary<FP_ADD>(*m, a, b, *F);
      if (f[1] == "fp.sub")
        return fp::binary<FP_SUB>(*m, a, b, *F);
      if (f[1] == "fp.mul")
        return fp::binary<FP_MUL>(*m, a, b, *F);
      if (f[1] == "fp.div")
        return fp::binary<FP_DIV>(*m, a, b, *F);
      return Expr();
    }
    if (f.size() == 6 && f[0] == "fpminmax" &&
        (f[1] == "max" || f[1] == "min") && (f[2] == "num" || f[2] == "nan")) {
      auto F = fmt(f[3]);
      if (!F)
        return Expr();
      width = F->width();
      return fp::minMaxBits(f[1] == "max", f[2] == "num", num(f[4], width),
                            num(f[5], width), *F);
    }
    // sea.fp.sqrt / sea.fp.reciprocal without a bound (FpMath.md, 7.1)
    if (f.size() == 5 && f[0] == "fpun" &&
        (f[1] == "sqrt" || f[1] == "recip")) {
      auto F = fmt(f[2]);
      auto m = rm(f[3]);
      if (!F || !m)
        return Expr();
      width = F->width();
      Expr a = num(f[4], width);
      return f[1] == "sqrt" ? fp::sqrt(*m, a, *F) : fp::reciprocal(*m, a, *F);
    }
    if (f.size() == 6 && f[0] == "fpfma") {
      auto F = fmt(f[1]);
      auto m = rm(f[2]);
      if (!F || !m)
        return Expr();
      width = F->width();
      return fp::fma(*m, num(f[3], width), num(f[4], width), num(f[5], width),
                     *F);
    }
    if (f.size() == 5 && f[0] == "fpconv") {
      auto m = rm(f[1]);
      auto S = fmt(f[2]), D = fmt(f[3]);
      if (!m || !S || !D)
        return Expr();
      width = D->width();
      return fp::convert(*m, num(f[4], S->width()), *S, *D);
    }
    if (f.size() == 6 && f[0] == "fpfromint" && (f[1] == "s" || f[1] == "u")) {
      auto m = rm(f[2]);
      auto F = fmt(f[4]);
      unsigned w = u(3);
      if (!m || !F || w == 0)
        return Expr();
      width = F->width();
      return fp::fromInt(f[1] == "s", *m, num(f[5], w), *F);
    }
    if (f.size() == 6 && f[0] == "fptoint" && (f[1] == "s" || f[1] == "u")) {
      auto m = rm(f[2]);
      auto F = fmt(f[3]);
      width = u(4);
      if (!m || !F || width == 0)
        return Expr();
      return fp::toInt(f[1] == "s", *m, num(f[5], F->width()), *F, width);
    }
    if (f.size() == 5 && f[0] == "fpcmp") {
      auto F = fmt(f[2]);
      if (!F)
        return Expr();
      width = 1;
      return b1(
          fp::cmpBits(u(1), num(f[3], F->width()), num(f[4], F->width()), *F));
    }
    if (f.size() == 4 && f[0] == "fpclass") {
      auto F = fmt(f[2]);
      if (!F || u(1) == 0)
        return Expr();
      width = 1;
      return b1(fp::classBits(u(1), num(f[3], F->width()), *F));
    }
    if (f.size() == 5 && f[0] == "ite") {
      unsigned w = width = u(1);
      Expr c = mk<EQ>(num(f[2], 1), num("1", 1));
      return mk<ITE>(c, num(f[3], w), num(f[4], w));
    }
    return Expr();
  }
};
} // namespace

int main(int argc, char **argv) {
  InitLLVM y(argc, argv);
  sea::log::init(); // SEA_LOG / SEA_LOG_FILE, before --log
  // Repeated warnings are summarized at exit, whatever the exit path.
  struct Summary {
    ~Summary() { sea::diag::printSummary(); }
  } summary;
  sea::setVersionPrinter("sea-expr-eval");
  cl::ParseCommandLineOptions(argc, argv, "Evaluate bv terms through Expr\n");
  if (agent) {
    sea::printAgentGuide(outs(), agentGuide, argv[0]);
    return 0;
  }

  // stdout carries only the values (utils/check-semantics.py parses it), so
  // the version goes to stderr.
  errs() << "tool.version: " << sea::versionString() << "\n";

  auto buf = MemoryBuffer::getFileOrSTDIN(inputFilename);
  if (!buf)
    return fail("cannot read " + inputFilename);

  if (smt2 && backend != Backend::Z3)
    return fail("--smt2 needs --solver=z3");

  ExprFactory efac;
  TermBuilder tb(efac);
  // null after an error (a backend this build lacks)
  std::unique_ptr<sea::solver::Solver> solver =
      sea::solver::makeSolver(efac, backend);
  if (!solver)
    return 1;

  ExprVector vars;
  for (line_iterator it(**buf, /*SkipBlanks=*/true); !it.is_at_eof(); ++it) {
    unsigned width = 0;
    tb.bad = false;
    Expr t = tb.build(*it, width);
    if (!t || width == 0 || tb.bad)
      return fail("bad input line " + Twine(it.line_number()) + ": " + *it);
    Expr x = bv::bvConst(
        mkTerm<std::string>("x" + std::to_string(vars.size()), efac), width);
    vars.push_back(x);
    // FP nodes: z3 and Bitwuzla (the other backends do not marshal them;
    // sea-vc refuses them before encoding, vc.fp-solver). Bitwuzla refuses
    // an experimental format (bf16) when it encodes the line, below.
    if (backend != Backend::Z3 && backend != Backend::Bitwuzla &&
        fp::hasFpNode(t))
      return fail("line " + Twine(it.line_number()) +
                  " has FP terms: only --solver=z3 and --solver=bitwuzla "
                  "encode them");
    if (!solver->add(mk<EQ>(x, t)))
      return fail("the solver cannot encode line " + Twine(it.line_number()));
  }

  if (smt2) {
    solver->to_smt_lib(outs());
    return 0;
  }
  if (tb.hasFree)
    return fail("a free operand ?<name> needs --smt2");
  if (solver->check() != sea::solver::SolverResult::SAT)
    return fail("solver did not return sat");
  auto model = solver->get_model();
  for (Expr x : vars) {
    Expr v = model->eval(x, /*complete=*/true);
    if (!bv::is_bvnum(v))
      return fail("model value is not a numeral: " +
                  boost::lexical_cast<std::string>(*v));
    mpz_class n = bv::toMpz(v);
    // Normalize to [0, 2^w): a backend may return a signed numeral.
    mpz_class mod = mpz_class(1UL) << bv::widthBvNum(v);
    n = ((n % mod) + mod) % mod;
    outs() << n.to_string() << "\n";
  }
  return 0;
}
