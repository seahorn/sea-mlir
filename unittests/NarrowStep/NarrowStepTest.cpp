// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- NarrowStepTest.cpp - --narrow-offsets as a step of a run -----------===//
//
// tools/sea-vc/NarrowOptions.h and NarrowStep.h:
//  check     the conditions refuse exactly the option sets they name, and
//            name the options
//  gate      the step runs iff it is asked for and the run has the premises;
//            not after an out-of-object fallback
//  counters  every read index is counted once: chosen, or by the reason
//            written here; a new step starts from zero
//  report    nothing when not asked, the status alone when off, no
//            assumption unless reads were narrowed
// Prints `failures: N`.
//
//===----------------------------------------------------------------------===//

// boost hash templates are only forward-declared by Expr.hh; define them here
// (a Release build does not export the instantiations from libSeaExpr).
#include "NarrowStep.h"
#include "sea/Expr/Expr.hh"
#include <boost/functional/hash.hpp>

#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/raw_ostream.h"

#include <string>

using namespace sea::vcrun;
using namespace expr;
namespace cl = llvm::cl;

static cl::OptionCategory category("seam: test");
static cl::opt<bool> withSeam("seam", cl::init(false));
static NarrowOptions options{category};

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

static void testCheck() {
  const unsigned before = failures;
  auto names = [](const std::optional<std::string> &violated,
                  std::initializer_list<llvm::StringRef> flags,
                  const std::string &at) {
    for (llvm::StringRef flag : flags)
      expect(violated && llvm::StringRef(*violated).contains(flag),
             "the violation does not name " + flag + ": " + at);
  };
  for (unsigned set = 0; set < 16; ++set) {
    const bool words = set & 8;
    options.offsets = set & 1;
    options.check = set & 2;
    withSeam = set & 4;
    const std::string at = "set " + std::to_string(set);
    auto byCheck = options.violatedByCheck();
    expect(byCheck.has_value() == (options.check && !options.offsets),
           "--narrow-check: " + at);
    if (byCheck)
      names(byCheck, {"--narrow-check", "--narrow-offsets"}, at);
    auto byOffsets = options.violatedByOffsets(withSeam, words);
    expect(byOffsets.has_value() == (options.offsets && (!withSeam || words)),
           "--narrow-offsets: " + at);
    if (byOffsets)
      names(byOffsets,
            {"--narrow-offsets", withSeam ? "--seam-words" : "--seam"}, at);
  }
  options.check = false;
  section("check", before);
}

static RunMode withPremises(bool premises) {
  RunMode mode;
  mode.premises = premises;
  return mode;
}

static void testGate() {
  const unsigned before = failures;
  for (bool offsets : {false, true})
    for (bool premises : {false, true}) {
      options.offsets = offsets;
      const NarrowStep step(options, withPremises(premises));
      const std::string at = "offsets=" + std::to_string(offsets) +
                             " premises=" + std::to_string(premises);
      expect(step.asked() == offsets, "asked: " + at);
      expect(step.on() == (offsets && premises), "on: " + at);
    }
  options.offsets = true;
  for (RetryReason why : {RetryReason::OutOfObject, RetryReason::StridePromise,
                          RetryReason::SatUnderPtrInt}) {
    RunMode first;
    first.stride = true;
    first.companion = CompanionMode::Assume;
    std::optional<RunMode> next = nextMode(first, why);
    expect(next.has_value(), "no run follows");
    if (next)
      expect(NarrowStep(options, *next).on() ==
                 (why != RetryReason::OutOfObject),
             "the run after a retry");
  }
  section("gate", before);
}

/// The printed form of what \p step reports and assumes.
static std::string printed(const NarrowStep &step,
                           NarrowStep::Lowered lowered) {
  sea::stats::Report r;
  step.report(r, lowered);
  sea::assume::Ledger ledger;
  step.assumes(ledger, lowered);
  ledger.report(r);
  std::string text;
  llvm::raw_string_ostream os(text);
  r.print(os, /*brunch=*/false);
  return text;
}

static void expectLine(const std::string &text, llvm::StringRef line) {
  expect(("\n" + text).find(("\n" + line + "\n").str()) != std::string::npos,
         "no line '" + line + "' in:\n" + text);
}

