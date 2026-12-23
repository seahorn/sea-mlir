// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- AgentGuideText.h - the text of sea-vc --agent ------------*- C++ -*-===//
//
// The router (`sea-vc --agent`) and the workflow topics
// (`sea-vc --agent=<topic>`), printed by sea::runAgentGuide
// (include/sea/Support/AgentGuide.h). A topic is a workflow: the intent, a
// short session, the flags that combine for a goal, how to read the
// result, foot-guns, and the docs page to read next. Option mechanics are
// in --help (one line each), the help pages (--help-page=<category>: also
// the options --help leaves out) and docs/agents/sea-vc/<category>.md.
// Budgets (test/Tools/agent-guide.test, Inputs/agent-budget.py): the
// router <= 3 KB without its DOCS lines, a topic <= 6 KB, as printed. Every
// option a DECIDE, SESSION or COMBINATIONS section names is in the visible
// --help or on a help page (Inputs/agent-recommended.py). Every command a topic
// shows runs on a small input in test/Tools/agent-examples.test.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_TOOLS_SEA_VC_AGENTGUIDETEXT_H
#define SEA_TOOLS_SEA_VC_AGENTGUIDETEXT_H

#include "sea/Support/AgentGuide.h"

namespace seavc {

// The syntax of uninterpreted functions and axioms: one module that
// `sea-vc --lower --fp-math=uf` proves (unsat), printed by the help page
// `--help-page=uf` and the topic `--agent=uf`; test/Tools/uf-syntax.test
// runs it as printed.
#define SEAVC_UF_SYNTAX                                                        \
  R"(module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
// a function the module does not define: integer or float arguments (at
// least one), one result; every sea.call of it is an application
sea.func private @g(i32, i32) -> i32 attributes {sea.uf}
// axiom: the fact R & G -> E for all arguments, not proved;
// requires R and when G optional (absent: true); ensures E names a UF
sea.lemma @g_ge axiom requires {
^bb0(%a: i32, %b: i32):
  %ok = sea.icmp ult, %a, %b : i32
  sea.yield %ok
} ensures {
^bb0(%a: i32, %b: i32):
  %r = sea.call @g(%a, %b) : (i32, i32) -> i32
  %ok = sea.icmp uge, %r, %a : i32
  sea.yield %ok
}
// trigger: an instance after every call @g(a, b); no requires
sea.lemma @g_le axiom trigger when {
^bb0(%a: i32, %b: i32):
  %z = sea.const 0 : i32
  %ok = sea.icmp ne, %b, %z : i32
  sea.yield %ok
} ensures {
^bb0(%a: i32, %b: i32):
  %r = sea.call @g(%a, %b) : (i32, i32) -> i32
  %ok = sea.icmp ule, %r, %b : i32
  sea.yield %ok
}
// a wrapper: rsqrt(+0) = +inf exact, the default case the bounded op
sea.func @rsqrt_s(%x: f32) -> f32 {
  %r = sea.fp.rsqrt to_nearest_even %x ulp 1 : f32
  %pz = sea.fp.class %x [pzero] : f32
  %inf = sea.const 0x7F800000 : f32    // +inf; -0 is 0x80000000
  %s = sea.select %pz, %inf, %r : f32
  sea.return %s : f32
}
sea.program @main {
  %x = sea.nondet "x" [0] : i32
  %y = sea.nondet "y" [1] : i32
  %lt = sea.icmp ult, %x, %y : i32
  sea.assume %lt
  %r = sea.call @g(%x, %y) : (i32, i32) -> i32
  sea.apply @g_ge(%x, %y : i32, i32)  // assert R; assume R & G -> E
  %ge = sea.icmp uge, %r, %x : i32
  %le = sea.icmp ule, %r, %y : i32
  %f = sea.nondet "f" [2] : f32
  %q = sea.call @rsqrt_s(%f) : (f32) -> f32
  %fz = sea.fp.class %f [pzero] : f32
  %qi = sea.fp.class %q [pinf] : f32
  %t = sea.const 1 : i1
  %nz = sea.xor %fz, %t : i1
  %qok = sea.or %nz, %qi : i1         // f = +0 -> rsqrt_s(f) = +inf
  %a = sea.and %ge, %le : i1
  %ok = sea.and %a, %qok : i1
  sea.assert %ok
  sea.halt
}
}
)"

/// The UF page's text after its options (sea-vc.cpp, sea::HelpPageText).
inline constexpr llvm::StringLiteral kUfHelpText =
    // clang-format off
    "SYNTAX (one module; sea-vc --lower --fp-math=uf proves it):\n"
    SEAVC_UF_SYNTAX
    // clang-format on
    R"(
--fp-math=uf: exp, log, rsqrt and the ops with `ulp n` are bare
uninterpreted functions of the argument's bits: no error bound and no
special values are encoded (rsqrt(+0) = +inf is unknown to the solver).
State what a proof needs: a wrapper sea.func that selects the exact value
at the special inputs and calls the op (or a sea.uf) elsewhere, as
@rsqrt_s does, or axioms. sea-run computes the ops. Workflow: sea-vc
--agent=uf; worked example: docs/agents/sea-vc/uf.md.
)";

inline constexpr llvm::StringLiteral kAgentRouter =
    R"(sea-vc agent guide (a map: workflows here, details in DOCS)

WHAT: proves or refutes the one assertion of a sea.program (BMC form: loop-free,
one assert, then halt; --lower and --unroll make it so). A sat is replayed
in the interpreter: a counterexample is a concrete run.
unsat holds for all nondet values, under the assume.* lines it prints.

DECIDE (goal -> start with):
  program in C                SeaHorn: sea yama -y sea-mlir-export
                              (docs/tutorials/index.md)
  cheap bug hunt, no solver   sea-run p.mlir --fuzz=100000 (sea-run --agent=fuzz)
  check a program             sea-vc p.mlir --lower            (--agent=verify)
  program has loops           sea-vc p.mlir --lower --unroll=4 (--agent=unroll)
  slow, timeout, memory blowup  --agent=slow
  nonlinear mul / div / rem   sea-vc p.mlir --config=seam-wide --config=nla
  hard query, try cases       --agent=split
  hard fact, proved once      --agent=lemma
  UFs, axioms, FP math ops    --agent=uf
  what a loop writes, any n   --agent=loop-rules
  lemma chain from sasserts   sea-vc p.mlir --lower --recover-asserts
                              --split-asserts (--agent=checks)
  pointers, objects (SeaM)    sea-vc p.mlir --lower --seam     (--agent=seam)
  is the assertion reachable  sea-vc p.mlir --lower --reach    (--agent=reach)
  script output, options  --format=jsonl, --show-config (--agent=output)

STATUS (exit code; full list: --agent=status):
  0 unsat, or sat confirmed by replay: read `result:`, not only the code
  1 error (input, flags, unsupported op): stderr names the kind
  3 unknown (solver, --timeout, --mem-limit): raise or tune
  2 replay disagrees with the model: a VC or interpreter bug
  4 sat leaves an object (A-INB fails): memory-safety error
  5 a SeaM rewrite invalid or premise false: untrusted verdict
  6-10 job-specific

OPTIONS: sea-vc --help, --help-page (more), --help-hidden (all).
DOCS PAGES: docs/agents/sea-vc/index.md (per category),
docs/agents/index.md (every agent page).
SISTER TOOLS: sea-run --agent (interpreter, fuzzing), sea-opt --agent (passes),
sea-seam-export --agent, sea-reduce-test --agent (minimize).
)";

