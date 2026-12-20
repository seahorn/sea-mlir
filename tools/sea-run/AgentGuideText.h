// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- AgentGuideText.h - the text of sea-run --agent -----------*- C++ -*-===//
//
// The router (`sea-run --agent`) and the workflow topics
// (`sea-run --agent=<topic>`), printed by sea::runAgentGuide
// (include/sea/Support/AgentGuide.h). A topic is a workflow: the intent, a
// short session, the flags that combine for a goal, how to read the
// result, foot-guns, and the docs page to read next. Option mechanics are
// in --help (one line each) and docs/agents/sea-run/<category>.md.
// Budgets (test/Tools/sea-run-agent-guide.test): the router <= 3 KB
// without its DOCS lines, a topic <= 6 KB, as printed. Every option a
// DECIDE, SESSION or COMBINATIONS section names is in the visible --help
// (Inputs/agent-recommended.py). The commands the topics show run on small
// inputs in test/Tools/sea-run-agent-examples.test.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_TOOLS_SEA_RUN_AGENTGUIDETEXT_H
#define SEA_TOOLS_SEA_RUN_AGENTGUIDETEXT_H

#include "sea/Support/AgentGuide.h"

namespace searun {

inline constexpr llvm::StringLiteral kAgentRouter =
    R"(sea-run agent guide (a map: workflows here, details in DOCS)

WHAT: runs one sea.program on concrete nondet values: the golden semantics
of the sea dialect, the one sea-vc encodes and replays its models in. Use
it to see what a program does on given inputs (by hand, bit-vector corner
cases go wrong), to replay a counterexample, and to FUZZ: many runs on
generated inputs, the cheapest way to a failing input, before or beside a
sea-vc proof. A failing run is a concrete bug; no failure proves nothing.

DECIDE (goal -> start with):
  what p does on these inputs  sea-run p.mlir --input=0=5,1=-1 (--agent=run)
  hunt bugs, no solver         sea-run p.mlir --fuzz=100000 --seed=1
                               --fuzz-out=o1                 (--agent=fuzz)
  before or beside a sea-vc proof; cross-check its verdict  --agent=fuzz
  replay a counterexample, a fuzz failure, a saved run
                               sea-run p.mlir --input-file=f (--agent=replay)
  fuzzing finds nothing new    sea-run p.mlir --fuzz-sites   (--agent=steer)
  pointers, memory safety      --defer-memory-errors         (--agent=memory)
  which checks runs reach      --fuzz=N --keep-going --reach-targets
                                                             (--agent=reach)
  script the output            --format=jsonl                (--agent=output)
  pick inputs from a script    --fuzz-serve                  (--agent=serve)
  sea.uf values, check axioms  fn.<f>@<args>=<v> rows, --fuzz (--agent=run)

STATUS (exit code; full list: --agent=status):
  0 the run ended: read `status:` (assert-failed is 0 too); --fuzz: the
    trials ran, a failure is a fuzz.failure line
  4 memory-error: a memory-safety finding (--defer-memory-errors)
  1 error: bad input or flags, a missing input, an unsupported op, a
    memory violation without --defer-memory-errors; --fuzz: also a
    failure that does not replay (a sea-mlir bug)

OPTIONS: sea-run --help (one line each, grouped; --help-hidden: all).
DOCS PAGES: docs/agents/sea-run/index.md (a page per --help category),
docs/agents/fuzzing.md, docs/reference/fuzzing.md, docs/agents/index.md.
SISTER TOOLS: sea-vc --agent (all inputs: proofs), sea-fuzz-par --agent
(fuzz on several cores), sea-reduce-test --agent (minimize); in a source
checkout, utils/fuzz-vc.py, fuzz-seam.py, fuzz-place.py --help (fuzz
sea-mlir itself: tool bugs, not program bugs).
)";