/// Objects and reads of a 16-bit address space.
struct Program {
  ExprFactory efac;
  BaseRegistry bases;
  RewriteStats stats;
  seam::Rules rules{efac, bases, stats, SeaMOptions()};
  AccessOrigins reads;

  Expr constant(const std::string &name) {
    return op::ptr::ptrConst(mkTerm<std::string>(name, efac), 16);
  }
  Expr object(const std::string &name, uint64_t base, uint64_t size) {
    Expr e = constant(name);
    bases.add(e, name, "heap", llvm::APInt(16, base), llvm::APInt(16, size), 4);
    return e;
  }
  /// A read at an index of its own, for \p addr.
  AccessOrigins::Entry &read(const Expr &addr) {
    Expr index = op::bv::bvConst(
        mkTerm<std::string>("i" + std::to_string(reads.byIndex.size()), efac),
        16);
    reads.add(index, addr);
    return reads.byIndex.at(index.get());
  }
};

static void testCounters() {
  const unsigned before = failures;
  options.offsets = true;
  Program p;
  Expr aligned = p.object("aligned", 0x1000, 0x100);
  Expr unaligned = p.object("unaligned", 0x2004, 0x100);
  Expr empty = p.object("empty", 0x3000, 0);
  Expr cond = op::bind::boolConst(mkTerm<std::string>("c", p.efac));
  p.read(aligned);
  p.read(unaligned);
  p.read(mk<ITE>(cond, unaligned, unaligned));
  p.read(empty);                             // size
  p.read(p.constant("unknown"));             // no-object
  p.read(mk<ITE>(cond, aligned, unaligned)); // no-object: two of them
  p.read(aligned).shadow = true;             // shadow
  p.read(aligned).notOwn = true;             // not-own
  {
    AccessOrigins::Entry &e = p.read(aligned); // shared, which is also notOwn
    e.shared = e.notOwn = true;
  }
  {
    AccessOrigins::Entry &e = p.read(aligned); // many, whatever else holds
    e.many = e.shadow = e.shared = e.notOwn = true;
  }
  // a second step over the same reads counts what the first did
  for (int run = 0; run < 2; ++run) {
    NarrowStep step(options, RunMode());
    ReadObjects objects(p.reads, p.bases, p.rules);
    step.build(objects);
    const Ackermannizer::Stats lowered;
    const std::string text = printed(step, &lowered);
    for (const char *line :
         {"vc.narrow: on", "vc.narrow-indices: 10", "vc.narrow-eligible: 3",
          "vc.narrow-base-aligned: 1", "vc.narrow-base-unaligned: 2",
          "vc.narrow-skip-not-own: 1", "vc.narrow-skip-shared-boundary: 1",
          "vc.narrow-skip-no-object: 2", "vc.narrow-skip-shadow: 1",
          "vc.narrow-skip-size: 1", "vc.narrow-skip-many: 1"})
      expectLine(text, line);
    expect(step.sites().size() == 3, "the chosen indices");
    for (const NarrowStep::Site &site : step.sites())
      expect(site.k == 8 && site.addrs.size() == 1, "an object of 2^8 units");
  }
  NarrowStep off(options, withPremises(false));
  ReadObjects objects(p.reads, p.bases, p.rules);
  off.build(objects);
  expect(off.sites().empty(), "an index chosen with the step off");
  section("counters", before);
}

static void testReport() {
  const unsigned before = failures;
  Ackermannizer::Stats lowered;
  lowered.narrowReads = 5;
  lowered.narrowPairs = 7;
  options.offsets = false;
  expect(printed(NarrowStep(options, RunMode()), &lowered).empty(),
         "a line, but not asked");
  options.offsets = true;
  expect(printed(NarrowStep(options, withPremises(false)), &lowered) ==
             "vc.narrow: off-no-premises\n",
         "without the premises");
  expect(printed(NarrowStep(options, RunMode()), nullptr) ==
             "vc.narrow: off-no-ackermann\n",
         "without the lowering");
  const std::string on = printed(NarrowStep(options, RunMode()), &lowered);
  expectLine(on, "vc.narrow-reads: 5");
  expectLine(on, "assume.a-inb: narrow-reads=5 narrow-pairs=7");
  section("report", before);
}

int main() {
  testCheck();
  testGate();
  testCounters();
  testReport();
  llvm::outs() << "failures: " << failures << "\n";
  return failures != 0;
}
