// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

// A driver of fuzzWith (include/sea/Interp/FuzzExecutor.h;
// docs/design/FuzzGuidance.md, sections 6 and 8) with test executors:
//
//   honest         the interpreter behind the public interface only: its
//                  own NondetSource over FuzzInputs, RunOptions::fuzzTrace,
//                  a FuzzTrialEnd; fuzzWith treats it as external and
//                  replays its trials
//   lie-status     honest, but a failing run reports halted
//   skip-compare   records its events through the interpreter's hooks and
//                  leaves out the first comparison event of each trial
//   skip-assume    the same, leaving out the first passed assume instead
//   lie-gate       a blocked run names the next gate of the map (mod the
//                  number of gates) as the one that blocked it
//   extra-read     reads a key the run does not reach (a site the program
//                  does not have)
//   wrong-key      reads each value site in context [0] instead of its own
//   lie-value      computes with the low bit of each value flipped
//   miscount-steps honest, but one step more
//   no-at          an error end without its op, at every trial
//   refuse-memory  refuses programs with memory sites in prepare()
//   null           one enter(0), halted, no reads (--ceiling only)
//
// --corpus=<path> gives seeds (sea-run's --corpus), --reach-targets asks
// for sea-run's --reach-targets (which fuzzWith refuses). It prints the
// report as sea-run does (printFuzzReport, with the fuzz.gate lines), or
// the error of fuzzWith (exit 1). --ceiling=N: the strategy ceiling
// instead, trials/s of the null executor on the library's internal entry
// point (fuzz_detail::fuzzUnreplayed, FuzzRunner.h: nothing replayed) next
// to the
// interpreter's (sea::fuzz), N trials each; a measurement, no threshold.

#include "FuzzRunner.h"

#include "sea/Dialect/Sea/FpOps.h"
#include "sea/Dialect/Sea/SeaDialect.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Dialect/SeaImp/SeaImpDialect.h"
#include "sea/Interp/Fuzz.h"
#include "sea/Interp/FuzzExecutor.h"
#include "sea/Interp/Interpreter.h"
#include "sea/Interp/ParseInput.h"
#include "sea/Interp/ReachTargets.h"
#include "sea/Support/Diag.h"
#include "sea/Support/Output.h"
#include "sea/Support/Timer.h"

#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/MLIRContext.h"
#include "mlir/Parser/Parser.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/Format.h"
#include "llvm/Support/raw_ostream.h"

#include <string>

using namespace mlir;
using llvm::APInt;
using llvm::StringRef;

namespace {

enum class Kind {
  Honest,
  LieStatus,
  SkipCompare,
  SkipAssume,
  LieGate,
  ExtraRead,
  WrongKey,
  LieValue,
  MiscountSteps,
  NoAt,
  RefuseMemory,
  Null,
};

/// The interpreter's reads through FuzzInputs (the public interface):
/// value sites, memory cells, sea.uf rows. `wrongKey`: a value site's
/// value in context [0]; `flip`: the run computes with the low bit of
/// each value flipped (FuzzInputs keeps the value read).
class InputsSource : public sea::NondetSource {
public:
  InputsSource(sea::FuzzInputs &inputs, bool wrongKey, bool flip)
      : inputs(inputs), wrongKey(wrongKey), flip(flip) {}

  FailureOr<APInt> get(sea::NondetOp op, sea::SiteCtx ctx, std::string &origin,
                       std::string &error) override {
    return value(op.getSite(), ctx, op.getType().getIntOrFloatBitWidth(),
                 origin, error);
  }
  FailureOr<APInt> get(sea::StructNondetOp op, sea::SiteCtx ctx,
                       std::string &origin, std::string &error) override {
    return value(op.getSite(), ctx, op.getBitsWidth(), origin, error);
  }
  FailureOr<APInt> getCell(Operation *siteOp, sea::SiteCtx ctx,
                           const APInt &addr, StringRef object,
                           unsigned cellWidth, std::string &origin,
                           std::string &error) override {
    origin = "test";
    return inputs.cell(sea::memSiteOf(siteOp), ctx, object, addr, cellWidth,
                       error);
  }
  FailureOr<std::optional<APInt>> ufValue(Operation *op,
                                          llvm::ArrayRef<APInt> args,
                                          std::string &origin,
                                          std::string &error) override {
    if (!sea::ufCallee(op))
      return std::optional<APInt>();
    origin = "test";
    FailureOr<APInt> v = inputs.fnValue(
        sea::ufNameOf(op), args,
        op->getResult(0).getType().getIntOrFloatBitWidth(), error);
    if (failed(v))
      return failure();
    return std::optional<APInt>(*v);
  }

private:
  FailureOr<APInt> value(uint64_t site, sea::SiteCtx ctx, unsigned width,
                         std::string &origin, std::string &error) {
    origin = "test";
    static const int64_t zero[] = {0};
    FailureOr<APInt> v =
        inputs.value(site, wrongKey ? sea::SiteCtx(zero) : ctx, width, error);
    if (failed(v) || !flip)
      return v;
    APInt x = *v;
    x.flipBit(0);
    return x;
  }

