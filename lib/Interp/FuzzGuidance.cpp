// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- FuzzGuidance.cpp - the coverage of fuzz trials ---------------------===//
//
// See FuzzGuidance.h and docs/design/FuzzGuidance.md, section 7.
//
//===----------------------------------------------------------------------===//

#include "sea/Interp/FuzzGuidance.h"

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/bit.h"

#include <algorithm>

namespace sea {

/// Whether predicate `p` holds on a difference in bucket `k`.
static bool bucketOutcome(ICmpPredicate p, unsigned k) {
  int sign = k < 3 ? -1 : k == 3 ? 0 : 1;
  switch (p) {
  case ICmpPredicate::eq:
    return sign == 0;
  case ICmpPredicate::ne:
    return sign != 0;
  case ICmpPredicate::slt:
  case ICmpPredicate::ult:
    return sign < 0;
  case ICmpPredicate::sle:
  case ICmpPredicate::ule:
    return sign <= 0;
  case ICmpPredicate::sgt:
  case ICmpPredicate::ugt:
    return sign > 0;
  case ICmpPredicate::sge:
  case ICmpPredicate::uge:
    return sign >= 0;
  }
  llvm_unreachable("unknown predicate");
}

class FuzzGuidance::Impl {
public:
  Impl(const FuzzMap &map, FuzzGuidanceOptions options)
      : map(map), options(options), blockSeen(map.blocks.size(), 0),
        edgeSeen(map.edges.size(), 0), assumeSeen(map.gates.size(), 0) {
    for (const FuzzMap::Gate &m : map.gates) {
      gates.push_back({});
      FuzzGateStats &g = gates.back();
      g.op = m.op;
      g.beforeAssertFalse = m.beforeAssertFalse;
      g.cmp = m.cmp;
      g.negated = m.negated;
    }
    for (const FuzzMap::Cmp &c : map.cmps) {
      cmps.push_back({});
      cmps.back().op = c.op;
      cmps.back().role = c.role;
    }
  }

