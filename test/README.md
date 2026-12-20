# sea-mlir tests: rules

Tests exist to catch wrong meaning, not to freeze the code. A large suite
that pins incidental details (output layout, SSA names, op order, step
counts, message wording) blocks refactoring. So tests come in two kinds,
with different rules.

## Oracles (protected)

An oracle checks meaning against an independent reference. Today:

- `Interp/semantics-z3.test` + `utils/check-semantics.py`: op semantics vs
  z3, for the interpreter (sea-run), for Expr solved with z3 and with
  Yices (sea-expr-eval; also Bitwuzla in `semantics-bitwuzla.test`, and
  the arena backend, `--solver=arena`, in `semantics-arena.test`), for sea-run after sea-expand-intrinsics
  (intrinsics are checked against their LangRef definitions in SMT-LIB),
  and for the op folders (`--fold`: sea-opt --sccp must fold every case
  to a sea.const of the reference value; also, under sea-opt
  --canonicalize, add / sub / mul / shl / abs with nsw / nuw and constant
  operands fold iff z3 says the promise holds of them, to the wrapped
  value, and identities with a nondet operand x fold to the constant or
  to x that z3 proves for every x, a flagged one only if z3 proves its
  promise for every x; constant addresses from segments, addr.add and
  ptr.index fold in addr.cmp, not when the ptr.index promise breaks; a
  load of a `sea.mem.const` folds to the z3 value of its array reads, or
  stays where the folder must not fold); and the reads of `sea.box.set`
  results at index widths 1..8, every stride, counts around the clamp,
  against z3's value of its definition, for sea-run, for sea-run after
  sea-expand-box-set and for sea-vc --mem=lambda (docs/design/BoxSet.md);
  the sea.fp ops (add / sub / mul / fma under five rounding modes, cmp,
  class; f32, f16, bf16; docs/design/FloatingPoint.md, 9) against z3's FP
  theory with canonical NaN results, an arithmetic NaN result never
  folding, and the f32 cases under to_nearest_even also against host f32
  arithmetic; the conversions (convert, from_si / from_ui, to_si / to_ui
  with and without saturating; values around every integer bound, format
  overflow and tie) against z3, to_si / to_ui against the design's
  saturation formula, a convert with a NaN result and a saturating
  conversion without `saturating` never folding, and the f32 / f16 cases
  the host computes exactly against the host; f64 cases (a sample, also
  against the host's double), div, the IEEE 754-2019 max / min against
  their definition (not z3's fp.max), and exp against Python's decimal
  module (docs/design/FloatingPoint.md, "As implemented (numerics)").
  The semantics tests run `--fp-sample 16` (`semantics-bitwuzla.test`:
  32): of each op and type of sea.fp, every 16th case; besides, all of
  sea.fp.exp, the cases with only special float operands (zeros,
  infinities, NaNs) under to_nearest_even, add / sub / mul / div of two
  zeros, fma (x, 1, -x) and from_si / from_ui of an i1 or i2 under every
  mode (integer operands do not count otherwise). The FP share stays
  at a few seconds (about 70,000 of 109,000 default cases are FP).
  Bitwuzla solves every sampled line there (no stride); every op,
  float format and rounding mode keeps lines. The default of the option keeps every case;
  `just fp-exhaustive` runs the semantics checks with it
  (docs/agents/gates.md, "Floating point").
- `Transforms/bool-normal-forms-exhaustive.test` +
  `utils/check-bool-normal-forms.py`: the i1 normal forms
  (docs/design/FactFolds.md, K8) that are not folds to a constant or the
  operand, every case: icmp of an i1, its zext or its sext with the edge
  constants of widths 1, 2, 3, 8 on either side and its negation, and
  `xor (icmp P a, b), true` for every predicate at widths 1-3; sea-run on
  the program and on its sea-normalize-bool and canonicalize results
  agree on every print for every input, and the rewrites happened.
- `Expr/ptr-defs-check.test` + `unittests/PtrErase`: the meaning of the
  pointer operators under the rewrite log's layer ptr-erasure
  (`PTR_DEFS` in utils/arena-check.py) vs the solver boundary's erasures:
  SeaMRewriter::expandPtrIndex (`Rules::flat`, the boundary of a sea-vc
  --rewrite-log run) and PtrIndexExpander's default arithmetic (the
  boundary without a rewriter). Generated pointer terms of every operator
  at widths 1, 8, 16, 32 and 64 (strides, constants and K negative, 0, 1,
  around 2^w and above 2^64; overlap widths up to and above 2^w; nested
  operators), written by the rewrite log's writer; the integer arguments
  read back as written and z3 proves each term's PTR_DEFS erasure equal to
  both boundary erasures.
- `VC/fuzz.test` + `utils/fuzz-vc.py`: VC vs interpreter on random programs
  in BMC form (scalars, and memory: in-place stores and loads with aliasing
  3-bit addresses, address ops, versions merged at joins): z3 and Yices
  agree (`VC/fuzz-bitwuzla.test`: Bitwuzla too); every sat replays to assert-failed with every value equal to the
  model's; every unsat survives random interpreter runs; the program and
  its VC lowering (sea-vc-lower) agree value by value on the same inputs
  (the lowered run gets the values the original run read; values are
  matched by location; a scalar struct.extract, which the lowering
  erases, is observed through an `x | x` op the generator puts after it;
  sccp's folded constants lose their location and cse / canonicalize
  erase ops, so the values are compared on the lowering without them,
  `sea-vc-lower{fold=false opt=false}`, and the located ones also on the
  full lowering);
  sea-wrap-flags{mode=assert} fails exactly when a promise is broken.

- `Transforms/fuzz-place.test` + `utils/fuzz-place.py`: static placement
  vs the abstract interpreter on random abstract programs (objects,
  in-bounds pointer arithmetic, memory ops, pointers through joins): on the
  same random inputs both runs reach the same status and compute the same
  values op by op (addresses excluded); sea-vc --lower confirms every sat by
  replay; every unsat survives the abstract runs.
- `Transforms/widen-memory-diff.test` + `utils/check-widen.py`:
  sea-widen-memory (byte memory -> aligned words, at most k bytes, the
  size chosen per memory) vs byte memory, on the generated opsem programs
  and `Transforms/Inputs/widen-sizes` (several word sizes in one program):
  a byte run's nondet values and memory bytes are replayed (bytes combined
  into words of each memory's size, read from the widened program's types)
  into the widened program, which must reach the same status and trace
  with no other input; at least one program must widen (k = 2, 4, 8).