  sea::FuzzInputs &inputs;
  bool wrongKey, flip;
};

class TestExecutor : public sea::FuzzExecutor {
public:
  explicit TestExecutor(Kind kind) : kind(kind) {}

  StringRef name() const override { return "test"; }

  LogicalResult prepare(sea::ProgramOp p, const sea::FuzzMap &m,
                        const sea::FuzzSemantics &semantics,
                        std::string &error) override {
    program = p;
    map = &m;
    if (kind == Kind::RefuseMemory)
      for (const sea::FuzzMap::Site &s : m.sites)
        if (s.site.memory) {
          error = "memory site " + std::to_string(s.site.site) +
                  ": this executor reads no memory";
          return failure();
        }
    // bounded math ops: their values are the interpreter wrapper's
    // business (FuzzInputs.h)
    bool math = false;
    p.walk([&](Operation *op) {
      if (sea::isFpMathUf(op) && sea::fpUlpOf(op))
        math = true;
    });
    if (math) {
      error = "bounded math ops are not implemented";
      return failure();
    }
    options.maxSteps = semantics.maxSteps;
    options.addr0IsNull = semantics.addr0IsNull;
    options.memhavocNullNoop = semantics.memhavocNullNoop;
    options.prints = false;
    for (const sea::FuzzMap::Site &s : m.sites)
      if (!s.site.memory)
        unreached = std::max(unreached, s.site.site + 1);
    return success();
  }

  sea::FuzzTrialEnd run(sea::FuzzInputs &inputs,
                        sea::FuzzTrace &trace) override {
    sea::FuzzTrialEnd end;
    if (kind == Kind::Null) {
      trace.enter(0);
      end.status = sea::RunStatus::Halted;
      end.steps = 1;
      return end;
    }
    if (kind == Kind::ExtraRead) {
      std::string error;
      (void)inputs.value(unreached, {}, 8, error);
    }
    InputsSource source(inputs, kind == Kind::WrongKey, kind == Kind::LieValue);
    sea::RunOptions opts = options;
    if (kind == Kind::SkipCompare || kind == Kind::SkipAssume)
      recordByHooks(opts, trace, kind == Kind::SkipAssume);
    else
      opts.fuzzTrace = &trace;
    sea::RunResult r = sea::interpret(program, source, opts);
    end.status = r.status;
    end.at = r.at;
    end.steps = r.steps;
    end.message = r.message;
    if (r.status == sea::RunStatus::AssumeBlocked) {
      end.gate = map->gateId(r.at);
      if (kind == Kind::LieGate && end.gate)
        end.gate = (*end.gate + 1) % map->gates.size();
    }
    if (kind == Kind::LieStatus && r.status == sea::RunStatus::AssertFailed)
      end.status = sea::RunStatus::Halted;
    if (kind == Kind::MiscountSteps)
      ++end.steps;
    if (kind == Kind::NoAt) {
      end.status = sea::RunStatus::Error;
      end.at = nullptr;
      end.gate.reset();
      end.message = "no-at";
    }
    return end;
  }

private:
  /// The trace through the hooks (an external executor's view), without
  /// the first comparison event of the trial, or (`skipAssume`) without
  /// its first passed assume.
  void recordByHooks(sea::RunOptions &opts, sea::FuzzTrace &trace,
                     bool skipAssume) {
    const sea::FuzzMap &m = *map;
    opts.onBlock = [&m, &trace](Block *from, Block *to) {
      unsigned t = *m.blockId(to);
      int64_t f = from ? int64_t(*m.blockId(from)) : -1;
      trace.enter(*m.edgeId(f, t));
    };
    auto skipped = std::make_shared<bool>(false);
    opts.onAssume = [&m, &trace, skipped, skipAssume](sea::AssumeOp a) {
      if (skipAssume && !*skipped) {
        *skipped = true;
        return;
      }
      trace.passAssume(*m.gateId(a));
    };
    opts.onCmp = [&m, &trace, skipped,
                  skipAssume](Operation &op, sea::ICmpPredicate p,
                              const APInt &a, const APInt &b) {
      unsigned c = *m.cmpId(&op);
      if (!skipAssume && !*skipped) {
        *skipped = true;
        return;
      }
      trace.compare(c, sea::fuzzCmpBucket(p, a, b));
      if (m.cmps[c].role == sea::CmpRole::Assume)
        trace.distance(c, sea::fuzzFlipDistance(p, a, b, holds(p, a, b)));
    };
  }