inline const sea::AgentTopic kAgentTopics[] = {
    {"run", "run a program on given inputs; read the status",
     R"(INTENT: see what a program does on given nondet values: the reference
answer for its semantics, surer than evaluating bit-vector ops by hand
(division by zero, srem signs, shifts >= width, wrap-around).

SESSION:
  1. sea-run p.mlir --fuzz-sites
       the input sites (number, callee, width) and the assumes; no run
  2. sea-run p.mlir --input=0=5,1=-1
       site 0 := 5, site 1 := -1 (two's complement at the site's width)
  3. read `status:` (halted, assert-failed, assume-blocked, step-limit,
     lemma-violated, memory-error, error), then at:, assert-at:,
     assert-path:, steps:
  4. sea-run p.mlir --input=0=5 --missing=zero --trace
       the other sites read 0; every computed value as a `value:` line

INPUT KEYS (--input, corpus lines; one value per site, context and cell):
  7=5           site 7, the number in `sea.nondet "<callee>" [7]`
  pick=5        a callee that names exactly one value site
  2@16=7        cell 16 of the memory made at site 2 (sea.mem.nondet,
                sea.memhavoc)
  2@heap.3+8=7  a cell of an abstract memory: object + offset
  7@[3,0]=5     site 7 in loop context [3,0] only (7=5: every context)
  values: decimal, negative decimal, 0x-hex; each must fit its width.
  A float site (f64, f32, f16, bf16) takes the format's bits: 0x3FC00000 = 1.5.

COMBINATIONS (goal -> flags):
  the other sites 0, or random  --missing=zero | --missing=random --seed=7
  one of several programs       --program=<name>
  a saved run or corpus file    --input-file=f.txt            (--agent=replay)
  long loops                    --max-steps=<n>
  the program's prints          --print=tree --print-locs     (--agent=output)

READ:
  nondet: site= [ctx=] callee= width= value= origin=input|zero|random
  memread: site= [ctx=] addr=<a>|<obj>+<off> width= value= origin=
  fnval: fn= arg=<a>[,<b>] value= origin=   (a sea.uf function's value,
    or a bounded math op's other than the reference; input row
    fn.<name>@<args>=<v>, else --missing / the fuzzer)
  assume-blocked: the inputs are infeasible, not a bug
  assert-failed: a bug if the inputs are feasible (assert-at: where the
    condition is computed; assert-path: the last branches)
  step-limit: a cut-off (--max-steps), not a verdict

DEFAULTS: --missing=error, --seed 0, --max-steps 1000000, --format=text.

FOOT-GUNS:
  - Exit 0 for every run that ended, assert-failed included: read `status:`.
  - A site without an input stops the run (status: error, exit 1) unless
    --missing gives one; cells are asked lazily, only when read.
  - seaimp runs elaborated: procedures inlined, sea-lower-seaimp, then the
    run (sites and positions are the elaborated program's, as sea-vc's).
  - Top-level ops: sea.program, sea.func, sea.lemma, seaimp.proc
    (input.top-level-op);
    --link=<file> adds a side file's sea.func macros (link.*).
  - A site in a loop has one value per iteration context (ctx=[i,j],
    outermost loop first); a site given twice is an error.
  - Every memory update must be `inplace` and consume the current version.
  - Float ops need the module's sea.fp_env (fp.env-missing); `fp.env:` names
    it. A to_si / to_ui without `saturating` given a NaN or a value out of
    range saturates: warning interp.fp-to-int-saturated, counted in
    assume.fp-to-int-in-range: uses=<n> (docs/design/FloatingPoint.md).
    sea.fp.exp / log / rsqrt are correctly rounded (to_nearest_even only),
    sqrt / reciprocal in every mode (sea-vc: uninterpreted functions
    under --fp-math=uf only, no bound, no special values encoded).

UFS AND AXIOMS (sea-vc --agent=uf):
  - A call of a sea.uf takes the row fn.<f>@<a>[,<b>]=<v> (--input,
    --input-file, a run's fnval: lines), else --missing or the fuzzer's
    value; --link=f.mlir --link-override-uf runs f.mlir's body instead.
  - An op with `ulp n` takes its row, checked (out of bound, or not the
    reference at a special input: interp.fp-bound), else the reference;
    --missing=random and --fuzz draw within the bound.
  - Axioms (sea.lemma axiom) are checked at each sea.apply and, marked
    trigger, at every call of their function: a false instance is status
    lemma-violated (message axiom violated: @<A>).

MORE: docs/agents/sea-run/run.md (inputs, contexts, keys),
docs/agents/sea-run/memory.md, docs/reference/semantics.md;
sea-run --help (category run).
)"},
    {"fuzz", "hunt bugs with random runs; fuzzing beside sea-vc",
     R"(INTENT: find a failing input fast, without a solver. A trial is a sea-run
run on generated nondet values (the semantics sea-vc encodes), so a
failure is a concrete bug that replays. Fuzz FIRST on a new program
(seconds; a VC may take hours), BESIDE a slow sea-vc run, and AFTER an
unsat as a cross-check. No failure proves nothing: sea-vc checks every
input.

SESSION:
  1. sea-run p.mlir --fuzz-sites
       sites, every assume with cond= over the sites, the ranges read
  2. sea-run p.mlir --fuzz=100000 --fuzz-time=60 --seed=1 --fuzz-out=o1
       --fuzz-progress=5
  3. read `fuzz.failure: <runs> trial=<t> file=o1/failure-<t>.txt at=`
     (the failing run is printed first, as a plain run), then
     fuzz.status, fuzz.coverage, fuzz.frontier, fuzz.gate-closed
  4. sea-run p.mlir --input-file=o1/failure-<t>.txt      replay it
  5. no failure and flat coverage: --agent=steer; then ask sea-vc

WITH SEA-VC (sea-vc --agent):
  before a proof   fuzz first: a failure is the answer, no VC needed
  sat              already a concrete run: replay it here (--agent=replay)
  unsat            fuzz the same program: a fuzz.failure contradicts it
                   unless the unsat rests on what the run goes past: any
                   assume.* or seam.* premise line it printed (--unroll:
                   assume.unroll-bound; the list: docs/agents/rules.md),
                   and the trusted front-end promises (this run warns
                   interp.ptr-index-promise / interp.align-promise);
                   else a sea-mlir bug: reduce (sea-reduce-test)
  unknown, slow    fuzz meanwhile; sea-vc p.mlir --reach=blocks > r.txt
                   (BMC form; a program with loops: --agent=steer)
                   then --fuzz-reachable=r.txt: block coverage of the
                   reachable blocks; sea-vc --reach --reach-corpus=o1
                   queries only what the corpus did not reach
  closed gate      a cond= no trial passes: sea-vc decides it

COMBINATIONS (goal -> flags):
  count every failure          --keep-going
  memory-safety findings       --defer-memory-errors (exit 4; --agent=memory)
  start from known inputs      --corpus=o1 (files or directories, run first)
  covered ids as a file        --fuzz-coverage-out=cov.txt
  several cores                sea-fuzz-par -n 4 --out d -- p.mlir
                               --fuzz-time=600
  one random run, no fuzzer    --missing=random --seed=7

READ:
  exit 0: the trials ran; a failure is a fuzz.failure line, not the code
  fuzz.trials: <n> ... steps=<n>  steps (ops executed) are the cost
  fuzz.memory-check / fuzz.limit  runs stopped at a memory-safety check
                                  (feasibility unknown) or an interpreter
                                  limit: not findings, never stop the fuzzer
  fuzz.blocked: <runs> ... cond=  the assumes that stop runs, most first

DEFAULTS: --seed 0; --max-steps 1000000 per trial; dictionary on (1/2 of
fresh values, 1/5 of mutations); range draws on (share 0.5); keep rule
blocks; stop at the first failure. Shares and the keep rule are not tuned.
Same seed and corpus: the same run (not with --fuzz-time or --fuzz-sync).

FOOT-GUNS:
  - --fuzz-out must be a new or empty directory: a new one per run.
  - A failure-*.txt among the --corpus seeds fails at once: pass the
    cov-*.txt files, or --keep-going.
  - Without --defer-memory-errors a memory violation ends a trial in
    status error (fuzz.memory-check), not in a finding.
  - utils/fuzz-vc.py, fuzz-seam.py and fuzz-place.py (source checkout)
    fuzz sea-mlir (VC against interpreter, SeaM, placement) on generated
    programs: tool bugs. sea-run --fuzz fuzzes your program.

MORE: docs/agents/fuzzing.md (the loop, cost, when to stop),
docs/reference/fuzzing.md, docs/agents/sea-run/fuzz.md;
sea-run --help (categories fuzz, steer).
)"},
    {"steer", "fuzzing stalls: gates, distances, corpus, mcmc, cores",
     R"(INTENT: a campaign stops finding anything new: see where the runs stop
and change one thing per run. The program is a model: besides blocks and
edges, count the assumes passed (the frontier) and how close comparisons
came (branch distance).

SESSION:
  1. sea-run p.mlir --fuzz-sites
       fuzz.assume: <id> ... cond=<expr>; fuzz.range: <site> lo= span=
  2. sea-run p.mlir --fuzz=200000 --fuzz-time=60 --seed=1 --fuzz-progress=5
       --fuzz-out=o1 --fuzz-gates
  3. read fuzz.progress (still growing?), fuzz.frontier (deepest, gate=),
     fuzz.gate-closed: <id> blocked= distance= [check=1] cond=
  4. one change from the table; rerun with --corpus=o1 and a new --fuzz-out

COMBINATIONS (symptom -> change):
  closed gate, cond compares with a constant
                               keep --fuzz-dict on; raise --fuzz-dict-share
  a cond you can solve         write the input (`0=333332`) to a file,
                               --corpus=<file>
  a comparison, distance large and not shrinking
                               --fuzz-strategy=mcmc
  distance=1 on ne, or -       no gradient: solve cond, or ask sea-vc
  mcmc: accepted ~ moves, uphill large   raise --fuzz-mcmc-beta
  mcmc: accepted low, uphill ~0          lower --fuzz-mcmc-beta or
                                         --fuzz-mcmc-restart
  mcmc stalls where corpus trials did not  --fuzz-mcmc-share=0.5
  a range-bounded site whose ends matter   raise --fuzz-range-share
  corpus stays at 1-2 entries            --fuzz-keep=blocks,cmp
  depth matters more than blocks         --fuzz-keep=blocks,frontier
  corpus too large (kept-cmp high)       --fuzz-corpus-max=<n>; read dropped=
  many step-limit in fuzz.status         lower --max-steps
  how much block coverage is possible    sea-vc p.mlir --reach=blocks > r.txt;
                                         --fuzz-reachable=r.txt
  fuzz.uncovered, flat progress          seed past the gate before them
  long campaign, spare cores             sea-fuzz-par -n <k> --sync

READ (fields: docs/reference/fuzzing.md):
  fuzz.progress: <s> ... blocks= edges= assumes= frontier= [cmp-buckets=]
                 corpus= [cost=]
  fuzz.frontier: deepest= trial= end= [gate=] passed= closed= unreached=
  fuzz.gate-closed: ... check=1  SeaHorn's export form: a closed check gate
                                 is what a correct program looks like
  fuzz.cmp: <n> reached= buckets= outcomes= assume= branch= value=
  fuzz.corpus: ... kept-blocks= kept-cmp= kept-frontier= dropped=
  fuzz.mcmc: moves= accepted= uphill= best-cost= stall=<gate>:<n>
  fuzz.reachable: covered= reachable= ...;  fuzz.uncovered: <id> at=

DEFAULTS: the shares, the keep rule, mcmc beta 1 and restart 1000, the
level weight 65 and the sync period 5 s are not tuned: report the values
a result came from.

FOOT-GUNS:
  - --fuzz-cmp=false drops the distances; mcmc and --fuzz-keep=cmp need them.
  - --fuzz-mcmc-* need --fuzz-strategy=mcmc; --fuzz-sync is not reproducible.
  - --fuzz-reachable takes sea-vc's output on the same file (for a lowered
    program: sea-opt --sea-vc-lower='reach=true'); a covered block it calls
    unreachable is fuzz.reach-inconsistent, exit 1; not with
    --defer-memory-errors.
  - One program and one seed are not a tuning result.

MORE: docs/agents/fuzzing.md (symptoms, examples, when to stop),
docs/reference/fuzzing.md (Model coverage, Corpus feedback, MCMC strategy,
Corpus sync), docs/agents/sea-run/steer.md; sea-run --help (category steer).
)"},
    {"replay", "run a counterexample, fuzz failure or saved run again",
     R"(INTENT: run one known input again (a sea-vc counterexample, a fuzz
failure, a reach witness, a saved run) and tell a program bug from a tool
bug when two runs disagree.

SESSION:
  1. sea-vc p.mlir --lower > out.txt      (or o1/failure-<t>.txt of --fuzz)
  2. sea-run p.mlir --input-file=out.txt
       its nondet: / memread: lines are the inputs; other lines are skipped
  3. compare `status:` and `assert-at:` with sea-vc's `replay:` lines
  4. they disagree: reduce (sea-reduce-test --agent) and report

SOURCES (each a corpus file that --input-file reads):
  sea-vc text output     nondet: / memread: / fnval: lines, ctx= kept
  sea-vc --split-asserts one model per part that printed one (part=<i>):
                         keep one part's lines (grep 'part=<i>$'); mixed
                         parts merge silently, the later part wins
  --fuzz-out files       failure-<t>.txt, cov-<t>.txt: <site>=<v> lines
  reach witnesses        <dir>/reach-<k>.txt of --reach-witness (sea-run,
                         sea-vc)
  a saved sea-run run    its nondet: / memread: lines
  by hand                one --input assignment per line; # comments

COMBINATIONS (goal -> flags):
  a run of another program        --input-match=callee (nondet: lines only)
  a fuzz memory-safety finding    --defer-memory-errors
  sea-vc's run on the lowered     sea-vc p.mlir --lower --print-lowered=low.mlir
  program                         sea-run low.mlir --input-file=out.txt
  inputs from a jsonl run         jq -r .text run.jsonl > run.txt first

READ: as --agent=run. A fuzz failure replays to the status it was found
with; the fuzzer checks this before printing (fuzz.replay-mismatch, exit 1:
a sea-mlir bug).

FOOT-GUNS:
  - A sea-vc --lower counterexample comes from the placed program; on an
    abstract memory its memread: lines are keyed by obj=&<o>[<i>] as
    <o>+<i>. No obj=, another cell width (--widen-memory), a cell the
    lowering reads at another site, or a pointer stored in memory: an
    error that says so. Then run the lowered program (above), or use
    sea-vc --replay-original.
  - --input-file reads text: a jsonl line is an error; convert with
    jq -r .text.
  - A nondet: line whose callee= is not its site's is warned
    (interp.input-callee-mismatch) and used: a run of another program?
  - A site given twice (in the file, or there and in --input) is an error;
    record lines of a saved run: the last wins.
  - In a loop a ctx= line is one context; `7=v` is every context.

MORE: docs/agents/sea-run/run.md (corpus files, keys),
docs/guide/counterexamples.md, docs/reference/fuzzing.md (Corpus files);
sea-vc --agent=replay.
)"},
    {"memory", "pointers and objects; memory-safety errors, deferred",
     R"(INTENT: run programs with pointers and objects (abstract programs) and
classify a memory-safety violation: a finding, or a run that a later
assume makes infeasible.

SESSION:
  1. sea-run p.mlir --input=0=9
       pointers are (object, offset); a null, out-of-bounds or freed
       access, a double free or a bad free stops the run: status: error,
       exit 1
  2. sea-run p.mlir --input=0=9 --defer-memory-errors
       go on past it: status: memory-error (exit 4) only if the run then
       reaches sea.halt or a failing assert; blocked by an assume:
       assume-blocked (infeasible), with `deferred:`
  3. read at: (the violation), reached: <status> at=<where>, message:,
     deferred: <n> kind=null|out-of-bounds|use-after-free|double-free|bad-free
  4. sea-run p.mlir --fuzz=100000 --defer-memory-errors --fuzz-out=o1
       fuzz.memory-safety: lines, exit 4; replay with --defer-memory-errors

COMBINATIONS (goal -> flags):
  memhavoc of null as an error    --memhavoc-null=error (default: a no-op)
  address 0 is not null           --addr0-is-null=false (some embedded and
                                  kernel targets)
  ptr.to_int, from_int of non-zero  place the objects first: docs/reference/
                                  fuzzing.md, "Programs that do not run"

READ:
  assume.addr0-is-null: uses=<n>        steps that rested on address 0 = null
  assume.memhavoc-null-noop: uses=<n>   memhavocs of null run as no-ops (an
                                        open semantics decision)
  assume.fp-nan-bits: uses=<n>          NaN results given the canonical bits
  assume.fp-to-int-in-range: uses=<n>   conversions without `saturating` that
                                        saturated
  interp.shadow-outside: <n>            shadow accesses outside their object
                                        (no error)
  warning interp.load-earlier-version   a load of an earlier memory version
                                        (it sees the current contents)

MEMORY (details: docs/agents/sea-run/memory.md):
  executed in place: every update `inplace` on the current version.
  word layouts (!sea.mem<..., iC, aligned|unaligned>): an input cell is
  keyed by its start byte; a misaligned or overlapping access is an error.
  sea.box.all is evaluated at every index; sea.box.set once per cell.

FOOT-GUNS:
  - A deferred finding is not a VC counterexample past the violation: an
    out-of-bounds store is dropped here, sea-vc's arrays read it back.
  - Layout errors and limits are never deferred; --reach-targets and
    --fuzz-reachable refuse --defer-memory-errors.
  - A failing assert after a violation is reported as the violation.
  - sea-vc's exit 4 (A-INB under --seam) is the same class of finding,
    without double free and bad free.

MORE: docs/agents/sea-run/memory.md, docs/reference/fuzzing.md (Deferred
memory errors), docs/design/Memory.md; sea-run --help (category memory).
)"},
    {"reach", "which checks or blocks runs reach; witnesses",
     R"(INTENT: which reach targets (sea.assume, sea.assert, sea.unreachable,
sea.cover with its condition 1, or every block; the ids of sea-vc --reach)
do concrete runs reach, with a witness each. A cheap first pass: sea-vc --reach then queries the rest.

