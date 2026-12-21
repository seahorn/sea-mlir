# Fuzz guidance as a library (design)

Status: implemented, all steps of the refactor plan (section 12):
the shared block numbering; the program map,
`include/sea/Interp/FuzzMap.h` (`lib/Interp/FuzzMap.cpp`, unit test
`unittests/FuzzMap`, run by `test/Interp/fuzz/fuzz-map.mlir`), from which
the fuzzer and `--fuzz-serve` take their ids; the inputs,
`include/sea/Interp/FuzzInputs.h` (`lib/Interp/FuzzInputs.cpp`, with the
library-private `lib/Interp/FuzzInputsImpl.h`), through which they read
their input values; and the trace and the guidance,
`include/sea/Interp/FuzzTrace.h` and `include/sea/Interp/FuzzGuidance.h`
(`lib/Interp/FuzzTrace.cpp`, `lib/Interp/FuzzGuidance.cpp`, unit test
`unittests/FuzzTrace`, run by `test/Interp/fuzz/fuzz-trace.mlir`): the
interpreter records each trial into a trace, which the guidance reads;
and the executor interface and `fuzzWith`,
`include/sea/Interp/FuzzExecutor.h` (in `lib/Interp/Fuzz.cpp`, with the
library-private path of `fuzz()` in `lib/Interp/FuzzRunner.h`, and the
report printer `printFuzzReport` in `lib/Interp/FuzzReport.cpp`; test
driver `unittests/FuzzExecutor`, run by
`test/Interp/fuzz/fuzz-executor.mlir`). The object library
`sea-fuzz-guidance-header-check` (`unittests/FuzzGuidance`) checks the
properties of the public headers that no run shows. The
developer-package example, an external executor, is
`test/DevPackage/Inputs/fuzz-ext` (run by `just dev-package-check`); the
user documentation is docs/guide/fuzz-executors.md.
Section 13 lists the decisions on the questions this design left open.

## 1. Goal

`sea-run --fuzz` (docs/reference/fuzzing.md) runs every trial in the
interpreter. The interpreter is the reference semantics and stays small
and general, so it is slow per step. A project outside sea-mlir that uses
the developer package (docs/guide/extending.md) can run trials faster by
compiling the program (a JIT, or C code generated ahead of time). It can
restrict itself to a fragment of sea that is easy to compile, which
sea-mlir cannot do. It still needs what decides which inputs to try next:
the coverage, the comparison buckets, the branch distance, the assume
frontier, the MCMC cost and chain, and the corpus keep rules. Today all of
this is private in `lib/Interp/Fuzz.cpp`, so such a project would have to
copy it.

This design makes the guidance a library that any executor can feed:

- a **program map** of ids computed from the program, so that an executor
  compiled from the same program uses the same ids;
- a **trace**, a flat per-trial buffer that the executor writes while it
  runs and the guidance reads after the run;
- **inputs** that the strategy owns and the executor reads;
- an **executor interface**, of which the interpreter is one
  implementation;
- the **guidance**, the code of today moved behind that interface;
- the **strategies** (the corpus loop and the MCMC chain), written against
  the executor interface, with the trials that matter replayed in the
  interpreter.

The supported entry point for an external project is
`fuzzWith(program, executor, seeds, options)`: it implements
`FuzzExecutor` and uses our strategies unchanged. `FuzzGuidance` is a
class of its own because the strategies are written against it, but it
is not documented or tested as an entry point, and neither is the map
alone.

### Non-goals

- Defining or checking the fragment that an external executor supports.
  The executor refuses what it does not implement (section 6).
- A plugin mechanism: sea-run does not load executors. An external project
  builds its own driver that links the library, as with external passes.
- API stability. Version 0.x interfaces change without notice; an external
  project pins a commit (docs/guide/extending.md).
- Multi-threaded fuzzing in one process (section 9), batches of trials.
- With an external executor: reach targets (`--reach-targets`, `sea-vc
  --reach-corpus`), deferred memory errors (`--defer-memory-errors`),
  bounded math ops (`ulp`), serve mode (`--fuzz-serve`). They stay
  interpreter-only; `fuzzWith` refuses the first two with another
  executor, and an executor refuses programs with the third.
- Declining a single trial: an executor accepts or refuses a program in
  `prepare`; a trial it cannot run ends with `Error` at an op, which is
  replayed (section 6) and, since the interpreter runs it, is a mismatch.
  An executor therefore refuses statically whatever it cannot run.

## 2. Layers

```text
  FuzzMap  <- computed from the ProgramOp (ids)
     |
  strategy (fuzzWith: corpus loop, MCMC chain, seeded RNG, corpus, files)
     |  FuzzInputs (values, drawn on demand)          ^ FuzzTrialFeedback
     v                                                |
  FuzzExecutor::run --writes--> FuzzTrace --read--> FuzzGuidance::absorb
     |                                                (coverage totals,
     | trials with first hits, kept, failing, erring  keep rule, cost)
     v
  interpreter replay (the reference; a mismatch is an executor error)
```

## 3. The program map

`FuzzMap::of(program)` lists the ids of one program. An id is a position
in a list built in a fixed order from the IR; nothing is stamped on the
program, and existing `sea.block_ids` attributes are not read.

| List | Order (the id) | Today |
|---|---|---|
| blocks | the order of `sea-stamp-block-ids` (a block, then the blocks of the `sea.loop` that ends it, recursively, then the next block of its region) | same (step 0) |
| edges | id 0 is the entry (-1, 0); then per block in id order the transfers of its terminator in successor order, each (from, to) pair once | same (step 1) |
| gates | `blockingOpsOf`: `sea.assume` and `sea.unreachable` in walk order | same |
| comparisons | `sea.icmp` and `sea.addr.cmp` in walk order | same (`FuzzReport::cmps`) |
| input sites | `inputSitesOf`; keyed by the site number on the op | same |

Each entry carries what an executor and the guidance need: a block its
enclosing `sea.loop`; a gate whether it is an assume, an axiom instance
(a false one ends the run as `lemma-violated`), the assume before
`assert false` (`isAssumeBeforeAssertFalse`), its comparison and negation
(`conditionCmp`); a comparison its predicate, operand width and role
(assume, branch, value); a site its kind, width, callee, the static
context of an unrolled copy, and whether its context is dynamic.

### Regions

The region ops a program can hold are `sea.loop` (a body region, an
optional `inv` region and `post` regions), `sea.box.all` and `sea.box.set`
(one body block each). `sea.func` and `sea.lemma` are module-level ops; a
`sea.call` or `sea.apply` runs their single-block bodies as nested ops.
The map's CFG blocks are the blocks of the program body and of every
`sea.loop` body region, nested ones included. Skipped, not refused: the
`box.all` and `box.set` bodies and the `inv` and `post` regions. They are
single blocks ending in `sea.yield` that a run never enters as blocks
(the interpreter evaluates box bodies as nested ops and does not run
`inv` / `post` at all). Their comparisons are in the comparison list, as
today, and never evaluated by a trial.

