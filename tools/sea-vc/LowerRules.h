// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- LowerRules.h - rules of the lowering and the unrolling ---*- C++ -*-===//
//
// The conditions on the options of the lowering, the memory metadata, the
// unrolling and the cut check (OptionRules.h).
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_LOWERRULES_H
#define SEA_VC_TOOL_LOWERRULES_H

#include "GivenOptions.h"
#include "sea/Transforms/Passes.h"
#include "sea/Transforms/Unroll.h"

#include "llvm/ADT/STLExtras.h"

namespace sea::vcrun {

/// The error of --unroll-check-cuts with \p with: the cut check asks whether an
/// execution the job considers reaches a cut (docs/design/Unroll.md,
/// "Composition with a job"). --check-inb: the cut query of its instrumented
/// program; --reach (=checks): the cuts are targets of the run. Every other job
/// is refused, with its reason.
inline std::string cutCheckNotWith(const llvm::Twine &with,
                                   const llvm::Twine &why) {
  return ("--unroll-check-cuts with " + with + ": " + why +
          " (docs/design/Unroll.md, \"Composition with a job\")")
      .str();
}

/// The cut check of an unrolled program is asked for.
inline bool checksCuts(const GivenOptions &g) {
  return g.unroll.checkCuts && given(g.unroll.bound);
}

inline constexpr OptionRule lowerRules[] = {
    {"link-override-uf-needs-link",
     [](const GivenOptions &g) {
       return eachNeeds(!g.input.link.empty(), "--link",
                        {used(g.input.linkOverrideUf)});
     }},
    {"lower-options-need-lower",
     [](const GivenOptions &g) {
       return eachNeeds(g.lower.lower, "--lower",
                        {used(g.lower.opt), used(g.lower.widenMemory)});
     }},
    {"widen-options-need-widen",
     [](const GivenOptions &g) {
       return eachNeeds(g.lower.widenMemory, "--widen-memory",
                        {used(g.lower.widenMemoryPerClass),
                         used(g.lower.widenMemoryReport)});
     }},
    {"lower-disable-pass",
     [](const GivenOptions &g) {
       RuleErrors errors;
       for (const std::string &p : g.lower.disable) {
         if (p == "sea-drop-fresh-memhavoc")
           errors.push_back(
               "--lower-disable: sea-drop-fresh-memhavoc is a semantics "
               "decision, not an optimization: it decides that a "
               "memhavoc of a fresh object is no modification (tracking), "
               "so the lowering without it means something else");
         else if (!LowerOptions::disableBit(p))
           errors.push_back(
               "--lower-disable: '" + p +
               "' is not one of sccp, cse, canonicalize, assume-fold, "
               "prune-edges, normalize-bool");
       }
       return errors;
     }},
    {"lower-disable-needs-lower",
     [](const GivenOptions &g) {
       return refuse(!g.lower.disable.empty() && !g.lower.lower,
                     "--lower-disable needs --lower");
     }},
    {"range-fold-needs-lower",
     [](const GivenOptions &g) {
       return refuse(g.lower.rangeFold != RangeFoldMode::Off && !g.lower.lower,
                     "--range-fold needs --lower");
     }},
    {"expand-memmove-needs-lower",
     [](const GivenOptions &g) {
       return refuse(g.lower.expandMemMove && !g.lower.lower,
                     "--expand-memmove needs --lower");
     }},
    {"box-all-expand-needs-lower",
     [](const GivenOptions &g) {
       return refuse(given(g.lower.boxAllExpand) && !g.lower.lower,
                     "--box-all-expand needs --lower");
     }},
    {"merge-witnesses-needs-lower",
     [](const GivenOptions &g) {
       return needs(g.lower.mergeWitnesses, g.lower.lower);
     }},
    {"box-all-expand-limit",
     [](const GivenOptions &g) {
       return refuse(g.lower.boxAllExpand > kMaxBoxAllExpand,
                     "--box-all-expand=" + llvm::Twine(g.lower.boxAllExpand) +
                         " is above the limit (" +
                         llvm::Twine(kMaxBoxAllExpand) + ")");
     }},
    {"expand-memmove-limit",
     [](const GivenOptions &g) {
       return refuse(g.lower.expandMemMove > kMaxExpandMemMoveBytes,
                     "--expand-memmove=" + llvm::Twine(g.lower.expandMemMove) +
                         " is above the limit (" +
                         llvm::Twine(kMaxExpandMemMoveBytes) + ")");
     }},
    {"place-files-needs-lower",
     [](const GivenOptions &g) {
       return refuse((!g.lower.placeIn.empty() || !g.lower.placeOut.empty()) &&
                         !g.lower.lower,
                     "--place-in and --place-out need --lower");
     }},
    {"symbolic-size-value",
     [](const GivenOptions &g) {
       return refuse(g.lower.symbolicSize != "assume" &&
                         g.lower.symbolicSize != "assert" &&
                         g.lower.symbolicSize != "refuse",
                     "--symbolic-size must be assume, assert or refuse");
     }},
    {"symbolic-size-needs-lower",
     [](const GivenOptions &g) {
       return refuse(
           (given(g.lower.symbolicSize) || given(g.lower.maxSymbolicSize)) &&
               !g.lower.lower,
           "--symbolic-size and --max-symbolic-size need --lower");
     }},
    // refuse: such an allocation is an error, whatever the room
    {"max-symbolic-size-refuse",
     [](const GivenOptions &g) {
       return eachNeeds(!g.lower.lower || g.lower.symbolicSize != "refuse",
                        "--symbolic-size=assume or assert",
                        {anyValue(g.lower.maxSymbolicSize)});
     }},
    {"place-slots-value",
     [](const GivenOptions &g) {
       return refuse(g.lower.placeSlots != "none" &&
                         g.lower.placeSlots != "aligned",
                     "--place-slots must be none or aligned");
     }},
    {"place-slots-needs-lower",
     [](const GivenOptions &g) {
       return refuse(given(g.lower.placeSlots) && !g.lower.lower,
                     "--place-slots needs --lower");
     }},
    {"place-redzone-needs-lower",
     [](const GivenOptions &g) {
       return refuse(given(g.lower.placeRedzone) && !g.lower.lower,
                     "--place-redzone needs --lower");
     }},
    {"place-redzone-value",
     [](const GivenOptions &g) {
       return refuse(g.lower.placeRedzone == 0,
                     "--place-redzone must be at least 1");
     }},
    {"ptr-meta-addr-needs-lower",
     [](const GivenOptions &g) {
       return refuse(given(g.memory.ptrMetaAddr) && !g.lower.lower,
                     "--ptr-meta-addr needs --lower");
     }},
    {"ptr-meta-root-needs-lower",
     [](const GivenOptions &g) {
       return refuse(given(g.memory.ptrMetaRoot) && !g.lower.lower,
                     "--ptr-meta-root needs --lower");
     }},
    {"place-slots-place-in",
     [](const GivenOptions &g) {
       return refuse(
           given(g.lower.placeSlots) && !g.lower.placeIn.empty(),
           "--place-slots and --place-in exclude each other (the file "
           "gives the bases)");
     }},
    {"place-in-place-out",
     [](const GivenOptions &g) {
       return refuse(!g.lower.placeIn.empty() && !g.lower.placeOut.empty(),
                     "--place-in and --place-out exclude each other");
     }},
    {"print-lowered-stdout",
     [](const GivenOptions &g) {
       return refuse(g.lower.printLowered == "-",
                     "--print-lowered needs a file (stdout is the report)");
     }},
    {"unroll-needs-lower",
     [](const GivenOptions &g) {
       return refuse(given(g.unroll.bound) && !g.lower.lower,
                     "--unroll needs --lower (the unrolled program is not in "
                     "BMC form)");
     }},
    {"unroll-at-value",
     [](const GivenOptions &g) {
       RuleErrors errors;
       if (given(g.unroll.bound))
         for (const std::string &t : g.unroll.at) {
           UnrollHeadBounds at;
           std::string error;
           if (!parseUnrollAt(t, "--unroll-at", at, error))
             errors.push_back(error);
         }
       return errors;
     },
     "unroll.bound"},
    {"unroll-check-cuts-needs-unroll",
     [](const GivenOptions &g) {
       return refuse(g.unroll.checkCuts && !given(g.unroll.bound),
                     "--unroll-check-cuts needs --unroll");
     }},
    {"cut-query-arg-needs-check-cuts",
     [](const GivenOptions &g) {
       return eachNeeds(g.unroll.checkCuts, "--unroll-check-cuts",
                        {anyValue(g.unroll.cutQueryArgs)});
     }},
    // under --reach, cut-query-options-reach
    {"cut-query-from-round-needs-arg",
     [](const GivenOptions &g) {
       return eachNeeds(
           !g.unroll.cutQueryArgs.empty() || (checksCuts(g) && g.reach.on()),
           "--x-cut-query-arg", {used(g.unroll.cutQueryFromRound)});
     }},
    {"unroll-bounds-need-unroll",
     [](const GivenOptions &g) {
       return refuse(
           (!g.unroll.at.empty() || !g.unroll.boundsFile.empty()) &&
               !given(g.unroll.bound),
           "--unroll-at and --unroll-bounds need --unroll (the bound of "
           "the loops they do not name; there is no default)");
     }},
    {"cut-check-check-job",
     [](const GivenOptions &g) {
       RuleErrors errors;
       if (checksCuts(g))
         for (const llvm::cl::opt<bool> *job :
              {&g.checks.align, &g.checks.ptrIndex, &g.checks.shadowStart})
           if (*job)
             errors.push_back(cutCheckNotWith(
                 "--" + job->ArgStr,
                 "not composed: the job instruments the program inside the "
                 "lowering, and no cut query is made there (no use yet)"));
       return errors;
     },
     "unroll.cut-check-job"},
    {"cut-check-assume-asserts",
     [](const GivenOptions &g) {
       return refuse(
           checksCuts(g) && g.checks.ptrIndexAssumeAsserts,
           cutCheckNotWith(
               "--check-ptr-index-assume-asserts",
               "a diagnostic, never a discharge: no answer for the cut "
               "check to extend past the bound"));
     },
     "unroll.cut-check-job"},
    // --unroll-check-cuts refuses it itself, the rule above
    {"assume-asserts-needs-check-ptr-index",
     [](const GivenOptions &g) {
       return eachNeeds(g.checks.ptrIndex || checksCuts(g), "--check-ptr-index",
                        {used(g.checks.ptrIndexAssumeAsserts)});
     }},
    {"cut-check-range-fold",
     [](const GivenOptions &g) {
       return refuse(
           checksCuts(g) && g.lower.rangeFold == RangeFoldMode::Check,
           cutCheckNotWith(
               "--range-fold=check",
               "its answer is about the folds of the unrolled program's own "
               "lowering, not about executions past the bound: nothing rests "
               "on the bound"));
     },
     "unroll.cut-check-job"},
    {"cut-check-companion",
     [](const GivenOptions &g) {
       return refuse(
           checksCuts(g) && g.memory.ptrCompanion == CompanionMode::Check,
           cutCheckNotWith(
               "--ptr-companion=check",
               "its property is in the encoding (the split pointer loads), "
               "not in a program a cut query can be made of"));
     },
     "unroll.cut-check-job"},
    {"cut-check-reach-kinds",
     [](const GivenOptions &g) {
       ReachKinds kinds;
       std::string error;
       const bool without = checksCuts(g) && g.reach.parseKinds(kinds, error) &&
                            kinds.any() && !kinds.checks;
       return refuse(
           without,
           cutCheckNotWith(
               "--reach=" + kinds.text(),
               "a cut is a check target (its sea.unreachable), and the "
               "lowering merges a cut into a block with other ops; --reach "
               "with kind checks has every cut as a target"));
     },
     "unroll.cut-check-job"},
    {"cut-check-reach-only",
     [](const GivenOptions &g) {
       return refuse(checksCuts(g) && g.reach.on() && !g.reach.only.empty(),
                     cutCheckNotWith("--reach-only",
                                     "every cut must be a target of the run"));
     },
     "unroll.cut-check-job"},
    {"cut-check-reach-fold-facts",
     [](const GivenOptions &g) {
       return refuse(
           checksCuts(g) && g.reach.on() && g.reach.foldFacts,
           cutCheckNotWith(
               "--reach-fold-facts",
               "sea-prune-edges turns the edge into a cut into an assume (a "
               "cut reaches no assert), so a reachable cut would leave the "
               "targets"));
     },
     "unroll.cut-check-job"},
    {"cut-check-reach-programs",
     [](const GivenOptions &g) {
       return refuse(
           checksCuts(g) && g.reach.on() && !g.reach.programs.empty(),
           cutCheckNotWith("--reach-programs",
                           "it writes programs and answers no target"));
     },
     "unroll.cut-check-job"},
    {"cut-check-no-answer",
     [](const GivenOptions &g) {
       RuleErrors errors;
       const std::pair<bool, const char *> options[] = {
           {g.smt2.vcgenOnly, "--vcgen-only"},
           {g.smt2.smt2, "--smt2"},
           {g.smt2.terms, "--terms"},
           {g.split.parts() || g.split.candidates, "--split*"}};
       for (auto [on, name] : options)
         if (checksCuts(g) && on)
           errors.push_back(
               cutCheckNotWith(name, "no answer to check the cuts after"));
       return errors;
     },
     "unroll.cut-check-job"},
    {"cut-query-options-reach",
     [](const GivenOptions &g) {
       return refuse(checksCuts(g) && g.reach.on() &&
                         (!g.unroll.cutQueryArgs.empty() ||
                          given(g.unroll.cutQueryFromRound)),
                     "--x-cut-query-arg / --x-cut-query-from-round: under "
                     "--reach there is no cut query job");
     }},
    // the cut query's job is a safety job: no job of its own (the test hook
    // must not bring one in: it would drop the cut asserts)
    {"cut-query-options-job",
     [](const GivenOptions &g) {
       RuleErrors errors;
       if (checksCuts(g) && !g.reach.on())
         for (llvm::StringRef t : g.unroll.cutQueryArgs) {
           auto [name, value] = t.ltrim('-').split('=');
           const bool job =
               name == "check-inb" || name == "check-align" ||
               name == "check-ptr-index" || name == "check-shadow-start" ||
               name == "check-ptr-index-assume-asserts" || name == "reach" ||
               ((name == "range-fold" || name == "ptr-companion") &&
                value == "check");
           const bool off = value == "false" || value == "0" || value == "off";
           if (job && !off)
             errors.push_back(("--unroll-check-cuts: the cut query's job is a "
                               "safety job; '" +
                               t + "' would replace its cut asserts")
                                  .str());
         }
       return errors;
     }},
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_LOWERRULES_H