  static bool holds(sea::ICmpPredicate p, const APInt &a, const APInt &b) {
    switch (p) {
    case sea::ICmpPredicate::eq:
      return a == b;
    case sea::ICmpPredicate::ne:
      return a != b;
    case sea::ICmpPredicate::ult:
      return a.ult(b);
    case sea::ICmpPredicate::ule:
      return a.ule(b);
    case sea::ICmpPredicate::ugt:
      return a.ugt(b);
    case sea::ICmpPredicate::uge:
      return a.uge(b);
    case sea::ICmpPredicate::slt:
      return a.slt(b);
    case sea::ICmpPredicate::sle:
      return a.sle(b);
    case sea::ICmpPredicate::sgt:
      return a.sgt(b);
    case sea::ICmpPredicate::sge:
      return a.sge(b);
    }
    return false;
  }

  Kind kind;
  sea::ProgramOp program;
  const sea::FuzzMap *map = nullptr;
  sea::RunOptions options;
  /// a value site number the program does not have
  uint64_t unreached = 0;
};

} // namespace

int main(int argc, char **argv) {
  namespace cl = llvm::cl;
  cl::opt<std::string> file(cl::Positional, cl::desc("<file.mlir>"),
                            cl::Required);
  cl::opt<std::string> programName(
      "program", cl::desc("the program (default: the first)"));
  cl::opt<Kind> kind(
      "executor", cl::desc("the test executor"), cl::init(Kind::Honest),
      cl::values(clEnumValN(Kind::Honest, "honest", ""),
                 clEnumValN(Kind::LieStatus, "lie-status", ""),
                 clEnumValN(Kind::SkipCompare, "skip-compare", ""),
                 clEnumValN(Kind::SkipAssume, "skip-assume", ""),
                 clEnumValN(Kind::LieGate, "lie-gate", ""),
                 clEnumValN(Kind::ExtraRead, "extra-read", ""),
                 clEnumValN(Kind::WrongKey, "wrong-key", ""),
                 clEnumValN(Kind::LieValue, "lie-value", ""),
                 clEnumValN(Kind::MiscountSteps, "miscount-steps", ""),
                 clEnumValN(Kind::NoAt, "no-at", ""),
                 clEnumValN(Kind::RefuseMemory, "refuse-memory", ""),
                 clEnumValN(Kind::Null, "null", "")));
  // the fuzz options, as sea-run's (names and defaults)
  cl::opt<uint64_t> trials("fuzz", cl::init(300));
  cl::opt<uint64_t> seed("seed", cl::init(0));
  cl::opt<bool> cmp("fuzz-cmp", cl::init(true));
  cl::opt<std::string> keep("fuzz-keep", cl::init("blocks"));
  cl::opt<sea::FuzzStrategy> strategy(
      "fuzz-strategy", cl::init(sea::FuzzStrategy::Corpus),
      cl::values(clEnumValN(sea::FuzzStrategy::Corpus, "corpus", ""),
                 clEnumValN(sea::FuzzStrategy::Mcmc, "mcmc", "")));
  cl::opt<double> mcmcShare("fuzz-mcmc-share", cl::init(1));
  cl::opt<bool> keepGoing("keep-going", cl::init(false));
  cl::opt<bool> defer("defer-memory-errors", cl::init(false));
  cl::opt<std::string> outDir("fuzz-out");
  cl::list<std::string> corpus("corpus", cl::desc("seed corpus files"));
  cl::opt<bool> reach("reach-targets", cl::init(false),
                      cl::desc("the checks as reach targets"));
  cl::opt<uint64_t> ceiling(
      "ceiling", cl::init(0),
      cl::desc("measure the strategy ceiling with this many trials"));
  cl::ParseCommandLineOptions(argc, argv, "fuzzWith test driver\n");

  MLIRContext ctx;
  ctx.loadDialect<sea::SeaDialect>();
  ctx.loadDialect<sea::imp::SeaImpDialect>();
  // as sea-run parses (positions under named locations: the at= fields)
  OwningOpRef<ModuleOp> module = sea::parseInputFile(file, &ctx);
  if (!module) {
    llvm::errs() << "cannot parse " << file << "\n";
    return 2;
  }
  sea::ProgramOp program;
  for (sea::ProgramOp p : module->getOps<sea::ProgramOp>())
    if (programName.empty() || p.getSymName() == programName) {
      program = p;
      break;
    }
  if (!program) {
    llvm::errs() << "no program " << programName << "\n";
    return 2;
  }
  sea::FuzzOptions fo;
  fo.trials = trials;
  fo.seed = seed;
  fo.ranges = true;
  fo.rangeShare = 0.5;
  fo.cmpCoverage = cmp;
  std::string error;
  if (failed(sea::parseFuzzKeep(keep, fo.keep, error))) {
    llvm::errs() << error << "\n";
    return 2;
  }
  fo.strategy = strategy;
  fo.mcmcShare = mcmcShare;
  fo.keepGoing = keepGoing;
  fo.deferMemoryErrors = defer;
  fo.outDir = outDir;
  std::vector<sea::CorpusEntryText> seeds;
  sea::SiteNames siteNames = sea::SiteNames::of(program);
  for (const std::string &c : corpus)
    if (failed(sea::readCorpus(c, seeds, error, {&siteNames}))) {
      llvm::errs() << error << "\n";
      return 2;
    }
  std::vector<sea::ReachTarget> targets;
  if (reach) {
    sea::ReachKinds kinds;
    kinds.checks = true;
    targets = sea::collectReachTargets(program, kinds);
    fo.reachTargets = sea::reachTargetOps(targets);
  }

  if (ceiling) {
    // the strategy's own cost per trial: the null executor, nothing
    // replayed, next to the interpreter's trials (sea::fuzz)
    fo.trials = ceiling;
    TestExecutor null(Kind::Null);
    sea::Stopwatch t0;
    FailureOr<sea::FuzzReport> a =
        sea::fuzz_detail::fuzzUnreplayed(program, null, {}, fo, error);
    double s0 = t0.seconds();
    if (failed(a)) {
      llvm::errs() << "error: " << error << "\n";
      return 1;
    }
    sea::Stopwatch t1;
    FailureOr<sea::FuzzReport> b = sea::fuzz(program, {}, fo, error);
    double s1 = t1.seconds();
    if (failed(b)) {
      llvm::errs() << "error: " << error << "\n";
      return 1;
    }
    llvm::outs() << "ceiling: @" << program.getSymName()
                 << " trials=" << a->trials << " null-trials/s="
                 << llvm::format("%.0f", s0 > 0 ? a->trials / s0 : 0.0)
                 << " interpreter-trials/s="
                 << llvm::format("%.0f", s1 > 0 ? b->trials / s1 : 0.0)
                 << " interpreter-steps=" << b->steps << "\n";
    return 0;
  }

  TestExecutor executor(kind);
  FailureOr<sea::FuzzReport> rep =
      sea::fuzzWith(program, executor, seeds, fo, error);
  if (failed(rep)) {
    llvm::outs().flush();
    llvm::errs() << "error: " << error << "\n";
    return 1;
  }
  sea::out::Emitter out(llvm::outs(), sea::out::Format::Text);
  sea::printFuzzReport(out, *rep, fo, seeds, /*gateLines=*/true);
  out.flush();
  return 0;
}
