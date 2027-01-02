// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- sea-terms.cpp - read, rewrite, write and solve a term file ---------===//
//
// The driver around the arena term format (docs/design/ArenaFormat.md,
// "Tools"): reads a term file (`sea-vc --terms`, an arena dump; the
// Boolean / bit-vector layer, TermsIO.hh) or an SMT-LIB file (z3's parser,
// Expr), optionally rewrites it in the arena (the BV slice, policy port or
// dag, with the certificate log of utils/arena-check.py), and writes it as
// a term file, as SMT-LIB, or solves it with z3, Yices or Bitwuzla. The
// converters are untrusted (ArenaFormat.md, "Converters").
//
//===----------------------------------------------------------------------===//

// boost hash templates are only forward-declared by Expr.hh; define them here
// (a Release build does not export the instantiations from libSeaExpr).
#include "ArraysStage.h"
#include "Workload.h"
#include "sea/Expr/Arena/ArenaCompare.hh"
#include "sea/Expr/Arena/DagScheduler.hh"
#include "sea/Expr/Arena/TermFormat.hh"
#include "sea/Expr/Arena/TermsIO.hh"
#include "sea/Expr/Expr.hh"
#include "sea/Expr/Smt/ArenaSolver.hh"
#include "sea/Expr/Smt/EZ3.hh"
#include "sea/Expr/Smt/Smt2Dialect.hh"
#include "sea/Expr/Smt/Solver.hh"
#include "sea/Expr/Smt/SolverFactory.h"
#include "sea/Expr/Smt/Z3.hh"
#include "sea/Support/AgentGuide.h"
#include "sea/Support/Diag.h"
#include "sea/Support/InstallLayout.h"
#include "sea/Support/Log.h"
#include "sea/Support/Timer.h"
#include "sea/Support/Version.h"
#include "sea/Support/WriteFile.h"
#include <boost/functional/hash.hpp>

#include "llvm/Support/CommandLine.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/FileUtilities.h"
#include "llvm/Support/Format.h"
#include "llvm/Support/InitLLVM.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/Program.h"
#include "llvm/Support/raw_ostream.h"

#include <cstdlib>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace expr;
using namespace llvm;
using sea::solver::Backend;

static cl::opt<std::string> inputFilename(cl::Positional,
                                          cl::desc("<input: term file or "
                                                   ".smt2, - for stdin>"),
                                          cl::init(""));

enum class From { Auto, Terms, Smt2 };
static cl::opt<From>
    from("from", cl::desc("The input's format"), cl::init(From::Auto),
         cl::values(clEnumValN(From::Auto, "auto",
                               "a term file if its first line is the header "
                               "`sea-terms <v>`, else SMT-LIB (default)"),
                    clEnumValN(From::Terms, "terms", "the arena term format"),
                    clEnumValN(From::Smt2, "smt2", "SMT-LIB (z3's parser)")));

static cl::opt<bool> bvOnly(
    "bv-only",
    cl::desc("Refuse an input with a term outside the Boolean / bit-vector "
             "layer (an app, a sort other than Bool and bit-vectors): "
             "terms.not-bv, before any work"),
    cl::init(false));

static cl::opt<std::string> rewritePolicy(
    "rewrite",
    cl::desc("Rewrite in the arena (the BV slice) with this policy: port or "
             "dag (docs/design/Arena.md); default: no rewrite"),
    cl::init(""));

static cl::opt<std::string> rewriteEffort(
    "rewrite-effort",
    cl::desc("With --rewrite: full (default: root elimination and solve-eqs "
             "to their fixpoint, checked by a whole-cone size phase) or fast "
             "(at most 32 rounds / phases each, no warning at that bound, "
             "never the whole-cone check: faster, less reduced; every step "
             "certified as with full). An explicit --root-elim-rounds or "
             "--solve-eqs-rounds replaces the preset bound and warns when "
             "reached"),
    cl::init("full"));

static cl::opt<bool> rewriteRootElim(
    "rewrite-root-elim",
    cl::desc("With --rewrite: after the size rules, rounds of root "
             "elimination (substitute root definitions x = t into the other "
             "conjuncts, keep the definition; docs/design/Arena.md, \"Root "
             "elimination\"), each followed by the size rules; default off"),
    cl::init(false));

static cl::opt<unsigned> rootElimRounds(
    "root-elim-rounds",
    cl::desc("With --rewrite-root-elim: the most rounds, a safeguard (the "
             "loop runs to the fixpoint; a run that reaches the bound warns "
             "root-elim.round-cap; 0: none; default 10000; 32 with "
             "--rewrite-effort=fast)"),
    cl::init(10000));

static cl::opt<bool> rootElimIncremental(
    "root-elim-incremental",
    cl::desc("With --rewrite-root-elim: the size phase after a round starts "
             "from the nodes the round made or left private (default on; "
             "false: from every node)"),
    cl::init(true));

static cl::opt<int64_t> rootElimMinGain(
    "root-elim-min-gain",
    cl::desc("With --rewrite-root-elim: the least estimated gain (adder cost) "
             "of an x = y or x = t substitution (untuned; default 1)"),
    cl::init(1));

static cl::opt<bool> rootElimConstCosted(
    "root-elim-const-costed",
    cl::desc("With --rewrite-root-elim: cost constant definitions too "
             "(untuned; default off: they fire whenever x occurs "
             "elsewhere)"),
    cl::init(false));

static cl::opt<unsigned> rootElimMaxDef(
    "root-elim-max-def-nodes",
    cl::desc("With --rewrite-root-elim: the most nodes of t in x = t (0: no "
             "bound; untuned; default 0)"),
    cl::init(0));

static cl::opt<bool> rootElimConstTerms(
    "root-elim-const-terms",
    cl::desc("With --rewrite-root-elim: also non-atomic terms with a "
             "constant value (T = numeral, a Boolean conjunct, its "
             "negation); untuned; default on"),
    cl::init(true));

static cl::opt<std::string> rootElimEstimate(
    "root-elim-estimate",
    cl::desc("With --rewrite-root-elim: the gain estimate of a costed "
             "definition, folds (the merges and immediate folds of the "
             "rebuild; default) or trial (the size rules applied to the "
             "rebuilt nodes in the speculation, a trial dereference; "
             "untuned)"),
    cl::init("folds"));

static cl::opt<unsigned> rootElimTrialSteps(
    "root-elim-trial-steps",
    cl::desc("With --root-elim-estimate=trial: rule firings per rebuilt node "
             "(untuned; default 16)"),
    cl::init(16));

static cl::opt<bool> rootElimTermTerms(
    "root-elim-term-terms",
    cl::desc("With --rewrite-root-elim: also T = t with neither side a "
             "constant and T not an atom (and t := x of x = t), the "
             "orientation of larger gain; default off"),
    cl::init(false));

static cl::opt<std::string> workload(
    "workload",
    cl::desc("Transform the input first: w1 (every intermediate node "
             "named by a fresh atom and a definition) or w3 (w1 with "
             "adversarial orientations, cyclic pairs, a shuffled root); a "
             "test and benchmark generator of solve-eqs"),
    cl::init(""));

static cl::opt<uint64_t> workloadSeed("workload-seed",
                                      cl::desc("With --workload=w3: the seed "
                                               "(default 1)"),
                                      cl::init(1));

static cl::opt<unsigned> workloadCycles(
    "workload-cycles",
    cl::desc("With --workload=w3: percent of named sums with a cyclic pair "
             "(default 20)"),
    cl::init(20));

static cl::opt<unsigned> workloadOdd(
    "workload-odd",
    cl::desc("With --workload=w3: percent of named sums written with the "
             "unit 3 (default 0)"),
    cl::init(0));

static cl::opt<bool> rewriteSolveEqs(
    "solve-eqs",
    cl::desc("With --rewrite: after the size rules (and root elimination, "
             "if on), phases of solve-eqs (docs/design/SolveEqs.md); "
             "default on with --rewrite=dag, off with --rewrite=port; "
             "--solve-eqs=false turns it off"),
    cl::init(false));

static cl::opt<unsigned> solveEqsRounds(
    "solve-eqs-rounds",
    cl::desc("With --solve-eqs: the most phases, each followed by the size "
             "rules, a safeguard (the loop runs to the fixpoint; a run that "
             "reaches the bound warns solve-eqs.round-cap; 0: none; default "
             "10000; 32 with --rewrite-effort=fast)"),
    cl::init(10000));

static cl::opt<bool> solveEqsIncremental(
    "solve-eqs-incremental",
    cl::desc("With --solve-eqs: the size phase after a phase starts from "
             "what the phase made or left private (default on; false: from "
             "every node)"),
    cl::init(true));

static cl::opt<unsigned> solveEqsTier(
    "solve-eqs-tier",
    cl::desc("With --solve-eqs: the highest candidate tier, 1 (original "
             "definitions), 2 (also T = t) or 3 (also solved forms with "
             "units +-1; default)"),
    cl::init(3));

static cl::opt<std::string> solveEqsCost(
    "solve-eqs-cost",
    cl::desc("With --solve-eqs: the cost oracle prices the output with the "
             "eliminated definitions dropped (dropped, default) or kept "
             "(kept)"),
    cl::init("dropped"));

static cl::opt<int64_t> solveEqsNonlinear(
    "solve-eqs-nonlinear-penalty",
    cl::desc("With --solve-eqs: cost per occurrence of an eliminated symbol "
             "under a nonlinear operator (0: none, default; otherwise T1 "
             "is costed too)"),
    cl::init(0));

static cl::opt<unsigned> solveEqsTrials(
    "solve-eqs-trials",
    cl::desc("With --solve-eqs: trial gains per phase (default 1000)"),
    cl::init(1000));

static cl::opt<int64_t> solveEqsMinGain(
    "solve-eqs-min-gain",
    cl::desc("With --solve-eqs: the least trial gain of a T2 / T3 move "
             "(default 1)"),
    cl::init(1));

static cl::list<std::string>
    solveEqsKeep("solve-eqs-keep", cl::CommaSeparated,
                 cl::desc("With --solve-eqs: atoms never eliminated (names)"));

static cl::list<std::string> solveEqsMust(
    "solve-eqs-must", cl::CommaSeparated,
    cl::desc("With --solve-eqs: atoms to eliminate (names; a must atom left "
             "is a warning)"));

static cl::list<std::string> solveEqsProject(
    "solve-eqs-project", cl::CommaSeparated,
    cl::desc("With --solve-eqs: QEL-style projection: these atoms must go, "
             "every other atom is kept"));

static cl::opt<bool> solveEqsBatch(
    "solve-eqs-batch",
    cl::desc("With --solve-eqs: commit a phase as batch subst steps "
             "(default on; false: one subst step per elimination)"),
    cl::init(true));