- `Transforms/int-ranges.test` + `unittests/IntRanges`: the integer ranges
  of the sea value ops (InferIntRangeInterface, upstream transfer functions
  adapted to sea's total semantics) and the facts of sea-range-fold (the
  bound of `icmp pred x, c`, its step back through sext / zext, the
  tightening of a range) vs evalPureOp at small widths (intersections of
  unsigned and signed intervals sampled at width 3): every value of every
  operand-range tuple lands in the inferred range.

- `Transforms/inline-loops-random.test` + `unittests/InlineLoops`:
  `sea.loop` in the interpreter (contexts c·[n], state, exits) vs its CFG
  form (sea-inline-loops, contexts by the WTO edge rule) and that form
  unrolled (sea-lcssa + sea-unroll), on random structured programs (a CFG
  loop around a sea.loop exiting into its head, nested loops, several
  exits, a break across two levels, memory state, memory and scalar
  inputs, a version passed on one branch edge only, nondet / memhavoc
  sites, asserts and assumes that fire in some iteration): on the same
  (site, context) inputs the same status, prints and reads
  (docs/design/PureLoops.md). Three more runs of the same checks:
  `--level=abstract` (memories of `!sea.ptr`, a malloc or alloca object
  made before the loops and passed in as an `ins`, in-bounds
  `sea.ptr.index` accesses; each printed value is also tested by a
  `sea.assert` against a constant), `--level=abstract --outer=loop` (the
  CFG loop is a `sea.loop` too: no CFG cycle, contexts `[k, i, ...]`), and
  `--outer=none`. `--float=f32|f64` (a few seeds per run, picked so that
  `--coverage`, the coverage checks under `--seeds`, holds; the sweep is
  a gate, docs/agents/gates.md, "Floating point"): every sea.loop also
  carries a float accumulator and a float `ins`, updated by sea.fp ops
  (add, sub, mul, div, fma, maximum / minimum and their `num` forms)
  under random rounding modes, from float nondets that include NaNs with
  payloads, infinities and subnormals, and flowing into the integer
  accumulator (saturating to_si / to_ui), asserts and assumes, prints
  (bits) and every exit; the integer draws are those of the default run,
  whose programs this option leaves unchanged. `--dump <dir>` writes the corpus (program, per-input
  `--input-file` and expected status/reads) for an external checker; in
  abstract mode the dumped program has no `sea.print` (prints read nothing
  and change no status), and the test replays it on the written inputs
  (`Transforms/inline-loops-dump.test`).

