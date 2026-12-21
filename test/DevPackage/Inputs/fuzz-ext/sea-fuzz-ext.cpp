// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- sea-fuzz-ext.cpp - an external fuzz executor -------------*- C++ -*-===//
//
// An executor of the fuzz guidance library outside sea-mlir
// (docs/guide/fuzz-executors.md; docs/design/FuzzGuidance.md, step 5),
// built against the developer package: the public headers
// include/sea/Interp/Fuzz*.h and the installed libraries, nothing else.
//
// prepare() compiles a program of a small fragment into a register
// machine: one slot per SSA value, one instruction per op, the map's ids
// (edges, gates, comparisons, sites) resolved at compile time. run()
// executes it, reads its inputs from FuzzInputs and records its events in
// the FuzzTrace. It does not call the interpreter; fuzzWith replays its
// trials that matter in the interpreter and stops on any difference
// (fuzz.executor-mismatch).
//
// The fragment: a program body of CFG blocks (sea.br, sea.cond_br with
// block arguments, cycles included), integer values only, sea.const, the
// integer ops of kPureOps (computed by evalPureOp, the definition of their
// semantics; a compiled executor would generate code for them), sea.icmp,
// sea.nondet outside loops, sea.assume, sea.assert, sea.halt. prepare()
// refuses everything else, with the reason.
//
//   sea-fuzz-ext <file.mlir> [--program=<name>] [--fuzz=<n>] [--seed=<n>]
//       [--max-steps=<n>] [--keep-going] [--fuzz-out=<dir>]
//       [--corpus=<file or dir>]... [--program-out=<file>]
//
// prints the report of sea-run --fuzz (printFuzzReport) with its
// fuzz.executor line, or `error: <why>` and exit 1. --program-out writes
// the program it fuzzed (with locations) once prepare() accepts it, so that
// `sea-run <that file> --input-file=<a finding>` reproduces each finding;
// it must not be inside --fuzz-out or a corpus directory, symbolic links
// resolved (FuzzGuidance.md, "Stability").
//
//===----------------------------------------------------------------------===//

#include "sea/Dialect/Sea/SeaDialect.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Dialect/Sea/Semantics.h"
#include "sea/Dialect/SeaImp/SeaImpDialect.h"
#include "sea/Interp/Fuzz.h"
#include "sea/Interp/FuzzExecutor.h"
#include "sea/Interp/ParseInput.h"
#include "sea/Support/Diag.h"
#include "sea/Support/Output.h"
#include "sea/Support/WriteFile.h"

#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/MLIRContext.h"
#include "mlir/IR/OperationSupport.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/raw_ostream.h"

#include <functional>
#include <string>
#include <vector>

using namespace mlir;
using llvm::APInt;
using llvm::StringRef;

namespace {

/// The compiled form of one op.
struct Inst {
  enum Kind { Pure, Cmp, Nondet, Assume, Assert, Br, CondBr, Halt };
  Kind kind = Pure;
  Operation *op = nullptr;
  /// the slot of the result (Pure, Cmp, Nondet)
  unsigned result = 0;
  /// the slots of the operands (Pure, Cmp; Assume, Assert, CondBr: the
  /// condition)
  llvm::SmallVector<unsigned, 3> args;
  /// Cmp: the comparison id; Assume: the gate id; Nondet: the site
  uint64_t id = 0;
  /// Cmp: the predicate, whether the flip distance is recorded (role
  /// Assume), the operands' width; Nondet: the value's width
  sea::ICmpPredicate pred = sea::ICmpPredicate::eq;
  bool flip = false;
  unsigned width = 0;
  /// Nondet: the static context of an unrolled copy (else empty)
  std::vector<int64_t> ctx;
  /// Br: one target; CondBr: true, then false
  struct Target {
    unsigned block = 0;                      // the map's block id
    unsigned edge = 0;                       // the map's edge id
    llvm::SmallVector<unsigned, 4> from, to; // operand slots -> argument slots
  };
  llvm::SmallVector<Target, 2> targets;
};

/// The integer ops of the fragment besides sea.const and sea.icmp.
bool isPureOp(Operation *op) {
  return isa<sea::AddOp, sea::SubOp, sea::MulOp, sea::UDivOp, sea::SDivOp,
             sea::URemOp, sea::SRemOp, sea::AndOp, sea::OrOp, sea::XorOp,
             sea::ShlOp, sea::LShrOp, sea::AShrOp, sea::SelectOp, sea::ZExtOp,
             sea::SExtOp, sea::TruncOp>(op);
}

class ExampleExecutor : public sea::FuzzExecutor {
public:
  /// Called when prepare() accepts the program, before any trial: the
  /// driver writes the program there. Its failure is prepare()'s.
  std::function<LogicalResult(std::string &)> onAccepted;