static cl::opt<bool> solveEqsCensus(
    "solve-eqs-census",
    cl::desc("With --solve-eqs: build the congruence closure of the root "
             "equalities each phase and count its classes (cc-* counters; "
             "search only, nothing reads it; default off)"),
    cl::init(false));

static cl::opt<std::string> solveEqsDropDefs(
    "solve-eqs-drop-defs",
    cl::desc("With --solve-eqs: drop each root definition x = t whose atom "
             "x has no other use (kept atoms excepted) as the final phase (w "
             "steps; the claim becomes output <=> exists hidden . input): "
             "auto (on with --solve and no output file, --model or Lean "
             "certificate, else off; default), on (also with a Lean "
             "certificate), off"),
    cl::init("auto"));

static cl::opt<bool> reportCost(
    "report-cost",
    cl::desc("With --rewrite: print rewrite.cost (adderCost of the output "
             "and of its projection without the definitions drop-def would "
             "remove); on with --solve-eqs"),
    cl::init(false));

static cl::opt<bool> rewriteLinSums(
    "rewrite-lin-sums",
    cl::desc("With --rewrite=dag: the rule lin.sum, canonical linear sums "
             "outside equations (docs/design/Arena.md, \"Linear sums\"); "
             "default off"),
    cl::init(false));

static cl::opt<bool> rewriteLinEqs(
    "rewrite-lin-eqs",
    cl::desc("With --rewrite: last, a phase of linear equations as canonical "
             "differences D = c (lin.eq-diff / -num / -const, class lin), "
             "gated by an AIG estimate of the whole query, then the size "
             "rules (docs/design/Arena.md, \"Linear equations\"); default "
             "on with --rewrite=dag, off with --rewrite=port; "
             "--rewrite-lin-eqs=false turns it off"),
    cl::init(false));

static cl::opt<std::string> linEqsForm(
    "lin-eqs-form",
    cl::desc("With --rewrite-lin-eqs: bal (P + c' = N, default), diff (P - "
             "N = c) or best (per site, the gate's choice); untuned"),
    cl::init("bal"));

static cl::opt<std::string> linEqsGate(
    "lin-eqs-gate",
    cl::desc("With --rewrite-lin-eqs: global (default: the better of site and "
             "the greedy return from all sites), site (greedy from none) or "
             "none (every site)"),
    cl::init("global"));

static cl::opt<std::string> linEqsOrder(
    "lin-eqs-order",
    cl::desc("With --rewrite-lin-eqs: the chain order of D, freq (bases in "
             "more sites first, default) or key (term key)"),
    cl::init("freq"));

static cl::list<unsigned> linEqsCost(
    "lin-eqs-cost", cl::CommaSeparated,
    cl::desc("With --rewrite-lin-eqs: the AIG estimate per effective bit, "
             "<eq>,<eq-num>,<adder>,<sub>,<add-num> (untuned; default "
             "4,1,7,10,4)"));

static cl::opt<unsigned> linEqsMaxBases(
    "lin-eqs-max-bases",
    cl::desc("With --rewrite-lin-eqs: bases of one equation (untuned; default "
             "64)"),
    cl::init(64));

static cl::opt<bool> rewriteIteChains(
    "rewrite-ite-chains",
    cl::desc("With --rewrite=dag: the rule ite.chain, ite chains with a "
             "repeated arm (docs/design/Arena.md, \"ite chains\"); default "
             "on, --rewrite-ite-chains=false turns it off"),
    cl::init(true));

static cl::opt<bool> rewriteCmp(
    "rewrite-cmp",
    cl::desc("With --rewrite=dag: the rules cmp.slice and cmp.range, "
             "comparisons with numerals as slice tests and range splits, "
             "judged by cmpCost (docs/design/Arena.md, \"Comparisons with "
             "numerals\"); default on, --rewrite-cmp=false turns it off"),
    cl::init(true));

static cl::opt<bool> rewriteExtractExt(
    "rewrite-extract-ext",
    cl::desc("With --rewrite=dag: the rule bv.extract.ext, an extract of a "
             "zero_extend / sign_extend read through the extension "
             "(docs/design/Arena.md, \"Extracts of extensions\"); default "
             "on, --rewrite-extract-ext=false turns it off"),
    cl::init(true));

static cl::opt<bool> rewriteEqExt(
    "rewrite-eq-ext",
    cl::desc("With --rewrite=dag: the rule bv.eq.ext, an equation of a "
             "zero_extend / sign_extend (or a slice of one) with a numeral "
             "decided on the extension bits and narrowed to the source "
             "(docs/design/Arena.md, \"Equations of extensions\"); default "
             "on, --rewrite-eq-ext=false turns it off"),
    cl::init(true));

static cl::opt<bool> arenaKeepProbes(
    "arena-keep-probes", cl::Hidden,
    cl::desc("With --rewrite: keep the mffc.users probe cache across the "
             "size phases (default on; false: each phase starts empty, an "
             "A/B switch)"),
    cl::init(true));

static cl::opt<bool> arenaNoLookahead(
    "arena-no-lookahead", cl::Hidden,
    cl::desc("With --rewrite: no lookahead (SchedTuning::lookahead)"),
    cl::init(false));
static cl::opt<bool> arenaNoGroupFixpoint(
    "arena-no-group-fixpoint", cl::Hidden,
    cl::desc("With --rewrite=dag: visit the Boolean layer after every group "
             "phase, not only when a phase fires nothing "
             "(SchedTuning::groupFixpoint; untuned; docs/design/Arena.md, "
             "\"Group phases to a fixpoint\")"),
    cl::init(false));
static cl::opt<unsigned> arenaDefer(
    "arena-defer", cl::Hidden,
    cl::desc("With --rewrite: chains of one AC operator flattened at their "
             "top, 0 off, 1 and / or, 2 every AC operator (default 2 with "
             "--rewrite=dag, untuned; 0 with port; docs/design/Arena.md, "
             "\"Deferral of AC chains\")"),
    cl::init(arena::rw::kDefaultDefer));
static cl::opt<bool> reportPhases(
    "report-phases", cl::Hidden,
    cl::desc("With --rewrite: the lines rewrite.phases (seconds per phase) "
             "and rewrite.work (the engine's counters)"),
    cl::init(false));
static cl::opt<bool> arenaNoRevisit(
    "arena-no-revisit", cl::Hidden,
    cl::desc("With --rewrite: no revisits of rejected candidates "
             "(SchedTuning::revisit)"),
    cl::init(false));
static cl::opt<bool> arenaNoFanoutRevisit(
    "arena-no-fanout-revisit", cl::Hidden,
    cl::desc("With --rewrite: no revisits on fanout changes "
             "(SchedTuning::fanoutRevisit)"),
    cl::init(false));

static cl::opt<bool> arenaCheckGain(
    "arena-check-gain", cl::Hidden,
    cl::desc("With --rewrite: the engine's check mode (Rewriter::"
             "setCheckGain: estimates, reused probes and potentials "
             "recomputed and compared; slow)"),
    cl::init(false));

static cl::opt<std::string> arenaLog(
    "arena-log",
    cl::desc("With --rewrite: write <prefix>.log, .rules.json, .in.terms and "
             ".out.terms (the certificate: sea-arena-certify, next to "
             "sea-terms; utils/arena-certify.py in a source checkout)"),
    cl::init(""));

static cl::opt<std::string> arenaDumps(
    "arena-dumps",
    cl::desc("With --arena-log: terms, smt2 or terms,smt2 (default terms)"),
    cl::init("terms"));

static cl::opt<bool> arenaLogInputRef(
    "arena-log-input-ref",
    cl::desc("With --arena-log: the log names <prefix>.in.terms and its hash "
             "instead of defining the input"),
    cl::init(false));

static cl::opt<std::string> certify(
    "certify", cl::ValueOptional,
    cl::desc("With --arena-log: check the certificate with "
             "sea-arena-certify (next to sea-terms; utils/arena-certify.py "
             "in a source checkout); =auto (default), lean, python or both"),
    cl::init(""));

static cl::opt<std::string>
    leanBin("lean-bin", cl::value_desc("dir"),
            cl::desc("With --certify: the Lean tools' directory (before "
                     "$SEA_ARENA_LEAN; never PATH)"),
            cl::init(""));

static cl::opt<std::string>
    seaBin("bin", cl::value_desc("dir"),
           cl::desc("With --certify: the directory of sea-arena-certify or "
                    "arena-certify.py (default: next to sea-terms, else the "
                    "source tree's utils/)"),
           cl::init(""));

static cl::opt<std::string>
    outTerms("out-terms",
             cl::desc("Write the (rewritten) query as a term file (- for "
                      "stdout)"),
             cl::init(""));

static cl::opt<std::string>
    outSmt2("out-smt2",
            cl::desc("Write the (rewritten) query as SMT-LIB, z3's printer "
                     "(- for stdout)"),
            cl::init(""));

static cl::opt<sea::solver::Smt2Dialect> smt2Dialect(
    "smt2-dialect", cl::desc("The SMT-LIB of --out-smt2"),
    cl::init(sea::solver::Smt2Dialect::Native),
    cl::values(clEnumValN(sea::solver::Smt2Dialect::Native, "z3",
                          "z3's names (default)"),
               clEnumValN(sea::solver::Smt2Dialect::Portable, "portable",
                          "for z3, Yices and Bitwuzla (Smt2Dialect.hh)")));

static cl::opt<std::string>
    solve("solve",
          cl::desc("Solve the (rewritten) query: z3, yices or "
                   "bitwuzla"),
          cl::init(""));

static cl::opt<uint64_t>
    rlimit("rlimit",
           cl::desc("With --solve=z3: z3's resource limit (deterministic; "
                    "0: none)"),
           cl::init(0));

static cl::opt<bool> z3PlantDivRem(
    "z3-plant-divrem", cl::Hidden,
    cl::desc("Test only: act as if z3 refused its internal division "
             "operators"));

static cl::opt<std::string> z3Tactic(
    "z3-tactic",
    cl::desc("With --solve=z3: aig (default when every root is in the "
             "Boolean / bit-vector layer: (then bit-blast aig sat); "
             "any other input, with an Int / Real term or an uninterpreted "
             "function or sort, gets z3's own default tactic, as stated in "
             "solve.z3-tactic), bitblast ((then bit-blast sat)), "
             "postblast (z3's qfbv stage after the bit-blast: solve-eqs, aig, "
             "sat), default (z3's own: the qfbv "
             "tactic for a QF_BV query) or a z3 "
             "tactic expression. aig, bitblast and postblast give z3 the "
             "query by operators its bit-blaster has circuits for (a division "
             "as bvudiv_i, with the zero divisor as an ite)"),
    cl::init("aig"));