The edges a run can take are: `sea.br` and `sea.cond_br` to their
successors, `sea.loop` to its head, `sea.loop.next` to its loop's head,
`sea.loop.exit` to the exit block it names. `FuzzMap::of` checks, as a
postcondition, that every listed block ends in one of these terminators or
in `sea.halt` / `sea.unreachable`, that every successor of a listed block's
terminator is listed, and that every region of an op in a listed block is a listed
`sea.loop` body or a skipped region. A failure (`fuzz-map.postcondition`)
is a bug of the map, an op it does not know yet, not an input error: the
map refuses nothing that the fuzzer runs today. seaimp ops have no
semantics at run time (docs/design/SeaImp.md); sea-run refuses a module
with any (`run.seaimp`, in `tools/sea-run/sea-run.cpp`), not `fuzz()`, so
`fuzzWith` refuses them itself (`findSeaImpOp`) before the map is built.

### Block numbering, and a bug it fixes

Before step 0, block ids were positions in `program.getBody()` at three places:
`Fuzzer`'s `blockId` and `FuzzServerImpl`'s `blockId` in
`lib/Interp/Fuzz.cpp`, and the `blockId` of `--fuzz-reachable` in
`tools/sea-run/sea-run.cpp` (the reachable-block coverage). The blocks of
`sea.loop` regions were in none of these maps, so `lookup` gave them
id 0. On `test/Interp/sea-loop.mlir`, program `@iter`:

```console
$ sea-run --program=iter test/Interp/sea-loop.mlir --fuzz=50 --fuzz-coverage-out=-
...
fuzz.coverage: blocks=5 blocks-total=2 edges=6 ...
```

Five blocks are counted against a total of two, and the coverage lists
`block: 0` four times and `edge: 0 0` four times. The same lookup feeds
the path hash and the `new.blocks` / `new.edges` of `--fuzz-serve`, and
`--fuzz-reachable` gave no wrong answer: its target files name only
body blocks (a loop block is refused), and only its id map was
body-only.

The map numbers every CFG block in the order of `sea-stamp-block-ids`, the
one block numbering rule sea-mlir already has. The pass's comment says
that this is the block order of the program after `sea-inline-loops`, so
that a `sea.loop` program and its inlined CFG form get the same ids. This
was checked: every `.mlir` file under `test/` that contains `sea.loop`
and no split markers was run through `sea-opt --sea-stamp-block-ids`, then
`--sea-inline-loops`, and the ids on the terminators of each inlined
program were read in body order. 168 programs (among them the nested
loops of `@nested`, `@brk` and `@incfg` in `test/Interp/sea-loop.mlir`)
gave 0, 1, ..., n-1. Four programs did not
(`test/VC/instantiate-assumes-loop.mlir` `@loop`, `@loop_claim`;
`test/Transforms/summarize-loops-strip.mlir` `@count`, `@two`): they carry
producer ids on some blocks already, which the pass leaves alone
(`stamp.partial-ids`), so they say nothing about the order; the map does
not read those attributes. Ten files did not go through the two passes
(they need options or side files) and were not checked. For a program
without `sea.loop` the ids do not change.

Step 0 of the refactor (section 12) makes all three places use the shared
numbering, on its own, because it changes output.

### Stability

An id is a position. A program change that adds, removes or reorders
blocks, gates, comparisons or terminator successors renumbers the entries
after it. A change inside ops (constants, other arithmetic, locations)
keeps every id. The map is a function of the program text, so both sides
must read the same text.

**The fuzzed program is the one the executor runs.** An executor that
lowers the program before compiling it (its own passes) fuzzes the
lowered program: `prepare` gets that program, the map is computed from
it, and the replays run it. An external driver writes the program it
fuzzes as text (with `--mlir-print-debuginfo`) to a path of its own,
outside every corpus directory and outside the `--fuzz-out` directory, so
that `sea-run <that file> --input-file=<a finding>` reproduces every
finding. Not inside them: `readCorpus` takes every regular file of a
directory whose name does not start with `.` (`lib/Interp/Fuzz.cpp`), so
the program would be read as a corpus file and fail, and the `--fuzz-out`
directory must be empty when a run starts. This is for external drivers
only: sea-run fuzzes the file it was given and writes nothing new. sea-run
transforms nothing before fuzzing except `--link` (side files of
`sea.func` ops) and `--print-refs` (print ops only).

There is no digest of the map. An executor built ahead of time for one
program and run on another is caught by the replays (section 6), which
cover every trial with new coverage; a digest would catch it earlier but
is a mechanism without a use yet.

## 4. The trace

### Events

An earlier sketch had events `block(from, to)`, `assume(gate, passed)`,
`cmp(id, pred, a, b)` and `end(status)`. The design keeps their content
and changes their form:

- `enter(edge)`: one call per block entry, with the edge id from the map
  (the executor knows it statically at every branch). The trace keeps the
  edges taken and the path hash, for which it looks up the target block
  of the edge.
- `passAssume(gate)`: a `sea.assume` held. There is no event for a failed
  assume: a false assume ends the run, so it is the end status
  (`AssumeBlocked`, with the gate).
- `compare(cmp, bucket)`: one call per evaluation of a comparison, with
  the bucket that the executor computes (`fuzzCmpBucket`). The predicate
  is static (in the map), and the operand values do not enter the buffer:
  they would make the buffer variable-sized (wide integers), and the
  guidance only needs the bucket.
- `distance(cmp, flip)`: for comparisons whose role is assume, the flip
  distance of the evaluation (`fuzzFlipDistance`: how far one operand must
  move for the outcome to change). Today the fuzzer keeps the last
  operands of such a comparison and computes, when a gate blocks, the
  branch distance of the predicate the gate needed. The gate blocked, so
  the predicate it needed is the one that did not hold on the last
  evaluation, whatever the gate's negation. The flip distance of the last
  evaluation is therefore the same number, and it needs no operands in
  the buffer.
- the end of the run is the return value `FuzzTrialEnd`: status, the op
  it stopped at, the gate for `AssumeBlocked`, the steps, a message for
  `Error`.

Input reads are not events. They go through `FuzzInputs` (section 5),
which the strategy owns, so the strategy sees every read directly.

### Order and meaning

- The first event of a trial is `enter(0)`, the entry edge, before the
  first op of the entry block. Each later block entry calls `enter` before
  the block's first op, including entries by `sea.loop`, `sea.loop.next`
  and `sea.loop.exit`.
- `passAssume` comes after the condition of a `sea.assume` evaluates to 1,
  for every assume, axiom instances included (a false axiom instance ends
  the run as `LemmaViolated`).
