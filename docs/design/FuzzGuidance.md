# Fuzz guidance as a library (design)

Status: design only. Nothing here is implemented. The API is sketched in
`include/sea/Interp/FuzzTrace.h` and `include/sea/Interp/FuzzGuidance.h`
(declarations; a header check, `unittests/FuzzGuidance`, compiles them).
Section 12 has the refactor plan and its gates, and section 13 the open
questions.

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

- a **program map** of stable ids, computed from the program, so that an
  executor compiled from the same program uses the same ids;
- a **trace**, a flat per-trial buffer that the executor writes while it
  runs and the guidance reads after the run;
- **inputs** that the strategy owns and the executor reads;
- an **executor interface**, of which the interpreter is one
  implementation;
- the **guidance**, the code of today moved behind that interface;
- the **strategies** (the corpus loop and the MCMC chain), written against
  the executor interface, with every finding replayed in the interpreter.

### Non-goals

- Defining or checking the fragment that an external executor supports.
  The executor refuses what it does not implement (section 6).
- A plugin mechanism: sea-run does not load executors. An external project
  builds its own driver that links the library, as with external passes.
- API stability. Version 0.x interfaces change without notice; an external
  project pins a commit (docs/guide/extending.md).
- Multi-threaded fuzzing in one process (section 9).
- Reach targets (`--reach-targets`, `sea-vc --reach-corpus`) and serve mode
  (`--fuzz-serve`) with external executors: they stay interpreter-only
  until a use needs them.

## 2. Layers

```text
  FuzzMap  <- computed from the ProgramOp (ids, digest)
     |
  strategy (fuzzWith: corpus loop, MCMC chain, seeded RNG, corpus, files)
     |  FuzzInputs (values, drawn on demand)          ^ FuzzTrialFeedback
     v                                                |
  FuzzExecutor::run --writes--> FuzzTrace --read--> FuzzGuidance::absorb
     |                                                (coverage totals,
     | findings, kept trials                           keep rule, cost)
     v
  interpreter replay (the reference; a mismatch is an executor error)
```

An external project uses one of three entry points:

1. `fuzzWith(program, executor, seeds, options)`: implement `FuzzExecutor`
   and use our strategies unchanged. This is the expected case.
2. `FuzzGuidance` with its own strategy and input generation: it fills a
   `FuzzTrace` and calls `absorb` per trial. It then owns its inputs and
   their replay.
3. `FuzzMap` alone, for its own guidance with our ids.

## 3. The program map

`FuzzMap::of(program)` lists the ids of one program. An id is a position
in a list built in a fixed order from the IR; nothing is stamped on the
program.

| List | Order (the id) | Today |
|---|---|---|
| blocks | the order of `sea-stamp-block-ids` (a block, then the blocks of the `sea.loop` that ends it, recursively, then the next block of its region) | position in the program body |
| edges | id 0 is the entry (-1, 0); then per block in id order the transfers of its terminator in successor order, each (from, to) pair once | (from, to) pairs, no ids |
| gates | `blockingOpsOf`: `sea.assume` and `sea.unreachable` in walk order | same |
| comparisons | `sea.icmp` and `sea.addr.cmp` in walk order | same (`FuzzReport::cmps`) |
| input sites | `inputSitesOf`; keyed by the site number on the op | same |

Each entry carries what an executor and the guidance need: a block its
enclosing `sea.loop`; a gate whether it is an assume, an axiom instance
(a false one ends the run as `lemma-violated`), the assume before
`assert false` (`isAssumeBeforeAssertFalse`), its comparison and negation
(`conditionCmp`); a comparison its predicate, operand width and role
(assume, branch, value); a site its kind, width, callee, the static
context of an unrolled copy, and whether its context is dynamic (in a CFG
cycle or a `sea.loop` region).

The edges that a run can take are: `sea.br` and `sea.cond_br` to their
successors, `sea.loop` to its head, `sea.loop.next` to its loop's head,
`sea.loop.exit` to the exit block it names. A terminator that transfers
control in another way, or a region of blocks that is neither the program
body nor a `sea.loop` region, makes `FuzzMap::of` fail
(`fuzz.map-transfer`); the map does not leave a transfer without a name.
Blocks of `sea.box.all` bodies and other summary regions are not CFG
blocks and are not in the list. Their comparisons are in the comparison
list, as today, and a trial never evaluates them.

