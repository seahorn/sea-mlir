// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- sea-rewrite-bench.cpp - time the bit-vector normalization ----------===//
//
// Measurement utility (not installed): times the rules of `sea-vc
// --simplify` (BvRules.hh, through a fresh SeaMRewriter without memory
// rules, include/sea/Expr/RewriteBench.hh) on
//  - a scaled synthetic family (--family=<name> --scale=N): terms built in
//    this process, the operand order of AC operators against the rewriter's
//    id order, so the ordering rules fire as they do on a VC;
//  - an SMT-LIB file (positional): parsed by z3 and converted to Expr
//    (z3_from_smtlib_file). The node ids are those of the conversion, not
//    of the VC that was printed, so the counters of a file are not those of
//    `sea-vc --x-rewrite-bench` on the job (docs/design/Arena.md).
// Output: `rwbench.*` lines (key: value), as sea-vc --x-rewrite-bench.
//
//===----------------------------------------------------------------------===//

// boost hash templates are only forward-declared by Expr.hh; define them here
// (a Release build does not export the instantiations from libSeaExpr).
#include "sea/Expr/Arena/ArenaCompare.hh"
#include "sea/Expr/Arena/ExprBridge.hh"
#include "sea/Expr/Arena/TermFormat.hh"
#include "sea/Expr/DagFamilies.hh"
#include "sea/Expr/Expr.hh"
#include "sea/Expr/RewriteBench.hh"
#include "sea/Expr/RewriteFamilies.hh"
#include "sea/Expr/Smt/EZ3.hh"
#include "sea/Expr/Smt/Z3.hh"
#include "sea/Support/AgentGuide.h"
#include "sea/Support/Diag.h"
#include "sea/Support/Log.h"
#include "sea/Support/Version.h"
#include "sea/Support/WriteFile.h"
#include <boost/functional/hash.hpp>

#include "llvm/Support/CommandLine.h"
#include "llvm/Support/InitLLVM.h"
#include "llvm/Support/raw_ostream.h"

#include <cstdint>
#include <string>
#include <vector>

using namespace expr;
using namespace llvm;

static cl::opt<std::string>
    inputFilename(cl::Positional, cl::desc("[<query.smt2>]"), cl::init(""));

static cl::opt<std::string>
    family("family",
           cl::desc("Synthetic family: sum-chain, sum-dag, bytes, bool, ac, "
                    "mixed; the DAG experiment's fan, fan-use, prefix, "
                    "overlap, enabler, enabler-partial, neutral, users, "
                    "chain"),
           cl::init(""));

static cl::opt<unsigned> scale("scale", cl::desc("Family size parameter N"),
                               cl::init(100));

static cl::opt<unsigned>
    reps("reps", cl::desc("Runs, each with a fresh rewriter"), cl::init(5));

static cl::opt<bool> arenaCompare(
    "arena",
    cl::desc("Also run the arena BV slice and compare the outputs modulo AC "
             "order (arena.* lines)"),
    cl::init(false));

static cl::opt<std::string> arenaPolicy(
    "arena-policy",
    cl::desc("With --arena: the arena's policy: port (default), dag "
             "(DAG-aware, docs/design/Arena.md \"DAG-aware scheduler\"), "
             "reject (every candidate rejected)"),
    cl::init("port"));

static cl::opt<bool> arenaCheckGain(
    "arena-check-gain",
    cl::desc("With --arena: recount the cost of the query around every "
             "firing; a gain that disagrees stops with arena.gain"),
    cl::init(false));

static cl::opt<bool> arenaNoRevisit(
    "arena-no-revisit",
    cl::desc("With --arena: do not wake the nodes of rejected candidates when "
             "a node they would make appears (docs/design/Arena.md, "
             "\"Revisiting rejected candidates\")"),
    cl::init(false));

static cl::opt<bool> arenaNoFanoutRevisit(
    "arena-no-fanout-revisit",
    cl::desc("With --arena: do not wake the nodes of rejected candidates when "
             "a fanout their costing read changes (docs/design/Arena.md, "
             "\"Revisiting rejected candidates\")"),
    cl::init(false));

static cl::opt<bool> arenaNoLookahead(
    "arena-no-lookahead",
    cl::desc("With --arena: cost every step alone, without the follow-ups "
             "its rule enables (docs/design/Arena.md, \"Lookahead\")"),
    cl::init(false));

static cl::opt<bool> arenaNoGroupFixpoint(
    "arena-no-group-fixpoint",
    cl::desc("With --arena-policy=dag: normalize everything after each group "
             "phase, not only after the last (docs/design/Arena.md, \"Group "
             "phases to a fixpoint\")"),
    cl::init(false));