- `compare` comes once per evaluation of a `sea.icmp` or `sea.addr.cmp`
  in a CFG block of the program (body or `sea.loop` body), before its
  result is defined, and only if comparison coverage is on. Comparisons in
  bodies run as nested ops (`sea.call`, `sea.apply`, box bodies) are not
  reported, as today (`onCmp` fires in the interpreter's block loop only).
  `distance` comes after the result of a comparison with role assume is
  defined.
- A step limit is checked before an op, so an op that the limit stopped
  produces no event.
- Contexts are not in the trace: a block entered in several iterations is
  one block, an edge one edge. They matter for input keys only
  (section 5).

The order of the events matters for two outputs only: the path hash (the
sequence of blocks entered) and the order of first hits, which serve mode
reports (`new.blocks`, `new.edges`, `new.assumes` are in the order first
reached). The buffer keeps both (below). Everything else the guidance
computes is a set or a count.

### Status values

`RunStatus`: `Halted`, `AssertFailed`, `AssumeBlocked` (with the gate),
`StepLimit` and `Error` from any executor. `LemmaViolated` comes from an
executor that implements lemmas: a false axiom instance (`sea.assume`
marked `sea.axiom`), or an `ensures` that is 0 at a `sea.apply` or at a
trigger axiom's application; a `requires` that is 0 there is
`AssertFailed` at the applying op (section "Steps" has the order). An
executor that does not implement them refuses such programs in `prepare`.
`MemoryError` comes from the interpreter only, since deferred memory
errors are interpreter-only. `FuzzTrialEnd::at` is required for `Error`:
errors are grouped by that op.

### Steps

`maxSteps` means the same for every executor: the count is the
interpreter's, exactly, and an executor stops at the same op. The rule
(`lib/Interp/Interpreter.cpp`):

- in a CFG block, every executed op counts one step, terminators
  included, except print ops and `sea.cover`;
- a `sea.call` of a macro also counts each op of the body it runs, except
  the terminator (`execCall`);
- a `sea.apply` also counts each op of the lemma formulas it evaluates,
  except the terminator (`evalLemmaFormula` from `checkLemmaAt`). The
  formulas are evaluated in order with short-circuit: `requires` first
  (0: the run ends `AssertFailed` at the applying op, nothing more is
  evaluated); then the guard `when`, if any (0: the application holds,
  `ensures` is not evaluated); then `ensures` (0: `LemmaViolated`);
- trigger axioms: after every op that applies a function some `trigger`
  axiom of the module is about (`ufApplication`; `checkTriggers`, called
  after such an op in a CFG block, after a nested op, and after a
  `sea.call` of a `sea.uf` declaration or of a definition that replaced
  one), each such axiom is checked at the op's operands as a `sea.apply`
  is, with the same steps and order; no trigger fires for ops inside a
  formula being evaluated (`formulaDepth`);
- a `sea.box.all` also counts one step per index of the box and each body
  op per index, except the terminator (`execBoxAll`);
- a `sea.box.set` also counts one step per cell and each body op per cell,
  except the terminator.

The count is checked before each step: the run whose next step would be
step `maxSteps + 1` stops with `StepLimit` before that op, and its
`FuzzTrialEnd::steps` is `maxSteps + 1` (the interpreter increments, then
compares; the fuzzer sums that number into `steps=`). An executor may
refuse modules with lemmas or trigger axioms in `prepare`; if it accepts
them, the rule above, order included, is exact for it too. A compiled
executor can add a block's static count at block entry and fall back to
counting per op in a block where the limit falls (or one with calls and
boxes, whose counts depend on values).

`FuzzTrialEnd::steps` is the count of the run; the report's `steps=` is
their sum, as today.

## 5. Inputs and randomness

`FuzzInputs` holds one trial's input values: the strategy's preset (a
corpus entry with mutations, or a seed's text) and a callback that makes
a fresh value for a key without one. The executor calls `value(site, ctx,
width)`, `cell(site, ctx, object, addr, cellWidth)` and `fnValue(fn,
args, width)` when the run reads an input; a key has one value per trial
(asking again returns it). This was `FuzzSource`, moved, without the
`NondetSource` base. The interpreter's executor wraps it in a
`NondetSource`; that wrapper, inside the library, keeps the origins of
the values (for `nondet:` lines) and moves the value of a bounded math op
into its bound (`fpMathDrawWithin`; `FuzzNondetSource::ufValue`,
`lib/Interp/FuzzInputsImpl.h`).

The strategy owns the one random stream (`std::mt19937_64`, seeded by
`FuzzOptions::seed`). Fresh values are drawn when the run first reads the
key, because a value can depend on values read earlier (range bounds over
other sites, `rangeValue`), and because a site in a loop has one key per
context, so the keys are not known before the run. Therefore the order
of first reads is part of the random stream. An executor:

- reads each input when the run reaches it, in execution order, and only
  the inputs the run reaches (no speculative or hoisted reads);
- has no randomness of its own; a key without a value is the strategy's
  to fill, never the executor's;
- is deterministic: the same answers from `FuzzInputs` give the same
  trace and end.

Only the library creates a `FuzzInputs`: its constructor is private, and
its strategy side, `FuzzInputs::Impl` (the preset, the seed's text, the
values read, the fresh-value callback), is defined in
`lib/Interp/FuzzInputsImpl.h`, which is not installed; `Impl::make` is
the one way to make one. The callback is the strategy's: `FuzzInputs`
draws no random numbers. A preset value of another width than the read
is ignored and the key gets a fresh value, as `FuzzSource` did.

The values read, in today's key order (`Key`: site, context text, cell,
function), are the trial's input in the `--input` syntax, so every trial
of every executor replays with `sea-run --input-file`. The key order is
part of the random stream too (a mutation picks the k-th entry), so the
refactor keeps it.

### Contexts

The context of a site in a loop is the iteration indices of its enclosing
loops (docs/design/Unroll.md). An executor that supports sites in loops
computes it as the interpreter does (`lib/Interp/Interpreter.cpp`,
"Contexts"; there is no library tracker):

- CFG loops: if the program body's CFG is reducible and has a cycle, the
  interpreter builds its WTO (`include/sea/Analysis/Wto.h`,
  `programFactsOf`). The context starts as `depth(entry)` zeros. On each
  edge u -> v between blocks of the program body, `Wto::edge(u, v)` says
  what changes: drop one index per component in `exits`, add 1 to the
  last index if `feedback`, append one 0 per component in `entries`
  (`stepCtx`). An irreducible CFG has no WTO, and its sites have the
  empty context. The edge rule is static per edge, so a compiled executor
  can emit it on the edge.
- `sea.loop`: entering the loop appends 0 (`enterLoop`), `sea.loop.next`
  adds 1 to the last index (`nextIteration`), `sea.loop.exit` drops it
  (`exitLoop`); a branch inside a loop body changes nothing. The edge from
  a `sea.loop` of the program body to its exit block also applies the WTO
  edge rule of (the loop's block, the exit block).
- An unrolled copy carries its context on the op (`ctx [3, 0]`,
  `FuzzMap::Site::staticCtx`); a site op with one that is also in a loop
  is an error (`interp.site-context`).

An executor that does not track contexts refuses programs with a site
whose `dynamicCtx` is set.

### Memory cells

A cell of an abstract memory is keyed by the object's name as the
interpreter names it (`stack.3`, `heap.4`). An executor that reads nondet
memory has to name objects the same way; a first executor will likely
refuse memory input sites.

## 6. The executor contract

An executor implements `FuzzExecutor`:

- `prepare(program, map, semantics)`: readies it for the program it runs
  and fails, with a message, on anything it does not implement: an op
  outside its fragment, dynamic contexts, memory sites, axiom instances,
  bounded math ops, a `FuzzSemantics` setting (`addr0IsNull = false`,
  `memhavocNullNoop = false`). sea-mlir does not define the fragment and
  does not check it.
- `run(inputs, trace)`: one trial.

On every program `prepare` accepts, a run must compute what `sea-run`
computes on the same inputs: sea semantics, every op total, bit-vector
results (`evalPureOp` in `include/sea/Dialect/Sea/Semantics.h` is the
definition; an executor can call it for ops it does not compile). It must
count steps by the rule of section 4, read its inputs and record its
events as sections 4 and 5 say, and give `at` for an `Error` end.

### Replays

The interpreter is the reference. `fuzzWith` runs these trials of its
executor, whatever the executor, again in the interpreter; there is no
switch to turn the replays off and no field by which an executor declares
its trials reference runs:

- every trial with any first hit: a new block, edge, passed assume,
  comparison bucket, or a deeper frontier than any trial before,
  whatever the keep mask asks for (a trial whose only first hit is a
  comparison bucket is replayed under `--fuzz-keep=blocks` too), and
  whether or not it joins the corpus (a kept trial dropped for a full
  corpus included);
- every kept trial, whatever its status (`step-limit` included); a kept
  trial is replayed before its file goes to `--fuzz-out` (where peers
  read it by `--fuzz-sync`), so no peer reads an unchecked entry;
- the first failing trial (`assert-failed`, `lemma-violated`) at each op,
  and the first `error` trial at each op.

`step-limit` trials that are not kept, the trials with no first hit, and
the later failing and erring trials of an op are not replayed. With
`--keep-going` a failing op is replayed once, not once per trial.

What the report prints from trials that were not replayed is the
executor's: the totals of `fuzz.trials` (`steps=`), `fuzz.status` (the
status totals), `paths=` of `fuzz.coverage` and the `path:` lines of the
coverage file, the per-gate `passed`, `blocked`, `distance` and
`measured` counts (`fuzz.gate`, `gate:` lines), the `fuzz.blocked` counts,
`mean=` of `fuzz.frontier`, the comparison bucket counts (`counts=` of
`cmp:` lines; which buckets are covered is replayed, being first hits),
`blocked-before-assert-false`, the `count` of each `fuzz.failure` and
`fuzz.limit` line beyond the first trial, and the `fuzz.mcmc` totals. The
`fuzz.executor` line names these fields (`executor-counts=`).

A replay draws no fresh values: its preset is exactly the values the
executor read, and a key the interpreter reads that is not among them
ends the replay with an error, which is a mismatch. The replay compares:

- the keys and values read (the interpreter's against the executor's);
- the end: status, `at`, gate, steps;
- the trace: the edges and their first-hit order, the assumes passed and
  their order, the comparison counts and flip distances, the path hash.

A replay that disagrees is the executor's bug, not a finding: the fuzzer
stops with error `fuzz.executor-mismatch`, names the trial, both answers
and the first difference, and writes the input to `--fuzz-out` so that
`sea-run --input-file` reproduces the reference run. A broken premise is
the answer; the fuzzer does not go on past it. A finding's report (its
op, message, location, the assumptions it used) comes from its replay.

