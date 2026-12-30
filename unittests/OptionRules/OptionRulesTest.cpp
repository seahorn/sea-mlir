// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- OptionRulesTest.cpp - the rules between sea-vc's options -----------===//
//
// tools/sea-vc/OptionRules.h, on command lines:
//  names  every rule has a name of its own
//  rules  each rule has a command line that violates it and no other rule,
//         whose error names the line's first option, and one, with the
//         mistake fixed, that violates none, and none either without the
//         options that write files, as a replay runs it
//  alternatives  the same for each option and value a rule lists
//  dependents  an option that acts only with another one is refused without
//         it, and is not at a value that turns it off
//  children  the options a job passes to its children (partArguments,
//         jobArguments) keep the rules when the job's do, on the lines above
//  lists  a command line gets every error: of several rules in the order of
//         the tables, of one rule for each value or option at fault
//  lines  an option's line of a config file (OptionTokens.h) is read back as
//         the option, whatever its value; a value without a form has no line
// Prints `failures: N`.
//
//===----------------------------------------------------------------------===//

// boost hash templates are only forward-declared by Expr.hh; define them here
// (a Release build does not export the instantiations from libSeaExpr).
#include "OptionRules.h"
#include "../Common/VcOptions.h"
#include "CheckInbJob.h"
#include "CutCheck.h"
#include "OptionFiles.h"
#include "OptionTokens.h"
#include "sea/Expr/Expr.hh"
#include <boost/functional/hash.hpp>

#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/Allocator.h"
#include "llvm/Support/StringSaver.h"
#include "llvm/Support/raw_ostream.h"

#include <set>
#include <string>
#include <vector>

using namespace sea::vcrun;
namespace cl = llvm::cl;

static VcOptions options;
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

/// The check of the command line \p line (options separated by blanks).
static OptionCheck check(llvm::StringRef line) {
  cl::ResetAllOptionOccurrences();
  llvm::SmallVector<llvm::StringRef> words;
  line.split(words, ' ', -1, /*KeepEmpty=*/false);
  std::vector<std::string> args{"sea-vc"};
  for (llvm::StringRef w : words)
    args.push_back(w.str());
  std::vector<const char *> argv;
  for (const std::string &a : args)
    argv.push_back(a.c_str());
  std::string error;
  llvm::raw_string_ostream os(error);
  expect(cl::ParseCommandLineOptions(argv.size(), argv.data(), "", &os),
         "'" + line + "' does not parse: " + error);
  return OptionCheck(options.given());
}

static std::string names(const OptionCheck &check) {
  std::vector<llvm::StringRef> list;
  for (const OptionCheck::Violation &v : check.violations())
    list.push_back(v.rule->name);
  return llvm::join(list, " ");
}

/// \p word is in \p error, and not only as a part of a longer option's name.
static bool namesWord(llvm::StringRef error, llvm::StringRef word) {
  auto inName = [](char c) { return llvm::isAlnum(c) || c == '-'; };
  for (size_t at = error.find(word); at != llvm::StringRef::npos;
       at = error.find(word, at + 1)) {
    const size_t end = at + word.size();
    if ((at == 0 || !inName(error[at - 1])) &&
        (end == error.size() || !inName(error[end])))
      return true;
  }
  return false;
}

static void testNames() {
  const unsigned before = failures;
  std::set<llvm::StringRef> seen;
  for (llvm::ArrayRef<OptionRule> group : ruleGroups)
    for (const OptionRule &rule : group)
      expect(seen.insert(rule.name).second,
             "two rules " + llvm::Twine(rule.name));
  section("names", before);
}

struct Case {
  const char *rule;
  const char *bad;   ///< violates the rule and no other
  const char *fixed; ///< violates none
};

#define INB "--check-inb --lower --seam --ackermannize=off "
#define PARTS "--split-asserts --lower "
#define CUTS "--unroll-check-cuts --unroll=3 --lower "

