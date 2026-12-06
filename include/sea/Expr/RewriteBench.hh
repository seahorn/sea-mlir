// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- RewriteBench.hh - timing of the bit-vector normalization -----------===//
//
// The baseline measurement of the bit-vector / Boolean normalization
// (BvRules.hh, the rules of `sea-vc --simplify`) on one term: a fresh
// SeaMRewriter with the options of `--simplify` without `--seam` (no memory
// rules, no premise) rewrites the term several times, each run with a fresh
// rewriter and cache, and the counters of the first run are reported with
// the times of all runs. Used by `sea-vc --x-rewrite-bench=N` (the solver's
// query at the boundary) and by `sea-rewrite-bench` (synthetic families and
// SMT-LIB files). docs/design/Arena.md, "Measurement drivers".
//
// Measurement only: the term is not changed and the caller's rewriter is
// not touched. The node ids of the term are those of the caller's factory
// (the AC order of BvRules is by id), so the input must be the caller's own
// DAG, not a re-parsed copy, for the counters to mean what they mean in the
// pipeline.
//
//===----------------------------------------------------------------------===//

#ifndef SEA_EXPR_REWRITEBENCH_HH
#define SEA_EXPR_REWRITEBENCH_HH

#include "sea/Expr/Expr.hh"
#include "sea/Expr/ScopedMarks.hh"
#include "sea/Expr/SeaMRules.hh"
#include "sea/Support/Timer.h"

#include "llvm/ADT/SmallVector.h"
#include "llvm/Support/Format.h"
#include "llvm/Support/raw_ostream.h"

#include <algorithm>
#include <map>
#include <string>
#include <sys/resource.h>
#include <vector>

namespace expr {
namespace rwbench {

/// The standalone tool's options (`sea-rewrite-bench`, no sea-vc options):
/// the SeaMOptions struct defaults through plainSimplifyOptions(base)
/// (SeaMRules.hh). `sea-vc --x-rewrite-bench` passes its own `seamOpts`
/// through the same function instead, as SeaOpSem does for `--simplify`.
inline SeaMOptions plainSimplifyOptions() {
  return plainSimplifyOptions(SeaMOptions());
}

/// Distinct nodes of a DAG, in total and per operator name (the counts of
/// `sea-vc --dag-stats`).
struct OpCounts {
  size_t total = 0;
  /// the sum of the arities of the distinct nodes (an n-ary bvadd counts n:
  /// flattening a shared sum grows this, not the node count)
  size_t edges = 0;
  std::map<std::string, size_t> perOp;
};

inline OpCounts opCounts(const Expr &root) {
  OpCounts c;
  ScopedExprSet seen(root->efac(), "rwbench");
  llvm::SmallVector<ENode *> stack{root.get()};
  while (!stack.empty()) {
    ENode *n = stack.pop_back_val();
    if (!seen.insert(n))
      continue;
    ++c.total;
    ++c.perOp[n->op().name()];
    c.edges += n->arity();
    for (auto it = n->args_begin(), end = n->args_end(); it != end; ++it)
      stack.push_back(*it);
  }
  return c;
}

struct Result {
  /// wall seconds of rewrite() per run (the rewriter's construction and
  /// destruction are not counted)
  std::vector<double> seconds;
  /// the counters of the first run (later runs may differ: the factory keeps
  /// the first run's nodes and their ids; `deterministic` says whether they
  /// did)
  RewriteStats stats;
  /// nodes the factory made during the first run
  unsigned nodesMade = 0;
  /// entries of the first run's cache
  size_t cacheEntries = 0;
  OpCounts before, after;
  /// a fresh rewriter run on the output: its rule firings (0: the output
  /// is a normal form of the rules) and its seconds
  uint64_t fixpointFired = 0;
  double fixpointSeconds = 0;
  /// every run returned the same node
  bool deterministic = true;
  /// the process's peak resident set (KiB) after the runs; whole process,
  /// not the rewriter's own
  long maxRssKb = 0;