SESSION:
  1. sea-run p.mlir --fuzz=100000 --keep-going --reach-targets
       --reach-witness=w
  2. read reach: <id> reached|not-reached op=<op>
     [by=seed:<file>|trial:<n>|run] [witness=w/reach-<k>.txt] at=<where>,
     then reach.summary: targets= reached= not-reached=
  3. sea-vc p.mlir --reach --reach-corpus=w
       runs the witnesses first, queries only the targets left
  4. sea-run p.mlir --input-file=w/reach-<k>.txt      one witness again

COMBINATIONS (goal -> flags):
  every block, not only checks    --reach-targets=blocks
  only the cover goals            --reach-targets=covers (alone: checks,covers)
  one run, no fuzzing             --input=0=5 --reach-targets
  the ids of sea-vc --lower --reach  run on the reach lowering:
                                  sea-opt p.mlir --sea-vc-lower='reach=true'
  start from earlier witnesses    --corpus=w (a corpus file that reaches a
                                  target is its witness)

READ: reached: a run was about to execute the op (a block: its first op)
with every earlier assume holding; the rest of the run does not matter.
not-reached is no claim: sea-vc --reach decides it.

FOOT-GUNS:
  - Without --keep-going the fuzzer stops at the first failing assert.
  - Not with --fuzz-serve, --fuzz-sites or --defer-memory-errors.
  - A program and its lowering number targets differently: give both tools
    the same file.