static const Case cases[] = {
    {"output-file-stdout-jsonl", "--place-out=- --lower --format=jsonl",
     "--place-out=- --lower --format=text"},
    {"config-in-config", "--config=x", ""},
    {"show-config-value", "--show-config=x", "--show-config=all"},
    {"config-out-file", "--config-out=-", "--config-out=f"},
    {"yices-key-value", "--yices-config=mode", "--yices-config=mode=one-shot"},
    {"z3-key-value", "--z3-param=x", "--z3-param=x=1"},
    {"z3-aig-max-memory-twice",
     "--z3-aig-max-memory=5 --z3-param=tactic.QFBV.aig.max-memory=6",
     "--z3-aig-max-memory=5"},
    {"smt2-dialect-solver", "--smt2-dialect=z3 --smt2 --solver=yices",
     "--smt2-dialect=z3 --smt2 --solver=arena"},
    {"vcgen-only-query", "--vcgen-only --smt2", "--vcgen-only"},
    {"smt2-terms", "--smt2 --terms", "--smt2 --terms=false"},
    {"z3-logic-solver", "--z3-logic=QF_BV --solver=yices", "--z3-logic=QF_BV"},
    {"z3-logic-name", "--z3-logic=NONE", "--z3-logic=QF_ABV"},
    {"arena-options-solver", "--arena-effort=fast",
     "--arena-effort=fast --solver=arena"},
    {"arena-effort-value", "--arena-effort=x --solver=arena",
     "--arena-effort=full --solver=arena"},
    {"mem-limit-plant", "--mem-limit-plant=1",
     "--mem-limit-plant=1 --mem-limit=1"},
    {"mem-limit-plant-phase", "--mem-limit-plant-phase=x",
     "--mem-limit-plant-phase=x --mem-limit=1"},
    {"mem-limit-plant-hit-fault", "--mem-limit-plant-hit-fault --mem-limit=1",
     "--mem-limit-plant-hit-fault --mem-limit=1 --mem-limit-plant-yices "
     "--mem-limit-plant=1"},
    {"mem-trace-interval-value", "--mem-trace-interval=-1",
     "--mem-trace-interval=0"},
    {"mem-watch-step-value", "--mem-watch-step=0", "--mem-watch-step=1"},
    {"ite-stats-split", "--ite-stats --split=x", "--ite-stats"},
    {"ite-stats-max", "--ite-stats-max=1", "--ite-stats-max=1 --ite-stats"},
    {"arena-policy-value", "--x-arena-policy=x --x-arena-compare",
     "--x-arena-policy=dag --x-arena-compare"},
    {"arena-ties-value",
     "--x-arena-ties=x --x-arena-policy=dag --x-arena-compare",
     "--x-arena-ties=id --x-arena-policy=dag --x-arena-compare"},
    {"arena-defer-value", "--x-arena-defer=3 --x-arena-compare",
     "--x-arena-defer=2 --x-arena-compare"},
    {"arena-dumps-value", "--x-arena-dumps=x --x-arena-log=f --x-arena-compare",
     "--x-arena-dumps=smt2 --x-arena-log=f --x-arena-compare"},
    {"arena-log-input-ref-terms",
     "--x-arena-log-input-ref --x-arena-dumps=smt2 --x-arena-log=f "
     "--x-arena-compare",
     "--x-arena-log-input-ref --x-arena-log=f --x-arena-compare"},
    {"arena-dumps-log", "--x-arena-dumps=terms --x-arena-compare",
     "--x-arena-dumps=terms --x-arena-log=f --x-arena-compare"},
    {"arena-log-compare", "--x-arena-log=f",
     "--x-arena-log=f --x-arena-compare"},
    {"arena-policy-compare", "--x-arena-policy=port",
     "--x-arena-policy=port --x-arena-compare"},
    {"arena-tuning-compare", "--x-arena-no-lookahead",
     "--x-arena-no-lookahead --x-arena-compare"},
    {"lower-disable-pass", "--lower-disable=x --lower",
     "--lower-disable=sccp,cse,canonicalize,assume-fold,prune-edges,normalize-"
     "bool --lower"},
    {"lower-disable-needs-lower", "--lower-disable=cse",
     "--lower-disable=cse --lower"},
    {"range-fold-needs-lower", "--range-fold=on", "--range-fold=on --lower"},
    {"expand-memmove-needs-lower", "--expand-memmove=1",
     "--expand-memmove=1 --lower"},
    {"box-all-expand-needs-lower", "--box-all-expand=1",
     "--box-all-expand=1 --lower"},
    {"merge-witnesses-needs-lower", "--merge-witnesses",
     "--merge-witnesses --lower"},
    {"box-all-expand-limit", "--box-all-expand=1025 --lower",
     "--box-all-expand=1024 --lower"},
    {"expand-memmove-limit", "--expand-memmove=1025 --lower",
     "--expand-memmove=1024 --lower"},
    {"place-files-needs-lower", "--place-in=f", "--place-in=f --lower"},
    {"symbolic-size-value", "--symbolic-size=x --lower",
     "--symbolic-size=refuse --lower"},
    {"symbolic-size-needs-lower", "--max-symbolic-size=1",
     "--max-symbolic-size=1 --lower"},
    {"place-slots-value", "--place-slots=x --lower",
     "--place-slots=none --lower"},
    {"place-slots-needs-lower", "--place-slots=none",
     "--place-slots=none --lower"},
    {"place-redzone-needs-lower", "--place-redzone=1",
     "--place-redzone=1 --lower"},
    {"place-redzone-value", "--place-redzone=0 --lower",
     "--place-redzone=1 --lower"},
    {"ptr-meta-addr-needs-lower", "--ptr-meta-addr=off",
     "--ptr-meta-addr=off --lower"},
    {"ptr-meta-root-needs-lower", "--ptr-meta-root=zero",
     "--ptr-meta-root=zero --lower"},
    {"place-slots-place-in", "--place-slots=none --place-in=f --lower",
     "--place-in=f --lower"},
    {"place-in-place-out", "--place-in=f --place-out=g --lower",
     "--place-out=g --lower"},
    {"print-lowered-stdout", "--print-lowered=-", "--print-lowered=f"},
    {"unroll-needs-lower", "--unroll=1", "--unroll=1 --lower"},
    {"unroll-at-value", "--unroll-at=x=0 --unroll=1 --lower",
     "--unroll-at=x=1 --unroll=1 --lower"},
    {"unroll-check-cuts-needs-unroll", "--unroll-check-cuts", CUTS},
    {"unroll-bounds-need-unroll", "--unroll-bounds=f",
     "--unroll-bounds=f --unroll=1 --lower"},
    {"cut-check-check-job", "--check-align " CUTS, CUTS},
    {"cut-check-assume-asserts", "--check-ptr-index-assume-asserts " CUTS,
     CUTS},
    {"cut-check-range-fold", "--range-fold=check " CUTS,
     "--range-fold=on " CUTS},
    {"cut-check-companion", "--ptr-companion=check --seam " CUTS,
     "--ptr-companion=exact --seam " CUTS},
    {"cut-check-reach-kinds", "--reach=blocks " CUTS,
     "--reach=blocks,checks " CUTS},
    {"cut-check-reach-only", "--reach-only=x --reach " CUTS, "--reach " CUTS},
    {"cut-check-reach-fold-facts", "--reach-fold-facts --reach " CUTS,
     "--reach " CUTS},
    {"cut-check-reach-programs", "--reach-programs=d --reach " CUTS,
     "--reach " CUTS},
    {"cut-check-no-answer", "--smt2 " CUTS, CUTS},
    {"cut-query-options-reach", "--x-cut-query-arg=--seam --reach " CUTS,
     "--x-cut-query-arg=--seam " CUTS},
    {"cut-query-options-job",
     "--unroll-check-cuts --unroll=3 --lower --x-cut-query-arg=--check-align",
     "--unroll-check-cuts --unroll=3 --lower "
     "--x-cut-query-arg=--check-align=false"},
    {"recover-asserts-markers", "--recover-asserts-markers",
     "--recover-asserts-markers --recover-asserts --lower"},
    {"recover-asserts-needs-lower", "--recover-asserts",
     "--recover-asserts --lower"},
    {"recover-asserts-job", "--recover-asserts --check-align --lower",
     "--recover-asserts --split-asserts --lower"},
    {"summarize-loops-needs-lower", "--summarize-loops",
     "--summarize-loops --lower"},
    {"summarize-loops-job", "--summarize-loops --lower --reach",
     "--summarize-loops --lower --reach=off"},
    {"summarize-loops-seam", "--summarize-loops --lower --seam",
     "--summarize-loops --lower"},
    {"check-inb-options-need-check-inb", "--check-inb-dir=d",
     INB "--check-inb-dir=d"},
    {"check-inb-config", "--check-inb --lower --seam", INB},
    {"check-inb-jobs", INB "--check-align", INB},
    {"check-inb-terms", INB "--terms", INB "--terms=false"},
    {"check-inb-split-candidates", INB "--split-candidates",
     INB "--split-candidates=false"},
    {"check-inb-z3-logic", "--z3-logic=QF_BV " INB,
     "--z3-logic=QF_BV --ro-arrays=uf " INB},
    {"split-asserts-only-config", "--split-asserts-only=x",
     PARTS "--split-asserts-only=x"},
    {"split-asserts-only-syntax", "--split-asserts-only=part=x " PARTS,
     "--split-asserts-only=part=1 " PARTS},
    {"split-asserts-needs-lower", "--split-asserts", PARTS},
    {"split-asserts-job", PARTS "--check-align", PARTS},
    {"split-asserts-terms", PARTS "--terms", PARTS "--terms=false"},
    {"split-asserts-split-candidates", PARTS "--seam --split-candidates",
     PARTS "--seam --split-candidates=false"},
    {"check-inb-shared-output", "--print-lowered=f " INB,
     "--print-lowered= " INB},
    {"split-asserts-shared-output", "--seam-trail=f --seam " PARTS,
     "--seam-trail= --seam " PARTS},
    {"parts-split-name", PARTS "--split=%x", PARTS "--split=nd.1"},
    {"abstract-in-lower", "--abstract-in=f --seam --lower",
     "--abstract-in=f --seam"},
    {"abstract-in-seam", "--abstract-in=f --seam --seam-premises=0",
     "--abstract-in=f --seam"},
    {"range-fold-check-job", "--range-fold=check --check-align --lower",
     "--range-fold=on --check-align --lower"},
    {"check-jobs", "--check-align --check-ptr-index --lower",
     "--check-align --lower"},
    {"check-shadow-start-needs-lower", "--check-shadow-start",
     "--check-shadow-start --lower"},
    {"model-trail-out-stdout", "--model-trail-out=- --simplify",
     "--model-trail-out=f --simplify"},
    {"canonical-sums-neg", "--vc-canonical-sums-neg=bvnot",
     "--vc-canonical-sums-neg=bvnot --vc-canonical-sums"},
    {"canonical-sums-eq", "--vc-canonical-sums-eq=balance",
     "--vc-canonical-sums-eq=balance --vc-canonical-sums"},
    {"canonical-sums-inner", "--vc-canonical-sums-inner=flatten",
     "--vc-canonical-sums-inner=flatten --vc-canonical-sums"},
    {"canonical-sums-defs", "--vc-canonical-sums --vc-defs=nest",
     "--vc-canonical-sums"},
    {"join-cases", "--vc-join-cases --vc-join=eq", "--vc-join-cases"},
    {"cases-options", "--vc-cases-reorder",
     "--vc-cases-reorder --vc-join-cases"},
    {"seam-options-need-seam", "--seam-wide", "--seam-wide --seam"},
    {"seam-words-needs-seam", "--seam-words=all", "--seam-words=all --seam"},
    {"words-check-needs-words", "--words-check --seam",
     "--words-check --seam-words=auto --seam"},
    {"simplify-with-seam", "--simplify --seam", "--simplify"},
    {"simplify-arrays", "--simplify-arrays", "--simplify-arrays --simplify"},
    {"simplify-ackermann-needs-arrays", "--simplify-ackermann --simplify",
     "--simplify-ackermann --simplify-arrays --simplify"},
    {"simplify-ackermann-log",
     "--simplify-ackermann --simplify-arrays --simplify --rewrite-log=f",
     "--simplify-ackermann --simplify-arrays --simplify --rewrite-log=f "
     "--rewrite-log-arrays"},
    {"simplify-fixpoint-check", "--simplify-fixpoint-check",
     "--simplify-fixpoint-check --seam"},
    {"lambda-seam", "--mem=lambda --simplify", "--mem=lambda"},
    {"lambda-join", "--mem=lambda --vc-join=eq", "--mem=lambda"},
    {"lambda-solver", "--mem=lambda --solver=yices",
     "--mem=lambda --solver=z3"},
    {"fold-top-eqs-reach", "--vc-fold-top-eqs --simplify --reach",
     "--vc-fold-top-eqs --simplify"},
    {"fold-top-eqs-ack-relax", "--vc-fold-top-eqs --simplify --ack-relax=all",
     "--vc-fold-top-eqs --seam"},
    {"fold-top-eqs-simplify", "--vc-fold-top-eqs", "--vc-fold-top-eqs=false"},
    {"model-trail-out-fold", "--model-trail-out=f",
     "--model-trail-out=f --simplify"},
    {"fold-concat-ite-fold",
     "--vc-fold-concat-ite=off --seam --vc-fold-top-eqs=false",
     "--vc-fold-concat-ite=off --seam"},
    {"seam-stats", "--seam-stats", "--seam-stats --simplify"},
    {"eq-audit-value", "--eq-audit=x --seam", "--eq-audit=3 --seam"},
    {"eq-audit-needs-seam", "--eq-audit --simplify", "--eq-audit --seam"},
    {"seam-trail-needs-seam", "--seam-trail=f", "--seam-trail=f --simplify"},
    {"rewrite-log-simplify", "--rewrite-log=f --seam",
     "--rewrite-log=f --simplify"},
    {"rewrite-log-one-query", "--rewrite-log=f --simplify --reach",
     "--rewrite-log=f --simplify"},
    {"seam-trail-text", "--seam-trail-text",
     "--seam-trail-text --seam-trail=f --seam"},
    {"seam-check-cost", "--seam-check-cost --seam",
     "--seam-check-cost --seam-check --seam"},
    {"seam-check-value", "--seam-check=x --seam", "--seam-check=3 --seam"},
    {"seam-plant-bug-value", "--seam-plant-bug=x --seam",
     "--seam-plant-bug=sub.const --seam"},
    {"narrow-check-needs-offsets", "--narrow-check",
     "--narrow-check --narrow-offsets --seam"},
    {"own-needs-seam", "--ack-own", "--ack-own --seam"},
    {"arm-needs-seam", "--ack-arm", "--ack-arm --seam"},
    {"cells-plan-needs-seam", "--ack-cells-plan", "--ack-cells-plan --seam"},
    {"relax-selector", "--ack-relax=x", "--ack-relax=all"},
    {"relax-solves", "--ack-relax=all --terms", "--ack-relax=all"},
    {"relax-incremental-one-shot",
     "--ack-relax-mode=incremental --ack-relax=all --solver=yices "
     "--yices-config=mode=one-shot",
     "--ack-relax-mode=fresh --ack-relax=all --solver=yices "
     "--yices-config=mode=one-shot"},
    {"relax-parameters", "--ack-relax-rounds=50",
     "--ack-relax-rounds=50 --ack-relax=all"},
    {"narrow-needs-seam", "--narrow-offsets", "--narrow-offsets --seam"},
    {"narrow-seam-words", "--narrow-offsets --seam --seam-words=all",
     "--narrow-offsets --seam"},
    {"relax-split", "--ack-relax=all --split=x", "--split=x"},
    {"split-candidates-parts", "--split-candidates --seam --split-auto",
     "--split-candidates --seam"},
    {"split-candidates-query", "--split-candidates --seam --smt2",
     "--split-candidates --seam"},
    {"split-candidates-needs-seam", "--split-candidates",
     "--split-candidates --seam"},
    {"split-candidates-options", "--split-candidates --seam --split-check=0",
     "--split-auto --seam --split-check=0"},
    {"split-candidates-checks", "--split-candidates --seam --seam-check",
     "--split-candidates --seam"},
    {"split-candidates-max", "--split-candidates-max=1",
     "--split-candidates-max=1 --split-candidates --seam"},
    {"split-options-need-split", "--split-max-paths=1",
     "--split-max-paths=1 --split-leaves=x"},
    {"split-query", "--split=x --smt2", "--split=x --split-smt2=f"},
    {"split-plant-value", "--x-split-plant=x --split=x",
     "--x-split-plant=drop-case --split=x"},
    {"split-auto-needs-seam", "--split-auto", "--split-auto --seam"},
    {"split-max-parts-value", "--split-max-parts=0 --split=x",
     "--split-max-parts=1 --split=x"},
    {"reach-kinds", "--reach=x", "--reach=all"},
    {"reach-only-needs-reach", "--reach-only=x", "--reach-only=x --reach"},
    {"reach-options-need-reach", "--reach-failures",
     "--reach-failures --reach"},
    {"reach-fold-facts-needs-lower", "--reach-fold-facts --reach",
     "--reach-fold-facts --reach --lower"},
    {"reach-query-runs", "--reach-query=false --reach",
     "--reach-query=false --reach --reach-fuzz=1"},
    {"reach-seed-fuzz", "--reach-seed=1 --reach",
     "--reach-seed=1 --reach --reach-fuzz=1"},
    {"reach-programs-only", "--reach-programs=d --reach --reach-fuzz=1",
     "--reach-programs=d --reach"},
    {"reach-own-queries", "--reach --vcgen-only", "--reach"},
    {"reach-sink-assumes", "--reach --sink-assumes", "--sink-assumes"},
    {"reach-companion", "--reach --seam --ptr-companion=assume",
     "--reach --seam --ptr-companion=exact"},
    {"reach-rlimit-solver", "--reach-rlimit=1 --reach --solver=yices",
     "--reach-rlimit=1 --reach --solver=arena"},
    {"reach-plant-value", "--x-reach-plant=x --reach",
     "--x-reach-plant=mismatch --reach"},
    {"reach-only-syntax", "--reach-only=site=x --reach",
     "--reach-only=site=1 --reach"},
};