  const FuzzMap &map;
  FuzzGuidanceOptions options;
  /// the blocks, edges and assumes reached (by FuzzMap id), and their
  /// numbers
  std::vector<uint8_t> blockSeen, edgeSeen, assumeSeen;
  unsigned blocksHit = 0, edgesHit = 0, assumesPassed = 0;
  /// the distinct path hashes (kFuzzPathCap)
  llvm::DenseSet<uint64_t> paths;
  bool pathsCapped = false;
  /// per gate and per comparison, as FuzzReport has them (the mcmc counts
  /// of a gate stay 0: the strategy's)
  std::vector<FuzzGateStats> gates;
  std::vector<FuzzCmpStats> cmps;
  unsigned cmpBucketsHit = 0;
  /// the frontier (FuzzReport), and the deepest of a kept trial
  /// (FuzzKeep::kKeepFrontier)
  unsigned deepest = 0, corpusFrontier = 0;
  uint64_t deepestTrial = 0, frontierSum = 0;
  RunStatus deepestStatus = RunStatus::Halted;
  std::optional<unsigned> deepestGate;
  uint64_t blockedBeforeAssertFalse = 0;
  /// the trials absorbed
  uint64_t trials = 0;
};

FuzzGuidance::FuzzGuidance(const FuzzMap &map, FuzzGuidanceOptions options)
    : impl(std::make_unique<Impl>(map, options)) {}

FuzzGuidance::~FuzzGuidance() = default;

FuzzTrialFeedback FuzzGuidance::absorb(const FuzzTrace &trace,
                                       const FuzzTrialEnd &end) {
  Impl &s = *impl;
  assert(trace.map == &s.map && "a trace of another map");
  FuzzTrialFeedback fb;
  ++s.trials;
  // the edges in first-taken order; a block's first entry is by the first
  // edge into it that the trial took
  for (uint32_t i = 0; i < trace.edgesTouched; ++i) {
    unsigned e = trace.edgeOrder[i], to = trace.edgeTo[e];
    if (!s.blockSeen[to]) {
      s.blockSeen[to] = 1;
      ++s.blocksHit;
      fb.newBlocks.push_back(to);
    }
    if (!s.edgeSeen[e]) {
      s.edgeSeen[e] = 1;
      ++s.edgesHit;
      fb.newEdges.push_back(e);
    }
  }
  // the assumes passed: each gate's passes count once per trial; the
  // frontier is their number
  for (uint32_t i = 0; i < trace.gatesTouched; ++i) {
    unsigned g = trace.gateOrder[i];
    ++s.gates[g].passed;
    if (!s.assumeSeen[g]) {
      s.assumeSeen[g] = 1;
      ++s.assumesPassed;
      fb.newAssumes.push_back(g);
    }
  }
  fb.frontier = trace.gatesTouched;
  if (s.options.cmpCoverage)
    for (uint32_t i = 0; i < trace.cmpsTouched; ++i) {
      unsigned slot = trace.cmpOrder[i];
      uint64_t &n = s.cmps[slot / kCmpBuckets].counts[slot % kCmpBuckets];
      if (n == 0) {
        ++s.cmpBucketsHit;
        ++fb.newCmpBuckets;
      }
      n += trace.cmpCount[slot];
    }
  if (!s.paths.contains(trace.pathHash)) {
    if (s.paths.size() < kFuzzPathCap) {
      s.paths.insert(trace.pathHash);
      fb.newPath = true;
    } else {
      s.pathsCapped = true;
    }
  }
  s.frontierSum += fb.frontier;
  fb.newDeepest = fb.frontier > s.deepest;
  if (fb.newDeepest || s.trials == 1) {
    s.deepest = fb.frontier;
    s.deepestTrial = s.trials;
    s.deepestStatus = end.status;
    s.deepestGate = end.gate;
  }
  if (end.gate) {
    fb.gate = end.gate;
    FuzzGateStats &g = s.gates[*end.gate];
    ++g.blocked;
    // the branch distance: the flip distance of the comparison's last
    // evaluation in this trial (the gate blocked, so the predicate it
    // needed did not hold there, whatever its negation)
    if (s.options.cmpCoverage && g.cmp && trace.flipSeen[*g.cmp]) {
      uint64_t d = trace.flipDistance[*g.cmp];
      fb.distance = d;
      ++g.distanceRuns;
      if (!g.bestDistance || d < *g.bestDistance)
        g.bestDistance = d;
    }
    s.blockedBeforeAssertFalse += g.beforeAssertFalse;
  }
  // the keep rule (FuzzKeep): the reasons this trial has, of those asked
  // for
  if (!fb.newBlocks.empty() || !fb.newEdges.empty() || !fb.newAssumes.empty())
    fb.keep |= kKeepBlocks;
  if (fb.newCmpBuckets)
    fb.keep |= kKeepCmp;
  if (fb.frontier > s.corpusFrontier)
    fb.keep |= kKeepFrontier;
  fb.keep &= s.options.keep;
  return fb;
}

void FuzzGuidance::kept(const FuzzTrialFeedback &feedback) {
  impl->corpusFrontier = std::max(impl->corpusFrontier, feedback.frontier);
}

int64_t FuzzGuidance::mcmcDistance(const FuzzTrialFeedback &feedback) {
  if (!feedback.gate)
    return 0;
  if (!feedback.distance)
    return kMcmcUnknownDistance;
  return 64 - llvm::countl_zero(*feedback.distance);
}

int64_t FuzzGuidance::mcmcCost(unsigned frontier, int64_t distance) const {
  return kMcmcLevelWeight * (int64_t(impl->deepest) - int64_t(frontier)) +
         distance;
}

void FuzzGuidance::fillReport(FuzzReport &report) const {
  const Impl &s = *impl;
  report.blocksTotal = s.map.blocks.size();
  report.blocksHit = s.blocksHit;
  report.edgesHit = s.edgesHit;
  report.assumesPassed = s.assumesPassed;
  report.assumesTotal = report.assumesBeforeAssertFalse = 0;
  for (const FuzzMap::Gate &g : s.map.gates) {
    report.assumesTotal += g.assume;
    report.assumesBeforeAssertFalse += g.beforeAssertFalse;
  }
  report.coveredBlocks.clear();
  for (auto [id, seen] : llvm::enumerate(s.blockSeen))
    if (seen)
      report.coveredBlocks.push_back(id);
  report.coveredEdges.clear();
  for (auto [id, seen] : llvm::enumerate(s.edgeSeen))
    if (seen)
      report.coveredEdges.push_back(id);
  report.coveredAssumes.clear();
  for (auto [id, seen] : llvm::enumerate(s.assumeSeen))
    if (seen)
      report.coveredAssumes.push_back(id);
  report.paths = s.paths.size();
  report.pathsCapped = s.pathsCapped;
  report.pathHashes.assign(s.paths.begin(), s.paths.end());
  llvm::sort(report.pathHashes);
  // the gates: every field but the strategy's mcmc counts
  report.gates.resize(s.gates.size());
  for (auto [g, from] : llvm::zip(report.gates, s.gates)) {
    uint64_t moves = g.mcmcMoves, improved = g.mcmcImproved;
    g = from;
    g.mcmcMoves = moves;
    g.mcmcImproved = improved;
  }
  // the gates that blocked trials: most first, then program order (a
  // gate's id is its position in the walk of the program)
  report.blocked.clear();
  for (const FuzzGateStats &g : s.gates)
    if (g.blocked)
      report.blocked.push_back({g.op, g.blocked});
  llvm::stable_sort(report.blocked, [](const auto &a, const auto &b) {
    return a.second > b.second;
  });
  report.blockedBeforeAssertFalse = s.blockedBeforeAssertFalse;
  // the comparisons, and the totals derived from the bucket counts
  report.cmps = s.cmps;
  report.cmpBucketsHit = s.cmpBucketsHit;
  report.cmpsReached = report.cmpOutcomesHit = 0;
  for (auto [id, c] : llvm::enumerate(report.cmps)) {
    ICmpPredicate p = s.map.cmps[id].pred;
    bool any = false;
    for (unsigned k = 0; k < kCmpBuckets; ++k)
      if (c.counts[k]) {
        any = true;
        (bucketOutcome(p, k) ? c.sawTrue : c.sawFalse) = true;
      }
    report.cmpsReached += any;
    report.cmpOutcomesHit += c.sawTrue + c.sawFalse;
  }
  report.frontierDeepest = s.deepest;
  report.frontierTrial = s.deepestTrial;
  report.frontierStatus = s.deepestStatus;
  report.frontierGate = s.deepestGate;
  report.frontierSum = s.frontierSum;
}

void FuzzGuidance::fillProgress(FuzzProgress &progress) const {
  const Impl &s = *impl;
  progress.blocksHit = s.blocksHit;
  progress.edgesHit = s.edgesHit;
  progress.assumesPassed = s.assumesPassed;
  progress.paths = s.paths.size();
  progress.pathsCapped = s.pathsCapped;
  progress.frontier = s.deepest;
  progress.cmpBuckets = s.cmpBucketsHit;
}

} // namespace sea
