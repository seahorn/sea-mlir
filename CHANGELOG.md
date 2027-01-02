# Changelog

## Unreleased

### Changes that affect parsers of the output

- `sea-vc --solver=arena` solves the rewritten query with z3 under the tactic
  `aig` by default, as `sea-qfbv` does, not `postblast`; `arena.config:`
  shows `tactic=aig`. Answers do not contradict the old ones; within a time
  limit, other queries can end as unknown than before. On 128 sea-vc queries
  run with `sea-qfbv`, 30 s each (one run), `aig` answers 105 and `postblast`
  97, all of them among the 105. `--z3-tactic=postblast` gives the former
  default.
- `sea-terms --rewrite=dag`, `sea-qfbv`, `sea-vc --solver=arena`, and under
  the dag policy `sea-rewrite-bench` and `sea-vc --x-arena-compare`: the
  rewritten query has no extension of an extension that is one extension:
  `zext(zext v)`, `sext(sext v)` and `sext(zext v)` become an extension of
  v (rule `bv.ext.ext`, certified by the class `slice`; docs/design/Arena.md,
  "Nested extensions").
- The same tools: an equation of an ite tree whose leaves are all numerals
  with a numeral that is none of them becomes false (rule
  `bv.eq.ite-distinct`, certified by the class `bool`; docs/design/Arena.md,
  "Ite trees without the numeral").
- `sea-terms --report-phases`: the line `rewrite.work:` ends with
  `over-budget=<n>`, the tries, candidates and groups a budget dropped.

## 0.15.1