/// Options that act only with another one: \p context with each of \p options
/// (separated by `|`) breaks \p rule and no other; with each of \p others
/// besides, or with each of \p off (the values that turn them off) instead, no
/// rule.
struct Dependents {
  const char *rule;
  const char *context;
  const char *options;
  const char *others;
  const char *off;
};

static const Dependents dependents[] = {
    {"smt2-dialect-needs-query", "", "--smt2-dialect=z3",
     "--smt2|--split-smt2=f --split=nd.1|--ack-relax-smt2=f --ack-relax=all",
     ""},
    {"terms-arrays-needs-terms", "", "--terms-arrays", "--terms",
     "--terms-arrays=false"},
    {"mem-limit-plant-kind", "--mem-limit=1 ",
     "--mem-limit-plant-llvm|--mem-limit-plant-fault|"
     "--mem-limit-plant-fault-left=1|--mem-limit-plant-yices|"
     "--mem-limit-plant-crash",
     "--mem-limit-plant=1|--mem-limit-plant-phase=x",
     "--mem-limit-plant-llvm=false|--mem-limit-plant-fault-left=0"},
    {"mem-limit-plant-replay", "", "--x-mem-limit-plant-replay",
     "--mem-limit=1", "--x-mem-limit-plant-replay=false"},
    {"arena-ties-dag", "--x-arena-compare ", "--x-arena-ties=id",
     "--x-arena-policy=dag", ""},
    {"link-override-uf-needs-link", "", "--link-override-uf", "--link=f",
     "--link-override-uf=false"},
    {"lower-options-need-lower", "", "--lower-opt=false|--widen-memory=8",
     "--lower",
     // on by default: =true asks for nothing
     "--lower-opt|--widen-memory=0"},
    {"max-symbolic-size-refuse", "--lower --symbolic-size=refuse ",
     "--max-symbolic-size=64", "--symbolic-size=assume|--symbolic-size=assert",
     ""},
    {"widen-options-need-widen", "--lower ",
     "--widen-memory-per-class=false|--widen-memory-report", "--widen-memory=8",
     "--widen-memory-per-class|--widen-memory-report=false"},
    {"cut-query-arg-needs-check-cuts", "--unroll=3 --lower ",
     "--x-cut-query-arg=--seam", "--unroll-check-cuts", ""},
    {"cut-query-from-round-needs-arg", CUTS, "--x-cut-query-from-round=2",
     "--x-cut-query-arg=--seam", "--x-cut-query-from-round=0"},
    {"split-asserts-options", "--lower ",
     "--split-asserts-dir=d|--split-asserts-log|--split-asserts-max-time=1",
     "--split-asserts",
     "--split-asserts-dir=|--split-asserts-log=false|"
     "--split-asserts-max-time=0"},
    {"assume-asserts-needs-check-ptr-index", "--lower ",
     "--check-ptr-index-assume-asserts", "--check-ptr-index",
     "--check-ptr-index-assume-asserts=false"},
    {"check-jobs-need-lower", "", "--check-align|--check-ptr-index", "--lower",
     "--check-align=false"},
    {"seam-wide-ite-open-needs-wide", "--seam ", "--seam-wide-ite-open",
     "--seam-wide", "--seam-wide-ite-open=false"},
    {"seam-leaf-split-partial-needs-split", "--seam --seam-leaf-split=false ",
     "--seam-leaf-split-partial", "--seam-leaf-split",
     "--seam-leaf-split-partial=false"},
    {"words-check-limits", "--seam --seam-words=all ",
     "--words-check-timeout=5|--words-check-rlimit=5", "--words-check",
     "--words-check-timeout=0|--words-check-rlimit=0"},
    {"lambda-options-need-lambda", "",
     "--lambda-simplify=z3|--lambda-simplify-every=2|--lambda-check-scopes|"
     "--lambda-final-simplify",
     "--mem=lambda",
     "--lambda-simplify=none|--lambda-check-scopes=false|"
     "--lambda-final-simplify=false"},
    {"lambda-simplify-every-simplify", "--mem=lambda --lambda-simplify=none ",
     "--lambda-simplify-every=2", "--lambda-simplify=z3", ""},
    {"fold-test-hooks", "",
     "--x-fold-top-eqs-no-base-skip|--x-model-trail-plant-skip",
     "--simplify|--seam",
     "--x-fold-top-eqs-no-base-skip=false|--x-model-trail-plant-skip=false"},
    {"fold-test-hooks", "--simplify --vc-fold-top-eqs=false ",
     "--x-fold-top-eqs-no-base-skip|--x-model-trail-plant-skip",
     "--vc-fold-top-eqs", ""},
    {"fold-test-hooks", "--simplify --reach ",
     "--x-fold-top-eqs-no-base-skip|--x-model-trail-plant-skip", "--reach=off",
     ""},
    {"seam-terms-need-seam", "",
     "--seam-box-set=all|--seam-box-set=symbolic|--seam-stride", "--seam",
     "--seam-stride=false"},
    {"reach-plant-needs-reach", "",
     "--x-reach-plant=mismatch|--x-reach-plant=x", "", "--x-reach-plant="},
    {"reach-plant-needs-reach", "", "--x-reach-plant=mismatch", "--reach", ""},
    {"relax-test-expire-needs-relax", "", "--ack-relax-test-expire=1",
     "--ack-relax=all", "--ack-relax-test-expire=0"},
    {"eq-audit-options", "--seam ",
     "--eq-audit-timeout=1|--eq-audit-rlimit=1|--eq-audit-shapes=1",
     "--eq-audit",
     "--eq-audit-timeout=0|--eq-audit-rlimit=0|--eq-audit-shapes=0"},
    {"rewrite-log-arrays-needs-log", "--simplify ", "--rewrite-log-arrays",
     "--rewrite-log=f", "--rewrite-log-arrays=false"},
    {"seam-check-limits", "--seam ",
     "--seam-check-timeout=1|--seam-check-rlimit=1", "--seam-check",
     "--seam-check-timeout=0|--seam-check-rlimit=0"},
    {"rewriter-test-hooks", "",
     "--seam-plant-bug=sub.const|--seam-rule-limit=1", "--seam|--simplify",
     "--seam-plant-bug=|--seam-rule-limit=0"},
    {"print-options", "--print=off ", "--print-limit=1|--print-locs",
     "--print=lines|--print=tree", "--print-limit=0|--print-locs=false"},
    {"uf-instance-warnings", "--uf-instantiate=none ",
     "--uf-instances-warn=1|--uf-instance-size-warn=1",
     "--uf-instantiate=unary",
     "--uf-instances-warn=0|--uf-instance-size-warn=0"},
    {"narrow-check-rlimit", "--seam ", "--narrow-check-rlimit=1",
     "--narrow-offsets --narrow-check|--narrow-offsets --seam-check",
     "--narrow-check-rlimit=0"},
    {"narrow-check-rlimit", "--seam ",
     "--narrow-check-rlimit=1 --narrow-offsets|"
     "--narrow-check-rlimit=1 --seam-check",
     "--narrow-offsets --seam-check", ""},
    {"decider-limits", "--ack-decider=false ",
     "--ack-decider-leaves=1|--ack-decider-leaf-pairs=1", "--ack-decider",
     "--ack-decider-leaves=0|--ack-decider-leaf-pairs=0"},
    {"dump-pairs-lowering", "--ackermannize=off ", "--ack-dump-pairs=f",
     "--ackermannize=on|--ackermannize=auto", "--ack-dump-pairs="},
    {"dump-pairs-lowering", "--solver=bitwuzla ", "--ack-dump-pairs=f",
     "--ackermannize=on|--solver=z3|--solver=yices", ""},
    {"split-check-rlimit-needs-check", "--split=nd.1 --split-check=false ",
     "--split-check-rlimit=1", "--split-check", ""},
    {"split-plant-needs-split", "", "--x-split-plant=drop-case",
     "--split=nd.1|--split-leaves=nd.1|--split-auto --seam", ""},
};