  StringRef name() const override { return "example"; }

  LogicalResult prepare(sea::ProgramOp program, const sea::FuzzMap &map,
                        const sea::FuzzSemantics &semantics,
                        std::string &error) override {
    // sea.func and sea.lemma bring calls, lemmas and trigger axioms, whose
    // step and status rules this executor does not implement
    // (FuzzGuidance.md, "Steps")
    for (Operation &top : program->getParentOp()->getRegion(0).front())
      if (!isa<sea::ProgramOp>(top)) {
        error = "module op " + top.getName().getStringRef().str() +
                ": only sea.program ops are supported";
        return failure();
      }
    // inputs: value sites outside loops (this executor tracks no
    // contexts, FuzzGuidance.md, "Contexts"), no memory
    for (const sea::FuzzMap::Site &s : map.sites) {
      std::string what = "site " + std::to_string(s.site.site);
      if (s.site.memory) {
        error = "memory " + what + ": memory is outside the fragment";
        return failure();
      }
      if (s.dynamicCtx) {
        error = what + " is in a loop: this executor tracks no contexts";
        return failure();
      }
    }
    for (const sea::FuzzMap::Gate &g : map.gates)
      if (g.axiom) {
        error = "an axiom instance: lemmas are outside the fragment";
        return failure();
      }
    // the addr0IsNull and memhavocNullNoop settings change no op of the
    // fragment: every setting is implemented
    maxSteps = semantics.maxSteps;

    slots.clear();
    blocks.assign(map.blocks.size(), {});
    for (unsigned b = 0; b < map.blocks.size(); ++b) {
      if (map.blocks[b].loop) {
        error = "sea.loop is outside the fragment";
        return failure();
      }
      // a slot for every value first: a use may come before its
      // definition in text order (dominance is not text order)
      for (BlockArgument a : map.blocks[b].block->getArguments())
        if (failed(slotOf(a, error)))
          return failure();
      for (Operation &op : *map.blocks[b].block)
        for (Value r : op.getResults())
          if (failed(slotOf(r, error)))
            return failure();
    }
    for (unsigned b = 0; b < map.blocks.size(); ++b)
      for (Operation &op : *map.blocks[b].block)
        if (failed(compile(op, b, map, error)))
          return failure();
    regs.assign(slots.size(), APInt());
    if (onAccepted)
      return onAccepted(error);
    return success();
  }

  sea::FuzzTrialEnd run(sea::FuzzInputs &inputs,
                        sea::FuzzTrace &trace) override {
    sea::FuzzTrialEnd end;
    auto stop = [&](sea::RunStatus status, const Inst &in) {
      end.status = status;
      end.at = in.op;
      return end;
    };
    llvm::SmallVector<APInt, 4> operands;
    trace.enter(0); // the entry edge, before the first op
    unsigned b = 0;
    while (true) {
      const Inst *jump = nullptr;
      for (const Inst &in : blocks[b]) {
        // the step rule: one step per op, checked before the op
        if (++end.steps > maxSteps)
          return stop(sea::RunStatus::StepLimit, in);
        switch (in.kind) {
        case Inst::Pure:
        case Inst::Cmp: {
          operands.clear();
          for (unsigned s : in.args)
            operands.push_back(regs[s]);
          if (in.kind == Inst::Cmp)
            trace.compare(in.id, bucket(in, operands[0], operands[1]));
          std::optional<APInt> v = sea::evalPureOp(in.op, operands);
          if (!v) {
            end.message = "evalPureOp gives no value";
            return stop(sea::RunStatus::Error, in);
          }
          regs[in.result] = *v;
          if (in.flip)
            trace.distance(in.id,
                           sea::fuzzFlipDistance(in.pred, operands[0],
                                                 operands[1], v->isOne()));
          break;
        }
        case Inst::Nondet: {
          FailureOr<APInt> v =
              inputs.value(in.id, in.ctx, in.width, end.message);
          if (failed(v))
            return stop(sea::RunStatus::Error, in);
          regs[in.result] = *v;
          break;
        }
        case Inst::Assume:
          if (regs[in.args[0]].isZero()) {
            end.gate = unsigned(in.id);
            return stop(sea::RunStatus::AssumeBlocked, in);
          }
          trace.passAssume(unsigned(in.id));
          break;
        case Inst::Assert:
          if (regs[in.args[0]].isZero())
            return stop(sea::RunStatus::AssertFailed, in);
          break;
        case Inst::Halt:
          return stop(sea::RunStatus::Halted, in);
        case Inst::Br:
        case Inst::CondBr:
          jump = &in; // the last op of the block
          break;
        }
      }
      // the terminator: pick the target, pass the block arguments (all
      // read before any is written: a back edge may swap them)
      const Inst::Target &t =
          jump->kind == Inst::CondBr && regs[jump->args[0]].isZero()
              ? jump->targets[1]
              : jump->targets[0];
      operands.clear();
      for (unsigned s : t.from)
        operands.push_back(regs[s]);
      for (unsigned i = 0; i < t.to.size(); ++i)
        regs[t.to[i]] = operands[i];
      trace.enter(t.edge);
      b = t.block;
    }
  }

private:
  /// The distance bucket of an evaluation: the 64-bit fast path when the
  /// operands fit.
  static unsigned bucket(const Inst &in, const APInt &a, const APInt &b) {
    if (in.width <= 64)
      return sea::fuzzCmpBucket64(in.pred, a.getZExtValue(), b.getZExtValue(),
                                  in.width);
    return sea::fuzzCmpBucket(in.pred, a, b);
  }

