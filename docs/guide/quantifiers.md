# Quantified claims: sea.box.all and sea.box.set

A harness often states a property of every index of a range: two buffers
are equal, every byte of a frame is unchanged, every entry of an input
table is below a bound. sea-mlir has two ops for such statements.
Neither is a general quantifier, and the VC never contains a solver
quantifier.

- `sea.box.all` is a claim: 1 if and only if its body yields 1 at every
  index of a bounded box of indices.
- `sea.box.set` is a memory update: the cells of a run are written with a
  function of the cell number.

Whether a `sea.box.all` is supported depends on where its result goes. A
claim that is only asserted is lowered exactly. A claim that is assumed
is refused by `sea-vc`; `sea-opt --sea-instantiate-assumes` handles one
precondition shape before `sea-vc` runs. This page lists what each form
accepts, the options that change the encoding, and the limits. The
design documents hold the proofs:
[BoxAll.md](https://github.com/seahorn/sea-mlir/blob/main/docs/design/BoxAll.md),
[WitnessMerge.md](https://github.com/seahorn/sea-mlir/blob/main/docs/design/WitnessMerge.md),
[BoxSet.md](https://github.com/seahorn/sea-mlir/blob/main/docs/design/BoxSet.md)
and [LoopWriteRules.md](https://github.com/seahorn/sea-mlir/blob/main/docs/design/LoopWriteRules.md),
section 5.

## sea.box.all

```mlir
%ok = sea.box.all (%i) = (0) to (%n) { ... sea.yield %e }
%ok = sea.box.all (%r, %c) = (0, 1) to (%rows, %cols) step (1, 2) { ... }
```

- One or two dimensions. Each has a lower bound and a step that are
  constants (lower bound in [0, 2^63), step in [1, 2^63)) and an upper
  bound that is any `i64` value: a constant or a symbolic one.
- Dimension d ranges over `lo + step * t` for `t = 0 .. N - 1`, with
  `N = 0` if `ub <=u lo` and `(ub - lo - 1) /u step + 1` otherwise. The
  comparison is unsigned and the upper bound is exclusive. A two-dimensional
  box is the product of its dimensions. An empty box gives 1.
- The body is one block whose arguments are the `i64` indices; it ends
  with `sea.yield` of an `i1`. It may hold value, address, pointer and
  struct ops, and `sea.load` / `sea.mem.is_modified` of a memory defined
  outside the box. It may not hold stores or other memory updates,
  nondets, assumes or asserts, allocations, prints, control flow, nested
  regions (so no nested `sea.box.all` and no `sea.box.set`), or ops that
  name an object (`sea.segment`, `sea.global`, `sea.func_addr`). Values
  from outside the box may be used.

`sea-run` evaluates the body at every index of the box, row-major, with
no short cut at a false index. When an assertion fails on a false box, it
prints the first false index:
`box-all-false: index=(<k>[, <k>]) op=<where>`. A box too large to run
stops at the step limit (`step-limit`).

### Where a claim may appear

`sea-vc --lower` lowers a box only in assert polarity: every use of its
result is the condition of a `sea.assert`, or an operand of an `i1`
`sea.and` / `sea.or` whose result is, recursively, in assert polarity.
The rule looks only at the uses of the claim, so the gated form
`or(not(enabled), all)` is accepted. Several boxes in one assertion,
and one box used by several assertions, are accepted.

Every other use is an error, one per box, and nothing is lowered:

| error | the claim is used by |
|---|---|
| `box-all.use-assume` | `sea.assume` (see [Assumptions](#assumptions-over-a-box)) |
| `box-all.use-branch` | `sea.br` / `sea.cond_br` |
| `box-all.use-negation` | `sea.xor`, `sea.icmp` (for example `icmp eq %all, 0`) |
| `box-all.use-select` | `sea.select` |
| `box-all.use-print` | a strong `sea.print` |
| `box-all.use-value` | anything else (a cast, arithmetic, a store) |

`sea-vc` without `--lower` refuses a program with a box
(`vc.box-all-unlowered`).

### How an asserted claim is lowered

In assert position, a universal claim fails exactly when it fails at one
index. The lowering therefore replaces the box by its body at one
arbitrary index: a fresh nondet `box.all.<tag>.<d>` per dimension, with
`assume t <u N`, and the body evaluated at `lo + step * t`. `<tag>` is
the box's location name (`loc("filled")` below), else `b<n>`. The
lowered program fails on some input if and only if the original does;
the argument is in BoxAll.md, "Assert polarity".

The assume must not block a path that the original program takes, so
the form depends on what is known about the bounds:

- every trip count a constant of at least 1: the body at the index,
  straight-line;
- some trip count a constant 0: the claim is `true`;
- otherwise (the box may be empty): the body runs in a block entered
  only when every `ub_d >u lo_d`; the empty box gives `true`. The run
  counts it as `guarded`.

A constant box of at most K indices (the product over its dimensions) is
expanded instead: the body at every index, and-reduced. K is
`--box-all-expand=K` (default 16, at most 1024; 0 turns expansion off).
"Constant" means that the op folders reduce each upper bound to one value
before `sccp`: a `sea.const` or arithmetic on constants; a block argument
is not constant here, even if every predecessor passes the same constant.
Expansion uses the same polarity rule, so what is accepted does not
depend on K. The default 16 was measured on one program and is not
tuned (BoxAll.md, "Expansion of small boxes").

Example: the first `n` bytes of an object are 7 after a memset of `n`
bytes, `box-fill.mlir`:

```mlir
!m = !sea.mem<!sea.ptr<64>, i8>

// The first n bytes of a are 7 after the memset.
sea.program @fill {
  %n = sea.nondet "n" [0] : i64
  %c64 = sea.const 64 : i64
  %small = sea.icmp ule, %n, %c64 : i64
  sea.assume %small
  %a = sea.alloca %c64 align 1 [1] label "a" : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [2] : !m
  %v = sea.const 7 : i8
  %m1 = sea.memset %m0[%a], %v, %n inplace : !m
  %all = sea.box.all (%i) = (0) to (%n) {
    %p = sea.ptr.add %a, %i : !sea.ptr<64>, i64
    %x = sea.load %m1[%p] : !m -> i8
    %e = sea.icmp eq, %x, %v : i8
    sea.yield %e
  } loc("filled")
  sea.assert %all
  sea.halt
}
```

```console
$ sea-vc box-fill.mlir --lower --seam
tool.version: sea-mlir ...
program: @fill
...
vc.box-all: dead=0 empty=0 expand-max=16 expanded=0 guarded=1 lowered=1 nondets=1
...
result: unsat
```

The upper bound `%n` is symbolic, so the box is lowered at one index,
behind the non-empty test (`guarded=1`). `--seam` keeps the memset of
symbolic length exact; without it, `sea-expand-memset` bounds the
length with an assume (warning `memset.symbolic-bound`).

With the claim over the whole object, `to (%c64)`, the claim is false
whenever `n < 64`:

```console
$ sea-vc box-fill-all.mlir --lower --seam --replay-original
...
nondet: site=0 callee=n width=64 value=0
nondet: site=3 callee=box.all.filled.0 width=64 value=62
replay: assert-failed
...
replay.original: status=assert-failed at=box-fill-all.mlir:19:3 match=yes ... box-all-false=(0)
result: sat
```

The model picks the index (`box.all.filled.0`, here 62; it is the trip
number `t`, which equals the index when the lower bound is 0 and the step
1). The replay runs the lowered program. `--replay-original` runs the
input program, which evaluates the whole box and reports its first false
index (`box-all-false=(0)`: every cell the model does not give reads as
0). With a symbolic upper bound the model may choose a huge box; the run
of the original then reaches the step limit and the match is
`undetermined`, while the replay of the lowered program still validates
the counterexample.

### Counters

`vc.box-all: dead= empty= expand-max= expanded= guarded= lowered= nondets= [witness=]`:
boxes erased because unused, constant empty boxes, the expansion limit K,
boxes expanded, boxes behind a non-empty test, boxes lowered at one index
(guarded ones included, expanded ones not), index nondets made, and,
with `--merge-witnesses`, indices made in witness form. The log tag
`lower.box-all` shows the counters (level 1) and each box (level 2).

## Many claims over one memory: --merge-witnesses

Each lowered claim gets its own index. When K claims read a memory that m
writes have updated, each claim's read meets each write: the query holds
K x m range tests and grows quadratically. `--merge-witnesses` (with
`--lower`) gives the claims one shared index:

1. `sea-lower-box-all` makes each claim in witness form: no assume, the
   bound in the claim, `or(t outside the box, body(t))`, the index
   marked `sea.witness`.
2. `sea-merge-witnesses` replaces the indices of one type by one shared
   nondet (callee `witness.<k>`), never two in one conjunct of an
   assertion: a claim that reads two indices (a two-dimensional box) keeps
   them apart. An address `ptr.add(ptr.add(p, o), t)` whose base and
   offsets do not depend on any index is re-indexed to `ptr.add(p, c)`
   with `t = c - o`, so that the claims read one address `p + c`. p is
   chosen per object: the deepest base that the claims over that object
   share, such as a row base `ptr.add(obj, s)` that each of them starts
   from. A claim alone on its object keeps its own address.

The merged program fails if and only if the original fails: each run of
the merged program is a run of the original, and for a run of the
original that fails, the shared index can be set to the index at which
its first failing claim is false. The argument, and the conditions the
pass checks for it, are in WitnessMerge.md ("Program model and
theorem"). The conditions are checked per index, not assumed: an index
whose values reach anything other than assertion conditions through pure
ops and loads (an assume, a branch condition, a store, a call, a strong
print, an op with an `nsw` / `nuw` promise) is not merged and is counted
as `refused-<why>`. A program whose CFG has a cycle is left as it is
(`cyclic=1 merged=0`); `sea-vc` works on loop-free programs, so this
applies to the pass run alone.

`--merge-witnesses` sets `--box-all-expand=0` unless `--box-all-expand`
is given: expansion turns a small constant claim into one check per cell
at concrete addresses, which leaves nothing to merge and keeps the
quadratic shape when there are many claims. For one claim over a few
cells, expansion is faster; give `--box-all-expand=K` explicitly to keep
it. The option is off by default. Turn it on when a program has many
claims over one memory; WitnessMerge.md ("Measurements") has the
measured cases.

Example: two claims over one memory that two memsets wrote,
`box-marks.mlir`:

```mlir
!m = !sea.mem<!sea.ptr<64>, i8>

// Two claims on one memory: the bytes after each of two marked runs
// are still 0.
sea.program @marks {
  %c64 = sea.const 64 : i64
  %c8 = sea.const 8 : i64
  %c16 = sea.const 16 : i64
  %c24 = sea.const 24 : i64
  %z = sea.const 0 : i8
  %one = sea.const 1 : i8
  %a = sea.alloca %c64 align 1 [0] label "a" : i64 -> !sea.ptr<64>
  %m0 = sea.mem.const %z : !m
  %m1 = sea.memset %m0[%a], %one, %c8 inplace : !m
  %p16 = sea.ptr.add %a, %c16 : !sea.ptr<64>, i64
  %m2 = sea.memset %m1[%p16], %one, %c8 inplace : !m
  %p8 = sea.ptr.add %a, %c8 : !sea.ptr<64>, i64
  %gap0 = sea.box.all (%i) = (0) to (%c8) {
    %p = sea.ptr.add %p8, %i : !sea.ptr<64>, i64
    %x = sea.load %m2[%p] : !m -> i8
    %e = sea.icmp eq, %x, %z : i8
    sea.yield %e
  }
  sea.assert %gap0
  %p24 = sea.ptr.add %a, %c24 : !sea.ptr<64>, i64
  %gap1 = sea.box.all (%i) = (0) to (%c8) {
    %p = sea.ptr.add %p24, %i : !sea.ptr<64>, i64
    %x = sea.load %m2[%p] : !m -> i8
    %e = sea.icmp eq, %x, %z : i8
    sea.yield %e
  }
  sea.assert %gap1
  sea.halt
}
```

```console
$ sea-vc box-marks.mlir --lower --seam
...
vc.box-all: dead=0 empty=0 expand-max=16 expanded=2 guarded=0 lowered=0 nondets=0
...
result: unsat
$ sea-vc box-marks.mlir --lower --seam --merge-witnesses
...
vc.box-all: dead=0 empty=0 expand-max=0 expanded=0 guarded=0 lowered=2 nondets=2 witness=2
vc.merge-witnesses: candidates=2 merged=2 refused=0 reindexed=2 shared=1 unused=0 witnesses=2
...
result: unsat
```

Without the option, both boxes of 8 indices are expanded. With it, both
claims are made in witness form, merged into one shared index and
re-indexed to one address.

`vc.merge-witnesses: candidates= merged= refused= [refused-<why>=] reindexed= shared= unused= witnesses=`:
indices tried, those replaced by a shared index, refusals in total and by
reason (`assume`, `branch`, `control`, `print`, `flags`, `effect`,
`nested`), the re-indexed ones, the shared indices, those that reach no
assertion, and those whose uses passed the check. Log tag
`lower.merge-witnesses`.

### Jobs that run without the merge

The equivalence holds for the safety query only. A job that turns
assertions into assumptions, drops them for checks of its own, or asks
about reachability runs without the merge and warns
`vc.merge-witnesses-job`: `--split-asserts`, `--check-inb`,
`--check-align`, `--check-ptr-index`, `--check-shadow-start`,
`--range-fold=check`,
`--ptr-companion=check`, `--seam-check-inb-premise` and `--reach`. The
query of `--unroll-check-cuts` is made without it as well. Run alone,
`sea-split-asserts` refuses a merged program
(`split-asserts.merged-witnesses`).

```console
$ sea-vc box-marks.mlir --lower --seam --merge-witnesses --split-asserts
...
Warning: --merge-witnesses is not run with --split-asserts (exact for the safety query only) [vc.merge-witnesses-job]
...
result: unsat
```

### Which assertion fails

With one index per claim, or one shared index, the lowered program may
fail a later claim while the input program, on the same inputs, fails an
earlier one at another index. `--replay-original` then reports
`match=other-assert` (exit status unchanged, with `expected:` / `got:`
lines) when the assertion that the original fails holds a `sea.box.all`
in its condition: that run is a counterexample of the original as well.
A mismatch at any other assertion stays `match=no` (exit 6).

## Assumptions over a box

`sea-vc` refuses an assumed box (`box-all.use-assume`). Lowered at one
arbitrary index, `assume box.all ...` would assume the body at one index
only: a weaker hypothesis than the claim, which admits runs that the
claim excludes (a `sat` that is not a run of the program). Expanding it,
or passing a quantifier to the solver, is not done.

### Preconditions on an input memory: sea-instantiate-assumes

One shape is supported, by a separate pass run with `sea-opt` before
`sea-vc`: a precondition on an input memory, `assume box.all (t) = (0) to
(N) { φ(t, load T[key(t)]) }`. The pass replaces the assumption by
instances at the cells the program reads: one prophecy index per load of
`T` (`assume e == <the load's entry>` at the load), and the body at each
index in a branch `e <u N`. It takes the assumption when:

- the claim has exactly one use, the `sea.assume` (else
  `instances.claim-uses`);
- lower bounds are 0 and steps 1 (else `instances.box-shape`);
- the body reads one memory `T`, only at the cells of its own index
  (else `instances.body-form`);
- `T` is a root `sea.mem.nondet` (else `instances.memory-root`) with no
  update of it before the assumption (else `instances.written-memory`);
- `T` is a byte memory `!sea.mem<!sea.ptr<64>, i8>` read in entries of w
  bytes at `ptr.add(c, w * t)`, or a keyed `!sea.mem<!sea.addr<64>, iC,
  keyed>` or exact `!sea.addr<64>` memory read one cell at
  `addr.from_int(a + t)` (else `instances.memory-form`);
- the assumption and every load of `T` run at most once
  (`instances.assume-in-loop`, `instances.load-in-loop`).

A refused assumption stays in the program, with the warning
`instances.<why>`, and `sea-vc` refuses it as before. The pass writes a
manifest (`manifest=<file>`, required; print the module with
`--mlir-print-debuginfo`). An `unsat` of the instantiated program is a
proof under the precondition. A `sat` is a run of the instantiated
program; the manifest says whether it is also a run of the source
program: `complete`, or `incomplete` with the reasons. A complete label
rests on the asserts the pass adds (`rests_on`): `sea.instances.witness`,
which checks a function `@<program>.pre.<tag>.witness` that gives, for
each index, an entry that satisfies the precondition (the precondition is
satisfiable), and for byte entries `sea.instances.domain`, which checks
that the entries lie in the object.

Example: every entry of an input table below `N` is below 64, so the
entry at any `j < N` is below 100, `box-table.mlir`:

```mlir
!k = !sea.mem<!sea.addr<64>, i32, keyed>

// A precondition on an input table: every entry below N is below 64.
sea.program @table {
  %T = sea.mem.nondet "T" [0] : !k
  %N = sea.nondet "N" [1] : i64
  %c64 = sea.const 64 : i32
  %all = sea.box.all (%t) = (0) to (%N) {
    %at = sea.addr.from_int %t : i64 to !sea.addr<64>
    %v = sea.load %T[%at] : !k -> i32
    %lt = sea.icmp ult, %v, %c64 : i32
    sea.yield %lt
  } loc("small")
  sea.assume %all
  %j = sea.nondet "j" [2] : i64
  %in = sea.icmp ult, %j, %N : i64
  sea.assume %in
  %aj = sea.addr.from_int %j : i64 to !sea.addr<64>
  %x = sea.load %T[%aj] : !k -> i32
  %c100 = sea.const 100 : i32
  %ok = sea.icmp ult, %x, %c100 : i32
  sea.assert %ok
  sea.halt
}

// The witness of the precondition: an entry that satisfies it.
sea.func @table.pre.small.witness(%t: i64) -> i32 {
  %z = sea.const 0 : i32
  sea.return %z : i32
}
```

```console
$ sea-vc box-table.mlir --lower
...
Error: sea.box.all: its result is used by 'sea.assume', not only asserted through i1 sea.and / sea.or (the lowering is exact only in assert polarity; docs/design/BoxAll.md) at loc("small"("box-table.mlir":8:10)) [box-all.use-assume]
$ sea-opt --mlir-print-debuginfo --sea-instantiate-assumes='manifest=table.json' box-table.mlir -o table-inst.mlir
$ sea-vc table-inst.mlir --lower
...
result: unsat
```

The manifest entry of the assumption has `"form": "keyed-cells"`,
`"status": "complete"` and `"rests_on": ["witness"]`.

Labelled `incomplete` (sound for `unsat`; a `sat` may not be a run of the
source), among other reasons:

- `cross-cell`: a two-dimensional precondition, such as pairwise
  distinctness `box.all (t, u) { t == u or T[t] != T[u] }`;
- `range-read`: the memory is also read by a range (a `sea.memmove`
  source) or by a `sea.box.all` body;
- `several-preconditions`, `no-witness`, `pointer-not-chained`,
  `read-not-dominated`, `straddle-unchecked` and others, listed in
  LoopWriteRules.md, section 5.6.

The pass also applies to the obligation program of
`sea-summarize-loops{strip-markers}`, for a precondition on a loop's
`ins` memory ([Proving what loops write](loop-rules.md)).

### Initial contents as a sea.box.set

A precondition of the form `T[p + t] == f(t)` on a fresh memory need not
be an assumption: write it as a `sea.box.set` on the root.

## sea.box.set

```mlir
%m1 = sea.box.set %m0[%p] (%t) = 0 to %n stride 4 { ... sea.yield %v : i16 } inplace : !m
```

writes `f(t)` to cell `p + stride * t` for `t < n`, and leaves every
other cell, including those between strided cells. `%n` is an `i64`
count of cells; the stride is a constant power of two (default 1). The
body has one `i64` argument, the cell number, and holds pure integer ops
only: no loads, pointers, nondets, nested regions or `nsw` / `nuw`
(`box-set.body`), and yields the memory's cell type
(`box-set.value-type`). The memory has the exact or keyed layout, not a
word layout (`box-set.layout`); a stride above 1 needs a keyed or a
shadow memory (`box-set.stride-layout`). The count is clamped where
`stride * t` would wrap the index; at 64-bit indices only a huge count
reaches the clamp (BoxSet.md, "Semantics").

The encoding depends on the memory mode:

| mode | constant count | symbolic count |
|---|---|---|
| arrays (default) | one store per cell (`vc.box-set-large` above 2^16 cells, a warning above 1024) | error `vc.box-set-symbolic` |
| `--seam` | one term, `mgen`, for the memories of the next column, else stores (`--seam-box-set=symbolic`: stores, as arrays) | `mgen` for a shadow memory, or a data memory of the exact layout with an index of at least 64 bits; otherwise `vc.box-set-symbolic` |
| `--mem=lambda` | the definition, as a lambda | the definition, as a lambda |

`--check-inb` checks a set of a data memory as one range,
`n == 0 or deref(p, n)`, and runs under `--seam`, which then lowers the
set; it needs stride 1, one-unit cells and 64-bit pointers (else
`check-inb.unsupported`).

Example, `box-ramp.mlir`: a ramp of `n` bytes, read back at one index.

```mlir
!m = !sea.mem<!sea.ptr<64>, i8>

// Byte t of a is t + 1 for t < n; read back at one index below n.
sea.program @ramp {
  %n = sea.nondet "n" [0] : i64
  %j = sea.nondet "j" [1] : i64
  %c64 = sea.const 64 : i64
  %small = sea.icmp ule, %n, %c64 : i64
  %in = sea.icmp ult, %j, %n : i64
  %both = sea.and %small, %in : i1
  sea.assume %both
  %a = sea.alloca %c64 align 1 [2] label "a" : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n {
    %t8 = sea.trunc %t : i64 to i8
    %c1 = sea.const 1 : i8
    %v = sea.add %t8, %c1 : i8
    sea.yield %v : i8
  } inplace : !m
  %p = sea.ptr.add %a, %j : !sea.ptr<64>, i64
  %x = sea.load %m1[%p] : !m -> i8
  %j8 = sea.trunc %j : i64 to i8
  %c1 = sea.const 1 : i8
  %want = sea.add %j8, %c1 : i8
  %ok = sea.icmp eq, %x, %want : i8
  sea.assert %ok
  sea.halt
}
```

```console
$ sea-vc box-ramp.mlir --lower --seam
...
result: unsat
$ sea-vc box-ramp.mlir --lower
...
Error: sea.box.set with a count that is not a constant: the array encoding expands constant counts only (use --mem=lambda, or --seam for a shadow memory, rooted at `sea.mem.const ... shadow` or `sea.mem.nondet ... shadow`, or a data memory of the exact layout (not keyed) with an index of at least 64 bits) at loc("box-ramp.mlir":14:9) [vc.box-set-symbolic]
$ sea-vc box-ramp.mlir --lower --mem=lambda
...
result: unsat
```

## Cost of the index form

When a claim quantifies over the cells of one row of a two-dimensional
object, with row start `R = obj + pitch * r`, write the bound variable
relative to `R`: `ptr.add(R, t)` with `t` in `[0, len)`. The other form
has an index `j` that ranges over object offsets, and the claim tests
`j - (pitch * r + c)` for the row. The two state the same claim. In the
object form the symbolic term `pitch * r` does not cancel against the
offsets of the accesses, and the bit-blasted query is many times larger.
In one measurement the object form had about 13 times more bit-blast
expressions and 12 times more conflicts, and took 50 times longer or
more (about 1 s against about 60 s).

```mlir
// Object-relative: j is an offset in obj; the row test mentions pitch * r.
%row = sea.mul %pitch, %r : i64
%hi = sea.add %row, %len : i64
%true = sea.const 1 : i1
%bad = sea.box.all (%j) = (0) to (%hi) {
  %in = sea.icmp uge, %j, %row : i64
  %p = sea.ptr.add %obj, %j : !sea.ptr<64>, i64
  %x = sea.load %m[%p] : !m -> i8
  %e = sea.icmp eq, %x, %v : i8
  %out = sea.xor %in, %true : i1
  %ok = sea.or %out, %e : i1
  sea.yield %ok
}

// Row-relative: the same claim after the change of variable j = pitch * r + t.
%R = sea.ptr.add %obj, %row : !sea.ptr<64>, i64
%good = sea.box.all (%t) = (0) to (%len) {
  %p = sea.ptr.add %R, %t : !sea.ptr<64>, i64
  %x = sea.load %m[%p] : !m -> i8
  %e = sea.icmp eq, %x, %v : i8
  sea.yield %e
}
```

Rewrite a claim in the first form to the second by that change of
variable.

## Large jobs: --z3-aig-max-memory

After bit-blasting, z3's QF_BV tactic simplifies the circuit (simplify,
solve-eqs, aig) only while the process has allocated less than
`tactic.qfbv.aig.max_memory`. The default is z3's 300 MB. It is low on
purpose: a job that reaches it has a query that grew, and the cause is
worth a look first. A job that reaches it solves the unsimplified
circuit, which can be much slower. In one case, `--z3-aig-max-memory=16000`
took a job from 1142 s to 41 s, and its peak memory went down too.

`--z3-aig-max-memory=<MB>` sets the parameter, in MB, for one run
(`--z3-param=tactic.qfbv.aig.max_memory=...` names the same parameter;
give one of the two). To see whether a job reached the guard:

- the warning `smt.aig-limit-exceeded` is printed when z3's peak
  allocation in the process reached the limit. The peak
  (`smt.z3-max-memory-mb`) counts earlier queries of the process, so the
  warning is a hint. With `--z3-param=verbose=10`, a missing `(aig` line
  after `(bit-blast` shows that the steps were skipped.
- the `smt.z3-max-memory-mb` line gives the peak and, as
  `aig-max-memory=`, the limit in force.

For a large shadow or quantifier job, set the option on that job, after
checking its memory budget: the simplification of a large circuit needs
the memory. The default stays as it is.

## Other jobs

- `--split-asserts`: each assertion is a part. A claim is lowered at its
  own index in every part; where another part assumes it, the
  assumption is the body at one index. `--merge-witnesses` is not run.
- `--check-inb`: the job lowers the boxes in the default form (at one
  index with `assume t <u N`, or expanded) before it adds its checks.
  Each load of a body then gets a bounds check: a part is `sat` if some
  index of the box reads out of bounds. The check is at the box's place,
  so a read is checked even where an earlier conjunct of the claim is
  already false.
- `--reach`: a box that may be empty is lowered to a block with the
  index and its assume. When the box is always empty, that block is
  unreachable and `--reach=blocks` lists it
  ([Proof controls](proof-controls.md)).
- Loops: with `--unroll=k`, each unrolled copy of a loop body holds its
  own copy of the claim, lowered at its own index.

## Limitations

- No existential form, no claim over a non-box domain (a triangle
  `p < q`), no more than two dimensions, no indices other than `i64`, no
  negative lower bounds or symbolic steps.
- An assumed box is refused by `sea-vc` (`box-all.use-assume`); only the
  preconditions above are instantiated, and cross-cell ones (pairwise
  distinctness) are labelled `incomplete`.
- A negated claim, a claim used as a branch condition, a select operand
  or a value is refused (`box-all.use-*`).
- Expansion takes constant bounds only: no symbolic bound, even one
  assumed small, and no partial unrolling.
- A claim whose instances are each matched by an assumed instance, such
  as pairwise distinctness both assumed and asserted, was measured slower
  as one arbitrary instance than as an explicit conjunction; keep such a
  claim as a conjunction (BoxAll.md, "When to use it").
- Many claims over one memory give a query quadratic in the number of
  claims and writes: use `--merge-witnesses`.
- `--merge-witnesses` merges only indices whose values reach assertion
  conditions alone; a re-index takes an offset that is the index itself
  (lower bound 0, step 1), not `lo + t` or a scaled index (`t * s`).
- `sea.box.set` bodies cannot load; strides are powers of two, and above
  1 only on a keyed or a shadow memory; a set of a symbolic count needs
  `--seam` on the memories listed above or `--mem=lambda`. `sea-seam-export` refuses a program with a set.
- `--replay-original` runs every index of a box in the interpreter: with
  a large symbolic bound the match is `undetermined`.
