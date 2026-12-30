// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#pragma once
// Policies over the rule engine (Machine.hh) beside PortScheduler
// (docs/design/Arena.md, "DAG-aware scheduler"):
//  - DagScheduler: the port's node order and rule priorities; an admissible
//    candidate of a never-raises or enabler-only rule that comes first
//    fires as in the port; otherwise every candidate at the node is costed
//    (shadow build) and the policy takes the admissible one of highest
//    gain, ties by rule priority. Admissible: the step lowers the engine's
//    potential (Machine.hh, Potential), and a cost-gated one has gain >= 0.
//    Groups (multi-root rules) are chosen by gain, ties by (rank, order
//    key, rule priority) of their first root, overlapping ones skipped by
//    the engine.
//  - RejectScheduler: the port's order, every candidate rejected (the
//    no-trace property: the log has no e step, the Expr is the input).
// A policy sees the arena read-only and returns indices into the engine's
// candidate list: it chooses which steps occur, never what a step says.
#include "sea/Expr/Arena/Machine.hh"

#include "llvm/ADT/StringRef.h"

#include <memory>
#include <optional>

namespace expr {
namespace arena {
namespace rw {

/// The queue's tie order when none is asked for (the one place to change it).
constexpr PortScheduler::Ties kDefaultTies = PortScheduler::Ties::Id;

/// The deferral of AC chains under the dag policy (Rewriter::setDefer) when
/// none is asked for: every AC operator; the level is untuned (the one place
/// to change it; docs/design/Arena.md, "Deferral of AC chains"). The port and
/// reject policies defer nothing.
constexpr unsigned kDefaultDefer = 2;

/// The scheduler switches of a run (--arena-no-revisit,
/// --arena-no-fanout-revisit, --arena-no-lookahead,
/// --arena-no-group-fixpoint, --arena-defer,
/// --arena-ties; each tool has a subset).
struct SchedTuning {
  bool revisit = true;                        ///< Rewriter::setRevisit
  bool fanoutRevisit = true;                  ///< Rewriter::setFanoutRevisit
  bool lookahead = kDefaultLookahead;         ///< Rewriter::setLookahead
  bool groupFixpoint = kDefaultGroupFixpoint; ///< Rewriter::setGroupFixpoint
  /// Rewriter::setDefer (0, 1, 2); not set: the policy's own
  /// (Scheduler::defaultDefer)
  std::optional<unsigned> defer;
  PortScheduler::Ties ties = kDefaultTies; ///< DagScheduler's tie order
  /// runArena: the mffc.users probe cache kept across its size phases
  /// (Rewriter::takeProbes); off: each phase starts with none
  bool keepProbes = true;
};
bool parseTies(llvm::StringRef s, PortScheduler::Ties &t);
const char *tiesName(PortScheduler::Ties t);

/// The DAG-aware policy (with bvSliceDag()).
class DagScheduler final : public Scheduler {
public:
  /// rank ties by id (default), by the term order or by the term-ordered
  /// walk (opt-in)
  explicit DagScheduler(PortScheduler::Ties t = kDefaultTies) : m_port(t) {}
  void start(const Arena &A) override { m_port.start(A); }
  void restrictStart(const std::vector<NodeId> *only) override {
    m_port.restrictStart(only);
  }
  NodeId next(const Arena &A) override { return m_port.next(A); }
  void candidates(const Arena &A, const RuleSet &rules, NodeId n,
                  llvm::SmallVectorImpl<unsigned> &out) override {
    m_port.candidates(A, rules, n, out);
  }
  bool accept(const Arena &, const RuleDef &, const Candidate &,
              NodeId) override {
    return false; // not called: costs() is true
  }
  void normal(const Arena &A, NodeId n) override { m_port.normal(A, n); }
  void added(const Arena &A, NodeId n) override { m_port.added(A, n); }
  void woken(const Arena &A, NodeId n) override { m_port.woken(A, n); }
  void replacing(const Arena &A, NodeId n, NodeId out) override {
    m_port.replacing(A, n, out);
  }
  std::pair<const char *, uint32_t> staleId(uint32_t rows) const override {
    return m_port.staleId(rows);
  }
  uint64_t rankVisits() const { return m_port.rankVisits(); }
  /// a fanout guard (a private argument) may hold now: wake the users
  void fanoutDropped(const Arena &A, NodeId n) override;

  unsigned defaultDefer() const override { return kDefaultDefer; }

  bool costs() const override { return true; }
  bool enough(const Arena &A, const RuleSet &rules,
              llvm::ArrayRef<CandidateView> seen) override;
  int choose(const Arena &A, const RuleSet &rules,
             llvm::ArrayRef<CandidateView> cands) override;
  bool wantsGroups() const override { return true; }
  void chooseGroups(const Arena &A, const RuleSet &rules,
                    llvm::ArrayRef<CandidateView> groups,
                    llvm::SmallVectorImpl<unsigned> &out) override;
  bool admit(const Arena &A, const RuleSet &rules,
             const CandidateView &c) override;
  /// a cost-gated rule at a negative gain: never admitted (admit)
  bool rejectsByGain(const RuleSet &rules, unsigned rule,
                     int64_t gain) const override;

private:
  /// the queue, ties as asked (docs/design/Arena.md, "Term-order ties in
  /// the queue")
  PortScheduler m_port;
};

/// Every candidate rejected, in the port's order.
class RejectScheduler final : public Scheduler {
public:
  uint64_t offered = 0;
  void start(const Arena &A) override { m_port.start(A); }
  NodeId next(const Arena &A) override { return m_port.next(A); }
  void candidates(const Arena &A, const RuleSet &rules, NodeId n,
                  llvm::SmallVectorImpl<unsigned> &out) override {
    m_port.candidates(A, rules, n, out);
  }
  bool accept(const Arena &, const RuleDef &, const Candidate &,
              NodeId) override {
    ++offered;
    return false;
  }
  void normal(const Arena &A, NodeId n) override { m_port.normal(A, n); }
  void added(const Arena &A, NodeId n) override { m_port.added(A, n); }
  void woken(const Arena &A, NodeId n) override { m_port.woken(A, n); }
  std::pair<const char *, uint32_t> staleId(uint32_t rows) const override {
    return m_port.staleId(rows);
  }

private:
  PortScheduler m_port;
};

/// The policies by name: port (PortScheduler on bvSlice), dag (DagScheduler
/// on bvSliceDag), reject (RejectScheduler on bvSlice).
enum class Policy { Port, Dag, Reject };
bool parsePolicy(llvm::StringRef s, Policy &p);
const char *policyName(Policy p);
const RuleSet &rulesFor(Policy p);
std::unique_ptr<Scheduler>
makeScheduler(Policy p, PortScheduler::Ties ties = kDefaultTies);

} // namespace rw
} // namespace arena
} // namespace expr