static cl::opt<unsigned> arenaDefer(
    "arena-defer",
    cl::desc("With --arena: chains of one AC operator flattened at their top, "
             "0 off, 1 and / or, 2 every AC operator (default 2 with "
             "--arena-policy=dag, 0 otherwise; docs/design/Arena.md, "
             "\"Deferral of AC chains\")"),
    cl::init(expr::arena::rw::kDefaultDefer));

static cl::opt<std::string> arenaTies(
    "arena-ties",
    cl::desc("With --arena-policy=dag: the queue's order among nodes of one "
             "rank, id, term or walk (docs/design/Arena.md, \"Term-order ties "
             "in the queue\")"),
    cl::init(expr::arena::rw::tiesName(expr::arena::rw::kDefaultTies)));

static cl::opt<std::string> arenaLog(
    "arena-log",
    cl::desc("With --arena: write <prefix>.log, .in.terms, .out.terms and "
             ".rules.json for utils/arena-certify.py"),
    cl::init(""));

static cl::opt<std::string> arenaDumps(
    "arena-dumps",
    cl::desc("With --arena-log: the query files, a comma-separated list of "
             "terms (<prefix>.in.terms / .out.terms, "
             "docs/design/ArenaFormat.md; what utils/arena-check.py reads) "
             "and smt2 (<prefix>.in.smt2 / .out.smt2, z3's printer, for "
             "solvers; not read by the checker)"),
    cl::init("terms"));

static cl::opt<bool> arenaLogInputRef(
    "arena-log-input-ref",
    cl::desc("With --arena-log and terms dumps: the log names "
             "<prefix>.in.terms and its hash instead of defining the input"),
    cl::init(false));

static cl::opt<std::string> toTerms(
    "to-terms",
    cl::desc("Convert the SMT-LIB file to the term format (import into an "
             "arena, no rewrite) and write it to this path; an untrusted "
             "converter (docs/design/ArenaFormat.md)"),
    cl::init(""));

static cl::opt<bool> congruence(
    "congruence",
    cl::desc("Decide compares by incongruence (SeaM's cmp.congruence, off in "
             "the plain slice): the current rewriter's option and, with "
             "--arena, the arena machine's option of the cmp.congruence "
             "lemma"),
    cl::init(false));

static cl::opt<bool> agent("agent",
                           cl::desc("Print a terse guide for agents and exit"),
                           cl::init(false));

static const char *const agentGuide =
    R"(sea-rewrite-bench agent guide (plain, terse)
WHAT: times the --simplify rules (BvRules.hh: extract / concat / ext, AC
  order, linear equalities, bvadd flatten / fold / sort, Boolean ite / and /
  or / impl) with a fresh SeaMRewriter without memory rules, as
  `sea-vc --x-rewrite-bench=N` does on the solver's query. A test utility,
  not installed. docs/design/Arena.md, "Measurement drivers".
TYPICAL:
  sea-rewrite-bench --family=sum-chain --scale=1000 --reps=5
  sea-rewrite-bench query.smt2          # z3-parsed: ids differ from the VC
FAMILIES (N = --scale):
  sum-chain  s_i = s_(i-1) + x_i, each s_i = y_i: flatten is quadratic
  sum-dag    random sums over earlier sums and 64 leaves (seeded)
  bytes      32-bit words split into bytes and reassembled, cross-word
             slices, zext / sext of numerals
  bool       ite with repeated / negated conditions, and / or with repeats,
             implications, Boolean equalities
  ac         bvand / bvor / bvxor / bvmul of operand lists in reverse id
             order, nested
  mixed      a seeded random DAG of N nodes over all of the above
  DAG-aware families (docs/design/Arena.md, "DAG-aware scheduler"; sums
  under opaque users):
  fan        s = x1 + .. + xN shared by p_i = s + y_i (i < N)
  fan-use    fan, and s also used directly
  prefix     s_(i+1) = s_i + x_(i+1), every s_i used
  overlap    N copies of a+b+c, a+b+d, b+c+e (a common pair)
  enabler    shared s = x1+..+x4, eq(s + y, s + w), (s + 3) + 5
  enabler-partial  eq(s + y, x1 + w): cancels only through s
  neutral    (a + b) + (c + 7) = d and nested ands: no shared sum
  users      a shared sum that dies only if all its users are rewritten
             (equalities over m + n + 6; x + y + 7 flattened into + 5, + 9)
  chain      a shared nested sum x + (m + 4) under two equalities: pays only
             with the linear equality at its users (lookahead)
