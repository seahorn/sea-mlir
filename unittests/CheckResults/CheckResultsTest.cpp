// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- CheckResultsTest.cpp - the self-checks of sea-vc's runs ------------===//
//
// tools/sea-vc/CheckResults.h and NarrowCheck.h:
//  merge     over every kind of result: all of a run that ends counts, of a
//            retried run only an invalid one, with its report marked; the
//            parts of a split add up
//  narrow    checkNarrowed on indices narrowed at a right and at a wrong
//            width: valid, invalid, unknown, unexpressible (both reasons),
//            not narrowed
//  no-solver a solver that cannot be made: not complete, and an invalid
//            index found before it is kept
// Prints `failures: N`.
//
//===----------------------------------------------------------------------===//

// boost hash templates are only forward-declared by Expr.hh; define them here
// (a Release build does not export the instantiations from libSeaExpr).
#include "NarrowCheck.h"
#include "RunMode.h"
#include "sea/Dialect/Sea/SeaDialect.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Expr/Expr.hh"
#include "sea/VC/Names.h"
#include "sea/VC/SymStore.hh"
#include <boost/functional/hash.hpp>

#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/MLIRContext.h"
#include "mlir/Parser/Parser.h"
#include "llvm/Support/raw_ostream.h"

#include <string>
#include <vector>

using namespace sea::vcrun;
using namespace expr;

static unsigned failures = 0;

static void expect(bool ok, const llvm::Twine &what) {
  if (!ok) {
    llvm::errs() << "FAIL: " << what << "\n";
    ++failures;
  }
}

static void section(const char *name, unsigned before) {
  llvm::outs() << name << ": " << (failures == before ? "ok" : "FAIL") << "\n";
}

/// A run's results with the kinds of \p set: 1 invalid, 2 a fill, 4
/// premise-false, 8 narrowing not proven; the counts tell the kinds apart.
static CheckResults results(unsigned set, const std::string &name) {
  CheckResults r;
  r.invalid = set & 1 ? 1 : 0;
  r.fillUnproved = set & 2 ? 10 : 0;
  r.premiseFalse = set & 4 ? 100 : 0;
  r.narrowUnproven = set & 8 ? 1000 : 0;
  r.report = "report " + name + "\n";
  r.audit = "audit " + name + "\n";
  return r;
}

static uint64_t counts(const CheckResults &r) {
  return r.invalid + r.fillUnproved + r.premiseFalse + r.narrowUnproven;
}

static void testMerge() {
  const unsigned before = failures;
  // the exit status 5 and the verdict, stated from the kinds
  for (unsigned set = 0; set < 16; ++set) {
    const CheckResults r = results(set, "r");
    expect(r.failed() == ((set & 7) != 0), "status 5: " + llvm::Twine(set));
    expect(r.forbidVerdict() == (set != 0), "a verdict: " + llvm::Twine(set));
  }
  for (unsigned retried = 0; retried < 16; ++retried)
    for (unsigned answering = 0; answering < 16; ++answering) {
      const std::string at = "retried=" + std::to_string(retried) +
                             " answering=" + std::to_string(answering);
      const CheckResults old = results(retried, "old");
      const CheckResults last = results(answering, "last");
      CheckResults total;
      total.addRetried(old, "a reason");
      total.add(last);
      const bool invalid = retried & 1;
      expect(counts(total) == counts(last) + (invalid ? 1 : 0),
             "what counts: " + at);
      expect(total.audit == last.audit, "the audit: " + at);
      expect(total.report ==
                 (invalid ? "check-retried-run: begin (a reason)\nreport old\n"
                            "check-retried-run: end\n"
                          : "") +
                     last.report,
             "the report: " + at);
      // no verdict that the answering run or an invalid result forbids
      expect(total.forbidVerdict() == (answering != 0 || invalid),
             "the verdict: " + at);

      // the same two runs as the parts of a split: nothing is lost
      CheckResults parts;
      parts.add(old);
      parts.add(last);
      expect(counts(parts) == counts(old) + counts(last),
             "the parts add up: " + at);
      expect(parts.report == "report old\nreport last\n" &&
                 parts.audit == "audit old\naudit last\n",
             "the parts' reports: " + at);
    }
  // a run returns its results with its outcome, whatever that is
  RunOutcome outcome = RunOutcome::retry(RetryReason::SatUnderPtrInt);
  expect(!outcome.checks.forbidVerdict(), "a new outcome has results");
  outcome.checks = results(1, "r");
  const RunOutcome copy = outcome;
  expect(copy.checks.invalid == 1 && copy.retryReason(), "the outcome's");
  section("merge", before);
}