static cl::opt<unsigned>
    timeout("timeout",
            cl::desc("With --solve: a time limit in seconds (0: none; not "
                     "deterministic: prefer --rlimit with z3)"),
            cl::init(0));

static cl::opt<std::string>
    yicesLogic("yices-logic",
               cl::desc("With --solve=yices: the context's logic"),
               cl::init(""));

static cl::list<std::string>
    yicesParams("yices-param",
                cl::desc("With --solve=yices: a search parameter key=value "
                         "(repeatable)"));

static cl::opt<std::string>
    modelOut("model",
             cl::desc("With --solve: on sat, write the value of every atom "
                      "to this file"),
             cl::init(""));

static cl::opt<std::string> arraysStage(
    "arrays-stage", cl::value_desc("prefix"),
    cl::desc("Stage 1 of sea-qfabv: refuse an input outside one-dimensional "
             "arrays of bit-vectors indexed by bit-vectors (before any "
             "work), then the rules of sea-vc --simplify --simplify-arrays "
             "and the Ackermann reduction of the base arrays, logged: "
             "<prefix>.log, .in.terms, .out.terms (pure bit-vector, the "
             "plain form a later log can name by hash). Excludes --rewrite, "
             "--solve and the outputs (docs/design/QfbvDriver.md, \"QF_ABV\")"),
    cl::init(""));

static cl::opt<bool> agent("agent",
                           cl::desc("Print a terse guide for agents and exit"),
                           cl::init(false));

static const char *const agentGuide =
    R"(sea-terms agent guide (plain, terse)
WHAT: the driver of the arena term format (docs/design/ArenaFormat.md):
  reads a term file (sea-vc --terms; the Boolean / bit-vector layer) or an
  SMT-LIB file, optionally rewrites it in the arena with a certificate log,
  and writes a term file, SMT-LIB, or solves it. Installed with
  sea-arena-check, sea-arena-certify and sea-qfbv (docs/Release.md,
  "Certified workflow"). The converters (SMT-LIB -> Expr, term file ->
  Expr, Expr -> term file / SMT-LIB) are untrusted: the certificate covers
  only the arena's .in.terms -> .out.terms (sea-arena-certify: the Lean
  checker or sea-arena-check).
TYPICAL:
  sea-vc p.mlir --seam --terms > q.terms     # the query sea-vc solves
  sea-terms q.terms --solve=z3 --rlimit=50000000
  sea-terms q.terms --solve=yices --model=m.txt
  sea-terms q.terms --out-smt2=q.smt2 --smt2-dialect=portable
  sea-terms q.terms --rewrite=dag --arena-log=p --out-terms=r.terms
  sea-arena-check p.log --input p.in.terms --output p.out.terms \
    --rules p.rules.json
  sea-terms q.terms --rewrite=dag --arena-log=p --certify=both
  sea-terms q.smt2 --out-terms=q.terms        # SMT-LIB -> terms (arrays: app)
INPUT: positional file or - (stdin); --from=auto|terms|smt2 (auto: a term
  file iff its first non-comment line starts with `sea-terms`). The term
  reader takes `sea-terms 1` files of the Boolean / bit-vector layer: an
  atom is the constant of its name and sort; app and the sort other are
  refused (terms.not-bv). `sea-terms 2 bv arrays` (sea-vc --terms
  --terms-arrays) adds bit-vector arrays: select, store, const-array;
  another version or layer is refused (terms.format, terms.layer);
  --out-terms keeps the layer. The layer ptr-erasure (`sea-terms 2 bv
  ptr-erasure`, written by sea-vc --rewrite-log) is read as a header; its
  operators are apps, so such a file is refused as terms.not-bv. SMT-LIB:
  z3 parses it, the asserts conjoined; distinct (pairwise disequalities), bvcomp, rotate_left / right,
  ext_rotate_left / right and repeat are written with the operators of
  the term format; another operator z3 has and Expr has not is an error
  smt.unsupported naming it (z3's parse errors: smt.z3-internal).
  --bv-only: refuse an input with a term outside the Boolean /
  bit-vector layer (terms.not-bv; SMT-LIB input otherwise converts it to
  app / other).
REWRITE: --rewrite=port|dag: the arena BV slice on the conjunction of the
  roots (one root); --arena-log=<p> (with --arena-dumps, --arena-log-input-
  ref as in sea-rewrite-bench): <p>.log, .rules.json, .in.terms, .out.terms.
  --rewrite-effort=full|fast (full): fast bounds root elimination and
  solve-eqs to 32 rounds / phases each and skips the whole-cone check of
  their fixpoint (no round-cap warning at the preset bound; capped= still
  reported): faster, less reduced, every step certified as with full. An
  explicit --root-elim-rounds / --solve-eqs-rounds replaces the preset
  bound and warns when reached; fast never runs the whole-cone check.
  --rewrite-root-elim (off by default): after the size rules, rounds of
  root elimination: a root conjunct x = t (t = x, iff, a literal) defines
  x, and x becomes t in the other conjuncts (one subst step each; the
  definition stays); constants always, x = y / x = t when the estimated
  gain >= --root-elim-min-gain (1); each round is followed by the size
  rules, to the fixpoint. --root-elim-rounds (10000: a safeguard; reaching
  it warns root-elim.round-cap),
  --root-elim-incremental (on: the size phase after a round starts from
  what the round made or left private), --root-elim-const-costed,
  --root-elim-max-def-nodes (0: none), --root-elim-const-terms (on).
  --root-elim-estimate=folds|trial (folds: the merges and immediate folds
  of the rebuild; trial: the size rules applied to the rebuilt nodes in
  the speculation, --root-elim-trial-steps (16) firings per node, and the
  costed kinds only in a round without a constant step);
  --root-elim-term-terms (off): also T = t with T not an atom, and t := x
  of x = t, the orientation of larger gain.
  Untuned numbers and switches. One log and rule file for all phases.
  --rewrite-lin-sums (with --rewrite=dag; off by default): the size rules
  also make every bvadd / bvsub a canonical linear combination (lin.sum:
  coefficients of one term merged, zero ones dropped, constants folded,
  shared linear nodes opened only when the gain allows).
  --rewrite-lin-eqs (on with --rewrite=dag, off with --rewrite=port;
  --rewrite-lin-eqs=false turns it off): last, a phase that makes each
  bit-vector equation with a linear side D = c, D the linear form of l - r
  (lin.eq-diff / -num / -const, class lin), gated by an AIG estimate of
  the whole query; --lin-eqs-form=diff|bal|best (P - N = c, P + c' = N, or
  per site; bal), --lin-eqs-gate=global|site|none, --lin-eqs-order=
  freq|key, --lin-eqs-cost=<eq>,<eq-num>,<adder>,<sub>,<add-num> (4,1,7,
  10,4 per effective bit), --lin-eqs-max-bases (64). Untuned.
  --rewrite-ite-chains (with --rewrite=dag; on by default,
  --rewrite-ite-chains=false turns it off): the size rules also merge ite
  chains with a repeated arm (ite.chain: ite(c, x, ite(d, y, x)) -> ite(c
  or not d, x, y) and its mirror, two inner ites over one arm pair -> one
  ite on a Boolean ite); cost-gated, a shared inner ite stays unless the
  step still pays.
  --rewrite-cmp (with --rewrite=dag; on by default, --rewrite-cmp=false
  turns it off): the size rules also rewrite a comparison with a numeral
  (cmp.slice: x <u 16 -> x[w-1:4] = 0, a zero high slice and a narrow
  compare, the sign bit for x <s 0; cmp.range: (x + k) <u c, x + k
  private, -> x in an interval, its bounds narrowed alike); these two
  rules' gain is counted with cmpCost (a comparison costs its operands'
  width), every other rule's with the adder cost; certified by the class
  cmp.
  --rewrite-extract-ext (with --rewrite=dag; on by default,
  --rewrite-extract-ext=false turns it off): the size rules also read an
  extract of a zero_extend / sign_extend through the extension
  (bv.extract.ext: a slice of v's bits -> a slice of v, of the zero bits
  -> 0, of sign copies -> the sign bit extended); cost-gated under the
  adder cost; certified by the class slice.
  --rewrite-eq-ext (with --rewrite=dag; on by default,
  --rewrite-eq-ext=false turns it off): the size rules also rewrite X = K,
  K a numeral and X a zero_extend / sign_extend of v or a slice of one
  (bv.eq.ext): false when K disagrees with the zero bits or the sign
  copies, else a slice of v = K's bits over it; cost-gated under the adder
  cost; certified by the class slice (an equation against a constant).
  --solve-eqs (on by default with --rewrite=dag, --solve-eqs=false turns
  it off; off with --rewrite=port; docs/design/SolveEqs.md): after the size
  rules (and root elimination, if on), phases of solve-eqs, each followed
  by the size rules: the root equations' orientations x = t are selected
  (T0 constants and T1 original definitions always, one per symbol and per
  equation, cycles broken by fewest uses; then T2 T = t and T3 solved
  forms with units +-1 by trial gain) and committed as one lin step per
  solved form (l = r -> x = t) and one batch subst step per phase for the
  terms and one for the atoms (--solve-eqs-batch=false: one subst step
  per elimination); the definitions stay, unless --solve-eqs-drop-defs=
  on, or auto (default) with --solve and no output file, --model or Lean
  certificate: then drop each root definition x = t whose atom x has no
  other use (kept atoms excepted): it becomes true (one w step for all),
  and the claim is output <=> exists hidden . input (certify: claim=
  exists). =on with --model is a usage error (no model extension); =on
  with a Lean certificate is checked (the w step; auto stays off then). Root elimination
  stays an option: --rewrite-root-elim (then root elimination's rounds
  run first). --solve-eqs-tier=1|2|3 (3), --solve-eqs-rounds (10000, a
  safeguard: to the fixpoint), --solve-eqs-incremental (on),
  --solve-eqs-trials (1000 per phase), --solve-eqs-min-gain (1),
  --solve-eqs-cost=dropped|kept (the cost oracle prices the output without
  or with the eliminated definitions; dropped), --solve-eqs-nonlinear-
  penalty=N (0: cost per occurrence of an eliminated symbol under a
  nonlinear operator; nonzero also costs T1), --solve-eqs-keep=<atoms>,
  --solve-eqs-must=<atoms>, --solve-eqs-project=<atoms> (QEL-style: these
  must go, every other atom stays); an unknown atom name, or one both
  kept and must, is a usage error. Untuned numbers and switches.
  --report-cost (on with --solve-eqs): the line rewrite.cost.
