// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- AckOptionsTest.cpp - sea-vc's Ackermann options --------------------===//
//
// tools/sea-vc/OptionRules.h, over the options of AckOptions.h and
// NarrowOptions.h:
//  rules    for every combination of what the rules read, the violated rules
//           are those written here, in the order of the reports
//  reports  the error of each rule, and the place sea-vc reports it at
// and AckPlan.h:
//  plan     the reason of each feature, for every combination of the features
//           given and of the run, lowered or not, and what follows from it
//  retry    the plan of the run after each retry
// Prints `failures: N`.
//
//===----------------------------------------------------------------------===//

// boost hash templates are only forward-declared by Expr.hh; define them here
// (a Release build does not export the instantiations from libSeaExpr).
#include "AckPlan.h"
#include "OptionRules.h"
#include "sea/Expr/Expr.hh"
#include <boost/functional/hash.hpp>

#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/raw_ostream.h"

#include <set>
#include <type_traits>

using namespace sea::vcrun;
namespace cl = llvm::cl;
using Place = OptionRule::Place;

static cl::OptionCategory category("ackermann: test");
static cl::opt<bool> seam("seam", cl::init(false));
static AckOptions ack{category};
static NarrowOptions narrow{category};

// only an OptionCheck makes one
static_assert(!std::is_constructible_v<Checked<AckOptions>, AckOptions &>);
static_assert(!std::is_default_constructible_v<Checked<AckOptions>>);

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
  for (cl::Option *o : std::initializer_list<cl::Option *>{
           &seam, &ack.own, &ack.arm, &ack.cellsPlan, &ack.relax,
           &ack.relaxRounds, &ack.relaxMode, &ack.relaxSmt2, &ack.stride,
           &narrow.offsets, &narrow.check})
    o->reset();
  return {ack, narrow, seam};
}

static std::string names(const OptionCheck &check) {
  std::vector<llvm::StringRef> list;
  for (const OptionCheck::Violation &v : check.violations())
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
      GivenOptions given = nothing();
      given.seamWords = words;
      given.noSolve = noSolve;
      given.reach = reach;
      given.yicesOneShot = oneShot;
      given.split = split;
      seam = withSeam;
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

static void testReports() {
  const unsigned before = failures;
  struct Case {
    Place place;
    const char *name, *error;
    void (*violate)(GivenOptions &);
  };
  const Case cases[] = {
      {Place::Seam, "narrow-check-needs-offsets",
       "--narrow-check needs --narrow-offsets",
       [](GivenOptions &) { narrow.check = true; }},
      {Place::Seam, "own-needs-seam",
       "--ack-own needs --seam (it rests on A-INB and A-OWN of the accesses "
       "SeaM records)",
       [](GivenOptions &) { ack.own = true; }},
      {Place::Seam, "arm-needs-seam",
       "--ack-arm needs --seam (its maps are those of the accesses SeaM "
       "records)",
       [](GivenOptions &) { ack.arm = true; }},
      {Place::Seam, "cells-plan-needs-seam",
       "--ack-cells-plan needs --seam (its objects are those of the accesses "
       "SeaM records)",
       [](GivenOptions &) { ack.cellsPlan = true; }},
      {Place::Seam, "relax-selector",
       "--ack-relax: unknown selector 'x' (implemented: all)",
       [](GivenOptions &) { give(ack.relax, "x"); }},
      {Place::Seam, "relax-solves",
       "--ack-relax solves the query in rounds: not with --smt2, --terms, "
       "--vcgen-only or --reach (--ack-relax-smt2 writes the last round's "
       "query)",
       [](GivenOptions &g) {
         give(ack.relax, "all");
         g.reach = true;
       }},
      {Place::Seam, "relax-incremental-one-shot",
       "--ack-relax-mode=incremental asserts after a check: not with "
       "--yices-config mode=one-shot",
       [](GivenOptions &g) {
         give(ack.relax, "all");
         give(ack.relaxMode, "incremental");
         g.yicesOneShot = true;
       }},
      {Place::Seam, "relax-parameters",
       "--ack-relax-rounds, --ack-relax-mode and --ack-relax-smt2 need "
       "--ack-relax",
       [](GivenOptions &) { give(ack.relaxRounds, "1"); }},
      {Place::AfterZ3Logic, "narrow-needs-seam",
       "--narrow-offsets needs --seam (it rests on A-INB of the accesses "
       "SeaM records)",
       [](GivenOptions &) { narrow.offsets = true; }},
      {Place::AfterZ3Logic, "narrow-seam-words",
       "--narrow-offsets does not support --seam-words (the words boundary "
       "records no read addresses)",
       [](GivenOptions &g) {
         narrow.offsets = seam = true;
         g.seamWords = true;
       }},
      {Place::AfterSplit, "relax-split",
       "--ack-relax: not with --split, --split-leaves, --split-auto or "
       "--split-candidates",
       [](GivenOptions &g) {
         give(ack.relax, "all");
         g.split = true;
       }},
  };
  std::set<std::string> covered;
  for (const Case &c : cases) {
    GivenOptions given = nothing();
    c.violate(given);
    const OptionCheck check(given);
    expectEqual(names(check), c.name, "violated");
    covered.insert(c.name);
    for (Place place : {Place::Seam, Place::AfterZ3Logic, Place::AfterSplit}) {
      const std::string *error = check.firstAt(place);
      expectEqual(error ? *error : "", place == c.place ? c.error : "",
                  llvm::Twine(c.name) + " at place " + llvm::Twine(int(place)));
    }
  }
  for (const OptionRule &rule : optionRules)
    expect(covered.count(rule.name), "no case for " + llvm::Twine(rule.name));
  section("reports", before);
}

/// The features with a reason: --ack-own, --ack-arm, --ack-cells-plan,
/// --narrow-offsets, --ack-stride, --ack-relax.
enum { Own, Arm, Cells, Narrow, Stride, Relax, Features };

/// The plan of a run in \p mode with the features of the bits \p set given.
static AckPlan planOf(unsigned set, bool seamWords, const RunMode &mode) {
  GivenOptions given = nothing();
  seam = true;
  ack.own = bool(set >> Own & 1);
  ack.arm = bool(set >> Arm & 1);
  ack.cellsPlan = bool(set >> Cells & 1);
  narrow.offsets = bool(set >> Narrow & 1);
  ack.stride = bool(set >> Stride & 1);
  if (set >> Relax & 1)
    give(ack.relax, "all");
  given.seamWords = seamWords;
  const OptionCheck check(given);
  return AckPlan(check.ack(), check.narrow(), seamWords, mode);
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
      {true, true, true, {on_, words, words, nullptr, on_, on_}},
      {true, true, false, {on_, words, words, nullptr, fallback, on_}},
      {true, false, true, {premises, words, words, nullptr, on_, on_}},
      {true, false, false, {premises, words, words, nullptr, fallback, on_}},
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
                 (c.premises &&
                  ((set >> Own & 1) || ((set >> Arm & 1) && !c.seamWords))),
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

int main() {
  testRules();
  testReports();
  testPlan();
  testRetry();
  llvm::outs() << "failures: " << failures << "\n";
  return failures != 0;
}
