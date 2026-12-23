// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- AckOptionsTest.cpp - sea-vc's Ackermann options --------------------===//
//
// tools/sea-vc/AckRules.h (the other rules: OptionRulesTest.cpp):
//  rules    for every combination of what its rules read, the violated ones
//           are those written here, in the order of the reports
// and AckPlan.h:
//  plan     the reason of each feature, for every combination of the features
//           given and of the run, lowered or not, and what follows from it
//  retry    the plan of the run after each retry
// Prints `failures: N`. With the argument `unchecked`: uses the options of a
// command line that violates a rule, which aborts.
//
//===----------------------------------------------------------------------===//

// boost hash templates are only forward-declared by Expr.hh; define them here
// (a Release build does not export the instantiations from libSeaExpr).
#include "../Common/VcOptions.h"
#include "AckPlan.h"
#include "OptionRules.h"
#include "sea/Expr/Expr.hh"
#include <boost/functional/hash.hpp>

#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/raw_ostream.h"

#include <set>
#include <type_traits>
#include <vector>

using namespace sea::vcrun;
namespace cl = llvm::cl;

static VcOptions options;
static AckOptions &ack = options.ack;
static NarrowOptions &narrow = options.narrow;

// only an OptionCheck makes one
static_assert(!std::is_constructible_v<Checked<AckOptions>, AckOptions &>);
static_assert(!std::is_default_constructible_v<Checked<AckOptions>>);
// a flag that is left out does not compile
static_assert(!std::is_default_constructible_v<Given>);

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

static void expectEqual(llvm::StringRef got, llvm::StringRef expected,
                        const llvm::Twine &at) {
  expect(got == expected, at + ": '" + got + "', expected '" + expected + "'");
}

/// Gives \p option as the command line does (it counts as given).
static void give(cl::Option &option, llvm::StringRef value) {
  if (option.addOccurrence(1, option.ArgStr, value))
    llvm::report_fatal_error("an option refuses its test value");
}

/// What the rules read, with nothing given.
static GivenOptions nothing() {
  cl::ResetAllOptionOccurrences();
  return options.given();
}

/// The violated rules of the Ackermann and narrowing options.
static std::string names(const OptionCheck &check) {
  std::vector<llvm::StringRef> list;
  for (const OptionCheck::Violation &v : check.violations())
    if (llvm::any_of(ackRules,
                     [&](const OptionRule &r) { return &r == v.rule; }))
      list.push_back(v.rule->name);
  return llvm::join(list, " ");
}

static void testRules() {
  const unsigned before = failures;
  enum { NoRelax, All, Unknown }; // --ack-relax
  for (unsigned set = 0; set < 1u << 14; ++set)
    for (int relax : {NoRelax, All, Unknown}) {
      auto bit = [&](unsigned i) { return bool(set >> i & 1); };
      const bool withSeam = bit(0), words = bit(1), noSolve = bit(2),
                 reach = bit(3), oneShot = bit(4), split = bit(5), own = bit(6),
                 arm = bit(7), cells = bit(8), offsets = bit(9),
                 narrowCheck = bit(10), rounds = bit(11), smt2 = bit(12),
                 incremental = bit(13);
      const GivenOptions given = nothing();
      if (words)
        give(options.seam.words, "all");
      options.smt2.vcgenOnly = noSolve;
      if (reach)
        give(options.reach.reach, "checks");
      if (oneShot) {
        give(options.solve.backend, "yices");
        give(options.solve.yicesConfig, "mode=one-shot");
      }
      options.split.pick = split;
      options.seam.seam = withSeam;
      ack.own = own;
      ack.arm = arm;
      ack.cellsPlan = cells;
      narrow.offsets = offsets;
      narrow.check = narrowCheck;
      if (relax != NoRelax)
        give(ack.relax, relax == All ? "all" : "some");
      if (rounds)
        give(ack.relaxRounds, "50"); // the default, but given
      if (smt2)
        give(ack.relaxSmt2, "file");
      if (incremental)
        give(ack.relaxMode, "incremental");

      std::string expected;
      auto rule = [&](bool violated, const char *name) {
        if (violated)
          expected += (expected.empty() ? "" : " ") + std::string(name);
      };
      rule(narrowCheck && !offsets, "narrow-check-needs-offsets");
      rule(own && !withSeam, "own-needs-seam");
      rule(arm && !withSeam, "arm-needs-seam");
      rule(cells && !withSeam, "cells-plan-needs-seam");
      rule(relax == Unknown, "relax-selector");
      rule(relax && (noSolve || reach), "relax-solves");
      rule(relax && incremental && oneShot, "relax-incremental-one-shot");
      rule(!relax && (rounds || smt2 || incremental), "relax-parameters");
      rule(offsets && !withSeam, "narrow-needs-seam");
      rule(offsets && words, "narrow-seam-words");
      rule(relax && split, "relax-split");
      expectEqual(names(OptionCheck(given)), expected,
                  "set " + llvm::Twine(set) + " relax " + llvm::Twine(relax));
      if (failures > before + 10)
        return section("rules", before);
    }
  // given with its default value, the mode is a parameter too
  const GivenOptions given = nothing();
  give(ack.relaxMode, "fresh");
  expectEqual(names(OptionCheck(given)), "relax-parameters", "fresh");
  // an empty selector is given, and unknown
  (void)nothing();
  give(ack.relax, "");
  expectEqual(names(OptionCheck(given)), "relax-selector", "empty selector");
  section("rules", before);
}

/// The features with a reason: --ack-own, --ack-arm, --ack-cells-plan,
/// --narrow-offsets, --ack-stride, --ack-relax.
enum { Own, Arm, Cells, Narrow, Stride, Relax, Features };