static llvm::SmallVector<llvm::StringRef> alternativesOf(const char *list) {
  llvm::SmallVector<llvm::StringRef> options;
  llvm::StringRef(list).split(options, '|', -1, /*KeepEmpty=*/false);
  return options;
}

/// The replay of \p line, which keeps the rules, does too: it leaves out the
/// options that write files (ConfigRecord.h).
static void checkReplay(llvm::StringRef line) {
  (void)check(line);
  const bool dialectOfFiles = options.smt2.dialectOfFiles();
  std::string replay;
  for (llvm::StringRef word : llvm::split(line, ' ')) {
    if (word.empty())
      continue;
    const cl::Option *option = cl::getRegisteredOptions()
                                   .find(word.ltrim('-').split('=').first)
                                   ->second;
    if (!writesFile.on(*option) &&
        !(dialectOfFiles && option == &options.smt2.dialect))
      replay += (word + " ").str();
  }
  const std::string got = names(check(replay));
  expect(got.empty(), "'" + replay + "', a replay, violates '" + got + "'");
}

static void testDependents() {
  const unsigned before = failures;
  auto want = [](const std::string &line, llvm::StringRef rules) {
    const std::string got = names(check(line));
    expect(got == rules,
           "'" + line + "' violates '" + got + "', not '" + rules + "'");
  };
  for (const Dependents &d : dependents) {
    for (llvm::StringRef option : alternativesOf(d.options)) {
      const std::string line = d.context + option.str();
      want(line, d.rule);
      const OptionCheck alone = check(line);
      for (const OptionCheck::Violation &v : alone.violations())
        expect(namesWord(v.error, option.split('=').first),
               d.rule + (" does not name " + option) + ": " + v.error);
      for (llvm::StringRef other : alternativesOf(d.others)) {
        const std::string both = line + " " + other.str();
        want(both, "");
        checkReplay(both);
      }
    }
    for (llvm::StringRef off : alternativesOf(d.off))
      want(d.context + off.str(), "");
  }
  section("dependents", before);
}