  LogicalResult slotOf(Value v, std::string &error) {
    if (!isa<IntegerType>(v.getType())) {
      std::string t;
      llvm::raw_string_ostream os(t);
      v.getType().print(os);
      error = "a value of type " + t + ": only integers are supported";
      return failure();
    }
    slots.try_emplace(v, slots.size());
    return success();
  }

  void target(Block *from, Block *to, OperandRange args,
              const sea::FuzzMap &map, Inst::Target &t) {
    t.block = *map.blockId(to);
    t.edge = *map.edgeId(*map.blockId(from), t.block);
    for (Value a : args)
      t.from.push_back(slots.lookup(a));
    for (BlockArgument a : to->getArguments())
      t.to.push_back(slots.lookup(a));
  }

  LogicalResult compile(Operation &op, unsigned b, const sea::FuzzMap &map,
                        std::string &error) {
    Inst in;
    in.op = &op;
    for (Value a : op.getOperands())
      in.args.push_back(slots.lookup(a)); // every value has its slot (prepare)
    if (op.getNumResults() == 1)
      in.result = slots.lookup(op.getResult(0));
    if (isa<sea::ConstOp>(op) || isPureOp(&op)) {
      in.kind = Inst::Pure;
    } else if (auto c = dyn_cast<sea::ICmpOp>(op)) {
      unsigned id = *map.cmpId(&op);
      in.kind = Inst::Cmp;
      in.id = id;
      in.pred = c.getPredicate();
      in.width = map.cmps[id].width;
      in.flip = map.cmps[id].role == sea::CmpRole::Assume;
    } else if (auto n = dyn_cast<sea::NondetOp>(op)) {
      in.kind = Inst::Nondet;
      in.id = n.getSite();
      in.width = n.getType().getIntOrFloatBitWidth();
      for (const sea::FuzzMap::Site &s : map.sites)
        if (s.site.op == &op)
          in.ctx = s.staticCtx;
    } else if (isa<sea::AssumeOp>(op)) {
      in.kind = Inst::Assume;
      in.id = *map.gateId(&op);
    } else if (isa<sea::AssertOp>(op)) {
      in.kind = Inst::Assert;
    } else if (isa<sea::HaltOp>(op)) {
      in.kind = Inst::Halt;
    } else if (auto br = dyn_cast<sea::BrOp>(op)) {
      in.kind = Inst::Br;
      in.targets.resize(1);
      target(op.getBlock(), br.getDest(), br.getDestOperands(), map,
             in.targets[0]);
    } else if (auto cbr = dyn_cast<sea::CondBrOp>(op)) {
      in.kind = Inst::CondBr;
      in.args.assign({slots.lookup(cbr.getCondition())});
      in.targets.resize(2);
      target(op.getBlock(), cbr.getTrueDest(), cbr.getTrueDestOperands(), map,
             in.targets[0]);
      target(op.getBlock(), cbr.getFalseDest(), cbr.getFalseDestOperands(), map,
             in.targets[1]);
    } else {
      error = "op " + op.getName().getStringRef().str() +
              " is outside the fragment";
      return failure();
    }
    blocks[b].push_back(std::move(in));
    return success();
  }