A patch release (docs/Release.md, "Version numbers of the 0.x preview")
with the pins of 0.15.0: LLVM/MLIR `3ef8b8cd3ba3`, z3 5.5.0, Bitwuzla
0.11.1, Yices 2.8.0 and the bundle's SeaHorn. For users of 0.15.0: the
arena rewriter is faster; it flattens a chain of one operator at its top
and runs its group phases to a fixpoint; and under the z3 tactics `aig`,
`bitblast` and `postblast`, z3 gets only operators its bit-blaster has
circuits for. Fix: the Python reference checker of certificate logs accepts
valid certificates that it rejected. No sat or unsat answer changes; within
a time limit, other queries can end as unknown than before. No option is
removed. Known loss: chains of `and`, `or`, `bvand` or `bvor` with a repeated
term can lose sharing, so the rewritten query is larger than it needs to be,
and still equivalent. `--arena-defer=0` avoids it in `sea-terms` and
`sea-qfbv`; `sea-vc --solver=arena` has no such option
([issue #427](https://github.com/seahorn/sea-mlir/issues/427)). Some output
formats change; the entries under "Changes that affect parsers of the
output" list them.

### Changes that affect parsers of the output

- `sea-terms --rewrite=dag` and `sea-qfbv`: the rewritten query can differ
  from v0.15.0 in the order in which nested sums, products and Boolean
  chains are opened: a private chain of one associative and commutative
  operator is now flattened by its top in one step, not level by level, unless
  its terms repeat elsewhere or it is over a shared node of the operator. The
  output is equivalent as before, and certified the same way; long chains
  take much less time (the SMT-LIB query `float/sin.c.125`: 12 G instructions
  instead of 215 G, with the other changes since v0.15.0). The hidden
  switch `--arena-defer=0` (also in `sea-qfbv` and `sea-rewrite-bench`;
  `sea-vc --x-arena-defer=0` with `--x-arena-compare`), with
  `--arena-no-group-fixpoint` also given, gives the steps of v0.15.0
  (docs/design/Arena.md, "Deferral of AC chains").
- `sea-terms --rewrite=dag` and `sea-qfbv`: the phases that extract common
  parts of sums now run until they find none before the Boolean structure
  above is normalized again, not one phase at a time. The rewritten query can
  differ in the common parts it has. The hidden switch
  `--arena-no-group-fixpoint` (also in `sea-qfbv` and `sea-rewrite-bench`;
  `sea-vc --x-arena-no-group-fixpoint` with `--x-arena-compare`) gives the
  order of v0.15.0 (docs/design/Arena.md, "Group phases to a fixpoint").
- `sea-terms --solve=z3`, `sea-qfbv --mode=z3` and `sea-vc --solver=arena`:
  the tactics `aig`, `bitblast` and `postblast` give z3 the query by the
  operators its bit-blaster has circuits for (`bvule` for `bvult`, `bvadd`
  for `bvsub`, ...), a division or remainder as z3's internal `bvudiv_i`,
  ... with the zero divisor as an `ite`. They no longer start with z3's
  `simplify` when the query has a division or remainder, and
  `solve.z3-tactic` shows the tactic without it. Answers do not contradict
  the old ones; of 120 measured queries (one run), 73 instead of 65 are
  answered in 10 s under `aig` and 68 instead of 65 under `postblast`, a few
  are lost, and some sea-vc queries with a division take longer.
  `solve.rlimit-count` changes. The form with `simplify` first is a tactic
  expression: `--z3-tactic='(then simplify bit-blast aig sat)'` for `aig`,
  `'(then simplify bit-blast sat)'` for `bitblast`; for `postblast` see
  docs/design/QfbvDriver.md, "The z3 tactic". A z3 that does not take the
  internal operators is the error `terms.z3-divrem` / `vc.z3-divrem`.

### Changes

- The arena rewriter is faster: it costs steps, orders its queue and decides
  differences of sums with less work, and a changed term key wakes only the
  rules that read it. These changes leave the output and the certificates as
  they were; the two changes of the order of steps are listed above.
- Fix: the Python reference checker of certificate logs
  (`sea-arena-check`) accepts valid steps that it rejected: an `ac` step
  whose witness lists one term that is itself a node of the operator; an
  `ac` step of `and` or `or` that needs x and not x where x is a node that
  the flattening opened; and `cmp.slice` and `cmp.range` steps over a view
  that the log had proved constant. The Lean checker has the complement law
  for terms only; a step that needs an opened node goes to its fallback.

## 0.15.0

A minor release with the pins of 0.14.0 (docs/Release.md, "Version numbers
of the 0.x preview"). Breaking: `sea-vc` refuses an option given without the
option that makes it act, which it ignored before; drop the option or add
the other one, also in profiles. New: `--show-config` prints the options
given and where each comes from, `--config-out=<file>` writes a record from
which `--config` replays the run (docs/agents/sea-vc/config.md), a command
line that breaks several rules gets an error for each, and an option of a
solver that does not run gets a warning. The pass
`sea-drop-fresh-memhavoc` is no longer quadratic on a program with many
memhavocs and no loops. Fixes: a run that is repeated without a
premise no longer counts the unproven checks of the abandoned run, and
`--mem-limit` keeps a z3 memory limit given in another spelling. Some output
formats change; the entries under "Changes that affect parsers of the
output" list them.

### Changes that affect parsers of the output

- `sea-vc`: with `--seam-words`, `vc.ackermann-stride: off-seam-words`
  replaces the six `vc.ackermann-stride-*` counters of `--ack-stride` (on by
  default), `vc.ackermann-model` has no `stride-broken=`, and `--eq-audit`
  does not print `eq-audit.ack-stride-dropped`. The rule needs the addresses
  of the reads, which that boundary does not record: it did not run, and its
  counters were all 0, also `-not-eligible`. The query and the answer are the
  same.
- `sea-vc`: with `--smt2` and `--terms`, a run that `--mem-limit` or z3's
  memory limit ends prints `result: unknown`, `BRUNCH_STAT result`,
  `mem-limit: hit` and the `mem-limit-*` lines on stderr, as its statistics.
  They were on stdout, in the text of the query. jsonl records, exit statuses
  and other runs are as before (`--vcgen-only`: on stdout).
- `sea-vc --format=jsonl` refuses `-` (stdout) as the file of `--place-out`,
  `--unroll-loops-out`, `--seam-trail`, `--ack-dump-pairs`,
  `--ack-relax-smt2` and `--log-file`, with exit status 1: the file's lines
  went between the records or into one. With `SEA_LOG_FILE=-`, and in
  `sea-run`, it is the warning `log.file` and the events go to stderr. The
  text format still writes them to stdout. `--smt2` and
  `--terms` print the query as a record, as before.
- `sea-vc`: the note of `seam.premises: off (fallback: ...)` names every
  retry before the run, in order, separated by `; `, not only the last
  (`(fallback: an access leaves its object; sat under A-PTRINT)`). A run
  after one retry prints what it did before.
- `sea-vc`: after a retry, the `seam-check*`, `narrow-check*` and `eq-audit*`
  lines are those of the run that answers. The `seam-check*` and
  `narrow-check*` lines of a retried run are printed only when it has an
  invalid check, between `check-retried-run: begin (<reason>)` and
  `check-retried-run: end`.
- `sea-vc`: a command line that breaks several rules between options (or
  gives options values they do not take) gets an error for each (with
  `--format=jsonl`, a record), no longer for the first one only. The exit
  status is 1 and the wording is the same, as before. The rules are checked
  before the input is read, so their errors come in a new order and before
  an error about the input, a `--unroll-bounds` file or a `--z3-param` that
  z3 rejects, and no pass has run or printed. In particular:
  - the rules of `--x-arena-*`, `--reach-only`, `--abstract-in` and
    `--vc-canonical-sums` with `--vc-defs` were checked during the run: a
    run that ended before (`--vcgen-only`, `--max-nodes`) is now refused, and
    so are `--check-inb` and `--split-asserts` with `--abstract-in`, which
    they dropped, and with bad `--x-arena-*` options when no part is left to
    solve;
  - `tool.version` is printed before the errors about `--z3-param`,
    `--yices-param`, `--yices-config` and `--z3-aig-max-memory`; `--agent`
    and `--help-page` answer whatever these options say;
  - the last value of an option counts: `--smt2 --smt2=false` is not refused
    with `--check-inb` and `--split-asserts`, nor `--check-align
    --check-align=false` or `--range-fold=check --range-fold=off` with
    `--unroll-check-cuts`.
- `sea-vc`: `--ack-own` with `--seam-words` prints `vc.ack-own:
  off-seam-words`, as `--ack-arm` does (see the fix below), and no
  `vc.ackermann-own-*`, `vc.ack-own-indices`, `vc.ack-own-boundary-indices`,
  `own-broken=` or `own-excused=`. It printed `on`, or `off-no-premises`
  without the premises.
- `sea-vc`: `--check-inb` with `--terms` or `--split-candidates` is an error
  that names the option, with exit status 1. No part gives an answer under
  them, and a job with a part to solve ended with `result: unknown` and exit
  status 3 without a reason. `--check-inb --vcgen-only --split-candidates`,
  which wrote the parts and ended with exit status 0, is refused too.
- `sea-vc`: `--split-asserts` with `--terms` or `--split-candidates` is an
  error in the same way. A job with a part to solve ended with
  `result: unknown` and exit status 3 without a reason; one with none gave
  its verdict. `--split-asserts --vcgen-only --split-candidates`, which
  wrote the parts and ended with exit status 0, is refused too.
- `sea-vc`: `--arena-log` and `--x-arena-log` with `--split-asserts` or
  `--check-inb`, and `--rewrite-log` with `--split-asserts`, are errors: run
  it on one part. The parts run in the job's directory and each wrote the
  same files: a relative prefix left no log (or one in a kept directory), an
  absolute one the log of a single part, and nothing said so.
- `sea-vc`: `--check-inb` and `--split-asserts` refuse an output file named
  `0` or `false` (`--seam-trail=0`), as any other: these are names of files
  in a run without a job. Only an empty name (`--seam-trail=`) is no file.
- `sea-vc`: a negative `--mem-trace-interval` and `--mem-watch-step=0` are
  errors also when no memory log or budget is on.
- `sea-vc`: an option given without the option that makes it act is an error
  (`--<x> needs --<y>`), with exit status 1; it was ignored without a word.
  At a value that asks for nothing (`0`, empty, the default of a flag) it is
  accepted as before. A profile that sets such an option must set the other
  one too.
  Newly refused:
  - `--check-align`, `--check-ptr-index`, `--lower-opt=false`,
    `--widen-memory` without `--lower` (a check job answered for the
    program's own asserts);
    `--widen-memory-per-class=false`, `--widen-memory-report` without
    `--widen-memory`; `--check-ptr-index-assume-asserts` without
    `--check-ptr-index`;
  - `--split-asserts-dir`, `--split-asserts-log`, `--split-asserts-max-time`
    without `--split-asserts`; `--link-override-uf` without `--link`;
  - `--seam-box-set`, `--seam-stride` without `--seam`;
    `--seam-wide-ite-open` without `--seam-wide`;
    `--seam-leaf-split-partial` with `--seam-leaf-split=false`;
  - `--seam-check-timeout`, `--seam-check-rlimit` without `--seam-check`
    (under `--check-inb` the second made z3 the solver of the parts: give
    `--solver=z3`); `--words-check-timeout`, `--words-check-rlimit` without
    `--words-check`;
    `--eq-audit-timeout`, `--eq-audit-rlimit`, `--eq-audit-shapes` without
    `--eq-audit`; `--narrow-check-rlimit` without `--narrow-check`, or
    `--narrow-offsets` with `--seam-check`; `--split-check-rlimit` with
    `--split-check=false`;
  - `--ack-dump-pairs` with `--ackermannize=off`, and with
    `--solver=bitwuzla` unless `--ackermannize=on` (no file was written);
    `--ack-decider-leaves`, `--ack-decider-leaf-pairs` with
    `--ack-decider=false`; `--rewrite-log-arrays` without `--rewrite-log`;
  - `--lambda-simplify=z3`, `--lambda-simplify-every`,
    `--lambda-check-scopes`, `--lambda-final-simplify` without
    `--mem=lambda`, and `--lambda-simplify-every` with
    `--lambda-simplify=none`;
  - `--smt2-dialect` without `--smt2`, `--split-smt2` or `--ack-relax-smt2`;
    `--terms-arrays` without `--terms`;
  - `--print-limit`, `--print-locs` with `--print=off`;
    `--uf-instances-warn`, `--uf-instance-size-warn` with
    `--uf-instantiate=none`;
  - `--max-symbolic-size` with `--symbolic-size=refuse`;
  - `--unroll-check-cuts` with `--terms`, which printed the query and
    checked no cut;
  - of the options for tests and measurements: `--mem-limit-plant-llvm`,
    `--mem-limit-plant-fault`,
    `--mem-limit-plant-fault-left`, `--mem-limit-plant-yices`,
    `--mem-limit-plant-crash`, `--x-mem-limit-plant-replay`,
    `--seam-plant-bug`, `--seam-rule-limit`, `--ack-relax-test-expire`,
    `--x-arena-ties` (needs `--x-arena-policy=dag`), `--x-cut-query-arg`,
    `--x-cut-query-from-round`, `--x-fold-top-eqs-no-base-skip`,
    `--x-model-trail-plant-skip`, `--x-split-plant`, and `--x-reach-plant`,
    also with a value it does not know.

### Changes

- `utils/fuzz-seam.py`: a run of `sea-vc` or `sea-run` that ends with an exit
  status it does not document, or that a signal ends, fails the program. Two
  cases passed: the byte form of `--accesses=addr-forms`, and the `sea-run`
  check of a counterexample.
- `utils/cover-diff.py`, `query-diff.py`, `encoding-diff.py` and
  `fuzz-seam.py`: a run that reaches its time limit ends with its child
  processes (`--split-asserts`, `--check-inb`), as in `output-diff.py`. The
  children were left running.
- New: `sea-vc` warns once about an option of a solver that does not run
  (`vc.solver-option-ignored`): `--z3-tactic`, `--z3-param` and
  `--z3-aig-max-memory` with `--solver=yices` or `bitwuzla`, `--yices-param`,
  `--yices-config` and `--yices-logic` with another solver than Yices. They
  were ignored without a word. No warning for z3's global parameters when a
  check runs z3 beside the solver (`--split-check`, `--words-check`,
  `--eq-audit`). `--check-inb` warns about the Yices options too
  (`check-inb.yices-option-ignored`). The verdict and the exit status are as
  before.
- `sea-vc --config-out=<file>` takes an empty file that is there, such as the
  one `mktemp` makes.
- Fix: `sea-vc --mem-limit` keeps a z3 memory limit given in another spelling
  that z3 takes (`--z3-param=memory-max-size=<MB>`); it replaced the value by
  its own. z3 reads `-` as `_` in a parameter name, any case, and a leading
  `:`; `sea-vc` compares the names in the same way everywhere.
- `sea-vc`'s exit status 16 is documented: Yices ran out of memory without
  `--mem-limit` and ended the process (docs/agents/sea-vc/status.md).
- Fix: the tests pass in a build without Yices (`-DSEA_ENABLE_YICES=OFF`):
  one ran `--solver=yices`, one had Yices's bound on the undecided miters.
- `sea-vc` reads response files (`@file`) once, before it looks for
  `--config`: a `--config` in one is now read, and was ignored without a word
  before. A `--config <file>` with a blank inside a config file, also ignored
  before, is an error (write `@<file>`).
- New: `sea-vc --show-config` prints the options given, where each comes from
  (the command line or a `--config` file), which are overridden, and what
  they decide, then exits; `=all` adds the defaults. When the options break a
  rule it prints them before the errors.
- New: `sea-vc --config-out=<file>` writes the record of a run: its options as
  a file that `--config` reads, and as comments the replay command, the
  versions, the hashes of the inputs and what the run chose. Options that
  write files are comments, so that a replay keeps the results of the run
  (docs/agents/sea-vc/config.md).
- Fix: `sea-vc --check-inb` and `--split-asserts` refuse an option value with
  a newline or `<CFGDIR>` (`vc.config-value`). The parts read another value,
  or other options, from their `parts.cfg`.
- Fix: `sea-vc --unroll-check-cuts --seam-trail=<f> --seam-trail-text`
  answers the cuts. The cut query's run got the second option without the
  first and was refused (`unroll-cuts: error`, `result: unknown`).
- Fix: `sea-vc --unroll-check-cuts --x-arena-compare --x-arena-log=<p>`
  leaves the log of the program's query. The cut query's run wrote the same
  files after it.
- Fix: `sea-vc --ack-own` with `--seam-words` no longer reports `vc.ack-own:
  on`. The words boundary records no read addresses, so the rule dropped no
  pair; no query and no verdict changes.
- Fix: `sea-vc` no longer counts the unproven checks of a run it retries. With
  `--ptr-companion=assume` and `--narrow-check`, a confirmed counterexample
  ended in `result: unknown` and exit status 7 when a narrowed index of the
  first run was not proven, although the run with the exact companion, which
  answers, had proved all of its own; an index both runs left open was counted
  twice. The same for the premise-false firings and unproved fill expansions of
  `--seam-check` (exit status 5). An invalid check still counts, whichever run
  found it. No `sat` or `unsat` was wrong.
- Fix: `sea-vc` ends with exit status 1 when `--narrow-check` or
  `--seam-check` cannot make its solver (such as a `--yices-param` that Yices
  rejects). With `--vcgen-only` (`--narrow-check`) or `--terms`, it printed the
  error, checked nothing more and ended with 0.
- Fix: `sea-vc` makes the retries that follow a
  `--seam-out-of-object=fallback` run. With `--ptr-companion=assume`, a
  `sat` of the run without the premises ended in `result: unknown` and
  exit status 253 (also as a part of a split) instead of running again
  with the exact companion; with `--reach`, a model that breaks a GEP
  promise ended the job with 254 instead of running again without the
  stride rule. No verdict was wrong. The runs of `sea-vc` and their
  retries are now one table (`tools/sea-vc/RunMode.h`), and a retry can
  no longer end as an exit status.
- Fix: `sea-vc --seam --seam-arm=0` no longer changes which pairs
  `--ack-arm` drops, or which reads `--ack-cells-plan` counts as unknown
  (`vc.cells-plan-reads-inb-gap`), for a read whose address has an ARM
  provenance that no A-INB condition names. With the rule off, the lowering
  dropped such a pair as `cross-base` or `size0` although
  docs/design/Ackermann.md ("ARM separation") says it keeps it. An `unsat`
  was not affected (a dropped constraint only adds models).
- Fix: `sea-vc --reach --unroll-check-cuts` no longer answers the cuts for
  a run it abandons because the model breaks a GEP promise
  (`vc.ack-stride-reach-retry`). It printed `unroll-cuts: error`, and
  `unroll-bound-reached:` lines when that run had reached a cut, and wrote
  the loops file (`--unroll-loops-out`) before running again without the
  stride rule. Now only the last run answers. The exit status was that of
  the last run already.
- `utils/output-diff.py`, `utils/fuzz-vc.py` and `utils/bench.py` report an
  exit status that the tool does not document as a failure (`sea-vc`;
  `sea-run` in the first two). output-diff did not name one that both
  builds share (now a job `UNDOCUMENTED`, and `undocumented=` on the
  `total:` line), nor a crash by the same signal on both sides (now a job
  `SIGNAL` that names it, and `signal=`). bench.py has the verdict
  `undocumented-status`, which fails the gate on every tier and which
  `establish` does not record.
- `utils/output-diff.py` runs sea-vc with `--mlir-disable-threading` by
  default (`--vc-common`): on a module of several programs a build differed
  from itself in the order of log lines and diagnostics. Order differences
  of the parallel lowering are not checked.
- `utils/output-diff.py` masks the times that the jsonl part records of
  `--check-inb` and `--split-asserts` write as strings; two builds with the
  same output differed in them.
- Fix: a timeout of `utils/output-diff.py` ends the child processes of the
  run too. It killed only `sea-vc`, and the parts of `--split-asserts`,
  `--check-inb` and `--unroll-check-cuts` ran on until they were done. The
  same for a run that crashes and leaves its parts.
- `sea-drop-fresh-memhavoc` (in `sea-vc --lower` of an abstract program) is
  no longer quadratic in the number of memhavocs times the size of the
  program, in time, nor in the number of blocks, in memory: 27,000 memhavocs
  of 10,000 objects took 30 s, and 4 minutes and 3 GB with a branch per
  object, now well under a second. It drops the same memhavocs, with the same
  `assume.a-sep` and `assume.memhavoc-null-noop` counts and warnings. A
  memhavoc in a program with a loop, or of a memory with two roots or with
  an earlier version used after an update, still costs a walk of the program;
  the new pass statistic `walks` (`--mlir-pass-statistics`) counts them.
- `utils/bench.py establish` writes no provenance on a job whose run it does
  not record (an unsat of a `premise-class: B` job, an undocumented exit
  status).

## 0.14.0

A minor release with the pins of 0.13.1 (docs/Release.md, "Version numbers
of the 0.x preview"). The public API is new and some interfaces change.
New: the fuzz guidance library, a developer package of five headers in
`include/sea/Interp` (`FuzzMap.h`, `FuzzInputs.h`, `FuzzTrace.h`,
`FuzzGuidance.h` and `FuzzExecutor.h`) with which an external executor
runs the trials of `sea-run --fuzz`; docs/guide/fuzz-executors.md is the
guide and `test/DevPackage/Inputs/fuzz-ext` the example executor. The
interfaces have no stability promise: pin a commit. An executor can hide
a finding but cannot make one, because the library replays every finding
in the interpreter. Breaking: the `sea::FuzzServer` constructor is
private and `FuzzServer::create(program, options, error)` makes one.
Output changes: a `--fuzz-sync` file skipped for a value that does not
fit its site no longer adds the coverage of its partial run, the block
ids of a program with `sea.loop` change, and the report of
`sea::fuzzWith` has a `fuzz.executor` line (`sea-run` does not print
it). Fixes: `sea-run --fuzz` no longer crashes on an address load in a
blocked condition, and a pointer field of a struct shows as `?`.
`utils/output-diff.py` now runs per program. Some output formats change;
the entries under "Changes that affect parsers of the output" list them.

### Changes that affect parsers of the output

Each item is described in full in its entry below.

- The fuzzer's block ids of a program with `sea.loop` change: the blocks
  of `sea.loop` bodies get ids of their own, in the order of
  `sea-stamp-block-ids`, so the blocks after a loop are renumbered and
  `blocks-total` counts the loop blocks. This changes `fuzz.coverage:`
  (`blocks=`, `blocks-total=`, `edges=`), the `totals:`, `block:`,
  `edge:` and `path:` lines of `--fuzz-coverage-out`, and the `new`
  lists and `blocks_total` of `--fuzz-serve`. Programs without `sea.loop`
  keep their ids and output.
- A new line, `fuzz.executor: name=<name> replays=<n> ledger=replays
  executor-counts=<fields>`, right after `fuzz.trials` in the report of
  `sea::fuzzWith` (a driver with its own executor that prints with
  `sea::printFuzzReport`). `sea-run` does not print it.

### Changes

- Developer package: `include/sea/Interp/FuzzMap.h`, the program map of
  the fuzz guidance library (docs/design/FuzzGuidance.md, step 1 of its
  refactor plan).
  `sea::FuzzMap::of(program, error)` lists a program's CFG blocks, the
  edges between them (id 0: the entry), its gates (`blockingOpsOf`), its
  comparisons and their roles, and its input sites with their static and
  dynamic contexts; the fuzzer and `--fuzz-serve` take their ids from it.
  A failing postcondition (`fuzz-map.postcondition`) is a bug of the map.
  `sea::FuzzServer` is made by `FuzzServer::create(program, options,
  error)`, which fails only when the map's postcondition fails; its
  constructor is private. Output does not change.
- Developer package: `include/sea/Interp/FuzzInputs.h`, the inputs of the
  fuzz guidance library (docs/design/FuzzGuidance.md, step 2 of its
  refactor plan). `sea::FuzzInputs` is where an executor reads a trial's
  input values: `value(site, ctx, width)`, `cell(site, ctx, object, addr,
  cellWidth)` and `fnValue(fn, args, width)`. A key has one value per
  trial; a key without one gets a fresh value from the strategy at its
  first read. Only the library creates one. The fuzzer and
  `--fuzz-serve` read their inputs through it, the interpreter through a
  library-internal `NondetSource` wrapper that keeps the origins of the
  values and moves the value of a bounded math op into its bound. Output does not change.
- Developer package: `include/sea/Interp/FuzzTrace.h` and
  `include/sea/Interp/FuzzGuidance.h`, the trace and the guidance of the
  fuzz guidance library (docs/design/FuzzGuidance.md, step 3 of its
  refactor plan). `sea::FuzzTrace` is a flat per-trial buffer that an
  executor writes through inline recorders (`enter(edge)`,
  `passAssume(gate)`, `compare(cmp, bucket)`, `distance(cmp, flip)`);
  `sea::FuzzGuidance` reads it after each trial (`absorb`), keeps the
  coverage, the keep rule and the MCMC cost, and fills the report. A
  trace is made for one program map (`FuzzTrace(map, cmps)`) and its
  buffers are private; `absorb` checks its shape first and refuses a
  broken one (`fuzz.trace-invalid: <what>`), which stops the run. The
  interpreter records into a trace when `RunOptions::fuzzTrace` is set;
  the hooks `onBlock`, `onAssume` and `onCmp` stay. `FuzzReport` gains
  `coveredEdges`, `coveredAssumes` and `pathHashes`. Output does not
  change, except that a `--fuzz-sync` file skipped for a value that does
  not fit its site no longer adds the coverage of its partial run.
- Developer package: `include/sea/Interp/FuzzExecutor.h`, the executor
  interface and the entry point of the fuzz guidance library
  (docs/design/FuzzGuidance.md, step 4 of its refactor plan). An
  executor (`sea::FuzzExecutor`) refuses what it does not implement in
  `prepare(program, map, semantics)` and runs one trial in `run(inputs,
  trace)`. `sea::fuzzWith(program, executor, seeds, options)` runs the
  strategies of `sea-run --fuzz` on it and replays in the interpreter
  every trial with a first hit, every kept trial and the first failing
  or erring trial at each op, on exactly the values the executor read; a
  difference in the keys and values read, the end or the trace stops the
  run with `fuzz.executor-mismatch` (the input written to
  `mismatch-<trial>.txt` in `--fuzz-out`), and an `error` end without
  its op stops it with `fuzz.trace-invalid`. A wrong executor can hide a
  finding (a failing trial it reports otherwise and that has no first
  hit is not replayed) but cannot make one. It refuses seaimp ops, deferred
  memory errors and reach targets (`fuzz.executor-refused`). Its report
  has a `fuzz.executor` line, and its ledger counts the replays only.
  `sea::printFuzzReport` prints the `fuzz.*` lines of a report, as
  sea-run does; `sea::fuzz` runs the interpreter through a
  library-private path, without replays. sea-run's output does not
  change.
- Developer package: an example of an external fuzz executor,
  `test/DevPackage/Inputs/fuzz-ext` (docs/design/FuzzGuidance.md, step 5
  of its refactor plan): `sea-fuzz-ext`, a driver of `fuzzWith` built
  against the package, whose executor compiles a fragment of sea (integer
  code in CFG blocks with `sea.nondet` outside loops (sites with a dynamic
  context are refused), `sea.assume`, `sea.assert`) into a register
  machine and refuses everything else in `prepare`.
  `just dev-package-check` builds it against the build tree and an install, and
  runs it: a failing assert that the replay confirms, the statuses and
  coverage of `sea-run` on the same seed, and the refusal of a memory
  site. A new guide page, docs/guide/fuzz-executors.md, describes the
  interface: the headers, how to write an executor, the step rule, the
  refusals, the replays and what a wrong executor can and cannot do, the
  errors and the `fuzz.executor` line; docs/guide/extending.md and
  docs/reference/fuzzing.md point to it.

### Fixes

- `sea-run --fuzz` failed (an assertion; undefined behaviour in builds
  without assertions) while it printed the `cond=`
  field of `fuzz.blocked` and `fuzz.gate-closed` when the condition read
  an address or a pointer from a `sea.mem.nondet` (a load of
  `!sea.addr` or `!sea.ptr`): the condition writer took the load's width
  as an integer's. A load of an address now shows as
  `(load:<w> s<N>@<addr>)`, `w` the address's width, as an integer load;
  a load of a pointer stops the walk with `?` (a pointer is not a bit pattern
  of its cells; docs/reference/fuzzing.md, "For agents"). For the same
  reason a pointer field of a struct (`struct.extract` of a `!sea.ptr`)
  now stops the walk with `?`: it showed as `(struct.extract s<N> <i>)`
  and listed site N in `sites=`, though the pointer leaves of a
  `sea.struct.nondet` are null, not its bits. No other output changes.

- The fuzzer numbered only the blocks of the program body: every block
  inside a `sea.loop` got id 0. `blocks=` could exceed `blocks-total=`,
  `--fuzz-coverage-out` listed `block: 0` and `edge: 0 0` once per loop
  block, the path hash did not tell loop paths apart, and `--fuzz-serve`
  reported loop blocks as block 0. The fuzzer, `--fuzz-serve` and
  `--fuzz-reachable` now share one numbering (`sea::cfgBlocks`, the
  order of `sea-stamp-block-ids`): the program body and every `sea.loop`
  body, nested ones included, a block followed by the body blocks of the
  loop that ends it. Box bodies and the `inv` / `post` regions get no id;
  a run never enters them as blocks. `--fuzz-reachable` still takes the
  blocks of the program body only (the targets of
  `--reach-targets=blocks`); a file naming a block inside a `sea.loop` is
  refused as before.
- `utils/output-diff.py` compared nothing on a module of several
  programs: both builds refused it ("several programs; pick one with
  --program") and the job counted as identical, about half of `test/VC`
  and `test/Interp`. Such an input now runs every entry once per program
  with `--program=<name>`, job `<input>@<name>`; the programs are the
  top-level `sea.program` ops as each build's `sea-opt` prints the module
  (`sea-opt` must be in both bin dirs; builds listing different programs
  are an error of the input). A job both sides refuse with "pick one" is
  an error. A new `programs:` line counts the inputs with several
  programs. When either build's listing fails with a reason (a quoted
  program name), the input gives `programs: <input> error why=<reason>` and
  does not run; the status is `incomplete`.
- `utils/output-diff.py` masks the source paths of crash backtrace frames
  (the build and source dirs of each side, and a compile dir before
  `/../`, which ccache may take from another checkout): the same crash in
  two checkouts compares identical. Lines and columns are kept.

## 0.13.1

A patch release (docs/Release.md, "Version numbers of the 0.x preview")
with the pins of 0.13.0: LLVM/MLIR `3ef8b8cd3ba3`, z3 5.5.0, Bitwuzla
0.11.1, Yices 2.8.0 and the bundle's SeaHorn. New for users of 0.13.0:
procedures in seaimp (stages 0 and 1: `seaimp.proc`, `seaimp.call` and
`seaimp.return`, leaf procedures only, inlined by `sea-vc` and `sea-run`),
and `sea-run` runs seaimp modules. Fixes: `sea-vc --split=@<file>:<line>`
failed as ambiguous on a branch with a dead true edge (a regression of
0.13.0), `sea-vc` refuses an assert with a forged `sea.lemma_engine` or
`sea.lemma_z3_params`, the loops file has `reached_uf_model`,
`summary-cex: unconfirmed` is printed for a sat that run B does not
confirm, and `sea-split-asserts` and `sea-wrap-flags` no longer give the
ops they build the names of the branch or the flagged op. Verdicts are
unchanged. Some output formats change; the entries under "Changes that
affect parsers of the output" list them.

### Changes that affect parsers of the output

Each item is described in full in its entry below.

- sea-vc refuses an input `sea.assert` with `sea.lemma_engine` or
  `sea.lemma_z3_params` but no `sea.lemma` (error
  `lemma.obligation-forged`, status 1), where it ignored the attribute in
  one query and used it for the assert's part under `--split-asserts`.
- The negations `sea-split-asserts` builds and the overflow tests of
  `sea-wrap-flags` (in `sea-vc --range-fold=check`) no longer carry the
  name of the branch or the flagged op: printed programs
  (`sea-opt --mlir-print-debuginfo`, `sea-vc --print-lowered`, the parts
  of `--split-asserts`) show them without that name. Their names in VC
  dumps (`sea/VC/Names.h`: as printed) are numbered, and another value of
  that name may lose a `_<n>` suffix.
- The loops file (`--unroll-loops-out`, after `--unroll-check-cuts`) gets
  the per-loop key `reached_uf_model` on a loop with a cut reached only
  with the model's table of an uninterpreted function (version unchanged:
  a key only added; `--unroll-bounds` ignores it).
- `summary-cex: unconfirmed loops=<n>` is also printed when run B does not
  confirm the summarized program's sat (`uf-cex: unconfirmed`, reason
  `uf-unconfirmed`), and, like the existing line of a settled sat, ends
  with ` uf=model` (jsonl field `uf`) when
  the sat depends on the model's table of an uninterpreted function.
- `sea-run` runs a module with seaimp ops instead of refusing it: the
  error `run.seaimp` is gone, and such a module gives a run report.
- New diagnostic kinds: the verifier's `proc.*` refusals of procedures
  (`proc.memory-arg`, `proc.signature`, `proc.body`, `proc.memory-var`,
  `proc.memory`, `proc.alloc`, `proc.halt`, `proc.unreachable`,
  `proc.cover`, `proc.loop`, `proc.weak-print`, `proc.block-ids`,
  `proc.site-context`,
  `proc.nested-call`, `proc.op`, `proc.return-types`, `proc.call-place`,
  `proc.undefined`, `proc.callee`, `proc.call-types`), `proc.func-addr`
  and `lower.proc-call`. `input.top-level-op` and
  `split-lemmas.top-level-op` admit `seaimp.proc`.

### Changes

- `sea-run` runs seaimp through its elaboration: `sea-lower-seaimp` on
  every program, then the run of the lowered program (no lcssa or
  unrolling; loops run with the contexts sea-unroll would give). A
  counterexample of `sea-vc --lower` on a seaimp program replays in
  `sea-run --input-file` as it does for sea programs
  (docs/design/Procedures.md, section 4).
- Procedures in seaimp (docs/design/Procedures.md, stage 1): `seaimp.proc`
  (a named CFG with integer, float and pointer arguments and results),
  `seaimp.call` (from a program block) and `seaimp.return`. Leaf
  procedures only; memory, allocations, `sea.halt` / `sea.unreachable` /
  `sea.cover`, `sea.loop`, weak prints, block ids and sites with a
  context in a procedure are
  refused, each with its own `proc.*` kind. `sea-inline-procs` inlines
  every call (each procedure's variables lowered first, its sites fresh
  program sites numbered after the program's largest, copied ops located
  `callsite(<procedure op> at <call>)`) and drops the procedures; sea-vc
  and sea-run run it right after parsing and `--link`, so a failing
  assert in a procedure reports `assert-at: <position> inlined-at=<call>`
  and a sea-vc counterexample runs in sea-run. `sea-opt --sea-vc-lower`
  and `--sea-lower-seaimp` refuse a call left (`lower.proc-call`).

### Fixes

- `sea-vc` ignored `sea.lemma_engine` / `sea.lemma_z3_params` on an input
  assert without `sea.lemma` in one query, while `--split-asserts` gave
  that assert's part the attribute's solver or parameters. Only the
  lowering of lemmas sets them, next to `sea.lemma` on an obligation's
  asserts; sea-vc now refuses such an assert with
  `lemma.obligation-forged`, as it refuses a `sea.lemma` mark no lowering
  made (docs/design/Lemmas.md, "Lowering").
- `sea-split-asserts` (`sea-vc --split-asserts`) and `sea-wrap-flags`
  gave ops they build the location of the branch or the flagged op with
  its names: the negation of a branch condition, and the overflow test
  of an `nsw` / `nuw` op (the overflow bit, its negation, the shift back
  of a `shl`), each computing another value than the name's. A weak print
  of the name could show one of them, or dangle where the op's own value
  was left (seen: `shl nsw`, after cse kept the test's shift, printed
  `<dangling: y>` for the i1 test of the same name). They now get the
  location without names, as `sea-prune-edges` and `sea-recover-asserts`
  give their negations (docs/design/Print.md); the shift of a `shl` test,
  which computes the op's value, keeps the name.
- `sea-vc --split=@<file>:<line>`: since 0.13.0 the negation
  `sea-prune-edges` assumes for a branch with a dead true edge has the
  branch's position, so a selector of a line with the branch and its
  compare matched both and failed as ambiguous (`vc.split-target`) when the
  compare had another use; so did an input with the negation at the
  check's position. A match `xor m, true` of another match m is now
  dropped: the selector names m, whose split has the same cases
  (docs/design/Split.md).
- `sea-vc --unroll-loops-out` marks the cuts that the cut check reached
  only with the model's table of an uninterpreted function (`--fp-math=uf`,
  or a `sea.uf` function), as `unroll-bound-reached: ... uf=model` does:
  the loop's `reached_uf_model` lists their contexts, a subset of
  `reached` (docs/reference/loops-file.md). Before, the file did not say
  which reached cuts depend on the table.
- `sea-vc --summarize-loops` prints `summary-cex: unconfirmed` for a sat of
  the summarized program that run B does not confirm (`--fp-math=uf`,
  `uf-cex: unconfirmed`); before, the line came only with a confirmed
  sat, although such a sat is no run of the original either (status 10
  in both cases). The line ends with ` uf=model` when the sat depends on
  the model's table of an uninterpreted function (its `uf-cex:` line is
  `unconfirmed`, or has `model-only=` or `table=`), as the cut and part
  lines do.

## 0.13.0

A minor release (docs/Release.md, "Version numbers of the 0.x preview")
with the pins of 0.12.0: LLVM/MLIR `3ef8b8cd3ba3`, z3 5.5.0, Bitwuzla
0.11.1, Yices 2.8.0 and the bundle's SeaHorn. New for users of 0.12.0:
uninterpreted functions (`sea.uf` declarations, `sea-vc --fp-math=uf`,
the `sea.fp` math ops `exp`, `log`, `sqrt`, `rsqrt` and `reciprocal` with
declared ulp bounds, axioms and lemmas over them, `sea-run` executing
them, `--link-override-uf`, the `fnval` rows, `sea-vc --agent=uf`);
floats accepted by more passes (`sea-summarize-loops`, `sea-lift-loops`,
`sea-instantiate-assumes`, `sea-promote-allocas`, `sea-isolate-allocas`,
`sea-erase-mem-ssa`); `sea-qfabv`, a certified QF_ABV driver on
`sea-terms --arrays-stage`; and `sea-vc --help` as a short main page with
the other options on `--help-page=<page>`. Fixes: Bitwuzla completes its
model for unused uninterpreted-function and floating-point applications
(a `sat` ended in `vc.replay-mismatch` where z3 gave a confirmed `sat`),
`sea-prune-edges` gives the negation it assumes the branch's
position, and `sea-vc --mem-limit` reports once, with the status of the
first fault, and sea-vc refuses a `sea.lemma` mark that no lowering made. Some output formats change; the entries under "Changes that
affect parsers of the output" list them.

### Changes that affect parsers of the output

Each item is described in full in its entry below.

- `sea.lemma` prints no `requires` region when it is the constant true
  (`sea.const 1 : i1; sea.yield`): `sea-opt` output and the parts
  `sea-split-lemmas` writes. Scripts that read lemmas from printed IR
  take an absent `requires` as true.
- `sea-vc --help` lists only the main options (and the help pages); the
  others are on `sea-vc --help-page=<page>`. Scripts that look up an
  option read `--help-hidden` (unchanged: every option) or the pages.
- New lines and records under `sea-vc --fp-math=uf` only: `vc.ackermann-uf:`
  (stat), `vc.uf-model:`, `uf-cex:` (record `uf-cex`, and `uf-cex-at` for
  `uf-cex: assert-at:`), `uf.value:` (record `uf-value`), the `result`
  reason `uf-unconfirmed` (status 10), and the diagnostic kinds
  `vc.uf-binder`, `vc.uf-arena`, `vc.uf-inconsistent`, `vc.reserved-name`,
  `vc.uf-pairs-large` and `lemma.uf`; under `--reach`, the field
  `uf=real|model` of a reachable `reach:` line (jsonl `uf`) and
  `uf-model=` at the end of `reach.summary:`, and `run=real` after
  `replay=memory-error` (jsonl `run`); with
  `--unroll-check-cuts`, ` uf=model` at the end of an
  `unroll-bound-reached:` line (jsonl `uf`) and ` uf-model=<n>` at the end
  of `unroll-cuts:` (jsonl `uf_model`), and the job's relayed two-run
  records as kinds `unroll-cuts.uf-cex`, `unroll-cuts.uf-cex-at`,
  `unroll-cuts.uf-value`. Without the option nothing changes.
  `uf.value:` lines end with ` ulp=<n> [steps=<d>]` for an op with a
  declared bound; the jsonl `uf-value` field `fn` is the op's short name
  (`exp`, `log`, `rsqrt`, `sqrt`, `reciprocal`), with `ulp` and `steps`.
- Message texts of the `sea.uf` / axiom diagnostics changed (the kinds
  stay; new kinds `func.signature`, `func.result`, `uf.visibility`,
  `func.visibility` for verifier errors that had none, and the warning
  `uf.cex-unconfirmed`): the fix comes first and no text names an
  internal pass or run. Additive output fields: `uf.value:` lines end
  with ` floats=<op>(<x>)=<m> real_floats=<r>` (jsonl `uf-value` fields
  `floats`, `real_floats`); `uf.instances:` and `lemmas:` (axioms) end
  with ` scope=module`, `uf.axiom:` and `assume.uf-axiom:` with
  ` scope=program` (jsonl field `scope` on `lemmas`): the counts are over
  the module, or per program. Added, not renamed, so consumers that match
  the old fields (utils/check-lemma-split.py) keep working.
- New with `sea.uf` declarations only (no option): `vc.ackermann-uf:` lines
  for `fn.<symbol>`, the ledger line `assume.uf-function: funcs=<n>
  calls=<n> names=<list>`, `vc.uf-model:`, the line `fnval: fn=<f>
  arg=<a>[,<b>...] value=<v> origin=<o> [floats=...]` (record `fnval`,
  fields `fn`, `arg`, `value`, `origin`, `floats`: the float components
  as values) in sea-vc (a sat) and sea-run (every run that took a
  value), the line `uf-cex: model model-only=<list>` (record `uf-cex`,
  `value` `model`, field `model_only`), ` model-only=<list>` at the end
  of `uf-cex: confirmed` and `uf-cex: unconfirmed` (also under
  `--fp-math=uf`), the `reach:` field `uf=real|model` (also on `via=run`
  lines: a target a concrete run reached after taking a sea.uf value is
  `uf=model`) and
  `uf-model=` on `reach.summary:`, ` uf=model` on
  `unroll-bound-reached:` and the relayed record `unroll-cuts.fnval`, and
  the diagnostic kinds `vc.uf-name-clash`, `link.uf-defined`,
  `link.uf-mismatch`, `link.uf-overridden`, `interp.uf-value`,
  `interp.input-fn`, `export.uf`; the kinds `lemma.uf` (also from
  `sea-split-lemmas`), `vc.uf-arena`, `vc.uf-binder` also for sea.uf
  calls. `--split-asserts` and `--check-inb` part lines end with
  ` uf=model` (jsonl `uf`) when the part's sat depends on the model's
  table, also under `--fp-math=uf`, and `--split-asserts` relays a part's
  `fnval`, `uf-value` and `uf-cex*` records with ` part=<i>`. Inputs
  (`--input`, `--input-file`, corpus files) take rows
  `fn.<name>@<arg>[,<arg>...]=<value>` and `fnval:` lines; a comma
  between a row's arguments does not split `--input`'s list. The message
  of `lower.call-op` says "of a macro".
- Axioms (`sea.lemma ... axiom`): the `lemmas:` line (record `lemmas`)
  gets ` axioms=<a> instances=<i>` (fields `axioms`, `instances`) for a
  module with axioms; new lines `uf.axiom: <A> instances=<n> check=none`
  (stat), `assume.uf-axiom: lemmas=<n> instances=<i>` (also on the
  `--check-inb` / `--split-asserts` job, with `uf-axiom` in `under=`),
  `uf.axioms-consistency: <answer> time=<s>` (record
  `uf-axioms-consistency`; `skipped reason=<r>` as a stat line), the
  `result` reason `uf-axiom-violated` (status 4), and the diagnostic
  kinds `uf.axiom-violated`, `uf.axioms-vacuous`,
  `uf.axioms-consistency-unknown`, `lemma.axiom-no-uf`,
  `lemma.axiom-engine`, `lemma.axiom-apply-place`, `lemma.axiom-forged`,
  `lemma.trigger`, `lemma.trigger-requires`, `lemma.when-theorem`,
  `split-lemmas.axiom`. The `sea-split-lemmas` manifest
  gets the key `axioms` (top level, `main`, each program) for a module
  with axioms (version unchanged: fields only added); its `lemmas` counts
  the lemmas with a part. sea-run's `lemma-violated` message for an axiom
  is `axiom violated: @<A> ...`. Trigger axioms: the stat line
  `uf.instances: lemma=<A> n=<n>` and the diagnostic kinds
  `uf.trigger-unused`, `uf.instances-large`, `uf.instance-size-large`,
  `uf-instantiate.region`, `uf-instantiate.call`.
- `sea-vc --fp-exp` is removed (it was in no release): `--fp-math=uf`
  (breaking for scripts that used the unreleased option).
- New diagnostic kinds of the verifier: `fp.ulp`, `fp.log-rounding-mode`,
  `fp.rsqrt-rounding-mode`; of sea-run: `interp.fp-bound`,
  `interp.fp-exact`. sea-run prints `fnval:` lines for bounded math ops
  (`fn=sea.fp.<op>.<type>.<mode>.ulp<n>`) and the new line `fp.table:`
  (record `fp.table`, fields `fn`, `rows`, `input`, `random`); sea-vc's
  `uf-cex: confirmed` line may end with ` table=<f,...>` (field `table`).
- The warning kind `lift.float-value` and the error kinds
  `loop-writes.float-value`, `instances.float-value`,
  `promote.float-value`, `isolate.float-value` and
  `erase-mem-ssa.float-value` are gone; `sea-test-loop-writes` prints a
  float constant in a term as its attribute (`2.000000e+00 : f32`).
- The messages of `summarize.state-type` and
  `summarize.effect-loops-inputs` name floats; the instance reason
  `witness-unsupported` now means a pointer or address operand.
- The error kind `summarize.float-value` is gone; the summary manifest of
  a program with floats lists float arguments (`"type": "f32"`) in a
  function's `args`.
- The error `link.uf-axiom-overridden` is gone: sea-vc and
  `sea-lower-lemmas` prove an axiom over a function that
  `--link-override-uf` gave a body as a lemma (warning
  `link.uf-axiom-proved`; its obligation `lemma.<A>`, in `sea.lemmas`,
  `lemmas: count=` and `assume.lemma-obligations`, not in `axioms=`,
  `uf.axiom:` or `assume.uf-axiom`). New error kinds
  `link.uf-axiom-mixed` and `split-lemmas.axiom-overridden`.
- `sea-opt --sea-instantiate-axioms` (standalone) treats a call of a
  definition marked `sea.uf_overridden` that is no trigger function as a
  macro call: one that reaches a trigger application is now
  `uf-instantiate.call` (inline calls first), where before the pass made
  no instance inside it. sea-vc inlines such calls first and is unchanged.
- New in `sea-run` with `--link-override-uf` and rows of the overridden
  function: the line `fnrows: overridden=<f,...> agree=<n> differ=<n>
  unused=<m>` (record `fnrows`, fields `overridden`, `agree`, `differ`,
  `unused`) and the warning kind `interp.fn-row-overridden-differs`.
  Without the option nothing changes.
- New diagnostic kind `lemma.obligation-forged` (sea-vc), and the new
  program attribute `sea.lemma_obligations` in the IR that sea-opt prints
  (`sea-lower-lemmas`, `sea-split-lemmas`). sea-vc now refuses lowered
  inputs with `sea.lemma` marks written by an older sea-opt (see Fixes).

### Changes

- `bin/sea-qfabv` (`utils/sea-qfabv`): decides a QF_ABV query
  (one-dimensional arrays of bit-vectors indexed by bit-vectors) by two
  certified stages joined by a hash: `sea-terms --arrays-stage=<p>` (new:
  a fragment check before any work, the array and bit-vector rules of
  `sea-vc --simplify --simplify-arrays` and the Ackermann reduction, with
  the rewrite log of the layer arrays, checked by `sea-arena-elab` and
  `sea-arena-vcheck`), then the path of `sea-qfbv --mode=cert` on its
  output, whose log names that file by SHA-256. Outside the fragment the
  answer is `unknown` with a reason (`array-bool-elem`, `array-ext` for an
  equation of arrays: no extensionality, and others). Needs the Lean tools; checked with sea-arena-lean 0.2.0's tools.
  The SMT-LIB conversion and the driver are not verified
  (docs/design/QfbvDriver.md, "QF_ABV").
- An axiom over a `sea.uf` declaration that `--link-override-uf` replaced
  by a definition is proved on that body instead of refused: sea-lower-lemmas
  makes it the theorem with requires R and ensures `!when | E` (obligation
  `R & when -> E`, a branch of the run; each application `assert R; assume
  !when | E`), and its answers rest on that obligation, not on an axiom.
  Trigger axioms keep their instances, applications of the theorem: sea-vc
  instantiates them before the body is inlined. Refused: such an axiom
  that also mentions an uninterpreted function (`link.uf-axiom-mixed`), a
  linked body of a trigger function that applies another trigger function
  with a linked body (`uf-instantiate.call`), and
  the axiom in `sea-split-lemmas` (`split-lemmas.axiom-overridden`;
  docs/design/UninterpretedFunctions.md, section 9, "Override").
- `sea-run --link=<file> --link-override-uf` accepts the rows
  `fn.<f>@<args>=<v>` (and the `fnval:` lines of a sea-vc counterexample)
  of a function whose definition replaced a `sea.uf` declaration; before,
  such a row was `interp.input-fn` and the user stripped them by hand. The
  run computes the function by its body and compares each row with the
  body's value when it reaches that argument: a row that differs warns
  `interp.fn-row-overridden-differs` (function, argument, both values; float
  forms for float types), the new line `fnrows: overridden= agree= differ=
  unused=` counts the rows that agree, differ, or were not reached. It
  shows a counterexample that relied on a table value the body does not
  compute. Without `--link-override-uf` nothing changes.
- `requires` is optional on `sea.lemma`: left out, it is the constant
  true, as `when` is (docs/design/Lemmas.md, "Syntax"). The parser builds
  the true region over ensures' arguments; no pass changes.
- `sea-vc --agent=uf`: a workflow topic for uninterpreted functions
  (`sea.uf`), axioms and `--fp-math=uf` (when to use a UF, an axiom or a
  wrapper; the syntax; commands; the output lines; the sea-run side); the
  `verify` topic points to it. `sea-vc --help-page=uf` ends with the same
  syntax block, one module that `sea-vc --lower --fp-math=uf` proves
  (test/Tools/uf-syntax.test). The `--fp-math=uf` help says that the
  bound and the special values are not encoded. docs/agents/sea-vc/uf.md
  starts with a worked example and the wrapper pattern for special
  values and known cases (a `sea.func` that selects the exact value at
  those inputs and applies the op or UF otherwise), which closes
  FpMath.md O-M4 `fp-special-in-uf` without an encoding change.
  `sea-run --agent=run` describes sea.uf rows, bounded-op draws and the
  axiom checks.
- `sea-vc --help` is a short main page (under 6 KB, was 13.4 KB: agent
  harnesses cut long output in the middle): the options of the common
  workflows (`--program`, `--link`, `--solver`, `--timeout`,
  `--mem-limit`, `--z3-param`, `--lower`, `--print-lowered`, `--unroll`,
  `--seam`, `--simplify`, `--reach`, `--check-inb`, `--recover-asserts`,
  `--split-asserts`, `--smt2`, `--vcgen-only`, `--config`, `--format`,
  `--ackermannize`, `--fp-math`, `--agent`, `--help-page`) and the list of
  help pages, each with its title. The user-facing options that were in
  `--help-hidden` only (many to keep the old `--help` within its budget:
  `--check-shadow-start`, `--box-all-expand`, `--split-asserts-dir`,
  `--split-asserts-only`, `--lower-disable`, `--place-*`, the `--seam-*`
  rule switches, ...) are on their pages; test, measurement and internal
  options stay hidden. `sea-vc --help-page=<category>` prints a category's other
  options, one entry each; `--help-page` lists the pages, an unknown page
  is an error that lists them (status 1). Each visible option is on
  exactly one of `--help` and its page; internal and test options stay in
  `--help-hidden` only, which lists every option. The new category `uf`
  (docs/agents/sea-vc/uf.md): `--fp-math` (in `--help`, its full
  description back), and on its page `--uf-axioms-consistency`,
  `--uf-instantiate`, `--uf-instances-warn`, `--uf-instance-size-warn`,
  `--uf-pairs-warn` (from `encode`, hidden before) and
  `--link-override-uf` (from `solve`, hidden before); their reference
  text moved from encode.md and solve.md to uf.md. No option changed its
  name, value or default.
- `sea-vc --fp-math=uf` (default `refuse`, the error
  `vc.fp-op-unsupported` as before): each sea.fp math op without an exact
  encoding (`sea.fp.exp`, `log`, `rsqrt`; `sqrt` and `reciprocal` with a
  declared bound `ulp n`) is an uninterpreted function of its argument's
  bits, one per (op, type, mode, n) (`fn.sea.fp.exp.<type>` without
  `ulp`, `fn.sea.fp.<op>.<type>.<mode>.ulp<n>` with one, mode rne / rtn /
  rtp / rtz / rna; docs/design/FpMath.md, 7.2;
  a VC constant with the prefix `fn.` is the error `vc.reserved-name`, with
  or without the option). Its applications are
  Ackermann-lowered eagerly for every solver and whatever `--ackermannize`
  says, with premise-free pair tests only (numerals, offsets, residues,
  ites leaf by leaf, `--ack-decider` without layout values): counters
  `vc.ackermann-uf:` per function, warning `vc.uf-pairs-large` above
  `--uf-pairs-warn` (10000, untuned). An unsat holds for every function
  that agrees with the reference at the constant arguments the lowering
  folds (bounded ops never fold), so for the correctly rounded ops and
  every table within a bound. A sat is replayed twice: run A with the
  model's tables (validated as any replay, status 2 on a disagreement)
  and run B, an execution of the declared semantics: the model's value
  where the op's declaration allows it (within its bound; without `ulp`,
  the reference) and the reference elsewhere; if run B fails an assert
  too, `uf-cex: confirmed path=same|diverged`, `result: sat`, status 0;
  else the `uf.value: <op>(<arg>) = <model> real=<ref> type=<t> [ulp=<n>
  steps=<d>]` lines (model values the declaration does not allow; jsonl
  `uf-value` with `fn` the op's short name, `ulp`, `steps`) and `uf-cex:
  unconfirmed`, `result: unknown`, status 10. Refused: an application
  under a binder (`vc.uf-binder`), `--terms` / `--rewrite-log` /
  `--solver=arena` (`vc.uf-arena`), a lemma over an abstracted op
  (`lemma.uf`). Under `--reach` an unreachable answer holds for every
  such function: vacuity checks stand; a reachable target is `uf=real`
  when run B reaches it too, else `uf=model` (reachable for the model's
  tables only). The
  cut check of `--unroll-check-cuts` reports a cut reached only with the
  model's table as reached, marked `uf=model`, status 9. Under `--seam`
  each run's A-INB check follows its own values; run B leaving an object
  before a reach target is `replay=memory-error run=real`, status 4. `--split-asserts` and `--check-inb` pass the option
  to their parts (docs/design/UninterpretedFunctions.md).
- User-declared uninterpreted functions: the unit attribute `sea.uf` on a
  body-less private `sea.func` (integer or float arguments, at least one,
  and one result; a float is the bit-vector of its width, so a function
  over floats needs no FP term and every solver takes it, Yices too;
  verifier kinds in the message: `uf.body`, `uf.signature`,
  `uf.reserved-name` for a symbol starting with `sea.`, `uf.name` for one
  with characters other than letters, digits, `_ . $ -`, `uf.attr`)
  declares a function the module does not define, such as an operator a
  client supplies: each `sea.call` of it stays a call (`sea-inline-calls`
  keeps it, in the program and in inlined macro bodies) and is the
  application `fn.<symbol>(args)`, Ackermann-lowered as `sea.fp.exp`
  under `--fp-math=uf` (no option needed), n-ary with one table entry per
  argument tuple (`ack.fn.<f>.<k>.arg.<i>` per argument; a pair is
  dropped when one component is decided apart). The declaration is
  trusted to be a deterministic, total, stateless function of its
  argument bits: `assume.uf-function`. The tools take no side on which
  function is meant: a sat is a counterexample for the model's function,
  replayed with its table (validated, status 2 on a disagreement), its
  values printed as `fnval:` lines and the result marked as depending on
  it, `uf-cex: model model-only=<f>`, `result: sat`, status 0; with
  math ops under `--fp-math=uf` run B takes their declared values and the
  sea.uf values from the table. `--reach` marks a target reached after a
  sea.uf value `uf=model`; the cut check marks such a cut `uf=model`.
  `sea-run` executes a call: its value comes from a row
  `fn.<name>@<args>=<value>` of `--input` / `--input-file`, else
  `--missing` (`error`: `interp.uf-value`; `zero`; `random`), and the
  fuzzer draws and mutates the values as inputs; one value per argument
  tuple in a run, printed as `fnval:` lines that `--input-file` reads
  back, so a sea-vc counterexample or a fuzz finding replays. `sea-link`
  refuses a definition of a sea.uf name (`link.uf-defined`) unless
  `--link-override-uf` (sea-vc, sea-run; `sea-link{override-uf=true}`):
  then the definition replaces the declaration (warning
  `link.uf-overridden`); a sea.uf and a plain declaration of one name are
  `link.uf-mismatch`. Refused as for exp: a lemma that mentions one
  (`lemma.uf`, also in `sea-split-lemmas`), the arena paths
  (`vc.uf-arena`), an application under a binder (`vc.uf-binder`);
  `sea-seam-export` refuses a call (`export.uf`); two functions whose
  fresh constants share a name, `vc.uf-name-clash`. The parts of
  `--split-asserts` and `--check-inb` and the cut query carry the
  declarations (docs/design/UninterpretedFunctions.md, section 7).
- Axioms over uninterpreted functions: `sea.lemma @A axiom requires {...}
  when {...} ensures {...}`, no body and no obligation, a fact about
  `sea.fp.exp` or a `sea.uf` function (its regions must mention one,
  `lemma.axiom-no-uf`; no `engine`, applied in programs only). The fact
  is `R & G -> E`, G the optional guard `when` (axioms only,
  `lemma.when-theorem`); requires means what it means for a theorem, the
  call site's obligation. An application `sea.apply @A(t)` asserts R(t)
  (`apply.A.k.requires`; none when R is the constant true, none in
  sea-lower-lemmas' mode `assume-implication`) and then is the instance
  `R(t) & G(t) -> E(t)`: an assume named `apply.A.k.implication` marked
  `sea.axiom`, a local assume that sea-vc encodes as any other, guarded
  by its block; the mark is bookkeeping (ledger, consistency query, run
  B). Program axioms are never encoded as global VC facts: an instance
  serves only where its application dominates. `--sink-assumes` leaves the instances in place
  with their mark. Under
  `--fp-math=uf` it proves facts congruence alone does not (`exp(x) >= 0`).
  The answer rests on the axioms: `assume.uf-axiom`, `uf.axiom: <A> ...
  check=none` (no check job yet). sea-run checks R at an application
  (`assert-failed`) and evaluates the instance with the values it
  computes (`lemma-violated`; G false is no failure); run B of
  a `sat` or a `--reach` model that finds an instance false is
  error `uf.axiom-violated`, status 4. After an unsat with instances,
  `--uf-axioms-consistency` (default on) solves the query's facts without
  the negated property: unsat with the instances and sat without is
  `vacuous-with-axioms`, warning `uf.axioms-vacuous` (every execution
  falsifies an instance on its path; the unsat stands, as a vacuity
  finding). A
  `sea.axiom` attribute that no lowering of this run or a lowering before
  (program attribute `sea.axioms`) made is refused,
  `lemma.axiom-forged`. sea-run checks axioms marked `trigger` at each
  application of their function, as an implicit `sea.apply`. `--reach`,
  `--check-inb` and `--split-asserts` keep the instances (a part's cone
  drops only instances on no path to its assert). A lemma with a body over exp or a `sea.uf` stays
  refused (`lemma.uf`, sea-vc and sea-split-lemmas; sea-split-lemmas
  refuses a math op without an exact encoding whatever `--fp-math` the
  run takes); `sea-split-lemmas` takes axioms over either: `main` keeps
  the axioms and their applications, so its run instantiates the
  triggers and lowers the instances as the module's run does. The split
  is exact: the instances are local to the program's branch. Run
  B is for exp only; for a `sea.uf`, sea-run checks the axioms with the
  values a run takes. docs/design/Lemmas.md, "Axioms";
  docs/design/UninterpretedFunctions.md, section 9.
- Unary triggers: `sea.lemma @A axiom trigger` (the trigger is the
  application in requires / when / ensures over the axiom's arguments in
  order, `lemma.trigger`; its requires must be the constant true,
  `lemma.trigger-requires`, the condition of the fact is `when`) is
  instantiated by the new pass
  `sea-instantiate-axioms`: a `sea.apply @A(args)` after each application
  of its function in a program, one round. sea-vc runs it after inlining
  macros and before the lowering of lemmas (`--uf-instantiate=unary`, the
  default, acting on `trigger` axioms only; `none`: manual instances,
  warning `uf.trigger-unused`), printing `uf.instances: lemma=<A> n=<n>`;
  untuned tripwires `uf.instances-large` (`--uf-instances-warn`, 1000)
  and `uf.instance-size-large` (`--uf-instance-size-warn`, 64 ops). An
  application in a `sea.loop` body is refused (`uf-instantiate.region`).
  docs/design/UninterpretedFunctions.md, "As implemented (triggers)".
- `sea.fp.sqrt` and `sea.fp.reciprocal` (`1 / x`), correctly rounded under
  the op's rounding mode (all five), f64 / f32 / f16 / bf16: sea-run and
  the folders compute the square root exactly with integer arithmetic and
  the reciprocal as APFloat's division; sea-vc encodes them exactly
  (`fp.sqrt`, `fp.div` of 1.0; z3 and Bitwuzla), counted in
  `assume.fp-nan-bits` (docs/design/FpMath.md).
- `sea.fp.log` and `sea.fp.rsqrt` (`1 / sqrt(x)`, one rounding),
  correctly rounded to nearest even (other modes: verifier errors
  `fp.log-rounding-mode`, `fp.rsqrt-rounding-mode`), f64 / f32 / f16 /
  bf16, in sea-run and the folders: log through LLVM libc's correctly
  rounded `log` / `logf`, vendored as header-only sources in
  `third_party/llvm-libc` (`utils/vendor-llvm-libc.py`; f16 and bf16
  through the binary64 result), rsqrt exactly with integer arithmetic.
  sea-vc refuses both (`vc.fp-op-unsupported`) unless `--fp-math=uf`.
- A declared error bound on the sea.fp math ops: `sea.fp.exp` / `log` /
  `sqrt` / `rsqrt` / `reciprocal ... ulp n` (1 <= n < 2^31, else
  `fp.ulp`) is one fixed function per (op, type, mode, n) within n steps
  of the correctly rounded value, same sign, exact on special inputs, as
  a hardware table (docs/design/FpMath.md, section 5). Bounded ops do not
  fold. sea-run takes the correctly rounded value (one valid table), or
  the op's table from rows `fn.sea.fp.<op>.<type>.<mode>.ulp<n>@<x>=<v>`
  of `--input` / `--input-file` (the row syntax of `sea.uf` functions;
  errors `interp.fp-bound`, a value outside the bound, with the reference
  and the distance, and `interp.fp-exact`, a row of an op without `ulp`),
  or under `--missing=random` and in the fuzzer a value drawn within the
  bound; values other than the reference print as `fnval:` lines, and
  `fp.table: fn= rows= input= random=` counts each function's values.
  sea-vc refuses a bounded op (`vc.fp-op-unsupported`) unless
  `--fp-math=uf`; a confirmed sat whose run B took values other than the
  reference prints them as `fnval:` lines (sea-run replays them) and ends
  its `uf-cex:` line with ` table=<f,...>`: the counterexample depends on
  that table (as `model-only=` for sea.uf functions; the cut check and
  the job parts mark it `uf=model`). Under `--reach`, a target run B
  reaches after such a value is `uf=model`.
- Floats are scalars in `sea-summarize-loops` (also `sea-vc --lower
  --summarize-loops`): a loop whose state, inputs or exit values are
  floats is summarized (fresh float values at `[*]`, float values in the
  replay prints), `generate=inv|inv-post` passes the float components to
  the generated declarations, and the loop write rules' declarations take
  the float state, inputs and exit values too. Before, a program with a
  float value was refused (`summarize.float-value`).
  docs/design/FloatingPoint.md, "As implemented (passes)".
- `sea-lift-loops` lifts CFG loops that carry floats (before: warning
  `lift.float-value`, the loop stayed a CFG loop), and
  `sea-test-loop-writes` (`sea::loopWrites`) takes programs with floats.
- `sea-instantiate-assumes` takes programs with floats: a precondition's
  witness function takes the floats its claim uses, with the integers
  (`witness-unsupported` is left for pointer and address operands).
- `sea-promote-allocas`, `sea-isolate-allocas` and `sea-erase-mem-ssa`
  take programs with floats (a float reaches memory only as the integer
  of a `sea.bitcast`). No pass refuses floats any more.

### Fixes

- `sea-vc --solver=bitwuzla`: a `sat` whose replay needs the value of a
  floating-point term the query does not contain (the argument of an
  unused `sea.call` of a `sea.uf`, or of an unused `log`, `exp`, `rsqrt`
  or bounded `sqrt` under `--fp-math=uf`; a live one's argument that
  `--simplify` rewrote in the query) ended with `vc.replay-mismatch`,
  status 2, `result: unknown`, where z3 gave a confirmed `sat`.
  Bitwuzla's model left the fresh bits of such a term unevaluated; it now
  completes them by the bits of the term's value, a model extension (the
  bits satisfy their constraint `to_fp(b) = r`; a NaN's are read only
  under the canonical-NaN ite). Values that were don't-cares under
  Bitwuzla (`validate: dontcare=`) are now compared, as under z3
  (docs/design/FloatingPoint.md, "Model read-back"). Test only:
  `sea-vc --x-replay-perturb=<op>` flips the model's value of an op's
  results before the comparison, so tests show a mismatch fires.
- `sea-prune-edges` (in `sea-vc --lower` and `sea-vc-lower`): the
  negation it assumes for a branch whose true edge is dead had an
  unknown location, so the inverse comparison canonicalize makes of it took the
  position of the comparison it negates, and the lowered program
  computed `!c` at c's position. `utils/fuzz-vc.py`, which compares a
  program with its lowering value by position, failed on such a program
  (seed 1, program 172). The negation now has the branch's position
  (docs/design/PruneEdges.md); the queries are the same.
- `sea-vc` on a lowered program counted a lemma's obligation as checked
  (left it out of `assume.lemma-obligations`) when any assert carried
  `sea.lemma` with its name, also an assert the lowering did not mark: a
  `sea.lemma` attribute added to a program assert of a `sea-split-lemmas`
  part made the line disappear while the obligation was checked
  nowhere. The lowering now lists the lemmas whose obligation branch it
  built in the program attribute `sea.lemma_obligations` (every theorem
  under `sea-lower-lemmas`; L in the part `lemma.<L>`), and sea-vc
  refuses an input assert whose `sea.lemma` its program does not list,
  error `lemma.obligation-forged`, status 1, as it refuses a forged
  `sea.axiom` (docs/design/Lemmas.md, "Lowering"). Modules lowered by an
  older `sea-opt --sea-lower-lemmas` and its `lemma.<L>` parts have no
  such attribute and are refused: lower or split again (a `main` part has
  no marks and is accepted).
- `sea-vc --mem-limit`: a fault inside the limit's report (seen: Yices's
  out-of-memory callback once the address space is used up) entered the
  report again: `mem-limit: hit` and the phase printed twice and the run
  exited 0 after `result: unknown`. Each line now prints once and the
  status is that of the first entry (3).
- macOS: the Homebrew build of 0.12.0 failed eight `check-sea` tests.
  macOS `killpg` returns EPERM for a group of zombies, which crashed
  `utils/bench.py` and the timeout kill of `sea-reduce-test` (and
  `utils/check-lemma-split.py`); on macOS it now counts as a group that
  is gone. `VC/loop-rules-offset-source.test` used GNU-only sed
  alternation. (#369)

## 0.12.0

A minor release (docs/Release.md, "Version numbers of the 0.x preview")
with the pins of 0.11.x: LLVM/MLIR `3ef8b8cd3ba3`, z3 5.5.0, Bitwuzla
0.11.1, Yices 2.8.0 and the bundle's SeaHorn. New for users of 0.11.1:
floating point as an experiment (the types `f64`, `f32`, `f16` and `bf16`,
the `sea.fp` ops, `sea-run` and `sea-vc` on programs with floats); lemmas
as separate jobs (an `engine` per `sea.lemma`, `sea-opt
--sea-split-lemmas`); the installed tools of the certified workflow of the
arena rewriter (`sea-terms`, `sea-qfbv`, `sea-arena-check`,
`sea-arena-certify`); the developer package `SeaMLIR`; hidden options for
rewrite logs of `--simplify` and flat array rules, with pointer and array
layers in the arena formats (version 2) and the `bv.cmp.refl` rule; the
solve-eqs census only on request. Fixes: the solver back ends read every
argument of an n-ary term or refuse it (z3 read two arguments of `xor`
and others: a 3-argument `xor` could turn unsat into sat), `bvredand` and
`bvredor` are bv1, `sea-opt` keeps the input positions of name-only
locations, `sea-link` refuses side-file module attributes that differ
from the main module's, `sea-split-asserts` refuses lemma applications,
`bench.py` stops a run's whole process group, and `overlap` refuses sizes
below 1. Some output formats change; the entries under "Changes that
affect parsers of the output" list them.

Floating point, as an experiment: float values and ops in the dialect,
the interpreter and the VC. The types `f64`, `f32`, `f16` and `bf16` and
the `sea.fp` ops (rounding mode required), among them division, the
IEEE 754-2019 maximum and minimum and a correctly rounded `exp` (sea-run
only), the module attribute `sea.fp_env` that fixes what the engines
leave open (canonical NaN, IEEE subnormals, saturating float-to-int),
`sea-run` on programs with floats (in `sea.loop` state too), and `sea-vc`
on them with z3 (all ops but `exp`) and Bitwuzla (all but `exp` and bf16
arithmetic and conversions), also under `--seam`, `--simplify` and
`--check-inb`. The over-definitions are counted in the assumption ledger,
not discharged yet. Unsupported combinations are refused by name, never
answered. No change to programs without floats beyond the output lines
listed below. Floating point is not part of the stable surface: expect the
options and the output to change as uses show what is needed
(docs/design/FloatingPoint.md).

Lemmas as separate jobs: a `sea.lemma` can name the solver that proves
it (`engine`), and `sea-opt --sea-split-lemmas` writes a module's
programs and each lemma's obligation as separate parts with a manifest,
for a driver that runs, caches and combines them (docs/guide/lemmas.md,
docs/design/LemmaJobs.md). Modules whose lemmas have no `engine` see two changes: the count of
`assume.lemma-obligations` on lowered programs, and a query whose asserts
all belong to one lemma runs with that lemma's `z3_params` (it warned
`lemma.z3-params-unused`).

### Changes that affect parsers of the output

Each item is described in full in its entry below.

- `fuzz.assumptions:` (`sea-run --fuzz`) and the `# assume:` header line of
  a failure file or corpus entry have two more fields, after the existing
  ones: `fp-nan-bits=<n>` and `fp-to-int-in-range=<n>` (`fuzz.assumptions:`
  also `fp-nan-bits-runs=<n>` and `fp-to-int-in-range-runs=<n>`, after
  each field's count in the same way as `addr0-is-null-runs=`). They are 0
  on programs without floats; the lines are printed when any assumption was
  used, as before. The `--fuzz-serve` response has the numbers `fp_nan_bits`
  and `fp_to_int_in_range` next to `addr0_is_null` and
  `memhavoc_null_noop`.
- New `fp.env: nan=<v> denormal=<v> fp_to_int=<v>` line of `sea-vc` (a
  `stat` record) on a program with an op of the `sea.fp` family, and a
  record `fp.env` (field `env`, text `fp.env: ...`) of `sea-run` for a run
  that executed an op whose value depends on the environment. Neither is
  printed for a program without such an op.
- New ledger lines `assume.fp-nan-bits: vc ops=<n>` and
  `assume.fp-to-int-in-range: vc ops=<n>` in `sea-vc` on a program with
  `sea.fp` arithmetic or conversions; `assume.fp-nan-bits: uses=<n>` and
  `assume.fp-to-int-in-range: uses=<n>` after a replay or a `sea-run` that
  relied on them (BRUNCH_STAT `assume.fp-nan-bits`, `-ops`, `-uses`, and
  the same for `fp-to-int-in-range`).
- `--mem=lambda` prints `lambda.simplify.fp-kept: <n>` among the simplify
  counters (after `lambda.simplify.skipped`), 0 without floats.
- `--check-inb` on a program whose parts hold FP terms: the line
  `check-inb.solver:` ends with ` fp-parts=<n> fp-solver=z3
  fp-ro-arrays=<mode>` (jsonl `fp_parts`, `fp_solver`, `fp_ro_arrays`
  next to `solver`, `reason`, `ro_arrays`, `ro_arrays_reason`; printed
  only when `fp-parts` > 0), each `check-inb.part:` line of such a part
  ends with ` solver=z3` (jsonl `solver`), and the warning
  `check-inb.yices-option-ignored` is printed when `--yices-param`,
  `--yices-config` or `--yices-logic` meet such parts.
- New error kinds: `fp.env-missing`, `fp.env-key`, `fp.env-unsupported`,
  `fp.exp-rounding-mode`, `lemma.engine`, `lemma.engine-params`
  (verifier), `link.fp-env-mismatch`, `link.module-attr-mismatch`,
  `split-asserts.lemma`, `split-lemmas.option`,
  `split-lemmas.unknown-lemma`, `split-lemmas.lowered`,
  `split-lemmas.no-debuginfo`, `split-lemmas.manifest-out`,
  `split-lemmas.top-level-op`, `split-lemmas.name-clash`,
  `lemma.engine-mismatch`, `lemma.engine-unavailable`,
  `vc.fp-solver`, `vc.fp-logic`, `vc.fp-op-unsupported`,
  `<pass>.float-value`;
  new warnings `interp.fp-to-int-saturated`, `lift.float-value` and
  `lemma.engine-option-ignored`.
  `bitwuzla.encode` (existing) also reports a float format Bitwuzla cannot
  take (bf16).
- Float values in `print:` lines: `<value> : <type> (0x<bits>)` (e.g.
  `1.5 : f32 (0x3fc00000)`); jsonl `print` records of floats have `type`
  `f64`/`f32`/`f16`/`bf16`, `fmt` `auto`, `value` a string (`1.5`, `-0`, `inf`,
  `nan`) and `bits` (hex). Integer and pointer prints are unchanged.
- New op names `sea.fp.div`, `sea.fp.maximum`, `sea.fp.minimum`,
  `sea.fp.maximumnum`, `sea.fp.minimumnum` and `sea.fp.exp`, and the
  `engine` attribute of `sea.lemma` (`sea.lemma_engine` on the asserts
  of a lowered obligation), in printed modules.
- `split-asserts.part:` ends with ` solver=<engine>` (jsonl `solver`) on
  a part of a lemma whose `engine` is not the job's solver; the
  `--split-asserts-dir` manifest's `argv` of such a part has
  `--solver=<engine>`, and with such parts in a job the solver options
  are on each part's `argv`, not in `parts.cfg`.
- `assume.lemma-obligations: lemmas=<n>` on a lowered program (attribute
  `sea.lemmas`) counts the lemmas it names with no assert left; it counted
  all of them once one was missing. Printed on the same inputs as before.
- `lemma.z3-params-unused` is no longer printed, and the `solver.z3-param:`
  lines show the lemma's parameters, for a query whose asserts all belong
  to one lemma.
- A new file format, the manifest of `sea-opt
  --sea-split-lemmas='which=list manifest=<file>'`: JSON, format
  `sea-split-lemmas`, version 1 (fields are only added); the top-level
  `lemmas` field is the number of lemmas.
- `at=` positions and printed locations of `sea-opt` output change for
  name-only locations (see the entry in Fixes); new warning kind
  `opt.input-positions`.
- The arena tools (see the entry in Changes): `sea-qfbv` reports a
  CaDiCaL that exited other than 0 (`solve.sat-exit`, e.g. 127 when it
  did not run) as `reason=error:solve:sat-exit-<n>`, no longer as
  `solver-unknown:sat-limit` (which stays for exit 0, a limit), and
  sea-arena-solve's `verdict: uninterpreted-sat` (exit 11: sat only with
  the foreign functions or values of sort other uninterpreted) as
  `unknown` with `reason=solver-unknown:uninterpreted-sat`, the foreign
  functions in `uninterpreted=<names>` and the atoms of sort other in
  `uninterpreted-atoms=<names>` (comma-separated, each name URL-quoted)
  before `reason=` (it was `rejected:solve:11:uninterpreted-sat`); a
  malformed `solve.uninterpreted` line is `error:solve:uninterpreted-line`.
  An explicit `--lean-bin` with `sea-terms --certify=python` or
  `arena-certify --checker=python` is a usage error. The
  directory of the Lean tools that ran is printed: `sea-qfbv`'s stats line
  has `lean-bin=<dir>` (URL-quoted) after `total=` in cert mode and with
  `--check`; `arena-certify` prints `lean-bin: <dir>` after `checker:`
  under `--checker=lean|both`; `sea-terms --certify` prints
  `certify.lean-bin: <dir>` after `certify:` when the Lean checker ran.
  New `sea-terms` usage errors (`terms.usage`) for `--lean-bin` or
  `SEA_ARENA_LEAN` without the Lean tools, `--bin` without
  `sea-arena-certify`, and `--certify=lean|both` without a Lean directory
  (it was a failure of the checker run, `terms.certify`).
- The arena rewrite logs and term files (see the entry "Rewrite logs of
  `--simplify`" in Changes): a log or term file that needs a layer beyond
  the bit-vector core (pointer operators, arrays) has the header
  `{"t":"arena","version":2,"layers":["bv",...]}` and `sea-terms 2 bv
  [ptr-erasure] [arrays]`. The core alone stays `"version":1` and
  `sea-terms 1`, byte for byte. Readers refuse a version they do not read
  (`log.version`, `terms.format`), a layer they do not support
  (`log.layer`, `terms.layer`), a version 1 header with a layer list
  (`log.format`), and a term file that names a layer its log lacks or has
  a pointer operator without `ptr-erasure` (`terms.layer`). A reader of
  version 1 alone (the Lean checkers) refuses version 2 whole.
  `sea-terms --out-terms` keeps the arrays layer.
- `sea-terms --solve-eqs` prints the counters `cc-classes`, `cc-members`,
  `cc-merges` and `cc-const-atoms` as 0 unless `--solve-eqs-census` is
  given; the rewritten terms are the same.
- `sea-vc --simplify --rewrite-log=<p>` (hidden): the lines
  `rwlog.firings:`, `rwlog.steps:`, `rwlog.unclassed:`, `rwlog.copies:`,
  `rwlog.input-nodes:` and `rwlog.defined:`, and the errors
  `vc.rewrite-log`, `vc.rewrite-log-runs`, `vc.rewrite-log-cache` and
  `vc.rewrite-log-nested`.
- `sea-arena-check` (`utils/arena-check.py`) prints new lines: `layers:`
  (a version 2 log's layers), `rule.array:` (steps of the class `array`
  next to the other `rule.<class>:` lines), `ptr.defs:`, `ptr.erased:`
  and `ptr.retried:` (under `ptr-erasure`), `oracle:`, `oracle-fallback:`
  and `oracle.calls:` (with `--oracle`), and, for a log with an `ack`
  step, `ackermann:`, `hidden-out:` and a second form of `claim:`
  (`exists hidden-out . output <=> exists hidden . input`). `verdict:` is
  `partial` also when a step was accepted by the oracle. New error kinds:
  `e.ptr`, `e.array`, `e.oracle-refuted`, `e.oracle-undecided`,
  `ack.layer`, `ack.def`, `ack.shape`, `ack.occurs`, `ack.lemma`,
  `ack.pair` and `ack.used`.
- `sea-vc --simplify --simplify-arrays` or `--simplify-ackermann` (hidden
  options, no `--seam`): the `ackred.*` lines (`ackred.arrays`, `.reduced`,
  `.kept`, `.selects`, `.cells`, `.shared`, `.nested`, `.pairs`,
  `.distinct`, `.lemmas`, `.max-cells`, `.max-lemmas`; `ackred.model:`
  after a sat model), the warning `vc.ack-reduction-kept` and the errors
  `vc.ack-reduction-inconsistent` (exit status 2) and
  `vc.ack-reduction-name-clash`. With these options off the queries are
  unchanged.
- `sea-vc --simplify-fixpoint-check` (hidden; with `--simplify`, or
  `--seam` with its simplification): the lines `simplify.fixpoint:` and
  `simplify.fixpoint-firings:`, and `simplify.fixpoint-counters:` for the
  second pass's nonzero counters.

### Changes

- The release installs the tools of the certified workflow of the arena
  rewriter (docs/Release.md, "Certified workflow"): `bin/sea-terms`, and
  the scripts `bin/sea-qfbv` (`utils/sea-qfbv`), `bin/sea-arena-check`
  (`utils/arena-check.py`, with its arrays module in
  `share/sea-mlir/python/`) and `bin/sea-arena-certify`
  (`utils/arena-certify.py`). Each finds the sea-mlir tool it starts in
  `--bin DIR` (new in `sea-terms` and `arena-certify`; `sea-qfbv` also
  reads `SEA_BIN`, the directory of `sea-terms`), else next to itself,
  else the source tree (`sea-qfbv`: only when it runs from one; an
  installed `sea-qfbv` without `sea-terms` next to it is a usage error),
  and passes what it found to the tool it starts. The Lean checker is not shipped and is not needed:
  it is an experiment and validation path, from the sea-arena-lean binary
  release, named only by `--lean-bin DIR` (new in `sea-terms` and
  `arena-certify`) or `SEA_ARENA_LEAN`. Never from PATH or a directory
  near the tools: Lean has many versions, the tools must not depend on the
  one that happens to be found. `sea-qfbv` no longer uses a
  `sea-arena-lean` checkout next to the source tree. `sea-terms
  --certify=auto` resolves the checker itself and passes it explicitly
  (`--checker=lean --lean-bin=<dir>`, or `--checker=python`), so it and
  `arena-certify` cannot choose differently. Without the Lean tools, the
  Lean paths are usage errors that say where to get them.
- Rewrite logs of `--simplify` (the arena certificate workflow, hidden
  options, off by default; docs/design/RewriteLog.md). `sea-vc --simplify
  --rewrite-log=<p>` (no `--seam`) writes the final pass of the Expr
  rewriter as an arena log with its two term files, `<p>.in.terms`,
  `<p>.out.terms` and `<p>.log`: the input is the query built without the
  pass, the output the query after it, each rule firing one `e` step with
  the class of its rule's label, rebuilt parents and cache hits as
  congruence, and the two folds of `mkQuery` as `vc.query-fold` steps.
  `utils/arena-check.py <p>.log --input <p>.in.terms --output
  <p>.out.terms` checks it. The checker gains `--oracle=z3`, an untrusted
  QA mode (z3 under an rlimit) for steps no class decides: accepted steps
  make the verdict partial, never ok; with `--oracle-on-fail`, also for
  steps a class rejects; a step its class rejects and the oracle cannot
  decide stays rejected, also under `--allow-unchecked`. Steps at
  foreign operators are labelled `foreign.<rule>`, so trusting one does
  not trust the bit-vector steps of the same rule. Combinations that make several checks (`--reach`,
  `--split*`, `--check-inb`, `--unroll-check-cuts`, `--mem=lambda`) and
  `--seam` are refused with `--rewrite-log`.
- Layers in the arena formats (docs/design/ArenaFormat.md, "Versions and
  layers"). A log or term file names its layers: `ptr-erasure` and
  `arrays`, after `bv`, in version 2; the bit-vector core stays version 1.
  Under `ptr-erasure` the checker reads each pointer operator
  (`ptr-index`, `offset`, `ptr-diff`, `ptr-eq`, `overlap`, `addr`, the
  conversions) as the bit-vector term the solver boundary erases it to,
  with a rule at a pointer operator checked on the erased sides when its
  class fails; a malformed pointer node is `d.sort`. The definitions
  (`PTR_DEFS` in `utils/arena-check.py`) are checked against the boundary's
  `PtrIndexExpander` erasure, flat and default arithmetic, per operator,
  widths 1, 8, 16, 32 and 64, by z3 (`test/Expr/ptr-defs-check.test`,
  `sea-ptr-erase-test`). The arrays layer is the sort `array<bvI,bvE>`
  with `select`, `store` and `const-array` as in SMT-LIB, decided by the
  class `array` (`utils/arena_arrays.py`, loaded for such logs only).
  `sea-vc --rewrite-log-arrays` and `--terms-arrays` (hidden) write the
  layer; `sea-terms` reads it. Term files of `--terms` keep the arrays
  as foreign apps without it.
- `sea-vc --simplify --simplify-arrays` (hidden): flat array rules in the
  `--simplify` rewriter, premise-free (docs/design/RewriteLog.md,
  "Arrays"): a read over a write (hit, skip chains, an undecided write
  expanded to an ite, with no size guard), over an ite, overwrite and
  squash (at most 10 stores looked at), a store of the fill value over a
  const-array, a store of the cell's own read, an equation of two
  const-arrays. Every read ends at a read of a base array. Index pairs
  are decided as the checker decides them, by the linear difference of the
  erased indices. Each firing is a step of the class `array`.
  `--simplify-fixpoint-check` (hidden; needs `--simplify`, or `--seam`
  with its simplification) rewrites the result
  again and reports whether it is a fixpoint. Off, the queries and the
  logs are unchanged; the counter `seam.rule.cmp.ite-push` now counts an
  equation decided through ites, and the log labels of such steps change.
- `sea-vc --simplify-ackermann` (hidden, needs `--simplify-arrays`;
  docs/design/ArrayAckermann.md): after the array rules, each base array
  that is only read is replaced by its reads, one fresh constant per
  cell, reads decided equal sharing one, and a consistency lemma for each
  pair of cells not decided distinct; the query becomes bit-vector only.
  With `--rewrite-log` it is the log's last step, `ack`, checked by
  `arena-check.py` (the substitution, freshness, the lemmas and the
  decision of every other pair). A sat model rebuilds the arrays from the
  cells for the replay. An array that occurs other than as the array of a
  read is kept (`vc.ack-reduction-kept`). This is not the production
  Ackermann lowering, which runs after the solver boundary.
- Order of a term with itself (`bv.cmp.refl`, in the DAG-aware rule set of
  the arena rewriter): `t <u t`, `t >u t`, `t <s t` and `t >s t` fold to
  false, and `t <=u t`, `t >=u t`, `t <=s t` and `t >=s t` to true. The
  order rules read a numeral side, so such a compare stayed when a
  substitution made the two sides one node. `arena-check.py` decides an
  order whose two arguments are one class or one numeral in the class
  `bool`. sea-arena-lean 0.2.0 has the same case; a log with such a step
  needs the Lean checker of sea-arena-lean 0.2.0 or later.
- `sea-terms --solve-eqs` builds the congruence closure of the root
  equalities (the census) only with `--solve-eqs-census`. Nothing read it,
  and rebuilding it each phase took 14 to 22% of the rewrite time on some
  query families. The rewritten terms are the same; the `cc-*` counters
  print 0 by default.
- The developer package, for projects that extend sea-mlir from outside
  with their own passes and drivers: `-DSEA_INSTALL_DEV=ON` (off by
  default; release installs are unchanged) installs the headers, the
  static libraries and the CMake package `SeaMLIR`
  (`find_package(SeaMLIR CONFIG)`, also from the build tree). The package
  refuses an MLIR other than the one sea-mlir was built against. No API
  stability: such a project pins a sea-mlir commit and hands its output
  to the stock `sea-vc` and `sea-run` as text
  (docs/guide/extending.md; `just dev-package-check`).
- Float values. `f64`, `f32`, `f16` and `bf16` are value types of moves
  (`sea.const 1.5 : f32`, `sea.select`, block arguments, `sea.nondet`,
  prints, struct leaves, `seaimp` variables, `sea.func` / `sea.call`,
  lemmas, `sea.box.all` / `sea.box.set` bodies, `sea.loop` state, inputs
  and results). Memory cells stay
  integers: a float store or load goes through `sea.bitcast` between `iN`
  and the float type of the same width. A float prints as its value,
  then its bits in hex. `sea-run` takes and prints float inputs as bits
  (`3=0x7FC00000`), and models give the bits.
- The `sea.fp` ops: `add`, `sub`, `mul`, `div`, `fma`, `cmp` (the 16
  predicates of `arith.cmpf`), `class` (the class mask of
  `llvm.is.fpclass`), `maximum` / `minimum` (a NaN operand gives NaN) and
  `maximumnum` / `minimumnum` (a NaN operand loses), IEEE 754-2019's
  operations with -0 below +0 (LLVM's intrinsic names), `exp` (e^x,
  correctly rounded, `to_nearest_even` only, else the verifier's
  `fp.exp-rounding-mode`; f16 and bf16 through the f64 result), `convert`
  (between formats), `from_si`, `from_ui`, `to_si`, `to_ui` (with a unit
  attribute `saturating` for the sources that saturate by definition).
  Every op that can round has a required rounding mode: `to_nearest_even`,
  `to_nearest_away`, `upward`, `downward`, `toward_zero`. Negation, absolute
  value and copysign are integer ops on the bits between two bitcasts.
  The ops are total: no poison, no fast-math flags. The dialect reference
  has the syntax and the semantics (docs/reference/dialect.md,
  docs/design/FloatingPoint.md).
- `sea.fp_env`, a dictionary attribute of the module, required by a module
  with an op of the `sea.fp` family: `nan = "canonical"` (every NaN result
  is the format's quiet NaN with sign 0 and payload 0: f32 `0x7FC00000`,
  f16 `0x7E00`, bf16 `0x7FC0`, f64 `0x7FF8000000000000`), `denormal = "ieee"`, `fp_to_int =
  "saturate"` (NaN gives 0, out of range gives the nearest bound). Other
  values are refused (`fp.env-unsupported`), as are a missing key or an
  unknown one. `sea-link` keeps the main module's environment and refuses
  a side file that states another environment (or one where the main
  module has none), or that has an FP op and no `sea.fp_env` of its own
  (`link.fp-env-mismatch`).
- `sea-run` computes with `llvm::APFloat` and applies the environment;
  `exp` with `llvm::exp`, LLVM libc's correctly rounded `expf` / `exp`. It
  warns `interp.fp-to-int-saturated` when a `to_si` / `to_ui` without
  `saturating` meets a NaN, an infinity or a value out of range (poison in
  LLVM). Folders fold constants only, and neither a NaN result nor such a
  conversion.
- `sea-vc` encodes the arithmetic and conversion ops with the FP theory of
  z3 (`--solver=z3`, the default) and, except for bf16, of Bitwuzla
  (`--solver=bitwuzla`); the values stay bit-vectors, so memory, joins,
  prints and the replay are unchanged, and every sat model is replayed
  with every computed value compared. `sea.fp.cmp`, `sea.fp.class`, the
  four max / min ops (over the totalOrder key: z3's `fp.max` leaves +0
  against -0 open), bitcasts, selects and sign-bit operations are
  bit-vector logic and run on every solver. Refusals before encoding:
  `vc.fp-op-unsupported` for `sea.fp.exp` (sea-run only, whatever the
  solver); `vc.fp-solver` for FP
  arithmetic or conversions under Yices, `--solver=arena` and `--terms`,
  and for a bf16 one under Bitwuzla (it takes bf16 only when built with
  `--fpexp`); `vc.fp-logic` for a `--z3-logic` without `FP` (`--z3-logic`
  accepts logics naming FP, e.g. `QF_FP`, `QF_BVFP`, `QF_ABVFP`). The `--smt2` dump under
  Bitwuzla declares the fresh bit-vectors its encoding uses, so the file is
  self-contained. `--check-align` and `--reach` work on programs with FP
  ops like on any other. `sea-vc` promises nothing about solving time
  on them: FP terms bit-blast to large circuits.
- The assumption ledger counts what the environment over-defines where LLVM
  leaves a value open or gives poison: `assume.fp-nan-bits` (ops whose
  result can be a NaN: add, sub, mul, div, fma, convert and the four max
  / min; in runs also `exp`) and
  `assume.fp-to-int-in-range` (`to_si` / `to_ui` without `saturating`),
  in the VC (`vc ops=<n>`) and in runs (`uses=<n>`). No discharge job
  exists for either yet.
- Passes that are not audited for floats refuse a float value instead of
  guessing: `<pass>.float-value` for `promote`, `isolate`, `erase-mem-ssa`,
  `summarize`, `instances` and `loop-writes`; `sea-lift-loops` leaves a
  CFG loop with a float value as a CFG loop and warns `lift.float-value`.
  A `sea.loop` with float state runs in `sea-run`, and `sea-vc --lower
  --unroll` encodes it (`sea-inline-loops` moves floats as any value).
- `--seam` and `--simplify` take programs with FP arithmetic and
  conversions. Their rewriter keeps FP terms opaque and rewrites the
  bit-vector terms around and inside them, so no rule uses an IEEE
  property. `--mem=lambda`'s z3 simplification keeps a term whose
  simplified form has an FP subterm as written (counted in
  `lambda.simplify.fp-kept`).
- `--check-inb` on such programs. The part that holds an FP term runs with
  z3 when the parts' solver is Yices by default (Yices takes no FP term),
  with `--ro-arrays=uf` unless the command line gave a mode; other parts
  keep their solver. A solver named on the command line is kept: Yices then
  refuses the part (`vc.fp-solver`, `result=error`; the job prints `result: unknown` and
  exits with the part's status).
  Only parts whose slice holds FP terms are affected; programs whose float
  ops are compares, classes and bitcasts are checked as before.
  `--split-asserts` parts use the command line's solver, as before,
  except the parts of a lemma with an `engine` (below).
- `sea-expr-eval` reads the lines of the FP encodings (`fpbin`, with
  `fp.div` among its ops, `fpfma`, `fpconv`, `fpfromint`, `fptoint`,
  `fpcmp`, `fpclass`, `fpminmax`), every format but bf16 under Bitwuzla. An operand written `?<name>` is a free
  bit-vector constant, and `--smt2` prints the assertions `x<n> = <line n>`
  as SMT-LIB (z3 only) instead of solving them, to prove properties of an
  encoding.
- Validation. `utils/check-semantics.py` runs the FP ops against z3, the
  host's f32 and f64 arithmetic and APFloat, and `exp` against Python's
  `decimal` at 60 digits. New options:
  `--bitwuzla-fp-stride <n>` (under `--bitwuzla`, every n-th line with FP
  nodes goes to Bitwuzla; default 1; the gate uses 8),
  `--fp-sample <n>` (every n-th sea.fp case of each op and type, and the
  exp cases, the all-special cases under to_nearest_even, zero pairs,
  fma (x, 1, -x) and from_si / from_ui of i1 and i2; default 1: all;
  `check-sea` uses 16, 32 for Bitwuzla),
  `--exhaustive-fp` (every 16-bit input of the unary f16 and bf16 ops and
  the i16 conversions under the five rounding modes, f64 samples of edge
  values, `exp` on every f16 and bf16 input and 2^16 inputs of f32 and
  f64 against `decimal` and mpmath (needed), and z3 proofs of the
  compare, class and max / min encodings per format),
  `--exhaustive-stride <n>` (every n-th
  input) and `--jobs <n>` (processes of `--exhaustive-fp`, default 4).
  `just fp-exhaustive` runs the exhaustive job; it is not part of
  `check-sea` and not of `just attest` (docs/agents/gates.md, "Floating
  point").
- Validation. The loop oracle `sea-inline-loops-test` takes
  `--float=f32|f64`: every `sea.loop` also carries a float accumulator
  and a float `ins`, updated by `sea.fp` ops under random rounding modes
  from float nondets with NaN payloads, infinities and subnormals, and the
  interpreter's run of the loop is compared with its CFG form as before;
  `--coverage` checks under `--seeds` that the generated programs reach
  the intended cases. `check-sea` runs 10 seeds chosen to reach those
  cases; the full sweep is a gate (test/README.md, docs/agents/gates.md,
  "Floating point").

- An engine per lemma. `sea.lemma @L engine "bitwuzla" ...` (`z3`,
  `yices` or `bitwuzla`; another name is the verifier's `lemma.engine`)
  names the solver that proves L's obligation; `z3_params` are allowed
  only without an engine or with `engine "z3"` (`lemma.engine-params`).
  The lowering copies it onto the obligation's asserts
  (`sea.lemma_engine`). One sea-vc query with an obligation whose engine
  is not `--solver` is refused (`lemma.engine-mismatch`; also `--smt2`
  and `--vcgen-only`); the jobs that check no obligation (`--check-inb`,
  `--check-align`, `--check-ptr-index`, `--check-shadow-start`, `--reach`) ignore engines. Under
  `--split-asserts` each part of L runs L's engine (` solver=<engine>`
  on its line); the options of another solver do not reach it (warning
  `lemma.engine-option-ignored`), and the lowering keeps or expands
  multiplication overflow per part, following the part's solver. An
  engine this sea-vc was built without is refused before any part runs
  (`lemma.engine-unavailable`); an engine that refuses the lemma's
  content (bf16 arithmetic under Bitwuzla) fails its part, never retried
  with another solver. A query whose asserts all belong to one lemma (a
  `lemma.<L>` part, or a program with no asserts of its own) runs with that
  lemma's `z3_params`, merged with `--z3-param`, with or without an engine;
  it no longer warns `lemma.z3-params-unused` (0.11.1 warned and used the
  command line's options). Otherwise modules whose lemmas have no engine
  run as before.
- `sea-opt --sea-split-lemmas`: `which=main` writes the programs, each
  application lowered to `assert requires; assume ensures` and the lemmas
  erased; `which=lemma.<L>` writes L's obligation as the one program
  `@lemma.<L>`, with the module attributes and the macros it reaches;
  `which=list manifest=<file>` writes the manifest (per part `role`,
  `lemma`, `program`, `engine`, `z3_params`, `rests_on`: the lemmas the
  part applies directly; `main` also per program). The split is exact:
  the module is unsat if and only if every part is. A part written as
  text needs `--mlir-print-debuginfo` (or `--emit-bytecode`), else
  `split-lemmas.no-debuginfo`. Refusals: `split-lemmas.option`,
  `-unknown-lemma`, `-lowered` (a program lowered before),
  `-manifest-out`, `-top-level-op`, `-name-clash`. Running the parts,
  caching their results and combining the verdicts is the driver's
  (docs/guide/lemmas.md, "Lemmas as separate jobs").
- `assume.lemma-obligations` on a lowered program counts the lemmas it
  names (attribute `sea.lemmas`) with no assert left: a `lemma.<L>` part
  rests on the lemmas L applies, not on L.
- Validation. `utils/check-lemma-split.py`, an oracle for the split by
  lemma: per module and program, each part's verdict equals the verdict
  of its asserts in `sea-vc --lower --split-asserts` on the module, the
  one-query verdict equals the verdict combined from the parts, a sat part
  replays, and each part's `assume.lemma-obligations` matches its
  `rests_on`; engines are run as the manifest names them
  (test/VC/lemma-split-oracle.test, `-engines.test`). Over every lemma
  module of the tests it is a gate, `just lemma-split-gate` (about 2
  minutes): its expected OPEN and REFUSED outcomes are listed, each
  exactly, in test/VC/lemma-split-gate.expected (`--expect`); one that
  no longer occurs as listed fails, as does a REFUSED module not listed.
  Also without `--expect`, an OPEN line now names the failed part checks
  of the program (` bad: ...`), which OPEN used to hide.

### Fixes

- Expr type checker: `bvredand` and `bvredor` were typed as their
  operand's sort (a `bvredor` of a bv8 was bv8); they are bv1, as in
  SMT-LIB and z3.
- Solver boundary, n-ary terms: the z3 marshal read the first two
  arguments of Boolean `xor`, `=>`, `iff`, `=`, `bvsub`, `bvnand` /
  `bvnor` / `bvxnor` and `div` / `mod` / `rem` and dropped the rest (a
  3-argument `xor` made z3 answer sat on an unsat query), and an arity-1
  `xor` read past its arguments. Yices stopped on any arity-1 term and
  Bitwuzla refused it. z3, Yices and Bitwuzla now take the argument counts
  of one table (`include/sea/Expr/ExprArity.hh`): `and`, `or`, `xor`,
  `+`, `*`, `bvadd`, `bvmul`, `bvand`, `bvor`, `bvxor`, `concat` of one or
  more arguments (one is the argument itself, `xor` of more their parity),
  `-` of two or more, every other Boolean, comparison, numeric,
  bit-vector and array operator its sort rule's count; another count is
  the error `expr.arity` (z3 and Yices; Bitwuzla's add fails with
  `bitwuzla.encode`, message `expr.arity: ...`). The sort rules of
  `bvnand` / `bvnor` / `bvxnor` and `div` / `idiv` / `mod` / `rem` are
  binary, unary minus unary. The z3 unmarshallers read `=`, `iff` and the
  comparisons of more arguments as SMT-LIB chains, `=>` as a right fold,
  `div` as a left fold and `distinct` as pairwise `!=` (true for one
  argument); the recursive unmarshaller now reports a z3 operator it has
  no case for as `smt.unsupported` (it aborted).
- The expression API: `overlap` of a size below 1 gave a term; it is now
  the error type, as the comment of the operator says.
- `bench.py`: the wall-clock kill of a run killed only the parent sea-vc
  and left the running child of `--check-inb`, `--split-asserts` or
  `--unroll-check-cuts` behind, and so did a parent that died on its CPU
  limit. Each run is now a process group of its own: the wall-clock stop
  sends it SIGTERM (sea-vc removes its job directories) and SIGKILL 5 s
  later, and what is left of it when sea-vc ends is killed. SIGINT,
  SIGTERM and SIGHUP to `bench.py` are passed on to the running groups
  (Ctrl-C stops them as before, and a signal to `bench.py` alone now
  stops them too).
- `sea-link` (`sea-vc` / `sea-run --link`, `sea-opt sea-link`): a side
  file's module attribute other than `sea.fp_env` must be the main
  module's, same name and value (error `link.module-attr-mismatch`, naming
  both values); it was dropped silently. A side module's name is ignored.
- `sea-split-asserts` (standalone, `sea-opt`) refuses a module with
  `sea.lemma` or `sea.apply` (error `split-asserts.lemma`): an application
  after a program's last assert was cut from every part, so its `requires`
  was never checked. Lower the lemmas first (`sea-lower-lemmas`). `sea-vc
  --split-asserts` lowers them itself and was not affected.
- `sea-opt` reads text input as `sea-vc` does. An op whose location is a
  bare name (or a fused location without a file position) gets its position
  in the input file, so a file `sea-opt` writes with `--mlir-print-debuginfo`
  or `--emit-bytecode` keeps the source positions. `sea-split-lemmas` and
  `sea-split-asserts` parts then report the same `at=` as the unsplit
  module, where they used to report positions in the part file or `<stdin>`.
  With `--mlir-very-unsafe-disable-verifier-on-parsing` and no passes,
  nothing is filled; with no passes otherwise, `sea-opt` adds the pass
  `sea-input-positions`, shown as "sea-opt input step" in IR dumps and
  timings (reproducers name `sea-input-positions` and replay). A module
  with `distinct` attributes (a fused location's distinct metadata) gets
  its positions too. Warning `opt.input-positions` when the input cannot be
  matched (a `dense_resource` attribute in the module).

## 0.11.1

A patch release (docs/Release.md, "Version numbers of the 0.x preview")
with the pins of 0.11.0: LLVM/MLIR `3ef8b8cd3ba3`, z3 5.5.0, Bitwuzla
0.11.1, Yices 2.8.0 and the bundle's SeaHorn. No change to the tools. The
test `Tools/install-scripts.test` finds python3 when the build environment
has none in /usr/bin (the Homebrew build of the 0.11.0 Linux bottle failed
`check-sea` on it). Verdicts and output are those of 0.11.0.

### Changes
- Tests: `Tools/install-scripts.test` finds python3 in its bare PATH when
  there is none in /usr/bin. No change to the tools.

## 0.11.0

A minor release (docs/Release.md, "Version numbers of the 0.x preview")
with the pins of 0.10.0: LLVM/MLIR `3ef8b8cd3ba3`, z3 5.5.0, Bitwuzla
0.11.1, Yices 2.8.0 and the bundle's SeaHorn. New for users of 0.10.0:
stable loop names and `side-prefix` for the side files of
`sea-summarize-loops`; replay prints of the values the loop obligations
read; the loop write rules take offsets of any source, one claimed memory
and an `effect` over stores and memsets, with a mask for tiles with gaps;
`sea-promote-allocas` and `sea-isolate-allocas`; `--merge-witnesses`;
the range fold in `--check-inb`; lemmas in the check jobs; unrolled copies
of an assert told apart; the installed `utils/` scripts. Fixes: trivial
block arguments before lifting, the `sea.loop` in-place rule, shadow keys
under `--seam`, a z3 memout thrown into `std::terminate`.

### Changes that affect parsers of the output

Each item is described in full in its entry below.

- `sea-summarize-loops` with `sea.loop_name` or `side-prefix`: loop
  entries of the summary manifest get `name`, program entries
  `side_prefix`; a rule's `heads`, a pair program's `loops[].head` and
  the `head` of the `sea.summary.generated` tag are the loop's name
  (match them against a loop entry's `name`, else its `head`).
  Unchanged without either.
- The replay of a program `sea-summarize-loops` made (with or without
  `strip-markers`) has more `print:` lines (jsonl `print` records): per
  summarized loop, scopes `loop.<head>.init` / `.in` / `.state` / `.next`
  / `.exit.<j>`, and a tag line `<name> = <unprinted: box.all claim>`
  for a sea.box.all claim. A harness that reads every `print:` line of
  such a replay as its own selects by scope
  (`select(.scope//""|startswith("loop.")|not)`). Counter lines of such
  programs may change, since a print can keep a value alive that the
  lowering and the replay then compute (`validate: checked=`,
  `vc.assume-fold` `int-uses=`, `lambda.writes` /
  `lambda.simplify.scalar` under `--mem=lambda`); the query does not.
- `sea-lift-loops` drops trivial head arguments (every incoming value one
  value or the argument itself), so such an argument becomes an input of
  the lifted loop: `<h>@<k>` state indices after it shift down, and the
  parameter order of generated `@<program>.loop.<head>.*` declarations
  changes (inputs follow the state). Read the head's arguments in the
  lifted program. The log event `lift.loops` has a new field
  `trivial-args=<n>`.

- `--check-inb` runs `sea-range-fold` before its split (default on): the
  checks it settles have no `check-inb.part` line, so a job prints fewer
  parts and its part numbers change; a new line `check-inb.range-fold:`
  (jsonl `check-inb.range-fold`) when it folded something; `range-fold`
  in `check-inb.discharges: ... under=` and in the manifest's
  `discharge.under`; manifest fields `counters.range_folded` and
  `range_fold`. `vc.range-fold:` has two more fields, `addr=` and
  `assert-facts=`. `--check-inb-range-fold=off` gives the job of before.
- Lemma applications are numbered: `apply.<L>.<k>.requires` /
  `apply.<L>.<k>.ensures` (was `apply.<L>.requires` / `.ensures`), in
  every `name=` / `at_name` (`split-asserts.part`, `split-asserts.assumed`,
  `reach`, `replay: assert-op`, the `--split-asserts-dir` manifest) and
  in the locations of a lowered program (`sea-opt --sea-lower-lemmas`);
  inside lemma G's branch, `lemma.<G>.apply.<L>.<k>.requires`.
- `--split-asserts` on a module with lemmas: the `split-asserts.part`
  lines of the lemmas' obligations come first (they run first), so the
  part numbers on the lines are not in increasing order. The numbers,
  the manifest's `parts` and `--split-asserts-only` are unchanged.
- `--check-inb`, `--check-align` and `--check-ptr-index` on a module with
  lemmas print `assume.lemma-obligations: lemmas=<n>` and their verdict
  (was error `lemma.job`); `--check-inb` lists `lemma-obligations` in
  `check-inb.discharges: ... under=` and in the manifest's
  `discharge.under`.
- Fields added (none changed): a copy `--unroll` made of an assert in a
  loop has ` ctx=[i,...]` on its `split-asserts.part` line (after
  `conjunct=`, before `assumed=`; jsonl `ctx`, a string), on
  `check-inb.part` (after `inlined-at=`; never printed today: the bounds
  checks have no context), in the manifest's part entries (`ctx`), per
  assumed assert on `split-asserts.assumed` (` ctx=` before ` part=`;
  jsonl `at_ctx`, parallel to `at`, only when one has a context) and in
  the candidates of `vc.split-asserts-only-*`. The replay of a failing
  copy prints `replay: assert-ctx: [i,...]` (jsonl `assert_ctx` of
  `replay`), which an unrolled program's replay never printed. Asserts
  outside every loop, and so every loop-free program, print none.
- `--split-asserts`: an assert whose condition is constant true before
  the split (a literal true, `x == x`, a macro call returning true, an
  `--unroll` copy whose context settles it) now has its
  `split-asserts.part` line, `folded=split` (or `folded=part` when it
  stays a part), where it had none. `folded=` of
  `split-asserts.split` and the manifest's `counters.folded` /
  `counters.asserts` count these asserts too: `asserts` is every assert
  of the program as given plus the premise asserts the memory lowering
  made, `asserts = parts + folded`.
- `replay.original:` has a fourth `match=` value, `other-assert`: the
  original fails first, on the model's inputs, another assertion whose
  condition holds a `sea.box.all` (a counterexample of it too; exit
  status 0, was `match=no` with exit 6 and
  `vc.replay-original-mismatch`). `bench.py`'s `replay-original:` summary
  line has a field `other-assert=`.
- New line `assume.pair-iteration: program=<p> asserts=<n>` on every
  sea-vc run of a pair program of `sea-summarize-loops` (`pair=`): with
  the VC's `assume.*` lines in one query (BRUNCH_STAT
  `assume.pair-iteration-program` / `-asserts`), a job line under
  `--split-asserts` / `--check-inb`, whose `under=` (and the check-inb
  manifest's `discharge.under`) lists `pair-iteration`.
- `sea-summarize-loops` with loop write rules: each entry of a loop's
  manifest `writes.updates` has `offset_sources` and `length_sources`
  (lists of `state`, `invariant`, `nondet`, `unwritten-memory`,
  `state-memory`, `written-memory`; `[]` for a constant), and a loop
  named only in a rule over two loops (`pair=<h1>+<h2>`,
  `effect=<h1>+<h2>`) now has `writes` too.
- `sea-summarize-loops` with loop write rules: a loop's manifest `writes`
  has `memory_by` (`option`: the claimed memory `<head>@<k>`; `writes`:
  the one written memory) and `other_written` (the other memory state
  components the loop writes, a list of indices). The warning
  `summarize.write-from-state-memory` says `from another one` (was `from
  an unwritten one`): the other memory may be written now.
  The refusal `summarize.effect-other-memory` is no longer reported
  (removed; a second memory component is loop state).
- `sea-summarize-loops{effect-mask}`: the manifest's effect rule entry
  has `masked: true`, its functions the roles `effect.mask` and
  `effect.gap`, and its asserts the roles `mask` and `gap` (the gap
  assert, after the loop, with its `exit`).
- `sea-summarize-loops`: an assert the pass adds (summary obligations and
  loop write rules) for an op located by a name without a file position
  (`loc("w0")`) is located `w0:0:0`: the manifest's entry has `at:
  "w0:0:0"` (had no `at`), and sea-vc prints `at=w0:0:0` for it (was the
  position of the assert in sea-vc's input). The same for the
  `sea.instances.domain` / `sea.instances.witness` asserts of
  `sea-instantiate-assumes` at a box located by a name only (`loc("tbl")`:
  `at: "tbl:0:0"` in the instances manifest).

### Changes

- The release installs the `utils/` scripts that user workflows name, as
  `bin/sea-gen-straddle-lemmas` (lemma modules, docs/guide/lemmas.md),
  `bin/sea-fuzz-par` and `bin/sea-fuzz-driver` (fuzzing with `sea-run`,
  docs/reference/fuzzing.md) and `bin/sea-seam-trail` (the rule trail of
  `sea-vc --seam-trail`), next to `bin/sea-reduce-test`; each needs Python 3,
  standard library only. `sea-fuzz-par` and `sea-fuzz-driver` take the
  `sea-run` next to their real path, else the one on PATH (`--sea-run`
  overrides; a missing one is a one-line error). The guides, the reference and the `--agent` texts
  of sea-vc, sea-run and sea-reduce name the installed commands, and say
  "in a source checkout" for the scripts that are not installed
  (benchmarks, the comparisons of builds and lowerings, the fuzzers of
  sea-mlir itself, the gates). `just release-check` fails when an
  installed script is missing, and runs each one (docs/Release.md, "What
  is installed").
- `sea-summarize-loops`: side files that survive edits and mutants. A
  loop named by `sea.loop_name = "<name>"` on its head's terminator
  (`[A-Za-z_][A-Za-z0-9_]*`; kept by `sea-lift-loops` and by the
  canonicalizer's block merge) is named by it instead of its head id: in
  the generated declarations (`@<program>.loop.<name>.<role>`), the pair
  programs and the rule options (`footprint=<name>`, ...), so adding a
  block before the loop keeps them. `side-prefix=<program>=<prefix>,...`
  names the declarations of `<program>` `@<prefix>.loop.<name>.<role>`,
  so a mutant of another name links the original's side file unchanged.
  Errors `summarize.loop-name`, `summarize.loop-name-clash` (two loops of
  one name), `summarize.side-prefix`; warning
  `summarize.loop-name-ignored`; the output keeps a `sea.loop_name` only
  on a `sea.loop`'s head. Two loops of one name (a head id too) that a
  rule option names are refused, `summarize.rule-head` (was: the option
  silently took the last of them). The manifest records a loop's `name`
  and a program's `side_prefix` when given. Without the attribute and the
  option, names and output are unchanged (docs/design/PureLoops.md,
  "Loop names").
- `sea-summarize-loops` prints the values its obligations read, so the
  replay of a failing step shows the successor state and that of a
  failing Post the exit values, without hand-written `sea.print`s:
  strong prints in scopes `loop.<head>.<what>` (`<head>` the loop's
  `sea.loop_name`, else its head id, else `#<index>`): `init` (the initial state) and `in` (the inputs) before
  `sea.summary.init`, `state` (the fresh state), `next` (the values
  `loop.next` passes) and `exit.<j>` (the values of `loop.exit j`), the
  last two as soon as the values are defined in the terminator's block,
  before the loop rules' asserts there. Each value is named by its block
  argument's NameLoc, else by its position; only integer, address,
  pointer and struct values are printed (memories are not), and a
  sea.box.all claim (or an and / or tree over one) gets a tag line
  instead (`sea::mayPrintStrong`). The query is byte-identical without
  them. They stay in the plain
  obligation program of `strip-markers=true`. Closes PureLoops.md O4
  (docs/design/PureLoops.md, "Replay prints").
- `sea-promote-allocas` / `sea-isolate-allocas`: an object kept for a
  reason that only says it is an array (`size`, `range-op`, `box-body`,
  `symbolic-offset`; such as the tiles a loop rule claims) no longer
  warns `promote.kept-<reason>` / `isolate.kept-<reason>`; it is counted
  on the `promote.kept:` / `isolate.kept:` lines as before and logged as
  `promote.kept-array` / `isolate.kept-array` (level 2). An object that
  also has another reason warns on the first such one, with `(counted as
  <reason>)` (was: the counted reason's warning only, so an out-of-bounds
  read of a memset buffer warned `range-op`); a size that is not a
  constant no longer stops the check, so its object's other reasons are
  found (the counted reason may now be `loop-op`, which ranks before
  `size`). `isolate.kept-symbolic-offset` stays a warning
  while `symbolic-offsets` is off (docs/design/PromoteAllocas.md, section
  1).
- `sea-vc --merge-witnesses` (off by default): `sea.box.all` indices in
  witness form (the bound in the claim, no assume) and the new pass
  `sea-merge-witnesses`: nondets whose values reach only assert
  conditions share one nondet per type (never two in one conjunct), and
  `ptr.add(ptr.add(p, o), w)` is re-indexed to `ptr.add(p, c)`,
  w = c - o, p the deepest base the class's chains over one object
  share. Exact for the safety query; not run with the jobs that assume
  or drop asserts (warning `vc.merge-witnesses-job`, also with
  `--ptr-companion=check` and `--seam-check-inb-premise`); new line
  `vc.merge-witnesses:`, `vc.box-all` `witness=` with the flag. The pair
  program of a loop with 256 writes per iteration: DAG 144483 -> 11107,
  unknown at 300 s -> unsat, z3 solve time 2.6 s. `sea-split-asserts`
  refuses a merged program (`split-asserts.merged-witnesses`).
  docs/design/WitnessMerge.md.
- `--merge-witnesses` sets `--box-all-expand=0` unless `--box-all-expand`
  is given (an expanded claim leaves no index to merge), and is listed in
  `--help`.
- `--replay-original` accepts a counterexample whose original run fails
  first a claim over a box other than the lowered program's failing one:
  the lowering checks each `sea.box.all` at one index, the original
  evaluates it whole and can fail it earlier on the same inputs
  (`match=other-assert`, exit status 0). A mismatch at any other
  assertion is still exit 6.
- Shadow ranges that start before their object: pair keys do not wrap,
  so a memset / memmove / memhavoc / fill / box.set of a pointer-keyed
  shadow memory from `buf - 1` covers none of buf's first cells (by
  design; sea-run counts it in `interp.shadow-outside`). The VC lowering
  now warns `shadow.range-before-object` when the start offset is a
  negative constant, and `sea-vc --lower --check-shadow-start` (hidden
  option) is a job of its own that asserts, before each such operation,
  that its length is 0, its start is at or after its object's base, or
  its start cell is in its object (so it flags exactly the starts sea-run
  counts outside; asserts named `sea.shadow.start`, the program's asserts
  dropped).
  docs/design/ShadowMemories.md, "Ranges that start before their object".
- `--check-inb` settles most bounds checks before any part exists:
  `sea-range-fold` now runs on the program with every check, after the
  job's lowering, with the earlier checks as facts (exact: an execution
  past a check passed it), and folds a pointer's null test when its
  offset's range keeps base + offset from wrapping to 0. On a program of
  5,608 checks with assumed offsets the job made 2,605 parts (3 GB, about
  400 s before the first ran); now none, in 1 s. The answer names
  `range-fold` in `under=`, and a fold that used an `nsw` / `nuw` flag
  makes it rest on the flag (counted, `wrap-flags=`; the VC encoding
  wraps). `--check-inb-range-fold=check` is the paranoid job of those
  folds, under the flags (one part per fold: slow on large programs),
  `=off` turns the fold off; the `--check-inb-*` options now need
  `--check-inb`
  (docs/design/CheckInb.md, "Range fold"). `sea-range-fold` itself takes
  dominating asserts as facts and folds `sea.addr.cmp` (also under
  `--lower --range-fold=on`); its `mode=check` keeps an assert whose fact
  a fold used, as an assume, and `keep-asserts=true` keeps all.
- `--check-inb`, `--split-asserts` and the other part jobs remove their
  temporary job directory (and the staging sibling of `--check-inb-dir` /
  `--split-asserts-dir`) also on SIGINT, SIGTERM and SIGHUP, after
  killing the running part, and before sea-vc's fatal exits (the
  `--mem-limit` hit, a z3 memout, a `--max-rss` / `--max-nodes` budget);
  a run killed by a signal left gigabytes of parts in `$TMPDIR`. The same
  holds for a round of `--unroll-check-cuts`: its process is killed and
  its three temporary files removed (it ran on, orphaned). A signal
  inherited as ignored stays ignored; SIGKILL still leaves the directory
  (docs/design/CheckInb.md, "The manifest").
- A pair program of `sea-summarize-loops` (`pair=`) carries
  `sea.pair_iteration = {program, asserts}`, and sea-vc prints
  `assume.pair-iteration: program=<p> asserts=<n>` on every run of it:
  its unsat holds only when the `n` asserts of the iteration program it
  assumes hold, and which ones depends on the other rules of the run
  (pair alone: `sea.loop.rank`; with effect also `sea.loop.within` /
  `.tile` / `.count`). Before, only the manifest's `rests_on` said so
  (docs/design/LoopWriteRules.md, section 6).
- `link.signature-mismatch` prints both signatures: `@<f> of side file
  '<file>' has the signature <found>, expected <sig> as the declaration
  at <loc>` (was `has another signature than at <loc>`). The text of
  `vc.box-set-symbolic` names what is accepted: `--mem=lambda` for any
  set, and under `--seam` a shadow memory rooted at `sea.mem.const ...
  shadow` or `sea.mem.nondet ... shadow`, or a data memory of the exact
  layout (not keyed) with an index of at least 64 bits (it advised only
  a constant shadow root). A memory
  argument of a `sea.func` already gets the verifier's message
  (arguments and results must be signless integers); the parse error
  `expected '->'` comes from a type that does not parse.
- Documented: z3 can stop seconds past `--timeout` (its timeout is a
  flag it polls; after the deadline its QF_BV tactic still builds and
  frees the SAT solver's model converter terms, about 3.5 s on a 1 GB
  clause database, 130.8 s seen at `--timeout=120`); an external
  `timeout` around sea-vc needs a margin (docs/reference/limitations.md,
  "Running").
- `--split-asserts` marks the program's asserts before the lowering's
  first fold (sccp), not after the memory lowering, so every assert of
  the program as given has a `split-asserts.part` line and is
  selectable by `--split-asserts-only`, also one the lowering folds to
  true before the split (a literal true, `x == x`, a macro call
  returning true, an unrolled copy whose context settles it: before,
  no line, and `--split-asserts-only` on it gave
  `vc.split-asserts-only-none`). The parts and their queries are
  unchanged: the marks are removed before the split
  (docs/design/RecoverAsserts.md, "Checking one assert").

- `--split-asserts` tells apart the copies `--unroll` makes of one assert
  (an application `apply.<L>.<k>.requires` in a loop, or any assert in
  a loop), which share `at=`, `inlined-at=` and `name=`: sea-unroll
  records each copy's context on the assert (`sea.assert_ctx`), the part
  line prints it (`ctx=[3,0]`, the context text of `nondet:` lines), and
  `--split-asserts-only` takes it as a field, e.g.
  `--split-asserts-only="name=apply.f.0.requires ctx=[3]"`; a name alone
  still matches every copy (error `vc.split-asserts-only-ambiguous`, the
  candidates listed with their `ctx=`). The context of iteration i is the
  same for every bound above i; part numbers are not. No query changes:
  the lowering merges no identical blocks (sea-canonicalize simplifies
  regions at level normal; MLIR merges blocks only at aggressive), and
  cse leaves asserts and branches alone (docs/design/Unroll.md, "Names";
  docs/design/RecoverAsserts.md, "Checking one assert").

- `sea-lower-lemmas` names each application of a lemma L
  `apply.<L>.<k>`, k its index among L's applications in program order
  (the program's own, or one lemma body's), from 0. Before, every
  application of L had the same names, so `--split-asserts-only=name=`
  could not select one and the part lines did not tell them apart
  (docs/design/Lemmas.md, "Lowering").
- `--split-asserts` runs the parts of lemma obligations first, then the
  others, each group in part order: a false lemma is the first `sat`
  line instead of the last, and `--split-asserts-max-time` skips the
  program's parts before any lemma's (docs/design/Lemmas.md, "sea-vc").
- Lemmas in the jobs that drop the program's asserts: `--check-inb`,
  `--check-align` and `--check-ptr-index` accept a module with lemmas.
  Each application is assumed as `requires => ensures`
  (`sea-lower-lemmas{mode=assume-implication}`, new; the assume is named
  `apply.<L>.<k>.implication`), no obligation is
  checked, and the answer rests on the obligations
  (`assume.lemma-obligations`), which the program's own run checks
  (docs/design/Lemmas.md, "Jobs that drop the program's asserts").
  `--recover-asserts` still refuses lemmas, and the three jobs refuse a
  program whose lemmas were lowered before (`sea.lemmas`), `lemma.job`.
- The loop write rule `effect` (`sea-summarize-loops`) applies to loops
  lifted by `sea-lift-loops`, whose exit passes the written memory
  through a body block argument (`^e(%x): sea.loop.exit j(%x)`); it
  refused every such loop with `summarize.effect-exit-writes`. The
  forwarded value must be the head's memory argument on every edge, with
  no consumer of it or of a forwarding block argument, other than the
  forwarding edges, reaching the exit's block (refused otherwise, as
  before). docs/guide/loop-rules.md, "Loops of a CFG program": run
  `canonicalize` before `sea-lift-loops`, and after it for an effect over
  two loops.
- New pass `sea-opt --sea-promote-allocas` (opt-in, not in `sea-vc`):
  a stack object (`sea.alloca`) whose pointer is only loaded from and
  stored to whole, at constant offsets, becomes `seaimp.var`s, one per
  slot; `sea-lower-seaimp` then makes them SSA values. A loop counter
  kept in such a cell becomes an integer state component of the lifted
  loop, so the loop write rules apply to it. Per program it prints
  `promote: program=<p> objects=<n> promoted=<n> kept=<n> slots=<n>` and
  `promote.kept: program=<p> reason=<r> count=<n>`, and warns
  `promote.kept-<reason>` per kept object (docs/design/PromoteAllocas.md;
  docs/guide/loop-rules.md, "Loops of a CFG program").
- New pass `sea-opt --sea-isolate-allocas` (opt-in, not in `sea-vc`): a
  stack object that passes the escape check of `sea-promote-allocas`,
  without its slot conditions (any integer loads and stores, overlapping
  widths), moves into a memory of its own, a `seaimp` region variable
  that `sea-lower-seaimp` makes a memory chain. A loop that writes such a
  scratch array beside the memory its claims are about then writes two
  memories, and the loop write rules take the claimed one by
  `<rule>=<head>@<k>`. Objects accessed at offsets that are not constants
  only with `symbolic-offsets=true` (off by default: answers then rest on
  the program's own `--check-inb` for those accesses too). Per program it
  prints `isolate: program=<p> objects=<n> isolated=<n> kept=<n>
  memories=<n> symbolic=<n>` and `isolate.kept: program=<p> reason=<r>
  count=<n>`, and warns `isolate.kept-<reason>` per kept object
  (docs/design/PromoteAllocas.md, section 6).
- The loop write rules `distinct`, `effect` and `pair` take writes whose
  offset or length is not a function of the loop state: an offset loaded
  from a table (an `ins` memory), a nondet of the body, a load of memory.
  They refused such writes (`summarize.write-not-state`, removed); their
  theorems quantify over every state, nondet value and memory of an
  iteration, so the refusal guarded nothing (docs/design/LoopWriteRules.md,
  section 3, "Offsets of any source"). The manifest records each write's
  sources; an offset or length read from a memory the loop carries as
  state, written or not, is arbitrary in the obligation programs (an
  obligation may fail on a correct loop) and warned about,
  `summarize.write-from-state-memory`. A table's contract is a
  `sea.box.all` assume before the loop, instantiated by
  `sea-instantiate-assumes` after `canonicalize` (docs/guide/loop-rules.md,
  "Offsets from a table, a nondet or memory").
- The loop write rules take a loop that writes several memories: a rule
  names the memory it is about by its state component index,
  `<rule>=<head>@<k>` (`pair=<h1>@<k1>+<h2>@<k2>` for two loops), and
  every other memory component is loop state, havocked by the summary
  like any state. No automatic choice: a loop that writes two memories
  and names none is still refused (`summarize.write-memories`, whose
  message now says how to name one); a bad index, or two indices for one
  loop, is `summarize.rule-memory`. The refusal
  `summarize.effect-other-memory` is removed: Lemma E and Theorem E-k
  are about the written memory's projection of any state type. For an
  effect over two loops, the second loop's other memories must be
  defined before the first loop (`summarize.pair-operands`, as its
  integer state). docs/design/LoopWriteRules.md, section 3, "The claimed
  memory"; docs/guide/loop-rules.md, "A loop that writes two memories".
- The loop write rule `effect` (one loop and two loops) takes loops that
  write with `sea.store`s of integers and with `sea.memset`s of any
  length; it took memsets of a constant length only. A loop that writes
  fewer bytes than its tile (an `i16` store into a 4-byte tile) now fails
  `sea.loop.value` instead of being refused; for a stored word the value
  function gives its bytes, little-endian. Still refused,
  `summarize.effect-write-op`: memmove, memhavoc, `sea.mem.fill`,
  `sea.box.set` and pointer stores (the message names what is taken).
  The rule's `hclean` premise rests on sea-bed's `tile_effect_noPtr`:
  with no pointer store in the program no memory a run reaches holds a
  pointer piece (sea-bed's `Prog.reaches_noPtr`; its instantiation with
  the loop's body is argued)
  (docs/design/LoopWriteRules.md, section 4.2; docs/guide/loop-rules.md,
  "effect, one loop").
- New loop write rule `effect-mask=<h>[@k]` (one loop): the effect of a
  loop whose tiles have gaps, rows of width `w` at a pitch `P > w`. Two
  more declarations, `@<program>.loop.<head>.effect.mask` (offset,
  integer inputs -> i1: the offsets the loop writes) and `.effect.gap`
  (offset, integer inputs -> i8: what the others hold before the loop); asserts `sea.loop.mask`
  after each write (every byte written is at a masked offset), the value
  assert on masked offsets only, and, after the loop at each exit,
  `sea.loop.gap` (the unmasked offsets of the written range hold `gap` in
  the loop's initial memory). The memory after the loop is the box.set of
  `value` on masked offsets and `gap` on the others. `instrument-only`
  adds the mask and value asserts only. `effect-mask=<h1>+<h2>` is
  refused, `summarize.effect-mask-loops`. Behind it: sea-bed's
  `masked_tile_effect` (`_noPtr`, `_shadow`); the step from the gap
  assert over Post_j's exit values to the exit a run takes is argued, as
  the effect's refinement (docs/design/LoopWriteRules.md, section 4.2,
  "Masked tiles"; docs/guide/loop-rules.md, "effect with a mask").

### Docs

- docs/guide/loop-rules.md: `--merge-witnesses` for the iteration and
  pair programs of loops with many writes per iteration (why: one index
  per claim makes K x m range tests), and an end-to-end recipe for a CFG
  program (lift, rules, instances, the four sea-vc runs, `--split-asserts`
  on sat, `pair=<h>` alone for write-once controls), run by
  test/Docs/loop-rules.test.
- docs/design/LoopWriteRules.md, section 4.2: the D8 argument behind the
  effect rule's `hclean` cites sea-bed's deep-embedding theorems
  (`Prog.reaches_noPtr`, `Prog.loopBody_step`, `Prog.loop_head_noPtr`),
  which prove that a program without a pointer store keeps every memory
  a run reaches free of pointer pieces; D8's refusal and sea-bed's
  `Prog.noPtrOps` are the same condition. Still argued: the
  instantiation of `tile_effect_noPtr` with a deep loop body, and that
  D8 implies `noPtrOps` on the imported program.
- docs/design/LoopWriteRules.md, docs/trust/formal.md: sea-bed now
  proves `tile_effect`, `tile_effect_noPtr` and `tile_effect_shadow` in
  `SeaBed.Shallow.LoopWriteMask`, as the masked forms with a mask that
  selects every offset (names and statements unchanged); the docs name
  that module and link its file. `setRun_tile_step` is gone from
  sea-bed and from the list of proved theorems.

### Fixes

- `sea-lift-loops` drops trivial block arguments before lifting: an
  argument whose incoming values are all one value or the argument itself
  (a loop head's argument that the back edge passes back unchanged) is
  that value. Before, a memory the loop only reads but that the CFG
  threads through the head stayed a state component of the lifted loop
  (`canonicalize` keeps such an argument when it has uses), so the loop
  rules labelled offsets loaded from it `state-memory` (warning
  `summarize.write-from-state-memory`) and `sea.loop.within` /
  `sea.pair.disjoint` could fail on a correct loop, which then read an
  arbitrary memory. Exact; loop-closed form is kept (an exit argument
  that carries a value out of its loop stays), and so is a memory
  argument whose drop would break the sea.loop memory rules for an input
  (an update of it in the loop, or before the loop on a path into it; an
  update on a path that never reaches the loop, such as an error branch,
  does not keep it). The log event `lift.loops` has a field
  `trivial-args=<n>`. Lifted loops of such programs have fewer state
  components and more inputs (see the parser item above).
- `sea-summarize-loops`: the rule asserts of writes located by distinct
  names without a file position (`loc("store.h0.p0")`) had one manifest
  key, `- name=sea.loop.within`, and warned
  `summarize.manifest-ambiguous`; each now has the position
  `<name>:0:0`, which the manifest and sea-vc report alike
  (docs/design/LoopWriteRules.md, section 6).
- The `sea.loop` verifier now checks Memory.md's in-place rule on the
  body: a version that an `inplace` update consumes has no other consumer
  on its path, block arguments that a branch binds to it included. Before,
  only the operands of `loop.next` / `loop.exit` were checked (last
  version), so `sea.memset %m ... inplace` then `cond_br %c, ^e(%m),
  ^e(%m)` (a written memory under its old name), an in-place update of
  `%m` in a block a branch had passed `%m` into, a nested loop on `%m`
  after an in-place update of it, or a nested loop that updates `%m` in
  place (its head argument) followed by a branch that forwards `%m`,
  verified. A nested loop's `iter` operand counts as an in-place update
  when its body updates the head argument in place, and the nested loop's
  result is an alias of the operand when its body passes the head argument
  unchanged to `loop.exit`, also through `loop.next` (an in-place update
  of the result and a stale use of the operand conflict). Such IR is now
  refused (`... and one of them updates it in place`). Plain consumers may
  still share a version (a persistent fork); the last-version rule of
  `loop.next` / `loop.exit` is unchanged. `sea-lift-loops` lifts a clone
  first and checks every sea.loop it makes with the verifier's memory
  check; a nest that breaks a rule stays a CFG nest
  (`lift.memory-linearity`, the warning names the rule and the op);
  before, it lifted it.
- `sea-vc --seam`: pair keys of shadow memories at a pointer added to a
  row pointer, (a + r) + i, are pair keys again: the key's base p + (0 -
  off(p)) kept r + i + (0 - (r + i)) (p's summands flat, off(p) one sum),
  so every in-test of such a key was a 2w + 1-bit compare. A summand
  0 - x with x a sum now cancels against x's summands among the others
  (new rule labels `add.cancel-neg-sum`, `ptrindex.cancel-neg-sum`; exact,
  under `--seam-cancel-neg`; pairKey's reading of a key base cancels both
  forms regardless of the switch, as it did the plain form). The source key of a read through a copy
  between pair-keyed memories, concat(B_s, S + (X - Y)), is concat(B_s,
  X) when S = Y and otherwise has X - Y = zext(x) - zext(y) as zext(x - y)
  with the summands x and y share dropped (`shadow.key-copy-diff`, exact
  where the key is read, under `--seam-shadow-key-copy`). Queries with
  these shapes change; on test/VC/Inputs/shadow-sum.py `--nested` the VC
  equals the flat program's (M = 48, L = 16: 3,065 -> 2,679 DAG nodes,
  Debug solve time 1.8 -> 0.06 s). Derivations:
  `utils/derive-shadow-keys.py` (docs/design/ShadowMemories.md, 3.6).

- `sea-vc` under `--mem-limit` (or `--z3-param=memory_max_size`) could
  abort (`terminate called after throwing an instance of
  'out_of_memory_error'`, a crash report, status 134) instead of ending
  as `result: unknown`, `mem-limit: hit`, status 3. z3 runs out of memory
  in its SAT tactic, and the SAT solver's destructor allocates while it
  unwinds; z3 throws again from that destructor, past its API, into
  `std::terminate`. sea-vc now takes the memory-limit outcome there too
  (job directories removed; under `memory_max_size` alone, `result:
  unknown` with the memout warning, as a memout in a check); any other
  exception still aborts.

## 0.10.0

A minor release (docs/Release.md, "Version numbers of the 0.x preview")
with the pins of 0.9.x: LLVM/MLIR `3ef8b8cd3ba3`, z3 5.5.0, Bitwuzla
0.11.1, Yices 2.8.0 and the bundle's SeaHorn. New for users of 0.9.2:

- Loop summaries as a separate stage: `sea-summarize-loops{strip-markers=true
  manifest=<file>}` writes a plain obligation program that `sea-vc` reads
  as any program, and a JSON manifest (version 2) of the roles of its
  asserts and sites; `generate=inv|inv-post` declares the loops' `inv` /
  `post` functions, defined by `--link` side files of `sea.func` macros
  (new: `sea.func`, `sea.call`, declarations, `sea-inline-calls`).
- The loop write rules `footprint=`, `distinct=`, `effect=` and `pair=`,
  on one loop and on two loops, also on a pointer-indexed shadow written
  memory; `instrument-only=true` for bounded runs.
- Arbitrary shadow memories, `sea.mem.nondet ... shadow`; a loop whose
  state holds a shadow memory is summarized.
- `sea-instantiate-assumes`: a `sea.box.all` precondition over an input
  memory becomes its instances at the cells the program reads, each
  labeled `complete` or `incomplete` in a manifest.
- Lemmas: `sea.lemma` and `sea.apply`, with the lemmas' obligations
  checked in the same `sea-vc` run.
- `--split-asserts`: assert names on the part lines, a line for every
  assert (folded ones too), `--split-asserts-only=<selector>` to check
  one assert, and the assumed asserts named in `split-asserts.assumed`.
- Cover goals, `sea.cover`; `--reach=<kinds>` (`checks`, `blocks`,
  `failures`, `covers`, `all`) and `--reach-only=<selector>`.
- `--mem-limit`: a fault at the limit ends the run as the memory limit
  instead of LLVM's crash report, and a Yices out-of-memory as the memory
  limit instead of a failed part; `--check-inb` and
  `--split-asserts` make one part at a time, so their memory no longer
  grows with the number of checks.
- `--summarize-loops` refusals carry the kinds
  `vc.summarize-loops-config` and `vc.summarize-loops-job`; the summary
  manifest names inputs and exit values.

Verdicts change (below, "Verdict changes"): a loop with a shadow memory
in its state is summarized instead of refused; a `sea.box.set` of a
pointer-indexed shadow memory no longer wraps its offset, in the VC as
in the interpreter; and a replay that reaches the interpreter's step
limit is `vc.replay-impossible`.

### Changes that affect parsers of the output

Each item is described in full in its entry below.

- `split-asserts.part` lines: ` name=<name>` between `at=` (and its
  ` inlined-at=`) and `assumed=` when the assert's location has a name
  (jsonl `at_name`). Every assert has a part line: an assert settled
  before the solver has `result=unsat status=0`, no time, and
  ` folded=part` or ` folded=split`; a `folded=split` line has no
  `assumed=` and is numbered after the parts. A part skipped by
  `--split-asserts-max-time` / `--check-inb-max-time` has a line with
  `result=skipped reason=max-time` and no status or time.
  `split-asserts.parts:` still counts the parts run only.
- `--split-asserts`: a part's `nondet:`, `memread:` and `print:` model
  lines are in the job's output, after its part line, each ending in
  ` part=<i>` (jsonl field `part`).
- `split-asserts.assumed:` (`--split-asserts-log`): after each location
  (and ` inlined-at=`), ` name=<name>` when the location has a name and
  ` part=<j>`; jsonl arrays `at_name` and `parts`.
- `--smt2` / `--terms` (text format): every statistic and info line is
  on stderr; stdout is only the query. `--format=jsonl` is unchanged.
- `reach.config: kind=` lists the selected kinds, e.g.
  `kind=checks,failures` under `--reach-failures` (was `kind=checks`).
  `--reach` alone is `checks,covers`: the same output on a program
  without covers; with covers, the covers are targets too
  (`op=sea.cover`). With several kinds, an id repeated across kinds gets
  `#<n>`. New line `covers: ignored=<n>` when covers are erased.
- `sea-run --reach-targets` alone is `checks,covers`. `sea-run
  --fuzz-reachable` reads the block lines of a `sea-vc --reach` output
  whose kinds include `blocks` and skips check targets; an output of
  kinds `failures` or `covers` is refused.
- `--mem-limit`: new lines `mem-limit-fault: SIGSEGV` and
  `mem-limit-solver: yices`; `mem-limit-phase:` can be `check-inb` or
  `split-asserts`. A Yices out-of-memory in a `--check-inb` part was a
  failed part (Yices exit 16); it is now the memory limit, `result:
  unknown`.
- A `sat` whose replay reaches the interpreter step limit is error
  `vc.replay-impossible`, `result: unknown`, exit 1 (was
  `vc.replay-no-failure`, exit 2).
- `sea-run`, `sea-vc` and `sea-seam-export` refuse a top-level op other
  than `sea.program` / `sea.func`, error `input.top-level-op`, exit 1
  (such ops were skipped).
- `sea-summarize-loops` is a module pass:
  `builtin.module(sea.program(sea-summarize-loops))` is an error.
- `sea-vc --summarize-loops` refusals: kinds `vc.summarize-loops-config`
  and `vc.summarize-loops-job` (was an untagged error).
- New lines only for new features: `link:`, `lemmas:`,
  `assume.lemma-obligations:`, `split-asserts.only:`, `cover:` (sea-run).

### Verdict changes

- `sea-vc --lower --summarize-loops` summarizes a loop whose state (or a
  post exit's values) holds a shadow memory: the iteration starts from an
  arbitrary shadow memory (below). Such a loop was refused,
  `summarize.shadow-state`, and kept its CFG path (unrolled with
  `--unroll`, `vc.loop-unlowered` without). A memory that is shadow on
  some runs and data on others is still refused with that kind. A
  havocked shadow memory alone no longer triggers
  `summarize.mem-pointer-pieces` (a shadow cell holds no pointer). A
  loop with a shadow state before a `pair=<h>` loop is now summarized in
  the pair program's prefix (it was `summarize.pair-prefix-loop`). An
  `instrument-only` P' (the write-once memory W of `pair=<h>` in the
  loop's state) is now summarized by `sea-vc --lower --summarize-loops`
  instead of refused: W starts the iteration arbitrary, so
  `sea.loop.once` may fail there, like any sat of a summary
  `summary-cex: unconfirmed` (exit 10); confirm by unrolling.

- A `sea.box.set` of a pointer-indexed shadow memory expanded into stores
  (`--lower`, and `--seam --seam-box-set=symbolic`) stepped its cells
  through `ptr.add`, which wraps the offset mod 2^w, while the
  interpreter's cells (obj, off + stride*t) do not wrap: a run from an
  offset near 2^w wrote the object's first cells in the VC only. Such
  programs could be `unsat` where `sea-run` fails the assert, or `sat`
  where it does not (the replay of the lowered program confirmed the
  wrong sat: it runs the same stores). The expansion now runs
  after `sea-lower-shadow`, over the pair keys, and agrees with the
  interpreter (test/VC/box-set/pair-wrap.mlir). `sea-opt
  --sea-expand-box-set` alone refuses such a set,
  `box-set.shadow-pointer-expand`. The expansions of `sea.mem.fill`,
  memset, memmove and wide accesses already ran over the keys.
- `--seam` (default `--seam-box-set=all`) no longer expands a
  constant-count `sea.box.set` of a pointer-indexed shadow memory: it is
  the mgen term over pair keys. Where a cell's offset off(p) + stride*t
  reaches 2^w the verdict now follows the interpreter (the expansion of
  the previous release wrapped the offset: an `unsat` there can now be
  `sat`, and the reverse).
- A `sat` whose replay reaches the interpreter step limit (for example in a
  `sea.box.set` of many cells, below the 2^20-cell limit) is error
  `vc.replay-impossible`, `result: unknown`, exit 1; it was
  `vc.replay-no-failure`, exit 2. A value mismatch in the run before the
  cut-off is still `vc.replay-mismatch`.

### New
- The loop write rules (`sea-summarize-loops` `footprint=`, `distinct=`,
  `effect=` of one and two loops, `pair=` of one and two loops,
  `instrument-only=true`) take a pointer-indexed shadow written memory of
  bytes (docs/design/LoopWriteRules.md, section 4.5); it was refused,
  `summarize.write-memory-kind` (or `summarize.shadow-state` for a shadow
  state). `sea.loop.within` compares the update's keys with the tile's,
  without wrap; the effect asserts that every tile stays below offset
  2^64, `sea.loop.nowrap` (manifest role `nowrap`; two loops: both tiles
  of a round at L1's `loop.next`); the pair program's fresh states are
  arbitrary shadow memories. A rule obligation program (iteration or
  pair program) lists its own `--check-inb` in `rests_on` exactly when it
  accesses a data memory; with shadow accesses only, none.
  Address-indexed, keyed and word-layout shadow memories stay
  `summarize.write-memory-kind`. Derivations
  `utils/derive-loop-shadow.py`.
- Arbitrary shadow memories: `sea.mem.nondet "<name>" [<site>] shadow`
  starts a shadow memory whose every cell (any object and offset, null and
  freed objects included, or any address) is arbitrary, under the contract
  of `sea.mem.const ... shadow`: no bounds check in `sea-run`, no A-INB
  condition, nothing in `seam.premises`, no `--check-inb` check. Its cells
  are inputs of `sea-run` (`<site>@<object>+<offset>`) and are replayed
  from the model in every encoding (arrays, `--seam`, `--mem=lambda`);
  `--replay-original` maps them through the placement. Refused by
  `sea-erase-mem-ssa` (`erase-mem-ssa.unsupported`),
  `sea-instantiate-assumes` (`instances.memory-form`) and
  `sea-seam-export` (docs/design/ShadowMemories.md, section 11).
- Cover goals: `sea.cover %c` (located and named like an assert) changes
  nothing in a run and never changes a verdict. Under `sea-vc --reach` it
  is a target, `op=sea.cover`, reachable iff an execution reaches it with
  every earlier assume holding and `%c` = 1 (`sea-split-covers` makes it a
  branch to its reach-site marker); model runs, `--reach-corpus`,
  `--reach-fuzz`, witnesses, R_T and the `--seam` in-object replay treat
  it like the other targets, and a run that reaches it with `%c` = 0 does
  not count. Without the kind `covers`, sea-vc erases every cover first
  and prints `covers: ignored=<n>`; a cover the lowering erased is warning
  `vc.reach-cover-erased`. `sea-run` prints `cover: <where> hits=<n>` for
  each cover a run reached with `%c` = 1. Passes that cannot carry a cover
  refuse it: `split-asserts.cover`, `sea-sink-assumes.cover`,
  `summarize.cover` (the loop is kept), `vc.cover-op` (the VC and
  `sea-seam-export`); `sea-prune-edges` keeps the edges to a cover.
- `sea-vc --reach=<kinds>`: a comma list of `checks`, `blocks`,
  `failures` (`--reach-failures` is an alias), `covers` and `all`;
  `--reach` alone is `checks,covers`, the same output as before on a
  program without covers. `sea-run --reach-targets=<kinds>` takes
  `checks`, `blocks` and `covers`. `sea-opt --sea-reach-target` takes the
  kinds in `kind=`.
- `sea-vc --reach-only=<selector>` (repeatable): only the targets the
  selector matches are queried and reported (`name=`, `at=`,
  `inlined-at=`, `site=`, `id=`, the syntax of `--split-asserts-only`);
  `reach.config` has `only=<n>/<m>`; no match is `vc.reach-only-none`.
- Lemmas (docs/design/Lemmas.md): `sea.lemma @L` with `requires`, `body`
  and `ensures` regions over integer arguments, and `sea.apply @L(t)`, an
  explicit instantiation (`assert requires(t); assume ensures(t)`). A
  lemma's obligation (`assume requires; body; assert ensures`) is a
  branch of every program (`sea-lower-lemmas`, run by `sea-vc` first), so
  one `sea-vc` run checks the program and every lemma; under
  `--split-asserts` each assert of a lemma is a part named
  `lemma.<L>.<label>`, run with the lemma's `z3_params`. The body guides
  the proof (asserts, case splits, applications of other lemmas); the
  apply graph must be acyclic (`lemma.cycle`). `sea-run` evaluates
  requires and ensures at each application: new status `lemma-violated`
  (`fuzz.lemma-violated` under `--fuzz`). New `sea-vc` line `lemmas:`.
  `sea-vc --reach` takes lemmas: its targets include the obligation
  branches (an unreachable `lemma.<L>.ensures` is a vacuous lemma), and
  its unreachable answers rest on the obligations, the new line
  `assume.lemma-obligations: lemmas=<n>`, also printed for a lowered
  program whose obligation asserts are gone (an R_T of
  `--reach-programs`). The verifier reserves the guide labels the
  lowering uses (`lemma.label`).
- The straddle fact of `sea-instantiate-assumes` (the terms of a load of
  L bytes cover every entry of w bytes it touches in the domain) is
  checked at 64 bits by lemma modules: `utils/gen-straddle-lemmas.py`
  writes the guided proof for one (w, L), `utils/check-straddle-lemmas.py`
  checks the table w <= 8, L <= 16 (a gate, not in check-sea). A load
  outside the table labels its assumption `incomplete`, new reason
  `straddle-unchecked` (it was `complete` with no check of the fact).
- `sea-instantiate-assumes` (sea-opt, `manifest=<file>` required): a
  `sea.box.all` assumption over a root input memory (a precondition, which
  `sea-vc` refuses, `box-all.use-assume`) becomes its instances at the
  cells the program reads: one fresh prophecy index per load, pinned to
  the load's entry, and the body assumed at each index in the box. Memory
  forms: entries of w bytes of a byte data memory, keyed cells and cells
  of an address-indexed memory; a load that straddles entries reads each.
  An unsat of the output proves the source; the JSON manifest labels each
  assumption `complete` (a sat is a run of the source once the witness
  assert (`@<p>.pre.<tag>.witness` at an arbitrary index) and the domain
  assert are proved; manifest `rests_on`) or
  `incomplete` with the reasons (a cross-cell box, a range read, an
  unchained pointer, several preconditions on one memory, ...). Refused,
  with a warning and the box left in place: a load that may run more than
  once (`instances.load-in-loop`), a box not from 0 with step 1
  (`instances.box-shape`), a written memory (`instances.written-memory`),
  and other shapes (docs/design/LoopWriteRules.md, 5.6). The free-memory
  premise of `complete` is proved in sea-bed (in progress) for byte
  entries of pointer-indexed memories (manifest `basis: sea-bed`);
  address-indexed memories, keyed or exact, have no sea-bed model yet,
  and their label rests on analogy (`basis: analogy`).
- `sea-summarize-loops` applies the loop write rules footprint and
  distinct (docs/design/LoopWriteRules.md, sections 4.1 and 4.3) to the
  loops a client names by head id: `footprint=<h>,...` declares
  `@<program>.loop.<head>.fp.lo` / `.fp.len` for a `--link` side file and
  asserts after each write of the loop's written memory that it lies in
  the declared byte range (`sea.loop.within`); `distinct=<h>,...` asserts
  before each write that no byte of it was written earlier in the same
  iteration, with a ghost shadow memory local to the iteration
  (`sea.loop.distinct`); `instrument-only=true` writes the instrumented
  loop without summarizing it, for bounded runs. Two-stage only
  (`strip-markers=true manifest=`). Refusals are errors
  (`summarize.rules-two-stage`, `.rule-head`, `.rule-name-clash`,
  `.pair-cfg` (distinct: writes in more than one block),
  `.write-not-state`, `.rules-no-module`, the `summarize.write-*` kinds of `sea::loopWrites`, and
  the summary refusals for a named loop).
- The summary manifest (version 2) lists, per ruled loop, `rules`,
  `writes` and the footprint functions, and the assert roles `within` and
  `distinct`.
- `sea-summarize-loops` applies the loop write rule effect of one loop
  (docs/design/LoopWriteRules.md, section 4.2): `effect=<h>,...` adds
  footprint, declares `@<program>.loop.<head>.effect.value` (the byte at
  an offset) and `.effect.count.<j>` (the end of the written range at
  exit j), and asserts at each `loop.next` that the iteration's tile
  holds its values (`sea.loop.value`) and the next tile follows it
  without wrap (`sea.loop.tile`), and at each `loop.exit` that the count
  is the tile start (`sea.loop.count`). In the summarized program the
  loop's memory after each exit is a `sea.box.set` over its initial
  memory, so a claim after the loop about the written bytes is proved
  for every trip count (a symbolic count needs `sea-vc --seam` or
  `--mem=lambda`). First
  stage, the tiled fill: constant-length memsets whose offsets are
  functions of the state, exits that pass the memory unchanged;
  refusals `summarize.effect-write-op`, `.effect-exit-memory`,
  `.effect-exit-writes`, `.effect-other-memory`. The effect rests on
  `sea-vc --check-inb` of its program (manifest `rests_on`), which checks
  the box.set's range at the exit. The manifest adds the roles `value`,
  `tile`, `count`, `effect.value`, `effect.count`, and per exit
  `effect_value` (the box.set's value, which gets no fresh site: `null`
  at its position in `fresh_sites`).
- Pure macros (docs/design/PureFunctions.md): `sea.func`, a named
  expression over integer arguments (one block of total integer sea ops
  ending in `sea.return`; `sea.select` is the only conditional; no
  effects, no control flow, no `nsw` / `nuw`), `sea.call` (from a program
  block, a `sea.box.all` / `sea.box.set` body, a `sea.loop` `inv` / `post`
  region, or another macro) and `sea.return`. The verifier refuses
  recursion, direct or mutual (`call.recursive`), an unknown callee or one
  that is no `sea.func`, a signature mismatch, and `sea.func_addr` of a
  macro.
- `sea-run` runs `sea.call` directly: the macro's body on the operands,
  one step per op (`--max-steps` counts them).
- `sea-inline-calls` (sea-opt), run by `sea-vc` right after parsing, in
  every program: each call becomes a copy of the macro's body located
  `callsite(<macro op> at <call>)`, so `assert-at:` and prints name the
  macro with `inlined-at=` the call; the lowering, the summaries
  (`--summarize-loops`), the unrolling and `--replay-original` see the
  inlined program. Differential oracle: the interpreter on a program vs on
  its inlined form (`test/Transforms/inline-calls-random.test`).
- Linking: `sea-vc` / `sea-run --link=<file>` (repeatable) add a side
  file's `sea.func` macros to the input before anything else (`sea-vc`:
  before the inlining); `sea-opt` has the pass `sea-link{files=...}`. A
  side file holds `sea.func` ops only; text or bytecode; its macros keep
  their positions, so a failing loop obligation whose `inv` calls a side
  macro reports `assert-at:` in the side file with `inlined-at=` the
  call. The merged module is verified once: calls across files in any
  direction, recursion across files refused. `sea-vc` prints
  `link: files=<n> funcs=<m>`.
- New error kinds: `input.top-level-op` (a top-level op other than
  `sea.program` / `sea.func` in a `sea-run`, `sea-vc` or `sea-seam-export`
  input), `link.side-op` (a side file op other than `sea.func`),
  `link.symbol-clash` (a symbol defined twice across the input and side
  files), `lower.call-op` (a `sea.call` in the VC lowering: inline first),
  `vc.call-uninlined` (a `sea.call` in VCGen).
- Loop summaries in two stages (docs/design/PureLoops.md, "Summaries in
  two stages"): `sea-summarize-loops{strip-markers=true manifest=<file>}`
  writes the obligation program without the summary markers (no
  `sea.summarized`, no site at a context with `*`), which `sea-vc` reads
  as any program (a sat is `result: sat`, status 0, replayed exactly), and
  a JSON manifest (`format` `sea-summary-manifest`, `version` 2): per
  loop, the type of each state component, input and exit value (an
  exit's `values`, listed per exit), an optional `name` of each (the
  NameLoc at the top of its location: a state component's or input's head
  block argument, else an input's loop operand; an exit value's exit
  block argument), the fresh site of each state component and exit
  value, the body's sites, and the role (init / step / exit / body) of
  each assert, named by its location. `manifest` works without `strip-markers` too. New
  kinds: errors `summarize.strip-no-manifest`,
  `summarize.strip-marked-input`, `summarize.manifest-out` (the file
  cannot be written), `summarize.manifest-no-debuginfo` (a manifest with
  the module printed as text without `--mlir-print-debuginfo`); warning
  `summarize.manifest-ambiguous` (two asserts at one location).
- Declarations: a `sea.func private @f(...) -> i1` without a body
  (docs/design/PureFunctions.md, section 4, "Declarations"). `--link` /
  `sea-link` replace a declaration by a definition of the same signature
  (error `link.signature-mismatch` otherwise). A call of a declaration
  left undefined, anywhere in the module, is error `call.undefined` in
  `sea-inline-calls` (so in `sea-vc`, right after linking) and
  `interp.call-undefined` in `sea-run` (once, before any run or fuzz
  loop: exit 1).
- Generated summary functions: `sea-summarize-loops{generate=inv|inv-post}`
  (no default) gives each `sea.loop` without a summary an `inv` (and a
  `post` per exit) that calls a new declaration
  `@<program>.loop.<head>.inv` / `.post.<j>` over the integer components;
  the manifest lists each function's arguments and the omitted
  components. New kinds: warning `summarize.generate-no-head` (a loop
  without `sea.block_ids`, which stays), errors
  `summarize.generate-name-clash`, `summarize.generate-option`,
  `summarize.generate-no-module`.
- `sea-vc --split-asserts --split-asserts-only=<selector>` checks one
  assert of the split, the one whose `split-asserts.part` line has the
  selector's fields (`name=`, `at=`, `inlined-at=`, `conjunct=`, `part=`,
  separated by blanks; a word without `=` is a name), copied from a run
  without the option. It runs only that assert's part, with the asserts
  before it assumed and not checked: `split-asserts.under:` lists
  `earlier-asserts` when it assumes any, and a line
  `split-asserts.only: part=<i> asserts=<n> unchecked=<n>` follows the
  split line. An assert settled before the solver (`folded=`) is selected
  the same way. No match is error `vc.split-asserts-only-none`, several
  `vc.split-asserts-only-ambiguous` (the candidates listed as selectors),
  both before any part runs; a malformed selector is
  `vc.split-asserts-only-syntax`. `--split-asserts-dir` keeps that part
  only, and its manifest gets `only` (docs/design/RecoverAsserts.md,
  "Checking one assert").
- `sea-stamp-block-ids` (sea-opt): position ids on every block of a
  program without any, `sea.loop` bodies included, in the block order
  `sea-inline-loops` gives (the loops file's head names do not change);
  warning `stamp.partial-ids` for a program with ids on some blocks only
  (left as it is).
- `sea.box.set` of a pointer-indexed shadow memory stays one term: under
  `--seam` the mgen term over pair keys (a symbolic count too), under
  `--mem=lambda` its definition over the keys. `sea-lower-shadow` keys
  the set's start and makes its count min(n, 2^(w-a)), the pointer set's
  clamp, so the run stays in its object's key block (exact, no new
  premise; docs/design/BoxSet.md, "Pair keys"). Before, a constant count
  was expanded into one store per cell and a symbolic count was refused
  (`vc.box-set-symbolic` under `--seam`, `shadow.box-set-pair` under
  `--mem=lambda`). `--seam-box-set=symbolic` still expands a constant
  count. The op verifier accepts a set on a key-indexed memory
  (`box-set.key-index` is gone); `sea-run` runs it and refuses a step
  that carries into the key's base; `sea-vc` refuses a kept one whose
  run it cannot bound (`shadow.key-step`). A set on a key-indexed data
  memory (exact layout, not rooted at a shadow constant) is the mgen term
  under `--seam` too; its run has no in-bounds condition, as a shadow
  run's: it stays in its key's block (docs/design/BoxSet.md, "SeaM").
- `sea::loopWrites` (`include/sea/Transforms/LoopWrites.h`), stage 2 of
  the loop write rules (docs/design/LoopWriteRules.md): the memory a
  `sea.loop` body writes, every update of its chain, and each update's
  base `ins` pointer, offset and length as terms of the body, and
  whether those are functions of the loop's state; per exit, the operand
  that passes the written chain. Refusals `summarize.write-memories`,
  `summarize.write-memory-kind`, `summarize.write-op` and
  `summarize.write-base`; its postcondition (an independent walk: every
  memory leaving the body or joining is a version of a state chain, and
  every update of the written chain is listed) is
  `loop-writes.postcondition`. No pass uses it yet; the test pass
  `sea-test-loop-writes` (sea-opt) prints it as `loop-writes.*` lines.
  The rules' within test is derived with z3 in
  `utils/derive-loop-within.py`.

### Changes
- `sea-vc --reach=blocks --reach-failures` lists the failure targets
  too (before: the blocks only); with several kinds the targets of a
  block follow the block's own target, and an id repeated across kinds
  gets `#<n>`. `reach.config` under `--reach-failures` shows
  `kind=checks,failures` (before: `kind=checks`).
- `sea-run --reach-targets` alone is `checks,covers` (the same targets
  as before on a program without covers).
- `sea-vc --unroll-check-cuts` with `--reach` needs the kind `checks` and
  refuses `--reach-only`.
- `sea-run --fuzz-reachable` reads the block lines of `sea-vc --reach`
  output whose kinds include `blocks` (`--reach=checks,blocks`) and skips
  the lines of check targets; kinds `failures` and `covers` (they split
  the program) are refused.
- `sea-summarize-loops` is a module pass (one manifest per module):
  pipelines name it as `builtin.module(sea-summarize-loops)`;
  `builtin.module(sea.program(sea-summarize-loops))` is now an error.
- `sea-run` and `sea-vc` refuse a top-level op other than `sea.program` /
  `sea.func` (`input.top-level-op`); before, such ops were skipped in
  silence. `sea-seam-export` refuses them too (`input.top-level-op`) and
  inlines `sea.call` first, like `sea-vc`.
- `sea-vc --split-asserts`: every assert has a `split-asserts.part`
  line, and a part line says more:
  - the name of the assert's location (a `loc("<name>"(...))`), as
    ` name=<name>` after `at=` and its ` inlined-at=` (jsonl `at_name`;
    `at_name` of the part in `manifest.json` too), as on
    `replay: assert-op:`. On an assert of `--recover-asserts` it is the
    exporter's name of the condition's value;
  - an assert settled before any solver, which had no line, now has one,
    `result=unsat status=0` and no time, with ` folded=part` (its part's
    own optimize folded it to true, `trivial=` of `split-asserts.split`;
    in its place among the parts) or ` folded=split` (the optimize stage
    before the split removed it, `folded=`; numbered after the parts,
    without `assumed=`); jsonl field `folded`. `split-asserts.parts:`
    counts the parts run, as before;
  - the model lines of a part that printed them (a sat answer; a part
    whose replay is impossible may print them too) are in the job's
    output: the part's `nondet:`, `memread:` and `print:` lines follow its
    part line, each with
    ` part=<i>` at the end (jsonl: the same records with field `part`).
    Before, it was only in `part-<i>.jsonl` of `--split-asserts-dir`.
- `sea-vc --split-asserts --split-asserts-log`: `split-asserts.assumed:`
  names each assumed assert as the part lines do: after its location (and
  ` inlined-at=`), ` name=<name>` when its location has a name and
  ` part=<j>`, the part that checks it (jsonl: arrays `at_name`, `""`
  for an unnamed one and only when one has a name, and `parts`). A
  consumer that took every word without `=` as a location still works;
  one that took every word after the part number as a location sees the
  new `name=` and `part=` words. The part line keeps the count,
  `assumed=`. The parts carry the indices of their assumed asserts,
  `assumed_index` of `sea.split_assert` (sea-opt `--sea-split-asserts`).
- `sea-vc --split-asserts-max-time` / `--check-inb-max-time`: a part not
  started because the time ran out has a part line, in its place, with
  the fields before `result=` and `result=skipped reason=max-time`, no
  status, no time (jsonl `result` `skipped`, `reason` `max-time`). Before,
  only `skipped=` of the summary counted it.
- The `vc.solve-timeout` warning names `--ackermannize=off` when the
  Ackermann lowering lowered an array.
- `vc.seam-companion-unmirrored` points to the shadow roots for
  metadata: `sea.mem.nondet ... shadow` for arbitrary cells (above),
  `sea.mem.const %c shadow` for constant ones.
- `sea-vc --summarize-loops` refusals carry kinds: without `--lower`,
  `vc.summarize-loops-config`; with `--replay-original`, `--check-inb`,
  `--split-asserts` or `--reach`, `vc.summarize-loops-job`, whose text
  names the first conflicting option (before: one untagged error listing
  all four).

### Docs

- `sea.memset` writes i8 units; a keyed cell wider than i8 is written with
  `sea.box.set` and a constant body (dialect reference, BoxSet.md).
- `row.mgen-hit` needs a cell number the rules prove in the run, not an
  index that only an assume bounds (the 0.8.0 entry said "in the run").

### Fixes

- `sea-vc --check-inb` and `--split-asserts` made every part before any
  ran: one copy of the program per check, pruned to its cone, all in
  memory at once, so the job's memory grew with the number of checks
  times the program's size (a job of 5608 checks used up 8 GB before
  its first part). The job now makes, writes and frees one part at a
  time; its memory is the program, one part and a few fields per part
  (`--check-inb` of 1500 accesses of a straight-line program: 2.4 GB ->
  50 MB; 3000: 9.6 GB -> 110 MB; `--split-asserts` of 1500 asserts:
  1.4 GB -> 55 MB). The `--split-asserts` manifest is written one part
  entry at a time, and a part's model is dropped once printed. Output,
  part numbering and the files of the job directory are unchanged. With
  `--check-inb-dir` / `--split-asserts-dir` the parts are written to a
  sibling `<dir>.parts-XXXXXX` first and renamed into the directory
  (write access to its parent is needed; a run killed by a signal can
  leave the sibling); without one, straight into the temporary job
  directory.

- `sea-vc --mem-limit` stopped some memory-limit hits with LLVM's crash
  report ("PLEASE submit a bug report ... Stack dump:") before `result:
  unknown` and `mem-limit: hit`, and `mem-limit-phase: none` under
  `--check-inb`. MLIR allocates IR with a `malloc` it does not check, so
  at the limit a copy of the program (the split into parts of
  `--check-inb` / `--split-asserts`, one copy per check) wrote through
  null. A kernel SIGSEGV with less than 1 MiB of `RLIMIT_AS` left, or
  one below address 64 KiB with less than max(64 MiB, 5% of the limit)
  left, is now the memory limit, with the new line `mem-limit-fault:
  SIGSEGV`; any other fault keeps the crash report. The job's own work
  is phase `check-inb` / `split-asserts` (`vc.phase`). Yices running out
  of memory under `--mem-limit` printed "Out of memory" and exited 16 (a
  failed `--check-inb` part); it is now the memory limit too, with the
  line `mem-limit-solver: yices` (Yices's out-of-memory callback). GMP's
  abort on a failed allocation is still not caught.

- The name of an assert whose location is `callsite("n"(...) at ...)`
  (the name inside the callee location) was dropped: no `name=` on the
  `split-asserts.part` line, `--split-asserts-only=n` found nothing, and
  no name on `replay: assert-op:`. The name is now taken from the callee
  location, as for a plain name location.
- Under `--smt2` and `--terms` (text format), `sea-vc` printed statistics
  and info lines on stdout before the query (`link:`, `vc.recover-asserts:`,
  `words.check:`, `summarize:`, `lemmas:` and others), so the query was
  not valid SMT-LIB. All lines of the text output now go to stderr in
  these modes; stdout is the query. `--format=jsonl` is unchanged.

## 0.9.2

A patch release (docs/Release.md, "Version numbers of the 0.x preview")
with the pins of 0.9.0 and 0.9.1: LLVM/MLIR, z3 5.5.0, Bitwuzla 0.11.1,
Yices 2.8.0 and the bundle's SeaHorn. Fixes and additive output from user
reports: diagnostics as `diag` records under `--format=jsonl`, the
`vc.solve-timeout` warning, call sites and conjuncts on the parts of
`--split-asserts`, and fixes in `sea-normalize-bool` and
`sea-recover-asserts`. Verdicts rest on the semantics of 0.9.0.

### Changes
- `sea-vc --split-asserts` and `--check-inb`: the parts now carry the
  call chain of an inlined assert (or access), a `callsite(<callee> at
  <caller>)` location, under the name the replay lines use:
  ` inlined-at=<file>:<line>:<col>[,...]` after `at=` on
  `split-asserts.part` / `check-inb.part`, innermost caller first (jsonl
  `at_inlined`, an array of strings; `at_inlined` of the part in
  `manifest.json` too). `at=` stays the assert's own innermost position,
  the callee's, so the parts of an sassert in a helper called from two
  lines showed the same `at=`; `inlined-at=` tells them apart.
  `fail-at=` gets `fail-at-inlined=` (jsonl `fail_at_inlined`), and
  the assumed asserts' locations on `split-asserts.assumed` get one
  ` inlined-at=` after each inlined one, as `assert-path` (jsonl
  `at_inlined` and manifest `assumed_at_inlined`: an array per location,
  as `path_inlined`); the vc.split-target error's `(at=...)` names the
  call sites the same way. The fields are omitted when there is no call
  site.
- `sea-vc`: a solve that stops at its limit (`--timeout`, or the
  solver's own time or resource limit such as `--z3-param=rlimit=<n>`)
  is warning `vc.solve-timeout`, instead of a bare `result: unknown` /
  `solve-timeout: true` (and instead of `vc.unknown` for the solver's own
  limit). It names the backend and the limit, the query's `dag-size` and
  its mul / div / rem by operand kind and width (as `--arith-stats`:
  `nonconst` for nonlinear, `ite-sym` / `ite-num` for a path-merged
  operand), and what to try: `--agent=slow`, `--config=nla`,
  `--agent=split`. Under `--format=jsonl` it is a `diag` record; the
  parts of `--check-inb` / `--split-asserts` count it in `*.part-diags`
  ([Output formats](docs/reference/output-formats.md#text)).
- `sea-vc --split-asserts`: a part whose assert `sea-recover-asserts`
  made of a split -O3 `or.cond` names its conjunct, `conjunct=<i>/<n>` on
  `split-asserts.part` (jsonl field `conjunct`, the string `i/n`; the
  field `conjunct` of the part in `manifest.json` too). With
  clang -O3 the second and later merged compares have no source
  position, so their parts share the first sassert's `at=`; the field
  tells them apart (docs/design/RecoverAsserts.md, "Merged conditions").
  The recovered asserts carry it as `sea.recovered_conjunct`.
- `--format=jsonl` (`sea-vc`, `sea-run`) now includes the diagnostics:
  every warning, error, summary of repeated warnings, tool error, usage
  error, MLIR error and relayed job diagnostic is a `diag` record on
  stdout, in order with the other records (`level`, `tag`, `message`,
  `notes`, `loc`, `text`), so `jq 'select(.kind=="diag" and
  .level=="error")'` finds a run's errors. Before, they stayed text on
  stderr. The tools read `--format` before anything else, so the errors
  of a `--config` file and an unknown option are records too. Text on
  stderr under jsonl: an option's value error, which LLVM's parser
  prints itself (a record says so), logs, `--mlir-timing`, and a crash.
  Diagnostics in the text format are unchanged, on stderr
  ([Output formats](docs/reference/output-formats.md#diagnostics)).
- `--check-inb` and `--split-asserts` read their parts' diagnostics from
  those records only: `*.part-error` carries a failed part's whole first
  error, all its lines (jsonl: the diag fields `level`, `tag`,
  `message`, `notes`, `loc`; before, `message` was its first stderr
  line); `error=` on `*.part` names a multi-line error's kind (it was
  `-`), and `*.part-diags` counts the kinds of multi-line warnings and
  errors too. A part's `stderr` file in the job directory keeps only
  what stays text (logs, a crash).

### Fixes
- `sea-vc --lower --recover-asserts --split-asserts` failed with
  `internal error: sea-normalize-bool left a foldable i1 op` when -O3 had
  merged sasserts into one branch (`select c1, true, c2`, `or.cond`) and
  the recovery split it into one assert per conjunct. Two causes, both
  fixed. `sea-normalize-bool` ran its rewrites once: the negation of a
  comparison (`xor c, true` -> the inverse comparison) applies only when
  the xor is the comparison's one use, and a rewrite in the same run that
  removed the other use (here the driver erasing the dead select) did not
  bring the xor back. It now runs rounds until nothing changes
  (docs/design/FactFolds.md, K8). `sea-recover-asserts` left the ops it
  made dead in the program (the or.cond select and its constant arm, the
  negation of a split condition, the `xor 1` of a recovered assume); it
  now erases them, never an op with a side effect or one that was dead
  in the input (docs/design/RecoverAsserts.md).
- `sea-recover-asserts` gave the negation it builds of a condition (`not
  c`) the location of c with c's name, so a weak print of that name
  showed the negated value (also after K8 turned the negation into the
  inverse comparison, which kept the name). The negation's location no
  longer carries names.
- `sea-vc --split-asserts` and `--check-inb` with `--split` /
  `--split-leaves`: a value or block name (`%x`, `%5`, `^bb1`) is refused
  (`vc.split-job-name`): each part numbers its values and blocks itself,
  so a name could select different values in two parts. Select by
  `@<file>:<line>[:<col>]` or `nd.<site>`. The job resolves the selectors
  on every part before it runs one; a selector that finds nothing or is
  ambiguous stops the run with `vc.split-target` (status 1), the part
  named, and the whole message of a plain `--split` run. Before, each
  part failed on its own and the job showed only the first line of each
  part's error.
- Tests: three `check-sea` tests (`Expr/arena-check-scale.test`,
  `Expr/arena-check-solveeqs.test`, `Expr/Inputs/limit.py`) are portable
  to macOS, and lit no longer substitutes tool names inside the printf
  data of `Tools/agent-docs.test`, `Tools/agent-guide.test` and
  `Tools/sea-terms.test`. No change to the tools.

## 0.9.1

A patch release (docs/Release.md, "Version numbers of the 0.x preview")
with the pins of 0.9.0: LLVM/MLIR, z3 5.5.0, Bitwuzla 0.11.1 and Yices
2.8.0. Only the bundle's SeaHorn moves. Verdicts rest on the semantics of
0.9.0; triage verdict differences against v0.9.0.

### Pins
- The bundle's SeaHorn moves to dev18 `4c54ad2`, from `84714fb`: it no
  longer derives from `std::unary_function` and `std::binary_function`,
  which libc++ no longer has in C++17.

### Packaging
- Homebrew, macOS: the `seahorn` formula has an `arm64_tahoe` bottle.

### New
- `profiles/nla.cfg`, an example profile (`sea-vc --config=nla`) for
  nonlinear bit-vector mul / div / rem: z3's int-blasting bit-vector
  solver under the SAT core's SMT mode (`--z3-param=sat.smt=true`,
  `--z3-param=smt.bv.solver=2`, `--z3-tactic=sat`). It does not lower:
  `--config=seam-wide --config=nla`. Not a recommended default.
- `sea-vc --solver=arena` (also `sea-expr-eval --solver=arena`): an
  experiment backend that rewrites each check's assertions with the arena
  (the pipeline of `sea-terms --rewrite=dag`) and solves the output with
  z3 under the tactic `postblast`, z3's qfbv stage after the bit-blast
  without its preamble (`--z3-tactic` replaces it; `sea-terms --z3-tactic`
  takes the name too). Models
  are of the asserted query and replay as usual, also with
  `--arena-drop-defs` (dropped definitions evaluated in reverse order).
  Push / pop and repeated checks (`--reach`, `--ack-relax-mode=incremental`)
  solve each check anew. A query outside the Boolean / bit-vector layer is
  error `vc.arena-unsupported`. Options `--arena-effort`,
  `--arena-drop-defs`, `--arena-log`; lines `arena.config`,
  `arena.checks`, `arena.rewrite-time`, `arena.solve-time`,
  `arena.nodes-before`, `arena.nodes-after`, `arena.rewrite`
  (docs/design/QfbvDriver.md, "The arena backend").
  `check-semantics.py --arena` checks it against z3.
- `sea-vc --recover-asserts`: runs `sea-recover-asserts` (also a
  `sea-opt` pass) first. In a SeaHorn export every failure branches to one
  error block (`assert 0; halt`); each edge into it becomes a `sea.assert`
  of the edge's condition, with the conjunctions -O3 merged split into one
  assert each. Exact per execution; counters `vc.recover-asserts`.
  `sea-vc --split-asserts` checks each assert as a query of its own, the
  asserts before it on a path assumed (lemma chains), with the command
  line's solver: lines `split-asserts.*`, the result and status combined
  as for `--check-inb`, combinations the parts do not compose refused
  (`vc.split-asserts-job`) (docs/design/RecoverAsserts.md).

### Changes
- `--lower` runs `sea-normalize-bool` right after its first sccp, and so
  does the `--check-inb` job: exact normal forms of `i1` values
  (`select x, true, false` -> x; a comparison of an `i1`, or of its zext /
  sext, with a constant -> 0, 1, x or `icmp ne x, true`; `xor c, true` of
  a comparison with no other use -> the inverse comparison), so that the
  fact folds see one value where SeaHorn's exports had two
  (docs/design/FactFolds.md, K8). `--lower-disable=normalize-bool` leaves
  it out. Queries of exported programs get smaller; on the public benchmark
  gate verdicts are unchanged, and z3 is up to 3 times slower on three
  firedancer jobs (an order effect).
- `sea-vc --agent` is a short map (under 3 KB): what the tool is for, a
  table of goals to workflows, the exit codes and the topic list.
  `sea-vc --agent=<topic>` prints one workflow (verify, replay, slow,
  split, seam, checks, unroll, reach, smt2, output, status; each under
  6 KB), `--agent=all` everything, an unknown topic is an error that
  lists them (status 1). The former guide (208 KB, cut in the middle by
  agent harnesses) is in the new pages docs/agents/sea-vc/, one per
  `--help` category, with every option's full description; its jq
  one-liner that summed stats now parenthesizes `(.brunch|not)`.
- `sea-vc --help` groups the options in categories named after those
  pages, one line each with its default; rarely used options moved to
  `--help-hidden`, as did MLIR's options (`--mlir-timing` stays, under
  `slow`). Every option a workflow topic recommends is in `--help`. The
  first and last lines of `--help`, and a usage error, point to
  `sea-vc --agent`. No option changed its name, value or default.
- `sea-vc --agent=status` is a table: code, condition, meaning, next step.
- The option reference of sea-vc is docs/agents/sea-vc/; the sea-vc
  section of docs/reference/cli.md is an overview that links it. The
  jsonl record kinds and fields are in one table,
  docs/reference/output-formats.md ("JSONL").
- sea-vc prints `solver.z3-param: <key=value>` for each `--z3-param`
  (with `--solver=z3`), as it does `solver.yices-param`.
- `include/sea/Support/AgentGuide.h`: `runAgentGuide` prints a guide of a
  router and topics, for other tools to adopt.
- `sea-run --agent` is a router of the same kind (under 3 KB): what the
  interpreter is for, a goal -> workflow table with fuzzing as its own
  goal, the exit codes and the topics run, fuzz, steer, replay, memory,
  reach, output, serve, status (`--agent=<topic>`, each under 6 KB;
  `--agent=all`; an unknown topic is status 1). The fuzz topic says how
  fuzzing finds bugs before a proof and cross-checks a sea-vc verdict.
  The former guide (49 KB) moved to docs/agents/sea-run/, one page per
  `--help` category, which link the fuzzing reference for what it
  already describes; the sea-run section of docs/reference/cli.md and
  the option table of docs/reference/fuzzing.md point to those pages,
  and the sea-run jsonl kinds are a table in
  docs/reference/output-formats.md.
- `sea-run --help` groups the options in those categories (run, memory,
  output, fuzz, steer, reach, serve), one line each with its default;
  `--fuzz-sync-period` moved to `--help-hidden`. The first and last lines
  of `--help`, and a usage error, point to `sea-run --agent`. No option
  changed its name, value or default.
- `sea-vc --agent` has a goal row for a cheap bug hunt with
  `sea-run --fuzz`.
- sea-vc stops with exit status 1 when the solver answers ERROR (verdict,
  `--ack-relax` rounds, `--reach`), for every backend; it was `unknown`
  before.
- `sea-terms --rewrite=dag` runs solve-eqs by default
  (docs/design/SolveEqs.md): root equations are oriented and eliminated
  with certified batch `subst` steps, so the rewritten query changes;
  `--solve-eqs=false` turns it off, and `--rewrite-root-elim` keeps root
  elimination as an option. New flags `--solve-eqs-*` (tier, rounds,
  trials, min-gain, cost, nonlinear-penalty, keep, must, project, batch,
  drop-defs, incremental), `--report-cost`, `--workload`. New keys
  `rewrite.solve-eqs` (`fired=`, `steps=`, `dropped=`, `capped=`,
  `sweep-fired=`, `drop-pending=`, `drop-size-fired=`),
  `rewrite.solve-eqs2`, `rewrite.cost`, and `claim=` on `certify:`
  (`equivalence`, `exists` after drop-def, or `none`).
- `sea-terms --rewrite=dag`: a last phase writes linear equations as
  canonical differences (`--rewrite-lin-eqs`, on with `--rewrite=dag`,
  off with `--rewrite=port`). Options `--lin-eqs-form`, `--lin-eqs-gate`,
  `--lin-eqs-order`, `--lin-eqs-cost`, `--lin-eqs-max-bases`, all
  untuned. New line `rewrite.lin-eqs`; new step labels `lin.eq-diff`,
  `lin.eq-num`, `lin.eq-const` (class lin; docs/design/Arena.md,
  "Linear equations").
- Root elimination and solve-eqs run to their fixpoint: `--root-elim-rounds`
  and `--solve-eqs-rounds` default to 10000, a safeguard (was 32); a run
  that reaches it prints `capped=1` and warns `root-elim.round-cap` /
  `solve-eqs.round-cap`. The size phase after a round starts from the
  nodes the round changed (`--root-elim-incremental`,
  `--solve-eqs-incremental`, on), and a whole-cone size phase checks the
  fixpoint (`sweep-fired=`). Outputs change where more than 32 rounds were
  needed.
- `sea-terms --rewrite-effort=full|fast` (full): fast bounds root
  elimination and solve-eqs to 32 rounds each, without the whole-cone
  check, for a faster and less reduced rewrite, certified as with full.
  New key `effort=` on `rewrite:`.
- Drop-def (`--solve-eqs-drop-defs`): lin-eqs and a last size phase run
  before it and treat the definitions it removes as gone
  (docs/design/Arena.md, "The size phase before drop-def"). Allowed with
  `--certify=lean` or `both` when set to `on` (the Lean checker has the
  `w` step); `auto` stays off under a Lean certificate. Fixed: with
  drop-def on and lin-eqs firing, the certificate was rejected
  (`w.phase`).
- New rules of the DAG-aware set: numeral folds of `bvnot`, `bvneg`,
  `bvshl`, `bvlshr`, `bvashr` and of order comparisons (`bv.cmp.num`)
  (class eval); `bvneg(bvneg x) = x` and `bvnot(bvnot x) = x` (class
  lin). The lin class of `utils/arena-check.py` reads `bvnot x` as
  `-x - 1`, as the Lean checker does from its release with `LForm.not`;
  an older Lean checker needs its SAT fallback for that step.
  `utils/arena-obligations.py` enumerates a shift by a numeral up to its
  guard's bound.
- `utils/arena-check.py`: batch `subst` (several definitions in one step)
  and drop-def (`w` steps, the claim `output <=> exists hidden . input`).
- The arena rewrite is faster on large queries, with the same output
  (docs/design/Arena.md, "Performance notes"). Check mode has two new
  stops, `arena.wide-key` and `arena.sum-leaves`.
- `sea-terms --solve=z3` uses `--z3-tactic=aig` by default,
  `(then bit-blast aig sat)`, with `simplify` first when the query has a
  division or remainder. It used z3's default solver; `--z3-tactic=default`
  keeps that, `bitblast` is `(then bit-blast sat)`, and any other value
  is a tactic expression. An input outside the Boolean / bit-vector layer
  gets z3's own tactic (`solve.z3-tactic: default (non-bv input)`). New
  keys `solve.z3-tactic` and `rewrite-time`. Verdicts are the same; times
  and `solve.rlimit-count` change.
- `utils/sea-qfbv`: a driver for QF_BV queries
  (docs/design/QfbvDriver.md). `--mode=cert`: the arena rewrite, its log
  checked by `sea-arena-vcheck`, the output decided by `sea-arena-solve`;
  sat / unsat only when every verified step accepts. `--drop-defs` passes
  `--solve-eqs-drop-defs=on` (default off). `--mode=z3`: the
  rewrite, then z3 with a bit-blasting tactic. One answer line and one
  `stats:` line; per-stage and overall wall limits.
- The SMT-LIB reader writes `distinct` of n arguments, `bvcomp`, the
  rotations, `repeat`, `bvnand`, `bvnor`, `bvxnor`, `bvredor` and
  `bvredand` in terms of core operators; these crashed before or became
  foreign `app` nodes in the arena. Any other operator without a form is
  the error `smt.unsupported`, never a crash. New `sea-terms --bv-only`:
  refuse a term outside the Boolean / bit-vector layer (`terms.not-bv`).
- Usage errors (`terms.usage`): `--solve-eqs` and `--report-cost` without
  `--rewrite`, `--lin-eqs-*` where the phase is off, `--rewrite-lin-eqs`
  without `--rewrite`, `--root-elim-incremental` without
  `--rewrite-root-elim`.

### Fixes
- `sea-vc --split` / `--split-leaves`: selector errors list what to retry
  with. A name the lowered program does not have but the input file does
  (`%v25` of an exported program; the parser drops text names) shows
  what it named there and the lowered values or blocks at its source
  position, or that none has it. An ambiguous `@<file>:<line>` lists each
  match's block and the ops that use it (`in=^bb2 users=sea.assert`), and
  says so when matches share a column. Accepted selectors and the exit
  status are unchanged.
- `sea-run --input-file` and `--corpus` with a `sea-vc --lower` counterexample on the
  abstract input program: a `memread:` line is keyed by its
  `obj=&<object>[<offset>]` as the cell `<object>+<offset>` of an
  abstract memory; before, its address matched no cell and the run
  stopped with `no input for cell` without the cause. A line without
  `obj=`, or whose `width=` is not the memory's cell width
  (`--widen-memory`), is an error naming the cause; a run that then
  misses a cell, or loads a pointer from the bytes, says that its inputs
  came from a placed run. The ways out stay the lowered program and
  `sea-vc --replay-original`.
- `sea-run --input-file` refuses a JSON line (a `--format=jsonl` run),
  naming `jq -r .text`; before, such lines were skipped and the run went
  on without its inputs (`--missing=zero|random`: a wrong run without a
  diagnostic), or a misleading `bad corpus line` error stopped it.

## 0.9.0

A minor release (docs/Release.md, "Version numbers of the 0.x preview")
that moves the pins: LLVM/MLIR, z3 5.5.0 and Bitwuzla 0.11.1; Yices stays
2.8.0. The bundle's SeaHorn and sea-dsa move too. The sea-mlir code is that
of 0.8.0; triage verdict differences against v0.8.0. The benchmark gate
passes on each pin change with the expected verdicts of 0.8.0: no
failure and no replay mismatch.

### Pins
- LLVM/MLIR pin moved to `3ef8b8cd3ba3` (the upstream base of an IREE LLVM
  integrate), from `302c842d6601`. LLVM now needs CMake 3.31 or later: the
  Docker image installs Kitware's CMake 3.31.10 (Ubuntu 24.04 has 3.28).
- z3 pin moved to the release 5.5.0 (tag `z3-5.5.0`, commit `a73b5d7`),
  from the master commit `bbd46c9` (5.4.2), 41 commits later. Two z3
  defaults change: the QF_BV preamble runs `bv-canonical-sums` (off:
  `--z3-param=tactic.qfbv.preamble.canonical_sums.enabled=false`), and the
  SAT solver branches with `sat.branching.stale_lowest` (off:
  `--z3-param=sat.branching.stale_lowest=false`); sea-vc sets neither. The
  other commits fix z3 crashes and wrong answers (arrays over domains of
  unknown size, arithmetic, datatypes, quantifier elimination) and restrict
  BV sharing rewrites to bit-vector applications.
  `sea-vc --version` shows z3 5.5.0.0; the shared library is
  `libz3.so.5.5`. Models and timings can differ. On the benchmark gate
  total CPU time drops 11%, but some proofs get slower: two unsat jobs
  over keyed and shadow memories take 3.4 times as long, and turning off
  `sat.branching.stale_lowest` alone restores their old time. Other jobs
  move both ways with each of the two switches.
- Bitwuzla pin moved to 0.11.1, from 0.9.1, with the CaDiCaL (3.0.1, was
  2.1.2) and SymFPU (unchanged revision) of its wraps, each with the two
  patches the wraps name. The bit-vector, bit-blasting and local-search
  libraries are now part of `libbitwuzla.so`. The Bitwuzla binary is built
  without mimalloc (`-Dmimalloc=disabled`; only the library is shipped).
  sea-vc uses the C++ API, which needed no change. `sea-vc --version` shows
  bitwuzla 0.11.1. With `--solver=bitwuzla`, three sat jobs of the
  benchmark gate take 7 to 32 times as long as with 0.9.1.
- The bundle's SeaHorn moves to dev18 `84714fb` (folds n-ary `bvmul` and
  `bvxor` in its z3 and Yices marshallers) and sea-dsa to dev18 `7ac3bc8`
  (no `std::unary_function`, which libc++ no longer has in C++17).

### Packaging
- Homebrew, macOS: the SeaHorn formula builds on macOS 26. It links the
  SDK's libunwind, not llvm@18's, and fails the install if anything links
  another; SeaHorn's z3 4.12 gets four template members that clang 19 and
  newer reject renamed to the existing members, as later z3 releases did.

## 0.8.0

A minor release (docs/Release.md, "Version numbers of the 0.x preview"):
shadow memories become a supported memory for application metadata, with
pair keys (`!sea.key<w>`, `sea.shadow.key`) and their SeaM rules;
`sea.box.set` writes a range of cells from a pure body, with the SeaM term
`mgen`; `sea.loop` gets the first slice of summaries
(`--summarize-loops`) and `sea-opt --sea-lift-loops` lifts CFG loops into
it. `sea-print-wto` is removed (`sea-dump-loops` replaces it). The LLVM
and solver pins are those of 0.7.1. Triage verdict differences against
v0.7.1.

### Verdict changes
- Expected, from the shadow-memory contract (see "Changes" and the
  interpreter's entries): shadow accesses are no program accesses. A run
  of `sea-run` no longer stops at a shadow access outside its object, of
  null or of a freed object (also in a program lowered by
  `sea-lower-tracking`), and under `--seam` a shadow memset, memmove,
  memhavoc or fill no longer counts as an A-INB condition.
- Expected, from the fixes: `--seam --ptr-companion` discharges a pointer
  stored before a `sea.mem.fill` kept as mfill.

### New
- `sea-vc --seam` encodes a `sea.box.set`, of a symbolic or a constant
  count, as one SeaM term, `mgen` (docs/design/BoxSet.md, "SeaM"), for a data memory of the
  exact layout with a 64-bit index and for a shadow memory with an
  address index; other sets are expanded (constant count) or refused
  (`vc.box-set-symbolic`, naming why). A read over it is decided once:
  `row.mgen-hit` (the cell number is proved in the run and aligned, e.g. a
  numeral offset from the run's start: the body at the cell number; an
  index that only an assume bounds to the run is not decided, it is
  `row.mgen`),
  `row.mgen-skip` (no cells, outside the run under a bound of the count,
  another object under A-SEP), `row.mgen-skip-unaligned` (no premise),
  `row.mgen-split` (an ite address, per leaf), else `row.mgen`, one ite;
  `mem.gen-const`: a body without the index on byte cells is an mset.
  Alignment is decided by shape only. The boundary translates a residual
  read by the read equation of the definition; `--seam-check` checks
  every firing. `--seam-box-set=symbolic` expands constant counts into
  stores instead (default `all`; see the measurement in BoxSet.md). sea-seam-export refuses a program
  with a box.set (no schema node yet).
- `sea-vc --z3-aig-max-memory=<MB>` sets z3's
  `tactic.qfbv.aig.max_memory`: z3's QF_BV tactic runs `simplify;
  solve-eqs; aig` after bit-blasting only while the process has allocated
  less than this (default 300 MB, unchanged on purpose: crossing it points
  at a query that grew). After the check of the verdict, z3's peak
  allocation in the process is the stat line `smt.z3-max-memory-mb: <n>
  aig-max-memory=<m>`. A z3 check whose tactic ran the SAT engine, with
  the peak at or above the limit, warns `smt.aig-limit-exceeded`: the
  steps may have been skipped (confirm with `--z3-param=verbose=10`:
  no `(aig` line). The `--check-inb` parts get the option and keep z3.
- `sea.box.set` (docs/design/BoxSet.md): `%m1 = sea.box.set %m0[%p] (%t)
  = 0 to %n stride s { ... sea.yield %v : <cell> }` writes cell
  p + s*t := f(t) for t < min(n, 2^(w - log2 s)), a pure integer body, the
  value of the memory's cell type. Stride 1 on data memories of the exact
  layout; any power of two on keyed and shadow memories; word layouts
  refused. sea-run executes it (a data memory's run checked as memset's
  range). The VC lowering expands a constant count into stores
  (`sea-expand-box-set`, up to 2^16 cells as memset, a warning above 1024;
  under `--seam` only with `--seam-box-set=symbolic` or for a set mgen
  does not take); a symbolic count is
  error `vc.box-set-symbolic` except under `--mem=lambda`, which encodes
  the definition for any count, and `--seam` (the mgen term below).
  `--check-inb` checks a data memory's set as one range. `sea.yield` takes any integer type (printed unless i1).
  The semantics oracle checks box.set reads against z3;
  `utils/derive-box-set.py` derives the definition against the store
  loop.
- `sea-vc --unroll-check-cuts` with `--check-inb` or `--reach`
  (docs/design/Unroll.md, "Composition with a job"): the cut check asks
  whether an execution that the job considers reaches a cut. With
  `--check-inb` the cut query is made of the instrumented program (the
  bounds checks assumed, the program's asserts dropped) and runs after an
  unsat of every part; `check-inb.discharges` keeps `unroll-bound` in
  `under=` unless no cut is reachable, and then lists the cut query's
  assumptions. With `--reach` (=checks) the cuts are targets of the run:
  a reachable cut gives status 9; cuts the lowering erased with their
  dead blocks are counted as `folded=` on `unroll-cuts:`. A finding
  (`sat`) wins and runs no cut check. The other jobs stay refused, now
  each with its reason (error `unroll.cut-check-job`).
- `sea.loop` summaries, first slice (docs/design/PureLoops.md,
  "Summaries: first slice"): optional `inv` and `post j` regions on
  `sea.loop` (pure integer ops ending in `sea.yield`, checked by the
  verifier), the context entry `*` (`ctx [*]`, input `7@[*]=v`, VC name
  `nd.7.s`), and the pass `sea-summarize-loops`, run first by `sea-vc
  --lower --summarize-loops`: each summarized loop becomes its
  obligations (asserts named `sea.summary.init` / `.step` / `.exit`) and
  one iteration from a fresh state at `[*]`. An unsat proves the
  original; a confirmed sat is `summary-cex: unconfirmed`, `result:
  unknown`, exit status 10. Loops the first slice refuses
  (`summarize.nested`, `.inner-loop`, `.state-type`,
  `.mem-pointer-pieces`, `.mem-tracked`) keep unrolling; `sea-unroll`
  keeps a site with a context outside every loop, so a summarized loop
  composes with `--unroll` of the others. `--seam` with summaries is
  refused (`summarize.seam`). Without the flag summaries are ignored. New oracle `Transforms/summarize-loops-random.test`.
- `sea-opt --sea-lift-loops`: CFG loops (the components of the weak
  topological order) become `sea.loop` ops, the inverse of
  `sea-inline-loops`, for programs in sea form after `sea-lower-seaimp`
  and `sea-lcssa` (docs/design/PureLoops.md, section 2). A loop that cannot
  be lifted stays a CFG loop with its whole nest, with one warning
  `lift.<reason>` per loop (`irreducible`, `allocation`, `site-context`,
  `seaimp`, `not-lcssa`, `memory-linearity`, `dead-code`, `terminator`,
  `nest`). Runs of the lifted program read the same (site, context)
  values as the CFG program. sea-vc does not lift. A new oracle,
  `test/Transforms/lift-loops-random.test`, checks the lift on random
  programs.

### Changes
- `sea-vc` prints `vc.goal-constant: true cause=folded|no-assert` (jsonl:
  a `stat` record with `cause`; `BRUNCH_STAT vc.goal-constant true`,
  `vc.goal-constant-cause`) when the safety goal was decided before the
  solver: every assertion true as encoded (`folded`: by the lowering's
  folds, which may use the program's facts, or by identity such as
  `x == x`), or none reachable (`no-assert`: vacuity), with `--lower` or
  without. The verdict and the exit status
  are unchanged. Under `--reach-keep-sites` the marker of a check that
  folded to true has `cond=true`, as the reference said
  (docs/reference/output-formats.md).
- `--unroll-check-cuts`: the diagnostics of the cut query's job carry the
  prefix of its other lines, `[unroll-cuts.<kind>]` (e.g.
  `unroll-cuts.merge-asserts.no-assertions` when the lowering decides
  every cut), and its `vc.goal-constant` line is relayed as
  `unroll-cuts.vc.goal-constant`; they read as the main query's before.
- `sea-vc` warns `vc.update-not-inplace` on every run of a program with a
  memory update (store, memset, memmove, mem.fill, memhavoc,
  mem.reset_modified) without `inplace`, whatever the verdict: the
  interpreter cannot run it, so a counterexample cannot be replayed. The
  `result: unknown` of such a sat has the jsonl field `reason:
  "replay-impossible"`.
- `sea-print-wto` is removed; `sea-dump-loops` replaces it: `sea-opt
  --sea-dump-loops=format=wto` prints the same `wto.*` lines on stderr,
  `--sea-dump-loops="format=wto edges=true"` the edge lines too (the old
  `edges=true`). `format=json` is the default and the loops file is
  unchanged. The text form now also sees a `sea.loop` as a loop (it prints
  the WTO of the inlined clone, as the JSON form does). Diagnostics and the
  postcondition name `sea-dump-loops`.
- Shadow memories (`sea.mem.const ... shadow`) are a supported memory for
  application metadata, with one contract (`sea.mem.const` in the dialect
  reference; docs/design/ShadowMemories.md): their values may be asserted
  on, their accesses are no program accesses (no memory-safety check in
  `sea-run`, no A-INB condition or `seam.premises` count in the VC, no
  `sea-vc --check-inb` check, no premise rule in SeaM; under `--seam` this
  now holds for memset, memmove, memhavoc and fill too, and a keyed shadow
  range no longer warns `vc.seam-companion-unmirrored`), and a
  pointer-indexed one is keyed by (object, offset) in the interpreter and
  the VC alike, offsets not wrapping. New: the index type `!sea.key<w>`
  and the op `sea.shadow.key` (2w + 1 bits: an object's base address
  above a (w + 1)-bit offset), the pass `sea-lower-shadow` (first in the
  lowering of abstract programs: pair keys for every pointer-indexed
  shadow memory not of the per-object form, single-cell loads and stores
  at `sea.ptr.base`; refusals `shadow.key-from-int`, `shadow.tracked`),
  and the SeaM rules `shadow.key-apart` (two objects' pair keys never
  meet; LAYOUT) and `shadow.key-index` (a read skips the other objects'
  writes at once; `--seam-shadow-index`, default on): per-byte metadata of
  K objects in one shadow memory costs what one memory per object costs,
  linear in K (it was quadratic), and within 2% of the same program on a
  plain memory under A-SEP: `shadow.key-in` and `shadow.key-eq` compare a
  same-object read at its offsets (`--seam-shadow-key-in`, default on), and
  the general rewrites `add.cancel-neg` / `ptrindex.cancel-neg` cancel
  x + (0 - x) in sums and pointer nodes (`--seam-cancel-neg`, default on;
  any VC with the pattern can change). A weak `print.mem` of a pair-keyed
  memory prints the pair-keyed cells in sea-vc's replay. `sea-place-static` refuses a
  pointer-indexed shadow memory `sea-lower-shadow` did not mark of the
  per-object form (`place.shadow-unlowered`). `sea-guard-null-memhavoc`
  and `sea-drop-fresh-memhavoc` leave a shadow memhavoc alone (before, a
  shadow memhavoc of null was dropped as a fresh-object havoc). A data
  memory whose start term equals a shadow one
  (`vc.seam-shadow-shared-start`) keeps its A-INB accounting (before, its
  loads and stores were not counted). New refusals, in `sea-vc`'s
  lowering (`sea-verify-shadow`) and in `sea-run`: `shadow.mixed-chain`,
  `shadow.memmove-mixed`, `shadow.pointer-cell`; sea-summarize-loops
  refuses a loop whose state holds a shadow memory
  (`summarize.shadow-state`). The `vc.seam-companion-unmirrored` warning
  now says what to do. The `check-inb` manifest's `discharge` object has
  `shadow_room` (always 0).

- `sea-expand-mem-fill` is bounded as memset and box.set: a fill of more
  than 2^16 cells is error `vc.mem-fill-large` (`--seam` keeps the fills
  of byte memories as one term), above 1024 cells a warning
  `vc.mem-fill-expanded-large`. Programs with a fill above 2^16 expanded
  cells used to verify without `--seam` and are now refused.

### Interpreter (`sea-run`)
- The interpreter's limit errors (cell limits of memset / memmove /
  memhavoc, `sea.mem.fill` and `sea.box.set`, box.set's offsets beyond
  2^63, `--max-poison-sets`) and the `sea.shadow.key` refusals of an
  abstract base set the error kind `limit` themselves instead
  of through the default of an error without a kind. No output changes.
- Print ops (`sea.print`, `sea.print.mem`, scopes) no longer count as
  steps: a program with prints reaches `--max-steps` where its print-free
  twin does, with or without `--print=off`, and `steps:` counts the
  other ops only.
- A `sea.shadow.key` of an abstract base in a `sea.box.all` body is the
  key outside a body, (object << (w + 1)) | offset, with the same
  refusals (a base off its object's start, an object id that does not fit
  the base bits). Before, the body dropped the base's object: the keys
  were plain offsets, cells no access outside the box writes (a
  `box.all` over shadow cells that fails halted), and neither refusal
  applied. The other pointer ops of a body
  (`sea.ptr.*`, pointer selects, structs, loads) already ran as outside;
  a `sea.box.set` body admits integer ops only.
- `sea.mem.fill` stops at the interpreter's cell limit (2^20, as memset):
  a larger fill is refused with the limit error instead of running for
  hours.
- The overlap check of the `unaligned` word layout no longer depends on
  the order of accesses: every cell an access touched counts, also a read
  of the `sea.mem.const` fill and each cell of a memhavoc (before, only
  stored and input cells: a fill read then an overlapping store ran, the
  reverse order stopped; two overlapping fill reads gave one byte two
  values). A memhavoc cell that runs past the range's edge (a havoc of
  [0, 8) and a cell at 6) is the same overlap error (before, the cell at 6
  was havocked whole, bytes 8..9 included). sea-vc keys unaligned cells by
  their start, independent (warning `vc.unaligned-layout`, now also for a
  `sea.mem.const` root: before it was given for a `sea.mem.nondet` root
  only), so a counterexample through an overlap ends
  `vc.replay-impossible`, result unknown.
- `sea-run` refuses the two preconditions of `sea.shadow.key`
  (docs/design/ShadowMemories.md, 3.1) instead of running past them: a
  base that is not the start of its object (before, the abstract key
  ignored the base's offset, so key(p + 4, o) was key(p, o), unlike the
  placed key), and a step through a key's cells that carries out of its
  w + 1 offset bits (before, the carry reached the next object's keys; a
  pointer-indexed shadow memory wrapped to offset 0 of the same object).
  The base check applies to abstract (`!sea.ptr`) bases; an `!sea.addr`
  base is not checked. sea-lower-shadow's keys meet both; the VC checks
  neither.
- Shadow-memory accesses are no longer bounds-, null- or
  liveness-checked: a key outside its object is a key (counted:
  `interp.shadow-outside: <n>` after `steps:` when n > 0), offsets of a
  pointer-indexed shadow memory do not wrap (a cell past offset 2^w - 1 is
  its own), and a shadow memhavoc of null is not the `--memhavoc-null`
  no-op. This also holds for a program lowered by `sea-lower-tracking`
  and run by `sea-run`: its shadow loads at `sea.ptr.base` of null or of a
  freed object no longer stop the run.
- `sea-run` prints `assert-ctx: [i,j]` for an `assert-failed` run inside a
  loop (CFG loop or `sea.loop`): the iteration context of the failing
  assert, as `ctx=` of a nondet read (jsonl `assert_ctx`); it survives
  `sea-merge-asserts`. `sea-vc --replay-original` prints
  `replay.original: assert-ctx:` for the original program's run, since the
  lowered unrolled program has no contexts. No line outside loops.
- Inputs by name: `sea-run --input=<callee>=<v>` (a memory cell:
  `<mem.nondet name>@<addr>=<v>`), also in the hand-written lines of
  `--input-file` and `--corpus` and the keys of `--fuzz-serve` requests,
  when the name is the callee of exactly one site; an unknown or ambiguous name is an error listing the names or
  the sites. A key of decimal digits stays a site number.
- A saved run's `nondet:` line whose `callee=` is not the callee of the
  site it names is warned `interp.input-callee-mismatch` (`sea-run
  --input-file`, `--corpus`, `sea-vc --reach-corpus`); the value is still
  used by site number. `sea-run --input-file=<f> --input-match=callee`
  takes the site the callee names instead (one value site per callee;
  `memread:` lines are an error then).
- Fuzz ranges (docs/reference/fuzzing.md, Ranges): each conjunct of an
  assume is normalised before it is matched, so `(and (sge x 0) (slt x
  K))` (also in two assumes when the `sge` one dominates, and `sle`), `(ult (sub n 1) K)`, `(ugt K x)`
  and `(ult x n)` with n another site now give ranges, as `(ult x K)` and
  `(ule x E)` did. `--fuzz-sites` lists a comparison of a site that gives
  no range as `fuzz.range-unread: <assume> site=<n> reason=<why>`;
  `fuzz.ranges` ends with `unread=<n>`. With such bounds, far fewer trials
  are blocked: 8 sites bounded by `sge 0` / `slt 16`, 98.4 % blocked
  before, 66.1 % after; 8 sites bounded by `ult k n`, 100 % before,
  67.2 % after (`ult k 16`: 67.0 %).

### Fixes
- `sea-vc --seam --seam-wide`: every wide access to a key-indexed
  (pair-keyed shadow) memory now splits into bytes, so the `shadow.key-step`
  refusal applies; before, all stayed whole as width terms. An access of at
  least 2^w + 2 bytes (w <= 20) gave a false unsat. Wide terms are not used
  for key-indexed memories (docs/design/SeaM-mixed-width.md).
- `sea-vc --seam --ptr-companion`: the pointer companion steps through a
  `sea.mem.fill` kept as mfill as through a memset (it restarted fresh, so a
  pointer stored before the fill was not discharged).
- SeaM, pair-keyed shadow memories: a same-object in-test compares the
  w-bit offsets with a borrow test (`shadow.key-in`, exact), not their
  w + 2-bit zero extensions, which z3 could not cancel; a read through a
  memmove between pair-keyed memories reads the source at a pair key of
  the source object (`shadow.key-copy`, exact; `--seam-shadow-key-copy`,
  default on). Programs with shared row offsets in metadata keys went
  from a timeout back to the time of address keys
  (docs/design/ShadowMemories.md, 9.4). Queries without shadow memories
  do not change.
- `sea-merge-asserts` refuses a program with a `sea.loop`
  (`merge-asserts.loop-op`, inline it first with `sea-inline-loops`); it
  produced invalid IR (a branch to a block of another region).
- `sea-run`: a site, context and cell given twice in one `--input-file`
  (hand-written lines), or in both `--input-file` and `--input`, is also an
  `interp.input-duplicate` error; the records of a saved run are exempt.
- `place.out-of-space` for a stack object (the seahorn layout) names the
  stack window (its base, 9 MiB) and the bytes the stack objects request,
  and suggests `sea.malloc` for large objects; it said "a 64-bit address
  space".

## 0.7.1

A patch release of 0.7.0 (docs/Release.md, "Version numbers of the 0.x
preview"): two fixes. The LLVM and solver pins are those of 0.7.0. No
verdict changes; triage differences against v0.7.0.

### Fixes
- `sea-run`, replay and fuzz inputs: `<site>@[]=v` gives the value in the
  empty context only, as documented. 0.7.0 keyed the empty context like
  every context, so on an unrolled program `7@[]=v` also fed the copies of
  site 7 in `[0]`, `[1]`, ... The lookup tries the exact context first,
  then `<site>=v` (every context), for nondet sites and memory cells. The
  inputs made from a model use the exact context. The fuzzer still prints
  a read in the empty context as `<site>=v`. A site, context and cell given
  twice in `--input` is an error (`interp.input-duplicate`) instead of the
  last value winning; `--input-file` is unchanged. (#199)
- macOS: `Transforms/print-wto-deep.test` and `VC/deep-cfg.test` failed,
  so a build of 0.7.0 from source failed `check-sea` there. lit's built-in
  `ulimit -s` sets the stack limit through Python's `setrlimit`, which
  fails on macOS; the tests now set it in `sh`. The programs were not
  affected. (#200)

## 0.7.0

A minor release (docs/Release.md, "Version numbers of the 0.x preview"):
`sea-vc` can unroll loops to a bound (`--unroll`), and two defaults that
verdicts rest on change (`--ptr-meta-root=zero` and `--place-redzone=1`).
The release also fixes `--seam` and `--check-inb` soundness defects, reads
constant memories as their value in every configuration, and adds the exit
status 9 and the output lines of the unroll cut check. The LLVM and solver
pins are those of 0.6.1. Triage verdict differences against v0.6.1.

SeaM gains the rules `row.const-array` and `wide.const-array` (#186), the
provenance guards (#182, #184, #188) and the premise checks of #184. The
parity check against the Lean model of SeaM covers them (docs/Release.md,
"Formal foundations").

### Verdict changes
- Expected, from the changed defaults (see "Changed defaults"): a harness
  that assumes that a pointer loaded from a never-written cell is
  dereferenceable is now vacuous (`fat.ptr-load-unwritten` warns).
  `--ptr-meta-root=free` restores the previous companions.
- Expected, from the soundness fixes: a program on which `--seam`
  answered `unsat` although plain `--lower` was `sat` (#182), a
  `--check-inb` discharge against stale pointer metadata (#181), and a
  load folded away that replay reports as a broken no-clobber claim
  (#191, `sat` before, `unknown` after). A `--seam-check` run with a
  premise-false firing ends in `result: unknown`, exit 5 (#183).
- Measured against v0.6.1 with the default configuration: crafted (20
  jobs), stellar (119), nki (356) and a firedancer sample (83 jobs) give
  the same verdict on every job (0 verdict changes), with the same
  warning kinds on the same jobs. The firedancer sample is the 64 smoke
  and quick jobs and every third full or hard job by name. Both sides ran
  `bench.py gate hard --par 4 --no-counters` with the same LLVM and
  solver pins. On 6 firedancer jobs `seam.premises-accesses` grows by 1
  to 6: #191 keeps one-byte loads that 0.6.1 forwarded from a store a
  consumer may clobber.
- `--check-inb` on the same firedancer sample: 81 of 83 jobs keep their
  status. `h2fc-blowup-rx-end` and `h2fc-blowup-rx-proof-ns1` go from
  `unknown` (exit 2, replay mismatches) to `sat`, from the zero default:
  their harness never writes the stream pointers of the connection
  (`grpc_fc_cb.c:61`), so the first access through one is `sat` (as in
  0.6.1, now replayed cleanly) and every check behind it is vacuously
  `unsat`. `fat.ptr-load-unwritten` names those loads; `--ptr-meta-root=free`
  gives the 0.6.1 result. 34 jobs now list `ptr-meta-intact` in
  `under=`: 0.6.1 did not report that assumption although the queries
  rested on it (#181); their statuses are unchanged.
- Per pull request, on vcc (228 jobs), the queries of the default
  configuration are identical to the base except where stated: 4
  `linked_list` queries change under `--ptr-meta-root=zero` (#185); 36
  queries change under the constant-memory load fold, all both unsat and
  equivalent by z3 (#187); under `--seam`, 44 queries change under
  `row.const-array`, all both unsat and equivalent by z3 (#186).
  `--place-slots=none` gives one model difference (`mem_realloc_unsafe`,
  sat on both sides) (#181).
- Under `--reach`, an assume that folds to true stops being a target
  unless `--reach-keep-sites` is given. This was existing behaviour; the
  constant-memory load fold reaches it more often (#187).

### Loops: bounded unrolling
`sea-vc` accepted only programs without loops. With `--unroll=k` it
removes the loops of a program by unrolling before the VC lowering
(docs/design/Unroll.md). The SeaHorn exporter emits loop-free programs
today, so `--unroll` applies to hand-written sea and seaimp programs, not
to the exports of C programs. (#193, #194, #196)
- `sea-vc --lower --unroll=k` runs `sea-lcssa`, then `sea-unroll{bound=k}`,
  then `sea-lower-seaimp`, so unrolling happens at the seaimp level.
  Programs without loops are unchanged. (#193)
- `sea-lcssa`: loop-closed SSA over the weak topological order (WTO). A
  value used outside its loop goes through exit block arguments; memory
  versions are treated like any value. (#193)
- `sea-unroll{bound=k}`: reducible loops in LCSSA form get copies per
  (block, context). A feedback edge at the bound goes to a cut,
  `sea.unreachable {sea.unroll_cut}`. Irreducible CFGs are refused
  (`unroll.irreducible`). It reports `unroll: bound=k copies=n cuts=m
  loops=l`. (#193)
- The bound is an assumption: an answer with cuts prints
  `assume.unroll-bound: cuts=<m> bound=<k>`, and the answer holds only for
  executions in which every loop head runs at most the bound. Every job
  path (`--check-inb` `under=`, the check jobs, `--reach`, `--split`,
  `--vcgen-only`, the `--smt2` header) reports it; the count is read from
  the program's `sea.unroll` attribute, so a dumped unrolled program
  reports it too. (#193, #194)
- Contexts on sites: every nondet-site op carries a context,
  `sea.nondet "x" [7] ctx [3, 0]`, and (site, context) is unique. Every
  consumer that names a site (VC constants, memhavoc arrays, placement
  object names, prints, `sea-seam-export`'s `"ctx"`) uses the key
  `7.3.0` (`sea::siteKey`). `utils/encoding-diff.py` reads site keys with
  a context. (#193)
- Replay of loop programs: the interpreter applies the WTO edge rule of
  `sea-unroll` to a reducible program, so a site gets the same context as
  its unrolled copy, and nondet values are looked up by (site, context).
  Inputs: `7=v` holds in every context, `7@[3,0]=v` overrides one, cells
  are `7@[3,0]@16=v`; `nondet:` and `memread:` lines carry `ctx=[..]`. A
  sat under `--unroll` replays; `--replay-original` replays on the program
  with its loops, and a mapping miss is undetermined, not a mismatch.
  Irreducible programs stay untracked. (#194)
- `--unroll-check-cuts` (with `--unroll`): after an unsat, a separate
  query (`sea-unroll-cut-query`, run as a child `sea-vc`, with the
  program's asserts assumed) asks whether a cut is reachable. Unsat:
  `unroll-cuts: unreachable`, and the answer no longer rests on the
  bound. A reachable cut confirmed by replay: `unroll-bound-reached:
  head=<id> ctx=[..]`, exit status 9 (unknown because of the bound, not
  unsafe). Unknown: exit 3. After each sat whose replay reaches a cut, the
  cut is blocked and the query runs again, so every reachable cut is
  reported: one `unroll-bound-reached:` line per cut, sorted by head and
  context, then `unroll-cuts: <status> cuts= reached= [incomplete=]`. A
  cut behind another loop's bound appears only once that bound is raised.
  The child's ledger lines are relayed as `unroll-cuts.<line>`, those of
  the last round only. (#194, #196)
- The cut check is a vacuity query and is refused together with another
  query (`--check-inb`, the check jobs, `--reach`, `--split*`, `--smt2`,
  `--vcgen-only`). To combine them, dump the cut query with `sea-opt` and
  run the job on it (docs/design/Unroll.md shows the commands). (#194)
- `--unroll-at=<head>=<k>` (pass option `at=`): the bound of one loop. An
  inner bound applies per outer iteration. An id that heads no loop is
  `unroll.unknown-head`. (#196)
- The loops file (docs/reference/loops-file.md, version 1): a JSON loop
  tree with head id, location, depth, children, exits, bound, reached
  contexts and `cut_check`. Written by `--unroll-loops-out` or
  `sea-opt --sea-dump-loops`, read by `--unroll-bounds`. Precedence:
  `--unroll-at`, then the file, then `--unroll`. A test runs the loop of
  the tools: dump the reached cuts, raise the bounds, rerun, unreachable.
  (#196)
- Fix: `--unroll` with `--check-inb` failed every part, because the parts
  got `--unroll` without `--lower`. The parts now get the program after
  unrolling and none of the unroll options. (#196)
- `sea-print-wto`: prints the WTO of each program on stderr (Bourdoncle's
  notation; `edges=true` adds the edge classification), and checks it
  against `mlir::CFGLoopInfo` on reducible CFGs. (#190)

### Changed defaults
These change what a verdict rests on, which is why this is 0.7.0 and not
0.6.2.
- `--ptr-meta-root=zero|free`, default `zero` (`free` is the previous
  behaviour). The offset and size companions of a root memory
  (`sea.mem.nondet`, `sea.mem.const`) are the constant 0, the metadata of
  a pointer made from an integer: the metadata of a never-written cell is
  0, and a pointer loaded from it has size 0 and is not dereferenceable.
  An assume that such a pointer is dereferenceable blocks, so a harness
  that means it as an arbitrary input pointer is vacuous there. The
  lowering warns `fat.ptr-load-unwritten` for a pointer load from a
  memory no pointer store, memset or fill reaches (`vc.ptr-load-unwritten:
  <n>`). Without integer writes and partial pointer writes into a
  pointer-holding memory, the queries of loaded pointers need no
  `ptr-meta-intact` (`vc.ptr-meta-root: zero intact=syntax unchecked=<n>
  aligned-ptr-writes=<n>`; it relies on the trusted `align` of those
  pointer writes). (#185)
- `--place-redzone=<units>`, default 1 (0 is refused). Placement leaves a
  redzone after every object, so one past the end of an object is never
  the base of the next. Slotted placement (`--place-slots=aligned`, the
  default) does not move; `--place-slots=none` is SeaHorn packing plus the
  redzone. A `--place-in` file without the gap is the error
  `place.in-redzone`, so a `--place-out` file written with
  `--place-slots=none` by an earlier version is refused. (#181)
- New named assumption `ptr-meta-intact` (the default `--ptr-meta-addr=off`):
  every query that reads the metadata of a loaded pointer without an
  address check names it, in `under=` of `--check-inb` and on an
  `assume.ptr-meta-intact: unchecked=<n> loads=<n>` line. It is a new
  line in the output of runs that did not print it. (#181)
- Constant memories are read as their value in every configuration: a
  `sea.load` of a `sea.mem.const` folds in MLIR, and the VC reads a
  constant array as its value without the rewriter. See "Performance and
  encoding". (#187)

### Soundness fixes
- Provenance guards in SeaM. `--seam` answered `unsat` on three programs
  that are `sat` with plain `--lower` (`--check-inb` still discharged):
  `ite.same` kept one branch of a pointer select whose branches have equal
  values but point into different objects; the same through memory (the
  bytes of two stored pointers, then load-resolve); and `view` of a node
  over a loaded pointer took another object's base. Every object decision
  now uses an object that is none or the pointer's metadata object
  (docs/design/SeaM.md, "Soundness stance"). `ite.same` also refuses
  branches of unequal provenance (#184) and, at nested pointer positions,
  branches whose canonical forms with every sum wrapped as a node differ
  (#188). New counters: `view.prov-refused`, `arm.prov-refused`,
  `ite.same-access-refused`, `ite.same-erase-refused`,
  `ite.same-walk-cap`, `ite.same-prov-refused`,
  `ite.same-prov-nested-refused`. On vcc and nki the refusal counters are
  0, and no `sea-vc` input is known to build the nested sums. (#182, #184,
  #188)
- Counted A-INB premises are checked: `--seam-check-inb-premise` now
  checks the premise of `wow.commute`, `smap.commute`, `row.smap-skip` and
  `cmp.size0-vacuous`, which counted a premise but never called the
  check. The rewriting is unchanged; the counters change only under the
  flag. (#184)
- `--seam-check` reports a firing whose premise is unsatisfiable as
  `premise-false` (before: `unexpressible: vacuous premise`, exit 0): a
  `seam-check-premise-false:` line per firing, `premise-false=` in the
  summary, error `seam.check-premise-false`, `result: unknown`, exit
  status 5. There is no dead-path filter. A premise check that ends
  neither sat nor unsat skips the validity query and counts as `unknown`
  (`reason=premise-unknown`). `bench.py` reports the verdict
  `premise-false`; `fuzz-seam.py` accepts status 5 in conditional variants
  only with `invalid=0 failed=0 premise-false>0`. (#183)
- `--check-inb` and stale pointer metadata: pointer bytes copied as
  integers, or partly overwritten by another pointer store, leave stale
  fat-pointer metadata; `--check-inb` then discharged A-INB against the
  wrong object, and `--seam` could answer unsat on a satisfiable program.
  Now `ptr-meta-intact` is named for every unchecked query, partial
  pointer writes are counted, and placement leaves a redzone (see
  "Changed defaults"). `--ptr-meta-addr=check` closes it for the
  `--check-inb` bounds checks (see "New flags"). (#181)
- The load canonicalization kept a load that an earlier consumer may
  clobber. `ForwardStoredValue` (`load(store(m, a, v), a) -> v`) did not
  check the Mem-SSA no-clobber claim: an `inplace` consumer of the stored
  version that may run before the load, and writes the read cells, makes
  the program broken; replay reports that (`no-clobber-violated`) only
  while the load stays, and forwarding hid it (`sat` instead of
  `unknown`, exit 2). Both load folders now use one guard,
  `mayBeClobberedBefore`: a consumer that provably writes outside the read
  cells (exact modulo 2^w, no object premise) does not block, a common
  non-constant address root counts only when it has one value over the
  window. On vcc the counts are unchanged (452 `load-stored` folds, 69
  `load-const-mem`). (#191)
- A load of a `sea.mem.const` folds only for a constant (splat) value. The
  fold of one cell of a non-constant value, `from_bits(to_bits(a))`, gave a
  loaded pointer the object of `a` under `--seam` (a provenance gain). It
  is not known to matter: `sea.addr.to_bits` exists only after placement.
  (#192)
- The const-array fold (`row.const-array`, `wide.const-array`) is refused
  when the value contains a pointer marker (`addr.to_bits` of a pointer
  stored as the constant), counted as `row.const-array-ptr-refused`. The
  VC's own read of a constant array uses the same refusal. (#186, #187)
- `--vc-fold-top-eqs`: a fact `T = c` could lose its defining conjunct
  between rounds, which would leave the query weaker than the input (an
  unsat stayed correct; a sat or a `--smt2` dump could be wrong). The
  hole is latent: no rule found loses an owner, and the counter is 0 on
  every completed benchmark job. A lost fact is re-added after the last
  round; the `vc.fold-top-eqs` line gains `re-added=` and
  `re-added-const=`. (#176)
- Deep terms and CFGs overflowed the stack. `flatDeep` and `widthOf` of the
  SeaM rules, `LinearForms::of`, the Yices const-array select rewrite
  (which is also no longer exponential on shared memory merges) and
  `hasConstArrayLeaf`, the chain operators of the Yices marshaller, and the
  loop check of the BMC form are iterative, in the same order, so terms are
  created in the same order. (#180)
- `--check-inb` read the program's attributes after the program split had
  erased the program (a use-after-free that could crash it with or without
  `--ptr-int-idiom`). (#177)

### Performance and encoding
- Constant memories are read as their value in every configuration, not
  only under `--seam`. In MLIR, a `sea.load` whose memory is a
  `sea.mem.const` folds to the value over its cells (integers only;
  refused for pointer-indexed memories, word layouts, `align` above 1, a
  GEP no-wrap promise on the address chain, and a consumer that may clobber
  the cells). On vcc it fires 69 times, on shadow-memory reads. In the VC,
  a read directly over a constant array emits its value. Default-mode
  queries on vcc that carry the nonportable const-array note: 66 to 42.
  (#187)
- Under `--seam` and `--simplify`, SeaM reads a constant array as its value
  (`row.const-array`, `wide.const-array`), so reads that walk down to a
  constant start memory (shadow memories, zero metadata roots) now fold. On
  vcc, `--lower --widen-memory=8 --seam`: it fires 211 times, queries with
  the const-array note 44 to 0, query bytes -0.3%, premise totals
  unchanged. (#186)
- Block-order reachability for the load folds' no-clobber guard
  (`ReachesBlock`, `BlockOrder.h`): it answers from a cached topological
  block order in loop-free regions and falls back to the backward walk
  otherwise. `sea-canonicalize` (upstream canonicalize inside the order's
  cache scope) replaces canonicalize in the VC lowering and in
  `sea-prune-edges`; `lower.pass` and `--mlir-timing` name this step
  `sea-canonicalize`. On unrolled programs (20 diamonds, k=200): wall 17.8
  to 7.9 s, canonicalize 10.8 to 0.44 s. Lowerings are byte-identical to
  main on 191 test inputs. A future LLVM bump must check that every CFG
  change notifies the greedy driver's listener. (#195)
- Under `--ptr-meta-root=zero`, the 4 changed `linked_list` queries of vcc
  have fewer Ackermann pairs (3 to 1) and stay unsat on z3, Yices and
  Bitwuzla in under 0.33 s. (#185)
- `--ptr-meta-addr=off|check`, `check` opt-in (see "New flags").
- Against v0.6.1, default configuration, release builds, 4 jobs at a
  time, CPU time in total: vcc (234 jobs, median of 3 runs) 153.2 to
  150.8 s (-1.5%), stellar (119) 811.5 to 806.9 s (-0.6%), nki (356) 582.9
  to 592.9 s (+1.7%), the firedancer sample (83) 11078 to 11075 s (0.0%).
  Wall time moves the same way; peak RSS of the largest job is unchanged
  (firedancer 13.8 GB). No job moves by more than 5 s; no verdict
  changes.

### New flags and features
- `--ptr-meta-addr=off|check` (default `off`): `check` adds the address
  the metadata belongs to as a third companion, stored and copied with the
  others, and every `--check-inb` bounds check of a loaded pointer also
  requires the pointer's address to be that one (`check-inb.ptr-meta:`
  lines). The check rests on `ptr-int-copy-inb` when the program has an
  integer load from a pointer-holding memory and an integer write into
  one, or a pointer store or memmove that may cover part of a stored
  pointer (`assume.ptr-int-copy-inb: checked=<n> int-loads=<n>
  partial-ptr-writes=<n>`). One case is marked a hypothesis in
  docs/design/CheckInb.md: whether bytes mixed from two in-bounds pointers
  can form another object's address. On vcc (218 abstract programs) all
  discharge in both modes. (#181)
- `--ptr-int-idiom` (off; `sea-opt --sea-ptr-int-idiom`;
  `--sea-vc-lower='ptr-int-idiom=true'`): `sea-ptr-int-idiom` turns
  `from_int(select(c, 0, to_int p))` into `select(c, null, p)` and
  `from_int(and(sext(b : i1), to_int p))` into `select(b, p, null)`. The
  result keeps `p`'s object, which rests on the named assumption
  `ptrint-provenance`, reported as `assume.ptrint-provenance: select=<n>
  mask=<n>` and listed in `--check-inb`'s `under=`. (#177)
- `--place-redzone`, `--ptr-meta-root`, `--unroll`, `--unroll-at`,
  `--unroll-check-cuts`, `--unroll-bounds`, `--unroll-loops-out`: see
  above.
- Build: `-DSEA_EXPENSIVE_CHECKS=ON|OFF` (default ON for Debug only) builds
  checks of IR handle lifetimes: `sea-split-asserts` is marked as the pass
  that consumes its program, the work lists of `sea-ptr-int-idiom` and
  `sea-box-all` are checked against erased ops, and `sea-vc` compares an
  IR fingerprint at the start and end of every VC run. `--version` says
  when they are built in. (#179)
- Build: `-DLLVM_USE_SANITIZER="Address;Undefined"` builds with ASan and
  UBSan (docs/agents/gates.md, "Sanitizers"); lit gets the features `asan`
  and `ubsan`, and 11 tests that set `RLIMIT_AS` are `UNSUPPORTED: asan`.
  Overflows inside bump-allocated memory are not reported. (#180)

### Output and tools
- Exit status 9 (`--unroll-check-cuts`: unsat within the bound and a cut is
  reachable; `result: unknown`). Exit status 5, until now an invalid
  `--seam-check` rewrite, also covers a premise-false firing and takes
  precedence over 0, 2, 3 and 4, not over 1 (docs/reference/output-formats.md,
  exit statuses). (#183, #194)
- New lines: `unroll:`, `assume.unroll-bound:`, `unroll-cuts:`,
  `unroll-bound-reached:`, `unroll-cuts.<line>`, `assume.ptr-meta-intact:`,
  `assume.ptr-int-copy-inb:`, `assume.ptrint-provenance:`,
  `vc.ptr-load-unwritten:`, `vc.ptr-meta-root:`, `check-inb.ptr-meta:`,
  `seam-check-premise-false:`, with `premise-false=` on the `seam-check:`
  line, and `re-added=` on `vc.fold-top-eqs:`. New fatal or warning kinds:
  `interp.site-context`, `unroll.irreducible`, `unroll.unknown-head`,
  `seam.check-premise-false`, `place.in-redzone`, `fat.ptr-load-unwritten`.
  Consumers that parse `under=` of `--check-inb` see the new assumption
  names.
- `sea-run`, replay and fuzz inputs accept a context on a site
  (`7@[3,0]=v`, `7@[3,0]@16=v` for a cell). Until #194, sea-run, replay
  and fuzz refused every context (`interp.site-context`); it now remains
  only for a site with a context inside a loop of the program, where the
  context is ambiguous. (#193, #194)
- Tools: `sea-print-wto` (#190), `sea-dump-loops` (#196), `sea-lcssa`,
  `sea-unroll`, `sea-unroll-cut-query`, `sea-ptr-int-idiom` and
  `sea-canonicalize` as `sea-opt` passes. The loops file:
  docs/reference/loops-file.md.

### CI, build and docs
- `release-test.yml` gains a `homebrew-macos` job on `macos-26`, started by
  hand with a tap ref after the macOS bottle is added: it checks the
  formula's version and that a bottle exists, installs `sea-mlir` from the
  bottle, and runs `brew linkage --test --strict`, `brew test` and
  `docker/smoke/check.sh` on the keg. Off Linux, the smoke checks `libs`
  and `build-paths` report `skipped` instead of `pass`.
  `packaging/homebrew/README.md` records three problems of the 0.6.1
  `arm64_tahoe` bottle build. (#174)
- The README and "Build and install" start with installing a release
  (Homebrew, or the Linux tarball). (#175)
- docs/reference/semantics.md, "Formal semantics (sea-bed)", links the Lean
  formalization of the core of the dialect. (#178)
- docs/design/Unroll.md: the design of the unrolling, with the decisions
  and the implemented steps. (#189)
- `bench.py gate`: a job marked `established: replay-mismatch` that ends
  in a replay mismatch (exit 2) is an expected outcome, counted as
  `expected-mismatch: N`; a marked job that no longer mismatches is
  reported as `mismatch-gone:` and judged as usual. Unmarked jobs still
  fail on exit 2 (docs/Benchmarks.md). (#197)

### Known limits
- `--unroll` applies to hand-written and seaimp programs. The SeaHorn
  exporter emits loop-free programs, so a C program does not reach it.
- The cut check is a vacuity query: it does not combine with `--check-inb`,
  `--reach`, `--split*`, `--smt2` or `--vcgen-only` in one run. A cut
  behind another loop's bound appears only after that bound is raised.
  Irreducible CFGs are refused by `sea-unroll`.
- The no-clobber guard of the load folds falls back to a backward walk
  over blocks where the block order does not apply (a CFG with a cycle),
  which is quadratic on long block chains (8000 blocks: 2.9 s against
  0.26 s, measured on #191 before the block order, #195).

## 0.6.1

A patch release of 0.6.0 (docs/Release.md, "Version numbers of the 0.x
preview"): fixes, and the first version that builds on macOS. The LLVM and
solver pins are those of 0.6.0. No change is expected to move a verdict of
a valid program; programs that the stricter verifier now rejects are
listed below. Triage verdict differences against v0.6.0.

### macOS
- sea-mlir and its Homebrew formula build on macOS (arm64); the formula's
  build runs `check-sea`. `mpz_class` gains overloads for `unsigned long
  long`, which is `uint64_t` on macOS; `utils/build-macos.sh` finds GMP for
  Bitwuzla and Boost's headers for sea-mlir. (#165)
- `--mem-limit` on macOS, which refuses any finite `RLIMIT_AS`: `sea-vc`
  sets no process limit there and warns `vc.mem-limit-unenforced` instead
  of failing; `sea-reduce-test` and `bench.py` set the cap only where the
  platform accepts it. The `--max-rss` tests run only where `/proc`
  exists. (#165)
- `packaging/homebrew/README.md`, "Bottles: macOS": how to build, test and
  upload an arm64 bottle. macOS bottles are built by hand and added to the
  tap after the Linux release; there is no macOS tarball. (#167)

### Fixes
- `--solver=yices` aborted with "term contains lambdas" when it evaluated
  a model over a constant memory (`sea.mem.const`), for example in the
  replay of a sat result. Selects over a constant array are now expanded
  for evaluated terms as for asserted and assumed ones, and the Yices
  marshaller refuses a constant array outside a select instead of encoding
  a lambda. (#171)
- A load or store on a keyed memory must be exactly one cell; the verifier
  rejected only widths that were not a multiple of the cell, and the
  interpreter and the VC read a wider access as consecutive cells.
  `seaimp.load` and `seaimp.store` follow the same rule.
  `sea-lower-fat-pointers` (the only producer of keyed memories) reports
  `fat.mixed-pointer-width` for a pointer of another width than the
  memory's index, where it produced invalid IR. (#169)
- `sea-run` warns `interp.memmove-earlier-version` and
  `interp.is-modified-earlier-version` when a `sea.memmove` source or a
  `sea.mem.is_modified` operand is an earlier memory version: the
  interpreter reads the current contents there, the VC the version named.
  Both stay allowed (SeaHorn exports use them). The replay reports them
  (`interp.earlier-version-memmoves`, and `earlier-version-memmoves=`,
  `earlier-version-is-modified=` in `replay.original`), and
  `no-clobber-violated` names a memmove that a mismatched value depends
  on. (#168)
- The unsat smoke program of the release checks was vacuous: its assertion
  folded away during `--lower` (`merge-asserts.no-assertions`), so
  `result: unsat` was trivial. The new program keeps its assertion. The
  smoke checks, `utils/build-macos.sh` and the formula test fail on
  `no-assertions`. (#170)

### Known limits
- With `--solver=yices`, evaluating a model over a long store chain over a
  constant memory is quadratic inside Yices: about 540 s of replay at 2000
  stores.
- With Yices, a constant array outside a select (memory equality,
  `--seam-check`) is still a fatal error, not a refusal with a diagnostic.

### Docs
- `sea.ptr.nondet`: `sea.ptr.dereferenceable` of its pointer is 0 for
  every length above 0 and 1 for length 0. (#169)

## 0.6.0

A minor release: the output of `sea-vc` changes (one settled `result:` line
per run, the `solver-answer:` line, the header of `--smt2` dumps, new fatal
kinds) and `--z3-logic` refuses a query outside its logic
(docs/Release.md, "Version numbers of the 0.x preview"). It is the first
release with binary artifacts: two Linux x86-64 tarballs (sea-mlir, and a
bundle with SeaHorn) on the GitHub release. The Homebrew formulae and a
macOS build guide are included; the tap is not published and macOS has not
been built. The solver pins are those of 0.5.0 (z3
master `bbd46c9`, Yices 2.8.0, Bitwuzla 0.9.1). Triage verdict differences
against v0.5.0.

0.6.0 has not had a full check against the Lean model of SeaM. The last
full parity check was at `19a433a`. For this release, the fold of
top-level equalities (`--vc-fold-top-eqs`, on by default) was checked
against its correctness obligation in the code, and the two defects found
there were fixed (#163). The other changes since `19a433a` have not been
checked against the model. No known soundness defect is open
(docs/Release.md, "Formal foundations").

### Verdict changes
- Measured against v0.5.0 with the default configuration: vcc (228 jobs)
  and firedancer hard (120 jobs) give the same verdict on every job (vcc:
  227 unsat, 1 sat; firedancer: 64 sat, 26 unsat, 23 timeouts, 6 unknown)
  and no replay mismatch. On both, `txn-mut-datasz-nonstrict` ends in a
  memory error of `--replay-original`, a known premise case of that job.
- None are expected from the code changes. The default configuration
  builds the same queries as 0.5.0 (checked on vcc: 228 of 228 queries
  identical; a run without `--z3-logic` is byte-identical). The new
  options are off by default. (#151, #149)
- Under `--seam`, a `sea.mem.fill` of a byte memory is now one `mfill` term
  instead of one store per byte, so the query of a program with such a
  fill differs from 0.5.0 (the verdict is expected to be the same). No
  benchmark suite contains `sea.mem.fill` yet. (#148)
- A run that printed `result: sat` and then failed the replay now prints
  `result: unknown` (see the output changes). This changes the reported
  verdict line, not the solver's answer. (#150)
- With an explicit `--z3-logic=L`, a query outside `L` is refused. Before,
  z3 skipped the terms outside its logic and could answer a wrong `sat`
  (an array query under `QF_BV`). (#149)

### Output and command-line changes
- `sea-vc` prints one settled `result:` line per run. After the solver
  check it prints `solver-answer: sat|unsat|unknown`. `result: sat` and
  `result: unsat` (and the `BRUNCH_STAT` line) now mean a confirmed answer
  and come with exit 0: a sat whose replay confirmed it, with no failed
  `--seam-check` (exit 5) and no unproven `--narrow-check` (exit 7). Every
  other ending prints `result: unknown`: replay mismatch (exit 2), a
  premise failure and the other exit 4 outcomes, exit 6, replay
  impossible, a memory limit in the replay, a `--split` stopped by a failed
  part, and a `--check-inb` job with a premise-failed part. The error
  lines and exit codes are unchanged and say why. Before, `result: sat`
  was printed right after the check, before the replay. Consumers that read
  the first `result:` line must read `solver-answer:` for the solver's
  answer, and `result:` as the final verdict. `bench.py`, the
  `--check-inb` parts parser, `fuzz-seam.py`, `reduce-test.py` and
  `check-widen.py` are updated. In `reduce-test.py` an expected `--status`
  now overrides the error classification. (#150)
- `--smt2` dumps of z3 queries start with a header: `; sea.smt2-dialect
  ...`, one `; sea.smt2-nonportable <construct>: read by ...; <fix>` line
  for each construct another solver cannot read, and `(set-logic ALL)`.
  The in-process `--z3-logic` is recorded as `; sea.z3-logic L`, so the
  dump stays readable by z3. `utils/query-diff.py` ignores the `set-logic`
  line. A construct with no portable form (const arrays, lambda,
  quantifiers, ...) warns `smt2.nonportable.<name>`; a portable dump whose
  content is outside the given logic warns `smt2.logic-mismatch`. (#147)
- New fatal `vc.z3-logic-mismatch`, naming the construct, when a term given
  to a z3 solver with an explicit `--z3-logic` is outside the logic. The
  scan covers the verdict, `--reach`, `--ack-relax`, the parts of
  `--split` and the parts of `--check-inb`. Logic names follow SMT-LIB
  (`[QF_][A][UF][BV][LIA|LRA|...]`, `ALL`); unknown names, IDL and RDL are
  errors. UF is strict: `--check-inb` parts use `--ro-arrays=array` under
  an array logic without UF, and a logic with neither (`QF_BV`) is refused
  up front. A run that only prints `--smt2` is not guarded. (#149)
- `--seam-check` always prints `covered=` and `failed=` in its summary
  line. It proves `row.mfill-expand` firings up to 64 bytes; a larger one
  prints `seam-check-covered: ... theorem=RangeExpr.eval_mfill_eq_fillStores`.
  An unknown at or below the cap counts as a failure (exit 5). (#148)
- `sea-seam-export` schema 5 gains the `mfill` node,
  `{"op":"mfill","sort":"memory","args":[M,d],"data":[bytes]}`. The schema
  number stays 5; readers must handle the new op (the formal model's
  importer needs the matching update). (#148)
- Under `--seam`, byte-memory fills are no longer expanded
  (`sea-expand-mem-fill keep-bytes`). Word-layout and keyed fills are
  still expanded and counted in `vc.expand-mem-fill:`. (#148)
- Every `--agent` guide (`sea-vc`, `sea-run`, `sea-opt`, `sea-reduce`,
  `sea-seam-export`, `sea-reduce-test`) prints a `DOCS:` line naming the
  local docs root, and a `DOCS-WEB:` line naming the docs site and, for
  design pages that live only in the repository,
  `https://github.com/seahorn/sea-mlir/tree/<ref>/docs` (`<ref>` is the
  release tag for a release build, else `main`). (#153)
- `sea-vc` finds its profiles at run time: `$SEA_MLIR_PROFILE_PATH`, then
  `<exe>/../share/sea-mlir/profiles`, then the source tree, for a build
  tree only. `SEA_SOURCE_PROFILES_DIR` is gone. The tools no longer
  compile in a source or build path: `-fmacro-prefix-map` makes the
  `__FILE__` of `assert` relative in builds against an LLVM with
  assertions. (#153)
- On macOS, `--mem-limit` warns `vc.mem-limit-unenforced`: macOS accepts
  `RLIMIT_AS` but does not enforce it. (#155)
- `termForLog` (the text of a term in a log line) walks at most 65 nodes:
  a larger term logs as `#<id> (> 64 nodes)`, and a null term logs as
  `null` (docs/reference/logging.md). (#159)
- New fatal kinds `expr.marks-exhausted` (a traversal needed more mark bits
  than an `Expr` node has) and `expr.canonical-sums-reused` (a second
  `rewrite()` of one canonical-sums object). Both indicate a bug. (#159)
- `--vc-canonical-sums` and `--solver-nary-sums` change the text of the
  query that `--smt2` prints when they are on (see New flags). Off, the
  output is as in 0.5.0. (#151, #156)

### New flags and features
- `--smt2-dialect=z3|portable` (default `z3`). The `portable` dialect
  writes z3's multiplication-overflow predicates (`bvumul_noovfl`,
  `bvsmul_noovfl`, `bvsmul_noudfl`) as an exact double-width product with a
  range test, and `bvredor` / `bvredand` as comparisons; z3, `yices-smt2`
  and `bitwuzla` read it. It is an equivalent query, not the one z3 solves
  in-process, so it is opt-in. The lit suite gains the features `yices-bin`
  and `bitwuzla-bin`. (#147)
- `mfill(M, d, n, data)`, a native SeaM term for `sea.mem.fill`, following
  the formal model's `rangeFill` (docs/design/MemFill.md, "SeaM: the mfill
  term"). Scope: byte memories with full bytes. It shares the range
  machinery of `mset` / `mcopy` (A-INB counting of the destination, shadow
  memories without premises). Rules: `row.mfill-hit`, `-skip`,
  `-skip-disjoint`, `-split`, `-expand`; `wide.mfill-hit`, `-skip`,
  `-skip-disjoint`; the byte fallback for partial overlap; and
  `mem.fill-replicate` (an all-equal fill is an `mset`). An undecided read
  falls back to the in-order store expansion, built once per fill. At the
  solver boundary a leftover read becomes `ite((j-d) <u n, lookup(j-d),
  M[j])`. (#148)
- `--vc-canonical-sums` (off): an exact rewrite of the final solver query
  into one canonical linear form per sum (docs/design/CanonicalSums.md).
  Every maximal linear bit-vector term becomes `P`, `(bvadd P c)` or
  `(bvadd (bvadd P (bvnot N)) c+1)`, with `P` and `N` n-ary chains of leaves
  in one width-independent order; equalities with a sum side are balanced;
  sums stay full width with extracts on top; bitwise-only terms are left
  alone. It runs last on the query, so the in-process solvers and `--smt2`
  see the same term; side checks see the terms before it. Options, all with
  the defaults listed first: (#151, #157)
  - `--vc-canonical-sums-neg=bvnot|sub|auto`: how the negative chain is
    written. `auto` picks `sub` for Yices (its polynomial normal form does
    not see through `bvnot`) and `bvnot` for z3 and Bitwuzla.
  - `--vc-canonical-sums-eq=balance|unshared|keep`: `unshared` balances an
    equality only when a side is a sum used once.
  - `--vc-canonical-sums-inner=flatten|shared-leaf`: `shared-leaf` keeps a
    sum used more than once as one leaf.
- `--solver-nary-sums` (off): the z3 marshaller builds an n-ary `bvadd`,
  `bvmul`, `bvand`, `bvor` or `bvxor` as one n-ary application (z3's
  flat-associative declaration, as its SMT-LIB parser builds it) instead
  of a right-nested binary chain; Yices `bvadd` becomes `yices_bvsum`;
  Bitwuzla keeps its left-associated chain. It applies to the verdict
  solver, `--smt2`, `--split-smt2`, `--seam-check`, `--narrow-check` and
  `--reach`; the words, split and eq-audit checks keep the chain. (#156)
- The profile `canonical` (`sea-vc --config=canonical`, `profiles/canonical.cfg`):
  the configuration measured for the options above: n-ary sums, canonical
  sums with `neg=auto` and `eq=unshared`, `inner=flatten`, and for z3 the
  tactic S2 (som simplify; max-bv-sharing; bit-blast; aig; sat). S2 needs a
  pure bit-vector query: with arrays or UF left (`--ackermannize=off`) z3
  answers unknown, never a wrong verdict. It is an example, not a
  recommended default; the default configuration is decided on more
  suites. (#157)
- `Expr` nodes carry a 64-bit `marks` word (the node stays in its 64-byte
  allocation) leased through the scoped classes `ScopedExprSet` (one bit, a
  visited set) and `ScopedUseCount` (two bits, a use count saturating at
  2). There is no hash-set fallback: running out of bits is the fatal
  `expr.marks-exhausted`. `--vc-canonical-sums` uses them for its use
  counts and its shared-sum set. (#159)

### Binary releases
- A Linux x86-64 tarball for Ubuntu 24.04, and a bundle with the SeaHorn
  dev18 frontend (`docker/release.py`, `just binary-release`). The build
  is a pinned Docker build: LLVM 18.1.8 from apt.llvm.org (signer checked
  by fingerprint) and z3 4.12 for SeaHorn, Yices 2.8.0. A license gate
  checks every file; no GPL code ships. GMP, GMPXX and MPFR (LGPL) are
  runtime dependencies and are not bundled. Layout: `bin/`, `lib/`,
  `share/sea-mlir/profiles`, `share/doc/sea-mlir/docs`, `share/seahorn`
  and `RELEASE-MANIFEST.json`. (#155)
- A Homebrew tap (`packaging/homebrew`) with three formulae and separate
  bottles: `sea-mlir-llvm` (build-only), `sea-mlir`, and `seahorn` (depends
  on `sea-mlir`). Linux x86-64 bottles are built in a pinned Homebrew
  image with clang 18 and lld; measured sizes: `sea-mlir-llvm` 958 MB,
  `sea-mlir` 34 MB, `seahorn` 90 MB. Only `--brew-source formula` on a
  clean tree writes the publishable `Formula/`; other builds write
  `Formula-local/`, marked not for publishing. (#155)
- A first macOS build: `docs/BuildMacOS.md` and `utils/build-macos.sh`. The
  macOS bottles and the publication of the tap are not part of this
  change. (#155)
- Portability fixes for it: no hard-coded Bitwuzla rpath in installs;
  `ru_maxrss` is read in bytes on macOS; `ldd` only where it exists; the
  `sed` and `timeout` tests run on macOS too. (#155)
- Design and license audit: `docs/design/BinaryRelease.md`. (#155)
- Release builds report their tag: `docker/release.py` computes the
  version with the same `git describe` as the CMake build, so a tarball of
  `v<version>` prints `(v<version>)` and its `--agent` DOCS-WEB links name
  that tag; a new smoke check, `version-tag`, checks both. The publishing
  steps (prerelease, `release-test.yml` on GitHub's Ubuntu 24.04 and
  26.04 runners, promotion) are in docs/Release.md, "Publishing a binary
  release". (#162)

### Performance
- Canonical sums and n-ary sums, measured on 44 firedancer and vcc jobs
  that take more than 5 s (z3, 3 seeds): `--solver-nary-sums` is neutral
  under z3's default pipeline (its first simplify flattens anyway), and
  with the custom tactic S2 it solves 132 of 132 runs against 130 of 132.
  The `canonical` profile solves 132 of 132 runs against 130 of 132 with
  the defaults, with a total time of -40%. Slower: `h2fc-settings-proof`
  (225 to 625 s) and `step-reach-sz` (11 to 45 s); Yices and Bitwuzla are
  faster or equal. (#156, #157)
- `txn-mut-writable-nonstrict`: adder bits 246k with the default, 195k
  with `--vc-canonical-sums`, 86k with `eq=unshared`. (#157)
- A 4 KiB constant initializer under `--seam` is a DAG of 19 nodes with
  `mfill`, against 24,889 with one store per byte. z3 takes 1.1 s on a 4
  KiB skip against 21 s for the store chain. (#148)
- `termForLog` walks at most 65 nodes; the unused visited set of
  `contains()` is dropped. The attested perf change of the scoped marks is
  +0.2% on vcc. (#159)
- Against v0.5.0, default configuration: on the 90 firedancer hard jobs
  both versions solve, z3 CPU time, wall time and peak RSS in total are
  equal (4870 s vs 4871 s CPU); no job moves by more than 5 s. On vcc, CPU
  time in total is within 4% (the runs shared the machine with other
  benchmarks, so small differences are noise).

### Fixes
- `--vc-fold-top-eqs` (on by default) could drop a fact from the query: for
  a top-level `concat(..) = c` with a part that mentions an object, the
  other parts were replaced inside their own fact, so `x + y = 7` in
  `concat(x + y, addr(o)) = c` left the query. The folded query was weaker
  than the VC: an `unsat` stayed correct and a `sat` failed its replay
  (`result: unknown`), but a `--smt2` or `--split-smt2` dump could be sat
  for an external solver on an unsat VC. The fact now stays; other uses
  are still replaced. No vcc query changes (228 of 228 identical). (#163)
- `utils/seavc_flags.py`: a failed or timed-out probe of `sea-vc`'s hidden
  options made query-diff, encoding-diff, cover-diff and memops-equiv
  compare folded queries without saying so; it is now an error with each
  tool's error status. (#163)
- The build and `check-sea` pass with GCC 13 as well as clang 18 (672 of
  672 tests in both). The compiler no longer decides the shape of the
  query: the load split in `SeaMRules.hh` and the `smulo` AND in
  `ExprOverflow.hh` built terms inside one call's arguments, so node ids
  followed the compiler's argument evaluation order. Verdicts were the same
  either way. Queries of a GCC build equal those of a clang build (186 of
  186). About a dozen other sites whose output shape depends only on
  argument evaluation order remain. (#154)
- `--z3-logic=QF_BV` on a query with arrays answered a wrong `sat` and the
  replay then ran out of memory; the query is now refused. (#149)
- `sea-vc` no longer prints `result: sat` before a replay that then fails.
  (#150)

### Tests and docs
- `test/VC/seam/mfill-padded.test`: a 64-entry table of 3-byte fills at
  stride 4 with the padding byte never written (the shape SeaHorn exports
  for a table of structs), in sea and seaimp form. docs/Benchmarks.md
  lists the `mem-fill` and `canary` tags. (#152)
- Every optional lit feature goes through `build_feature()`;
  `Tools/lit-build-features.test` fails on a direct
  `config.available_features.add()`. A Debug run no longer shows
  `Tools/no-source-paths.test` as unsupported. (#158)
- `Tools/no-source-paths.test` (lit feature `release-build`) checks that
  the five tools contain no source or build path. (#153)
- The addr-range semantics oracle in `unittests/AddrRange` models ARM's
  stride-1 index provenance, which its contract allows; the old evaluator
  rejected allowed cases (47 of 100000 random cases under clang). A pinned
  regression pair is added. (#154)
- New design notes: `docs/design/CanonicalSums.md`,
  `docs/design/BinaryRelease.md`; `docs/design/MemFill.md` gains the
  `mfill` term. (#151, #155, #148)

## 0.5.0

A minor release: the solver pins change (a dependency switch with behaviour
change) and the `sea-seam-export` output changes incompatibly (schema 5)
(docs/Release.md, "Version numbers of the 0.x preview"). Triage verdict
differences against v0.4.0, which stays the compare point on the old pins
(z3 5.3.3, Yices 2.7.0).

### Verdict changes
- None are expected from the code changes. The pin switch was measured
  against v0.4.0: lit passes, the 228 vcc jobs give the same verdicts, and
  firedancer hard (120 jobs) has no verdict disagreement and no replay
  mismatch. Two jobs are newly solved (`txn-mut-programid-zero`,
  `txn-mut-writable-nonstrict`) and none is lost. (#144)

### Output and command-line changes
- Solver pins: z3 moves to the master commit `bbd46c9` (it reports 5.4.2;
  a master commit, not a release) and Yices to 2.8.0. Bitwuzla stays 0.9.1.
  `sea-vc --version` shows z3 5.4.2.0 and yices 2.8.0. Models and timings
  can differ from v0.4.0 for solver reasons. (#144)
- `sea-seam-export` writes schema 5. An object is a segment node,
  `{"op":"segment","sort":"ptr","bits":n,"name":"obj.<k>","addr":"<numeral>"}`,
  and the layout equations `obj.<k> = a` leave `side`; `erased_side` keeps
  them, as the solver sees them. Schema 3 readers must be updated. (#145)
- The counter `vc.fold-top-eqs-skipped-ptr` is renamed
  `vc.fold-top-eqs-skipped-base`. `--vc-fold-top-eqs` now skips only a fact
  that mentions an object (outside a memory read); facts on loaded
  pointers, their integer values and differences are substituted. Without
  `--seam` there are no segments, so under `--simplify --vc-fold-top-eqs`
  pointer facts are now substituted too; the substitution is exact and the
  option is opt-in. (#145)
- Diagnostics flush stdout first, so the output of `2>&1` is in program
  order. Before, a diagnostic could appear inside a line printed earlier,
  at a position set by the buffer size. Five tests that checked the old
  order now check the new one. (#145)

### New flags and features
- Release binaries include Yices, which is BSD-3-Clause from 2.8.0. The
  release ships Yices' licence and third-party notices (MiniSat, CPython
  timsort). Packaging refuses a z3 that is not the pinned commit and a
  `sea-vc` without the pinned z3 and Yices. The Docker build builds Yices
  by default. (#144)
- `PTR_SEGMENT(k, a)` (`docs/design/PtrSegment.md`, steps 1 and 2): under
  `--seam`, a placed object's address is a pointer term that holds the
  object and its address. It erases at the solver boundary to the constant
  `obj.k`, and the boundary adds `obj.k = a` to the query. The OpSem side
  condition `ADDR(obj) = a` is gone. No rewrite rule looks inside a
  segment, so no rule decides from `a`; `--seam-check` stays parametric.
  Queries are identical to v0.4.0 up to the order of conjuncts. (#145)
- `--x-fold-top-eqs-no-base-skip` (hidden, testing only) turns the object
  skip of `--vc-fold-top-eqs` off and prints the warning
  `vc.fold-top-eqs-no-base-skip`. (#145)

### Performance
- Against v0.4.0 on the new pins, firedancer hard jobs solved on both sides
  take about 23% less wall time and 16% less RSS in total. On vcc, z3 CPU
  falls by 3%. (#144)
- Some QF_BV queries are slower on this z3: its `max-bv-sharing` preamble
  step now runs (it was a no-op in 5.3.3, from a missing initialisation).
  Examples are vcc `hash_table_eq` and firedancer `step-claims-frag` and
  `txn-pf-legacy-*` (1.4 to 2 times slower). The cause is how z3 shapes
  linear sums, and it is being addressed in z3. No `sea-vc` option changes
  it. (#144)

### Docs
- `docs/design/PtrSegment.md`, the plan for object identity in the pointer
  term. (#145)
- Docs drop the GPL text for Yices and the planned `yices-smt2`
  workaround. (#144)

## 0.4.0

A minor release: the default slot placement and the default query fold
change the queries, a `--seam` provenance fix changes verdicts, and new
lines, options and an exit status appear (docs/Release.md, "Version numbers
of the 0.x preview"). Triage verdict differences against v0.3.0. The solver
pins are those of 0.3.0 (z3 5.3.3, Yices 2.7.0, Bitwuzla 0.9.1).

### Verdict changes
- **Verdict change.** Under `--seam`, pointer arithmetic (`ptr.add` /
  `ptr.index`) keeps its operand's provenance whatever the offset mentions;
  an access that reaches another object this way, e.g. `p + (to_int(q) -
  to_int(p))`, was sat and is now unsat under A-SEP, and `--check-inb`
  reports it. A chain of such ops takes the view of its pointer operand, and
  an ite of leaves with one base gives that base. Before, an offset that
  mentioned a base left the access without a view and a memmove's range test
  stayed open. The h2 flow-control ring jobs (`h2fc-blowup-tx-reach-ring`)
  no longer run out of memory: undecided memmove range tests fall from 2052
  to 0 and the encoding to 0.12 M terms. (#140)
- **Verdict change.** A sat model that breaks a promised GEP stride is
  answered at once; before, `sea-vc` reran the query without the stride
  rule. The replay classifies it: exit 0 when the assertion fails with every
  value matching, exit 4 when a GEP promise breaks at an access in the run
  (the broken promise is the answer), exit 2 (`vc.replay-mismatch`,
  `vc.replay-no-failure`) otherwise. Jobs whose rerun did not finish now
  answer. `--reach` keeps its rerun (`vc.ack-stride-reach-retry`). (#128,
  #130)

### Output and command-line changes
- `--place-slots=aligned` is the default: each placed object owns a
  power-of-two slot aligned to its size, so an object's base and its offsets
  occupy disjoint bits. `--place-slots=none` is the old packed placement.
  Addresses in queries, models and replays change. (#135)
- `--vc-fold-top-eqs` is on by default. Top-level equalities `x = numeral`
  and Boolean facts are substituted into the query, and the folded
  definitions go to a model trail, so a sat still replays. The folded query
  is equisatisfiable with the VC, not equivalent. The same folded query is
  written under `--smt2`. Facts from which a pointer address is reachable
  are skipped (`vc.fold-top-eqs-skipped-ptr`); the concat-ite hoist is bound
  to numerals (`--vc-fold-concat-ite`); the status line is
  `vc.fold-top-eqs-status`. The query tools (`query-diff`, `encoding-diff`,
  `cover-diff`, `memops-equiv`) turn the fold off in `utils/seavc_flags.py`,
  and a fold flag given by the user wins. `--vc-fold-top-eqs=false` restores
  the unfolded query. (#138)
- `--seam-congruence` (rule `cmp.congruence`) is on by default;
  `--seam-congruence=false` turns it off. The rule decides two addresses
  apart when their linear difference is `sum(c_k x_k) + d` with 2^t dividing
  every `c_k` but not `d`. It is exact and needs no premise. On
  step-reach-sz `row.store-skip` rises from 269 to 1870. (#126)
- A budget stop has its own exit status 8 and the bench verdict `budget`
  (see `--max-nodes` and `--max-rss` below). With `--check-inb`, status 8
  ranks among the part statuses. (#139)
- `assume.memset-bound` is counted when `sea-expand-memset` records the
  bounds it assumes (`sea.memset_bound = {count, bound}`), not from the
  assumes left after the lowering. A bound that a later fold erased is now
  reported, and a bound that a fold made redundant is still counted. On vcc
  9 jobs report `count=3` instead of `count=1` (the fat-pointer lowering
  turns one memmove into three). Queries are unchanged. (#122)
- An allocation of symbolic size prints the ledger line
  `assume.symbolic-size-bound: allocs=<n> room=<r>`, counted at placement;
  169 of 228 vcc jobs print it. Queries are unchanged. (#124)
- `bv.eq.low-zero` also decides `A + d = B` when both sides have low zero
  bits and `d mod 2^z != 0` (counter `bv.eq.low-zero2`). It is exact and
  needs no premise; vcc queries are byte-identical. (#125)
- The interpreter's `interp.ptr-index-promise` warning is reported at the
  executed access whose address carries the poison of a broken GEP, not
  where the GEP is evaluated, and it says when the pointer went through
  memory. It is gone where no access uses the pointer. (#129)
- The `vc.ack-stride-promise-broken` and `vc.ack-stride-promise-broken-access`
  lines report a stride-broken model; `vc.ackermann-stride-idle`,
  `-exec-unknown` and `-exec-overflow` count the pairs left out of the
  stride-broken judgment. `utils/bench.py` labels these runs
  `promise-broken`. (#128, #130)
- `--check-inb` parts use Yices when the build has it; an explicit
  `--solver` wins, and a z3-only option (`--z3-tactic`, `--z3-logic`, ...)
  keeps z3. z3 parts get `--ro-arrays=uf` unless `--ro-arrays` is given.
  The job lowers for the parts' solver (mul-overflow intrinsics). The line
  `check-inb.solver:` states the choice and why. On the ring job (141 parts)
  Yices takes 324 s and z3 with `--ro-arrays=uf` 2166 s with the same
  verdicts; before, z3 left 101 parts undecided after 1200 s. (#141)
- `--solver=bitwuzla` no longer sets `produce-unsat-assumptions`. A caller
  that reads a core sets `SolverConfig::unsatCores`; `unsat_core()` on a
  solver built without it is the error `bitwuzla.unsat-core`. (#121)

### New flags and features
- `--check-inb`: a job that discharges A-INB (every access stays in its
  object), the premise behind the `--seam` encoding, with a separate check.
  `sea-check-inb` puts a `sea.ptr.dereferenceable` assert before every
  access and drops the program's own asserts; constant offsets into objects
  of constant size are proved statically; `sea-split-asserts` makes one
  program per remaining assert; each part runs with `--seam
  --ackermannize=off`. The line `check-inb.discharges: a-inb a-sep a-null
  [a-nowrap] under=<assumptions>` names what the result rests on. The job
  directory is self-contained and relocatable (`manifest.json`,
  `parts.cfg`); `--check-inb-keep` keeps it, and `--check-inb --vcgen-only`
  writes it without solving. A failed premise part is the job's answer, with
  exit 4. Design: `docs/design/CheckInb.md`. (#123, #124)
- `--symbolic-size=assume|assert|refuse` controls the room of an allocation
  of symbolic size (`--max-symbolic-size`, default 4096). In assert mode the
  bound is an assert marked `sea.premise`; a failure is reported as
  `premise.failed: symbolic-size-bound size=<n> room=<r> at=<alloc>` with
  exit 4. `--check-align` and `--check-ptr-index` keep premise asserts. The
  bench tool labels these runs `premise-failed`. (#124)
- `--ack-cells-plan` counts a cells plan for the eager Ackermann lowering:
  the objects come from ARM (the address-range map), and the plan names the
  reads and cells each object needs. It reports only; no query changes.
  (#136)
- `--ack-arm` drops the Ackermann constraint of two reads whose indices ARM
  places in different objects; the pair is counted. It rests on A-SEP.
  (#137)
- `--mem-trace` writes a heartbeat with live terms, top operators, rules
  fired and the source sites that made the most terms. `--max-nodes` and
  `--max-rss` turn an out-of-memory kill into a stop with a census,
  `result: unknown` and exit status 8. A budget never replaces a verdict.
  ExprFactory watches node creation with one comparison per new node.
  Recipe: `docs/agents/blowups.md`. (#139)
- `seaimp` gets variables and memory. Programs declare and assign
  variables, and `sea-lower-seaimp` lowers them to `sea` through Mem2Reg;
  unused variables are accepted and pointer variables start null. Memory is
  reached only through region ops (`seaimp.alloca`, `seaimp.malloc` and
  `seaimp.global` name the region of their object). `sea-erase-mem-ssa`
  rewrites one memory's SSA to a region and reports refusals as
  `erase-mem-ssa.unsupported`. `sea-vc` lowers `seaimp` one program at a
  time, in module order. `sea.nondet` sites go through
  `NondetSiteOpInterface`. (#131, #132)
- `sea.mem.fill` writes constant cells from an address, with
  `seaimp.mem.fill`, a constant start for regions, `sea-expand-mem-fill`
  and interpreter support. (#132)
- `sea-split-asserts`, `sea-check-inb` and the bench configurations
  `fold-top-eqs` and `ack-arm`. (#123, #138)

### Fixes
- The interpreter binds block arguments as a parallel copy. A back edge
  that swaps two arguments gave both the same value, which missed an
  out-of-bounds access, printed the wrong provenance, or lost a memory
  buffer. It still rejects one memory version passed to two arguments of an
  edge. Only `sea-run` on programs with loops was affected. (#127)
- The interpreter's GEP promise breaks only at an access and follows LLVM
  poison through value ops, structs, `box.all`, `is_modified` and memory;
  marks are kept in a stable order. (#129)
- `strideBroken` counts only pairs whose two reads execute in the model.
  Before, a model could look stride-broken from reads it never executes and
  `sea-vc` reran without the rule (on firedancer txn-mut-programid-zero the
  rerun did not finish). (#128)
- `--vc-fold-top-eqs` fixes: a refused top concat stays memoized, and
  every fold fact derived from a pointer address is skipped. (#138)
- `--check-inb` fixes: objects are sized from the placed segments,
  `assume.memhavoc-null-noop` is reported when a null check folds away and
  counted only for may-be-null pointers, `a-nowrap` is decided from the
  program's objects, boxes are lowered before the instrumentation, the
  failing check is named by assert op, and diagnostic options stay out of
  the parts. (#123, #124)
- `assume.symbolic-size-bound` adds to an existing count at placement, and
  a pruned premise failure is reported. (#124)
- Tests: the Bitwuzla core checks of the factory test are guarded (#121).
  A test that needs an optional part the build lacks (`REQUIRES: yices`,
  `bitwuzla`, `z3`, `sea-git-tree`, or `UNSUPPORTED: yices`) is excluded from
  discovery, so a good run is all passes; disabled tests still show as
  UNSUPPORTED. (#142)
- `utils/output-diff.py` in full mode skips four jobs that do not terminate
  (lambda on `nki-dyn-add-M4H4-good`, `nki-dyn-add-M4H4-nopre` and
  `nki-scatter-K4-int8`, reach on `array_list_swap`; each ran past 1200 s).
  Skipped jobs are reported (`nonterminating-skipped`,
  `skipped-nonterminating`); `--include-nonterminating` runs them. Quick
  mode is unchanged. (#133)

### Performance
- `--solver=bitwuzla` skips the preprocessing passes and the assumption
  per assertion that `produce-unsat-assumptions` forced on. On firedancer
  step-reach-sz, with `--lower --seam --widen-memory=4 --ackermannize=on`,
  a run that timed out at 150 s is sat in 12.9 s; h2fc-settings-proof goes
  from 12.6 s to 9.4 s. (#121)
- The h2 flow-control ring job (`h2fc-blowup-tx-reach-ring`) is sat in 41 s
  instead of running out of memory (#140); its `--check-inb` parts take 324 s
  with Yices (#141).

### Docs
- The blowup recipe (`docs/agents/blowups.md`) with a worked example on an
  h2 flow-control job. (#139)
- `docs/design/CheckInb.md` (#123); the core contract and the reason the
  option is off in `docs/design/Bitwuzla.md` (#121).
- Region ops, linear versions, allocation forms and `sea.mem.fill` of
  `seaimp`. (#131, #132)
- SeaHorn exports global initializers of any size as `sea.mem.fill`, so
  initializers over 16 KiB are no longer listed as an exporter gap in the
  known limitations; pointer and constant-expression initializers are still
  dropped. (#134)

## 0.3.0

A minor release: fixes to the lowering and to `--seam` change verdicts,
and output lines and counters change (docs/Release.md, "Version numbers of
the 0.x preview"). Triage verdict differences against v0.2.0.

### Verdict changes
- **Verdict change.** `sea-drop-fresh-memhavoc` (in `--lower`) dropped a
  memhavoc of a fresh object that was read before it, for example the
  second of two havocs with a read between them, and the VC answered unsat
  for a failing program. Such a memhavoc is now kept. (#101)
- **Verdict change.** Under `--memhavoc-null=error`, a memhavoc of a fresh
  object whose pointer may be null is now kept, so the run on null keeps
  its error; before, it was dropped in both modes. A memhavoc of null plus
  an offset is also kept. (#102)
- **Verdict change.** `--seam` separated an access whose address has an
  absolute base (`ptr.index(from_int(16), ...)`) from other objects by
  A-SEP with no A-INB condition behind it, a wrong unsat. The rule
  `arm.skip` now refuses such a decision (counter `arm.skip-no-inb`). (#104)
- **Verdict change.** With `--seam-stride`, the rule `ite.same` now keeps
  one branch of an ite only when both branches carry the same promise;
  before, the kept branch's `ptr.index` promise applied on the other path
  too, a wrong unsat (counter `ite.same-promise-kept`). (#105)
- **Verdict change.** For fat-pointer programs (`sea-lower-fat-pointers`),
  `--seam` accepted a keyed store mirrored only by a data load and
  separated it from another object's keyed access by A-SEP, a wrong unsat.
  A keyed access now needs a data access of the same kind; an unmatched
  one falls back with the warning `vc.seam-companion-unmirrored`. (#109)

### Output and command-line changes
- The `assume.*` counts move. `assume.a-sep: drop-fresh-memhavoc=` counts
  a dropped memhavoc when any access of the memory before it may reach the
  object, or when its range is not provably in the object; a drop of a
  pointer that may be null counts in `assume.memhavoc-null-noop: vc sites=`
  instead. On the vcc corpus the A-SEP count falls from 338 to 22 and 192
  jobs now print the null line. (#101, #102)
- New warnings: `drop-fresh-memhavoc.range` for a dropped memhavoc whose
  range is not provably in its object (#102), `check-ptr-index.not-followed`
  where `--check-ptr-index` stops following a pointer (#112), and
  `vc.limit-clamped` for an rlimit above z3's 32-bit limit (#85).
- `--seam-check-inb-premise` also checks the premises of reads decided
  apart from an mset, mcopy or mhavoc range, and no longer reports an
  in-bounds range destination as unrecorded. (#103)
- The static out-of-object report (`vc.seam-out-of-object`,
  `seam.out-of-object`) changes: a memmove source counts as a read, so a
  read and a read in one gap cell are no longer `shared` (#106, #109); a
  gap cell reached by an out-of-object leaf of an unflagged access lands
  `shared`, and the `gap` text no longer claims that A-SEP holds (#107);
  the warning names A-NULL for an access through null and A-NOWRAP for an
  address that wraps, in any class (#108). `utils/fuzz-seam.py` reads only
  whether the line is present.
- Overflow predicates are printed under z3's names (`bvumul_noovfl`,
  `bvsadd_noovfl`, ...) instead of names with a stray `b`. This changes
  `--arith-stats`, the `vc.dag-op` stats and the `"op"` field of the
  rewrite trail's JSONL; no reader in the repository matched the old names.
  (#80)
- An op the VC does not encode is the error `vc.unsupported-op` with the op
  and its location, instead of a bare `unsupported op`. `sea-seam-export`
  refuses an abstract program with `vc.abstract-program`, as `sea-vc`
  does. (#82)
- The rlimit flags (`--words-check-rlimit`, `--eq-audit-rlimit`,
  `--seam-check-rlimit`, `--reach-rlimit`, `--split-check-rlimit`) take
  64-bit values; before, a value above 4294967295 was refused, and through
  the API it was truncated. (#85)
- `--widen-memory=<k>` gives each memory the largest word size among k,
  k/2, ..., 2 that it qualifies for, instead of k for every memory or none.
  Queries change for `--widen-memory=8` (9 of 228 vcc jobs);
  `--widen-memory-per-class=false` keeps one size, and `vc.widen-memory`
  reports the classes per size. `utils/check-widen.py` follows. (#99)

### New flags and features
- The lowering folds facts, on by default and exact: uses of an i1 that a
  dominating assume, assert or branch edge fixes (`sea-assume-fold`), and
  integers that an equality fact fixes (#86, #87, #88). It also removes
  edges on which no execution reaches a check (`sea-prune-edges`, #89).
  Turn them off with `--lower-disable=assume-fold,prune-edges`; under
  `--reach` both are off unless `--reach-fold-facts`. New lines:
  `vc.assume-fold`, `vc.prune-edges`, `vc.assumed-branches`, and
  `split.assumed-candidate` with `--split-candidates`.
- Op folders fold by identities (`x & 0`, `icmp eq x, x`, `(x ^ k) ^ k`,
  `addr.cmp` of one address, ...), and fold constants of ops with `nsw` or
  `nuw` when the promise holds. `utils/check-semantics.py --fold` checks
  them. (#90)
- Ackermann: an exact decider settles read pairs whose indices are never
  equal or always equal, so fewer constraints are emitted; on by default
  (`--ack-decider=false` turns it off). (#95)
- Ackermann: `--ack-own` (with `--seam`) drops the constraint of two reads
  of different objects. It rests on A-INB and on a new premise A-OWN, both
  counted in the `assume.*` lines. (#96)
- Ackermann: `--ack-relax=all` solves without the constraints and adds, in
  rounds, those a model breaks, for diagnosis; `--ack-relax-mode=incremental`
  runs the rounds on one solver. The eager lowering stays the default.
  (#97, #98)
- Ackermann: `--ro-arrays=uf`, with the eager lowering off, gives the
  solver each read-only array as an uninterpreted function. (#98)
- Ackermann: `--narrow-offsets` compares reads of one object at the bits
  of its size; it rests on A-INB (`assume.a-inb`). `--narrow-check` proves
  the bound of each narrowed read. (#93)
- `--vc-defs=inline|nest|eq|hidden` shares or names the address sums of
  the query; the default `inline` leaves the query unchanged. `hidden`
  helps z3 on queries with many Ackermann address equalities. (#92)
- `--seam-check-cost` prints the rlimit count and time of each
  `--seam-check` query, to choose `--seam-check-rlimit` from data. (#83)
- `sea-seam-export` exports the lanes `seam-stride`, `seam-inb0-stride` and
  `seam-wide-stride`, and nodes for every operator OpSem makes (signed
  compares, extensions, division, bitwise ops, shifts, native multiply
  overflow). (#84)
- `utils/bench.py`: a job may declare `premise-class: B | C` when its
  counterexamples may leave their object; the gate then accepts a replay
  failure explained by a premise violation. The summary gains a
  `premises:` line. (#78)
- `sea-vc` prints `solver.z3-logic` when `--z3-logic` is given, next to
  `solver.z3-tactic`. (#98)

### Fixes
- `sea-drop-fresh-memhavoc` keeps a memhavoc in a loop, which may run more
  than once; `sea-vc` takes only loop-free programs, so no `sea-vc` query
  changes. (#116)
- `sea-drop-fresh-memhavoc` shows the range of the allocator's memhavoc in
  its object through selects, block arguments and a symbolic size. (#102)
- `sea-merge-asserts` and the replay name the failing assert after a held
  constant assert; before, `--replay-original` could report a mismatch
  (exit 6). (#86)
- `--seam-words=auto` no longer asserts in the width-term expansion. A
  constant memory widened by `--widen-memory` now passes the verifier.
  (#99)
- The Yices backend can apply uninterpreted functions; before, any
  application aborted. (#98)
- Expr: only a binary `bvsub` is a sum, and n-ary div/rem terms from z3
  fold into binary ones. (#95)
- `--check-align` with an alignment above 2^w no longer aborts in Debug
  builds, and the ALIGN premise of OpSem takes its mask at the address
  width. (#110, #115)
- The overlap test of a range of 2^w units or more is true; before, the
  width wrapped to 0 and the test was false. (#111)
- The Yices backend keeps its error string alive until it is printed.
  (#114)
- OpSem's firing premise keeps one sort per symbol. (#81)
- `utils/fuzz-seam.py` keeps the address when it writes a `ptr.add` as a
  `ptr.index` with a stride other than 1. (#100)
- Tests: the z3 memout limits of `test/VC/z3-errors.test` sit far from z3's
  baseline allocation (#77), and `test/VC/seam/fuzz-check.test` bounds its
  checks by rlimit instead of time (#79).
- The build puts the unit-test drivers (`sea-*-test`) in `test-bin/`
  instead of `bin/`, next to the tools; lit finds them there. An existing
  build directory keeps its old copies in `bin/` until they are deleted.
  (#117)
- `just release-check` expects the `seam.premises:` line, renamed in
  0.2.0, and passes each cmake argument through intact. (#118, #119)

### Performance
- `--seam` caches each node's view and does its modular arithmetic on
  64-bit integers when the width allows; queries are unchanged. Encoding
  of NKI gather N256 takes 25% less time. (#75)

### Docs
- Tutorials on the gate for z3's tableau pivot (`docs/tutorials/z3-pivot.md`,
  `z3-pivot-gate.md`). (#76)
- The rule table of the lowering's fact folds, with the argument that each
  rule is exact (`docs/design/FactFolds.md`). (#91)
- A playbook for a slow or timed-out VC (`docs/agents/slow-vc.md`) and a
  SLOW OR TIMEOUT section in `sea-vc --agent`. (#94)
- `--seam-stride` is documented as opt-in with three known wrong answers.
  (#113)

## 0.2.0

A minor release: what a verdict rests on changes (docs/Release.md, "What
a verdict rests on"): verdicts change for programs with a static
out-of-object access.

### Verdict basis: named pointer premises (`--seam`)
- The encoding of `--seam` rests on three named premises instead of A-INB:
  A-SEP (no memory cell is accessed through two different objects in one
  execution), A-NULL (no access of positive width through an object of size
  0, such as null) and A-NOWRAP (an access address does not wrap). The
  query is the same as before for every program without a static
  out-of-object access: A-INB's uses were exactly these premises. A-INB
  implies all three and stays the property a bounds check discharges.
  docs/design/SeaM.md, "Soundness stance".
- **Verdict change.** A static out-of-object access (an access whose every
  address alternative lies outside its object) no longer makes `sea-vc`
  encode again without the assumption. It is reported, classified by where
  it lands (another object; a gap cell that another provenance also
  reaches, `shared`, since A-SEP is pairwise; unknown; null; a gap), and the
  premises stay:
  an unsat then holds for the executions that reach none of those accesses.
  A program that does overflow into a neighbour can therefore change from
  sat to unsat (conditional on a premise it breaks if the access executes);
  programs whose flagged accesses sit on paths that never execute keep
  their verdict and solve faster. `--seam-out-of-object=fallback` restores
  the old rerun.
- Output changes (consumers: `utils/query-diff.py`, whose summary line `inb:` is
  now `premises:`, and `utils/fuzz-seam.py`
  read the new lines; query-diff still reads `seam.inb:` of an older
  binary):
  - `seam.inb: assumed|off ...` is now `seam.premises: assumed|off ...`
    (same fields; BRUNCH_STAT `seam.premises`, `-accesses`, `-conditions`).
  - `assume.a-sep: seam=<n> [drop-fresh-memhavoc=<m>]`, `assume.a-null:
    seam=<n>`, `assume.a-nowrap: seam=<n>`: the rewrites that rest on each
    premise, on every `--seam` run. `assume.a-inb: drop-fresh-memhavoc=` is
    now `assume.a-sep: drop-fresh-memhavoc=`.
  - The warning `vc.seam-inb-violated` and the lines `vc.seam-inb-violated:
    at ...` / `vc.seam-inb-violated-count:` are now the warning
    `vc.seam-out-of-object`, `seam.out-of-object-at: <loc> <op>: <reason>
    lands=<class> [with=<loc>]` and `seam.out-of-object: accesses= object=
    shared= unknown= null= gap=`. `vc.seam-inb-fallback-conditional` is now
    `vc.seam-fallback-conditional` (with the opt-in fallback only).
  - Counters: `seam.rule.premise.a-inb` is split into `premise.a-sep`,
    `premise.a-null`, `premise.a-nowrap`; `vc.ackermann-stride-a-inb-pairs`
    into `-stride-a-null-pairs` and `-stride-a-nowrap-pairs`. The rule trail
    (`--seam-trail`, `--seam-trace`, `sea-seam-export --firings`) names the
    premises `A-SEP`, `A-NULL`, `A-NOWRAP` instead of `A-INB`, and its run
    record says `"premises":<bool>` instead of `"inb":<bool>`.
  - `sea-seam-export` schema 3 (premise names and the `sea_vc` command of
    the lanes changed; lane names and the `ainb` key are unchanged).
- Flags: `--seam-inb` is now `--seam-premises` (`=0`: no premise, as
  before); new `--seam-out-of-object=report|fallback` (default report).

### Other
- Built as ISO C++17 without GNU extensions (`-std=c++17`), as LLVM is.
- LLVM/MLIR pin moved to `302c842d6601` (the upstream base of an IREE LLVM
  integrate), from `93f05d753ad3`. The integer ranges of
  `sea.sdiv` / `sea.srem` add sea's values for a zero divisor (upstream now
  treats it as poison and bounds the nonzero divisors only).

## 0.1.1

Same LLVM pin as 0.1.0. Verdicts are unchanged; the release adds reports
and flags, removes a hidden experiment, makes z3 errors visible, and speeds
up the Expr core. Versioning rule: [docs/Release.md](docs/Release.md).

### Visibility
- `sea-vc` progress inside `encode` (`--progress-interval`), the memory at
  the end of each phase, and the place of a `--mem-limit` hit.
- `--arith-stats`: multiplications, divisions and remainders of the query by
  operator, width and operand kind, per source location.
- Integer split: arithmetic candidates for `--split`; `--ite-stats` reports
  ite trees feeding arithmetic and loads at non-ground addresses.
- Logs (`--log`, `SEA_LOG`; docs/reference/logging.md): tagged, leveled
  events on stderr; level 1 traces the flow of a run (`vc.phase`,
  `lower.pass`, `vc.solve`). `--progress` is `--log=vc.phase`.
- `sea-expr-eval` prints `tool.version` and the diagnostic summary.

### Dialect and passes
- `sea.abs` (from `llvm.abs`; `is_int_min_poison` as nsw).
- `sea.box.all`, a claim over a bounded index box; `sea-range-fold` (folds
  settled by integer ranges); `--expand-memmove` (short memmoves as copies);
  constant folding of assumes, asserts, straight blocks and loads.

### VC generator (`sea-vc`)
- Case splitting of the VC (`--split`, `--split-leaves`,
  `--split-candidates`), split targets for Ackermann residues,
  `--print-lowered`, `--replay-original`.
- `--reach`: reachability of check sites through the VC; named assumptions
  `addr0-is-null` and A-INB of dropped memhavocs.
- `--words-check-rlimit`, `--eq-audit-rlimit`, `--seam-check-rlimit`: z3
  resource limit per auxiliary check (deterministic; unset by default, untuned
  until a corpus sweep); an exhausted check is `unknown`, `reason=rlimit`.
- Behaviour changes of the cleanup of the solver and output code:
  - `--seam-check` on a build without Bitwuzla (`--solver=bitwuzla`) now
    reports `vc.solver-unavailable` under `--smt2` and `--vcgen-only`; it was
    skipped silently there.
  - Removed the hidden `--x-read-table*` experiment (a guarded read table at
    the solver boundary; design and data are in the project notes).
  - `--z3-tactic` applies to the solver of the verdict only, no longer to
    the auxiliary checks; a tactic z3 rejects is the error `vc.z3-tactic`.
  - Output files (`--print-lowered`, `--place-out`, `--reach-programs`,
    `--ack-dump-pairs`, `--reach-witness`, `--split-smt2`) are written whole
    (a temporary, then a rename; the path `-` is stdout, a target that is not
    a regular file is written directly), and a failed write is an error of
    its own kind: `vc.print-lowered`, `place.out-file`, `vc.reach-programs`,
    `vc.ack-dump-pairs`, `vc.reach-witness`, `vc.split-smt2`.
- z3 errors are reported. sea-mlir builds without exceptions, so z3++ ignored
  them (and a failing call went on). `--z3-tactic` that z3 cannot parse
  (`vc.z3-tactic`) and `--z3-param` that z3 rejects (`smt.z3-param`) are
  errors; any other z3 error reaches a handler on every z3 context: kind
  `smt.z3-internal`, non-zero exit. A z3 memory-out is not one of
  these: it ends as unknown (exit 3), as a memory limit does.
- Expr core speedup: one unique table for all operators, a lookup before a
  node is built, numeral hash on limbs, parameters by const reference.

### Interpreter (`sea-run`)
- `--fuzz`: greybox fuzzing over the interpreter, with `--fuzz-sites`,
  `--fuzz-serve`, model coverage and corpus feedback.

### Internal cleanup
- `sea::Timer` for all timing; stat lines and `BRUNCH_STAT` from one
  `Report`; one `SolverFactory` for every solver of the tools; `assume.*`
  lines from one assumption ledger; `writeFileAtomic` for output files.
- `check-sea` honours `LLVM_LIT_ARGS`.

### Tools and utilities
- `utils/output-diff.py`: tool output of two builds (a gate tool);
  `utils/encoding-diff.py`: query identity of two encodings;
  `utils/cover-diff.py`; `utils/query-diff.py` classes and evidence line.

## 0.1.0: the first release

Built against LLVM/MLIR at `93f05d753ad3` (`LLVM_REVISION`). Linux only.
Scope, build, assumptions and known issues: [docs/Release.md](docs/Release.md).

### Dialect and semantics
- The `sea` dialect for SeaHorn's programs: signless bit-vectors with total
  SMT-LIB semantics, CFGs with block arguments, nondet sources, assume /
  assert, `sea.unreachable`.
- Memory: Mem-SSA memories with `inplace` updates; pointers and abstract
  objects (malloc / alloca / globals, `sea.segment`); memset / memmove /
  memhavoc; memory layouts in the type (exact, aligned, unaligned, keyed).
- Structs (register-only, `sea.struct.nondet`), intrinsics (min/max, bswap,
  funnel shifts, overflow ops, ctpop), `sea.concat` / `sea.extract`.
- `sea.ptr.index`: GEPs with trusted no-wrap flags (docs/design/PtrIndex.md);
  `sea.addr.from_bits` / `to_bits`; `sea.ptr.base` / `dereferenceable`.
- Print ops: `sea.print`, `sea.print.mem`, scopes, weak and strong
  references, object labels (docs/design/Print.md).
- Folders for the pure ops, through the one op-semantics table.

### Passes (`sea-opt`, `sea-vc --lower`)
- Static placement of objects (overflow-checked), struct scalarization,
  memset expansion with an explicit bound, critical-edge splitting, wide
  accesses, intrinsic expansion, no-wrap promises, `sea-widen-memory`.
- Tracking and shadow memory, fat-pointer companions, `sea-lower-ptr-index`.
- The VC lowering pipeline with upstream sccp / cse / canonicalize.
- Check jobs: `sea-check-ptr-index` (GEP promises), the align check.
- Every pass states its contract and checks its postcondition.

### Interpreter (`sea-run`)
- The reference semantics: concrete and abstract (bounds-checked) memory,
  inputs per nondet site and memory cell, traces, prints.

### VC generator (`sea-vc`)
- SeaHorn-style BMC VCs over the Expr library (ported from SeaHorn), with z3,
  Yices 2 and Bitwuzla (optional) backends; array and lambda memory
  encodings; ite or equality joins.
- Counterexample replay through the interpreter, validated value by value
  (exit 2 on a disagreement); the source location of a failed assertion.
- SeaM (`--seam`): object-aware rewriting of loads and stores, with ARM,
  Store-Map, memory operations as terms, null as an object, mixed-width
  terms, initial word encoding (`--seam-words`), and the A-INB assumption
  assumed and reported (exit 4 for a sat that leaves an object).
- The pointer sort (PTR_INDEX, PTR_EQ, PTR_DIFF, ...; `--ptr-mode`), erased
  at the solver boundary; whole-query type check (`--vc-typecheck`).
- Bit-vector / Boolean normalization (`--simplify`); Ackermann lowering of
  read-only arrays with the stride rule (`--ackermannize`, `--ack-stride`).
- Assurance: the per-firing rule check (`--seam-check`), the rule trail
  (`--seam-trail`), `--eq-audit`, `--dag-stats`.
- Limits and progress: `--timeout`, `--mem-limit`, `--vcgen-only`,
  `--progress`.
- Profiles (`--config`, LLVM config files), `--format=jsonl`, `--agent`.

### Tools and utilities
- `sea-reduce` (mlir-reduce with sea patterns and the sea reduction tree)
  and `sea-reduce-test` (`utils/reduce-test.py`) for reduction.
- `sea-seam-export`: exports a straight-line program's SeaM terms (raw,
  per `sea-vc` configuration, and after the solver boundary) and the
  rewriter's rule firings with their premises, as versioned JSON for the
  Lean conformance checks of seam-lean ([docs/SeamExport.md](docs/SeamExport.md)).
- `--version` for every tool; `sea-vc` prints `tool.version:` first.
- Source tree only: `utils/bench.py` (benchmark suites in separate
  repositories, tiers and gates), `utils/query-diff.py`, the fuzzers and
  semantic oracles; `just release-check`.