inline const sea::AgentTopic kAgentTopics[] = {
    {"verify", "check a program: verdict, input form, solvers, limits",
     R"(INTENT: check the one assertion of a program and know what the answer rests on.

SESSION:
  1. sea-vc p.mlir --lower --timeout=600 --mem-limit=16
       lower to BMC form, encode, solve; on sat replay the model
  2. read `result:` and the exit code (--agent=status): 0 is unsat OR a
     confirmed sat; 3 is unknown (a limit), not a tool failure
  3. sat: read the replay (`replay: assert-at:`, `nondet:` inputs,
     `validate: ... mismatches=0`)                       -> --agent=replay
  4. unsat: read every `assume.*` and `seam.premises:` line: the answer holds
     only for executions that satisfy them              -> --agent=seam
  5. slow or no answer                                   -> --agent=slow

INPUT FORM (checked; anything else is an error, never approximated):
  top level: sea.program, sea.func, sea.lemma and seaimp.proc ops only
  (input.top-level-op; procedures are inlined first,
  docs/design/Procedures.md); --link=<file> adds a side file's sea.func
  macros (--agent=solve). Lemmas are lowered next (after procedures); the run checks every
  lemma's obligation too (`lemmas:` line; docs/design/Lemmas.md; not
  --check-inb / --check-align / --check-ptr-index: assume.lemma-obligations).
  loop-free; one sea.halt; exactly one sea.assert right before it; no
  critical edges; distinct cond_br targets. No sea.halt and no sea.assert
  (every path ends in sea.unreachable): statically safe.
  --lower (= sea-opt --sea-vc-lower) establishes the form and is needed for:
  seaimp variables (else error vc.seaimp), abstract pointers (placed into
  objects; place.* lines), sea.box.all / sea.box.set, merging asserts,
  wide accesses, intrinsics. Loops also need --unroll=k (--agent=unroll).
  nsw / nuw are trusted semantics; the VC encodes the wrapped value (an
  over-approximation, as SeaHorn) unless a range fold uses them
  (--range-fold=on, --check-inb's fold; counted wrap-flags=).
  Floats (f64, f32, f16, bf16; docs/design/FloatingPoint.md): the module's
  sea.fp_env is encoded (`fp.env:` line). sea.fp arithmetic and
  conversions need z3 or --solver=bitwuzla (not bf16): Yices and --terms
  refuse them (vc.fp-solver); --seam / --simplify keep them opaque.
  sqrt / reciprocal are exact. exp, log, rsqrt and ops with `ulp n` are
  refused (vc.fp-op-unsupported: sea-run only) unless --fp-math=uf: bare
  uninterpreted functions, as a call of a `sea.uf` declaration (a function
  the module does not define) always is; axioms state their facts
  (--agent=uf).

COMBINATIONS (goal -> flags):
  another solver, same query     --solver=yices | --solver=bitwuzla
  z3 knobs                       --z3-param=k=v, --z3-logic=QF_BV, --z3-tactic=
  a profile                      --config=seam (= --lower --seam); later wins
  one of several programs        --program=<name>
  the program the VC encodes     --print-lowered=low.mlir --vcgen-only
  memory and pointers exactly    --seam (premises assumed: --agent=seam)
  byte memories as words         --widen-memory=8 (with --lower)

READ (text line -> jsonl record kind, fields):
  tool.version: sea-mlir <version> (first line)    stat
  program: @<name>                                 program: name
  vc-time: <s>, solve-time: <s>                    stat
  solver-answer: sat|unsat|unknown                 stat
  result: sat|unsat|unknown|none                   result: value, [reason]
  assume.<name>: ... (an assumption it rests on)   stat
  Warnings and errors go to stderr as `Warning: ... [kind]`; read them
  (jsonl: diag records on stdout, level, tag, message, notes).

FOOT-GUNS:
  - --timeout bounds the solver's check only, not lowering, encoding or the
    SeaM rewrite: a VC blowup runs past it. Bound those with --mem-limit,
    --max-nodes (exit 8) or an external `timeout`; --progress shows the phase.
    z3 itself can stop seconds past --timeout (a check is stopped only where
    z3 polls its limit): give an external timeout a margin (limitations.md).
  - --mem-limit is RLIMIT_AS (address space, not resident memory): set it
    above the expected resident size with headroom; macOS ignores it
    (warning vc.mem-limit-unenforced; solver limits only).
  - Without --lower an abstract program or a seaimp variable is an error,
    not a different answer.
  - The answer is for the bound of --unroll and under the assume.* lines.

LIMITS: one assertion per run (asserts are merged by --lower); no loops
without --unroll or --summarize-loops; --mem=lambda is z3 only.

MORE: docs/agents/running.md, docs/guide/output.md,
docs/agents/sea-vc/solve.md, docs/agents/sea-vc/lower.md, docs/agents/profiles.md;
sea-vc --help-page=solve and =lower.
)"},
    {"replay", "read a counterexample; a replay that does not confirm it",
     R"(INTENT: read a counterexample, run it again, and tell a program bug from a
tool bug when the replay does not confirm the model.

SESSION:
  1. sea-vc p.mlir --lower > out.txt
       on sat the model is replayed in the interpreter (sea-run's semantics)
  2. read, in order: `nondet:` / `memread:` (the inputs), `replay: <status>`
     (assert-failed expected), `replay: assert-at: <where>` (the failing
     condition), `replay: assert-path:` (up to 5 branches taken),
     `validate: checked=<n> mismatches=<n> dontcare=<n>`, `result: sat`
  3. sea-run p.mlir --input-file=out.txt
       runs the same inputs again (sea-run reads the nondet: lines)
  4. sea-vc p.mlir --lower --replay-original
       also runs the input program before any pass on the model's inputs:
       `replay.original: status=... match=yes|no|undetermined`

WHEN THE REPLAY DOES NOT CONFIRM (exit code -> meaning -> next):
  2  a value differs (`mismatch:` lines) or the run does not fail:
     a VC or interpreter bug, or a load of an earlier memory version whose
     cell was clobbered (`replay: no-clobber-violated:` names it: the
     program's Mem-SSA claim, not the VC) -> reduce it (sea-reduce-test)
  4  (--seam) the run leaves an object: A-INB fails, the program has a
     memory-safety error (`seam.inb-violation:`); also a failed premise
     assert (`premise.failed:`, --symbolic-size=assert)
  6  (--replay-original) the lowered program fails, the input does not:
     a lowering bug, or behaviour that depends on placement
  1 with `result: unknown` (jsonl reason replay-impossible): a memory update
     without inplace cannot be replayed (warning vc.update-not-inplace),
     or the replay reached the interpreter step limit

PRINTS (show values in the counterexample; the VC ignores them):
  sea.print "t" = "x" : i64        weak: by name (loc("x") or nd.<site>);
                                   a value the lowering removed prints
                                   <dangling: x>, never a guess
  sea.print "t" %x : i64           strong: kept alive through the lowering
  --print=lines|tree|off, --print-limit=N (default 1000), --print-locs,
  --print-refs=weak|strong (convert before the lowering; default asis)
  Keep names between tools: sea-opt --mlir-print-debuginfo.
  A summarized loop prints what its obligations read (strong, made by
  sea-summarize-loops, also with strip-markers): print: loop.<head>.<w>.
  <name> = .., w = init (s0), in, state (fresh s), next (loop.next's
  values), exit.<j>; name = the block argument's loc name, else its
  position; no memories; a box.all claim: <unprinted: box.all claim>
  (docs/design/PureLoops.md, "Replay prints").

LOCATIONS (<where> in assert-at, assert-op, assert-path, print at=):
  the op's source position, else its position in the .mlir file (one that
  sea-opt wrote keeps its input's), `-` if none;
  an inlined op: its position, then ` inlined-at=` the call sites, innermost
  first; then ` name=<name>` when the location has one (last field).

READ (jsonl kind: fields used here):
  nondet: site, [ctx], callee, width, value
  replay: status, [at], [loc], [op], [path]
  validate: checked, mismatches, dontcare
  mismatch: def, type, interp, model
  replay-original: status, at, match
  print: path, [at] (other print.* kinds in the docs)

FOOT-GUNS:
  - `validate: mismatches=0` with `replay: assert-failed` is a confirmed
    counterexample; anything else is not, whatever `solver-answer:` says.
  - A weak print of a value the lowering folded away shows <dangling: x>;
    use --print-refs=strong to keep it.
  - In an unrolled program a site has a context (`nondet: ... ctx=[3,0]`);
    sea-run takes `7@[3,0]=v` for one context, `7=v` for all.

MORE: docs/guide/counterexamples.md, docs/reference/print.md,
docs/agents/sea-vc/replay.md (every replay line), docs/design/Print.md,
docs/agents/minimizing.md; sea-vc --help-page=replay.
)"},
    {"slow", "slow, timeout, out of memory: size or search, census",
     R"(INTENT: a job is slow, times out or runs out of memory: find whether the
cost is the query's size or the solver's search, and which source line or
encoding step makes it, before changing flags. Counters are deterministic;
times are not: compare counters first.

WHICH KIND (symptom -> first step):
  result: unknown, solve-time: near --timeout     search or size: step 1
    (warning vc.solve-timeout: the backend, the limit, the query's
    dag-size and mul/div/rem shape as in --arith-stats, what to try)
  no result line, killed, or vc-time: large       VC blowup: step 3
  a change made it slower                          docs/agents/slow-vc.md section 2

SESSION:
  1. sea-vc p.mlir <flags> --smt2 > q.smt2; z3 -v:10 -st q.smt2
       size or search: num-exprs per step, conflicts (the query is the
       solving run's; under --seam or --simplify folded by
       --vc-fold-top-eqs: equisatisfiable)
     sea-vc p.mlir <flags> --z3-param=verbose=10    the same inside a run
  2. sea-vc p.mlir <flags> --dag-stats --vcgen-only
       size with sharing (vc.dag-size, vc.dag-op: <op> <n>); no solver
     sea-vc p.mlir <flags> --arith-stats --vcgen-only
       mul / div / rem by operator, width and source line (arith.loc)
     sea-vc p.mlir <flags> --ite-stats --vcgen-only
       ite-tree memories / addresses / integers per source line (ite.site)
  3. sea-vc p.mlir <flags> --mem-trace --max-nodes=50000000
       a heartbeat of what grows (`log: vc.mem` lines on stderr) and a
       stop with a census (`budget: hit`, budget.op / .rule / .site lines,
       exit 8) instead of an out-of-memory kill
     sea-vc p.mlir <flags> --progress
       `log: vc.phase start|end phase=<p>`: a killed run's last start names
       the phase (lower, encode, simplify, solver-term, ackermann, solve,
       replay)
  4. reduce on a counter, not on time: sea-reduce-test --agent
  5. change one thing, compare counters, then times (seeds for variance)

COMBINATIONS (goal -> flags; each one changes the query):
  memory work left to the solver   read vc.ackermann-constraints; --seam
  byte memories as words           --lower --widen-memory=8
  another solver on the same query --solver=yices | --solver=bitwuzla
  rewrite the BV query, then z3    --solver=arena (an experiment)
  z3's QF_BV path                  --z3-logic=QF_BV
  nonlinear mul / div / rem        --config=nla (an example profile; read
                                   arith.total of --arith-stats first)
  a hard case split                --agent=split
  big terms by value               --ack-dump-pairs=f --eq-audit (with --seam)
  every phase's time               --mlir-timing (stderr, at exit)

READ (text -> jsonl):
  vc-time:, solve-time:, vc.<phase>-time: (--seam-stats)        stat
  vc.dag-size: <n>                                              stat
  budget: hit resource=nodes|rss limit=<n> ...                  stat
  mem-limit: hit, mem-limit-phase: <phase>                      stat
  arith.total / arith.op / arith.loc        arith-total / arith-op / arith-loc
  ite.values / ite.site / ite.loads         ite-values / ite-site / ite-loads

DEFAULTS: no budget (--max-nodes=0, --max-rss=0); --mem-trace-interval and
--progress-interval 10 s (untuned); budgets end once the solver answered,
so a verdict is never replaced.

FOOT-GUNS:
  - --timeout does not stop VC generation; a SeaM rewrite blowup needs
    --max-nodes / --mem-limit or an external `timeout`.
  - A smaller query that is slower is a finding, not noise: record why
    (docs/agents/minimizing.md, "When a smaller query is slower").
  - z3's QF_BV tactic stops simplifying after 300 MB of process allocation
    (warning smt.aig-limit-exceeded): a sign the query grew; raise it per
    job with --z3-aig-max-memory, never by default.

SPEED: --range-fold=on on the normal lowering (off by default) folds
comparisons the integer ranges settle; no premise but the counted nsw / nuw
flags (wrap-flags=, an upper bound); --range-fold=check checks it
(docs/agents/sea-vc/lower.md, "SPEED"). --split-asserts does not run it
by itself: with --range-fold=on each part's lowering folds (wrap-flags on
the split-asserts.split line).

MORE: docs/agents/slow-vc.md (steps 0-8), docs/agents/blowups.md (census,
growth, switches), docs/agents/sea-vc/slow.md (every stats and budget line),
docs/agents/sea-vc/ackermann.md, docs/agents/sea-vc/encode.md,
docs/agents/sea-vc/solve.md (--solver=arena);
sea-vc --help-page=slow, =ackermann, =encode, =solve, =seam, =lower.
)"},
    {"split", "case-split a hard query; what to split on",
     R"(INTENT: a query times out and you suspect one path-merged value (an address
that is an ite over objects, a column index, a branch) makes it hard. Split
the VC into cases (Shannon cofactoring), one solver run per case, to see
which case is hard or to get a verdict case by case. An experiment and
debugging tool: the parts' verdicts combine into one answer.

SESSION:
  1. sea-vc p.mlir --lower --seam --split-candidates
       no solver, `result: none`; lists what --split / --split-leaves can
       split on: split.leaves-candidate (ite-valued addresses, ranked by
       open alias questions), split.bool-candidate (i1 values, block
       guards), split.arith-candidate (values controlling mul / div / rem)
  2. sea-vc p.mlir --lower --seam --split-leaves=<name>
       one part per leaf of that address or integer; <name> from step 1 or
       @<file>:<line>[:<col>] (the value of that kind on that line)
     sea-vc p.mlir --lower --split=<name>        an i1 value or guard: 2 parts
     sea-vc p.mlir --lower --seam --split-auto   pick and split in one run
  3. read split.part: <N> ... result= solve-time= per part, then
     split.verdict: <v> ... hardest-part= and `result:`

COMBINATIONS:
  nested cases                  repeat --split / --split-leaves (one level
                                each, enumerated depth-first)
  stop at the first sat part    --split-stop-on-sat
  each part's query as a file   --split-smt2=<prefix> [--vcgen-only]
  names as the VC sees them     --print-lowered=low.mlir (sea-opt numbers
                                values differently)
  more parts                    --split-max-parts=<n> (default 64, untuned)
  one query per assert, the     --recover-asserts --split-asserts (not a case
  earlier ones assumed          split: lemma chains; docs/agents/sea-vc/checks.md)

READ (text -> jsonl kind: fields):
  split.part: <N> choice=... result=...    split-part: part, choice, result,
                                           vc_time, solve_time, dag, ...
  split.verdict: <v> parts= ...            split-verdict: result, parts,
                                           unsat, sat, unknown, hardest_part
  split.check: level= exhaustive= exact=   (per level; failed: exit 5)
  result: sat if a part is sat (replayed), unsat if every part is,
          none under --vcgen-only, else unknown
  A --seam run that ends unknown with open alias questions prints
  `hint: split: open-aliases=<n>; ...`: start at step 1.

DEFAULTS: --split-check on (z3 proves each level's cases exhaustive and the
chosen value exact; rlimit 10000000); --split-max-paths 1024 (ite tree
paths); --split-candidates-max 20 lines per list.

FOOT-GUNS:
  - Not with --smt2, --reach, --ack-relax or --mem=lambda; --split-auto
    and --split-candidates need --seam.
  - Each part is a full encoding and solver run: 64 parts cost 64 runs.
  - A part's status 1, 2, 4, 5 or 6 stops the split with that status.
  - A target the encoding never meets is vc.split-unmet; one case only is
    warning vc.split-trivial: the selector named the wrong value.
  - Rankings are cheap counts, not a measure of hardness.

MORE: docs/design/Split.md, docs/agents/sea-vc/split.md (every split line
and field); sea-vc --help-page=split.
)"},
    {"seam", "pointers and objects with SeaM; the premises it assumes",
     R"(INTENT: verify programs with pointers and objects efficiently. --seam
(SeaM) rewrites every load and store as it is encoded, deciding hits and
misses by object identity, so far less memory reasoning reaches the
solver. It is conditionally sound: it assumes named premises about the
program, reports them, and leaves their discharge to a separate job.

PREMISES (assumed by default, never discharged inside the run):
  A-SEP    no cell is accessed through two different objects in one run
  A-NULL   no access of positive width through an object of size 0 (null)
  A-NOWRAP an access address base + offset does not wrap
  A-INB    every access stays in its object; implies all three.
  Discharge: --check-inb (A-INB) -> --agent=checks.

SESSION:
  1. sea-vc p.mlir --lower --seam
       (--config=seam is the same); abstract programs are placed first
  2. read the ledger: `seam.premises: assumed accesses=<n> conditions=<m>`
     and `assume.a-sep: seam=<n>`, `assume.a-null:`, `assume.a-nowrap:`
     (rewrites resting on each). unsat holds for programs whose accesses
     satisfy them.
  3. sea-vc p.mlir --check-inb --lower --seam --ackermannize=off
       discharge A-INB: `check-inb.discharges: a-inb a-sep a-null a-nowrap`
  4. a warning vc.seam-out-of-object / `seam.out-of-object:` lines: an
     access that can never be in its object (classified by where it lands);
     the premises stay. --seam-out-of-object=fallback reruns without them.

COMBINATIONS (goal -> flags):
  no premises at all              --seam-premises=0 (and --seam-layout=0)
  what fired                      --seam-stats (seam.<counter>: <n>)
  check every rewrite             --seam-check[=N] (exit 5 if one is invalid)
  the rule trail                  --seam-trail=t.jsonl (sea-seam-trail)
  undecided equalities            --eq-audit[=N] (were they decidable?)
  wide accesses as one term       --seam-wide (experimental)
  read-only bytes as 8-byte words --seam-words=auto [--words-check]
  pointer loads exactly           --ptr-companion=exact (opaque pointers)
  small memmoves as copies        --expand-memmove=K (with --lower)

READ (text -> jsonl kind):
  seam.premises: assumed|off ...           stat (value, accesses, conditions)
  assume.a-sep: seam=<n> ...               stat
  seam.out-of-object: accesses= object= shared= unknown= null= gap=   stat
  seam-check: firings= checked= valid= invalid= unknown=              stat
  object: name=obj.<seg> order= kind= base= size= align=
                                  object: id, symbol, order, objkind, base,
                                  size, align
  exit 4: a sat that leaves an object (A-INB fails): memory-safety error
  exit 5: a rewrite invalid or premise-false (`seam-check-invalid:`): a bug,
          the verdict is not to be trusted

FOOT-GUNS:
  - An unsat under --seam without a passing --check-inb rests on A-INB:
    report both, never the unsat alone.
  - memset / memmove / memhavoc of byte memories are exact terms of any
    length under --seam (no n <= 16 bound as without it): an old unsat may
    become sat.
  - Needs --vc-join=ite (the default); segments with duplicate names or
    overlapping ranges are errors.

MORE: docs/reference/seam.md (background), docs/design/SeaM.md,
docs/design/SeaM-memops.md, docs/agents/sea-vc/seam.md (every flag, rule
counter and line), docs/agents/sea-vc/memory.md (memory model);
sea-vc --help-page=seam, =memory, =ackermann and =lower.
)"},
    {"checks", "named assumptions and the jobs that discharge them",
     R"(INTENT: an answer that rests on a named assumption is only as good as the
assumption. Read the ledger of what was assumed, then run the job that
discharges it. Each job is a separate sea-vc run on an instrumented
program: the program's own asserts dropped, the premise asserted; unsat
means the premise holds (within the bound).

LEDGER (lines an answer rests on; read them after every unsat):
  seam.premises: assumed ...     A-SEP / A-NULL / A-NOWRAP (--agent=seam)
  assume.a-sep|a-null|a-nowrap: seam=<n>   rewrites resting on each
  assume.unroll-bound: cuts=<m> bound=<k>  executions within --unroll only
  assume.lemma-obligations: lemmas=<n>   obligations unchecked: --reach /
    R_T / a sea-split-lemmas part (ensures assumed), --check-inb /
    --check-align / --check-ptr-index (requires => ensures assumed)
  assume.uf-axiom: lemmas=<n> instances=<i>   axioms over exp / sea.uf
  assume.pair-iteration: program=<p> asserts=<n>   a pair program assumes
    n asserts of iteration program <p>: unsat needs <p> unsat too
  assume.memset-bound: count=<n> bound=<K> symbolic lengths <= K (no --seam)
  assume.symbolic-size-bound: allocs=<n> room=<r>   sizes <= room
  assume.ptr-meta-intact / ptr-int-copy-inb / ptrint-provenance /
  memhavoc-null-noop / addr0-is-null: pointer-model assumptions
  assume.fp-nan-bits / fp-to-int-in-range: vc ops=<n>  float over-definitions
  (docs/agents/sea-vc/checks.md says when each appears)

JOBS (premise -> command -> unsat means):
  A-INB      sea-vc p.mlir --check-inb --lower --seam --ackermannize=off
             every access stays in its object (discharges A-SEP, A-NULL,
             A-NOWRAP too): check-inb.discharges: a-inb a-sep a-null ...
  A-ALIGN    sea-vc p.mlir --lower --check-align
             every `align` promise of a load / store / memset / memmove
  GEP flags  sea-vc p.mlir --lower --check-ptr-index
             every used inbounds / nusw / nuw promise of sea.ptr.index
  shadow     sea-vc p.mlir --lower --check-shadow-start
             no shadow range op starts before its object (buf - 1;
             no premise: the keys do not wrap, such a range misses)
  ranges     sea-vc p.mlir --lower --range-fold=check
             every fold of --range-fold=on is valid, checked under the
             program's nsw / nuw flags (also the job's: --check-inb-range-fold)
  job folds  --check-inb ... --check-inb-range-fold=check
             every fold of the job's range fold (under=range-fold)
  A-PTRINT   sea-vc p.mlir --lower --seam --ptr-companion=check
             every split pointer load reads the stored pointer
  sizes      --symbolic-size=assert: assert, not assume, room >= size
             (a run over it: premise.failed:, exit 4)
  loop bound --unroll-check-cuts (--agent=unroll)

SESSION (A-INB):
  1. sea-vc p.mlir --check-inb --lower --seam --ackermannize=off
       one part per bounds check left after static discharge and the
       range fold (check-inb.range-fold:, under=range-fold), each a
       sea-vc process (earlier checks assumed)
  2. read check-inb.part: <i> ... at=<loc> [inlined-at=<loc>,...]
     result= status= (inlined-at: an inlined access's call sites),
     check-inb.parts: total=
     unsat= sat= unknown=, check-inb.discharges: <premises> under=<names>
     (under=: what the discharge itself rests on)
  3. a sat part: the run leaves its object there: a memory-safety error
  4. keep or inspect parts: --check-inb-dir=d (with --vcgen-only: write the
     parts and d/manifest.json, run none)

LEMMA CHAINS (C sasserts as lemmas, SeaHorn's export):
  1. sea-vc p.mlir --lower --recover-asserts --split-asserts --split-asserts-log
       one part per sassert, the asserts before it on its path assumed
  2. read split-asserts.part: <i> at=<loc> [inlined-at=<loc>,...]
     [name=<n>] [conjunct=<i>/<n>] [ctx=[i,..]] assumed=<n> result= time=
     (conjunct: which part of a split or.cond; inlined-at: an inlined
     assert's call sites, innermost caller first; at= is its own position;
     name: its location's name; ctx: an --unroll copy's context, stable
     across bounds) (split-asserts.assumed: <i> <loc> [name=] [ctx=] part=<j>
     ...: the lemmas it rests on); folded=part|split: settled before the
     solver (unsat, no time); result=skipped reason=max-time: not started
     (--split-asserts-max-time); model lines follow a part: ... part=<i>
  3. result: a part's error status wins; else sat if a part is sat (its
     at= is the failing lemma); unsat iff every part is; else unknown (a
     part that timed out: strengthen or split the lemma at its at=)
  4. one assert only: --split-asserts-only=<name> (or fields copied from
     its part line: "name=<n> inlined-at=<loc>", at=, conjunct=, ctx=,
     part=);
     the asserts it assumes are not checked: under= earlier-asserts; no
     match or several: error (candidates listed), no part run

READ (jsonl kind: fields):
  check-inb.solver: [fp_parts]: FP parts on z3, not Yices
  check-inb.part: part, id, at, [at_inlined], [ctx], result, status, time
  check-inb.parts: total, unsat, sat, unknown, other, skipped, premise
  check-inb.discharges: premises, under
  premise: status, name, [size, room], at

FOOT-GUNS:
  - A job's unsat says nothing about the program's own assertion: run the
    main job too; report both.
  - --check-inb needs an abstract program, --lower, --seam and
    --ackermannize=off; it is a job of its own: not with --check-align,
    --check-ptr-index, --reach, --range-fold=check or
    --ptr-companion=check. --check-ptr-index is not with --check-align.
  - --check-ptr-index-assume-asserts is a diagnostic, never a discharge
    (circular with the main job).
  - A sat of the main --seam job that leaves an object is exit 4, not a
    counterexample to the assertion.

MORE: docs/design/CheckInb.md, docs/agents/sea-vc/checks.md (every ledger
and job line), docs/reference/output-formats.md ("The A-INB discharge
job"), docs/design/PtrIndex.md; sea-vc --help-page=checks.
)"},
    {"lemma", "a fact proved once, applied often: sea.lemma",
     R"(INTENT: prove a hard arithmetic fact once, in small guided queries, and
use it wherever the program needs it, by explicit instantiation.

WHEN: a bit-vector fact the solver misses whole (64-bit udiv / urem / mul,
a case split it does not find) but proves in steps; or one fact needed at
many sites. Pure integer facts only: no memory, pointers or quantifiers.

WRITE (module level; full example: docs/guide/lemmas.md):
  sea.lemma @L [engine "z3"|"yices"|"bitwuzla"] [z3_params ["k=v", ...]]
    [requires {...}] body {...} ensures {...}    (requires absent: true)
  engine: the solver that proves L (default: the run's --solver);
    z3_params only with no engine or engine "z3"
  requires / ensures: one block of pure integer ops, sea.yield of an i1
  body: loop-free; pure ops, sea.assert guides (loc("name")), sea.cond_br
    case splits, sea.apply of other lemmas, sea.lemma.end on every path
  sea.apply @L(%a, %b : i16, i16) in a program block (or another body):
    assert requires(a, b); assume ensures(a, b)

SESSION:
  1. sea-run p.mlir --fuzz=100000
       cheap first test of the lemmas on the values the program applies
       them to: status lemma-violated (fuzz.lemma-violated) is a
       counterexample to a lemma; read status:, the exit code is 0
  2. sea-vc p.mlir --lower
       one query: the program and every lemma's obligation (assume
       requires; body; assert ensures), applied or not
  3. sea-vc p.mlir --lower --split-asserts
       one part per assert; a lemma's guides are assumed in its later
       parts, and its z3_params apply to its parts only (e.g. int-blasting:
       "smt.bv.solver=2"); the lemmas' parts run (and print) first;
       a lemma's parts run its engine; unsat iff every part is

READ:
  lemmas: count=<n> applies=<k>           (jsonl kind lemmas)
  split-asserts.part: <i> ... name=<n> assumed=<k> result=
    name=lemma.<L>.<label>  a guide (or .ensures, .apply.<K>.<k>.requires)
    name=apply.<L>.<k>.requires  application k of L (program order, from
      0) whose arguments break the lemma's requires; in a loop under
      --unroll each copy adds ctx=[i,..]: select one with
      --split-asserts-only="name=apply.<L>.<k>.requires ctx=[i]"
    other names: the program's own asserts
    solver=<engine>  the part ran its lemma's engine, not the job's
  sat: `nondet: ... callee=lemma.<L> value=1` took L's obligation;
    `replay: assert-op: ... name=` names the failed assert
  split-asserts.under: none | lemma.<L>,...  obligations this run did not
    check: with --split-asserts-only=<name> (one part) the answer holds
    only once each listed lemma is checked (a full --split-asserts run)

FOOT-GUNS:
  - In a split the program's part can be unsat while a lemma part is sat:
    it rests on the false ensures; the verdict is sat.
  - z3_params without --split-asserts: warning lemma.z3-params-unused
    (one query, the command line's options) unless every assert of the
    program is that lemma's (then they apply); other solvers ignore them.
  - engine other than --solver in one query: lemma.engine-mismatch (use
    --split-asserts or sea-split-lemmas); an engine not built: lemma.engine-unavailable; a
    part its engine refuses (bf16 under bitwuzla) is result=error, never
    rerun with another solver; --z3-* etc. do not reach another solver's
    parts (warning lemma.engine-option-ignored).
  - Refused: lemmas without --lower (lemma.lower); --recover-asserts
    (lemma.job); --check-inb, --check-align, --check-ptr-index on a
    program lowered before (sea.lemmas, lemma.job); an apply in a
    sea.loop, requires or a macro (lemma.apply-place); a cycle of
    applications (lemma.cycle).
  - --reach, --check-inb, --check-align, --check-ptr-index: answers rest
    on the obligations (assume.lemma-obligations); the check jobs assume
    each apply as requires => ensures; the program's own run discharges.
  - A fact that depends on constants (a divisor): one lemma per constant,
    named for it; sea-gen-straddle-lemmas generates such modules.

MORE: docs/guide/lemmas.md (worked example, refusals), docs/design/Lemmas.md
(semantics, lowering, limits); sea-run --agent (lemma-violated); axioms
(facts of uninterpreted functions, no body): --agent=uf.
)"},
    {"uf", "UFs, axioms, --fp-math=uf",
     R"(INTENT: prove a property of code that calls a function the VC does not
interpret: an external or hardware operator, a client callback (a sea.uf
declaration), or an FP math op without an exact encoding (exp, log,
rsqrt, sqrt / reciprocal with `ulp n`, under --fp-math=uf). The answer
holds for every function that satisfies what the module states of it.

DECIDE (need -> write):
  any function, congruence only     a sea.uf declaration; sea.call it
  a fact the proof needs            sea.lemma @A axiom; sea.apply @A(..)
  the fact at every call            axiom trigger (no requires; the
                                    condition goes in `when`)
  exact values at known inputs      a wrapper sea.func: select the exact
    (special values; x mod N is x   value there, the op or UF elsewhere
    for 0 <= x < N)                 (@rsqrt_s below)
  an external or hardware function  sea.uf plus axioms; check the axioms:
                                    sea-run --link-override-uf with a body,
                                    sea-run --fuzz (trigger axioms are
                                    checked at every call)
  a fact of the program's own ops   a lemma with a body (--agent=lemma)

SYNTAX (one module; sea-vc --lower --fp-math=uf proves it):
)" SEAVC_UF_SYNTAX R"(
--fp-math=uf: exp, log, rsqrt and ops with `ulp n` are bare uninterpreted
functions: no error bound and no special values are encoded. A ulp bound
is neither monotone nor an exact flush: an axiom stronger than the bound
(monotonicity, exact +0 on underflow) is a separate claim about the
hardware; check such claims with sea-run --fuzz.

SESSION:
  1. sea-run p.mlir --fuzz=100000 --link=impl.mlir --link-override-uf
       the axioms on impl.mlir's body for the sea.uf (without one, any
       values: lemma-violated only says an axiom is not true of every
       function); `ulp n` ops draw within their bound
  2. sea-vc p.mlir --lower --fp-math=uf
  3. sat: sea-run p.mlir --input-file=<sea-vc output> replays the fnval:
     rows; the answer is for the model's function

COMBINATIONS (goal -> flags; sea-vc --help-page=uf):
  manual instances only             --uf-instantiate=none
  the sea.uf is a linked body       --link=f.mlir --link-override-uf
  skip the vacuity check            --uf-axioms-consistency=false

READ:
  fnval: fn=<f> arg=<a>[,<b>] value=<v> origin=model   a value used
  uf-cex: model model-only=<f>   sat for a model of the sea.uf (status 0)
  uf-cex: confirmed path=same|diverged [table=<f>]   run B (the declared
    semantics of the math ops) fails the assert too: sat (status 0)
  uf-cex: unconfirmed + uf.value: <op>(<a>) = <v> real= type= [ulp= steps=]
    the model needs a value the op does not allow: unknown (status 10);
    state the missing fact (wrapper or axiom)
  uf.axiom: <A> instances=<n> check=none   the answer rests on A
  uf.axioms-consistency: consistent | vacuous-with-axioms (warning
    uf.axioms-vacuous: the axioms contradict the path, the unsat says
    nothing) | vacuous | unknown | skipped
  status 4 uf.axiom-violated: run B found an axiom instance false

SEA-RUN: a sea.uf call takes the row fn.<f>@<a>[,<b>]=<v> (--input,
--input-file: also fnval: lines), else --missing or the fuzzer's value.
A `ulp n` op takes its row, checked (out of bound, or not the reference
at a special input: interp.fp-bound), else the reference; --missing=random
and --fuzz draw within the bound. Axioms are checked at each apply and
trigger axioms at every call: status lemma-violated.

FOOT-GUNS:
  - A lemma with a body over a UF is refused (lemma.uf): only axioms.
  - A trigger axiom whose requires is not true: lemma.trigger-requires.
  - --terms / --solver=arena refuse UFs (vc.uf-arena).
  - --uf-instantiate=none is sea-vc only: sea-run checks trigger axioms
    at every call, so replaying such a sat can be lemma-violated.

MORE: docs/agents/sea-vc/uf.md (worked example, options),
docs/design/UninterpretedFunctions.md, docs/design/FpMath.md;
sea-vc --help-page=uf.
)"},
    {"unroll", "loops: bounds, cut checks, summaries",
     R"(INTENT: verify a program with loops by bounded unrolling, and find out
whether the bound was enough.

SESSION:
  1. sea-vc p.mlir --lower --unroll=4
       k = 4 executions of each loop head per context (a body that runs n
       times needs k = n + 1); a back edge past k goes to a cut
  2. sat: a real counterexample within the bound (replayed; sites carry a
     context: `nondet: site=7 ctx=[3] ...`; the failing copy of an assert:
     `replay: assert-ctx: [3]`; --split-asserts parts: ` ctx=[3]`)
     unsat: holds only for executions within the bound:
     `assume.unroll-bound: cuts=<m> bound=<k>`
  3. sea-vc p.mlir --lower --unroll=4 --unroll-check-cuts
       after an unsat, a separate cut query asks whether any cut is
       reachable, in rounds until every reachable cut is reported:
       `unroll-cuts: unreachable` drops assume.unroll-bound; a reachable
       cut is `unroll-bound-reached: head=<id> ctx=[i,j]`, exit 9
  4. raise the bound of the loops reported: --unroll-at=<head id>=<k>
     (repeatable), or write and edit the loops file:
     sea-vc p.mlir --lower --unroll=4 --unroll-check-cuts --unroll-loops-out=l.json
     sea-vc p.mlir --lower --unroll=4 --unroll-bounds=l.json

COMBINATIONS:
  per-loop bounds            --unroll-at=<head>=<k>, --unroll-bounds=<file>
                             (command line wins; --unroll for the rest)
  structured loops (sea.loop) --lower --unroll=k (inlined to CFG loops
                             first; replay on the sea.loop itself with
                             --replay-original)
  loop summaries (inv / post) --lower --summarize-loops: unsat proves the
                             original; a sat is unconfirmed (exit 10)
  summaries in two stages    sea-opt --sea-summarize-loops='strip-markers=true
                             manifest=<f>' -o obl.mlir, printed with
                             sea-opt --mlir-print-debuginfo: a plain program
                             for any job (a sat is status 0); <f> says which
                             assert and site is the summary's
  cut check inside a job     --check-inb or --reach with --unroll-check-cuts

READ (text -> jsonl kind: fields):
  unroll: bound=<k> copies=<n> cuts=<m> loops=<l> [at=...]          stat
  assume.unroll-bound: cuts=<m> bound=<k>                            stat
  unroll-bound-reached: head=<id> ctx=[i,j] [uf=model]
                                    unroll-bound-reached: head, ctx, [uf]
  unroll-cuts: unreachable|reached|unknown|error cuts=<m> reached=<r>
                                              unroll-cuts: status, ...
  summary-cex: unconfirmed loops=<n> [uf=model]
                                      summary-cex: value, loops, [uf]
  Lines of the cut query's job carry the prefix `unroll-cuts.`.

DEFAULTS: no default bound: a program with a loop and no --unroll is an
error; --unroll-check-cuts off.

FOOT-GUNS:
  - Inside an outer loop a bound is per outer iteration.
  - An unsat with assume.unroll-bound may be vacuous when every execution
    reaches a cut; --unroll-check-cuts or --agent=reach tells.
  - --unroll needs --lower; an irreducible CFG is error
    unroll.irreducible; an unknown head id is unroll.unknown-head (it
    lists the heads).
  - --unroll-check-cuts runs with the plain query, --check-inb and
    --reach with kind checks only; with any other job (--smt2, --vcgen-only,
    --split*, --check-align, --range-fold=check, --reach=blocks,
    --reach-only, ...) it is error unroll.cut-check-job.
  - --summarize-loops is not with --seam, --check-inb, --reach or
    --replay-original.

MORE: docs/design/Unroll.md, docs/design/PureLoops.md (sea.loop and
summaries), docs/reference/loops-file.md, docs/agents/sea-vc/unroll.md
(every rule and line); sea-vc --help-page=unroll and =replay.
)"},
    {"loop-rules", "loop writes: footprint, effect, pair",
     R"(INTENT: prove what a sea.loop writes for every trip count, without
unrolling: sea-summarize-loops adds obligations about one arbitrary
iteration's writes and, for effect, makes the memory after the loop one
sea.box.set that the rest of the program is checked on.

CHOOSE (rule=<head> -> claim -> you define @<prog>.loop.<head>.<fn>):
  footprint  each write in [lo, lo + len) from the base       fp.lo fp.len
  distinct   no byte written twice in one iteration            -
  effect     memory after = box.set of value over [lo0, count)  fp.lo fp.len
             (memsets, integer stores; exits write nothing)    effect.value
                                                               effect.count.<j>
  pair       no byte written by two iterations (pair program)  rank
  effect-mask  effect with gaps (pitched rows): value on masked   + effect.mask
             offsets, gap (initial memory) on the others          effect.gap
  effect=<h1>+<h2>, pair=<h1>+<h2>: two loops in sequence, the second
             starting from the first's memory (tile.lo / tile.len / rank /
             trips.0 per loop for effect)
  generate=inv adds .inv (the invariant); rules combine: effect=1 pair=1
  names that survive edits: {sea.loop_name = "tiles"} on the head's branch
             (then effect=tiles, @<prog>.loop.tiles.*); a mutant reuses the
             side file with side-prefix=<mutant>=<prog>
  <head>@<k>: the rules are about memory state component k, the loop's
             other memories are loop state (needed when it writes two;
             summarize.write-memories otherwise); pair=1@2+5@1

SESSION:
  1. sea-opt --sea-stamp-block-ids --sea-dump-loops=format=wto p.mlir -o /dev/null
       `wto: 0 (1 2) 3 4`: a loop in parentheses, its head first (1)
  2. sea-opt --mlir-print-debuginfo --sea-stamp-block-ids --sea-summarize-loops=
       'generate=inv effect=1 strip-markers=true manifest=m.json' p.mlir -o obl.mlir
       obl.mlir declares the functions (sea.func private @<prog>.loop.1.*);
       m.json: their arguments (from state / ins / offset / exit), roles
  3. write defs.mlir: one sea.func per declaration, same signature
  4. sea-vc obl.mlir --link=defs.mlir --lower --seam
       the iteration program: invariant, rule asserts, the claim after
       (with pair=<h> the module has two programs: add --program=<prog>
       here and in 5, else error: several programs)
  5. every rests_on job of m.json (rules[], and a pair program's entry):
     sea-vc obl.mlir --link=defs.mlir --lower --seam --ackermannize=off --check-inb
     pair: --program=<prog>.pair.<h>, with and without --check-inb
     the loop is proved only when every listed job is unsat too

READ (replay: assert-op: ... name=<n> of a sat):
  sea.summary.init|step|exit   the invariant or post
  sea.loop.within              a write outside [lo, lo + len)
  sea.loop.distinct            a byte written twice in one iteration
  sea.loop.value|tile|count    effect: tile values, adjacency, exit count
  sea.loop.nowrap              effect on a shadow memory: a tile reaches offset 2^64
  sea.loop.mask|gap            effect-mask: a write off the mask, a gap not as declared
  sea.loop.rank / sea.pair.disjoint   pair: rank growth, a common byte
  sea.loop.rank.init|rank.step|adjacent|trips   effect of two loops
  nondet: ... callee=sea.summary.state   the arbitrary iteration's state

CONFIRM a sat on the source (instrument-only: the asserts, no summary):
  sea-opt --mlir-print-debuginfo --sea-stamp-block-ids --sea-summarize-loops=
    'generate=inv effect=1 instrument-only=true manifest=p.json' p.mlir -o pp.mlir
  sea-vc pp.mlir --link=defs.mlir --lower --unroll=4
  (a sat here is a run of the source; with --unroll-check-cuts an unsat
  past the contract's bound agrees with the proof)

FOOT-GUNS:
  - A sat of the obligation program is a state the invariant allows: a
    wrong invariant or function, or a real bug; confirm by unrolling.
  - Refusals are sea-opt errors (the manifest marks the loop refused):
    summarize.rules-two-stage (add strip-markers=true manifest=),
    summarize.rule-head (stamp ids; read the head from wto),
    summarize.manifest-no-debuginfo, summarize.effect-write-op; full
    table: docs/guide/loop-rules.md.
  - An offset read from a memory the loop carries (a counter in a stack
    cell) is arbitrary in the obligation programs: warning
    summarize.write-from-state-memory; run sea-promote-allocas first.
  - sea-vc: call.undefined (a declaration without --link definition),
    vc.box-set-symbolic (effect's count is symbolic: add --seam).

MORE: docs/guide/loop-rules.md (worked example), docs/design/LoopWriteRules.md
(rules, theorems, section 4.4 refusals), docs/design/PureLoops.md,
docs/agents/sea-vc/unroll.md; --agent=unroll, --agent=checks.
)"},
    {"reach", "vacuity and coverage: is each check site reachable",
     R"(INTENT: an unsat is worthless if the assertion is never reached, or if the
assumes rule out every execution (vacuity). --reach asks, per check site,
whether some execution reaches it with every earlier assume holding: one
query per target, each reachable one replayed. Not the safety query: no
`result:` line.

SESSION:
  1. sea-vc p.mlir --lower --reach
       targets: every sea.assume, sea.assert and sea.unreachable (a folded
       assume of false) and every sea.cover %c (reached with %c = 1) of the
       lowered program; --reach=<kinds>: checks, blocks, failures, covers,
       all (alone: checks,covers)
  2. read one `reach: <id> reachable|unreachable|unknown op=<op> ...` per
     target, then `reach.summary: targets= reachable= unreachable= unknown=`
     An unreachable check site is vacuity or dead code; a reachable one has
     satisfiable preconditions (on the premises under --seam).
  3. sea-vc p.mlir --lower --reach --reach-witness=w
       each reachable target's inputs to w/reach-<k>.txt:
       sea-run <lowered program> --input-file=w/reach-<k>.txt reaches it
  4. compare two lowerings or encodings target by target:
     utils/cover-diff.py in a source checkout (targets match by site=<k>)

COMBINATIONS:
  run inputs first, query the rest  --reach-corpus=<dir|file> --reach-fuzz=1000
                                    (reached: via=run, no query)
  deterministic budget per query    --reach-rlimit=300000000 (unknown
                                    reason=rlimit); --timeout bounds each too
  R_T programs, no query            --reach-programs=<dir>: per target T,
                                    every assert dropped, assert(false) at T;
                                    sea-vc on R_T is sat iff T is reachable
  an assert's failure as a target   --reach-failures (= kind failures)
  a fact behind a pick, a value     sea.cover %c in the program (no effect
  that is never there               on the verdict); --reach=covers: only them
  some targets only                 --reach-only=<selector> (repeatable;
                                    name=, at=, inlined-at=, site=, id=)
  hard instances                    all targets with --reach-rlimit, then
                                    the unknown ones by --reach-only=id=<id>
                                    with other options, or --reach-programs
  the lowering's facts kept         --reach-fold-facts (assume-fold and
                                    prune-edges, off under --reach)

STATUS (not a safety verdict): 0 every target decided and every reachable
one replayed to it; 3 some unknown; 4 a replay stops at a memory-safety
error before its target; 2 a replay disagrees (a bug); 1 error.

READ (text -> jsonl kind: fields):
  reach: <id> <status> op=<op> [reason=] [replay=] [via= by=] at= [site=]
       -> reach: id, status, op, [via, by], [reason], [replay], at, [site]
  reach.summary: targets= reachable= unreachable= unknown= queries=   stat
  reach.runs: decided= ... (with --reach-corpus / --reach-fuzz)       stat
  Ids: file:line:col of the op (@ inlined-at; `unlocated#<k>`, `#<n>` on a
  repeat); stable for one input and options.

DEFAULTS: one incremental solver for every query (separate solvers with
--reach-corpus / --reach-fuzz); queries in reverse program order
(--reach-order=deepest), so a deep target's model run decides earlier ones
(via=model-run).

FOOT-GUNS:
  - Targets are those of the lowered program: a site the lowering removed
    (an assume of true, code after an assume of false) is not listed.
  - Not with --smt2, --vcgen-only, --sink-assumes, --ptr-companion=assume|check.
  - --reach-programs exits without a query; run sea-vc on each R_T.
  - --fp-math=uf: unreachable holds for every function that agrees with
    the reference at the constant arguments the lowering folds (ops
    without ulp), so for the declared semantics (vacuity stands);
    reachable uf=model holds only for the model's tables; run=real on a
    memory-error: run B broke A-INB.
    sea.uf calls: a target reached after a sea.uf value is uf=model.
  - Lemmas: unreachable answers rest on the obligations
    (assume.lemma-obligations); a vacuous lemma is every
    name=lemma.<L>.ensures unreachable (docs/design/Lemmas.md).

MORE: docs/guide/proof-controls.md, docs/reference/output-formats.md
("Reach"), docs/agents/sea-vc/reach.md (every rule and line);
sea-vc --help-page=reach.
)"},
    {"smt2", "the query as SMT-LIB; compare the queries of two builds",
     R"(INTENT: get the query out of the tool: to run a solver by hand, to measure
it, or to compare the queries of two builds or two encodings.

SESSION:
  1. sea-vc p.mlir --lower --smt2 > q.smt2
       the query z3 solves, as SMT-LIB, on stdout; no solver run. The
       statistics go to stderr; jsonl puts the query in an smt2 record.
  2. z3 -v:10 -st q.smt2        size or search (--agent=slow)
  3. sea-vc p.mlir --lower --vcgen-only
       build and check the VC, print its statistics, `result: none`
  4. sea-vc p.mlir --lower --print-lowered=low.mlir --vcgen-only
       the program the VC encodes, named as the VC names it

COMBINATIONS:
  a query Yices and Bitwuzla read  --smt2 --smt2-dialect=portable (mul
                                   overflow, bvredor / bvredand expanded
                                   exactly: z3 then solves an equivalent
                                   query); const-array, lambda, quantifiers
                                   have no portable form (warned
                                   smt2.nonportable.<name>)
  the unfolded VC                  --vc-fold-top-eqs=false (folded by
                                   default only under --seam or
                                   --simplify: equisatisfiable with the
                                   VC, not equivalent; otherwise
                                   vc.fold-top-eqs-status: off-no-simplify)
  one file per split part          --split-smt2=<prefix> (--agent=split)
  the last --ack-relax round       --ack-relax-smt2=<file>

COMPARE (utils/ of a source checkout, not installed; each with --agent):
  query-diff.py     two sea-vc binaries, one corpus: identical / order /
                    both-unsat / equiv-sat / DIFF / unknown per job; the
                    gate of a change that must not change queries
  encoding-diff.py  one sea-vc, two programs (two encodings of one job)
  output-diff.py    two builds, text and jsonl output, timings masked
  These pass --vc-fold-top-eqs=false themselves when the binary knows it.

NAMES IN THE QUERY: the names `sea-opt --mlir-use-nameloc-as-prefix`
prints (%x, ^bb1); nondet constants nd.<site> (an unrolled copy:
nd.7.3.0); with --seam an object base obj.<segment name>
(obj.heap.1, obj.null). The SMT-LIB symbols may carry a suffix (nd.0_0).

READ:
  header `; sea.smt2-dialect <d>`, one `; sea.smt2-nonportable <name>` per
  construct another solver does not read, `(set-logic ALL)` (or
  --z3-logic), the asserts, `(check-sat)`
  jsonl: smt2: text (the whole query)

FOOT-GUNS:
  - Not with --reach, --ack-relax (use --ack-relax-smt2) or a split
    (use --split-smt2).
  - both-unsat from query-diff is equisatisfiability only: any two unsat
    queries are both-unsat.
  - The printed query is the one the solving run uses, after every
    rewrite: compare queries made with the same flags.

MORE: docs/agents/sea-vc/smt2.md, docs/agents/slow-vc.md section 1,
docs/agents/gates.md; sea-vc --help-page=smt2, =encode, =ackermann and
=split.
)"},
    {"output", "jsonl and jq, BRUNCH stats, logs, options",
     R"(INTENT: drive sea-vc from a script: one JSON object per stdout line, a
stable field order, the verdict and counters selected by kind and key.

SESSION:
  1. sea-vc p.mlir --lower --format=jsonl > run.jsonl
       every stdout line {"kind":"<kind>", <fields>..., "text":"<text line>"}
  2. jq -r 'select(.kind=="result").value' run.jsonl          the verdict
  3. check the exit status against the verdict (--agent=status), and read
     the diagnostics: diag records, level error|warning|remark, tag (the
     kind), message, notes (more lines):
       jq -c 'select(.kind=="diag")' run.jsonl
  4. sea-vc p.mlir --lower --brunch-stats
       also `BRUNCH_STAT <key> <value>` lines (one-token values; brunch and
       a source checkout's utils/bench.py collect them into a CSV)

JQ (on run.jsonl):
  jq -c 'select(.kind=="replay") | {status, at, path}'
  jq -r 'select(.kind=="print") | [.path, .repr] | @tsv'
  jq -r 'select(.kind=="print" and (.scope//""|startswith("loop.")))
         | .text'                  a summarized loop's values
  jq -c 'select(.kind=="stat" and (.key|startswith("assume.")))'
  jq 'select(.kind=="stat" and (.key|startswith("seam.rule."))) | {(.key): .value}'
  jq -s 'map(select(.kind=="stat" and (.brunch|not))) | map({(.key): .value}) | add'

SCHEMA (the kinds a script reads first; all kinds and fields:
docs/reference/output-formats.md, "JSONL"):
  stat     key, value (a number when the text is one), one field per k=v
           of the line; a field named kind/text/value twice gets a `_`
           suffix; BRUNCH_STAT lines have "brunch":true
  line     text only (a line not of the form `key: ...`)
  program  name
  result   value: sat|unsat|unknown|none, [reason] (replay-impossible)
  object   id, symbol, order, objkind, base, size, align
  replay   status, [at], [loc], [op]; nondet, memread, validate, mismatch,
           print*: --agent=replay
  reach, split-*, unroll-cuts, smt2: in their topics; check-inb.*,
  split-asserts.* (docs/agents/sea-vc/checks.md): --agent=checks
  Integers are JSON numbers below 2^53, else decimal strings. `jq -r .text`
  gives the text output back (timings aside). Objects have one id
  everywhere (stack.1, heap.3, global.g): join on it.

LOGS (stderr, or --log-file=<path> / SEA_LOG_FILE; off by default):
  --log=<pattern>[:<level>],...   pattern: a tag, <prefix>.* or *; level 1
                                  flow, 2 object, 3 detail, 0 off
  --log=help                      lists the tags
  '--log=*:1'                     the whole flow: vc.phase, lower.pass,
                                  vc.solve
  --log=warn.<kind>:2             every occurrence of a warning
  One line per event: `log: <tag> [<msg>] k=v ... [at <loc>]`; under jsonl
  {"log":"<tag>","level":L,...,"text":...}.
  MLIR's options apply to the lowering: --mlir-print-ir-after-all,
  --mlir-timing (also times sea-vc's phases), ... (sea-vc --help-hidden).

CONFIGURATION (docs/agents/sea-vc/config.md):
  an option seems to have no effect, or a rule refuses the command line:
    add --show-config: the options given, from which --config file or the
    command line, `# overridden below`, and `# chosen:` lines (why a feature
    is off); nothing runs. =all: the defaults too. Status 1: a rule is
    broken, the errors are on stderr.
  to report a problem: rerun with --config-out=run.cfg (written also when the
    run fails or is killed) and send run.cfg with the input files. It holds
    paths and the command line; no environment (SEA_LOG).
  to replay: the record's `# replay:` line, sea-vc --config=./run.cfg p.mlir,
    from the same directory; check the sha256 of the inputs first. Options
    that write files are comments there: give them again with new names.

FOOT-GUNS:
  - Under --smt2 stdout is the query; the statistics go to stderr (unless
    jsonl, where the query is a record).
  - Pin keys and kinds, not line order or timings; new stat keys appear
    between releases.
  - --agent and --help print text whatever --format.

MORE: docs/reference/output-formats.md, docs/reference/logging.md,
docs/agents/sea-vc/output.md (the guide's full kind table and BRUNCH keys),
docs/agents/running.md ("Machine-readable output"); sea-vc --help-page=output.
)"},
    {"status", "every exit status and what to do with it",
     R"(INTENT: act on the exit status of a run. The code says what kind of
answer it is; `result:` and the named lines say which. Precedence: 5
over 0, 2, 3, 4 (not over 1); 7 over 0 and 3.

STATUS (code: condition -> meaning -> next step):
  0  unsat, or sat confirmed by replay
     -> a verdict: unsat holds under the printed assume.* lines
        (vc.goal-constant: true: decided before the solver); sat is a
        concrete failing run
     -> read result:; sat: --agent=replay; unsat: --agent=reach (vacuity)
  1  error: bad input or flags, unsupported op, replay impossible
     -> no verdict; stderr names the kind (vc.<kind>, unroll.<kind>, ...;
        floats: vc.fp-solver, vc.fp-logic, vc.fp-op-unsupported;
        --fp-math=uf, sea.uf: vc.uf-binder,
        vc.uf-arena, lemma.uf, vc.uf-name-clash, link.uf-defined)
     -> fix the input or flags; replay-impossible: a memory update
        without inplace (warning vc.update-not-inplace), or the
        replay reached the interpreter step limit
  2  sat, but the replay disagrees with the model (a value differs, no
     failure: vc.replay-no-failure; vc.ackermann-inconsistent,
     vc.uf-inconsistent)
     -> a bug in the VC or the interpreter, or a load of a clobbered
        earlier memory version
     -> reduce on the status (sea-reduce-test --agent) and report
  3  unknown: the solver gave up, --timeout, --mem-limit
     -> no verdict; not a tool failure
     -> raise the limit or find the cost: --agent=slow (a solve at its
        time or resource limit: warning vc.solve-timeout says what to try)
  4  sat whose replay breaks a premise: leaves an object (A-INB, --seam:
     seam.inb-violation), a narrowed read leaves it (--narrow-offsets),
     a premise assert fails (--symbolic-size=assert: premise.failed), a
     GEP promise breaks (--ack-stride), the original run hits a memory
     error (--replay-original)
     -> inconclusive for the property; the run is a memory-safety error
        of the program (or a premise the job assumed)
     -> the answer is that run: report it; rerun only after fixing the
        program or dropping the premise
  5  (--seam-check) a rewrite firing is invalid or premise-false;
     (--split-check) a split's cases are not exhaustive or a value not
     exact; (--narrow-check) a narrowed index is invalid
     -> do not trust the verdict
     -> report the firing, the split level or the index; an access
        out of its object: --check-inb
  6  (--replay-original) sat confirmed on the lowered program, not on
     the input program (vc.replay-original-mismatch)
     -> a pass changed the program, or the program depends on placement
     -> find the pass (docs/agents/sea-vc/lower.md) or reduce the case
        (sea-reduce-test --agent); report
  7  (--narrow-check) a narrowed read index not proven
     (vc.narrow-check-unproven)
     -> the narrowing is not discharged
     -> run without --narrow-offsets, or read narrow-check-* lines
  8  --max-nodes / --max-rss exceeded (budget: hit, result: unknown)
     -> the VC grew past the budget; never after the solver answered
     -> read the census (budget.op / .rule / .site): --agent=slow step 3
  9  (--unroll-check-cuts) unsat within the bound, but a cut is reachable
     (unroll-bound-reached: head=<id> ctx=[...], result: unknown)
     -> the bound was reached; not a bug
     -> raise those loops' bounds: --agent=unroll step 4
  10 (--summarize-loops) sat of the summarized program, no run of the
     original confirms it (summary-cex: unconfirmed, result: unknown)
     -> inconclusive; print: loop.<head>.* lines show the values the
        failed obligation read (state, next, exit.<j>)
     -> unroll those loops instead (--unroll) for a concrete run
     (--fp-math=uf) sat with the model's values, run B (the values the
     ops' declarations allow) does not fail the assert (uf-cex:
     unconfirmed; uf.value: lines)
     -> inconclusive: the ops are abstract; the property may hold
  16 (Yices) it ran out of memory without --mem-limit: it prints "Out of
     memory" and ends the process, no result: line; in a parts job the
     part has status=16, the job result: unknown and status 16
     -> no verdict; not a bug of the encoding
     -> --mem-limit=<GB> makes it 3 with the phase; --agent=slow
  Split (--split*): the verdict's status (0, 3); a part's status 1, 2,
  4, 5 or 6 stops the split with it.

FOOT-GUNS:
  - 0 is both unsat and a confirmed sat: read result:, not the code.
  - 4 is an answer about the program, not a flaky run: a retry does
    not change it.
  - 3, 8, 9 and 10 print result: unknown: no verdict either way.

MORE: docs/agents/sea-vc/status.md (every condition, --reach, split,
which codes are bugs); sea-vc --help-page=seam.
)"},
};

} // namespace seavc

#endif // SEA_TOOLS_SEA_VC_AGENTGUIDETEXT_H
