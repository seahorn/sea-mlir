# Sea-MLIR contributor rules

These rules apply to anyone who changes sea-mlir or reports its results,
person or agent.

## Conditional soundness

Verify under named assumptions; never drop one silently.

- An encoding may rely on an assumption, such as the pointer premises of
  SeaM (A-SEP: no cell accessed through two objects; A-NULL; A-NOWRAP), if
  the assumption is
  named, reported in the output, and discharged by a separate check, such
  as a bounds-checking job.
- Do not discharge an assumption by verifying again without it. If the
  discharging check is missing, build it.
- Report every assumption a verdict rests on: `assume.a-sep`,
  `assume.a-null`, `assume.a-nowrap` (the pointer premises of `--seam`;
  `seam=<n>` rewrites rest on each, and `drop-fresh-memhavoc=<n>`
  memhavocs the lowering dropped under A-SEP, also without `--seam` and
  with `--seam-premises=0`) and `seam.premises: assumed ...` next to
  `result: unsat`, any `seam.out-of-object:` line (the `unsat` holds only
  if those accesses do not execute), `assume.a-inb`
  (opt-in, off unless `--narrow-offsets` is given: reads narrowed under
  A-INB; `--ack-own` and the premise classes of `--ack-arm` are no
  premise for unsat, a completeness-only assumption shown by the
  `vc.ackermann-own-*` and `vc.ackermann-arm-*` counters), and also
  `assume.memset-bound`, `assume.symbolic-size-bound` (allocations of
  non-constant size fit the room placement gave them;
  `--symbolic-size=assert` checks it instead, and a `premise.failed:`
  line with exit status 4 is an inconclusive answer, not a property
  failure), `assume.addr0-is-null`
  (`vc`: placement makes null address 0; `uses=<n>`: a replay relied on
  it), `assume.ptr-meta-intact` (the fat-pointer metadata of a pointer
  loaded from memory is taken as the cell's own, although an integer
  store over a pointer leaves the old metadata; `--check-inb` lists it in
  `under=`, `--ptr-meta-addr=check` checks it for the bounds checks),
  `assume.ptr-int-copy-inb` (`--ptr-meta-addr=check`: pointer bytes that
  reach another pointer's cell other than whole come from pointers in
  their object or one past their end; the address check cannot tell them
  apart otherwise),
  `assume.unroll-bound` (`--unroll=k` left cuts: no execution runs a loop
  head more than k times per context, or its own bound, `at=`; an unsat may be vacuous, and holds
  within the bound only; `--unroll-check-cuts` discharges it by a
  separate query, `unroll-cuts: unreachable`, and a reachable cut is exit
  status 9, `unroll-bound-reached`: the bound was reached, not a bug;
  every job on an unrolled program prints it, `--check-inb` also in
  `under=`; with `--check-inb` or `--reach` the cut check asks about the
  executions the job considers, other jobs are refused,
  `unroll.cut-check-job`, Unroll.md "Composition with a job"),
  `assume.lemma-obligations` (the lemmas' ensures assumed at their
  applications without their obligations checked: `--reach`, or a
  lowered program with an obligation's asserts gone, an R_T; discharged
  by the program's own run, `sea-vc --lower`; `--split-asserts` lists it
  in `under=`; docs/design/Lemmas.md), `assume.pair-iteration` (a pair
  program of sea-summarize-loops assumes asserts of its iteration
  program, `program=<p> asserts=<n>`; discharged by `<p>`'s own run;
  the jobs list it in `under=`; docs/design/LoopWriteRules.md, 6),
  `assume.uf-axiom` (`--fp-math=uf` or `sea.uf` calls: the axioms whose instances the query
  has hold for the function; `uf.axiom: <A> ... check=none`, no check
  job discharges one yet; sea-run and the run with the real function
  report a false instance, `uf.axiom-violated`; the jobs list it in
  `under=`; docs/design/UninterpretedFunctions.md, 9.6),
  `seam.ptrint`, and any `seam.premises: off (fallback ...)` or
  `seam.premises: off (lowering: ...)`.
- Front-end annotations (`align`, and the `inbounds`, `nusw` and `nuw`
  flags of pointer arithmetic) are trusted premises. `--check-align` and
  `--check-ptr-index` are separate jobs that assert every such promise;
  run them when the result matters.

The principle is from Conway, Dams, Namjoshi and Barrett, *Pointer
Analysis, Conditional Soundness, and Proving the Absence of Errors*, SAS
2008.

## Unsupported input is an error

- Do not skip, approximate or work around an unsupported construct in
  silence. The tools stop with `Error: ... [kind]`. A harness or a pass
  that hides such an error turns an unknown into a wrong answer.
- Warnings (`Warning: ... [kind]`) name incomplete or approximate
  handling. Report them with the verdict.

## Counterexamples are runs

- A `sat` counts only when it replays: `replay: assert-failed` and
  `validate: ... mismatches=0`. sea-vc prints `result: sat` only then;
  `solver-answer: sat` is the solver's answer before the replay.