### Block numbering, and a bug it fixes

Today a block's id is `blockId[&b]` over `program.getBody()` only. The
blocks of `sea.loop` regions are not in that map, so `blockId.lookup`
gives them id 0. On `test/Interp/sea-loop.mlir`, program `@iter`:

```console
$ sea-run --program=iter test/Interp/sea-loop.mlir --fuzz=50 --fuzz-coverage-out=cov.txt
fuzz.coverage: blocks=5 blocks-total=2 edges=6 ...
$ grep -c 'block: 0' cov.txt
4
```

Five blocks are counted against a total of two, and the coverage file
lists `block: 0` four times and `edge: 0 0` four times. The same lookup
feeds the path hash and the `new.blocks` / `new.edges` of `--fuzz-serve`
(`lib/Interp/Fuzz.cpp`, the `onBlock` hook and `FuzzServerImpl::run`).
The map numbers every CFG block in the order of `sea-stamp-block-ids`.
That is the one block numbering rule sea-mlir already has, and it is the
block order of the program after `sea-inline-loops`, so a `sea.loop`
program and its inlined CFG form get the same block ids. For a program
without `sea.loop`, the ids do not change. The fix is the first step of
the refactor (section 12), on its own, because it changes output.

### Stability and the digest

An id is a position. A program change that adds, removes or reorders
blocks, gates, comparisons or terminator successors renumbers the entries
after it. A change inside ops (constants, other arithmetic, locations)
keeps every id. The map is a function of the program text, so it is equal
whenever the program is: both sides have to read the same text, after the
same passes. sea-run transforms nothing before fuzzing except `--link` (side files of
`sea.func` ops) and `--print-refs` (print ops only), so for sea-run "the
same program" is the same file linked with the same side files.

`FuzzMap::text()` is a canonical text of the map (one line per entry, in
id order: kinds, predicates, widths, site numbers, successor ids;
locations left out), and `FuzzMap::digest` is its FNV-1a 64-bit hash with
the map version (`FuzzMap::kVersion`) in it. An executor built ahead of
time records the digest of the map that it was built for, and its
`prepare` refuses another one (`fuzz.map-mismatch`). An executor that
compiles in `prepare` from the `ProgramOp` it is given needs no check.
sea-run will print the digest in `--fuzz-sites` (`fuzz.map:` line) and in
the coverage file, so that files of different executors can be checked
against each other.

The digest covers the ids, not the semantics: two programs that differ in
a constant have one digest. An executor's artifact for one program run on
a variant of it is caught by the replays (section 6), not by the digest.
Open question Q2 asks whether the digest should also cover the whole
program.

Rejected: ids stamped as attributes (as `sea.block_ids`). They would
survive some passes, but every producer and pass would have to keep them,
and the existing coverage files, `--fuzz-sites` and `--fuzz-serve` ids are
positions already.

## 4. The trace

### Events

The agreed sketch had events `block(from, to)`, `assume(gate, passed)`,
`cmp(id, pred, a, b)` and `end(status)`. The design keeps their content
and changes their form:

- `enter(edge, to)`: one call per block entry, with the edge id (from the
  map) and the target block id. The executor knows both statically at
  every branch. The trace keeps the path hash and the edges taken.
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
  it stopped at if known, the gate for `AssumeBlocked`, the steps, a
  message for `Error`.

Input reads are not events. They go through `FuzzInputs` (section 5),
which the strategy owns, so the strategy sees every read directly.

### Order and meaning

- The first event of a trial is `enter(0, 0)`, the entry edge, before the
  first op of the entry block. Each later block entry calls `enter` before
  the block's first op, including entries by `sea.loop`, `sea.loop.next`
  and `sea.loop.exit`.
- `passAssume` comes after the condition of a `sea.assume` evaluates to 1,
  for every assume, axiom instances included (a false axiom instance ends
  the run as `LemmaViolated`).
- `compare` comes once per evaluation of a `sea.icmp` or `sea.addr.cmp`
  in a CFG block of the program (body or `sea.loop` region), before the
  result is defined, and only if comparison coverage is on. Comparisons
  in `sea.func` bodies run by `sea.call`, and in `sea.box.all` bodies, are
  not reported, as today (`onCmp` fires in the interpreter's block loop
  only). `distance` follows `compare` for comparisons with role assume.
- A step limit is checked before an op, so an op that the limit stopped
  produces no event.