The replays check the coverage claims (every first hit), the corpus
(every entry later trials mutate) and every finding (the first failing
or erring trial at each op). They do not check everything the strategy
acts on: the MCMC chain accepts or rejects a proposal by its cost, and a
proposal that reached nothing new is not replayed, so a wrong executor
can steer the chain. That misguides the search only; it cannot make a
finding, since findings are replayed.

The same principle as for external passes (docs/guide/extending.md,
"The text boundary") holds: what the report calls a finding is a run of
the interpreter. The executor decides which inputs are tried and, for
the trials not replayed, which of them count as failing. So a wrong
executor can hide a finding but cannot make one: a failing run it
reports with another status and no first hit is not replayed, and
nothing compares it. The report's `status` counts are the executor's
(`executor-counts=` names them). Sampling extra
replays to catch this would be a knob with no tuned value; the boundary
is stated instead.

The assumption ledger (`assume.*` lines, `FuzzReport::assumptions`) of a
run with an external executor counts the replayed runs only, and the
report says so (`fuzz.executor: name=<n> replays=<n> ledger=replays
executor-counts=<fields>`). sea-run prints no `fuzz.executor` line: its
trials are interpreter runs (section 8).
Deferred memory errors are interpreter-only, so `deferredStatusCount` and
the deferred lines need nothing from an external executor.

## 7. The guidance

`FuzzGuidance(map, {cmpCoverage, keep})` keeps the totals across trials:
the blocks, edges and assumes reached, the path hashes (capped at
`kFuzzPathCap`), the per-gate passes, blocks and least distances, the
per-comparison bucket counts, the deepest frontier and the frontier of the
corpus. `absorb(trace, end, error)` first checks the shape of the trace
and the end (below), then returns `FuzzTrialFeedback`:

- the new blocks, edges and assumes, in first-hit order;
- the number of new comparison buckets, whether the frontier is a new
  deepest, whether the path is new (`anyFirstHit` is the replay test);