/// One object of 16 bytes and an offset with no bound but the A-INB of the
/// access.
static const char *const kProgram = R"(
sea.program @p {
  %a = sea.segment "heap.1" base 4096 : i64 size 16 : i64 align 16 kind "heap" : !sea.addr<64>
  %i = sea.nondet "i" [0] : i64
  %ai = sea.addr.add %a, %i : !sea.addr<64>, i64
  %c16 = sea.const 16 : i64
  %out = sea.addr.add %a, %c16 : !sea.addr<64>, i64
  sea.halt
}
)";

using MakeSolver =
    llvm::function_ref<std::unique_ptr<sea::solver::Solver>(ExprFactory &)>;

static std::unique_ptr<sea::solver::Solver> z3(ExprFactory &efac,
                                               uint64_t rlimit = 0) {
  sea::solver::Limits limits;
  limits.rlimit = rlimit;
  return sea::solver::makeSolver(efac, sea::solver::Backend::Z3, limits,
                                 sea::solver::SolverConfig());
}

/// The program encoded, and a read at `ai`.
struct Encoded {
  ExprFactory efac;
  sea::ValueNames names;
  SeaMOptions options;
  sea::SeaOpSem sem;
  sea::SymStore store;
  ExprVector side;
  sea::OpSemContext ctx;
  Expr base, ai, out, index;

  explicit Encoded(sea::ProgramOp program)
      : names(program), sem(efac, names, false, /*seam=*/true, &options),
        store(efac), ctx(store, side) {
    mlir::Block &body = program.getBody().front();
    ctx.setPathCond(mk<TRUE>(efac));
    if (failed(sem.exec(body, ctx))) {
      expect(false, "the program is not encoded");
      return;
    }
    std::vector<mlir::Value> pointers;
    for (mlir::Operation &op : body)
      if (op.getNumResults() == 1 &&
          mlir::isa<sea::AddrType>(op.getResult(0).getType()))
        pointers.push_back(op.getResult(0));
    expect(pointers.size() == 3, "the pointers of the program");
    base = sem.solverTerm(sem.lookup(pointers[0], ctx));
    ai = sem.lookup(pointers[1], ctx);
    out = sem.lookup(pointers[2], ctx);
    index = sem.solverTerm(ai);
  }

  /// The site of the read, narrowed to 2^k.
  NarrowStep::Site site(unsigned k) const { return {index, base, k, {ai}}; }

  /// Lowers a read at the index, narrowed to the width of the first site
  /// unless \p narrow is off, and checks \p sites. \p text: the lines.
  NarrowCheck check(const std::vector<NarrowStep::Site> &sites, bool narrow,
                    std::string &text, MakeSolver make) {
    NarrowTable table;
    if (narrow)
      table.byIndex.emplace(index.get(),
                            NarrowTable::Entry{base, sites.front().k});
    Expr memory = op::bind::mkConst(
        mkTerm<std::string>("memory", efac),
        sort::arrayTy(op::bv::bvsort(64, efac), op::bv::bvsort(8, efac)));
    Ackermannizer ack;
    ack.setNarrow(&table);
    ack.lower(mk<EQ>(op::array::select(memory, index),
                     op::bv::bvnum(mpz_class(0UL), 8, efac)));
    expect(ack.narrowedSelects().size() == (narrow ? 1 : 0),
           "the lowering does not narrow the read");
    llvm::raw_string_ostream os(text);
    return checkNarrowed(
        sites, ack, sem, [&] { return make(efac); },
        [](sea::solver::Solver &) { return true; }, os);
  }
};

static bool has(const std::string &text, llvm::StringRef part) {
  return llvm::StringRef(text).contains(part);
}

