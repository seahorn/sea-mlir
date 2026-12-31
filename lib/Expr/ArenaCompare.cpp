// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- ArenaCompare.cpp - the arena BV slice against the current rewriter -===//
//
// docs/design/Arena.md, "The BV slice". include/sea/Expr/Arena/
// ArenaCompare.hh has the contract.
//
//===----------------------------------------------------------------------===//

#include "sea/Expr/Arena/ArenaCompare.hh"

#include "sea/Expr/Arena/ArenaLog.hh"
#include "sea/Expr/Arena/ExprBridge.hh"
#include "sea/Expr/Arena/TermFormat.hh"
#include "sea/Expr/Smt/Solver.hh"
#include "sea/Expr/Smt/SolverFactory.h"
#include "sea/Expr/TypeChecker.hh"
#include "sea/Support/Timer.h"
#include "sea/Support/WriteFile.h"
#include "llvm/ADT/StringMap.h"
#include <boost/functional/hash.hpp>

#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Format.h"

#include <algorithm>
#include <map>
#include <set>
#include <unordered_map>

namespace expr {
namespace arena {

namespace {

/// \p text to \p path whole (sea::writeFileAtomic); false and a message on
/// stderr on failure.
bool writeText(const std::string &path, const std::string &text) {
  std::string err;
  if (failed(sea::writeFileAtomic(
          path,
          [&](llvm::raw_ostream &os) {
            os << text;
            return llvm::success();
          },
          err))) {
    llvm::errs() << "arena: " << err << "\n";
    return false;
  }
  return true;
}

bool writeQuery(ExprFactory &f, const Expr &root, const std::string &path) {
  auto s = sea::solver::makeSolver(f, sea::solver::Backend::Z3,
                                   sea::solver::Limits(),
                                   sea::solver::SolverConfig());
  if (!s)
    return llvm::errs() << "arena: no z3 solver to print " << path << "\n",
           false;
  s->add(root);
  std::string text;
  llvm::raw_string_ostream os(text);
  s->to_smt_lib(os, sea::solver::Smt2Dialect::Native, /*warn=*/false);
  os.flush();
  return writeText(path, text);
}

uint64_t mix(uint64_t h, uint64_t v) {
  h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
  return h * 0xff51afd7ed558ccdULL;
}

bool acOrSymmetric(const Expr &e) {
  return isOpX<BADD>(e) || isOpX<BMUL>(e) || isOpX<BAND>(e) || isOpX<BOR>(e) ||
         isOpX<BXOR>(e) || isOpX<AND>(e) || isOpX<OR>(e) || isOpX<XOR>(e) ||
         isOpX<EQ>(e);
}

std::string secs(double s) {
  std::string t;
  llvm::raw_string_ostream os(t);
  os << llvm::format("%.6f", s);
  return t;
}

} // namespace

uint64_t acHash(const Expr &root) {
  std::unordered_map<const ENode *, uint64_t> memo;
  TypeChecker tc;
  llvm::SmallVector<std::pair<ENode *, bool>, 64> stack{{root.get(), false}};
  while (!stack.empty()) {
    auto [n, done] = stack.pop_back_val();
    if (memo.count(n))
      continue;
    Expr e(n);
    unsigned w;
    if (op::bv::isBvNum(e, w)) {
      mpz_class v = op::bv::toMpz(e), m, r;
      mpz_ui_pow_ui(m.get_mpz_t(), 2, w);
      mpz_fdiv_r(r.get_mpz_t(), v.get_mpz_t(), m.get_mpz_t());
      memo[n] = mix(mix(0x51, std::hash<std::string>()(r.to_string())), w);
      continue;
    }
    if (n->arity() == 0) {
      memo[n] = mix(0x1eaf, n->getId());
      continue;
    }
    if (!done) {
      stack.push_back({n, true});
      for (auto it = n->args_begin(); it != n->args_end(); ++it)
        if (!memo.count(*it))
          stack.push_back({*it, false});
      continue;
    }
    if (isOpX<EQ>(e)) {
      // a linear equation: its form l - r up to sign (the orientation
      // bv.eq.linear picks depends on the term order)
      unsigned wl;
      const Expr l = e->left(), r = e->right();
      if (isOpX<BADD>(l) || isOpX<BADD>(r) || op::bv::isBvNum(l, wl) ||
          op::bv::isBvNum(r, wl)) {
        Expr t = tc.typeOf(l);
        if (isOpX<op::BVSORT>(t)) {
          const unsigned w = op::bv::width(t);
          mpz_class m, c(0L), v;
          mpz_ui_pow_ui(m.get_mpz_t(), 2, w);
          std::map<uint64_t, mpz_class> co;
          auto side = [&](const Expr &x, long sg) {
            auto one = [&](const Expr &y) {
              unsigned wy;
              if (op::bv::isBvNum(y, wy))
                c = c + mpz_class(sg) * op::bv::toMpz(y);
              else
                co[memo[y.get()]] = co[memo[y.get()]] + mpz_class(sg);
            };
            if (isOpX<BADD>(x))
              for (size_t i = 0; i < x->arity(); ++i)
                one(x->arg(i));
            else
              one(x);
          };
          side(l, 1);
          side(r, -1);
          auto hashForm = [&](long sg) {
            uint64_t h = 0xe9;
            for (const auto &[k, q] : co) {
              mpz_fdiv_r(v.get_mpz_t(),
                         mpz_class(mpz_class(sg) * q).get_mpz_t(),
                         m.get_mpz_t());
              if (v != 0)
                h = mix(mix(h, k), std::hash<std::string>()(v.to_string()));
            }
            mpz_fdiv_r(v.get_mpz_t(), mpz_class(mpz_class(sg) * c).get_mpz_t(),
                       m.get_mpz_t());
            return mix(h, std::hash<std::string>()(v.to_string()));
          };
          memo[n] = std::min(hashForm(1), hashForm(-1));
          continue;
        }
      }
    }
    llvm::SmallVector<uint64_t, 8> kids;
    for (auto it = n->args_begin(); it != n->args_end(); ++it)
      kids.push_back(memo[*it]);
    if (acOrSymmetric(e))
      std::sort(kids.begin(), kids.end());
    uint64_t h = std::hash<std::string>()(n->op().name());
    for (uint64_t k : kids)
      h = mix(h, k);
    memo[n] = h;
  }
  return memo[root.get()];
}

std::vector<std::string> machineOptions(const SeaMOptions &opts) {
  std::vector<std::string> o;
  if (opts.congruence)
    o.push_back("congruence");
  return o;
}

bool parseLogDumps(llvm::StringRef list, LogFiles &f) {
  llvm::SmallVector<llvm::StringRef, 2> words;
  list.split(words, ',');
  f.smt2 = f.terms = false;
  for (llvm::StringRef w : words) {
    if (w == "smt2")
      f.smt2 = true;
    else if (w == "terms")
      f.terms = true;
    else
      return false;
  }
  return f.smt2 || f.terms;
}

bool runArena(ExprFactory &efac, const Expr &root, ArenaRun &r,
              const LogFiles &files, rw::Policy policy, bool checkGain,
              const rw::SchedTuning &tune, SizeHint hint,
              const std::vector<std::string> &options,
              const RootElimOptions *rootElim, const SolveEqsRun *solveEqs,
              bool reportCost, const LinEqOptions *linEq) {
  const rw::RuleSet &rules = rw::rulesFor(policy);
  const std::string &logPrefix = files.prefix;
  std::string logText;
  std::unique_ptr<llvm::raw_string_ostream> logOs;
  if (!logPrefix.empty()) {
    if (files.inputByRef && !files.terms)
      return llvm::errs() << "arena: the input by reference needs the term "
                             "files\n",
             false;
    if (files.smt2 && !writeQuery(efac, root, logPrefix + ".in.smt2"))
      return false;
    if (!writeText(logPrefix + ".rules.json", rules.json()))
      return false;
    logOs = std::make_unique<llvm::raw_string_ostream>(logText);
  }
  Arena A;
  std::unique_ptr<ArenaLog> log;
  if (logOs && !files.inputByRef)
    log = std::make_unique<ArenaLog>(*logOs, rules.hash());
  {
    ExprBridge B(A, efac);
    if (log) {
      log->setNames(&B);
      A.setLog(log.get());
    }
    // the term files: the cone of the roots at import / now (arena ids)
    auto writeTermFile = [&](const std::string &path,
                             llvm::ArrayRef<NodeId> roots, std::string *hash) {
      std::string text, err;
      llvm::raw_string_ostream os(text);
      if (!writeTerms(
              os, A, roots, B, [&](NodeId n) { return B.peekSort(n); }, err))
        return llvm::errs() << "arena: " << path << ": " << err << "\n", false;
      os.flush();
      if (hash)
        *hash = termsHash(text);
      return writeText(path, text);
    };
    sea::Stopwatch t;
    if (hint.nodes)
      B.reserve(size_t(double(hint.nodes) * kRowHeadroom),
                size_t(double(hint.edges) * kEdgeHeadroom));
    B.importRoot(root);
    r.importSeconds = t.seconds();
    if (logOs && files.terms) {
      std::vector<NodeId> in;
      for (unsigned i = 0; i < A.numRoots(); ++i)
        in.push_back(A.rootAtStart(i));
      std::string hash;
      if (!writeTermFile(logPrefix + ".in.terms", in, &hash))
        return false;
      if (files.inputByRef) {
        // attached after the import: the input's nodes are the file's
        llvm::StringRef base = logPrefix;
        base = base.substr(base.find_last_of('/') + 1);
        log = std::make_unique<ArenaLog>(*logOs, rules.hash(),
                                         (base + ".in.terms").str(), hash);
        log->setNames(&B);
        A.setLog(log.get());
      }
    }
    r.before = rw::coneCounters(A);
    t.restart();
    // the size rules, to their normal form
    // only: an incremental phase from these nodes (Scheduler::restrictStart);
    // waits: the rejected candidates' waits the last phase left open
    // (Rewriter::leftWaits); the next incremental phase queues the waiters
    // whose trigger fired
    rw::Rewriter::WaitCarry waits;
    // the mffc.users probes, kept from one size phase to the next
    // (Rewriter::takeProbes); off: each phase starts with none
    std::unique_ptr<rw::Rewriter::ProbeStore> probes;
    const bool keepProbes = tune.keepProbes;
    auto sizePhase = [&](const std::vector<NodeId> *only = nullptr) {
      std::unique_ptr<rw::Scheduler> sched =
          rw::makeScheduler(policy, tune.ties);
      sched->restrictStart(only);
      rw::Rewriter R(A, rules, *sched);
      R.setCheckGain(checkGain);
      R.setRevisit(tune.revisit);
      R.setFanoutRevisit(tune.fanoutRevisit);
      R.setLookahead(tune.lookahead);
      R.setGroupFixpoint(tune.groupFixpoint);
      if (tune.defer)
        R.setDefer(*tune.defer);
      R.machine().setSortResolver([&](NodeId n) { return B.resolveSort(n); });
      // (the comparison rules carry their own cost, cmpCost: RuleDef::cost)
      for (const std::string &o : options)
        R.machine().setOption(o, true);
      R.setFireLimit(100 * uint64_t(A.size()) + 1000000);
      if (keepProbes)
        R.giveProbes(std::move(probes));
      if (only)
        R.giveWaits(std::move(waits));
      R.run();
      waits = R.leftWaits();
      if (keepProbes)
        probes = R.takeProbes();
      return R.stats();
    };
    // the seed of an incremental size phase after a change outside the
    // engine (a root-elim round, a solve-eqs phase): the nodes made since
    // \p mark, the nodes the change left private and their users (a fanout
    // guard may hold now), and the waiters of the last phase whose trigger
    // the change fired
    auto seedOf = [&](uint32_t mark, const std::vector<NodeId> &privat,
                      std::vector<NodeId> &seed) {
      seed.clear();
      for (uint32_t id = mark; id < A.size(); ++id)
        seed.push_back(NodeId(id));
      waits.triggered(A, mark, seed, checkGain);
      for (NodeId n : privat) {
        if (!A.alive(n))
          continue;
        seed.push_back(n);
        for (auto [u, slot] : A.users(n)) {
          (void)slot;
          seed.push_back(u);
        }
      }
    };
    r.stats = sizePhase();
    r.after = rw::coneCounters(A);
    if (rootElim) {
      // rounds of root elimination, each followed by the size rules; a
      // round that substitutes nothing ends the loop
      r.rootElim = true;
      r.afterSize = r.after;
      llvm::DenseSet<uint32_t> eliminated;
      // the trial estimate applies the size rules inside its speculation
      std::unique_ptr<rw::Machine> trial;
      if (rootElim->estimate == RootElimOptions::Estimate::Trial) {
        trial = std::make_unique<rw::Machine>(A);
        trial->setRules(&rules);
        trial->setSortResolver([&](NodeId n) { return B.resolveSort(n); });
        for (const std::string &o : options)
          trial->setOption(o, true);
      }
      // incremental: the size phase after a round starts from the nodes
      // the round made and the users of nodes it left private (a fanout
      // guard may hold now), not from every node
      std::vector<NodeId> seed, privat;
      for (unsigned i = 0; !rootElim->rounds || i < rootElim->rounds; ++i) {
        sea::Stopwatch re;
        const uint32_t mark = A.size();
        privat.clear();
        if (rootElim->incremental)
          A.setFanoutWatch(1, &privat);
        const uint64_t fired = rootElimRound(A, *rootElim, r.rootElimStats,
                                             eliminated, trial.get());
        A.setFanoutWatch(1, nullptr);
        r.rootElimSeconds += re.seconds();
        if (!fired) {
          // the incremental phases' fixpoint, checked by a whole-cone size
          // phase (the engine's wakes do not cover every retry a whole-cone
          // phase makes); what it folds may expose more definitions
          if (!rootElim->incremental || !rootElim->sweep)
            break;
          const uint64_t f = sizePhase().fired;
          r.rootElimSweepFired += f;
          if (!f)
            break;
          // the sweep folded something, but the bound ends the rounds
          if (rootElim->rounds && i + 1 == rootElim->rounds)
            r.rootElimCapped = true;
          continue;
        }
        seedOf(mark, privat, seed);
        r.rootElimSizeFired +=
            sizePhase(rootElim->incremental ? &seed : nullptr).fired;
        ++r.rootElimPhases;
        if (rootElim->rounds && i + 1 == rootElim->rounds)
          r.rootElimCapped = true;
      }
      r.after = rw::coneCounters(A);
    }
    // drop-def after linEq (SolveEqsRun::dropDefsOutput)
    bool dropLast = false, dropIncremental = true, dropSweep = true;
    std::function<bool(NodeId)> keepTag;
    std::vector<NodeId> dyingTouched;
    solve::AdderClient client; // (outlives the phase: keepTag)
    if (solveEqs) {
      r.solveEqs = true;
      if (!r.rootElim)
        r.afterSize = r.after;
      // the tags by the atoms' printed names
      llvm::StringMap<uint32_t> atoms;
      for (uint32_t id = 0; id < A.size(); ++id) {
        const NodeId n(id);
        if (A.alive(n) && A.op(n) == Op::Atom) {
          std::string name;
          llvm::raw_string_ostream os(name);
          B.atomText(A.param(n), os);
          atoms.try_emplace(os.str(), id);
        }
      }
      client.drop = solveEqs->dropDefs;
      client.nonlinearPenalty = solveEqs->nonlinearPenalty;
      auto tagAll = [&](const std::vector<std::string> &names,
                        llvm::DenseSet<uint32_t> &set) {
        for (const std::string &nm : names) {
          auto it = atoms.find(nm);
          if (it == atoms.end())
            r.solveEqsUnknown.push_back(nm);
          else
            set.insert(it->second);
        }
      };
      tagAll(solveEqs->keep, client.keep);
      tagAll(solveEqs->must, client.must);
      tagAll(solveEqs->project, client.must);
      client.keepOthers = !solveEqs->project.empty();
      if (r.solveEqsUnknown.empty()) {
        solve::Engine engine(A, client, solveEqs->options, r.solveEqsStats);
        engine.addTheory(solve::makeBvTheory());
        engine.addTheory(solve::makeBoolTheory());
        // incremental size phases, as after root elimination's rounds
        std::vector<NodeId> seed, privat;
        const unsigned cap = solveEqs->options.rounds;
        for (unsigned i = 0; !cap || i < cap; ++i) {
          sea::Stopwatch se;
          const uint32_t mark = A.size();
          privat.clear();
          if (solveEqs->incremental)
            A.setFanoutWatch(1, &privat);
          const uint64_t fired = engine.phase();
          A.setFanoutWatch(1, nullptr);
          r.solveEqsSeconds += se.seconds();
          if (!fired) {
            // the fixpoint checked by a whole-cone size phase, as after
            // root elimination's rounds
            if (!solveEqs->incremental || !solveEqs->sweep)
              break;
            const uint64_t f = sizePhase().fired;
            r.solveEqsSweepFired += f;
            if (!f)
              break;
            if (cap && i + 1 == cap)
              r.solveEqsCapped = true;
            continue;
          }
          seedOf(mark, privat, seed);
          r.solveEqsSizeFired +=
              sizePhase(solveEqs->incremental ? &seed : nullptr).fired;
          ++r.solveEqsPhases;
          if (cap && i + 1 == cap)
            r.solveEqsCapped = true;
        }
        engine.checkMust();
        if (solveEqs->dropDefsOutput) {
          // drop-def is the final phase (no e step after a w step), so
          // the phases before it see the definitions it will drop as gone
          // (Arena::setDying; docs/design/Arena.md, "The size phase before
          // drop-def"): linEq and a last size phase
          keepTag = [&](NodeId x) {
            return client.tag(A, x) == solve::Tag::Keep;
          };
          dropLast = true;
          const std::vector<NodeId> pending =
              solve::pendingDrops(A, keepTag, &r.solveEqsStats.dropPending);
          A.setDying(pending, &dyingTouched);
          dropIncremental = solveEqs->incremental;
          dropSweep = solveEqs->sweep;
        }
      }
      r.after = rw::coneCounters(A);
    }
    bool wholeConeSince = false; // a whole-cone size phase since setDying
    if (linEq) {
      r.linEq = true;
      sea::Stopwatch le;
      const uint64_t fired = linEqPhase(A, *linEq, r.linEqStats);
      r.linEqSeconds += le.seconds();
      if (fired) {
        r.linEqSizeFired += sizePhase().fired;
        wholeConeSince = true;
      }
      r.after = rw::coneCounters(A);
    }
    if (dropLast) {
      if (A.numDying() && !wholeConeSince) {
        // incremental: from the nodes that lost a use and their users;
        // with the sweep, a whole-cone phase after one that fired (the
        // wakes miss some retries, as after solve-eqs' phases)
        std::vector<NodeId> seed;
        seedOf(A.size(), dyingTouched, seed);
        const uint64_t f = sizePhase(dropIncremental ? &seed : nullptr).fired;
        r.solveEqsStats.dropSizeFired += f;
        if (f && dropIncremental && dropSweep)
          r.solveEqsStats.dropSizeFired += sizePhase().fired;
      }
      A.clearDying();
      std::function<void(llvm::ArrayRef<std::pair<NodeId, NodeId>>)> onDrop;
      if (solveEqs->recordDropped)
        onDrop = [&](llvm::ArrayRef<std::pair<NodeId, NodeId>> defs) {
          // before the w step collects the old root's cone
          std::vector<NodeId> ns;
          for (auto [c, x] : defs) {
            ns.push_back(x);
            ns.push_back(A.arg(c, A.arg(c, 0) == x ? 1 : 0));
          }
          std::vector<Expr> es = B.exportNodes(ns);
          for (size_t i = 0; i + 1 < es.size(); i += 2)
            r.droppedDefs.push_back({es[i], es[i + 1]});
        };
      // (an empty std::function is no null function_ref: pass none)
      if (onDrop)
        solve::dropDefs(A, r.solveEqsStats, keepTag, onDrop);
      else
        solve::dropDefs(A, r.solveEqsStats, keepTag);
      r.after = rw::coneCounters(A);
    }
    if (reportCost) {
      r.costReported = true;
      r.costAfter = r.after.cost;
      r.residual = solve::residualCost(A);
    }
    r.rewriteSeconds = t.seconds();
    t.restart();
    r.out = B.exportRoots().front();
    r.exportSeconds = t.seconds();
    r.arenaNodes = A.size();
    r.arenaLive = A.numAlive();
    r.arenaEdges = A.numEdges();
    if (log)
      r.logSteps = log->steps();
    A.setLog(nullptr);
    if (logOs && files.terms) {
      std::vector<NodeId> out;
      for (unsigned i = 0; i < A.numRoots(); ++i)
        out.push_back(A.root(i));
      if (!writeTermFile(logPrefix + ".out.terms", out, nullptr))
        return false;
    }
  }
  if (!logPrefix.empty()) {
    log.reset();
    logOs->flush();
    if (!writeText(logPrefix + ".log", logText))
      return false;
    if (files.smt2 && !writeQuery(efac, r.out, logPrefix + ".out.smt2"))
      return false;
  }
  return true;
}

rw::ConeCounters coneCountersOf(ExprFactory &efac, const Expr &e) {
  Arena A;
  ExprBridge B(A, efac);
  B.importRoot(e);
  return rw::coneCounters(A);
}

Comparison compare(ExprFactory &efac, const BaseRegistry &bases,
                   const Expr &root, const SeaMOptions &opts,
                   const LogFiles &logFiles, rw::Policy policy, bool checkGain,
                   const rw::SchedTuning &tune) {
  Comparison c;
  c.policy = policy;
  c.base = rwbench::run(efac, bases, root, 1, &c.baseOut, opts);
  const SizeHint rootHint{c.base.before.total, c.base.before.edges};
  const std::vector<std::string> mo = machineOptions(opts);
  if (!runArena(efac, root, c.arena, logFiles, policy, checkGain, tune,
                rootHint, mo)) {
    c.verdict = "log-error"; // the message is on stderr; nothing to compare
    return c;
  }
  c.arenaAfter = rwbench::opCounts(c.arena.out);
  if (policy != rw::Policy::Port) {
    ArenaRun port;
    runArena(efac, root, port, "", rw::Policy::Port, false, tune, rootHint, mo);
    c.portCone = port.after;
    c.vsPort = port.out == c.arena.out                   ? "identical"
               : acHash(port.out) == acHash(c.arena.out) ? "ac-order"
                                                         : "differ";
  }
  c.baseCone = coneCountersOf(efac, c.baseOut);
  if (c.verdict.empty())
    c.verdict = c.baseOut == c.arena.out                   ? "identical"
                : acHash(c.baseOut) == acHash(c.arena.out) ? "ac-order"
                                                           : "differ";
  {
    ArenaRun again;
    runArena(efac, c.arena.out, again, "", policy, false, tune,
             SizeHint{c.arenaAfter.total, c.arenaAfter.edges}, mo);
    c.fixpointFired = again.stats.fired;
    c.fixpointRules = again.stats.perRule;
  }
  // the arena re-run on an output until it fires nothing (a fresh import
  // each time; at most 8 runs): order-cascade if both outputs meet there
  auto settle = [&](Expr e, unsigned &runs) {
    for (runs = 0; runs < 8; ++runs) {
      ArenaRun r;
      runArena(efac, e, r, "", policy, false, tune, {}, mo);
      if (r.stats.fired == 0)
        break;
      e = r.out;
    }
    return e;
  };
  if (c.verdict == "differ") {
    unsigned ra = 0, rb = 0;
    Expr sa = settle(c.arena.out, ra), sb = settle(c.baseOut, rb);
    c.settleRuns = std::max(ra, rb);
    if (acHash(sa) == acHash(sb))
      c.verdict = "order-cascade";
  }
  if (c.verdict == "differ") {
    Expr dummy;
    rwbench::Result onA =
        rwbench::run(efac, bases, c.arena.out, 1, &dummy, opts);
    for (const auto &kv : onA.stats.rules)
      c.baseOnArena[kv.getKey().str()] = kv.getValue();
    ArenaRun onB;
    runArena(efac, c.baseOut, onB, "", policy, false, tune, {}, mo);
    c.arenaOnBase = onB.stats.perRule;
  }
  return c;
}

void print(llvm::raw_ostream &os, const Comparison &c, llvm::StringRef p) {
  if (c.policy != rw::Policy::Port)
    os << p << "policy: " << rw::policyName(c.policy) << "\n";
  os << p << "verdict: " << c.verdict << "\n";
  if (c.verdict == "log-error")
    return;
  if (!c.vsPort.empty())
    os << p << "vs-port: " << c.vsPort << "\n";
  os << p << "base-seconds: " << secs(c.base.median())
     << " fired=" << c.base.stats.rulesFired
     << " calls=" << c.base.stats.ruleCalls << "\n";
  os << p << "arena-seconds: "
     << secs(c.arena.importSeconds + c.arena.rewriteSeconds +
             c.arena.exportSeconds)
     << " import=" << secs(c.arena.importSeconds)
     << " rewrite=" << secs(c.arena.rewriteSeconds)
     << " export=" << secs(c.arena.exportSeconds) << "\n";
  os << p << "arena-fired: " << c.arena.stats.fired
     << " calls=" << c.arena.stats.calls << " rounds=" << c.arena.stats.rounds
     << " merged=" << c.arena.stats.merged << " woken=" << c.arena.stats.woken
     << " rejected=" << c.arena.stats.rejected << " idle=" << c.arena.stats.idle
     << " fanout-events=" << c.arena.stats.fanoutEvents
     << " rows=" << c.arena.arenaNodes << "\n";
  // the table at the end of the run (docs/design/Arena.md, "Table sizes")
  os << p << "rows: total=" << c.arena.arenaNodes
     << " live=" << c.arena.arenaLive
     << " killed=" << (c.arena.arenaNodes - c.arena.arenaLive)
     << " edges=" << c.arena.arenaEdges << "\n";
  os << p << "fixpoint-fired: " << c.fixpointFired << "\n";
  for (const auto &[k, v] : c.fixpointRules)
    os << p << "fixpoint-rule: " << k << " " << v << "\n";
  if (c.settleRuns)
    os << p << "settle-runs: " << c.settleRuns << "\n";
  if (c.arena.logSteps)
    os << p << "log-steps: " << c.arena.logSteps << "\n";
  os << p << "dag-before: " << c.base.before.total
     << " edges=" << c.base.before.edges << "\n";
  os << p << "dag-base: " << c.base.after.total
     << " edges=" << c.base.after.edges << "\n";
  os << p << "dag-arena: " << c.arenaAfter.total
     << " edges=" << c.arenaAfter.edges << "\n";
  auto cone = [&](const char *k, const rw::ConeCounters &x) {
    os << p << k << ": nodes=" << x.nodes << " edges=" << x.edges
       << " adders=" << x.adders << " shared-sums=" << x.sharedSums
       << " max-arity=" << x.maxArity << " cost=" << x.cost << "\n";
  };
  cone("cone-before", c.arena.before);
  cone("cone-base", c.baseCone);
  cone("cone-arena", c.arena.after);
  if (!c.vsPort.empty())
    cone("cone-port", c.portCone);
  for (const auto &kv : c.arena.stats.perRule)
    os << p << "rule: " << kv.first << " " << kv.second << "\n";
  const rw::RewriteStats &st = c.arena.stats;
  if (st.costed || st.gainChecks) {
    os << p << "costed: " << st.costed << " gain=" << st.gainTotal
       << " gain-checks=" << st.gainChecks << " group-phases=" << st.groupPhases
       << " groups-proposed=" << st.groupsProposed
       << " groups-fired=" << st.groupsFired << " over-budget=" << st.overBudget
       << "\n";
    for (const auto &kv : st.perRuleRejected)
      os << p << "rule-rejected: " << kv.first << " " << kv.second << "\n";
    for (const auto &kv : st.perRuleTie)
      os << p << "rule-tie: " << kv.first << " " << kv.second << "\n";
    for (const auto &kv : st.perRuleNegative)
      os << p << "rule-negative: " << kv.first << " " << kv.second << "\n";
    for (const auto &kv : st.perRuleNoDrop)
      os << p << "rule-no-drop: " << kv.first << " " << kv.second << "\n";
    for (const auto &kv : st.perGroup)
      os << p << "group-fired: " << kv.first << " " << kv.second << "\n";
    // how each rule's candidates were costed (docs/design/Arena.md,
    // "Dry-run estimators")
    std::set<std::string> names;
    for (const auto *m :
         {&st.perRuleEstimated, &st.perRuleBound, &st.perRuleFallback})
      for (const auto &kv : *m)
        names.insert(kv.first);
    auto at = [](const std::map<std::string, uint64_t> &m,
                 const std::string &k) {
      auto it = m.find(k);
      return it == m.end() ? uint64_t(0) : it->second;
    };
    for (const std::string &n : names)
      os << p << "estimate: " << n
         << " estimated=" << at(st.perRuleEstimated, n)
         << " bound=" << at(st.perRuleBound, n)
         << " fallback=" << at(st.perRuleFallback, n) << "\n";
    os << p << "probes: computed=" << st.probesComputed
       << " reused=" << st.probesReused
       << " estimate-checks=" << st.estimateChecks << "\n";
    os << p << "revisits: " << st.revisits << " fanout=" << st.fanoutRevisits
       << "\n";
    // docs/design/Arena.md, "Lookahead"
    os << p << "lookahead: ran=" << st.lookaheadRan
       << " admitted=" << st.lookaheadAdmitted
       << " chosen=" << st.lookaheadChosen
       << " follow-ups=" << st.lookaheadFollowUps
       << " fanout=" << st.lookaheadFanout
       << " fallback=" << st.lookaheadFallback << "\n";
    for (const auto &kv : st.perRuleLookahead)
      os << p << "lookahead-rule: " << kv.first << " " << kv.second << "\n";
    for (const auto &kv : st.perReasonLookaheadFallback)
      os << p << "lookahead-fallback: " << kv.first << " " << kv.second << "\n";
  }
  for (const auto &kv : c.base.stats.rules)
    os << p << "base-rule: " << kv.getKey() << " " << kv.getValue() << "\n";
  for (const auto &[k, v] : c.baseOnArena)
    os << p << "base-on-arena: " << k << " " << v << "\n";
  for (const auto &[k, v] : c.arenaOnBase)
    os << p << "arena-on-base: " << k << " " << v << "\n";
}

} // namespace arena
} // namespace expr