static void testRules() {
  const unsigned before = failures;
  std::set<llvm::StringRef> covered;
  for (const Case &c : cases) {
    covered.insert(c.rule);
    const OptionCheck bad = check(c.bad);
    expect(names(bad) == c.rule, "'" + llvm::Twine(c.bad) + "' violates '" +
                                     names(bad) + "', not " + c.rule);
    const llvm::StringRef option =
        llvm::StringRef(c.bad).split(' ').first.split('=').first;
    for (const OptionCheck::Violation &v : bad.violations())
      expect(namesWord(v.error, option),
             llvm::Twine(c.rule) + " does not name " + option + ": " + v.error);
    const std::string fixed = names(check(c.fixed));
    expect(fixed.empty(),
           "'" + llvm::Twine(c.fixed) + "' violates '" + fixed + "'");
    checkReplay(c.fixed);
  }
  for (const Dependents &d : dependents)
    covered.insert(d.rule);
  for (llvm::ArrayRef<OptionRule> group : ruleGroups)
    for (const OptionRule &rule : group)
      expect(covered.count(rule.name), "no case for " + llvm::Twine(rule.name));
  section("rules", before);
}

/// Command lines that differ in one option: \p prefix with each of
/// \p alternatives (separated by `|`) breaks \p rule and no other (null: no
/// rule).
struct Alternatives {
  const char *rule;
  const char *prefix;
  const char *alternatives;
};

#define REACH "--reach --lower "