static void testNarrow(sea::ProgramOp program) {
  const unsigned before = failures;
  auto run = [&](unsigned k, bool narrow, auto change, std::string &text,
                 uint64_t rlimit = 0) {
    Encoded e(program);
    NarrowStep::Site site = e.site(k);
    change(e, site);
    return e.check({site}, narrow, text,
                   [&](ExprFactory &efac) { return z3(efac, rlimit); });
  };
  auto same = [](Encoded &, NarrowStep::Site &) {};
  // 16 bytes need 4 bits: 4 is right, 3 loses the upper half of the object
  {
    std::string text;
    NarrowCheck r = run(4, true, same, text);
    expect(r.complete && r.narrowed == 1 && r.valid == 1 && !r.invalid &&
               !r.unknown && !r.unexpressible,
           "k = 4: " + text);
  }
  {
    std::string text;
    NarrowCheck r = run(3, true, same, text);
    expect(r.complete && r.invalid == 1 && !r.valid && !r.unknown &&
               !r.unexpressible,
           "k = 3: " + text);
    expect(has(text, "narrow-check-invalid: ") && has(text, " k=3\n") &&
               has(text, " invalid=1 "),
           "the lines of k = 3: " + text);
  }
  // the same obligation without the resources to decide it: never valid
  {
    std::string text;
    NarrowCheck r = run(3, true, same, text, /*rlimit=*/1);
    expect(r.complete && r.unknown == 1 && !r.valid && !r.invalid,
           "rlimit 1: " + text);
    expect(has(text, "narrow-check-unknown: "), "its line: " + text);
  }
  // an access that is never in its object has no premise to state
  {
    std::string text;
    NarrowCheck r = run(
        4, true,
        [](Encoded &e, NarrowStep::Site &site) { site.addrs = {e.out}; }, text);
    expect(r.complete && r.unexpressible == 1 && !r.valid && !r.invalid,
           "out of the object: " + text);
    expect(has(text, "why=premise"), "its reason: " + text);
  }
  // an index that is not the base plus an offset
  {
    std::string text;
    NarrowCheck r = run(
        4, true,
        [](Encoded &e, NarrowStep::Site &site) {
          site.base = op::bv::bvConst(mkTerm<std::string>("other", e.efac), 64);
        },
        text);
    expect(r.complete && r.unexpressible == 1 && !r.valid && !r.invalid,
           "another base: " + text);
    expect(has(text, "why=shape"), "its reason: " + text);
  }
  {
    std::string text;
    NarrowCheck r = run(4, false, same, text);
    expect(r.complete && !r.narrowed && r.notNarrowed == 1 && !r.valid,
           "not narrowed: " + text);
  }
  section("narrow", before);
}

static void testNoSolver(sea::ProgramOp program) {
  const unsigned before = failures;
  // an invalid index takes two solvers (with free reads, then as it is)
  for (unsigned have = 0; have < 3; ++have) {
    Encoded e(program);
    std::string text;
    unsigned made = 0;
    NarrowCheck r = e.check({e.site(3)}, true, text, [&](ExprFactory &efac) {
      return made++ < have ? z3(efac) : nullptr;
    });
    expect(r.complete == (have == 2),
           "complete with solvers: " + llvm::Twine(have));
    expect(r.invalid == (have == 2 ? 1 : 0) && !r.valid,
           "the counts with solvers: " + llvm::Twine(have));
  }
  // the first index is invalid, the second has no solver
  {
    Encoded e(program);
    std::string text;
    unsigned made = 0;
    NarrowCheck r =
        e.check({e.site(3), e.site(3)}, true, text, [&](ExprFactory &efac) {
          return made++ < 2 ? z3(efac) : nullptr;
        });
    expect(!r.complete && r.invalid == 1, "the invalid index is lost");
    expect(has(text, "narrow-check-invalid: "), "its line is lost: " + text);
  }
  section("no-solver", before);
}

int main() {
  testMerge();
  mlir::MLIRContext context;
  context.loadDialect<sea::SeaDialect>();
  mlir::OwningOpRef<mlir::ModuleOp> module =
      mlir::parseSourceString<mlir::ModuleOp>(kProgram, &context);
  if (!module) {
    llvm::errs() << "FAIL: parse\n";
    return 1;
  }
  sea::ProgramOp program = *module->getOps<sea::ProgramOp>().begin();
  testNarrow(program);
  testNoSolver(program);
  llvm::outs() << "failures: " << failures << "\n";
  return failures != 0;
}