/// The plan of a run in \p mode with the features of the bits \p set given.
static AckPlan planOf(unsigned set, bool seamWords, const RunMode &mode) {
  const GivenOptions given = nothing();
  options.seam.seam = true;
  ack.own = bool(set >> Own & 1);
  ack.arm = bool(set >> Arm & 1);
  ack.cellsPlan = bool(set >> Cells & 1);
  narrow.offsets = bool(set >> Narrow & 1);
  ack.stride = bool(set >> Stride & 1);
  if (set >> Relax & 1)
    give(ack.relax, "all");
  if (seamWords)
    give(options.seam.words, "all");
  const OptionCheck check(given);
  return AckPlan(check, mode);
}

static Reason reasonOf(const AckPlan &p, unsigned feature) {
  const Reason all[] = {p.own, p.arm, p.cells, p.narrow, p.stride, p.relax};
  return all[feature];
}

static void testPlan() {
  const unsigned before = failures;
  // the mode of the run, and the status of each feature when it is given,
  // for a query that is lowered
  struct Case {
    bool seamWords, premises, stride;
    const char *status[Features];
  };
  const char *const on_ = "on", *const words = "off-seam-words",
                    *const premises = "off-no-premises",
                    *const exact = "exact-only", *const fallback = "fallback";
  const Case cases[] = {
      // own, arm, cells, narrow, stride, relax
      {false, true, true, {on_, on_, on_, on_, on_, on_}},
      {false, true, false, {on_, on_, on_, on_, fallback, on_}},
      {false, false, true, {premises, exact, premises, premises, on_, on_}},
      {false,
       false,
       false,
       {premises, exact, premises, premises, fallback, on_}},
      // --narrow-offsets is refused with --seam-words
      {true, true, true, {words, words, words, nullptr, on_, on_}},
      {true, true, false, {words, words, words, nullptr, fallback, on_}},
      {true, false, true, {words, words, words, nullptr, on_, on_}},
      {true, false, false, {words, words, words, nullptr, fallback, on_}},
  };
  const expr::Ackermannizer::Stats counters;
  std::set<Reason> reached;
  for (const Case &c : cases)
    for (unsigned set = 0; set < 1u << Features; ++set) {
      if (c.seamWords && (set >> Narrow & 1))
        continue;
      RunMode mode;
      mode.premises = c.premises;
      mode.stride = c.stride;
      const AckPlan plan = planOf(set, c.seamWords, mode);
      const std::string at = "case " + std::to_string(&c - cases) + " set " +
                             std::to_string(set) + " feature ";
      bool addresses = false;
      for (unsigned f = 0; f < Features; ++f) {
        const bool given = set >> f & 1;
        const llvm::StringRef status = given ? c.status[f] : "";
        const bool runs = status == "on" || status == "exact-only";
        const Reason planned = reasonOf(plan, f);
        const std::string feature = at + std::to_string(f);
        expect(asked(planned) == given, "asked: " + feature);
        expect(on(planned) == runs, "on: " + feature);
        expectEqual(text(settled(planned, &counters)), status, feature);
        expectEqual(text(settled(planned, nullptr)),
                    runs ? "off-no-ackermann" : status, feature + " unlowered");
        expect(ran(planned, &counters) == runs, "ran: " + feature);
        expect(!ran(planned, nullptr), "ran unlowered: " + feature);
        reached.insert(settled(planned, &counters));
        reached.insert(settled(planned, nullptr));
        addresses |= runs && f != Relax;
      }
      expect(plan.tracksOwnReads() == ((set & ~(1u << Relax)) != 0),
             "tracksOwnReads: " + at);
      expect(plan.recordsAddresses() == addresses, "recordsAddresses: " + at);
      expect(plan.dropsOnOwnership() ==
                 (c.premises && !c.seamWords &&
                  ((set >> Own & 1) || (set >> Arm & 1))),
             "dropsOnOwnership: " + at);
    }
  expect(reached.size() == 7, "a reason no case reaches");
  section("plan", before);
}

/// Each retry gives up what its reason names, and nothing else.
static void testRetry() {
  const unsigned before = failures;
  RunMode first;
  first.stride = true;
  first.companion = CompanionMode::Assume;
  for (RetryReason why : {RetryReason::OutOfObject, RetryReason::StridePromise,
                          RetryReason::SatUnderPtrInt}) {
    std::optional<RunMode> next = nextMode(first, why);
    if (!next) {
      expect(false, "no run follows");
      continue;
    }
    const AckPlan plan = planOf((1u << Features) - 1, false, *next);
    const bool premises = why != RetryReason::OutOfObject;
    const Reason whole = premises ? Reason::On : Reason::NoPremises;
    expect(plan.own == whole && plan.cells == whole && plan.narrow == whole,
           "what rests on A-INB");
    expect(plan.arm == (premises ? Reason::On : Reason::ExactOnly), "ARM");
    expect(plan.stride == (why == RetryReason::StridePromise
                               ? Reason::StrideRetry
                               : Reason::On),
           "the stride rule");
    expect(plan.relax == Reason::On, "--ack-relax");
  }
  section("retry", before);
}

int main(int argc, char **argv) {
  if (argc > 1 && llvm::StringRef(argv[1]) == "unchecked") {
    const GivenOptions given = nothing();
    ack.own = true; // without --seam
    (void)OptionCheck(given).ack();
    return 0;
  }
  testRules();
  testPlan();
  testRetry();
  llvm::outs() << "failures: " << failures << "\n";
  return failures != 0;
}