- Contexts (iterations of CFG loops and `sea.loop`) are not in the trace:
  a block entered in several iterations is one block, an edge one edge.
  They matter for input keys only (section 5).

The order of the events matters for two outputs only: the path hash (the
sequence of blocks entered) and the order of first hits, which serve mode
reports (`new.blocks`, `new.edges`, `new.assumes` are in the order first
reached). The buffer keeps both (below). Everything else the guidance
computes is a set or a count.

### Status values

`RunStatus`: `Halted`, `AssertFailed`, `AssumeBlocked` (with the gate),
`StepLimit` and `Error` from any executor. `MemoryError` comes only from
an executor that implements `deferMemoryErrors`, and `LemmaViolated` only
from one that implements axiom instances; an executor without them
refuses the programs or options that need them in `prepare`.

### Layout

`FuzzTrace` is a set of arrays sized once from the map (`allocate`):

- per edge a seen byte, plus an order array of the edges first taken in
  this trial and its count;
- per gate the same, for assumes passed;
- per comparison `kCmpBuckets` counters of evaluations, plus an order
  array of the slots first touched;
- per comparison the last flip distance and a set byte, plus an order
  array;
- the path hash (`fuzzPathStep`, today's hash, inline).

Each recorder is a test and one to three stores. The arrays never
reallocate after `allocate`, so a compiled executor can embed their
addresses. `reset` clears only what the order arrays list, and `absorb`
reads only those entries, so the cost per trial is the number of distinct
entries touched, not the size of the program. A block's first entry is
the first hit of one of its incoming edges, so the order of new blocks is
derived from the edge order and the blocks need no array of their own.

## 5. Inputs and randomness

`FuzzInputs` holds one trial's input values: the strategy's preset (a
corpus entry with mutations, or a seed's text) and a callback that makes
a fresh value for a key without one. The executor calls `value(site, ctx,
width)`, `cell(site, ctx, object, addr, cellWidth)` and `fnValue(fn,
args, width)` when the run reads an input; a key has one value per trial
(asking again returns it). This is today's `FuzzSource`, moved, without
the `NondetSource` base. The interpreter's executor wraps it in a
`NondetSource`.

The strategy owns the one random stream (`std::mt19937_64`, seeded by
`FuzzOptions::seed`). Fresh values are drawn when the run first reads the
key, because a value can depend on values read earlier (range bounds
over other sites, `rangeValue`), and because a site in a loop has one key
per context, so the keys are not known before the run. Therefore the
order of first reads is part of the random stream. An executor:

- reads each input when the run reaches it, in execution order, and only
  the inputs the run reaches (no speculative or hoisted reads);
- has no randomness of its own; a key without a value is the strategy's
  to fill, never the executor's;
- is deterministic: the same answers from `FuzzInputs` give the same
  trace and end.

An executor that reads in another order still gives valid trials (the
values read are recorded and replay), but a seeded run then differs from
the interpreter's.

`used()` is the trial's input in the `--input` syntax, so every trial of
every executor replays with `sea-run --input-file`. The entries are in
today's key order (`Key`: site, context text, cell, function). That
order is part of the random stream too (a mutation picks the k-th entry),
so the refactor keeps it.

**Contexts.** The context of a site in a loop is the iteration indices of
its enclosing loops (docs/design/Unroll.md). The interpreter tracks it by
the WTO of the program and by `sea.loop` entries (`stepCtx`,
`enterLoop`, `nextIteration`, `exitLoop` in `lib/Interp/Interpreter.cpp`).
An unrolled copy carries its context on the op (`FuzzMap::Site::staticCtx`).
An executor that does not track dynamic contexts refuses programs with a
site whose `dynamicCtx` is set. Exposing the interpreter's context tracker
is open question Q4.

**Memory cells.** A cell of an abstract memory is keyed by the object's
name as the interpreter names it (`stack.3`, `heap.4`). An executor that
reads nondet memory has to name objects the same way. A first executor
will likely refuse memory input sites (`FuzzMap::Site`, `memory`).

**Function rows.** `fnValue` gives the row of a `sea.uf` function or of a
bounded math op (`fn.<name>@<args>`), one per function and argument
tuple in a trial. For a bounded math op the executor moves the value into
the op's bound (`checkFpBound`, `fpMathDrawWithin`, as `FuzzSource::ufValue`
does today) and stores the result back with `replaceFnValue`, so the
recorded row is the value the run used.

## 6. The executor contract

An executor implements `FuzzExecutor`:

- `prepare(program, map, semantics)`: readies it for one program and
  fails, with a message, on anything it does not implement: an op outside
  its fragment, dynamic contexts, memory sites, a `FuzzSemantics` setting
  (`deferMemoryErrors`, `addr0IsNull = false`, `memhavocNullNoop = false`),
  or a map digest other than the one it was built for. sea-mlir does not
  define the fragment and does not check it.
- `run(inputs, trace)`: one trial.

On every program `prepare` accepts, a run must compute what `sea-run`
computes on the same inputs: sea semantics, every op total, bit-vector
results (`evalPureOp` in `include/sea/Dialect/Sea/Semantics.h` is the
definition; an executor can call it for ops it does not compile). It must
read its inputs and record its events as sections 4 and 5 say. Steps: the
interpreter counts every executed op except prints and covers, and each
op of a called macro body; an executor that counts the same way makes
`maxSteps` mean the same. Open question Q5 is about a coarser count.

The interpreter is the reference. `fuzzWith` reruns in the interpreter,
on the inputs the executor read:

- every failing trial (`assert-failed`, `memory-error`,
  `lemma-violated`). The report's failure (its op, message, location and
  the assumptions it used) comes from that run;