OUTPUT: rwbench.input: <what> then the lines of RewriteBench.hh:
  rwbench.seconds: <median> min= max= first=   (wall, rewrite only)
  rwbench.rule-calls / rules-fired / cache-hits / cache-inserts /
    cache-entries / chain-hops / nodes-made / deterministic
  rwbench.fixpoint-fired: <n> seconds=<s>   (a fresh run on the output)
  rwbench.dag-before / dag-after: <n> edges=<sum of arities>
  rwbench.op-before / op-after: <op> <n>   (distinct nodes per operator)
  rwbench.rule: <name> <n>; rwbench.max-rss-kb: <n> (whole process)
--arena: one run of each rewriter (the arena BV slice of Machine.hh, the
  current rewriter as above) and, instead of the lines above:
  arena.verdict: identical|ac-order|order-cascade|differ|log-error
                                  (outputs modulo AC / = order, by hash)
  arena.base-seconds / arena-seconds: <s> ... (coarse; import, rewrite, export)
  arena.arena-fired: <n> calls= rounds= merged= woken= rows=
  arena.rows: total=<table rows> live=<live nodes> killed=<tombstones>
    edges=<edge slots>            (the arena's table at the end of the run;
    docs/design/Arena.md, "Table sizes")
  arena.dag-before / dag-base / dag-arena: <n> edges=<m>
  arena.rule / base-rule: <name> <n>   (firings per rule label)
  arena.base-on-arena / arena-on-base: <name> <n>  (verdict differ: what
    each rewriter still does on the other's output)
  arena.cone-before / cone-base / cone-arena: nodes= edges= adders=
    shared-sums= max-arity= cost=   (the roots' cones; cost: adderCost)
  --arena-policy=port|dag|reject: the arena's scheduler; dag and
    --arena-check-gain add arena.costed / rule-rejected / rule-tie /
    rule-negative / rule-no-drop / group-fired / estimate / probes / revisits /
    lookahead lines
    (rule-no-drop: costed candidates whose step does not lower the
    termination potential, bound ones not counted; group-fired: <group
    rule> <groups committed>; estimate: <rule> estimated= bound=
    fallback=, how its candidates were costed: a dry run without a build,
    a dry run stopped at a gain the policy rejects, a build in a
    speculation; probes: computed= reused= estimate-checks=, the
    mffc.users probes and the estimates --arena-check-gain compared with a
    build; docs/design/Arena.md, "Dry-run estimators"; revisits: nodes
    woken because a node a rejected candidate would make came into
    existence; fanout=: because a fanout its costing read changed so that
    its view may differ; lookahead: ran= admitted= chosen= follow-ups=
    fanout= fallback=, joint costings of a step rejected alone with the
    follow-ups its rule enables, joint steps admitted, committed, their
    follow-up firings, follow-ups not costed because they read a fanout,
    chosen joint steps whose replay in the commit's order disagreed (not
    committed); lookahead-rule: <rule> <joint steps committed>;
    lookahead-fallback: <reason> <n>; docs/design/Arena.md, "Lookahead")
  --arena-no-revisit: do not wake the nodes of rejected candidates
  --arena-no-fanout-revisit: do not wake them on a fanout change either
  --arena-no-lookahead: cost every step alone (no follow-ups)
  --arena-defer=0|1|2: flatten chains of one AC operator at their top, not
    level by level: off, and / or, every AC operator (default 2 with
    --arena-policy=dag, 0 with the others)
  --arena-no-group-fixpoint: with --arena-policy=dag, normalize the Boolean
    layer after each group phase, not only after the last one
  --arena-ties=id|term|walk: the dag queue's order among nodes of one rank
  --arena-log=<p>: <p>.log, <p>.rules.json and the query files; check with
    utils/arena-certify.py <p>.log --input <p>.in.terms --output
    <p>.out.terms --rules <p>.rules.json  (the Lean checker with
    SEA_ARENA_LEAN, else utils/arena-check.py; same arguments)
  --arena-dumps=terms|smt2|terms,smt2: the query files (default terms): the
    term format (docs/design/ArenaFormat.md: <p>.in.terms at import,
    <p>.out.terms at the end; the checker reads only these) and / or
    SMT-LIB as z3 prints them (for solvers; untrusted, not checked)
  --arena-log-input-ref: the log names <p>.in.terms and its sha256 in its
    header and has no d step of the input (needs terms)
--to-terms=<path>: with an SMT-LIB file: import it into an arena and write
  it in the term format, no rewrite (an untrusted converter); prints
  terms.nodes: <n>
--congruence: SeaM's cmp.congruence decisions in both rewriters (off by
  default, as in the plain slice); in the arena the cmp.congruence lemma
EXIT: 0 ok, 1 usage or input error.
)";