- the frontier (distinct assumes passed);
- the blocking gate and its branch distance (the flip distance recorded
  for the gate's comparison in this trial, if any);
- the keep reasons (`kKeepBlocks`, `kKeepCmp`, `kKeepFrontier`) of those
  asked for.

The shape checks cost the entries the trial touched: the trace is one of
the guidance's map and comparison setting; its first edge is the entry
edge 0 (no edge at all only for an `Error` end, a run that stopped before
its entry block); every gate it passed is a `sea.assume`; every
comparison with a flip distance has role assume; `end.gate` is set
exactly for `AssumeBlocked`, is a gate of the map and is no axiom
instance (a false one ends the run as `LemmaViolated`; a
`sea.unreachable` gate can block, it is never passed). A trace that
breaks one is refused: `absorb` fails with `fuzz.trace-invalid: <what>`
and changes nothing, and the fuzzer stops with that error rather than
read it. The interpreter's traces never break them. Ids out of range are
not among these checks: a recorder writes at the id, so a bad id is
undefined behaviour, checked only in builds with expensive checks
(`SEA_EXPENSIVE_CHECKS`). What
a well-formed trace claims, the edges and assumes and buckets of a run,
is what the replays of section 6 check.

`kept(feedback)` records a kept trial for the frontier rule. The MCMC
cost is the former `chainCost` in two parts: `mcmcDistance(feedback)`,
the distance term (the bit length of the distance, `kMcmcUnknownDistance`
for a gate without one, 0 for an unblocked trial), and
`mcmcCost(frontier, distance)`, `kMcmcLevelWeight * (deepest - frontier)`
plus that term against the deepest frontier so far. The chain keeps a
state's frontier and distance term, not its cost, because the deepest
frontier moves between the trials whose costs it compares.
`fillReport` writes the coverage fields of `FuzzReport` (the gates' mcmc
counts stay the strategy's), `fillProgress` those of `FuzzProgress`.

The functions are the fuzzer's before step 3, moved: `cmpBucket` (now
`fuzzCmpBucket`), `bucketOutcome`, `branchDistance` (now
`fuzzFlipDistance`, section 4), the keep rule of `Fuzzer::trial`,
`chainCost`. `conditionCmp` moved into the map in step 1.

## 8. The strategies

`fuzzWith(program, executor, seeds, options)` is today's `Fuzzer::run`
over an executor: the seeds, then per trial the corpus strategy
(`nextEntry`: a corpus entry or the empty one with 1, 2, 4 or 8
mutations) or an MCMC step (`mcmcStep`), the range draws, the dictionary,
corpus sync, `--fuzz-out` files and progress, with the replays of
section 6 for every executor.

`fuzz(program, seeds, options)`, sea-run's entry point (`Fuzz.h`), runs
the same strategies on the interpreter through a library-private path:
an interpreter executor and a strategy runner declared in a header under
`lib/Interp/`, which the developer package does not install. That path
knows its trials are interpreter runs, so it replays nothing, keeps the
full `RunResult` of each trial for the report, and serves the
interpreter-only options (`reachTargets`, `deferMemoryErrors`). sea-run's
output is unchanged (the gates of section 12). Soundness rests on no
mark an executor could set: the public interface has none, and an
external executor reaches the strategies only through `fuzzWith`, the
one entry point the installed headers declare. The library also has an
internal entry point without replays, `fuzz_detail::fuzzUnreplayed`,
used by the ceiling test only (section 12, step 4); no installed header
declares it.

`fuzzWith` refuses, before any trial, a module with seaimp ops
(`findSeaImpOp`, as sea-run does), `reachTargets`, `deferMemoryErrors`,
and anything the executor's `prepare` refuses, each with the error
`fuzz.executor-refused: <why>`.

The report printer (the `fuzz.*` lines, now in `tools/sea-run/sea-run.cpp`)
moves into the library, so an external driver prints the same report and
the equivalence gate can compare text. The command-line options stay in
sea-run: an external driver defines and parses its own options into
`FuzzOptions`. That duplication is accepted; moving sea-run's option
definitions into the library would tie the library to `llvm::cl` for one
user.

### How FuzzOptions map

| Option | Goes to |
|---|---|
| `trials`, `seconds`, `seed`, `keepGoing`, `progressSeconds`, `onProgress` | strategy |
| `dictionary`, `dictShare`, `ranges`, `rangeShare` | strategy (fresh values and mutations in `FuzzInputs`) |
| `strategy`, `mcmcBeta`, `mcmcRestart`, `mcmcShare` | strategy (cost from the guidance) |
| `outDir`, `coverageOut`, `corpusMax`, `syncDirs`, `syncSeconds` | strategy |
| `cmpCoverage`, `keep` | guidance (and the `FuzzTrace` constructor: no comparison events when off) |
| `maxSteps`, `addr0IsNull`, `memhavocNullNoop` | `FuzzSemantics`, given to `prepare`; an executor refuses what it does not implement |
| `deferMemoryErrors`, `reachTargets` | the private interpreter path of `fuzz()` only; refused by `fuzzWith` |

## 9. Threading and determinism

The library is single-threaded, as `sea-run --fuzz` is: one strategy, one
guidance, one executor, one trace per process. Parallel fuzzing is several
processes with corpus sync (`--fuzz-sync`, `utils/fuzz-par.py`), which
works across executors since the files are the `--input` syntax. There is
no batch interface: the strategy picks a trial's input after it has the
feedback of the trial before, and a batch would change the trials of a
seeded run.

The strategy owns all randomness; the guidance draws none; the executor
has none. With a deterministic executor that reads in execution order, the
same program, seed, corpus and options give the same trials and output
(docs/reference/fuzzing.md, "Reproducibility"), and `fuzz()` (sea-run) gives
the same output as today.

## 10. Performance

Per event, today: a `std::function` call per block entry, assume and
comparison, a `DenseMap` lookup of the block id, a `DenseSet` insert of a
`Block *` and an edge pair, and for a comparison two `APInt` copies.

The design: the executor writes the buffer with inline recorders
(`FuzzTrace::enter` and the others): a test of a byte and at most a few
stores, no call into the library and no allocation. The guidance reads the
buffer once after the run, at a cost proportional to what the trial
touched. For a compiled executor the instrumentation is inlined machine
code; the only calls into the library during a run are input reads, which
are needed because fresh values depend on the reads before them. The
bucket and flip-distance functions get an inline 64-bit fast path
(`fuzzCmpBucket64`, `fuzzFlipDistance64`).

The strategy's own cost per trial (input preparation, `absorb`, keep
decisions, the corpus) is a ceiling on the speed any executor can reach.
Step 4 measures it with a null executor on the private path (section 12).

The replays cost one interpreter run per trial with a first hit, per kept
trial and per failing or erring op. First hits are rare after the first
seconds of a run, so the replays are expected to matter only at the
start; the `fuzz.executor` line reports their number.

Rejected:

- a virtual `TraceSink` with one call per event: an indirect call per
  block and comparison costs more than the compiled block it observes, and
  it would carry `APInt` operands across the library boundary;
- a stream of event records read after the run: memory grows with the
  steps (up to `maxSteps`, a million by default), and the guidance would
  read every event instead of every distinct entry.

