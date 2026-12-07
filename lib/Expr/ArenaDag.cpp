// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- ArenaDag.cpp - the DAG-aware policy over the arena rule engine -----===//
//
// docs/design/Arena.md, "DAG-aware scheduler". include/sea/Expr/Arena/
// DagScheduler.hh has the contract.
//
//===----------------------------------------------------------------------===//

#include "sea/Expr/Arena/DagScheduler.hh"

#include <algorithm>
#include <memory>

namespace expr {
namespace arena {
namespace rw {

void DagScheduler::fanoutDropped(const Arena &A, NodeId n) {
  for (auto [u, slot] : A.users(n)) {
    (void)slot;
    m_port.woken(A, u);
  }
}

bool DagScheduler::admit(const Arena &A, const RuleSet &rules,
                         const CandidateView &c) {
  (void)A;
  // termination: the step lowers the potential (docs/design/Arena.md,
  // "DAG-aware scheduler", "Termination"); a cost-gated rule must not raise
  // the cost either. A bound view (rejectsByGain) has no potential: not
  // admitted.
  if (c.bound || !c.drops())
    return false;
  return rules.rules[c.rule].gate != Gate::CostGated || c.gain >= 0;
}

bool DagScheduler::rejectsByGain(const RuleSet &rules, unsigned rule,
                                 int64_t gain) const {
  // admit() takes a cost-gated candidate only at gain >= 0, and choose()
  // and enough() take only admitted ones
  return rules.rules[rule].gate == Gate::CostGated && gain < 0;
}

bool DagScheduler::enough(const Arena &A, const RuleSet &rules,
                          llvm::ArrayRef<CandidateView> seen) {
  // the port's first match fires unless it is cost-gated or not admissible
  return seen.size() == 1 &&
         rules.rules[seen[0].rule].gate != Gate::CostGated &&
         admit(A, rules, seen[0]);
}

int DagScheduler::choose(const Arena &A, const RuleSet &rules,
                         llvm::ArrayRef<CandidateView> cands) {
  // the admissible candidate of highest gain; ties by rule priority (the
  // candidate order: one node, so rank and term key are equal)
  int best = -1;
  for (size_t i = 0; i < cands.size(); ++i) {
    if (!admit(A, rules, cands[i]))
      continue;
    if (best < 0 || cands[i].gain > cands[best].gain)
      best = int(i);
  }
  return best;
}

void DagScheduler::chooseGroups(const Arena &A, const RuleSet &rules,
                                llvm::ArrayRef<CandidateView> groups,
                                llvm::SmallVectorImpl<unsigned> &out) {
  for (unsigned i = 0; i < groups.size(); ++i)
    if (admit(A, rules, groups[i]))
      out.push_back(i);
  // highest gain first; ties by (rank, term key, rule priority), then the
  // proposal order (stable)
  std::stable_sort(out.begin(), out.end(), [&](unsigned a, unsigned b) {
    const CandidateView &x = groups[a], &y = groups[b];
    if (x.gain != y.gain)
      return x.gain > y.gain;
    if (x.rank != y.rank)
      return x.rank < y.rank;
    if (x.termKey != y.termKey)
      return x.termKey < y.termKey;
    return x.rule < y.rule;
  });
}

bool parsePolicy(llvm::StringRef s, Policy &p) {
  if (s == "port")
    p = Policy::Port;
  else if (s == "dag")
    p = Policy::Dag;
  else if (s == "reject")
    p = Policy::Reject;
  else
    return false;
  return true;
}

const char *policyName(Policy p) {
  switch (p) {
  case Policy::Port:
    return "port";
  case Policy::Dag:
    return "dag";
  case Policy::Reject:
    return "reject";
  }
  return "?";
}

const RuleSet &rulesFor(Policy p) {
  return p == Policy::Dag ? bvSliceDag() : bvSlice();
}

bool parseTies(llvm::StringRef s, PortScheduler::Ties &t) {
  if (s == "id")
    t = PortScheduler::Ties::Id;
  else if (s == "term")
    t = PortScheduler::Ties::Term;
  else if (s == "walk")
    t = PortScheduler::Ties::Walk;
  else
    return false;
  return true;
}

const char *tiesName(PortScheduler::Ties t) {
  switch (t) {
  case PortScheduler::Ties::Id:
    return "id";
  case PortScheduler::Ties::Term:
    return "term";
  case PortScheduler::Ties::Walk:
    return "walk";
  }
  return "?";
}

std::unique_ptr<Scheduler> makeScheduler(Policy p, PortScheduler::Ties ties) {
  switch (p) {
  case Policy::Port:
    return std::make_unique<PortScheduler>();
  case Policy::Dag:
    return std::make_unique<DagScheduler>(ties);
  case Policy::Reject:
    return std::make_unique<RejectScheduler>();
  }
  return nullptr;
}

} // namespace rw
} // namespace arena
} // namespace expr