  uint64_t maxSteps = 0;
  /// per block id of the map, its instructions
  std::vector<std::vector<Inst>> blocks;
  llvm::DenseMap<Value, unsigned> slots;
  /// the values of one run
  std::vector<APInt> regs;
};

/// `path` with its symbolic links resolved: real_path of the longest
/// existing prefix, the rest appended (a file or directory not made yet).
std::string resolved(StringRef path) {
  llvm::SmallString<256> p(path), real;
  llvm::sys::fs::make_absolute(p);
  llvm::sys::path::remove_dots(p, true);
  if (!llvm::sys::fs::real_path(p, real))
    return std::string(real);
  StringRef parent = llvm::sys::path::parent_path(p);
  if (parent.empty() || parent == p)
    return std::string(p);
  llvm::SmallString<256> out(resolved(parent));
  llvm::sys::path::append(out, llvm::sys::path::filename(p));
  return std::string(out);
}

/// Whether `path` is `dir` or inside it, symbolic links resolved.
bool isInside(StringRef path, StringRef dir) {
  std::string p = resolved(path), d = resolved(dir);
  return p == d || StringRef(p).starts_with(d + "/");
}

} // namespace

int main(int argc, char **argv) {
  namespace cl = llvm::cl;
  cl::opt<std::string> file(cl::Positional, cl::desc("<file.mlir>"),
                            cl::Required);
  cl::opt<std::string> programName(
      "program", cl::desc("the program to fuzz (default: the first)"));
  cl::opt<uint64_t> trials("fuzz", cl::desc("trials"), cl::init(1000));
  cl::opt<uint64_t> seed("seed", cl::desc("the seed"), cl::init(0));
  cl::opt<uint64_t> maxSteps("max-steps", cl::desc("steps per trial"),
                             cl::init(1'000'000));
  cl::opt<bool> keepGoing("keep-going", cl::desc("go on after a failure"));
  cl::opt<std::string> outDir(
      "fuzz-out", cl::desc("a new or empty directory for failing and "
                           "new-coverage inputs"));
  cl::list<std::string> corpus("corpus", cl::desc("seed corpus files"));
  cl::opt<std::string> programOut(
      "program-out", cl::desc("write the fuzzed program here (outside "
                              "--fuzz-out and the corpus directories)"));
  cl::ParseCommandLineOptions(argc, argv, "an external fuzz executor\n");

  auto fail = [](const std::string &why) {
    llvm::outs().flush();
    llvm::errs() << "error: " << why << "\n";
    sea::diag::printSummary();
    return 1;
  };

  MLIRContext ctx;
  ctx.loadDialect<sea::SeaDialect, sea::imp::SeaImpDialect>();
  // positions under named locations, as sea-run reads (the at= fields)
  OwningOpRef<ModuleOp> module = sea::parseInputFile(file, &ctx);
  if (!module)
    return fail("cannot parse " + file);
  sea::ProgramOp program;
  for (sea::ProgramOp p : module->getOps<sea::ProgramOp>())
    if (programName.empty() || p.getSymName() == programName) {
      program = p;
      break;
    }
  if (!program)
    return fail("no program '" + programName + "'");

  // the options sea-run --fuzz has by default
  sea::FuzzOptions fo;
  fo.trials = trials;
  fo.seed = seed;
  fo.maxSteps = maxSteps;
  fo.keepGoing = keepGoing;
  fo.outDir = outDir;
  fo.cmpCoverage = true;
  fo.ranges = true;
  fo.rangeShare = 0.5;

  std::string error;
  std::vector<sea::CorpusEntryText> seeds;
  sea::SiteNames siteNames = sea::SiteNames::of(program);
  for (const std::string &c : corpus)
    if (failed(sea::readCorpus(c, seeds, error, {&siteNames})))
      return fail(error);

  // the program the trials run, written where no corpus reader looks,
  // once prepare() has accepted it
  ExampleExecutor executor;
  if (!programOut.empty()) {
    if (!outDir.empty() && isInside(programOut, outDir))
      return fail("--program-out is inside --fuzz-out");
    for (const std::string &c : corpus)
      if (llvm::sys::fs::is_directory(c) && isInside(programOut, c))
        return fail("--program-out is inside corpus directory " + c);
    executor.onAccepted = [&](std::string &why) {
      return sea::writeFileAtomic(
          programOut,
          [&](llvm::raw_ostream &os) {
            module->print(os, OpPrintingFlags().enableDebugInfo());
            return success();
          },
          why);
    };
  }

  FailureOr<sea::FuzzReport> report =
      sea::fuzzWith(program, executor, seeds, fo, error);
  if (failed(report))
    return fail(error);
  sea::out::Emitter out(llvm::outs(), sea::out::Format::Text);
  sea::printFuzzReport(out, *report, fo, seeds, /*gateLines=*/false);
  out.flush();
  sea::diag::printSummary();
  return 0;
}