WORKLOAD: --workload=w1|w3 transforms the input first (a test and
  benchmark generator of solve-eqs): w1 names every intermediate node by a
  fresh atom sew.<n> and a root definition; w3 also writes definitions in
  adversarial forms (n = v, v - a = b + ..., v + b = a), adds cyclic pairs
  (--workload-cycles=<percent>, 20) and unit-3 sums (--workload-odd, 0)
  and shuffles the root; --workload-seed (1). The output files and the
  rewrite take the transformed query.
  The outputs below are of the rewritten query. --certify[=auto|lean|
  python|both]: check the certificate just written with sea-arena-certify
  (lean: the Lean checker; python: sea-arena-check with the rule file;
  auto: lean with a Lean directory, else python); rejected ->
  terms.certify, exit 1. sea-arena-certify (or arena-certify.py): --bin
  DIR, else next to sea-terms (an install), else utils/ of this build's
  source tree ($SEA_BIN is sea-qfbv's, not read here). Lean tools
  (experiments and validation; not shipped): --lean-bin DIR, else
  $SEA_ARENA_LEAN (must hold sea-arena-elab and sea-arena-vcheck);
  nothing else, never PATH (Lean has many versions).
  sea-terms passes what it found: --checker=lean|both --lean-bin=<dir>,
  or --checker=python, and --bin=<the script's dir>.
OUTPUT FILES: --out-terms=<f> (a fresh import: ids 0.. in post order, so a
  term file read and written again is byte-identical); --out-smt2=<f>
  (--smt2-dialect=z3|portable); --model=<f> (below). - is stdout; then
  the key: value lines below go to stderr, so stdout is the file alone
  (sea-terms q.terms --out-smt2=- | z3 -in); one file at most on -.
SOLVE: --solve=z3|yices|bitwuzla on the (rewritten) roots. z3:
  --z3-tactic=aig|bitblast|postblast|default|<tactic> (aig): aig is
  (then bit-blast aig sat), bitblast (then bit-blast sat), postblast z3's
  qfbv stage after the bit-blast (solve-eqs, aig, sat); no
  word-level preprocessing, the arena did it. These three give z3 the
  query by operators its bit-blaster has circuits for: bvule for bvult,
  bvadd for bvsub, ..., a bvudiv / bvsdiv / bvurem / bvsrem / bvsmod
  (which it refuses) as its internal bvudiv_i, ... with the zero divisor
  as an ite. Only z3 gets them, no output file. A tactic expression gets
  the operators as they are: start it with simplify for a division.
  default: z3's own (qfbv
  for a QF_BV query). The default aig is for an input of the Boolean /
  bit-vector layer; any other gets z3's own tactic (solve.z3-tactic:
  default (non-bv input)); an explicit value is used as given. Yices and Bitwuzla: the default configuration. Limits: --rlimit=N (z3 only; deterministic: use
  it), --timeout=S (any backend), --yices-logic, --yices-param=k=v.
  --model=<f>: on sat, every atom's value:
    sea-terms-model 1
    "<name>" bool true|false
    "<name>" bv<w> <decimal value>
  names quoted as in the term format, lines sorted by name; the names are
  the atoms' (sea-vc --terms: the VC's symbol names).