- `Transforms/inline-calls-random.test` + `unittests/InlineCalls`:
  `sea.call` in the interpreter (the macro's body on the operand values)
  vs sea-inline-calls (copies of the bodies), on random modules (macros
  over i8 with every binary op, icmp + select and calls of earlier macros;
  calls in a program block, in a CFG loop, in a `sea.box.all` body and in a `sea.box.set` body (a one-result macro; a load after it);
  assumes on a macro's i1, an assert on a result): on the same inputs the
  same status, prints and reads (docs/design/PureFunctions.md).

- `Transforms/inline-procs-random.test` + `unittests/InlineProcs`: the
  elaboration of procedures (sea-inline-procs, then sea-lower-seaimp: what
  sea-run runs) vs the generator's own inlining by the rules of
  docs/design/Procedures.md, section 3, on random modules (leaf procedures
  over i8 with several returns, no return, a CFG loop, nondets, asserts,
  assumes and a variable set at the entry, on one branch or never; calls
  in a program block and in a CFG loop's head and body): on the same
  inputs the same status, prints and reads (site, context, value), so the
  copies' fresh sites follow the numbering rule.

- `Transforms/summarize-loops-random.test` + `unittests/SummarizeLoops`:
  the simulation half of the loop summary theorem
  (docs/design/PureLoops.md, "Formal semantics and summaries") on sampled
  runs: for a run of a random top-level `sea.loop` that ends in or leaves
  iteration n, sea-summarize-loops of the program, run on the inputs of
  D6 (body sites at `[*]` as at `[n]`, the fresh state, a memory
  included, as the state at iteration n, the fresh exit values as the
  run's, an unconstrained one changed and expected in the prints), ends
  with the same status at the same op and the same prints after the loop;
  and the loop write rules footprint and distinct (instrument-only,
  docs/design/LoopWriteRules.md, sections 4.1 and 4.3): on random loops
  whose straight-line body stores and memsets at `stride * i + c` and a
  random declared footprint, the instrumented program runs as the
  original unless an update breaks a rule, and then fails that rule's
  assert at the first such update, computed from the updates' offsets
  and lengths. `--float=f32|f64` (the first 40 seeds of each in
  check-sea; the sweep is a gate, docs/agents/gates.md, "Floating
  point"): the state also carries a float accumulator, updated by a
  random sea.fp op from float nondets (NaNs, infinities, subnormals) or
  the integer nondet converted, asserted or assumed on, flowing into the
  integer accumulator, passed to both exits and printed after the loop;
  its fresh values are float nondets at `[*]`, a changed fresh float exit
  value expected in the prints; the rules' loops carry one too, which the
  footprint declarations take. The default runs are unchanged (the float draws come from a generator
  of their own); a float mode's sites shift later site numbers, so its
  programs are not the default ones with floats added.

- `Transforms/loop-effect-random.test` + `unittests/LoopEffect`: Lemma E
  of the loop write rule effect (docs/design/LoopWriteRules.md, section
  4.2) on sampled runs: on random loops whose straight-line body writes
  one tile per iteration, one block at a time in a random order (memsets
  of a constant or an input length, integer stores of i8 to i64),
  and rule functions (lo, len, value, count; some mutated), for each run
  of the original on which the instrumented program (effect,
  instrument-only) halts, the summarized program on the inputs of D6
  halts with the original's prints of every byte of the object after the
  loop: the effect's sea.box.set is the loop's exit memory. On loops
  without mutation every obligation holds; each obligation (within,
  value, tile, count) fails on some run (a wrong value in iteration 1
  only, which a value assert of the wrong tile lets through; a write one
  byte short of its block). Masked programs (effect-mask, section 4.2,
  "Masked tiles"): blocks of each tile left as gaps, the loop's initial
  memory set to the gap function, so the gap assert holds; the box.set
  (mask ? value : gap) is compared with the exit memory the same way.
  The mask assert fails on a written gap block, and a gap byte of the
  initial memory flipped in the first tile fails sea.loop.gap in the
  summarized program on every run of one or more iterations; gap
  failures on an initial memory consistent with gap must stay 0.

- `Transforms/loop-pair-random.test` + `unittests/LoopPair`: the loop
  write rule pair of one loop (docs/design/LoopWriteRules.md, section 4.3)
  on sampled runs: on random loops whose straight-line body writes
  constant-length memsets per iteration in a random order (some mutated:
  overlapping tiles, a write out of its tile, the same bytes in every
  iteration, a rank that does not grow), the pair program, run with A and
  B at the head states of two iterations of a run, fails
  sea.pair.disjoint exactly when those iterations write a common byte
  (rank of A below rank of B; otherwise it blocks, as it does for a B
  state outside the invariant i <= n); the instrumented
  program fails sea.loop.rank or the write-once claim sea.loop.once
  exactly when the run breaks them; and, with a growing rank and no byte
  written twice by one iteration, the write-once claim fails exactly when
  the pair program fails for some pair of the run (Theorem P on the run).

- `Transforms/loop-pair2-random.test` + `unittests/LoopPair2`: the loop
  write rule pair of two loops, `pair=<h1>+<h2>` (Theorem P2), on sampled
  runs of random programs with two loops over one byte memory (the first
  writing after its head's test or in its head, so that its exiting
  iteration writes too): the pair program, run with A at a head state of
  the first loop (the exiting one included) and B at one of the second,
  fails sea.pair.disjoint exactly when those iterations write a common
  byte (it blocks for a state outside an invariant); the write-once claim
  over both loops fails exactly when the run writes a byte twice; and,
  when neither loop alone writes a byte twice, the claim fails exactly
  when the pair program fails for some pair of the run.

- `Transforms/loop-effect2-random.test` + `unittests/LoopEffect2`: the
  loop write rule effect over two loops, `effect=<h1>+<h2>` (Theorem E-k),
  on sampled runs of random programs whose two loops write interleaved
  tiles over one byte memory (round r: the first loop's tile, the
  second's right after it), one block at a time (memsets of a constant or
  an input length, integer stores of i8 to i64), with rule functions (tile.lo, tile.len, rank,
  trips per loop, one value; some mutated): for each run of the original
  on which the instrumented program (instrument-only) halts, the
  summarized program on the inputs of D6 halts with the original's prints
  of every byte of the object after the second loop: the sea.box.set is
  the memory after both loops. On programs without mutation every
  obligation holds; each obligation fails on some run, and with adjacent
  or trips failing the box.set differs from the memory after the loops
  (also a write of the second loop one byte short of its block, at value).

- `Transforms/lift-loops-random.test` + `unittests/LiftLoops`:
  sea-lift-loops on random seaimp programs over random CFGs (nested loops,
  exits across levels, irreducible CFGs, unreachable blocks, objects named
  in loops, two inputs of one type, loops that only read the outer state
  memory and pass it on their exits, stale memory reads), lowered by sea-lower-seaimp and sea-lcssa: on the same
  (site, context) inputs the CFG program, its lift and the lift inlined
  again reach the same status with the same prints and reads; sea-unroll
  of the program and of the inlined lift make the same cuts and runs; at
  least 80% of the loops of reducible programs are lifted
  (docs/design/PureLoops.md). `--float=f32|f64` (the first 40 seeds in
  check-sea; the sweep is a gate, docs/agents/gates.md, "Floating
  point"): a float variable updated in every block by a random sea.fp op
  from float nondets (NaNs, infinities, subnormals) or the integer nondet
  converted, printed, asserted or assumed on and converted into the
  integer variable, so loops carry float state (lifted ones must occur);
  the default runs are unchanged (the float draws come from a generator
  of their own); a float mode's sites shift later site numbers, so its
  programs are not the default ones with floats added.

- `Transforms/promote-allocas-random.test` + `unittests/PromoteAllocas`:
  sea-promote-allocas on random seaimp programs over random CFGs with
  private cells (scalars, three-slot structs, objects allocated in loops),
  a decoy for each escape reason, non-linear second memories and
  int-to-ptr programs, lowered by sea-lower-seaimp: on the same inputs (a
  promoted slot's initial nondet is the cells the original reads) the
  program and its promoted form reach the same status with the same
  prints, and every object gets the verdict its kind expects
  (docs/design/PromoteAllocas.md). `--float` (the first 60 seeds in
  check-sea, also with `--isolate`; the full runs are a gate): some
  stores of scalar slots write a float's bits and some loads are printed
  as floats; the default runs are unchanged (the float draws come from a generator
  of their own); a float mode's sites shift later site numbers, so its
  programs are not the default ones with floats added.

- `Transforms/isolate-allocas-random.test` + `unittests/PromoteAllocas`
  (`--isolate`): sea-isolate-allocas on the same kind of programs plus
  arrays accessed at symbolic offsets (some past their end) and at
  constant offsets of overlapping widths: on the same inputs (a cell of an
  isolated object's new root is the cell of the root it came from) the
  program and its isolated form reach the same status with the same prints
  and the same error, and every object gets the verdict its kind expects
  (docs/design/PromoteAllocas.md, section 6).

- `VC/lemma-split-oracle.test` (and `-engines.test`, Yices and Bitwuzla) +
  `utils/check-lemma-split.py`: the split by lemma is exact
  (docs/design/LemmaJobs.md, sections 3 and 7). For each lemma module of a
  corpus and each program P: each part of `sea-split-lemmas` (main run for
  P, a lemma part under its manifest engine) has the verdict of the
  disjunction of its asserts' verdicts in `sea-vc --lower --program=P
  --split-asserts` on the module (an assert belongs to `lemma.L` when its
  part file has `sea.lemma = "L"`, else to main); the module's verdict
  (one query, and `--split-asserts`; only the latter when a lemma's engine
  is not the run's solver: then a cross-check of two splits) is sat iff
  some part is sat; the manifest (parts, programs, `rests_on`, engines)
  and each part's `sea.lemmas` match the module as `sea-opt` prints it.
  A sat part must replay to a failed assert with a `validate:` line
  without mismatch, and each part's `assume.lemma-obligations` must count
  its manifest `rests_on`; the program's property (main and the lemma
  parts reachable over `rests_on`) must imply the one-query verdict. A
  verdict needs exit status 0; any run without one (unknown, timeout,
  error, crash) is OPEN and fails, even when another part is sat; a
  module sea-vc refuses (exit 1 before a result, no bug kind) is listed
  as REFUSED. The tests check that the oracle fails on wrong splits
  (requires asserts or ensures assumes dropped in main or a lemma part,
  a manifest part dropped, a crashing split, wrong `rests_on`, engine,
  part names or `sea.lemmas`). The whole corpus, every
  lemma module of the tests, is the gate `just lemma-split-gate` (about 2
  minutes; docs/agents/gates.md, "Lemma split oracle"): its OPEN (per
  program) and REFUSED (per module, with the refused programs and their
  refusal kinds) outcomes are
  expected only as listed, exactly, in `VC/lemma-split-gate.expected`
  (`--expect`; an entry that no longer occurs as stated fails as STALE, a
  REFUSED module not listed as UNLISTED; DISAGREE and BAD cannot be
  listed; no patterns). `VC/lemma-split-expect.test` tests that
  mechanism.

Coming: expected verdicts of benchmark programs, verdict diffs against
SeaHorn BMC.

Oracles are listed here and carry `ORACLE` in their header. Changing what an
oracle accepts (its reference, its expected verdicts, its tolerance) needs
maintainer sign-off. Fixing the code so the oracle passes never does. An oracle
may be refactored (how it generates cases, how it runs tools) as long as it
still kills the same mutants.

## Everything else (disposable)

Roundtrip, printing, verifier diagnostics, CLI and trace format, and
hand-picked interpreter examples are disposable. If one blocks a change:

1. **Recreate** it when the property still matters but the details changed:
   rewrite it against the new code. If the change was meant to change
   behavior, say what changed in the commit message, so it is not taken
   for silently editing expectations to match.
2. **Disable** it when it is unclear what it should become: add
   ```
   // REQUIRES: disabled-test
   // DISABLED: <YYYY-MM-DD> <why; what would make it valid again>
   ```
   It is reported as UNSUPPORTED; `lit --param run_disabled=1` runs it.
3. **Kill** it when its property no longer exists or another test covers it.

No sign-off is needed for any of these. Every disable or kill is named in
the commit message. `grep -rn 'REQUIRES: disabled-test' test` lists
disabled tests; each QA summary reports the count, and a test disabled for
more than two weeks gets recreated or killed.

Before a disable or kill, check that the oracles still pass. A disposable
test failing alongside an oracle is a bug report, not friction.

## Optional solvers

A test that needs a part of the build that is optional (`REQUIRES: yices`,
`bitwuzla`, `z3` or `sea-git-tree`), or the build without it
(`UNSUPPORTED: yices`), is not collected when the build cannot run it
(test/lit.cfg.py), so a good run is all passes. Only a disabled test shows
as UNSUPPORTED. A test that needs Yices for one RUN line only uses
`%if yices %{ ... %}` instead.

## Writing tests that do not get in the way

- Check the property, not the whole output: `CHECK: status: assert-failed`,
  not the full report. Use `CHECK-NOT`/`CHECK-SAME` sparingly.
- Do not pin incidental details unless they are the point of the test:
  step counts, SSA value names (`%[[X:.*]]` captures), unrelated op order,
  full diagnostic wording (match a distinctive fragment).
- One property per test file, or one per `-split-input-file` chunk, so a
  break disables a small piece.
- Prefer generated cases (from the op list, as `check-semantics.py` does)
  over long hand-written lists: they follow the code when it changes.
- Coverage, not test count, is the measure: a new test should cover
  something no other test covers.
- Deep terms (an ite, store or sum chain as deep as a large VC) run on a
  small fixed stack, so a walk that recurses once per level fails on every
  build, not only under a sanitizer: `sea::test::runOnSmallStack`
  (`unittests/Common/SmallStack.h`, 512 KiB) in a unit test, `sh -c 'ulimit -s N && exec <tool> ...'`
  in a lit test (`VC/deep-cfg.test`; lit's own `ulimit` builtin fails on
  macOS: it cannot lower RLIMIT_STACK from Python).

## SeaHorn parity (not a lit test)

`utils/run-seahorn-tests.py <seahorn>/test/opsem --seahorn ... --sea-vc ...`
compares the sea-mlir BMC engine with SeaHorn's mono engine on every
`%seabmc` RUN configuration of the tests (agree / WRONG / unsupported /
unknown / timeout / no-reference; configurations with memory-model flags
sea-mlir does not model are counted apart). With `--sea <seahorn>/bin/sea`
it also runs the `%sea` / `%fpfsea` RUN lines of `test/opsem2` (name each
directory: `opsem2 opsem2/widemem opsem2/trackingmem`; ownsem is out of
scope); there SeaHorn's per-assert vacuity reports, which sea-mlir does not
produce, are counted as checks-missing. It needs a SeaHorn build with the
sea-mlir engine, so it is run by hand; WRONG is exit status 1.

## SeaHorn parity regressions (`SeaHorn/opsem/`, generated)

`SeaHorn/opsem/*.mlir` are SeaHorn's `test/opsem` programs exported to sea
(each test's first `%seabmc` configuration), with the verdict of SeaHorn's
mono engine checked through `sea-vc --lower`. They are parity regression
tests, not oracles: they record that sea-mlir agreed with SeaHorn when they
were generated, and run without SeaHorn. Disposable: do not edit them by
hand; regenerate the whole set (it also drops tests that no longer export
or agree, and lists them) with
`utils/export-opsem-tests.py --seahorn <seahorn>/build/bin/seahorn
--tests <seahorn>/test/opsem --sea-vc build/bin/sea-vc`.