- An exit status other than 0 after a `sat` is not a
  counterexample. Some are bugs in sea-mlir (a disagreeing replay, an
  invalid rewrite, a lowering that changed the program), some an
  inconclusive answer (a replay that breaks a premise), and status 5
  can be either: [Exit status codes](sea-vc/status.md) gives every
  condition, and its "Which are bugs" section says which to reduce and
  report. Do not interpret the verdict of a bug.

## Proofs need controls

- Every proof comes with reach jobs (vacuity checks, expected `sat`) and
  mutants (expected `sat`). An `unsat` without them can be vacuous; a loop
  longer than the unroll bound once made a whole step trivially `unsat`
  ([HTTP/2 flow control](../tutorials/h2-flow-control.md#vacuity-in-practice)).
- A mutant must be run against the obligation that catches it, and a
  proof-mode mutant must check the invariants, not assume them
  ([transaction parsing](../tutorials/txn-parse.md#a-constant-the-proof-explained)).
- [Proof controls](../guide/proof-controls.md) describes vacuity twins,
  reach jobs, mutants and check classes, and how to judge their answers.

## Tests and oracles

- An oracle checks meaning against an independent reference: operation
  semantics against z3, the query against the interpreter, static
  placement against the abstract interpreter, widened memory against byte
  memory. Oracles are listed in `test/README.md` and marked `ORACLE` in
  their header.
- Do not weaken an oracle to make it pass. Changing what an oracle accepts
  (its reference, its expected verdicts, its tolerance) needs a
  maintainer's review. Fixing the code so that the oracle passes does not.
- Other tests are disposable. A test that blocks a change is recreated
  against the new code, disabled with a reason, or removed when its
  property no longer exists. The commit message names each such test.
- A test checks a property, not the whole output: match
  `status: assert-failed`, not the full report, and do not pin step
  counts, SSA names or message wording.
- A benchmark's expected verdict is an observation. One that disagrees
  with the harness author's expectation needs an explanation, not a silent
  record.

## Output and tool guides

- Tool output is line-oriented `key: value` text, and `--format=jsonl`
  gives the same as JSON. Parse those, not prose.
- A change to a tool's options or output updates its `--agent` guide in
  the same change. For sea-vc and sea-run that is the workflow topic that
  names the option or line (`tools/<tool>/AgentGuideText.h`, only when a
  workflow needs it) and the page of its `--help` category,
  `docs/agents/<tool>/<category>.md` (the full description).
- A guide cites pages as `docs/...` paths, relative to its `DOCS:` line
  (`include/sea/Support/AgentGuide.h`); `test/Tools/agent-docs.test`
  checks that each cited path exists.

## IR handles

A `ProgramOp`, `Operation *`, `mlir::Value` or `Block *` is valid only
while the IR it points into exists. Use after free in a pass or a driver is
a bug even when the tests pass.

- Most passes rewrite a program in place: a `ProgramOp` held across them
  stays valid. A pass that consumes its input program says so in
  `include/sea/Transforms/Passes.h`; today that is `sea-split-asserts`.
  Drivers do not run it: `makeSplitAssertsPart` makes one part at a time
  and leaves the input, which the driver erases after the last part; use
  no handle into it after that. Read what you need from the input (its
  counters, its sizes) before.
- A pass that collects a work list and then rewrites either erases nothing
  but the entry it rewrites, or checks each entry before use. Erase
  through an `IRRewriter` with an `ErasedOps` listener and call
  `checkLive` on each entry (`include/sea/Support/ExpensiveChecks.h`).
- The program sea-vc encodes does not change from the start of VC
  encoding until the last VC run: Expr terms, `ValueNames` and split
  targets hold its Values and Blocks. Passes may run after a split of the
  program and before encoding; none runs after encoding starts.
- Builds with `-DSEA_EXPENSIVE_CHECKS=ON` (the default for Debug) check
  the last two rules: the work-list entries, and a fingerprint of the
  module compared before each VC run and at the end.

## Review checklist

- Op handles held across a transformation: every `ProgramOp`,
  `Operation *`, `Value` and `Block *` that lives across a pass run, an
  erase or a split is still valid at each use, by the contract of the step
  between, not by the order the code happens to run in.

## Licensing

- sea-mlir is under Apache-2.0 WITH LLVM-exception. Every code and test
  file starts (tests: ends) with the two-line SPDX header, copyright
  `2026 The sea-mlir Authors` and license `Apache-2.0 WITH LLVM-exception`
  (`utils/spdx.py` has the exact form). `AUTHORS` names the authors.
- `just spdx-fix` adds the header to new files; `just spdx` (and the lit
  suite) checks it. Files that cannot carry a comment are listed in
  `REUSE.toml`.

## Publication hygiene

- Keep source and documentation free of personal paths and unpublished review or study references; run `python3 utils/privacy-check.py` before committing.
