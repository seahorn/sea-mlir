// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- AckOptionsTest.cpp - sea-vc's Ackermann options --------------------===//
//
// tools/sea-vc/AckOptions.h: the check of --ack-arm refuses exactly the
// option sets without --seam and names both options; the gate has the reason
// written here for every combination of its inputs, and what it lets run
// follows from the reason. Prints `failures: N`.
//
//===----------------------------------------------------------------------===//

#include "AckOptions.h"

#include "llvm/Support/raw_ostream.h"

#include <set>

using namespace sea::vcrun;
namespace cl = llvm::cl;

static cl::OptionCategory category("ackermann: test");
static cl::opt<bool> seam("seam", cl::init(false));
static AckOptions options{category};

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
  for (bool arm : {false, true})
    for (bool withSeam : {false, true}) {
      options.arm = arm;
      seam = withSeam;
      std::optional<std::string> violated = options.check(seam);
      const std::string set =
          "arm=" + std::to_string(arm) + " seam=" + std::to_string(withSeam);
      expect(violated.has_value() == (arm && !withSeam), "check: " + set);
      if (violated)
        for (llvm::StringRef flag : {"--ack-arm", "--seam"})
          expect(llvm::StringRef(*violated).contains(flag),
                 llvm::Twine("the violation does not name ") + flag);
    }
  section("check", before);
}

static void testGate() {
  using Reason = ArmGate::Reason;
  const unsigned before = failures;
  struct Case {
    bool arm, seamWords, premises;
    Reason reason;
    bool on, premiseClasses;
    llvm::StringRef status;
  };
  const Case cases[] = {
      {false, false, false, Reason::NotAsked, false, false, ""},
      {false, false, true, Reason::NotAsked, false, false, ""},
      {false, true, false, Reason::NotAsked, false, false, ""},
      {false, true, true, Reason::NotAsked, false, false, ""},
      {true, true, false, Reason::SeamWords, false, false, "off-seam-words"},
      {true, true, true, Reason::SeamWords, false, false, "off-seam-words"},
      {true, false, false, Reason::NoPremises, true, false, "exact-only"},
      {true, false, true, Reason::On, true, true, "on"},
  };
  std::set<Reason> reached;
  for (const Case &c : cases) {
    options.arm = c.arm;
    RunMode mode;
    mode.premises = c.premises;
    const ArmGate gate(options, c.seamWords, mode);
    reached.insert(gate.reason());
    const std::string at = "case " + std::to_string(&c - cases);
    expect(gate.reason() == c.reason, "reason: " + at);
    expect(gate.asked() == c.arm, "asked: " + at);
    expect(gate.on() == c.on, "on: " + at);
    expect(gate.premiseClasses() == c.premiseClasses, "classes: " + at);
    expect(gate.status() == c.status, "status: " + at);
  }
  expect(reached.size() == 4, "a reason no case reaches");
  section("gate", before);
}

/// The retry without the premises makes a new gate: ARM keeps the exact class.
static void testRetry() {
  const unsigned before = failures;
  options.arm = true;
  std::optional<RunMode> next = nextMode(RunMode(), RetryReason::OutOfObject);
  expect(next && ArmGate(options, false, *next).reason() ==
                     ArmGate::Reason::NoPremises,
         "the run after an out-of-object fallback");
  section("retry", before);
}

int main() {
  testCheck();
  testGate();
  testRetry();
  llvm::outs() << "failures: " << failures << "\n";
  return failures != 0;
}