The interpreter uses the same recorders: `RunOptions::fuzzTrace` sits
next to the hooks, and the interpreter records directly, taking its ids
from the map's lookups (a block's id and its edge at each block entry, a
gate's at each passed assume, a comparison's at each evaluation). Step 3
measured it against the hooks (Release builds, `sea-run --fuzz=20000
--seed=1`, five runs per side interleaved, with the trace's shape checks
of section 7): the median `steps/s` of the head over the base was 1.02
(`test/Interp/fuzz/cond.mlir`), 1.01 (`fuzz/cmp-wide.mlir`), 1.03
(`fuzz/blocked.mlir`), 1.03 (`loop-context.mlir`), 1.14
(`print/scopes.mlir`), and on the bench corpus 1.08
(`vcc/array_eq_ignore_case.mlir`) and 1.03
(`vcc/array_list_capacity.mlir`). No program was slower. The output of
those runs was the same on both sides.

## 11. What stays private

The input representation (`Key`, `Entry` and its strings), the fresh
value and mutation code (`freshValue`, `mutate`, `rangeValue`,
`dictValue`), the dictionary, the acceptance thresholds (`acceptAt`), the
interpreter's `NondetSource` wrapper (origins, bounded math), file
writing and corpus sync, `FuzzServerImpl`, the interpreter executor
and the strategy runner of `fuzz()`. Public are the map, the trace,
the inputs (as an interface for the executor; only the strategy creates
them), the executor interface, `fuzzWith` and the report printer; `FuzzGuidance` is declared but not an entry point
(section 1).

## 12. Refactor plan

Each step is one branch with its own gate. "Byte-identical" means
`utils/output-diff.py --old <base>/bin --new <head>/bin` over the
standalone programs of `test/Interp` and `test/VC`, with a matrix of fuzz
entries at fixed seeds:

```text
fuzz       sea-run: --fuzz=300 --seed=1
fuzz-cmp   sea-run: --fuzz=300 --seed=2 --fuzz-keep=all --fuzz-gates
fuzz-mcmc  sea-run: --fuzz=300 --seed=3 --fuzz-strategy=mcmc --fuzz-mcmc-share=0.5
fuzz-plain sea-run: --fuzz=300 --seed=4 --fuzz-cmp=false --fuzz-ranges=false --fuzz-dict-share=0.3
fuzz-cov   sea-run text: --fuzz=300 --seed=5 --fuzz-coverage-out=-
fuzz-defer sea-run: --fuzz=300 --seed=6 --defer-memory-errors --keep-going
```

plus the existing fuzz lit tests and `--fuzz-serve` tests.