/// Every option and value that a rule lists.
static const Alternatives alternatives[] = {
    {"output-file-stdout-jsonl", "--format=jsonl --lower --seam ",
     "--place-out=-|--seam-trail=-|--ack-dump-pairs=-|--log-file=-|"
     "--unroll-loops-out=- --unroll=2|--ack-relax-smt2=- --ack-relax=all"},
    {nullptr, "--lower --seam ",
     "--place-out=f --format=jsonl|--seam-trail=-|--ack-dump-pairs=-|"
     "--log-file=-|"
     "--unroll-loops-out=- --unroll=2|--ack-relax-smt2=- --ack-relax=all"},
    {"config-out-file", "", "--config-out=|--config-out=-"},
    {nullptr, "", "--config-out=./-|--show-config|--show-config=all"},
    {"yices-key-value", "",
     "--yices-param=x|--yices-config=x|--yices-param==x"},
    {"vcgen-only-query", "--vcgen-only ", "--smt2|--terms"},
    {"smt2-dialect-solver", "--smt2-dialect=z3 --smt2 ",
     "--solver=yices|--solver=bitwuzla"},
    {"z3-logic-solver", "--z3-logic=QF_BV ",
     "--solver=yices|--solver=bitwuzla|--solver=arena"},
    {"arena-options-solver", "",
     "--arena-effort=fast|--arena-drop-defs|--arena-log=f"},
    {nullptr, "--solver=arena ", "--arena-effort=full|--arena-effort=fast"},
    {"mem-limit-plant-hit-fault", "--mem-limit-plant-hit-fault ",
     "--mem-limit=1"},
    {"mem-limit-plant mem-limit-plant-hit-fault",
     "--mem-limit-plant-hit-fault --mem-limit-plant=1 ",
     "--mem-limit-plant-yices"},
    {"ite-stats-split", "--ite-stats ",
     "--split=x|--split-leaves=x|--split-auto --seam"},
    {"arena-dumps-log", "--x-arena-compare ",
     "--x-arena-dumps=smt2|--x-arena-log-input-ref"},
    {"arena-tuning-compare", "",
     "--x-arena-no-revisit|--x-arena-no-fanout-revisit|"
     "--x-arena-no-lookahead|--x-arena-ties=id|--x-arena-defer=0|"
     "--x-arena-no-group-fixpoint"},
    {"range-fold-needs-lower", "", "--range-fold=on|--range-fold=check"},
    {nullptr, "--lower ",
     "--lower-disable=sccp|--lower-disable=cse|--lower-disable=canonicalize|"
     "--lower-disable=assume-fold|--lower-disable=prune-edges|"
     "--lower-disable=normalize-bool|--symbolic-size=assume|"
     "--symbolic-size=assert|--symbolic-size=refuse|--place-slots=none|"
     "--place-slots=aligned"},
    {"place-files-needs-lower", "", "--place-in=f|--place-out=f"},
    {"symbolic-size-needs-lower", "",
     "--symbolic-size=assert|--max-symbolic-size=1"},
    {"unroll-bounds-need-unroll", "", "--unroll-at=x=1|--unroll-bounds=f"},
    {"cut-check-check-job", CUTS,
     "--check-align|--check-ptr-index|--check-shadow-start"},
    {"cut-check-reach-kinds", CUTS,
     "--reach=blocks|--reach=failures|--reach=covers"},
    {"cut-check-no-answer", CUTS,
     "--vcgen-only|--smt2|--terms|--split=x|--split-leaves=x|--split-auto "
     "--seam|"
     "--split-candidates --seam"},
    {"cut-query-options-reach", CUTS "--reach ",
     "--x-cut-query-arg=--seam|--x-cut-query-from-round=2"},
    {"cut-query-options-job", CUTS,
     "--x-cut-query-arg=--check-inb|--x-cut-query-arg=--check-align|"
     "--x-cut-query-arg=--check-ptr-index|"
     "--x-cut-query-arg=--check-shadow-start|"
     "--x-cut-query-arg=--check-ptr-index-assume-asserts|"
     "--x-cut-query-arg=--reach|--x-cut-query-arg=--range-fold=check|"
     "--x-cut-query-arg=--ptr-companion=check"},
    {nullptr, CUTS,
     "--x-cut-query-arg=--check-align=false|"
     "--x-cut-query-arg=--check-align=0|--x-cut-query-arg=--reach=off|"
     "--x-cut-query-arg=--range-fold=on|--x-cut-query-arg=--other=check"},
    {"reach-options-need-reach", "",
     "--reach-rlimit=1|--reach-witness=f|--reach-incremental=false|"
     "--reach-corpus=f|--reach-model-runs=1|--reach-order=program|"
     "--reach-fuzz=1|--reach-seed=1|--reach-programs=d|--reach-query=true|"
     "--reach-keep-sites|--reach-failures|--reach-fold-facts"},
    {nullptr, REACH "--reach-query=false ", "--reach-corpus=f|--reach-fuzz=1"},
    {"reach-programs-only", REACH "--reach-programs=d ",
     "--reach-corpus=f|--reach-fuzz=1|--reach-witness=f|--reach-rlimit=1|"
     "--reach-incremental=false|--reach-query=true"},
    {"reach-own-queries", REACH, "--smt2|--terms|--vcgen-only"},
    {"reach-companion", REACH "--seam ",
     "--ptr-companion=assume|--ptr-companion=check"},
    {"reach-rlimit-solver", REACH "--reach-rlimit=1 ",
     "--solver=yices|--solver=bitwuzla"},
    {"recover-asserts-job", "--recover-asserts --lower ",
     "--check-align|--check-ptr-index|--check-shadow-start|"
     "--check-inb --seam --ackermannize=off"},
    {"summarize-loops-job", "--summarize-loops --lower ",
     "--replay-original|--split-asserts|--reach"},
    {"summarize-loops-job summarize-loops-seam",
     "--summarize-loops --lower --seam --ackermannize=off ", "--check-inb"},
    {"check-inb-options-need-check-inb", "",
     "--check-inb-dir=d|--check-inb-keep|--check-inb-static=false|"
     "--check-inb-max-time=1|--check-inb-range-fold=off"},
    {"check-inb-config", "--check-inb ",
     "--lower --seam|--lower --ackermannize=off|--seam --ackermannize=off"},
    {"check-inb-jobs", INB,
     "--check-align|--check-ptr-index|--check-shadow-start|--reach|"
     "--range-fold=check|--ptr-companion=check"},
    {"split-asserts-job", PARTS,
     "--check-inb|--check-align|--check-ptr-index|--check-shadow-start|"
     "--reach|--range-fold=check|--ptr-companion=check --seam|"
     "--unroll-check-cuts --unroll=3|--replay-original|--check-inb-dir=d|"
     "--check-inb-keep|--check-inb-static=false|--check-inb-max-time=1|"
     "--check-inb-range-fold=off"},
    {"check-inb-shared-output", INB,
     "--smt2|--print-lowered=f|--seam-trail=f|--ack-dump-pairs=f|"
     "--split-smt2=f --split=nd.1|--model-trail-out=f|--arena-log=f "
     "--solver=arena|--x-arena-log=f --x-arena-compare"},
    {"check-inb-shared-output relax-parameters", INB, "--ack-relax-smt2=f"},
    {"split-asserts-shared-output", PARTS "--seam ",
     "--smt2|--print-lowered=f|--seam-trail=f|--ack-dump-pairs=f|"
     "--ack-relax-smt2=f --ack-relax=all|--split-smt2=f --split=nd.1|"
     "--model-trail-out=f|--arena-log=f --solver=arena|--x-arena-log=f "
     "--x-arena-compare"},
    // the names of files, as without a job
    {"split-asserts-shared-output", PARTS "--seam ",
     "--seam-trail=false|--seam-trail=0"},
    {"check-inb-shared-output", INB, "--seam-trail=0 --seam-trail-text"},
    {nullptr, PARTS "--seam ", "--seam-trail="},
    {"parts-split-name", PARTS,
     "--split=%x|--split=^x|--split-leaves=%x|--split-leaves=^x"},
    {"abstract-in-seam", "--abstract-in=f ",
     "--seam=false|--seam --seam-premises=0"},
    {"range-fold-check-job", "--range-fold=check --lower ",
     "--check-align|--check-ptr-index|--check-shadow-start"},
    {"check-jobs", "--lower ",
     "--check-align --check-ptr-index|--check-align --check-shadow-start|"
     "--check-ptr-index --check-shadow-start"},
    {"cases-options", "", "--vc-cases-reorder|--vc-cases-drop-default"},
    {"seam-options-need-seam", "",
     "--seam-premises=0|--seam-out-of-object=report|--seam-row-expand=0|"
     "--seam-row-group=0|--seam-shadow-index=0|--seam-cancel-neg=0|"
     "--seam-shadow-key-in=0|--seam-shadow-key-aligned=0|"
     "--seam-shadow-key-copy=0|--seam-check-inb-premise|--seam-layout=0|"
     "--seam-arm=0|--seam-prune-size0=0|--seam-wide|--seam-wide-ite-open|"
     "--seam-leaf-split=0|--seam-leaf-split-partial|--seam-pull-index|"
     "--seam-offset-leaves=1|--seam-resolve-ite-nodes=1|--seam-pull-concat=1|"
     "--seam-congruence=0|--ptr-companion=exact|--ptr-companion=check|"
     "--ptr-companion=assume|--seam-store-map=0|--seam-simplify=0"},
    {"seam-words-needs-seam", "", "--seam-words=auto|--seam-words=all"},
    {"simplify-arrays", "--simplify-arrays ", "--simplify=false"},
    {"simplify-with-seam simplify-arrays", "--seam --simplify ",
     "--simplify-arrays"},
    {"lambda-seam", "--mem=lambda ", "--seam|--simplify"},
    {"lambda-solver", "--mem=lambda ",
     "--solver=yices|--solver=bitwuzla|--solver=arena"},
    {"model-trail-out-fold", "--model-trail-out=f --seam ",
     "--vc-fold-top-eqs=false|--reach|--ack-relax=all|--seam-simplify=0"},
    {"seam-trail-needs-seam", "", "--seam-trail=f|--seam-trace=x|--seam-check"},
    {"rewrite-log-simplify", "--rewrite-log=f ", "--seam|--simplify=false"},
    {"rewrite-log-one-query", "--rewrite-log=f --simplify --lower ",
     "--reach|--split=x|--split-leaves=x|"
     "--unroll-check-cuts --unroll=3|--split-asserts"},
    {"rewrite-log-one-query split-candidates-needs-seam",
     "--rewrite-log=f --simplify ", "--split-candidates"},
    {"rewrite-log-one-query split-auto-needs-seam",
     "--rewrite-log=f --simplify ", "--split-auto"},
    {"rewrite-log-simplify rewrite-log-one-query", "--rewrite-log=f " INB,
     "--ro-arrays=uf"},
    {"lambda-seam rewrite-log-one-query", "--rewrite-log=f --simplify ",
     "--mem=lambda"},
    {nullptr, "--split=x --simplify ",
     "--seam-plant-bug=sub.const|--seam-plant-bug=row.store-hit|"
     "--x-split-plant=drop-case|--x-split-plant=wrong-value"},
    {nullptr, REACH,
     "--x-reach-plant=skip-assumes|--x-reach-plant=block-last|"
     "--x-reach-plant=mismatch"},
    {"relax-solves", "--ack-relax=all ", "--smt2|--terms|--vcgen-only|--reach"},
    {"relax-parameters", "",
     "--ack-relax-rounds=50|--ack-relax-mode=fresh|--ack-relax-smt2=f"},
    {"narrow-seam-words", "--narrow-offsets --seam ",
     "--seam-words=auto|--seam-words=all"},
    {"relax-split", "--ack-relax=all --seam ",
     "--split=x|--split-leaves=x|--split-auto|--split-candidates"},
    {"split-candidates-parts", "--split-candidates --seam ",
     "--split=x|--split-leaves=x|--split-auto"},
    {"split-candidates-query", "--split-candidates --seam ",
     "--smt2|--terms|--reach"},
    {"lambda-seam split-candidates-query", "--split-candidates --seam ",
     "--mem=lambda"},
    {"split-candidates-options", "--split-candidates --seam ",
     "--split-max-parts=1|--split-check=0|--split-check-rlimit=1|"
     "--split-stop-on-sat|--split-smt2=f"},
    {"split-candidates-checks", "--split-candidates --seam ",
     "--seam-check|--eq-audit"},
    {"split-options-need-split", "",
     "--split-max-parts=1|--split-max-paths=1|--split-check=0|"
     "--split-check-rlimit=1|--split-stop-on-sat|--split-smt2=f"},
    {"split-query", "--split=x ", "--smt2|--terms|--reach|--mem=lambda"},
    {"split-query", "--split-leaves=x ", "--smt2"},
    {"split-query", "--split-auto --seam ", "--smt2"},
    {"simplify-with-seam rewrite-log-simplify", "--rewrite-log=f --seam ",
     "--simplify"},

    // what a rule asks for besides: without it, no error of that rule
    {nullptr, "--ack-relax=all --ack-relax-mode=incremental ",
     "--solver=yices|--yices-config=mode=one-shot"},
    {"relax-parameters", "--solver=yices --yices-config=mode=one-shot ",
     "--ack-relax-mode=incremental"},
    {nullptr, "",
     "--vc-defs=nest|--z3-param=tactic.qfbv.aig.max_memory=6|--split=%x|"
     "--seam-stats --seam|--seam-stats --simplify"},
    {nullptr, INB, "--z3-logic=QF_ABV|--z3-logic=QF_UFBV"},
    {"z3-logic-solver", "--solver=yices ",
     "--z3-logic=NONE|--z3-logic=QF_BV " INB},
    {"split-asserts-only-config", "", "--split-asserts-only=part=x"},
    {nullptr, "--unroll=3 --lower ",
     "--check-align|--check-ptr-index --check-ptr-index-assume-asserts|"
     "--reach=blocks"},
    {"cut-query-options-reach", CUTS "--reach ",
     "--x-cut-query-arg=--check-align"},
    {"reach-only-needs-reach", CUTS, "--reach-only=x"},
    {"reach-options-need-reach", CUTS, "--reach-fold-facts|--reach-programs=d"},
    {"reach-options-need-reach", "",
     "--reach-programs=d --reach-fuzz=1|--reach-rlimit=1 --solver=yices"},
    {nullptr, REACH, "--solver=yices"},
    {"split-candidates-parts", "--split-candidates --seam --split=x ",
     "--split-check=0"},
    {"split-options-need-split", "", "--split-max-parts=0"},
    {"cut-query-arg-needs-check-cuts", "--unroll=3 --lower ",
     "--reach --x-cut-query-arg=--seam|--x-cut-query-arg=--check-align"},
    {"cut-query-from-round-needs-arg", "--reach ",
     "--x-cut-query-from-round=2"},
    {"seam-options-need-seam", "--seam-leaf-split-partial ",
     "--seam-leaf-split=false"},
    {"lambda-options-need-lambda", "--lambda-simplify=none ",
     "--lambda-simplify-every=2"},
    {"split-options-need-split", "--split-check=false ",
     "--split-check-rlimit=1"},
    // a value is checked where the option acts
    {"rewriter-test-hooks", "", "--seam-plant-bug=x"},
    {"seam-plant-bug-value", "--simplify ", "--seam-plant-bug=x"},
    // SEA_LOG can make them act (SolveRules.h)
    {nullptr, "",
     "--mem-trace-interval=5|--mem-top=3|--mem-watch-step=1|"
     "--progress-interval=5"},
    {"split-plant-needs-split", "", "--x-split-plant=x"},
};