MORE: docs/agents/sea-run/reach.md, docs/reference/fuzzing.md (Reach
coverage), docs/reference/output-formats.md (Reach); sea-vc --agent=reach.
)"},
    {"output", "text and jsonl lines, prints, locations, logs",
     R"(INTENT: read and script the output: the report lines, the jsonl records,
the program's prints and the location format.

SESSION:
  1. sea-run p.mlir --input=0=5 --format=jsonl | jq -r 'select(.kind=="status").status'
  2. sea-run p.mlir --input=0=5 --format=jsonl | jq -c 'select(.kind=="print") | {path, obj, off, value}'
  3. sea-run p.mlir --input=0=5 --print=tree --print-locs

LINES (text, stable order -> jsonl kind):
  program: @<name>                                    program
  nondet: / memread:                                  nondet / memread
  fp.env: nan=<v> denormal=<v> fp_to_int=<v>          fp.env
  fnval: fn= arg= value= origin=                      fnval
  fp.table: fn= rows= input= random=                  fp.table
  value: <op> <loc> : <type> = <v>  (--trace)         value
  print: / print.object: / print.note: / print.truncated:   print*
  cover: <where> hits=<n>  (a sea.cover reached with 1)  cover
  status: at: assert-at: assert-op: assert-ctx: assert-path:
  box-all-false: reached: message: deferred:          status (one record)
  steps:, interp.shadow-outside:, assume.*:, fuzz.*:  stat
  fnrows: overridden= agree= differ= unused=          fnrows
  reach: <id> ...                                     reach
  `jq -r .text` gives back the text output.

COMBINATIONS (goal -> flags):
  prints by name or by operand    --print-refs=weak | --print-refs=strong
  every print line                --print-limit=0
  logs                            --log=fuzz.run, --log=warn.<kind>:2,
                                  --log-file=f

LOCATIONS (<where>): <file>:<line>:<col> [inlined-at=<f:l:c>,...] [name=<n>]
  the source position, else the .mlir position (one that sea-opt wrote
  keeps its input's), `-` if none; inlined: the innermost first. jsonl: at, at_inlined, at_name (op_*, path,
  path_inlined alike).

FOOT-GUNS:
  - Diagnostics, `Warning: ... [kind]` once per kind (summarized at exit),
    go to stderr; under jsonl they are diag records on stdout (level, tag,
    message, notes): match the kind (tag), not the message.
  - Values print as unsigned decimal; in jsonl, integers of 2^53 or more
    are decimal strings.
  - --agent prints text whatever --format.

MORE: docs/agents/sea-run/output.md, docs/reference/output-formats.md
(JSONL, Locations), docs/reference/print.md, docs/design/Print.md;
sea-run --help (category output).
)"},
    {"serve", "drive runs from a script over stdin (JSON lines)",
     R"(INTENT: a script chooses the inputs (its own search, a solver, an agent)
and gets runs back from one sea-run process: the program is parsed once,
one JSON request per line, coverage kept across requests.

SESSION:
  1. sea-run p.mlir --fuzz-sites           site numbers and assume ids
  2. echo '{"inputs": {"0": 5}, "missing": "zero"}' | sea-run p.mlir --fuzz-serve
  3. read each response: status, blocked / blocked_at (an assume id), new
     {blocks, edges, assumes}, coverage, input (a list that replays with
     --input-file)
  4. sea-fuzz-driver p.mlir --strategy='{"sites": {"0": {"range": [0, 9]}}}'
       a reference driver to copy: ranges and choices per site

REQUEST (every field optional): inputs {"<site>[@<cell>]": <v>}, missing
"zero"|"random"|"error", seed <n>, trace_sites true, id <any>.

COMBINATIONS (goal -> flags): --program, --missing (the default of the
requests), --seed, --max-steps, --defer-memory-errors.

FOOT-GUNS:
  - The program must be a file: stdin holds the requests.
  - Not with --fuzz, --fuzz-time, --input, --input-file, --corpus, --trace,
    --format, --fuzz-sites, --fuzz-dict, --keep-going or --fuzz-out.
  - A bad request gets {"kind":"error", ...} and runs nothing; the server
    goes on. EOF ends it with a {"kind":"summary"} line, exit 0.
  - Join blocked assumes on the id, not the location (inlined code repeats
    one).

MORE: docs/agents/sea-run/serve.md, docs/reference/fuzzing.md (Driving
the fuzzer from Python); sea-run --help (category serve).
)"},
    {"status", "exit codes: condition, meaning, next step",
     R"(STATUS (code  condition -> meaning -> next step):
  0  a run ended: status halted, assert-failed, assume-blocked, step-limit,
     lemma-violated
     -> read `status:`: assert-failed is a bug if the inputs are feasible,
        assume-blocked an infeasible input, step-limit a cut-off,
        lemma-violated a counterexample to the lemma of the sea.apply
        (an axiom, also by trigger or a lowered instance: false for this run)
  0  --fuzz: the trials ran
     -> a failure is a fuzz.failure line; none proves nothing (sea-vc)
  0  --fuzz-serve: stdin ended
  4  status: memory-error (--defer-memory-errors): a memory-safety
     violation on a run that then reached the end or a failing assert;
     --fuzz: a fuzz.memory-safety finding
     -> a memory-safety bug of the program (sea-vc's 4, A-INB, plus double
        free and bad free); replay its file with --defer-memory-errors
  1  error: bad input or flags, a missing input value, an unsupported op,
     a memory violation without --defer-memory-errors, a limit
     -> stderr names the kind (`Error: ... [kind]`; jsonl: diag records on
        stdout); fix the input or flags
  1  --fuzz: a bad corpus, an unwritable --fuzz-out or --fuzz-coverage-out,
     a bad --fuzz-reachable file
     -> fix the file or directory
  1  --fuzz: fuzz.replay-mismatch, a failure that does not replay
     -> a sea-mlir bug: reduce (sea-reduce-test) and report
  1  --fuzz-reachable: fuzz.reach-inconsistent, a covered block the sea-vc
     output calls unreachable
     -> a bug of one of the two tools: reduce and report

FOOT-GUNS:
  - Exit 0 does not mean the program is correct: read `status:` and the
    fuzz.failure lines.
  - A memory violation is exit 1 (status error) without
    --defer-memory-errors: feasibility unknown, not a finding.

MORE: docs/agents/sea-run/status.md, docs/reference/output-formats.md
(Exit codes).
)"},
};

} // namespace searun

#endif // SEA_TOOLS_SEA_RUN_AGENTGUIDETEXT_H
