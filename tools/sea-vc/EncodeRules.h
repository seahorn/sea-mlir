// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- EncodeRules.h - rules of the encoding and of SeaM --------*- C++ -*-===//
//
// The conditions on the options of the VC's encoding, the memory encoding, the
// simplifier, SeaM and its checks and reports (OptionRules.h).
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_ENCODERULES_H
#define SEA_VC_TOOL_ENCODERULES_H

#include "GivenOptions.h"

namespace sea::vcrun {

inline constexpr OptionRule encodeRules[] = {
    {"model-trail-out-stdout",
     [](const GivenOptions &g) {
       return refuse(g.encode.modelTrailOut == "-",
                     "--model-trail-out needs a file (stdout is the report)");
     }},
    {"canonical-sums-neg",
     [](const GivenOptions &g) {
       return refuse(given(g.encode.canonicalSumsNeg) &&
                         !g.encode.canonicalSums,
                     "--vc-canonical-sums-neg needs --vc-canonical-sums");
     }},
    {"canonical-sums-eq",
     [](const GivenOptions &g) {
       return refuse(given(g.encode.canonicalSumsEq) && !g.encode.canonicalSums,
                     "--vc-canonical-sums-eq needs --vc-canonical-sums");
     }},
    {"canonical-sums-inner",
     [](const GivenOptions &g) {
       return refuse(given(g.encode.canonicalSumsInner) &&
                         !g.encode.canonicalSums,
                     "--vc-canonical-sums-inner needs --vc-canonical-sums");
     }},
    {"canonical-sums-defs",
     [](const GivenOptions &g) {
       return refuse(g.encode.canonicalSums && g.encode.defs != VcDefs::Inline,
                     "--vc-canonical-sums is not combined with --vc-defs: "
                     "the canonical form flattens the nested and named sums "
                     "(docs/design/CanonicalSums.md)");
     }},
    {"join-cases",
     [](const GivenOptions &g) {
       return refuse(
           g.encode.joinCases && g.encode.join != JoinEncoding::Ite,
           "--vc-join-cases builds the ite joins: needs --vc-join=ite");
     }},
    {"cases-options",
     [](const GivenOptions &g) {
       return refuse((g.encode.casesReorder || g.encode.casesDropDefault) &&
                         !g.encode.joinCases,
                     "--vc-cases-reorder and --vc-cases-drop-default rearrange "
                     "cases joins: need --vc-join-cases");
     }},
    {"seam-options-need-seam",
     [](const GivenOptions &g) {
       return refuse(
           !g.seam.seam &&
               (!g.seam.premises || given(g.seam.outOfObject) ||
                !g.seam.rowExpand || !g.seam.rowGroup || !g.seam.shadowIndex ||
                !g.seam.cancelNeg || !g.seam.shadowKeyIn ||
                !g.seam.shadowKeyAligned || !g.seam.shadowKeyCopy ||
                g.seam.checkInbPremise || !g.seam.layout || !g.seam.arm ||
                !g.seam.pruneSize0 || g.seam.wide || g.seam.wideIteOpen ||
                !g.seam.leafSplit || g.seam.leafSplitPartial ||
                g.seam.pullIndex || given(g.seam.offsetLeaves) ||
                g.seam.resolveIteNodes || g.seam.pullConcat ||
                given(g.seam.congruence) ||
                g.memory.ptrCompanion != CompanionMode::Off ||
                !g.seam.storeMap || !g.seam.simplify),
           "--seam-premises, --seam-out-of-object, --seam-row-expand, "
           "--seam-row-group, --seam-shadow-index, --seam-cancel-neg, "
           "--seam-shadow-key-in, --seam-shadow-key-aligned, "
           "--seam-shadow-key-copy, "
           "--seam-check-inb-premise, --seam-layout, --seam-prune-size0, "
           "--seam-wide, --seam-wide-ite-open, --seam-leaf-split, "
           "--seam-leaf-split-partial, --seam-offset-leaves, "
           "--seam-arm, --seam-pull-index, --seam-resolve-ite-nodes, "
           "--seam-pull-concat, --seam-congruence, --ptr-companion, "
           "--seam-store-map and "
           "--seam-simplify need "
           "--seam");
     }},
    {"seam-terms-need-seam",
     [](const GivenOptions &g) {
       return eachNeeds(g.seam.seam, "--seam",
                        {anyValue(g.seam.boxSet), used(g.seam.stride)});
     }},
    {"seam-wide-ite-open-needs-wide",
     [](const GivenOptions &g) {
       return eachNeeds(!g.seam.seam || g.seam.wide, "--seam-wide",
                        {used(g.seam.wideIteOpen)});
     }},
    {"seam-leaf-split-partial-needs-split",
     [](const GivenOptions &g) {
       return eachNeeds(!g.seam.seam || g.seam.leafSplit, "--seam-leaf-split",
                        {used(g.seam.leafSplitPartial)});
     }},
    {"seam-words-needs-seam",
     [](const GivenOptions &g) {
       return refuse(g.seam.words != WordsMode::Off && !g.seam.seam,
                     "--seam-words needs --seam");
     }},
    {"words-check-needs-words",
     [](const GivenOptions &g) {
       return refuse(g.seamCheck.wordsCheck && g.seam.words == WordsMode::Off,
                     "--words-check needs --seam-words");
     }},
    {"words-check-limits",
     [](const GivenOptions &g) {
       return eachNeeds(
           g.seamCheck.wordsCheck, "--words-check",
           {used(g.seamCheck.wordsTimeout), used(g.seamCheck.wordsRlimit)});
     }},
    // the rewriter normalizes under --simplify, and under --seam unless
    // --seam-simplify=0 (--simplify with --seam would be ignored)
    {"simplify-with-seam",
     [](const GivenOptions &g) {
       return refuse(
           g.seam.seam && given(g.encode.simplify),
           "--simplify is the normalization without SeaM; --seam has it "
           "on by default (--seam-simplify=0 turns it off)");
     }},
    {"simplify-arrays",
     [](const GivenOptions &g) {
       return refuse(g.encode.simplifyArrays &&
                         (g.seam.seam || !g.encode.simplify),
                     "--simplify-arrays needs --simplify without --seam");
     }},
    {"simplify-ackermann-needs-arrays",
     [](const GivenOptions &g) {
       return needs(g.encode.simplifyAckermann, g.encode.simplifyArrays);
     }},
    {"simplify-ackermann-log",
     [](const GivenOptions &g) {
       return refuse(g.encode.simplifyAckermann &&
                         !g.seamReport.rewriteLog.empty() &&
                         !g.seamReport.rewriteLogArrays,
                     "--simplify-ackermann with --rewrite-log needs "
                     "--rewrite-log-arrays (the step is of the arrays layer)");
     }},
    {"simplify-fixpoint-check",
     [](const GivenOptions &g) {
       return refuse(
           g.encode.simplifyFixpointCheck && !g.normalizes(),
           "--simplify-fixpoint-check needs --simplify (or --seam with "
           "its simplification)");
     }},
    {"lambda-options-need-lambda",
     [](const GivenOptions &g) {
       return eachNeeds(g.memory.lambda(), "--mem=lambda",
                        {{g.memory.lambdaSimplify,
                          given(g.memory.lambdaSimplify) &&
                              g.memory.lambdaSimplify != LambdaSimplify::None},
                         anyValue(g.memory.lambdaSimplifyEvery),
                         used(g.memory.lambdaCheckScopes),
                         used(g.memory.lambdaFinalSimplify)});
     }},
    {"lambda-simplify-every-simplify",
     [](const GivenOptions &g) {
       return eachNeeds(!g.memory.lambda() ||
                            g.memory.lambdaSimplify != LambdaSimplify::None,
                        "--lambda-simplify=z3",
                        {anyValue(g.memory.lambdaSimplifyEvery)});
     }},
    {"lambda-seam",
     [](const GivenOptions &g) {
       return refuse(g.memory.lambda() && (g.seam.seam || g.encode.simplify),
                     "--mem=lambda is an alternative to --seam / --simplify "
                     "(docs/design/Lambda.md): not with them");
     }},
    {"lambda-join",
     [](const GivenOptions &g) {
       return refuse(g.memory.lambda() && g.encode.join != JoinEncoding::Ite,
                     "vc.lambda-join: --mem=lambda needs --vc-join=ite (an "
                     "equality of memories is not specified for lambdas)");
     }},
    {"lambda-solver",
     [](const GivenOptions &g) {
       return refuse(g.memory.lambda() &&
                         g.solve.backend != solver::Backend::Z3,
                     "vc.lambda-unsupported: --mem=lambda needs --solver=z3 "
                     "(the Yices and Bitwuzla marshalers refuse lambdas; the "
                     "arena takes bit-vectors only)");
     }},
    {"fold-top-eqs-reach",
     [](const GivenOptions &g) {
       return refuse(g.encode.foldTopEqs && g.reach.on(),
                     "--vc-fold-top-eqs: not with --reach (its targets are "
                     "block guards the trail may eliminate)");
     }},
    {"fold-top-eqs-ack-relax",
     [](const GivenOptions &g) {
       return refuse(g.encode.foldTopEqs && g.ack.relaxGiven(),
                     "--vc-fold-top-eqs: not with --ack-relax (its rounds "
                     "rebuild the lowered query)");
     }},
    {"fold-top-eqs-simplify",
     [](const GivenOptions &g) {
       return refuse(g.encode.foldTopEqs && !g.normalizes(),
                     "--vc-fold-top-eqs needs --simplify (on under --seam): "
                     "the substituted query is simplified again");
     }},
    {"fold-test-hooks",
     [](const GivenOptions &g) {
       return eachNeeds(g.foldsTopEqs(),
                        llvm::Twine("the fold of --vc-fold-top-eqs "
                                    "(vc.fold-top-eqs-status: ") +
                            g.foldTopEqsStatus() + ")",
                        {used(g.encode.foldTopEqsNoBaseSkip),
                         used(g.encode.modelTrailPlantSkip)});
     }},
    {"model-trail-out-fold",
     [](const GivenOptions &g) {
       return refuse(
           !g.encode.modelTrailOut.empty() && !g.foldsTopEqs(),
           llvm::Twine("--model-trail-out needs the fold of "
                       "--vc-fold-top-eqs (vc.fold-top-eqs-status: ") +
               g.foldTopEqsStatus() + ")");
     }},
    {"fold-concat-ite-fold",
     [](const GivenOptions &g) {
       return refuse(
           given(g.encode.foldConcatIte) && !g.foldsTopEqs(),
           llvm::Twine("--vc-fold-concat-ite needs the fold of "
                       "--vc-fold-top-eqs (vc.fold-top-eqs-status: ") +
               g.foldTopEqsStatus() + ")");
     }},
    {"seam-stats",
     [](const GivenOptions &g) {
       return refuse(g.seamReport.stats && !g.seam.seam && !g.encode.simplify,
                     "--seam-stats needs --seam or --simplify");
     }},
    {"eq-audit-value",
     [](const GivenOptions &g) {
       unsigned n = 0;
       return refuse(!SeamCheckOptions::parseSample(g.seamCheck.eqAudit, n),
                     "--eq-audit=N needs a number");
     }},
    {"eq-audit-options",
     [](const GivenOptions &g) {
       return eachNeeds(g.seamCheck.auditOn(), "--eq-audit",
                        {used(g.seamCheck.eqAuditTimeout),
                         used(g.seamCheck.eqAuditRlimit),
                         used(g.seamCheck.eqAuditShapes)});
     }},
    {"eq-audit-needs-seam",
     [](const GivenOptions &g) {
       return refuse(g.seamCheck.auditOn() && !g.seam.seam,
                     "--eq-audit needs --seam");
     }},
    {"seam-trail-needs-seam",
     [](const GivenOptions &g) {
       return refuse(
           (!g.seamReport.trail.empty() || !g.seamReport.trace.empty() ||
            g.seamCheck.checkOn()) &&
               !g.seam.seam && !g.encode.simplify,
           "--seam-trail, --seam-trace and --seam-check need --seam or "
           "--simplify");
     }},
    {"rewrite-log-simplify",
     [](const GivenOptions &g) {
       return refuse(!g.seamReport.rewriteLog.empty() &&
                         (g.seam.seam || !g.encode.simplify),
                     "--rewrite-log needs --simplify without --seam (SeaM's "
                     "rewriting keeps its own trail, --seam-trail)");
     }},
    {"rewrite-log-arrays-needs-log",
     [](const GivenOptions &g) {
       return eachNeeds(!g.seamReport.rewriteLog.empty(), "--rewrite-log",
                        {used(g.seamReport.rewriteLogArrays)});
     }},
    {"rewrite-log-one-query",
     [](const GivenOptions &g) {
       return refuse(!g.seamReport.rewriteLog.empty() &&
                         (g.reach.on() || g.split.parts() ||
                          g.split.candidates || g.checks.inb ||
                          g.checks.splitAsserts || g.unroll.checkCuts ||
                          g.memory.lambda()),
                     "--rewrite-log writes one log per process: not with "
                     "--reach, --split*, --check-inb, --split-asserts, "
                     "--unroll-check-cuts or --mem=lambda");
     }},
    {"seam-trail-text",
     [](const GivenOptions &g) {
       return refuse(g.seamReport.trailText && g.seamReport.trail.empty(),
                     "--seam-trail-text needs --seam-trail");
     }},
    {"seam-check-cost",
     [](const GivenOptions &g) {
       return refuse(g.seamCheck.cost && !g.seamCheck.checkOn(),
                     "--seam-check-cost needs --seam-check");
     }},
    {"seam-check-limits",
     [](const GivenOptions &g) {
       return eachNeeds(g.seamCheck.checkOn(), "--seam-check",
                        {used(g.seamCheck.timeout), used(g.seamCheck.rlimit)});
     }},
    {"rewriter-test-hooks",
     [](const GivenOptions &g) {
       return eachNeeds(
           g.seam.seam || g.encode.simplify, "--seam or --simplify",
           {used(g.seamCheck.plantBug), used(g.seamCheck.ruleLimit)});
     }},
    {"print-options",
     [](const GivenOptions &g) {
       return eachNeeds(g.replay.print != PrintMode::Off,
                        "--print=lines or tree",
                        {used(g.replay.printLimit), used(g.replay.printLocs)});
     }},
    {"uf-instance-warnings",
     [](const GivenOptions &g) {
       return eachNeeds(
           g.uf.instantiate != UfInstantiate::None, "--uf-instantiate=unary",
           {used(g.uf.instancesWarn), used(g.uf.instanceSizeWarn)});
     }},
    {"seam-check-value",
     [](const GivenOptions &g) {
       unsigned n = 0;
       return refuse(!SeamCheckOptions::parseSample(g.seamCheck.check, n),
                     "--seam-check=N needs a number");
     }},
    {"seam-plant-bug-value",
     [](const GivenOptions &g) {
       return refuse((g.seam.seam || g.encode.simplify) &&
                         !g.seamCheck.plantBug.empty() &&
                         g.seamCheck.plantBug != "sub.const" &&
                         g.seamCheck.plantBug != "row.store-hit",
                     "--seam-plant-bug: sub.const or row.store-hit");
     }},
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_ENCODERULES_H