0. **Block ids of `sea.loop` programs.** One numbering in the order of
   `sea-stamp-block-ids`, used by `Fuzzer`, `FuzzServerImpl` and
   `--fuzz-reachable` in sea-run. `sea::cfgBlocks` /
   `sea::cfgBlockIds` are declared in `include/sea/Dialect/Sea/SeaOps.h`
   and used by `sea-stamp-block-ids` too. The comments that
   state the old rule change with it: `FuzzReport::coveredBlocks` and
   `ServeResult` in `include/sea/Interp/Fuzz.h` ("position in the program
   body") and the coverage section of docs/reference/fuzzing.md ("A
   block's id is its position in the program body"). Gate: new lit tests
   on a `sea.loop` program (blocks hit at most `blocks-total`, distinct
   `block:` ids; a served run's `new.blocks` distinct), failing on the
   base; `--fuzz-reachable` stays body-only (letting it name loop blocks
   means widening `collectReachTargets`, a separate change);
   byte-identical on every program without `sea.loop`; the differences on
   `sea.loop` programs listed.
1. **FuzzMap.** Implement the map and its postcondition; `Fuzzer` and
   `FuzzServerImpl` take their ids from it. The map moves to
   `include/sea/Interp/FuzzMap.h`; the rest of the sketch moves with the
   step that implements it. Gate: byte-identical; a unit test of the map on
   programs with CFG loops, `sea.loop`, unrolled copies, box bodies,
   `inv` / `post` regions and a `sea.cond_br` to one block twice.
2. **FuzzInputs.** `FuzzSource` becomes `FuzzInputs` plus the
   interpreter's `NondetSource` wrapper; key order unchanged. Gate:
   byte-identical. Done: `FuzzInputs` in `include/sea/Interp/FuzzInputs.h`
   (a header of its own, as the map; the sketch had it in `FuzzTrace.h`),
   created only through the library-private `FuzzInputs::Impl` (no friend
   class: the sketch's `FuzzStrategyRunner` is step 4's); the wrapper
   `FuzzNondetSource`, `Key` and `Entry` in `lib/Interp/FuzzInputsImpl.h`.
   The failure of a read in a replay on a key the executor did not read
   (section 6) comes with the replays, in step 4.
3. **FuzzTrace and FuzzGuidance.** The hooks write a `FuzzTrace`;
   `Fuzzer::trial` calls `absorb`; the guidance functions move. Gate:
   byte-identical; throughput: `steps/s` of `sea-run --fuzz=20000 --seed=1`
   on five programs of `test/Interp` and two of the bench corpus, three
   runs each on a Release build, base and head; a slowdown is explained or
   fixed before merge. Done: `FuzzTrace` (with `FuzzTrialEnd` and the
   bucket and flip-distance functions) in `include/sea/Interp/FuzzTrace.h`,
   `FuzzGuidance` (with `FuzzTrialFeedback`) in
   `include/sea/Interp/FuzzGuidance.h`; the sketch keeps `FuzzSemantics`,
   `FuzzExecutor` and `fuzzWith` in `FuzzExecutor.h`. Choices made here:
   - A trace is made for one map and one comparison setting,
     `FuzzTrace(map, cmps)`, and keeps them (`map()`, `cmps()`); its
     buffers are private, sized by the constructor, and never resize or
     move (the trace is neither copied nor moved). The guidance reads it
     through `ArrayRef` accessors of what the trial touched
     (`edgesTaken`, `assumesPassed`, `bucketsHit`, `flipsRecorded`) and
     `bucketCount`, `flip`, `pathHash`. The recorders stay public and
     inline and check their ids only with `SEA_EXPENSIVE_CHECKS`
     (sea-mlir's Debug builds), not with `assert` alone: a Release build
     against an LLVM with assertions keeps `assert` on, and the check per
     event cost about 5% of `steps/s` on small programs (measured). No accessor
     hands out the buffers' addresses: a compiled executor that writes
     them directly has no user yet, and would bypass the recorders.
   - The interpreter records into the trace itself
     (`RunOptions::fuzzTrace`, no `std::function` call per event) and
     takes its ids from the trace's map by the map's lookups. The hooks
     `onBlock`, `onAssume` and `onCmp` stay for other users (the map's
     unit test); the fuzzer sets none of them.
   - `absorb` checks the shape of each trace (section 7) and reports a
     broken one as an error of its own result, `FailureOr` with the
     `fuzz.trace-invalid: <what>` text; the fuzzer and serve mode stop on
     it. No diagnostic kind is printed by the library itself, so the
     caller decides how the error ends its run.
   - The 64-bit fast paths (`fuzzCmpBucket64`, `fuzzFlipDistance64`) are
     inline in the header and read the low `width` bits of their operands
     (a sign-extended operand gives the same answer), and the `APInt`
     functions use them up to 64 bits. The interpreter computes a flip distance at every evaluation of
     a comparison whose role is assume, where the fuzzer before computed
     one branch distance per blocked trial; the fast path keeps that
     cheap for operands of at most 64 bits.
   - The coverage file is written from the report: `FuzzReport` gains
     `coveredEdges`, `coveredAssumes` and `pathHashes` beside
     `coveredBlocks`. `fuzz.blocked` is ordered from the per-gate counts
     (most first, then gate id, which is program order).
   - A `--fuzz-sync` file skipped for a value that does not fit its site
     is no trial, so the guidance does not read its run. Before step 3,
     the hooks had already counted the blocks, edges, assumes and
     comparison buckets of its partial run. This is the one output change
     of the step. `test/Interp/fuzz/sync.mlir` reaches the skip, but its
     partial run enters only the entry block, so no test output changes;
     `test/Interp/fuzz/sync-skip.mlir` pins the change (a skipped file
     whose run passes a rare branch before its bad value).
   - Serve mode absorbs each run too; it reads only the new blocks,
     edges and assumes and the blocking gate of the feedback, and the
     totals of `coverage()`.
4. **FuzzExecutor and fuzzWith.** `fuzzWith` with the replays and
   `fuzz.executor-mismatch`; the private interpreter path of `fuzz()`; the
   report printer moves into the library. Gates:
   - byte-identical;
   - a test executor outside the interpreter (a test driver that runs the
     interpreter but exposes only `FuzzTrace` and `FuzzTrialEnd`, so
     `fuzzWith` treats it as external and replays): its report equals the
     built-in fuzzer's on the same seed, except the `fuzz.executor` line
     and the ledger;
   - deliberately wrong test executors, each stopping with
     `fuzz.executor-mismatch`: one that reports `halted` for a failing
     run, one that skips a `compare` event, one that reads a key the run
     does not reach, one that miscounts steps;
   - the strategy ceiling: an in-tree unit test (`unittests/`) that runs
     the strategies on the private path with a null executor (one
     `enter(0)`, status `halted`, no reads, nothing replayed) and prints
     trials/s next to the interpreter's on the same programs as step 3. A
     measurement, not a pass/fail threshold; it needs no public switch to
     turn the replays off, and none is added.

   Done: `FuzzSemantics`, `FuzzExecutor` and `fuzzWith` in
   `include/sea/Interp/FuzzExecutor.h`; the sketch directory is gone, and
   `sea-fuzz-guidance-header-check` compiles the public header instead
   (it also asserts that neither `FuzzExecutor`, `FuzzSemantics` nor
   `FuzzOptions` has a `reference` member). Choices made here:
   - The strategy runner is the fuzzer of before (`Fuzzer` in
     `lib/Interp/Fuzz.cpp`), over one of three trial sources: the
     interpreter (`fuzz()`, `--fuzz-serve`), an executor with the replays
     (`fuzzWith`), an executor without them
     (`fuzz_detail::fuzzUnreplayed`, declared only in the library-private
     `lib/Interp/FuzzRunner.h`, used only by the ceiling test). The
     interpreter executor, `FuzzInterpreter` in
     the same header, is a `FuzzExecutor` that also hands out the full
     `RunResult`; it runs the trials of `fuzz()` and the replays of
     `fuzzWith`.
   - The replay compares, in this order, the keys and values read (in key
     order; a key the interpreter asked for and the executor did not read
     is named, `<key> (i<width>)`, since the replay draws no value for
     it), the end (status, `at`, gate, steps; not the message: the
     report's message of a replayed trial is the replay's), and the trace:
     the edges and the assumes passed in first-hit order, the evaluation
     count of every comparison bucket either side touched, the flip
     distances, the path hash. The first difference ends the run:
     `fuzz.executor-mismatch: trial <n> of executor <name>: <difference>;
     executor: <end>[ (<message>)]; interpreter: <end>[ (<message>)]`,
     each message when not empty. With `--fuzz-out` set, the input is
     written to `mismatch-<trial>.txt` there (the header's status is the
     replay's) and the error ends with `; input: <file>`, or with
     `; input not written: <why>` when writing failed.
   - An `Error` end without `at` from an executor is refused as
     `fuzz.trace-invalid: at: ...` before the guidance reads the trial.
     Only for executors: the interpreter can end with an error before its
     entry block, at no op, and `absorb` keeps accepting that.
   - An executor's `error` trial is a memory check or a limit as the
     replay of the first one at its op says (`isMemorySafetyError` reads
     a `RunResult`); a later trial at that op, not replayed, counts with
     it. The `fuzz.limit` warning and the message of a `fuzz.limit` /
     `fuzz.memory-check` line come from the replay.
   - Refusals of `fuzzWith` have their own tag, `fuzz.executor-refused`,
     for its own (seaimp, deferred memory errors, reach targets) and for
     the executor's `prepare` (`executor <name>: <why>`).
   - The report printer is `printFuzzReport` (declared in `Fuzz.h`, next
     to `FuzzReport`), with `emitFuzzBlockerLine`, which `--fuzz-sites`
     shares; it prints every `fuzz.*` line from the failures to
     `fuzz.cmp`. sea-run keeps what is its own: the replay of the first
     failure as a plain run, the `--fuzz-reachable` lines and the
     `--reach-targets` lines. The `fuzz.executor` line comes right after
     `fuzz.trials`, from `FuzzReport::executor`, which only `fuzzWith`
     sets. Its `executor-counts=` names the fields of section 6:
     `steps,status,paths,gate-counts,blocked,frontier-mean,cmp-counts,blocked-before-assert-false,failure-counts,mcmc`.
   - Gates: byte-identical (`utils/output-diff.py`, the matrix above,
     over the standalone programs of `test/Interp` and `test/VC` and a
     split corpus (the workaround, one file per program, before
     output-diff ran each program of a module separately));
     `test/Interp/fuzz/fuzz-executor.mlir` runs the test
     driver `sea-fuzz-executor-test` (`unittests/FuzzExecutor`): its
     honest executor (the interpreter behind the public interface only)
     gives sea-run's report but for the `fuzz.executor` line, the ledger
     and the times, with the corpus strategy and with the MCMC chain; the
     wrong executors (`halted` for a failing run, a skipped `compare`, a
     skipped `passAssume`, another gate for a blocked run, a read of a
     key the run does not reach, a value site read in another context, a
     value other than the one read, one step too many) each stop with
     `fuzz.executor-mismatch`, and an `error` end without its op with
     `fuzz.trace-invalid`; the replay of the first failing trial at an op
     with no first hit (`@hide`); a seed value that does not fit, reported
     with the lookup's error; the refusals (the executor's `prepare`,
     seaimp, deferred memory errors, reach targets); the ceiling (below).
   - The ceiling, `sea-fuzz-executor-test <file> --ceiling=20000
     --seed=1` on a Release build, trials/s of the null executor and of the
     interpreter (`fuzz()`): 5.3M / 70k (`test/Interp/fuzz/cond.mlir`),
     5.5M / 135k (`fuzz/cmp-wide.mlir`), 5.6M / 132k (`fuzz/blocked.mlir`),
     5.6M / 49k (`loop-context.mlir`), 5.5M / 8.2k (`print/scopes.mlir`),
     4.8M / 1.1k (`vcc/array_eq_ignore_case.mlir`), 5.1M / 9.2k
     (`vcc/array_list_capacity.mlir`). The null executor reads nothing,
     so its corpus entries are empty and no value is drawn or mutated:
     the ceiling is the strategy's fixed cost per trial (the loop, the
     guidance's `absorb` of a one-edge trace, the keep rule), about
     0.2 microseconds, not the cost of making inputs, which grows with
     the keys a trial reads.
   - Throughput of sea-run (`--fuzz=20000 --seed=1`, Release, five runs
     per side interleaved, the base `ebf8e563` built with the same
     configuration): the median `steps/s` of the head over the base was
     0.96 (`cond.mlir`), 0.99 (`cmp-wide.mlir`), 0.99 (`blocked.mlir`),
     0.99 (`loop-context.mlir`), 0.88 (`print/scopes.mlir`), 0.97
     (`array_eq_ignore_case.mlir`), 1.02 (`array_list_capacity.mlir`);
     the output was the same. The instructions executed (`perf stat`) are
     the base's within 0.15% on all seven; the cycles that differ are
     instruction-fetch stalls (`icache.ifetch_stall`: +1.1G of +0.97G
     cycles on `scopes.mlir`, +0.39G of +0.39G on
     `array_eq_ignore_case.mlir`, -0.12G of -0.18G on
     `array_list_capacity.mlir`): the placement of the interpreter's code
     in the binary, which moved by 41 KB. Linking the same objects in
     another order (`FuzzReport.cpp` last) changed the cycles on
     `scopes.mlir` by 8% with the same instructions. A first version of
     this step was 11% slower on small programs by its instructions'
     effect: it move-assigned each trial's `RunResult` (1.8% more
     instructions); the trial's result is now initialized in place.
5. **Dev-package example.** `test/DevPackage/Inputs/fuzz-ext`: a small
   executor for a fragment (constants, integer arithmetic through
   `evalPureOp`, comparisons, `sea.nondet` outside loops, `sea.assume`,
   `sea.assert`, branches, `sea.halt`), refusing everything else in
   `prepare`, built against the installed package, finding a failing
   assert that the replay confirms, and refusing a program with a memory
   site. Gate: `just dev-package-check`.

   Done: `sea-fuzz-ext` (`test/DevPackage/Inputs/fuzz-ext`), run by
   `test/DevPackage/dev-package-fuzz-executor.test` against the build
   tree's package and by `dev-package-install.test` against an install.
   Choices made here:
   - `prepare` compiles the program into a register machine (a slot per
     SSA value, an instruction per op, the map's edge, gate, comparison
     and site ids resolved once; every value gets its slot before any op
     is compiled, since a use can come before its definition in text
     order); `run` executes it and never calls the interpreter. Values are `APInt`; the comparison bucket takes the
     64-bit fast path.
   - The fragment is the planned one plus `sea.select`, `sea.zext`,
     `sea.sext` and `sea.trunc` (through `evalPureOp`, as the
     arithmetic), and CFG cycles with block arguments, as long as no input
     site is in one. Refused, each with its reason: an op outside the
     fragment (`sea.unreachable` and print ops included), a non-integer
     value, `sea.loop`, a memory site, a site with a dynamic context, an
     axiom instance, and any module-level op other than `sea.program`
     (`sea.func` and `sea.lemma` bring calls, lemmas and trigger axioms).
     The `addr0IsNull` and `memhavocNullNoop` settings change no op of the
     fragment, so every `FuzzSemantics` is accepted.
   - The program is fuzzed unchanged; `--program-out=<file>` writes it with
     locations once `prepare` accepts it (a write failure is a refusal of
     `prepare`), and refuses a path inside `--fuzz-out` or a corpus
     directory, symbolic links resolved. The test reproduces the finding with `sea-run <that file>
     --input-file=<the failure file>`.
   - The test checks the finding (the failing assert of `@find`), that the
     trials, steps, statuses, coverage and comparison buckets equal
     sea-run's on the same seed, a use before its definition in text order
     (`@order`), a step-limit run, a run without failures, the refusals
     (`@mem`, a memory site; `@loopsite`, a site in a loop; `@structured`,
     a `sea.loop`, with no program written; `@float`, a float value) and
     the `--program-out` refusal, also through a symbolic link. No `fuzz.executor-mismatch` in any run.
     Checked by hand, not in the test: the example with one step fewer per
     `sea.br` stops at trial 1 with `fuzz.executor-mismatch` (the steps of
     the end).
6. **Documentation.** A section in docs/guide/extending.md and in
   docs/reference/fuzzing.md; this note's status.

   Done: a guide page of its own, docs/guide/fuzz-executors.md (the
   headers, how to write an executor, the step rule, the refusals, the
   replays and the trust boundary, the errors, the `fuzz.executor` line,
   the example), with short sections pointing to it in
   docs/guide/extending.md ("Fuzzing with your own executor") and
   docs/reference/fuzzing.md ("Other executors", and the `fuzz.executor`
   row of the output table). A section of extending.md alone would have
   been most of that page.

## 13. Decisions on the open questions

- **Block numbering.** The order of `sea-stamp-block-ids`, at all three
  places that number blocks today (section 3; step 0).
- **Digest.** None for now (section 3, "Stability"): the replays catch an
  executor run on another program.
- **FuzzGuidance.** A class, declared, used by the strategies; only
  `fuzzWith` is documented and tested as an entry point.
- **Reference runs.** No public mark: `FuzzTrialEnd` has no field that
  makes a trial a reference run, and `fuzzWith` has no switch that turns
  the replays off. Only the library-private path of `fuzz()` runs
  unreplayed interpreter trials (section 8); the null-executor ceiling is
  measured by an in-tree unit test through the internal entry point
  `fuzz_detail::fuzzUnreplayed`, which no installed header declares.
- **Contexts.** No library tracker; the rules are documented (section 5)
  so that an executor can handle sites in loops.
- **Steps.** The interpreter's count, exactly (section 4); no block
  granularity.
- **Checks of ordinary trials.** None beyond the replays of section 6.
- **Batches.** No batch interface (section 9).
- **Serve mode.** Interpreter-only.