static void testAlternatives() {
  const unsigned before = failures;
  for (const Alternatives &a : alternatives) {
    llvm::SmallVector<llvm::StringRef> options;
    llvm::StringRef(a.alternatives).split(options, '|');
    for (llvm::StringRef option : options) {
      const std::string line = a.prefix + option.str();
      const std::string got = names(check(line));
      expect(got == (a.rule ? a.rule : ""), "'" + line + "' violates '" + got +
                                                "', not '" +
                                                (a.rule ? a.rule : "") + "'");
    }
  }
  section("alternatives", before);
}

/// A command line that keeps the rules under a job, \p job \p line: so do the
/// options \p childArguments passes to the job's children. Returns whether the
/// job takes the line.
static bool checkChild(llvm::StringRef job, llvm::StringRef line,
                       void (*childArguments)(llvm::ArrayRef<const char *>,
                                              std::vector<std::string> &)) {
  const std::string full = (job + line).str();
  if (!names(check(full)).empty())
    return false;
  llvm::BumpPtrAllocator alloc;
  llvm::StringSaver saver(alloc);
  llvm::SmallVector<const char *> args = {"sea-vc"};
  for (llvm::StringRef word : llvm::split(full, ' '))
    if (!word.empty())
      args.push_back(saver.save(word).data());
  std::vector<std::string> child;
  childArguments(args, child);
  const std::string childLine = llvm::join(child, " ");
  const std::string got = names(check(childLine));
  expect(got.empty(), "'" + full + "': its child '" + childLine +
                          "' violates '" + got + "'");
  return true;
}