namespace {

int fail(const Twine &msg) {
  errs() << "sea-rewrite-bench: error: " << msg << "\n";
  return 1;
}

} // namespace

int main(int argc, char **argv) {
  InitLLVM y(argc, argv);
  sea::log::init();
  struct Summary {
    ~Summary() { sea::diag::printSummary(); }
  } summary;
  sea::setVersionPrinter("sea-rewrite-bench");
  cl::ParseCommandLineOptions(argc, argv,
                              "Time the --simplify rules on a term\n");
  if (agent) {
    sea::printAgentGuide(outs(), agentGuide, argv[0]);
    return 0;
  }
  outs() << "tool.version: " << sea::versionString() << "\n";
  if (family.empty() == inputFilename.empty())
    return fail("give either --family=<name> or one SMT-LIB file");

  ExprFactory efac;
  BaseRegistry bases;
  Expr root;
  std::string what;
  if (!family.empty()) {
    const unsigned n = scale;
    root = expr::rwbench::families::make(efac, family, n);
    if (!root)
      root = expr::rwbench::dag::make(efac, family, n);
    if (!root)
      return fail("unknown family '" + family + "'");
    what = "family=" + family + " scale=" + std::to_string(n);
  } else {
    sea::EZ3 z3(efac);
    // a parse error ends the process through the z3 error handler
    // (sea/Expr/Smt/Z3Error.h)
    root = sea::z3_from_smtlib_file(z3, inputFilename.c_str());
    if (!root)
      return fail("cannot convert " + inputFilename + " to Expr");
    what = "file=" + inputFilename;
  }
  if (!toTerms.empty()) {
    if (!family.empty())
      return fail("--to-terms needs an SMT-LIB file");
    expr::arena::Arena A;
    expr::arena::ExprBridge B(A, efac);
    std::vector<expr::arena::NodeId> roots{A.root(B.importRoot(root))};
    std::string text, err;
    raw_string_ostream os(text);
    if (!expr::arena::writeTerms(
            os, A, roots, B,
            [&](expr::arena::NodeId n) { return B.peekSort(n); }, err))
      return fail(toTerms + ": " + err);
    os.flush();
    std::string werr;
    if (failed(sea::writeFileAtomic(
            toTerms,
            [&](raw_ostream &o) {
              o << text;
              return success();
            },
            werr)))
      return fail(werr);
    outs() << "terms.nodes: " << A.size() << "\n";
    return 0;
  }
  outs() << "rwbench.input: " << what << "\n";
  expr::arena::rw::Policy policy;
  if (!expr::arena::rw::parsePolicy(arenaPolicy, policy))
    return fail("unknown --arena-policy '" + arenaPolicy + "'");
  expr::arena::rw::SchedTuning tune;
  tune.revisit = !arenaNoRevisit;
  tune.fanoutRevisit = !arenaNoFanoutRevisit;
  tune.lookahead = !arenaNoLookahead;
  if (arenaNoGroupFixpoint)
    tune.groupFixpoint = false;
  if (arenaDefer > expr::arena::rw::Rewriter::kMaxDefer)
    return fail("--arena-defer: 0, 1 or 2");
  if (arenaDefer.getNumOccurrences()) // else the policy's own
    tune.defer = arenaDefer;
  if (!expr::arena::rw::parseTies(arenaTies, tune.ties))
    return fail("unknown --arena-ties '" + arenaTies + "'");
  expr::SeaMOptions opts = expr::rwbench::plainSimplifyOptions();
  opts.congruence = congruence;
  expr::arena::LogFiles logFiles(arenaLog);
  if (!expr::arena::parseLogDumps(arenaDumps, logFiles))
    return fail("--arena-dumps: a list of terms and smt2, not '" + arenaDumps +
                "'");
  logFiles.inputByRef = arenaLogInputRef;
  if (arenaLogInputRef && !logFiles.terms)
    return fail("--arena-log-input-ref needs --arena-dumps with terms");
  if ((arenaDumps.getNumOccurrences() || arenaLogInputRef) && arenaLog.empty())
    return fail("--arena-dumps and --arena-log-input-ref need --arena-log");
  if (arenaCompare) {
    expr::arena::Comparison c = expr::arena::compare(
        efac, bases, root, opts, logFiles, policy, arenaCheckGain, tune);
    expr::arena::print(outs(), c);
    return c.verdict == "log-error" ? 1 : 0;
  }
  if (!arenaLog.empty())
    return fail("--arena-log needs --arena");
  expr::rwbench::print(
      outs(), expr::rwbench::run(efac, bases, root, reps, nullptr, opts));
  return 0;
}
