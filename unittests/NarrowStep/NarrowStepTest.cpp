// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- NarrowStepTest.cpp - --narrow-offsets and --ack-own as steps -------===//
//
// tools/sea-vc/NarrowStep.h and OwnStep.h, which share ReadObjects.h:
//  counters  every read index is counted once: chosen, or by the reason
//            written here; a new step starts from zero
//  own       the indices --ack-own takes, and what it reports
//  report    nothing when not asked, the status alone when off, no
//            assumption unless reads were narrowed
// Prints `failures: N`.
//
//===----------------------------------------------------------------------===//

// boost hash templates are only forward-declared by Expr.hh; define them here
// (a Release build does not export the instantiations from libSeaExpr).
#include "NarrowStep.h"
#include "OwnStep.h"
#include "sea/Expr/Expr.hh"
#include <boost/functional/hash.hpp>

#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/raw_ostream.h"

#include <string>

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

/// The printed form of what \p step reports and assumes.
static std::string printed(const NarrowStep &step, Lowered lowered) {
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
  /// Eleven reads, at least one for each way a step can judge it.
  void oneOfEach() {
    Expr aligned = object("aligned", 0x1000, 0x100);
    Expr unaligned = object("unaligned", 0x2004, 0x100);
    Expr empty = object("empty", 0x3000, 0);
    Expr cond = op::bind::boolConst(mkTerm<std::string>("c", efac));
    read(aligned);
    read(unaligned);
    read(mk<ITE>(cond, unaligned, unaligned));
    read(empty);                             // size
    read(constant("unknown"));               // no-object
    read(mk<ITE>(cond, aligned, unaligned)); // no-object: two of them
    read(aligned).shadow = true;             // shadow
    read(aligned).many = true;               // many
    read(aligned).notOwn = true;             // not-own
    {
      AccessOrigins::Entry &e = read(aligned); // shared, which is also notOwn
      e.shared = e.notOwn = true;
    }
    {
      AccessOrigins::Entry &e = read(aligned); // many, whatever else holds
      e.many = e.shadow = e.shared = e.notOwn = true;
    }
  }
};

static void testCounters() {
  const unsigned before = failures;
  Program p;
  p.oneOfEach();
  // a second step over the same reads counts what the first did
  for (int run = 0; run < 2; ++run) {
    NarrowStep step(Reason::On);
    ReadObjects objects(p.reads, p.bases, p.rules);
    step.build(objects);
    const Ackermannizer::Stats lowered;
    const std::string text = printed(step, &lowered);
    for (const char *line :
         {"vc.narrow: on", "vc.narrow-indices: 11", "vc.narrow-eligible: 3",
          "vc.narrow-base-aligned: 1", "vc.narrow-base-unaligned: 2",
          "vc.narrow-skip-not-own: 1", "vc.narrow-skip-shared-boundary: 1",
          "vc.narrow-skip-no-object: 2", "vc.narrow-skip-shadow: 1",
          "vc.narrow-skip-size: 1", "vc.narrow-skip-many: 2"})
      expectLine(text, line);
    expect(step.sites().size() == 3, "the chosen indices");
    for (const NarrowStep::Site &site : step.sites())
      expect(site.k == 8 && site.addrs.size() == 1, "an object of 2^8 units");
  }
  NarrowStep off(Reason::NoPremises);
  ReadObjects objects(p.reads, p.bases, p.rules);
  off.build(objects);
  expect(off.sites().empty(), "an index chosen with the step off");
  section("counters", before);
}

/// --ack-own takes every index in one known object, also those of selects the
/// boundary made (not own, or shared).
static void testOwn() {
  const unsigned before = failures;
  Program p;
  p.oneOfEach();
  auto printedOwn = [&](Reason planned, Lowered lowered) {
    OwnStep step(planned);
    ReadObjects objects(p.reads, p.bases, p.rules);
    step.build(objects);
    sea::stats::Report r;
    step.report(r, lowered);
    std::string text;
    llvm::raw_string_ostream os(text);
    r.print(os, /*brunch=*/false);
    return text;
  };
  const Ackermannizer::Stats lowered;
  expect(printedOwn(Reason::On, &lowered) ==
             "vc.ack-own: on\nvc.ack-own-indices: 5\n"
             "vc.ack-own-boundary-indices: 2\n",
         "the indices in one known object");
  expect(printedOwn(Reason::On, nullptr) == "vc.ack-own: off-no-ackermann\n",
         "without the lowering");
  expect(printedOwn(Reason::NoPremises, &lowered) ==
             "vc.ack-own: off-no-premises\n",
         "without the premises");
  expect(printedOwn(Reason::NotAsked, &lowered).empty(),
         "a line, but not asked");
  section("own", before);
}

static void testReport() {
  const unsigned before = failures;
  Ackermannizer::Stats lowered;
  lowered.narrowReads = 5;
  lowered.narrowPairs = 7;
  expect(printed(NarrowStep(Reason::NotAsked), &lowered).empty(),
         "a line, but not asked");
  expect(printed(NarrowStep(Reason::NoPremises), &lowered) ==
             "vc.narrow: off-no-premises\n",
         "without the premises");
  expect(printed(NarrowStep(Reason::On), nullptr) ==
             "vc.narrow: off-no-ackermann\n",
         "without the lowering");
  const std::string on = printed(NarrowStep(Reason::On), &lowered);
  expectLine(on, "vc.narrow-reads: 5");
  expectLine(on, "assume.a-inb: narrow-reads=5 narrow-pairs=7");
  section("report", before);
}

int main() {
  testCounters();
  testOwn();
  testReport();
  llvm::outs() << "failures: " << failures << "\n";
  return failures != 0;
}