- the first trial of each error group (status `error`, by stop op), whose
  report line also comes from the run;
- every trial that joins the corpus, compared trace for trace: the end
  status and gate, the edges and their first-hit order, the assumes
  passed, the comparison counts and flip distances, the path hash. Kept
  trials are few (each brings new coverage), so this costs little, and it
  checks every claim of new coverage the corpus rests on.

A replay that disagrees is the executor's bug, not a finding: the fuzzer
stops with error `fuzz.executor-mismatch`, names the trial, both answers
and the first difference, and writes the input to `--fuzz-out` so that
`sea-run --input-file` reproduces the reference run. A broken premise is
the answer; the fuzzer does not go on past it. Trials that neither fail,
err nor join the corpus are not checked (open question Q6 proposes a
sampled check).

`StepLimit` trials are not replayed: they are not findings, and in a
looping program every trial can end there.

The same principle as for external passes (docs/guide/extending.md,
"The text boundary") holds: what the report calls a finding is a run of
the interpreter. The executor only decides which inputs are tried.

The assumption ledger (`assume.*` lines, `FuzzReport::assumptions`) of a
run with an external executor counts the replayed runs only, and the
report says so (`fuzz.executor: name=<n> replays=<n> ledger=replays`).
The steps of such a run are the executor's unit.

## 7. The guidance

`FuzzGuidance(map, {cmpCoverage, keep})` keeps the totals across trials:
the blocks, edges and assumes reached, the path hashes (capped at
`kFuzzPathCap`), the per-gate passes, blocks and least distances, the
per-comparison bucket counts, the deepest frontier and the frontier of the
corpus. `absorb(trace, end)` returns `FuzzTrialFeedback`:

- the new blocks, edges and assumes, in first-hit order;
- the number of new comparison buckets, whether the path is new;
- the frontier (distinct assumes passed);
- the blocking gate and its branch distance (the flip distance recorded
  for the gate's comparison in this trial, if any);
- the keep reasons (`kKeepBlocks`, `kKeepCmp`, `kKeepFrontier`) of those
  asked for.

`kept(feedback)` records a kept trial for the frontier rule. `mcmcCost`
is today's `chainCost`: `kMcmcLevelWeight * (deepest - frontier)` plus
the bit length of the distance (`kMcmcUnknownDistance` for a gate without
one, 0 for an unblocked trial). `fillReport` writes the coverage fields of
`FuzzReport`.

The functions are today's: `cmpBucket`, `bucketOutcome`, `inversePred`,
`branchDistance`, `conditionCmp`, `predOf`, the keep rule of
`Fuzzer::trial`, `chainCost`. They move; they do not change.

## 8. The strategies

`fuzzWith(program, executor, seeds, options)` is today's `Fuzzer::run`
over an executor: the seeds, then per trial the corpus strategy
(`nextEntry`: a corpus entry or the empty one with 1, 2, 4 or 8
mutations) or an MCMC step (`mcmcStep`), the range draws, the dictionary,
corpus sync, `--fuzz-out` files and progress. `fuzz(program, seeds,
options)` becomes `fuzzWith` with `InterpreterExecutor`, so sea-run's
output is unchanged (the gates of section 12).

`fuzzWith` refuses, before any trial, `reachTargets` with an executor
other than the interpreter and anything the executor's `prepare` refuses.

The report printer (the `fuzz.*` lines, now in `tools/sea-run/sea-run.cpp`)
moves into the library, so an external driver prints the same report and
the equivalence gate can compare text.

### How FuzzOptions map

| Option | Goes to |
|---|---|
| `trials`, `seconds`, `seed`, `keepGoing`, `progressSeconds`, `onProgress` | strategy |
| `dictionary`, `dictShare`, `ranges`, `rangeShare` | strategy (fresh values and mutations in `FuzzInputs`) |
| `strategy`, `mcmcBeta`, `mcmcRestart`, `mcmcShare` | strategy (cost from the guidance) |
| `outDir`, `coverageOut`, `corpusMax`, `syncDirs`, `syncSeconds` | strategy |
| `cmpCoverage`, `keep` | guidance (and `FuzzTrace::allocate`: no comparison events when off) |
| `maxSteps`, `deferMemoryErrors`, `addr0IsNull`, `memhavocNullNoop` | `FuzzSemantics`, given to `prepare`; an executor refuses what it does not implement |
| `reachTargets` | the interpreter's executor only (uses `RunOptions::onOp`) |

## 9. Threading and determinism

The library is single-threaded, as `sea-run --fuzz` is: one strategy, one
guidance, one executor, one trace per process. Parallel fuzzing is several
processes with corpus sync (`--fuzz-sync`, `utils/fuzz-par.py`), which
works across executors since the files are the `--input` syntax.

The strategy owns all randomness; the guidance draws none; the executor
has none. With a deterministic executor that reads in execution order, the
same program, seed, corpus and options give the same trials and output
(docs/reference/fuzzing.md, "Reproducibility"), and with the interpreter's
executor the same output as today.

## 10. Performance

Per event, today: a `std::function` call per block entry, assume and
comparison, a `DenseMap` lookup of the block id, a `DenseSet` insert of
a `Block *` and an edge pair, and for a comparison two `APInt` copies.

The design: the executor writes the buffer with inline recorders
(`FuzzTrace::enter` and the others): a test of a byte and at most a few
stores, no call into the library and no allocation. The guidance reads the
buffer once after the run, at a cost proportional to what the trial
touched. For a compiled executor this means the instrumentation is
inlined machine code, which the compiler can also keep in registers or
batch; the only calls into the library during a run are input reads,
which are needed because fresh values depend on the reads before them.
The bucket and flip-distance functions get an inline 64-bit fast path
(`fuzzCmpBucket64`, `fuzzFlipDistance64`).

Rejected:

- a virtual `TraceSink` with one call per event: an indirect call per
  block and comparison costs more than the compiled block it observes, and
  it would carry `APInt` operands across the library boundary;
- a stream of event records read after the run: memory grows with the
  steps (up to `maxSteps`, a million by default), and the guidance would
  read every event instead of every distinct entry.

The interpreter can use the same recorders: the refactor sets a
`FuzzTrace *` in `RunOptions` next to the hooks, and the interpreter
records directly, with ids precomputed per block and op. Whether that is
faster than the hooks is measured in step 3 of the plan, not assumed.

## 11. What stays private

The input representation (`Key`, `Entry` and its strings), the fresh
value and mutation code (`freshValue`, `mutate`, `rangeValue`,
`dictValue`), the dictionary, the acceptance thresholds (`acceptAt`), file
writing and corpus sync, `FuzzServerImpl`. Public are the map, the trace,
the inputs (as an interface for the executor; only the strategy creates
them), the executor interface, the guidance, `fuzzWith`, the
interpreter's executor and the report printer.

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

0. **Block ids of `sea.loop` programs.** Number every CFG block in the
   order of `sea-stamp-block-ids` (share `cfgBlocks`). Gate: a new lit test
   on a `sea.loop` program (blocks hit at most `blocks-total`, distinct
   `block:` ids), failing on the base; byte-identical on every program
   without `sea.loop`; the differences on `sea.loop` programs listed.
1. **FuzzMap.** Implement the map, digest and text; `Fuzzer` and
   `FuzzServerImpl` take their ids from it. `fuzz.map:` in `--fuzz-sites`
   and the coverage file come in a second commit (an output change of its
   own). Gate: byte-identical (before the second commit); a unit test of
   the map on programs with loops, `sea.loop`, unrolled copies and
   `sea.cond_br` to one block twice; a test that `FuzzMap::of` refuses an
   unknown transfer.
2. **FuzzInputs.** `FuzzSource` becomes `FuzzInputs` plus a `NondetSource`
   wrapper; key order unchanged. Gate: byte-identical.
3. **FuzzTrace and FuzzGuidance.** The hooks write a `FuzzTrace`;
   `Fuzzer::trial` calls `absorb`; the guidance functions move. Gate:
   byte-identical; throughput: `steps/s` of `sea-run --fuzz=20000 --seed=1`
   on five programs of `test/Interp` and two of the bench corpus, three
   runs each on a Release build, base and head; a slowdown is explained or
   fixed before merge.
4. **FuzzExecutor and fuzzWith.** `InterpreterExecutor`; `fuzz` calls
   `fuzzWith`; replays and `fuzz.executor-mismatch`; the report printer
   moves into the library. Gates: byte-identical; a new test with an
   executor outside the interpreter (a test driver that runs the
   interpreter but exposes only `FuzzTrace` and `FuzzTrialEnd`, so
   `fuzzWith` treats it as external and replays): its report equals the
   built-in fuzzer's on the same seed, except the `fuzz.executor` line and
   the ledger; a test with a deliberately wrong executor (reports
   `halted` for a failing run) that stops with `fuzz.executor-mismatch`.
5. **Dev-package example.** `test/DevPackage/Inputs/fuzz-ext`: a small
   executor for a fragment (constants, integer arithmetic through
   `evalPureOp`, comparisons, `sea.nondet` outside loops, `sea.assume`,
   `sea.assert`, branches, `sea.halt`), refusing everything else in
   `prepare`, built against the installed package, finding a failing
   assert that the replay confirms, and refusing a program with a memory
   site. Gate: `just dev-package-check`.
6. **Documentation.** A section in docs/guide/extending.md and in
   docs/reference/fuzzing.md; this note's status.

## 13. Open questions

- **Q1. Block numbering.** The map uses the order of `sea-stamp-block-ids`
  (step 0). The alternative is to keep body blocks first and number
  `sea.loop` blocks after them: that keeps the body ids of `sea.loop`
  programs, which are wrong today anyway, and gives up the match with the
  inlined form. Proposal: the stamp order.
- **Q2. What the digest covers.** Ids only (proposed), or also the
  semantics of the program (a hash of the printed program without
  locations), so that an executor's artifact is refused for a program
  that differs in a constant. The replays catch such an artifact only
  when it produces a finding or a kept trial.
- **Q3. Is FuzzGuidance public in the first version?** `fuzzWith` covers
  an external executor without it. Exposing it costs nothing extra, since
  the strategies are written against it, and an external mutation engine
  needs it. Proposal: public.
- **Q4. Dynamic contexts.** Expose the interpreter's context tracker
  (`stepCtx` over the WTO, the `sea.loop` rules) as a small class that an
  executor steps per edge, or let executors refuse sites in loops until
  one needs them. Proposal: refuse until a use (minimal mechanisms).
- **Q5. Step counting.** A compiled executor counts steps cheaply per
  block (the number of counted ops of a block is static), but then stops
  at the limit at block granularity, not at the op. Either the contract
  requires the interpreter's count exactly, or it allows block
  granularity, and the replay of a finding that hits the limit in the
  interpreter reports `fuzz.replay-limit` instead of a mismatch.
  Proposal: allow block granularity with that report.
- **Q6. Checks of ordinary trials.** Kept and failing trials are replayed
  (section 6). Add an option to replay a share of the other trials
  (`--fuzz-check-share`, off by default)? Proposal: only when an executor
  bug that the kept trials missed shows that it is needed.
- **Q7. Batches.** An executor that runs several trials at once (SIMD, a
  GPU) would need a batch interface, and the strategy would choose a batch
  before it sees any of its feedback, which changes the trials of a
  seeded run. Proposal: not in the first version.
- **Q8. Serve mode.** `--fuzz-serve` could take an executor too, which
  would let an external driver serve faster runs to Python strategies.
  Proposal: not until a use.