OUTPUT (stdout, or stderr when an output file is -; key: value):
  tool.version: <v>
  input: <path> format=terms|smt2 roots=<n>
  rewrite: policy=<p> fired=<n> nodes-before=<n> nodes-after=<n>
    effort=full|fast
  rewrite.phases: import=<s> rewrite=<s> export=<s> solve-eqs=<s> lin-eqs=<s>
                                    (--report-phases: seconds per phase)
  rewrite.work: calls=<n> fired=<n> costed=<n> rejected=<n> idle=<n>
    woken=<n> rounds=<n> merged=<n> revisits=<n> fanout-revisits=<n>
    lookahead=<ran>/<chosen> groups=<phases>/<proposed>/<fired>
    held=<held>/<woken> probes=<computed>/<reused> over-budget=<n>
                                    (--report-phases: the engine's counters;
                                    held: nodes kept back until the group
                                    phases fire nothing, and queued then;
                                    over-budget: tries, candidates and
                                    groups a budget dropped in the first
                                    size phase)
  rewrite.root-elim: rounds=<n> fired=<n> const=<n> lit=<n> const-term=<n>
    atom=<n> term=<n> skip-occurs=<n> skip-gain=<n> skip-size=<n>
    skip-eliminated=<n> made=<n> gain=<n> phases=<n> size-fired=<n>
    nodes-size=<n> capped=0|1 sweep-fired=<n>
                                    (--rewrite-root-elim; phases: the size
                                    phases after a root-elim round;
                                    nodes-size: after the first size phase;
                                    capped: stopped at --root-elim-rounds
                                    before the fixpoint; sweep-fired: steps
                                    of the whole-cone size phases that
                                    check the incremental fixpoint)
    rewrite: fired= counts the first size phase only; the later phases go to
    size-fired= of rewrite.root-elim.
  rewrite.lin-eqs: sites=<n> fired=<n> diff=<n> num=<n> const=<n> gated=<n>
    bal=<n> aliased=<n> idle=<n> over-budget=<n> est-before=<n>
    est-delta=<n> form=<f> gate=<g> size-fired=<n> seconds=<s>   (--rewrite-lin-eqs; sites: equations
                                    that would change; aliased: forms
                                    that are another candidate's node,
                                    not offered; gated: kept by the
                                    gate; bal: fired as P + c' = N; est-*:
                                    the AIG estimate before, its change)
  rewrite.root-elim2: term-term=<n> reversed=<n> trials=<n> trial-steps=<n>
    trial-fanout=<n> seconds=<s>    (only with --root-elim-estimate=trial or
                                    --root-elim-term-terms; reversed: x = t
                                    used as t := x; trial-fanout: rule builds
                                    skipped in a trial for reading a fanout;
                                    seconds: in the rounds, size phases
                                    excluded)
  rewrite.solve-eqs: phases=<n> fired=<n> steps=<n> dropped=<n> t0=<n>
    t1=<n> t2=<n> t3=<n>
    oriented=<n> t4-odd=<n> t4-even=<n> cycle-dropped=<n> skip-keep=<n>
    skip-eliminated=<n> skip-occurs=<n> skip-quiet=<n> skip-reserved=<n>
    unowned=<n> stale=<n> vanished=<n> must-left=<n> size-phases=<n>
    size-fired=<n> capped=0|1 sweep-fired=<n> drop-pending=<n>
    drop-size-fired=<n>
                                    (--solve-eqs; capped: stopped at
                                    --solve-eqs-rounds before the
                                    fixpoint; sweep-fired: as for
                                    root-elim; fired: eliminations,
                                    by tier t0..t3; steps: subst steps;
                                    dropped: definitions removed by w
                                    steps; drop-pending: the definitions
                                    the last size phase took as gone
                                    (with drop-def), drop-size-fired: its
                                    steps; oriented: lin steps; t4: reserved
                                    units counted; skip-*: candidates not
                                    used, per phase)
  rewrite.solve-eqs2: candidates=<t0>,<t1>,<t2>,<t3>,<t4> trials=<n>
    trial-budget=<n> gain=<n> made=<n> cc-classes=<n> cc-members=<n>
    cc-merges=<n> cc-const-atoms=<n> seconds=<s>
                                    (cc-*: the census of the congruence
                                    closure over the root equalities, last
                                    phase; 0 unless --solve-eqs-census)
  rewrite.cost: after=<adderCost> residual=<adderCost> droppable=<n>
                                    (--report-cost, --solve-eqs; residual:
                                    without the definitions drop-def would
                                    remove)
  workload: kind=w1|w3 named=<n> reversed=<n> moved=<n> cyclic=<n> odd=<n>
  arena-log: <prefix> steps=<n>
  certify: ok|partial checker=lean|python|both claim=equivalence|exists|none
                                    (--certify; the checker's claim line)
  certify.lean-bin: <dir>           (--certify with lean or both: the
                                    Lean tools' directory)
  rewrite-time: <seconds>           (--rewrite: from the start, reading,
                                    rewrite, log and --certify included)
  out-terms: <path> nodes=<n> roots=<n>
  out-smt2: <path>
  result: sat|unsat|unknown
  solve.reason-unknown: <text>      (unknown, if the backend says)
  solve.z3-tactic: <tactic>|default|default (non-bv input) (z3)
  solve.rlimit-count: <n>           (z3)
  solve-time: <seconds>
  model: <path> atoms=<n>
  arrays-stage: nodes-before= nodes-after= firings= steps= unclassed=
    arrays= selects= cells= pairs= lemmas= reader-steps= rewrite-time=
    ack-time=                       (--arrays-stage)
ARRAYS: --arrays-stage=<p> (stage 1 of sea-qfabv; docs/design/QfbvDriver.md,
  "QF_ABV"): the fragment check before any work (one-dimensional arrays,
  bit-vector index and element; refusals terms.quantifier, terms.uf,
  terms.array-nested, terms.array-bool-elem, terms.array-sort,
  terms.array-op, terms.not-bv, terms.sort), then the Expr rewriter of
  sea-vc --simplify --simplify-arrays, the reader's form (an n-ary
  operator of one argument -> its argument, logged), the Ackermann
  reduction; the rewrite log with the layer arrays: <p>.log, .in.terms,
  .out.terms (pure bit-vector, the form sea-terms reads and writes again
  byte for byte). After the rules: terms.array-ext (an equation of arrays
  left), terms.array-kept, terms.name-clash; terms.plain-form (the output
  does not read back to the same bytes: a bug). No --rewrite, --solve,
  --bv-only, --arena-log, --certify, --workload or outputs with it.
DIAG KINDS: terms.format (malformed term file: <src>:<line>: <what>),
  terms.not-bv (a term outside the Boolean / bit-vector layer), terms.sort,
  terms.input, terms.usage, smt.unsupported (an SMT-LIB operator the
  converter has no form for), smt.z3-internal (z3's parse error), terms.write, terms.solve, terms.certify
  (rejected, or the checker did not run), terms.certify-partial (warning:
  the verdict is partial), solve-eqs.must-left (warning: a must symbol
  was not eliminated); solver factory kinds
  with prefix terms. (terms.solver-unavailable, terms.limit-unsupported).
EXIT: 0 done (any result), 1 usage, input or output error.
)";

namespace {

int fail(StringRef kind, const Twine &msg) {
  sea::diag::error(kind, msg);
  return 1;
}

bool writeOut(StringRef path, StringRef text, StringRef what) {
  return succeeded(sea::writeFileAtomic(
      path,
      [&](raw_ostream &o) {
        o << text;
        return success();
      },
      "terms.write", what));
}

/// The tools of --certify, resolved once before the rewrite and passed to
/// sea-arena-certify explicitly, so the chooser (auto, the drop-def
/// default) and the runner agree.
struct CertifyTools {
  std::string script;  ///< sea-arena-certify or arena-certify.py
  std::string binDir;  ///< its directory (--bin of the script)
  std::string leanDir; ///< the Lean tools; empty: none found
};

/// Where the Lean tools come from (the usage errors say it).
const char *const leanHow =
    "install the sea-arena-lean binary release "
    "(github.com/seahorn/sea-arena-lean/releases), then pass its bin/ as "
    "--lean-bin or set SEA_ARENA_LEAN";

bool canRun(StringRef dir, StringRef exe) {
  return sys::fs::can_execute(sea::joinClean(dir, exe));
}

/// The Lean tools' directory of --certify, by sea-arena-certify's rule
/// (utils/arena-certify.py, lean_dir): --lean-bin, else $SEA_ARENA_LEAN;
/// it must hold sea-arena-elab and sea-arena-vcheck. Empty if neither is
/// given. Explicit only: never PATH (Lean has many versions; the tools
/// must not depend on the one that happens to be found) and no bundled
/// directory (sea-mlir does not ship the Lean tools). False after a
/// terms.usage error.
bool findLeanDir(std::string &out) {
  const char *env = std::getenv("SEA_ARENA_LEAN");
  for (auto [d, what] :
       {std::pair<std::string, const char *>(leanBin.getValue(), "--lean-bin"),
        {env ? env : "", "SEA_ARENA_LEAN"}}) {
    if (d.empty())
      continue;
    for (StringRef exe : {"sea-arena-elab", "sea-arena-vcheck"})
      if (!canRun(d, exe)) {
        fail("terms.usage", Twine(what) + "=" + d + " has no executable " +
                                exe + "; " + leanHow);
        return false;
      }
    out = d;
    return true;
  }
  return true;
}

/// sea-arena-certify (or arena-certify.py) of --certify: in --bin (it
/// must hold one), else next to this binary (an install), else utils/ of
/// this build's source tree. $SEA_BIN is not read (sea-qfbv's: the
/// directory of sea-terms). False after a terms.usage or terms.certify
/// error.
bool findCertifyScript(const char *argv0, CertifyTools &t) {
  auto inDir = [&](StringRef d) {
    for (StringRef name : {"sea-arena-certify", "arena-certify.py"})
      if (sys::fs::exists(sea::joinClean(d, name))) {
        t.script = std::string(sea::joinClean(d, name));
        t.binDir = d.str();
        return true;
      }
    return false;
  };
  if (!seaBin.empty()) {
    if (inDir(seaBin))
      return true;
    fail("terms.usage",
         "--bin=" + seaBin + " has no sea-arena-certify or arena-certify.py");
    return false;
  }
  std::string exe = sea::mainExecutableRealPath(argv0);
  if (!exe.empty()) {
    StringRef dir = sys::path::parent_path(exe);
    if (sys::fs::exists(sea::joinClean(dir, "sea-arena-certify")) && inDir(dir))
      return true;
    std::string src = sea::buildSourceTree(exe);
    if (!src.empty() && inDir(sea::joinClean(src, "utils")))
      return true;
  }
  fail("terms.certify",
       "no sea-arena-certify next to sea-terms (an install) and no "
       "utils/arena-certify.py of a source tree (a build directory); "
       "--bin DIR names its directory");
  return false;
}

/// Runs \p t.script on the files of --arena-log with \p which (lean,
/// python or both: never auto) and the directories of \p t; \p checker /
/// \p verdict / \p claim / \p leanUsed from its lines, \p errors its error
/// lines. 0, or the exit status after a terms.certify error.
int runCertify(const CertifyTools &t, StringRef which, std::string &checker,
               std::string &verdict, std::string &claim, std::string &leanUsed,
               std::vector<std::string> &errors) {
  const std::string &script = t.script;
  auto python = sys::findProgramByName("python3");
  if (!python)
    return fail("terms.certify", "no python3 on PATH");
  const std::string p = arenaLog;
  std::vector<std::string> args = {*python,
                                   script,
                                   p + ".log",
                                   "--input",
                                   p + ".in.terms",
                                   "--output",
                                   p + ".out.terms",
                                   "--rules",
                                   p + ".rules.json",
                                   "--checker=" + which.str(),
                                   "--bin=" + t.binDir};
  if (which != "python")
    args.push_back("--lean-bin=" + t.leanDir);
  SmallString<128> outPath;
  if (sys::fs::createTemporaryFile("sea-terms-certify", "txt", outPath))
    return fail("terms.certify", "cannot create a temporary file");
  FileRemover remove(outPath);
  std::optional<StringRef> redirects[] = {std::nullopt, StringRef(outPath),
                                          std::nullopt};
  std::vector<StringRef> argv(args.begin(), args.end());
  std::string err;
  int rc =
      sys::ExecuteAndWait(*python, argv, std::nullopt, redirects, 0, 0, &err);
  auto buf = MemoryBuffer::getFile(outPath);
  if (!buf)
    return fail("terms.certify", "cannot read the checker's output");
  StringRef text = (*buf)->getBuffer();
  while (!text.empty()) {
    auto [line, rest] = text.split('\n');
    text = rest;
    if (line.consume_front("checker: "))
      checker = line.str();
    else if (line.consume_front("lean-bin: "))
      leanUsed = line.str();
    else if (line.consume_front("verdict: "))
      verdict = line.str();
    else if (line.consume_front("claim: ") ||
             line.consume_front("lean.claim: "))
      // the checker's claim: the exists-claim names "exists", the
      // equivalence "<=>" (Python) or "equivalent" (Lean); else none
      claim = line.contains("exists") ? "exists"
              : line.contains("<=>") || line.contains("equivalent")
                  ? "equivalence"
                  : "none";
    else if (line.starts_with("error: ") || line.starts_with("lean.error: "))
      errors.push_back(line.str());
  }
  if (rc < 0 || rc == 2 || verdict.empty())
    return fail("terms.certify",
                sys::path::filename(script) + " exited " + Twine(rc) +
                    (err.empty() ? "" : ": " + err) +
                    " without a verdict (its stderr has the reason)");
  return 0;
}

bool isConstant(const Expr &e) {
  return isOpX<FAPP>(e) && e->arity() == 1 && isOpX<FDECL>(e->first());
}

/// The constants of \p roots' cones.
std::vector<Expr> constantsOf(ArrayRef<Expr> roots) {
  std::vector<Expr> out;
  std::set<const ENode *> seen;
  std::vector<Expr> stack(roots.begin(), roots.end());
  while (!stack.empty()) {
    Expr e = stack.back();
    stack.pop_back();
    if (!seen.insert(e.get()).second)
      continue;
    if (isConstant(e)) {
      out.push_back(e);
      continue;
    }
    for (auto it = e->args_begin(); it != e->args_end(); ++it)
      stack.push_back(Expr(*it));
  }
  return out;
}

std::string printed(const Expr &e) {
  std::ostringstream s;
  s << *e;
  return s.str();
}

} // namespace

int main(int argc, char **argv) {
  InitLLVM y(argc, argv);
  sea::log::init();
  struct Summary {
    ~Summary() { sea::diag::printSummary(); }
  } summary;
  sea::Stopwatch runWatch; // rewrite-time: from the start
  sea::setVersionPrinter("sea-terms");
  cl::ParseCommandLineOptions(argc, argv,
                              "Read, rewrite, write and solve a term file\n");
  if (agent) {
    sea::printAgentGuide(outs(), agentGuide, argv[0]);
    return 0;
  }
  // an output file on stdout (-) keeps stdout to itself: the key: value
  // lines go to stderr (as sea-vc --smt2=-)
  const bool fileOnStdout =
      outTerms == "-" || outSmt2 == "-" || modelOut == "-";
  raw_ostream &lines = fileOnStdout ? errs() : outs();
  lines << "tool.version: " << sea::versionString() << "\n";
  if (inputFilename.empty())
    return fail("terms.usage", "give an input file (a term file or SMT-LIB)");

  // usage checks before any work
  arena::rw::Policy policy = arena::rw::Policy::Port;
  if (!rewritePolicy.empty() &&
      (!arena::rw::parsePolicy(rewritePolicy, policy) ||
       policy == arena::rw::Policy::Reject))
    return fail("terms.usage",
                "--rewrite: port or dag, not '" + rewritePolicy + "'");
  arena::LogFiles logFiles(arenaLog);
  if (!arena::parseLogDumps(arenaDumps, logFiles))
    return fail("terms.usage",
                "--arena-dumps: a list of terms and smt2, not '" + arenaDumps +
                    "'");
  logFiles.inputByRef = arenaLogInputRef;
  if (rewritePolicy.empty() &&
      (rewriteRootElim || rootElimRounds.getNumOccurrences() ||
       rootElimMinGain.getNumOccurrences() ||
       rootElimConstCosted.getNumOccurrences() ||
       rootElimMaxDef.getNumOccurrences() ||
       rootElimConstTerms.getNumOccurrences() ||
       rootElimEstimate.getNumOccurrences() ||
       rootElimTrialSteps.getNumOccurrences() ||
       rootElimTermTerms.getNumOccurrences()))
    return fail("terms.usage", "--rewrite-root-elim and --root-elim-* need "
                               "--rewrite");
  if (!rewriteRootElim && (rootElimRounds.getNumOccurrences() ||
                           rootElimMinGain.getNumOccurrences() ||
                           rootElimConstCosted.getNumOccurrences() ||
                           rootElimMaxDef.getNumOccurrences() ||
                           rootElimConstTerms.getNumOccurrences() ||
                           rootElimEstimate.getNumOccurrences() ||
                           rootElimTrialSteps.getNumOccurrences() ||
                           rootElimTermTerms.getNumOccurrences() ||
                           rootElimIncremental.getNumOccurrences()))
    return fail("terms.usage", "--root-elim-* need --rewrite-root-elim");
  if (rewriteEffort != "full" && rewriteEffort != "fast")
    return fail("terms.usage",
                "--rewrite-effort: full or fast, not '" + rewriteEffort + "'");
  if (rewriteEffort.getNumOccurrences() && rewritePolicy.empty())
    return fail("terms.usage", "--rewrite-effort needs --rewrite");
  if (rootElimEstimate != "folds" && rootElimEstimate != "trial")
    return fail("terms.usage", "--root-elim-estimate: folds or trial, not '" +
                                   rootElimEstimate + "'");
  if (rootElimTrialSteps.getNumOccurrences() && rootElimEstimate != "trial")
    return fail("terms.usage",
                "--root-elim-trial-steps needs --root-elim-estimate=trial");
  const bool linEqsOn =
      rewriteLinEqs.getNumOccurrences()
          ? bool(rewriteLinEqs)
          : policy == arena::rw::Policy::Dag && !rewritePolicy.empty();
  if (!linEqsOn &&
      (linEqsForm.getNumOccurrences() || linEqsGate.getNumOccurrences() ||
       linEqsOrder.getNumOccurrences() || linEqsCost.getNumOccurrences() ||
       linEqsMaxBases.getNumOccurrences()))
    return fail("terms.usage",
                "--lin-eqs-* need the lin-eqs phase (on with --rewrite=dag; "
                "--rewrite-lin-eqs with --rewrite=port)");
  if (rewriteLinEqs.getNumOccurrences() && rewritePolicy.empty())
    return fail("terms.usage", "--rewrite-lin-eqs needs --rewrite");
  const bool solveEqsOpts =
      solveEqsRounds.getNumOccurrences() ||
      solveEqsIncremental.getNumOccurrences() ||
      solveEqsTier.getNumOccurrences() || solveEqsCost.getNumOccurrences() ||
      solveEqsNonlinear.getNumOccurrences() ||
      solveEqsTrials.getNumOccurrences() ||
      solveEqsMinGain.getNumOccurrences() ||
      solveEqsBatch.getNumOccurrences() || solveEqsCensus.getNumOccurrences() ||
      solveEqsDropDefs.getNumOccurrences() || !solveEqsKeep.empty() ||
      !solveEqsMust.empty() || !solveEqsProject.empty();
  // solve-eqs: on by default with --rewrite=dag (root elimination stays
  // an option, --rewrite-root-elim)
  const bool solveEqsOn =
      rewriteSolveEqs.getNumOccurrences()
          ? bool(rewriteSolveEqs)
          : policy == arena::rw::Policy::Dag && !rewritePolicy.empty();
  if (rewritePolicy.empty() &&
      (rewriteSolveEqs.getNumOccurrences() || reportCost))
    return fail("terms.usage", "--solve-eqs and --report-cost need --rewrite");
  if (!solveEqsOn && solveEqsOpts)
    return fail("terms.usage", "--solve-eqs-* need --solve-eqs");
  if (solveEqsTier < 1 || solveEqsTier > 3)
    return fail("terms.usage", "--solve-eqs-tier: 1, 2 or 3, not " +
                                   std::to_string(solveEqsTier));
  if (!llvm::is_contained({"auto", "on", "off"}, solveEqsDropDefs.getValue()))
    return fail("terms.usage", "--solve-eqs-drop-defs: auto, on or off, not '" +
                                   solveEqsDropDefs + "'");
  if (solveEqsCost != "dropped" && solveEqsCost != "kept")
    return fail("terms.usage", "--solve-eqs-cost: dropped or kept, not '" +
                                   solveEqsCost + "'");
  if (!solveEqsProject.empty() &&
      (!solveEqsKeep.empty() || !solveEqsMust.empty()))
    return fail("terms.usage",
                "--solve-eqs-project excludes --solve-eqs-keep / -must");
  if (rewriteCmp.getNumOccurrences() && rewriteCmp &&
      policy != arena::rw::Policy::Dag)
    return fail("terms.usage", "--rewrite-cmp needs --rewrite=dag");
  if (rewriteExtractExt.getNumOccurrences() && rewriteExtractExt &&
      policy != arena::rw::Policy::Dag)
    return fail("terms.usage", "--rewrite-extract-ext needs --rewrite=dag");
  if (rewriteEqExt.getNumOccurrences() && rewriteEqExt &&
      policy != arena::rw::Policy::Dag)
    return fail("terms.usage", "--rewrite-eq-ext needs --rewrite=dag");
  if (rewriteLinSums && policy != arena::rw::Policy::Dag)
    return fail("terms.usage", "--rewrite-lin-sums needs --rewrite=dag");
  if (rewriteIteChains.getNumOccurrences() && rewriteIteChains &&
      policy != arena::rw::Policy::Dag)
    return fail("terms.usage", "--rewrite-ite-chains needs --rewrite=dag");
  if (!arenaLog.empty() && rewritePolicy.empty())
    return fail("terms.usage", "--arena-log needs --rewrite");
  if ((arenaDumps.getNumOccurrences() || arenaLogInputRef) && arenaLog.empty())
    return fail("terms.usage",
                "--arena-dumps and --arena-log-input-ref need --arena-log");
  if (arenaLogInputRef && !logFiles.terms)
    return fail("terms.usage",
                "--arena-log-input-ref needs --arena-dumps with terms");
  const bool doCertify = certify.getNumOccurrences() > 0;
  CertifyTools certifyTools;
  std::string certifyChecker = certify.empty() ? "auto" : certify.getValue();
  if (solveEqsDropDefs == "on" && !modelOut.empty())
    return fail("terms.usage",
                "--model needs the definitions (the model extension of "
                "drop-def is not implemented)");
  if (doCertify &&
      !llvm::is_contained({"auto", "lean", "python", "both"}, certifyChecker))
    return fail("terms.usage", "--certify: auto, lean, python or both, not '" +
                                   certifyChecker + "'");
  if (doCertify && (arenaLog.empty() || !logFiles.terms))
    return fail("terms.usage",
                "--certify needs --arena-log with the terms dumps");
  if ((leanBin.getNumOccurrences() || seaBin.getNumOccurrences()) && !doCertify)
    return fail("terms.usage", "--lean-bin and --bin need --certify");
  if (certifyChecker == "python" && leanBin.getNumOccurrences())
    return fail("terms.usage", "--lean-bin needs a Lean checker");
  if (doCertify) {
    if (!findCertifyScript(argv[0], certifyTools))
      return 1;
    // python does not look for Lean (as sea-arena-certify)
    if (certifyChecker != "python" && !findLeanDir(certifyTools.leanDir))
      return 1;
    if ((certifyChecker == "lean" || certifyChecker == "both") &&
        certifyTools.leanDir.empty())
      return fail("terms.usage", "--certify=" + certifyChecker +
                                     " needs the Lean tools: " + leanHow);
    // auto resolved here, so sea-arena-certify runs what was chosen
    if (certifyChecker == "auto")
      certifyChecker = certifyTools.leanDir.empty() ? "python" : "lean";
  }
  // auto keeps drop-def off under a Lean certificate (a deliberate default,
  // docs/design/SolveEqs.md, "drop-def"); =on is checked by Lean's w step
  const bool certifyLean =
      doCertify && (certifyChecker == "lean" || certifyChecker == "both");
  std::optional<Backend> backend;
  if (!solve.empty()) {
    if (solve == "z3")
      backend = Backend::Z3;
    else if (solve == "yices")
      backend = Backend::Yices;
    else if (solve == "bitwuzla")
      backend = Backend::Bitwuzla;
    else
      return fail("terms.usage",
                  "--solve: z3, yices or bitwuzla, not '" + solve + "'");
  }
  if (rlimit && backend != Backend::Z3)
    return fail("terms.usage", "--rlimit needs --solve=z3 (z3's resource "
                               "limit; the others have none: --timeout)");
  if (z3Tactic.getNumOccurrences() && backend != Backend::Z3)
    return fail("terms.usage", "--z3-tactic needs --solve=z3");
  if ((timeout || !modelOut.empty()) && !backend)
    return fail("terms.usage", "--timeout and --model need --solve");
  if ((!yicesLogic.empty() || !yicesParams.empty()) &&
      backend != Backend::Yices)
    return fail("terms.usage",
                "--yices-logic and --yices-param need --solve=yices");
  if ((outTerms == "-") + (outSmt2 == "-") + (modelOut == "-") > 1)
    return fail("terms.usage", "at most one output file on stdout (-)");
  if (!workload.empty() && workload != "w1" && workload != "w3")
    return fail("terms.usage", "--workload: w1 or w3, not '" + workload + "'");
  if (workload != "w3" &&
      (workloadSeed.getNumOccurrences() || workloadCycles.getNumOccurrences() ||
       workloadOdd.getNumOccurrences()))
    return fail("terms.usage", "--workload-* need --workload=w3");
  if (workloadCycles > 100 || workloadOdd > 100)
    return fail("terms.usage", "--workload-cycles / -odd: a percent");
  if (smt2Dialect.getNumOccurrences() && outSmt2.empty())
    return fail("terms.usage", "--smt2-dialect needs --out-smt2");

  if (!arraysStage.empty() &&
      (!rewritePolicy.empty() || !solve.empty() || !outTerms.empty() ||
       !outSmt2.empty() || !workload.empty() || bvOnly || !arenaLog.empty() ||
       doCertify))
    return fail("terms.usage",
                "--arrays-stage excludes --rewrite, --solve, --out-terms, "
                "--out-smt2, --workload, --bv-only, --arena-log and "
                "--certify");
  auto buf = MemoryBuffer::getFileOrSTDIN(inputFilename, /*IsText=*/false);
  if (!buf)
    return fail("terms.input", "cannot read '" + inputFilename +
                                   "': " + buf.getError().message());
  StringRef text = (*buf)->getBuffer();
  if (text.trim().empty())
    return fail("terms.input", "'" + inputFilename + "' is empty");
  const bool isTerms = from == From::Terms ||
                       (from == From::Auto && arena::looksLikeTerms(text));

  ExprFactory efac;
  std::vector<Expr> roots;
  if (isTerms) {
    arena::TermsError err;
    if (!arena::readTerms(text, inputFilename, efac, roots, err))
      return fail(err.kind, err.msg);
  } else {
    sea::EZ3 z3(efac);
    // a parse error ends the process through the z3 error handler
    // (sea/Expr/Smt/Z3Error.h)
    Expr e = sea::z3_from_smtlib(z3, text.str());
    if (!e)
      return fail("terms.input",
                  "cannot convert " + inputFilename + " to Expr");
    roots.push_back(e);
  }
  if (bvOnly) {
    arena::TermsError err;
    raw_null_ostream null;
    if (!arena::writeExprTerms(null, efac, roots, /*pureBv=*/true, err))
      return fail(err.kind, err.msg);
  }
  lines << "input: " << inputFilename
        << " format=" << (isTerms ? "terms" : "smt2")
        << " roots=" << roots.size() << "\n";

  if (!arraysStage.empty()) {
    sea_terms::ArraysStageStats st;
    sea_terms::ArraysRefusal why;
    if (!sea_terms::runArraysStage(efac, roots, arraysStage, st, why))
      return fail(why.kind, why.msg);
    lines << "arrays-stage: nodes-before=" << st.nodesBefore
          << " nodes-after=" << st.nodesAfter << " firings=" << st.firings
          << " steps=" << st.steps << " unclassed=" << st.unclassed
          << " arrays=" << st.arrays << " selects=" << st.selects
          << " cells=" << st.cells << " pairs=" << st.pairs
          << " lemmas=" << st.lemmas << " reader-steps=" << st.readerSteps
          << " rewrite-time=" << format("%.3f", st.rewriteSeconds)
          << " ack-time=" << format("%.3f", st.ackSeconds) << "\n";
    return 0;
  }

  if (!workload.empty()) {
    Expr root = roots.empty()       ? mk<TRUE>(efac)
                : roots.size() == 1 ? roots.front()
                                    : mknary<AND>(roots.begin(), roots.end());
    sea_terms::WorkloadOptions wo;
    wo.kind = workload == "w1" ? sea_terms::WorkloadOptions::Kind::W1
                               : sea_terms::WorkloadOptions::Kind::W3;
    wo.seed = workloadSeed;
    wo.cycles = workloadCycles;
    wo.odd = workloadOdd;
    sea_terms::WorkloadStats ws;
    std::string err;
    Expr named;
    if (!sea_terms::makeWorkload(efac, root, wo, named, ws, err))
      return fail("terms.input", "--workload: " + err);
    roots = {named};
    lines << "workload: kind=" << workload << " named=" << ws.named
          << " reversed=" << ws.reversed << " moved=" << ws.moved
          << " cyclic=" << ws.cyclic << " odd=" << ws.odd << "\n";
  }

  if (!rewritePolicy.empty()) {
    // one root: the arena rewrites one Boolean term (runArena)
    Expr root = roots.empty()       ? mk<TRUE>(efac)
                : roots.size() == 1 ? roots.front()
                                    : mknary<AND>(roots.begin(), roots.end());
    arena::ArenaRun r;
    arena::RootElimOptions reOpts;
    // --rewrite-effort=fast: the old bounds, no whole-cone check; explicit
    // round options win
    const bool fast = rewriteEffort == "fast";
    constexpr unsigned kFastRounds = 32;
    reOpts.rounds = fast && !rootElimRounds.getNumOccurrences()
                        ? kFastRounds
                        : unsigned(rootElimRounds);
    reOpts.sweep = !fast;
    reOpts.incremental = rootElimIncremental;
    reOpts.minGain = rootElimMinGain;
    reOpts.constCosted = rootElimConstCosted;
    reOpts.maxDefNodes = rootElimMaxDef;
    reOpts.constTerms = rootElimConstTerms;
    reOpts.estimate = rootElimEstimate == "trial"
                          ? arena::RootElimOptions::Estimate::Trial
                          : arena::RootElimOptions::Estimate::Folds;
    reOpts.trialSteps = rootElimTrialSteps;
    reOpts.termTerms = rootElimTermTerms;
    std::vector<std::string> machineOpts;
    if (rewriteLinSums)
      machineOpts.push_back("lin.sum");
    if (rewriteIteChains && policy == arena::rw::Policy::Dag)
      machineOpts.push_back("ite.chain");
    if (rewriteCmp && policy == arena::rw::Policy::Dag)
      machineOpts.push_back("cmp");
    if (rewriteExtractExt && policy == arena::rw::Policy::Dag)
      machineOpts.push_back("extract.ext");
    if (rewriteEqExt && policy == arena::rw::Policy::Dag)
      machineOpts.push_back("eq.ext");
    if (solveEqsOn) {
      // tag names: atoms of the query, keep and must disjoint; checked
      // before runArena writes any file
      std::set<std::string> atomNames;
      for (const Expr &c : constantsOf({root}))
        atomNames.insert(printed(c->first()->first()));
      std::set<std::string> keepSet(solveEqsKeep.begin(), solveEqsKeep.end());
      std::string unknown, both;
      for (const auto *names : {&solveEqsKeep, &solveEqsMust, &solveEqsProject})
        for (const std::string &n : *names)
          if (!atomNames.count(n))
            unknown += (unknown.empty() ? "" : ", ") + n;
      for (const std::string &n : solveEqsMust)
        if (keepSet.count(n))
          both += (both.empty() ? "" : ", ") + n;
      if (!unknown.empty())
        return fail("terms.usage",
                    "--solve-eqs-keep / -must / -project: no atom named " +
                        unknown);
      if (!both.empty())
        return fail("terms.usage",
                    "--solve-eqs-keep and --solve-eqs-must both name " + both);
    }
    arena::SolveEqsRun seRun;
    seRun.options.rounds = fast && !solveEqsRounds.getNumOccurrences()
                               ? kFastRounds
                               : unsigned(solveEqsRounds);
    seRun.sweep = !fast;
    seRun.incremental = solveEqsIncremental;
    seRun.options.maxTier = arena::solve::Tier(solveEqsTier.getValue());
    seRun.options.trials = solveEqsTrials;
    seRun.options.minGain = solveEqsMinGain;
    seRun.dropDefs = solveEqsCost == "dropped";
    seRun.nonlinearPenalty = solveEqsNonlinear;
    seRun.keep.assign(solveEqsKeep.begin(), solveEqsKeep.end());
    seRun.must.assign(solveEqsMust.begin(), solveEqsMust.end());
    seRun.project.assign(solveEqsProject.begin(), solveEqsProject.end());
    seRun.options.batch = solveEqsBatch;
    seRun.options.census = solveEqsCensus;
    // drop-def: on when the output goes to a solver, off when the rewritten
    // file is the output (or a model of the input is asked for: the model
    // extension over dropped definitions is not implemented)
    // (auto stays off with a Lean certificate: see certifyLean)
    seRun.dropDefsOutput =
        solveEqsDropDefs == "on" ||
        (solveEqsDropDefs == "auto" && !solve.empty() && outTerms.empty() &&
         outSmt2.empty() && modelOut.empty() && !certifyLean);
    arena::LinEqOptions leOpts;
    if (linEqsForm == "bal")
      leOpts.form = arena::LinEqOptions::Form::Bal;
    else if (linEqsForm == "best")
      leOpts.form = arena::LinEqOptions::Form::Best;
    else if (linEqsForm == "diff")
      leOpts.form = arena::LinEqOptions::Form::Diff;
    else
      return fail("terms.usage", "--lin-eqs-form: diff, bal or best");
    if (linEqsGate == "site")
      leOpts.gate = arena::LinEqOptions::Gate::Site;
    else if (linEqsGate == "none")
      leOpts.gate = arena::LinEqOptions::Gate::None;
    else if (linEqsGate != "global")
      return fail("terms.usage", "--lin-eqs-gate: global, site or none");
    if (linEqsOrder == "key")
      leOpts.order = arena::LinEqOptions::Order::Key;
    else if (linEqsOrder != "freq")
      return fail("terms.usage", "--lin-eqs-order: freq or key");
    if (!linEqsCost.empty()) {
      if (linEqsCost.size() != 5)
        return fail("terms.usage", "--lin-eqs-cost: five numbers");
      leOpts.cost.eqBit = linEqsCost[0];
      leOpts.cost.eqNumBit = linEqsCost[1];
      leOpts.cost.adderBit = linEqsCost[2];
      leOpts.cost.subBit = linEqsCost[3];
      leOpts.cost.addConstBit = linEqsCost[4];
    }
    leOpts.maxBases = linEqsMaxBases;
    if (arenaDefer > arena::rw::Rewriter::kMaxDefer)
      return fail("terms.usage", "--arena-defer: 0, 1 or 2");
    arena::rw::SchedTuning tune;
    tune.keepProbes = arenaKeepProbes;
    if (arenaNoLookahead)
      tune.lookahead = false;
    if (arenaNoGroupFixpoint)
      tune.groupFixpoint = false;
    if (arenaDefer.getNumOccurrences()) // else the policy's own
      tune.defer = arenaDefer;
    if (arenaNoRevisit)
      tune.revisit = false;
    if (arenaNoFanoutRevisit)
      tune.fanoutRevisit = false;
    if (!arena::runArena(efac, root, r, logFiles, policy, arenaCheckGain, tune,
                         {}, machineOpts, rewriteRootElim ? &reOpts : nullptr,
                         solveEqsOn ? &seRun : nullptr,
                         reportCost || solveEqsOn,
                         linEqsOn ? &leOpts : nullptr))
      return fail("terms.write",
                  "--arena-log: cannot write the files of " + arenaLog);
    lines << "rewrite: policy=" << arena::rw::policyName(policy)
          << " fired=" << r.stats.fired << " nodes-before=" << r.before.nodes
          << " nodes-after=" << r.after.nodes << " effort=" << rewriteEffort
          << "\n";
    if (reportPhases) {
      lines << "rewrite.phases: import=" << format("%.4f", r.importSeconds)
            << " rewrite=" << format("%.4f", r.rewriteSeconds)
            << " export=" << format("%.4f", r.exportSeconds)
            << " solve-eqs=" << format("%.4f", r.solveEqsSeconds)
            << " lin-eqs=" << format("%.4f", r.linEqSeconds) << "\n";
      const arena::rw::RewriteStats &s = r.stats;
      lines << "rewrite.work: calls=" << s.calls << " fired=" << s.fired
            << " costed=" << s.costed << " rejected=" << s.rejected
            << " idle=" << s.idle << " woken=" << s.woken
            << " rounds=" << s.rounds << " merged=" << s.merged
            << " revisits=" << s.revisits
            << " fanout-revisits=" << s.fanoutRevisits
            << " lookahead=" << s.lookaheadRan << "/" << s.lookaheadChosen
            << " groups=" << s.groupPhases << "/" << s.groupsProposed << "/"
            << s.groupsFired << " held=" << s.held << "/" << s.heldWoken
            << " probes=" << s.probesComputed << "/" << s.probesReused
            << " over-budget=" << s.overBudget << "\n";
    }
    if (r.rootElim) {
      const arena::RootElimStats &e = r.rootElimStats;
      lines << "rewrite.root-elim: rounds=" << e.rounds << " fired=" << e.fired
            << " const=" << e.firedConst << " lit=" << e.firedLit
            << " const-term=" << e.firedConstTerm << " atom=" << e.firedAtom
            << " term=" << e.firedTerm << " skip-occurs=" << e.skipOccurs
            << " skip-gain=" << e.skipGain << " skip-size=" << e.skipSize
            << " skip-eliminated=" << e.skipEliminated << " made=" << e.made
            << " gain=" << e.gain << " phases=" << r.rootElimPhases
            << " size-fired=" << r.rootElimSizeFired
            << " nodes-size=" << r.afterSize.nodes
            << " capped=" << r.rootElimCapped
            << " sweep-fired=" << r.rootElimSweepFired << "\n";
      // fast: the preset bound is expected to be reached; an explicit one
      // is the user's safeguard and warns
      if (r.rootElimCapped && (!fast || rootElimRounds.getNumOccurrences()))
        sea::diag::warn("root-elim.round-cap",
                        "root elimination stopped at --root-elim-rounds=" +
                            std::to_string(reOpts.rounds) +
                            " before its fixpoint");
      // the keys of the options that are off by default, only with them
      if (reOpts.termTerms ||
          reOpts.estimate == arena::RootElimOptions::Estimate::Trial)
        lines << "rewrite.root-elim2: term-term=" << e.firedTermTerm
              << " reversed=" << e.reversed << " trials=" << e.trials
              << " trial-steps=" << e.trialSteps
              << " trial-fanout=" << e.trialFanout
              << " seconds=" << format("%.3f", r.rootElimSeconds) << "\n";
    }
    if (!r.solveEqsUnknown.empty()) {
      std::string names;
      for (const std::string &n : r.solveEqsUnknown)
        names += (names.empty() ? "" : ", ") + n;
      return fail("terms.usage",
                  "--solve-eqs-keep / -must / -project: no atom named " +
                      names);
    }
    if (r.solveEqs) {
      const arena::solve::Stats &e = r.solveEqsStats;
      lines << "rewrite.solve-eqs: phases=" << e.phases << " fired=" << e.fired
            << " steps=" << e.steps << " dropped=" << e.dropped
            << " t0=" << e.byTier[0] << " t1=" << e.byTier[1]
            << " t2=" << e.byTier[2] << " t3=" << e.byTier[3]
            << " oriented=" << e.oriented << " t4-odd=" << e.t4Odd
            << " t4-even=" << e.t4Even << " cycle-dropped=" << e.cycleDropped
            << " skip-keep=" << e.skipKeep
            << " skip-eliminated=" << e.skipEliminated
            << " skip-occurs=" << e.skipOccurs << " skip-quiet=" << e.skipQuiet
            << " skip-reserved=" << e.skipReserved << " unowned=" << e.unowned
            << " stale=" << e.stale << " vanished=" << e.vanished
            << " must-left=" << e.mustLeft
            << " size-phases=" << r.solveEqsPhases
            << " size-fired=" << r.solveEqsSizeFired
            << " capped=" << r.solveEqsCapped
            << " sweep-fired=" << r.solveEqsSweepFired
            << " drop-pending=" << e.dropPending
            << " drop-size-fired=" << e.dropSizeFired << "\n";
      if (r.solveEqsCapped && (!fast || solveEqsRounds.getNumOccurrences()))
        sea::diag::warn("solve-eqs.round-cap",
                        "solve-eqs stopped at --solve-eqs-rounds=" +
                            std::to_string(seRun.options.rounds) +
                            " before its fixpoint");
      lines << "rewrite.solve-eqs2: candidates=" << e.candidates[0] << ","
            << e.candidates[1] << "," << e.candidates[2] << ","
            << e.candidates[3] << "," << e.candidates[4]
            << " trials=" << e.trials << " trial-budget=" << e.trialBudget
            << " gain=" << e.gain << " made=" << e.made
            << " cc-classes=" << e.ccClasses << " cc-members=" << e.ccMembers
            << " cc-merges=" << e.ccMerges
            << " cc-const-atoms=" << e.ccConstAtoms
            << " seconds=" << format("%.3f", r.solveEqsSeconds) << "\n";
      if (e.mustLeft)
        sea::diag::warn("solve-eqs.must-left",
                        std::to_string(e.mustLeft) +
                            " must symbol(s) not eliminated (no admissible "
                            "orientation)");
    }
    if (r.linEq) {
      const arena::LinEqStats &e = r.linEqStats;
      lines << "rewrite.lin-eqs: sites=" << e.sites
            << " fired=" << (e.diff + e.num + e.konst) << " diff=" << e.diff
            << " num=" << e.num << " const=" << e.konst << " gated=" << e.gated
            << " bal=" << e.bal << " aliased=" << e.aliased
            << " idle=" << e.idle << " over-budget=" << e.overBudget
            << " est-before=" << e.costBefore << " est-delta=" << e.costDelta
            << " form=" << linEqsForm << " gate=" << linEqsGate
            << " size-fired=" << r.linEqSizeFired
            << " seconds=" << format("%.3f", r.linEqSeconds) << "\n";
    }
    if (r.costReported)
      lines << "rewrite.cost: after=" << r.costAfter
            << " residual=" << r.residual.cost
            << " droppable=" << r.residual.droppable << "\n";
    if (!arenaLog.empty())
      lines << "arena-log: " << arenaLog << " steps=" << r.logSteps << "\n";
    if (doCertify) {
      std::string checker, verdict;
      std::vector<std::string> errors;
      std::string claim = "none";
      std::string leanUsed;
      if (int rc = runCertify(certifyTools, certifyChecker, checker, verdict,
                              claim, leanUsed, errors))
        return rc;
      lines << "certify: " << verdict << " checker=" << checker
            << " claim=" << claim << "\n";
      if (!leanUsed.empty())
        lines << "certify.lean-bin: " << leanUsed << "\n";
      if (verdict == "partial")
        sea::diag::warn("terms.certify-partial",
                        "the certificate of " + arenaLog +
                            " is partial (unbound or unchecked steps)");
      else if (verdict != "ok") {
        std::string why;
        for (const std::string &e : errors)
          why += "; " + e;
        return fail("terms.certify",
                    "the certificate of " + arenaLog + " is " + verdict + why);
      }
    }
    roots = {r.out};
    lines << "rewrite-time: " << format("%.3f", runWatch.seconds()) << "\n";
  }

  if (!outTerms.empty()) {
    std::string out;
    raw_string_ostream os(out);
    arena::TermsError err;
    arena::TermsWritten w;
    if (!arena::writeExprTerms(os, efac, roots, /*pureBv=*/false, err, &w,
                               /*arrays=*/true))
      return fail(err.kind, err.msg);
    os.flush();
    if (!writeOut(outTerms, out, "--out-terms"))
      return 1;
    lines << "out-terms: " << outTerms << " nodes=" << w.nodes
          << " roots=" << w.roots << "\n";
  }

  if (!outSmt2.empty()) {
    auto printer = sea::solver::makeSolver(efac, Backend::Z3);
    if (!printer)
      return 1;
    for (const Expr &r : roots)
      if (!printer->add(r))
        return 1;
    std::string out;
    raw_string_ostream os(out);
    printer->to_smt_lib(os, smt2Dialect);
    os.flush();
    if (!writeOut(outSmt2, out, "--out-smt2"))
      return 1;
    lines << "out-smt2: " << outSmt2 << "\n";
  }

  if (backend) {
    sea::solver::Limits lim;
    lim.rlimit = rlimit;
    lim.timeoutMs = timeout * 1000;
    sea::solver::SolverConfig cfg;
    cfg.kindPrefix = "terms.";
    cfg.yicesLogic = yicesLogic;
    cfg.yicesParams = yicesParams;
    if (*backend == Backend::Z3) {
      // the default bit-blasting tactic is for a pure bit-vector input; any
      // other gets z3's own tactic. An explicit --z3-tactic is as given.
      bool fallback = false;
      if (!z3Tactic.getNumOccurrences()) {
        arena::TermsError err;
        raw_null_ostream null;
        fallback =
            !arena::writeExprTerms(null, efac, roots, /*pureBv=*/true, err);
      }
      cfg.z3PlantDivRem = z3PlantDivRem;
      sea::solver::setQfbvTactic(
          cfg, fallback ? "default" : llvm::StringRef(z3Tactic), roots);
      lines << "solve.z3-tactic: "
            << (fallback               ? "default (non-bv input)"
                : cfg.z3Tactic.empty() ? "default"
                                       : cfg.z3Tactic)
            << "\n";
    }
    auto solver = sea::solver::makeSolver(efac, *backend, lim, cfg);
    if (!solver)
      return 1;
    for (const Expr &r : roots)
      if (!solver->add(r))
        return fail("terms.solve", "the solver refused the query");
    // the lines so far reach a reader that stops the process during the
    // check (a wall limit tells the rewrite from the solve by them)
    lines.flush();
    sea::Stopwatch watch;
    sea::solver::SolverResult res = solver->check();
    const double secs = watch.seconds();
    using SR = sea::solver::SolverResult;
    if (res == SR::ERROR)
      return fail("terms.solve", "the solver reported an error");
    lines << "result: "
          << (res == SR::SAT     ? "sat"
              : res == SR::UNSAT ? "unsat"
                                 : "unknown")
          << "\n";
    if (res == SR::UNKNOWN) {
      std::string why = solver->reason_unknown();
      if (!why.empty())
        lines << "solve.reason-unknown: " << why << "\n";
    }
    if (auto n = solver->rlimit_count())
      lines << "solve.rlimit-count: " << *n << "\n";
    lines << "solve-time: " << format("%.3f", secs) << "\n";
    if (!modelOut.empty() && res == SR::SAT) {
      auto model = solver->get_model();
      if (!model)
        return fail("terms.solve", "sat, but the solver gives no model");
      std::map<std::string, std::string> modelLines; // by name
      for (const Expr &c : constantsOf(roots)) {
        const std::string name = printed(c->first()->first());
        Expr sort = bind::rangeTy(c->first());
        Expr v = model->eval(c, /*complete=*/true);
        std::string line;
        raw_string_ostream ls(line);
        arena::writeTermName(ls, name);
        if (isOpX<BOOL_TY>(sort)) {
          if (!isOpX<TRUE>(v) && !isOpX<FALSE>(v))
            return fail("terms.solve", "no Boolean value for " + name);
          ls << " bool " << (isOpX<TRUE>(v) ? "true" : "false");
        } else if (isOpX<op::BVSORT>(sort)) {
          unsigned w = op::bv::width(sort);
          if (!op::bv::is_bvnum(v))
            return fail("terms.solve", "no bit-vector value for " + name);
          mpz_class val = op::bv::toMpz(v), m, rem;
          mpz_ui_pow_ui(m.get_mpz_t(), 2, w);
          mpz_fdiv_r(rem.get_mpz_t(), val.get_mpz_t(), m.get_mpz_t());
          ls << " bv" << w << " " << rem.to_string();
        } else {
          return fail("terms.solve", "the atom " + name +
                                         " has a sort the model file has "
                                         "no form for: " +
                                         printed(sort));
        }
        ls.flush();
        modelLines[name] = line;
      }
      std::string out = "sea-terms-model 1\n";
      for (const auto &[n, l] : modelLines)
        out += l + "\n";
      if (!writeOut(modelOut, out, "--model"))
        return 1;
      lines << "model: " << modelOut << " atoms=" << modelLines.size() << "\n";
    }
  }
  return 0;
}