  double median() const {
    if (seconds.empty())
      return 0;
    std::vector<double> s = seconds;
    std::sort(s.begin(), s.end());
    const size_t m = s.size() / 2;
    return s.size() % 2 ? s[m] : (s[m - 1] + s[m]) / 2;
  }
  double min() const {
    return seconds.empty() ? 0
                           : *std::min_element(seconds.begin(), seconds.end());
  }
  double max() const {
    return seconds.empty() ? 0
                           : *std::max_element(seconds.begin(), seconds.end());
  }
};

/// Rewrites \p e \p reps times (at least once), each run with a fresh
/// rewriter over \p bases, and returns the measurements. \p out receives the
/// first run's result when not null.
inline Result run(ExprFactory &efac, const BaseRegistry &bases, const Expr &e,
                  unsigned reps, Expr *out = nullptr,
                  SeaMOptions opts = plainSimplifyOptions()) {
  Result r;
  r.before = opCounts(e);
  Expr first;
  for (unsigned k = 0; k < std::max(reps, 1u); ++k) {
    const unsigned made0 = efac.nodesMade();
    Expr res;
    {
      SeaMRewriter rw(efac, bases, opts);
      sea::Stopwatch watch;
      res = rw.simplify(e);
      r.seconds.push_back(watch.seconds());
      if (k == 0) {
        r.stats = rw.stats();
        r.stats.trail = nullptr;
        r.cacheEntries = rw.cache().size();
        r.nodesMade = efac.nodesMade() - made0;
      }
    }
    if (k == 0)
      first = res;
    else if (res != first)
      r.deterministic = false;
  }
  r.after = opCounts(first);
  {
    SeaMRewriter rw(efac, bases, opts);
    sea::Stopwatch watch;
    (void)rw.simplify(first);
    r.fixpointSeconds = watch.seconds();
    r.fixpointFired = rw.stats().rulesFired;
  }
  struct rusage ru;
  if (getrusage(RUSAGE_SELF, &ru) == 0)
    r.maxRssKb = ru.ru_maxrss;
  if (out)
    *out = first;
  return r;
}

/// `<prefix><key>: <value>` lines of \p r (sorted where a map).
inline void print(llvm::raw_ostream &os, const Result &r,
                  llvm::StringRef prefix = "rwbench.") {
  auto secs = [](double s) {
    std::string t;
    llvm::raw_string_ostream ss(t);
    ss << llvm::format("%.6f", s);
    return t;
  };
  os << prefix << "reps: " << r.seconds.size() << "\n";
  os << prefix << "seconds: " << secs(r.median()) << " min=" << secs(r.min())
     << " max=" << secs(r.max())
     << " first=" << secs(r.seconds.empty() ? 0 : r.seconds.front()) << "\n";
  os << prefix << "rule-calls: " << r.stats.ruleCalls << "\n";
  os << prefix << "rules-fired: " << r.stats.rulesFired << "\n";
  os << prefix << "cache-hits: " << r.stats.cacheHits << "\n";
  os << prefix << "cache-inserts: " << r.stats.cacheInserts << "\n";
  os << prefix << "cache-entries: " << r.cacheEntries << "\n";
  os << prefix << "chain-hops: " << r.stats.chainHops << "\n";
  os << prefix << "nodes-made: " << r.nodesMade << "\n";
  os << prefix << "deterministic: " << (r.deterministic ? 1 : 0) << "\n";
  os << prefix << "fixpoint-fired: " << r.fixpointFired
     << " seconds=" << secs(r.fixpointSeconds) << "\n";
  os << prefix << "max-rss-kb: " << r.maxRssKb << "\n";
  os << prefix << "dag-before: " << r.before.total
     << " edges=" << r.before.edges << "\n";
  os << prefix << "dag-after: " << r.after.total << " edges=" << r.after.edges
     << "\n";
  for (const auto &[op, n] : r.before.perOp)
    os << prefix << "op-before: " << op << " " << n << "\n";
  for (const auto &[op, n] : r.after.perOp)
    os << prefix << "op-after: " << op << " " << n << "\n";
  std::vector<std::pair<std::string, uint64_t>> rules;
  for (const auto &kv : r.stats.rules)
    rules.emplace_back(kv.getKey().str(), kv.getValue());
  std::sort(rules.begin(), rules.end());
  for (const auto &[name, n] : rules)
    os << prefix << "rule: " << name << " " << n << "\n";
}

} // namespace rwbench
} // namespace expr

#endif // SEA_EXPR_REWRITEBENCH_HH
