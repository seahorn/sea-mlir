# Fuzzing with your own executor

`sea-run --fuzz` ([Fuzzing](../reference/fuzzing.md)) runs every trial in
the interpreter. A project outside sea-mlir can run the trials with an
executor of its own instead, for example compiled code for a fragment of
sea, and keep everything else of the fuzzer: the coverage, the comparison
buckets, the assume frontier, the corpus and MCMC strategies, the files
and the report. It builds a driver against the developer package
([Extending sea-mlir from outside](extending.md)), implements
`sea::FuzzExecutor` and calls `sea::fuzzWith`. The interpreter replays
the trials that matter, so every finding in the report is a run of the
interpreter.

The interfaces have no stability promise: pin a sea-mlir commit
([Extending sea-mlir from outside](extending.md#no-api-promise-pin-a-commit)).
The design and its reasons are in
[FuzzGuidance.md](https://github.com/seahorn/sea-mlir/blob/main/docs/design/FuzzGuidance.md).

## The headers

The fuzz guidance library is part of `SeaMLIR::SeaInterp`. Its public
headers, in `include/sea/Interp/`:

| Header | What it is for |
|---|---|
| `FuzzMap.h` | `FuzzMap::of(program, error)`: the ids of one program, its CFG blocks, the edges between them (id 0 is the entry), its gates (`sea.assume`, `sea.unreachable`), its comparisons (`sea.icmp`, `sea.addr.cmp`) with their roles, and its input sites. The same program text gives the same ids in every process. |
| `FuzzInputs.h` | `FuzzInputs`: where an executor reads a trial's input values, `value(site, ctx, width)`, `cell(site, ctx, object, addr, cellWidth)` and `fnValue(fn, args, width)`. Only the library creates one. |
| `FuzzTrace.h` | `FuzzTrace`: the per-trial buffer the executor writes through inline recorders (`enter`, `passAssume`, `compare`, `distance`); `FuzzTrialEnd`, how a trial ended; `fuzzCmpBucket` and `fuzzFlipDistance`, with 64-bit fast paths `fuzzCmpBucket64` and `fuzzFlipDistance64`. |
| `FuzzGuidance.h` | `FuzzGuidance`, which reads the traces for the strategies. An executor does not use it. |
| `FuzzExecutor.h` | `FuzzSemantics`, the `FuzzExecutor` interface, and `fuzzWith`, the entry point. |

`Fuzz.h` has the rest of what a driver needs: `FuzzOptions`,
`FuzzReport`, `readCorpus` for seed files, and `printFuzzReport`, which
prints the `fuzz.*` lines of a report as `sea-run` does.

## Writing an executor

An executor implements three functions:

- `name()`: a short name for the report (`fuzz.executor: name=`).
- `prepare(program, map, semantics, error)`: called once, before any
  trial. The executor readies itself for `program`, whose ids are `map`
  (valid until `fuzzWith` returns), and fails with a message on anything
  it does not implement.
- `run(inputs, trace)`: one trial. It reads its inputs from `inputs`,
  records its events in `trace` (reset before the call) and returns a
  `FuzzTrialEnd`.

On every program `prepare` accepts, a run must compute what `sea-run`
computes on the same inputs: sea semantics, every op total, bit-vector
results. `evalPureOp` (`include/sea/Dialect/Sea/Semantics.h`) is the
definition of the value ops, and an executor can call it for ops it does
not compile.

### Refusals

`prepare` refuses, with the reason, every program it cannot run exactly:
an op outside its fragment, input sites with a dynamic context if it
does not track contexts (`FuzzMap::Site::dynamicCtx`; the rules are in
[FuzzGuidance.md](https://github.com/seahorn/sea-mlir/blob/main/docs/design/FuzzGuidance.md#contexts)), memory sites,
bounded math ops (`ulp`), axiom instances (`FuzzMap::Gate::axiom`),
`sea.apply` and trigger axioms unless it implements their rules, and
a `FuzzSemantics` setting it does not implement (`addr0IsNull`,
`memhavocNullNoop`; `maxSteps` it must implement). A trial cannot be
declined: a trial the executor cannot run ends with status `error` at an
op, the first such trial at each op is replayed, and the interpreter's
run of it is a mismatch. So `prepare` refuses whatever the executor
cannot run.

`fuzzWith` itself refuses, before any trial, a module with seaimp ops,
`FuzzOptions::deferMemoryErrors` and reach targets: these are
interpreter-only.

### Events

The executor records into the trace while it runs, with the ids of the
map:

- `trace.enter(0)` first, before the first op of the entry block; then
  `trace.enter(edge)` before the first op of every block entered, with
  the edge's id (`map.edgeId(from, to)`, known at each branch when the
  program is compiled).
- `trace.passAssume(gate)` after a `sea.assume` whose condition is 1. A
  false assume is no event: it ends the run.
- `trace.compare(cmp, bucket)` once per evaluation of a comparison in a
  CFG block, before its result is defined, with
  `fuzzCmpBucket(pred, a, b)` of its operands. Comparisons in bodies run
  as nested ops (`sea.call`, `sea.apply`, box bodies) are not reported.
- `trace.distance(cmp, flip)` after the result of a comparison whose role
  is `CmpRole::Assume` is defined, with
  `fuzzFlipDistance(pred, a, b, result)`.

`compare` and `distance` record nothing when comparison coverage is off;
the executor may call them anyway. The recorders check their ids only in
builds with `SEA_EXPENSIVE_CHECKS`: an id outside the map is undefined
behaviour.

### Inputs

The executor reads each input when the run reaches it, in execution
order, and only the inputs the run reaches: no speculative or hoisted
reads. A key (site and context, memory cell, or function and arguments)
has one value per trial. A key the trial has no value for gets a fresh
one from the strategy at its first read, and a fresh value can depend on
the values read before it, so the order of first reads is part of a
seeded run. The executor has no randomness of its own and is
deterministic: the same answers from `FuzzInputs` give the same trace and
end. A failed read ends the trial with status `error` at the site's op.

### The end

`FuzzTrialEnd` holds:

| Field | Value |
|---|---|
| `status` | `Halted`, `AssertFailed`, `AssumeBlocked`, `StepLimit` or `Error`; `LemmaViolated` only from an executor that implements axiom instances, `sea.apply` or trigger axioms |
| `at` | the op the run stopped at: the `sea.halt`, the failing assert, the blocking gate, the op of the step limit, the op of an error; required for `Error` |
| `gate` | for `AssumeBlocked` only: the blocking gate's id |
| `steps` | the steps of the run, by the rule below |
| `message` | for `Error`: why |

### Steps

`FuzzSemantics::maxSteps` means the same for every executor, and the
count is the interpreter's, exactly:

- in a CFG block, every executed op counts one step, terminators
  included, except print ops and `sea.cover`;
- a `sea.call` of a macro also counts each op of the body it runs, except
  the terminator;
- a `sea.apply` also counts each op of the lemma formulas it evaluates,
  except the terminator, in order with short-circuit: `requires`, then
  the guard `when`, then `ensures`; trigger axioms are checked after each
  op that applies their function, with the same steps;
- a `sea.box.all` also counts one step per index and each body op per
  index, a `sea.box.set` one step per cell and each body op per cell,
  except the terminator.

The count is checked before each step: the run whose next step would be
step `maxSteps + 1` stops with `StepLimit` at that op, and its `steps` is
`maxSteps + 1`. A compiled executor can add a block's static count at
block entry and count per op only in a block where the limit falls. The
full rule is in [FuzzGuidance.md](https://github.com/seahorn/sea-mlir/blob/main/docs/design/FuzzGuidance.md#steps).

## Driving it

```cpp
sea::FuzzOptions fo;
fo.trials = 10000;
fo.seed = 1;
fo.cmpCoverage = true;      // sea-run's default
MyExecutor executor;
std::string error;
mlir::FailureOr<sea::FuzzReport> report =
    sea::fuzzWith(program, executor, seeds, fo, error);
if (mlir::failed(report)) {
  llvm::errs() << "error: " << error << "\n";
  return 1;
}
sea::out::Emitter out(llvm::outs(), sea::out::Format::Text);
sea::printFuzzReport(out, *report, fo, seeds, /*gateLines=*/false);
```

`FuzzOptions` holds the options of `sea-run --fuzz`; the driver parses
its own command line into it. `fuzzWith` runs the seeds, then the corpus
strategy or the MCMC chain, with one random stream seeded by
`FuzzOptions::seed`, and writes failing and kept inputs to
`FuzzOptions::outDir` as `sea-run` does.

The fuzzed program is the one the executor runs. A driver that changes
the program before fuzzing it (its own passes) fuzzes the changed
program: it gives that program to `fuzzWith`, and writes it as text with
locations (`--mlir-print-debuginfo`, or `OpPrintingFlags::enableDebugInfo`)
to a path of its own, outside `outDir` and every corpus directory (a
corpus reader takes every file of such a directory as an input). Then
`sea-run <that file> --input-file=<a finding>` reproduces each finding.

## Replays and the trust boundary

The interpreter is the reference. `fuzzWith` runs these trials again in
the interpreter, whatever the executor, with no switch to turn it off:

- every trial with a first hit: a new block, edge, passed assume,
  comparison bucket, or a deeper frontier than any trial before;
- every kept trial, before its file is written;
- the first failing trial (`assert-failed`, `lemma-violated`) at each op,
  and the first `error` trial at each op.

A replay draws no fresh values: it reads exactly the values the executor
read. It compares the keys and values read, the end (status, `at`, gate,
steps) and the trace (the edges and assumes in first-hit order, the
comparison bucket counts, the flip distances, the path hash). The first
difference stops the run with `fuzz.executor-mismatch`: a difference is a
bug of the executor, never a finding. A finding's report (its op,
message, location and assumptions) comes from its replay.

Trials that are not replayed count as the executor says. So a wrong
executor can hide a finding but cannot make one: a failing run that it
reports with another status and that has no first hit is not replayed,
and nothing compares it. The report fields that come from trials not
replayed are named on the `fuzz.executor` line. A wrong executor can also
steer the MCMC chain, which accepts a proposal by the cost of a trial
that may not be replayed; that misguides the search, but makes no
finding.

## Errors

`fuzzWith` fails with one of these, as text in its `error` argument; the
driver decides how to print it and how the run ends:

| Error | Meaning |
|---|---|
| `fuzz.executor-refused: <why>` | before any trial: the module has seaimp ops, deferred memory errors or reach targets were asked for, or `prepare` refused the program (`executor <name>: <why>`) |
| `fuzz.trace-invalid: <what>` | a trace or end breaks its shape: a trace made for another map or comparison setting, no edge for an end other than `Error`, a first edge other than 0, a passed gate that is no `sea.assume`, a flip distance of a comparison whose role is not assume, a gate set for a status other than `AssumeBlocked` (or missing for it), a blocking gate that is not a gate of the map, an axiom instance as the blocking gate, an `Error` end without `at` |
| `fuzz.executor-mismatch: trial <n> of executor <name>: <difference>; executor: <end>; interpreter: <end>` | a replay disagrees; with `outDir` set, the input is written to `mismatch-<n>.txt` there and the error ends with `; input: <file>` (or `; input not written: <why>` when writing failed), and `sea-run --input-file=<file>` reproduces the reference run |

## The report

The report of `fuzzWith` has the lines of `sea-run --fuzz`
([Output](../reference/fuzzing.md#output)) and one more, right after
`fuzz.trials`:

```text
fuzz.executor: name=example replays=10 ledger=replays executor-counts=steps,status,paths,gate-counts,blocked,frontier-mean,cmp-counts,blocked-before-assert-false,failure-counts,mcmc
```

`replays` is the number of trials run again in the interpreter.
`ledger=replays`: the `fuzz.assumptions` counts are of the replayed runs
only. `executor-counts` names the report fields that count trials not
replayed, as the executor reported them: `steps=` of `fuzz.trials`, the
`fuzz.status` counts, `paths=`, the per-gate counts, `fuzz.blocked`, the
frontier mean, the comparison bucket counts,
`fuzz.blocked-before-assert-false`, the count of each failure line
beyond its first trial, and the `fuzz.mcmc` totals. `sea-run` prints no
`fuzz.executor` line.

Interpreter-only, with no external executor: reach targets, deferred
memory errors, bounded math ops and `--fuzz-serve`.

## The example

`test/DevPackage/Inputs/fuzz-ext` is a complete external project:
`sea-fuzz-ext`, a driver of `fuzzWith` with an executor that compiles a
program into a register machine in `prepare` and runs it, without the
interpreter. Its fragment is integer code in CFG blocks: `sea.const`,
integer arithmetic, casts and `sea.select` (through `evalPureOp`),
`sea.icmp`, `sea.nondet` outside loops (sites with a dynamic context are
refused), `sea.assume`, `sea.assert`, `sea.br`, `sea.cond_br` and
`sea.halt`; it refuses everything else. `--program-out` writes the fuzzed
program once `prepare` accepts it. `just dev-package-check` builds it
against the build tree and against an install and runs it
(`test/DevPackage/dev-package-fuzz-executor.test`): it finds a failing
assert that the replay confirms, gives the statuses and coverage of
`sea-run` on the same seed, and refuses a program with a memory site.