static void testChildren() {
  const unsigned before = failures;
  std::vector<std::string> lines = {"--seam --seam-trail=f --seam-trail-text"};
  for (const Case &c : cases)
    lines.push_back(c.fixed);
  for (const Alternatives &a : alternatives) {
    llvm::SmallVector<llvm::StringRef> options;
    llvm::StringRef(a.alternatives).split(options, '|');
    for (llvm::StringRef option : options)
      lines.push_back(a.prefix + option.str());
  }
  for (const Dependents &d : dependents)
    for (llvm::StringRef option : alternativesOf(d.options))
      for (llvm::StringRef other : alternativesOf(d.others))
        lines.push_back(d.context + option.str() + " " + other.str());
  unsigned taken[3] = {};
  for (const std::string &line : lines) {
    taken[0] += checkChild(INB, line, sea::checkinb::partArguments);
    taken[1] += checkChild(PARTS, line, sea::checkinb::partArguments);
    taken[2] += checkChild(CUTS, line, sea::cutcheck::jobArguments);
  }
  for (unsigned n : taken)
    expect(n > 50, "a job takes only " + llvm::Twine(n) + " lines");
  section("children", before);
}

static void testLists() {
  const unsigned before = failures;
  const Case lists[] = {
      // the order is that of the tables, not of the command line
      {"range-fold-needs-lower own-needs-seam split-auto-needs-seam",
       "--split-auto --ack-own --range-fold=on", ""},
      // one rule, an error for each
      {"z3-key-value z3-key-value", "--z3-param=a,b=1,c", ""},
      {"lower-disable-pass lower-disable-pass",
       "--lower --lower-disable=x,cse,sea-drop-fresh-memhavoc", ""},
      {"check-inb-options-need-check-inb check-inb-options-need-check-inb",
       "--check-inb-keep --check-inb-dir=d", ""},
      {"split-asserts-job split-asserts-job",
       PARTS "--check-align --replay-original", ""},
      {"split-asserts-shared-output split-asserts-shared-output",
       PARTS "--smt2 --print-lowered=f", ""},
      {"split-asserts-options split-asserts-options",
       "--split-asserts-dir=d --split-asserts-log", ""},
      // an option whose feature is off: no rule between the feature's options
      {"reach-options-need-reach", "--reach-seed=1 --reach-query=false", ""},
      {"unroll-check-cuts-needs-unroll", "--unroll-check-cuts --smt2", ""},
      // --split-asserts refuses --check-inb, and the options go with it
      {"split-asserts-job", INB "--split-asserts --check-inb-dir=d", ""},
      {"split-asserts-job", "--split-asserts --check-inb --lower", ""},
  };
  for (const Case &c : lists) {
    const std::string got = names(check(c.bad));
    expect(got == c.rule, "'" + llvm::Twine(c.bad) + "' violates '" + got +
                              "', not '" + c.rule + "'");
  }
  // the last value of an option counts
  expect(names(check(INB "--smt2 --smt2=false")).empty(), "--smt2=false");
  section("lists", before);
}

/// Every string of at most 4 characters the reader treats in its own way, as
/// a value between two other options.
static void testLines() {
  const unsigned before = failures;
  const llvm::StringRef special = "a \t\r\"'#\\@=\n";
  std::vector<std::string> values{""};
  for (size_t i = 0; i < values.size() && values[i].size() < 4; ++i)
    for (char c : special)
      values.push_back(values[i] + c);
  for (const std::string &value : values) {
    const std::string token = "--x=" + value;
    const std::optional<std::string> line = sea::configLine(token);
    expect(line.has_value() == !llvm::StringRef(value).contains('\n'),
           "a line for every value without a newline");
    if (!line)
      continue;
    llvm::BumpPtrAllocator alloc;
    llvm::StringSaver saver(alloc);
    llvm::SmallVector<const char *> read;
    cl::tokenizeConfigFile("--first\n" + *line + "\n--last\n", saver, read);
    expect(read.size() == 3 && read[1] == token &&
               llvm::StringRef(read[2]) == "--last",
           "'" + *line + "' is not read back");
  }
  expect(!sea::configLine("--x=a<CFGDIR>b"), "<CFGDIR> has a line");
  section("lines", before);
}

int main() {
  testNames();
  testRules();
  testAlternatives();
  testDependents();
  testChildren();
  testLists();
  testLines();
  llvm::outs() << "failures: " << failures << "\n";
  return failures != 0;
}
