# Proving what loops write

Bounded unrolling (`--unroll=k`) checks the runs of a loop up to `k`
iterations. A loop summary (an invariant) covers every trip count, but
a summary over the loop's integers says nothing about its memory: after
the summarized loop, the memory it writes is arbitrary, so a claim about
the written bytes fails. The loop write rules of `sea-summarize-loops`
fill that gap. You state what each iteration writes as small integer
functions; the pass turns that statement into assertions about one
arbitrary iteration, and, for the `effect` rule, replaces the loop's
memory after the loop by one `sea.box.set` that the rest of the program
is checked on.

The rules work in two stages. `sea-opt` writes an obligation program and
a manifest. You define the functions it declares in a side file, and
`sea-vc` checks the obligation program like any other program. The
manifest lists the further jobs that the proof rests on.

## The rules

| rule | claim | functions you define |
|---|---|---|
| `footprint=<h>` | each write of the iteration lies in the bytes `[lo, lo + len)` from the loop's base pointer | `fp.lo`, `fp.len` |
| `distinct=<h>` | no byte is written twice within one iteration | none |
| `effect=<h>` | the memory after the loop equals the initial memory with `value(e)` at every offset `e` from `lo` of the initial state up to `effect.count.<j>` of exit `j`: adjacent tiles, one per iteration | `fp.lo`, `fp.len`, `effect.value`, `effect.count.<j>` |
| `pair=<h>` | no byte is written by two different iterations | `rank` |
| `effect=<h1>+<h2>` | two loops in sequence write interleaved tiles; the memory after the second is one `sea.box.set` | per loop `tile.lo`, `tile.len`, `rank`, `trips.0`; one `effect.value` |
| `pair=<h1>+<h2>` | no byte is written by an iteration of each of two loops in sequence | none |

`<h>` is the loop's head id. A function is named
`@<program>.loop.<head>.<role>`; `generate=inv` adds `@<program>.loop.<head>.inv`,
the loop's invariant, which you define too. Rules combine, for example
`effect=1 pair=1`; `effect` includes `footprint`.

## A loop that fills a buffer

Save this as `fill.mlir`:

```mlir
!m = !sea.mem<!sea.ptr<64>, i8>

// for (i = 0; i < n; ++i) memset(a + 8 * i, 1, 8);   n <= 8, a has 64 bytes
// then: every byte below 8 * n is 1
sea.program @fill {
  %n = sea.nondet "n" [0] : i64
  %c8 = sea.const 8 : i64
  %le = sea.icmp ule, %n, %c8 : i64
  sea.assume %le
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [1] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [2] : !m
  %c0 = sea.const 0 : i64
  sea.loop iter(%c0, %m0 : i64, !m) ins(%n, %a : i64, !sea.ptr<64>) exits [^done] {
  ^head(%i: i64, %m: !m, %n_: i64, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i64
    sea.cond_br %lt, ^body, ^out
  ^body:
    %k8 = sea.const 8 : i64
    %off = sea.mul %i, %k8 : i64
    %p = sea.ptr.add %a_, %off : !sea.ptr<64>, i64
    %one = sea.const 1 : i8
    %m1 = sea.memset %m[%p], %one, %k8 inplace : !m
    %c1 = sea.const 1 : i64
    %i1 = sea.add %i, %c1 : i64
    sea.loop.next %i1, %m1 : i64, !m
  ^out:
    sea.loop.exit 0 (%i, %m : i64, !m)
  }
^done(%if: i64, %mf: !m):
  %j = sea.nondet "j" [3] : i64
  %lim = sea.mul %n, %c8 : i64
  %in = sea.icmp ult, %j, %lim : i64
  sea.assume %in
  %pj = sea.ptr.add %a, %j : !sea.ptr<64>, i64
  %vj = sea.load %mf[%pj] : !m -> i8
  %one = sea.const 1 : i8
  %ok = sea.icmp eq, %vj, %one : i8
  sea.assert %ok loc("claim")
  sea.halt
}
```

The `sea.loop` carries the counter `i` and the memory `m` as its state;
`n` and the base pointer `a` are read-only inputs (`ins`). Iteration `i`
sets the 8 bytes at `a + 8i` to 1. After the loop the program claims that
an arbitrary byte `j < 8n` is 1. The claim needs to know what the loop
wrote, for every `n` up to 8.

### Name the loop

The rules name loops by head id. `sea-stamp-block-ids` gives every block
a position id, and the weak topological order shows which one heads the
loop:

```console
$ sea-opt --sea-stamp-block-ids --sea-dump-loops=format=wto fill.mlir -o /dev/null
wto.program: fill
wto.names: block-ids
wto: 0 (1 2) 3 4
wto.cfg: reducible
wto.loop-info: match
```

A parenthesized group is a loop; its first id is the head. The loop's
head id is `1`. The ids depend only on the block order, so the same
command on an edited program shows whether they moved.

### Stage 1: the obligation program

```console
$ sea-opt --mlir-print-debuginfo --sea-stamp-block-ids --sea-summarize-loops='generate=inv effect=1 strip-markers=true manifest=m.json' fill.mlir -o obl.mlir
```

- `generate=inv` gives the loop an invariant that calls a declared
  function.
- `effect=1` applies the effect rule to loop 1.
- `strip-markers=true manifest=m.json` is the two-stage form: a plain
  program that any sea-vc job can run, and a JSON manifest that says
  what each assertion and input of it means. The rules need it.
- `--mlir-print-debuginfo` keeps the source locations, through which the
  manifest names assertions.

`obl.mlir` declares the functions to define (attributes and locations
left out):

```
sea.func private @fill.loop.1.inv(i64, i64) -> i1
sea.func private @fill.loop.1.fp.lo(i64, i64) -> i64
sea.func private @fill.loop.1.fp.len(i64, i64) -> i64
sea.func private @fill.loop.1.effect.value(i64, i64) -> i8
sea.func private @fill.loop.1.effect.count.0(i64, i64) -> i64
```

The manifest's `functions` entry gives each argument's origin: `inv`,
`fp.lo` and `fp.len` take the integer state and the integer inputs
`(i, n)`; `effect.value` takes the byte offset `e` and the inputs
`(e, n)`; `effect.count.0` takes the inputs and the integer exit values
of exit 0 `(n, i)`. Memories and pointers are left out (`omitted`).

### The side file

Save this as `fill-defs.mlir`:

```mlir
// i <= n <= 8
sea.func @fill.loop.1.inv(%i: i64, %n: i64) -> i1 {
  %c8 = sea.const 8 : i64
  %a = sea.icmp ule, %i, %n : i64
  %b = sea.icmp ule, %n, %c8 : i64
  %r = sea.and %a, %b : i1
  sea.return %r : i1
}
// iteration i writes [8 * i, 8 * i + 8)
sea.func @fill.loop.1.fp.lo(%i: i64, %n: i64) -> i64 {
  %c8 = sea.const 8 : i64
  %lo = sea.mul %i, %c8 : i64
  sea.return %lo : i64
}
sea.func @fill.loop.1.fp.len(%i: i64, %n: i64) -> i64 {
  %c8 = sea.const 8 : i64
  sea.return %c8 : i64
}
// every written byte is 1
sea.func @fill.loop.1.effect.value(%e: i64, %n: i64) -> i8 {
  %one = sea.const 1 : i8
  sea.return %one : i8
}
// leaving with counter i, the written range ends at 8 * i
sea.func @fill.loop.1.effect.count.0(%n: i64, %i: i64) -> i64 {
  %c8 = sea.const 8 : i64
  %end = sea.mul %i, %c8 : i64
  sea.return %end : i64
}
// the pair rule: the iteration number
sea.func @fill.loop.1.rank(%i: i64, %n: i64) -> i64 {
  sea.return %i : i64
}
```

The last function is for the pair rule below; the effect run links it
without using it.

### Stage 2: the obligation program

```console
$ sea-vc obl.mlir --link=fill-defs.mlir --lower --seam
tool.version: sea-mlir ...
link: files=1 funcs=6
...
program: @fill
...
solver-answer: unsat
result: unsat
```

The obligation program runs the loop body once, from an arbitrary state
that satisfies the invariant (the manifest and the design notes call
this program, `@fill` here, the iteration program), and checks:

- `sea.summary.init`, `sea.summary.step`: the invariant holds before the
  loop and is kept by an iteration that continues.
- `sea.loop.within` (after the memset): the 8 written bytes lie in the
  tile `[fp.lo, fp.lo + fp.len)`.
- `sea.loop.value` (at `sea.loop.next`): every byte of the tile holds
  `effect.value`.
- `sea.loop.tile` (at `sea.loop.next`): the next tile starts where this
  one ends, without unsigned wrap.
- `sea.loop.count` (at `sea.loop.exit`): `effect.count.0` equals the
  tile start of the exiting state.

After the loop the memory is
`sea.box.set` over the initial memory: `value(e)` for `e` in
`[fp.lo(s0), count)`, and the claim is checked on it. The count is
symbolic (it depends on `n`), which needs `--seam` (or `--mem=lambda`).

### What the proof rests on

`unsat` proves the claim only together with the jobs that the manifest
lists under `rests_on`. `m.json` has, for the loop:

```json
"rules": [
  { "rule": "footprint", "status": "applied" },
  { "rests_on": [ { "check": "check-inb", "program": "fill" } ],
    "rule": "effect", "status": "applied" }
]
```

The effect rule rests on the bounds check of the same program: the
`sea.box.set` is only the loop's memory if its range stays in the
object. Each rule lists its own jobs: `distinct` and `effect` the bounds
check of the iteration program, a pair program (below) the iteration
program and both bounds checks. Run it:

```console
$ sea-vc obl.mlir --link=fill-defs.mlir --lower --seam --ackermannize=off --check-inb
...
check-inb.part: 0 id=0 at=fill.mlir:23:11 result=unsat status=0 ...
check-inb.part: 1 id=1 at=fill.mlir:26:5 result=unsat status=0 ...
...
check-inb.part: 9 id=9 at=fill.mlir:28:5 result=unsat status=0 ...
check-inb.part: 10 id=10 at=fill.mlir:36:9 result=unsat status=0 ...
check-inb.parts: total=11 unsat=11 sat=0 unknown=0 other=0 skipped=0 ...
check-inb.discharges: a-inb a-sep a-null a-nowrap under=addr0-is-null
result: unsat
```

One part per access: the memset (line 23), the eight loads of the value
assertion at `sea.loop.next` (line 26), the `sea.box.set` at the exit
(line 28), and the claim's load (line 36). The loop is proved when the
iteration program and every job under `rests_on` are `unsat`. The same
check also discharges the SeaM premises of the `--seam` run
([sea-vc checks](../agents/sea-vc/checks.md)).

## A wrong loop

Change the offset from `8 * i` to `8 + i` and save the result as
`fill-bad.mlir`:

```
    %off = sea.add %i, %k8 : i64
```

Run both stages on it:

```console
$ sea-opt --mlir-print-debuginfo --sea-stamp-block-ids --sea-summarize-loops='generate=inv effect=1 strip-markers=true manifest=m-bad.json' fill-bad.mlir -o obl-bad.mlir
$ sea-vc obl-bad.mlir --link=fill-defs.mlir --lower --seam
...
solver-answer: sat
nondet: site=0 callee=n width=64 value=4
nondet: site=4 callee=sea.summary.state width=64 value=1
replay: assert-failed
replay: assert-at: fill-bad.mlir:23:11
replay: assert-op: fill-bad.mlir:23:11 name=sea.loop.within
replay: assert-path: fill-bad.mlir:17:5
validate: checked=27 mismatches=0 dontcare=0
result: sat
```

`name=sea.loop.within` says which obligation failed. In the run shown, the
memset of the iteration with `i = 1` (`sea.summary.state`, the arbitrary state the
iteration starts from) writes the bytes `[9, 17)`, which leave its tile
`[8, 16)`.
The replay is exact on the obligation program. The state comes from the
invariant, not from a run, so for the source program a `sat` is a
state that the invariant allows; it is a run of the source only if that
state is reachable. A `sat` can also mean that the invariant or one of
the functions is wrong, not the loop.

### Confirm with a bounded run

`instrument-only=true` writes the source program with the rule
assertions in the loop body, without summarizing it. Unrolled, its
`sat` is a run of the source:

```console
$ sea-opt --mlir-print-debuginfo --sea-stamp-block-ids --sea-summarize-loops='generate=inv effect=1 instrument-only=true manifest=p-bad.json' fill-bad.mlir -o p-bad.mlir
$ sea-vc p-bad.mlir --link=fill-defs.mlir --lower --unroll=2
...
Warning: assert of constant false: the check fails whenever it is reached at loc("sea.loop.within"("fill-bad.mlir":23:11)) [fold.assert-false]
...
unroll: bound=2 copies=7 cuts=1 loops=1
assume.unroll-bound: cuts=1 bound=2
solver-answer: sat
nondet: site=0 callee=n width=64 value=1
replay: assert-failed
replay: assert-at: fill-bad.mlir:23:11
replay: assert-op: fill-bad.mlir:23:11 name=sea.loop.within
...
result: sat
```

In the run shown, `n = 1`: the first iteration writes at offset 8,
outside `[0, 8)`.
The lowering already folds that copy's assertion to false, which the
warning reports.

On the correct program the same bounded run, with a bound one past the
program's assumption `n <= 8` and the cut checked, agrees with the proof:

```console
$ sea-opt --mlir-print-debuginfo --sea-stamp-block-ids --sea-summarize-loops='generate=inv effect=1 instrument-only=true manifest=p.json' fill.mlir -o p.mlir
$ sea-vc p.mlir --link=fill-defs.mlir --lower --unroll=9 --unroll-check-cuts
...
unroll: bound=9 copies=21 cuts=1 loops=1
...
unroll-cuts: unreachable cuts=1 reached=0
result: unsat
```

## Write-once: the pair program

The pair rule claims that no byte is written by two different iterations.
It adds a second program, the pair program: two copies of the iteration
from two arbitrary states A and B that satisfy the invariant, with
`rank(A) < rank(B)`. Copy A marks the bytes it writes; copy B asserts
that the bytes it writes are unmarked (`sea.pair.disjoint`). The
iteration program asserts that `rank` grows by at least one per
iteration (`sea.loop.rank`). Here `rank` is the counter `i`.

```console
$ sea-opt --mlir-print-debuginfo --sea-stamp-block-ids --sea-summarize-loops='generate=inv effect=1 pair=1 strip-markers=true manifest=mp.json' fill.mlir -o obl-pair.mlir
```

`obl-pair.mlir` now has two programs, `@fill` and `@fill.pair.1`, and
declares `@fill.loop.1.rank` besides the effect's functions. The pair
program's manifest entry (`kind: pair`) says what its answer rests on:

```json
"rests_on": [
  { "asserts": "all", "program": "fill",
    "assumed": [ "sea.loop.within", "sea.loop.tile", "sea.loop.rank", "sea.loop.count" ],
    "dropped": [ "sea.loop.value" ] },
  { "check": "check-inb", "program": "fill" },
  { "check": "check-inb", "program": "fill.pair.1" }
]
```

(abridged: each assumed and dropped assertion is listed with its `at`
and `at_name`). The pair program assumes the iteration's other
assertions, so its `unsat` counts only with the iteration program's
`unsat` and both bounds checks. Run all four:

```console
$ sea-vc obl-pair.mlir --link=fill-defs.mlir --lower --seam --program=fill
...
result: unsat
$ sea-vc obl-pair.mlir --link=fill-defs.mlir --lower --seam --program=fill.pair.1
...
result: unsat
$ sea-vc obl-pair.mlir --link=fill-defs.mlir --lower --seam --program=fill --ackermannize=off --check-inb
...
check-inb.parts: total=11 unsat=11 sat=0 unknown=0 other=0 skipped=0 ...
result: unsat
$ sea-vc obl-pair.mlir --link=fill-defs.mlir --lower --seam --program=fill.pair.1 --ackermannize=off --check-inb
...
check-inb.parts: total=2 unsat=2 sat=0 unknown=0 other=0 skipped=0 ...
result: unsat
```

A `sat` of the pair program is a pair of states that the invariant
allows and whose writes overlap. With `instrument-only=true`, `pair`
adds the write-once claim `sea.loop.once` to the loop itself (a shadow
memory in the loop state), and an unrolled run of that program confirms
the overlap on a real run.

The pair rule needs no footprint functions, but its write offsets must
still be functions of the loop state and inputs
(`summarize.write-not-state` refuses an offset read from memory).

## Two loops

Two loops in sequence, where the second starts from the memory the first
leaves, are named together as `<h1>+<h2>`:

- `effect=<h1>+<h2>`: the loops write interleaved tiles: in round `r`,
  the tile of the first loop, then the tile of the second, then the
  first loop's tile of round `r + 1`. Each loop gets `tile.lo` and
  `tile.len` over the round number and the inputs, a `rank` that numbers
  its iterations exactly (`sea.loop.rank.init`, `sea.loop.rank.step`),
  and `trips.0`, the common trip count (`sea.loop.trips`). Adjacency of
  the tiles is checked at the first loop's `sea.loop.next`
  (`sea.loop.adjacent`). One `effect.value` serves both loops. The
  memory after the second loop is one `sea.box.set`. Both loops must
  write from one base pointer defined before the first loop and take
  the same integer inputs.
- `pair=<h1>+<h2>`: the pair program `@<program>.pair.<h1>.<h2>` runs an
  iteration of the first loop and one of the second and asserts that
  their writes are disjoint. No rank is needed.

The tests `test/VC/loop-rules-effect2.test` and
`test/VC/loop-rules-pair2.test` in the repository carry complete
examples with their side files.

## What this rests on

The rules are derived from theorems stated in
[LoopWriteRules.md](https://github.com/seahorn/sea-mlir/blob/main/docs/design/LoopWriteRules.md);
[Formal developments](../trust/formal.md) says where the proved ones
are. Proved in sea-bed: the memory at the exit of one effect loop
(Lemma E, `tile_effect`), the disjointness of the updates of one
iteration that `distinct` checks (Theorem D, `distinct_of_ghost`), and
the memory after two effect loops with the trip counts read at their
exits (Theorem E-k for two loops, `two_loop_effect_count`). Not proved
yet: footprint (Theorem F), the program-level refinement of the effect
program (Theorem E), and pair for one and for two loops (Theorems P and
P2). The C++ code that applies the rules is not proved; randomized
oracles compare it with sampled runs
(`test/Transforms/loop-effect-random.test`, `loop-pair-random.test`,
`loop-pair2-random.test`, `loop-effect2-random.test`).

## Common refusals

Refusals are errors: a rule names its loop, so a refused rule would leave
a requested obligation unmade. The pass still writes the manifest, with
the loop marked `refused`.

| kind | cause | what to do |
|---|---|---|
| `summarize.rules-two-stage` | a rule without `strip-markers=true manifest=<file>` | add both (`instrument-only` needs `manifest=` only) |
| `summarize.rule-head` | the head id names no loop (no block ids, or a wrong id), or the loop has no summary and no `generate=` | add `--sea-stamp-block-ids` before the pass; read the id from `--sea-dump-loops=format=wto` |
| `summarize.manifest-no-debuginfo` | text output without locations | add `--mlir-print-debuginfo` (or `--emit-bytecode`) |
| `call.undefined` (sea-vc) | a declared function without a definition | pass the side file with `--link` and define every declaration with its exact signature |
| `vc.box-set-symbolic` (sea-vc) | the effect's count is symbolic | run with `--seam` or `--mem=lambda` |
| `summarize.effect-write-op` | an effect loop writes with something other than a constant-length `sea.memset` | the effect rule covers constant-length memsets only; use `footprint` or `pair` |
| `summarize.effect-exit-writes` | an exit passes a memory written in the exiting iteration | put the exit test before the iteration's writes |
| `summarize.write-not-state` | a write offset or length that is not a function of the head's arguments | `distinct`, `effect` and `pair` need offsets computed from the state and inputs |
| `summarize.write-memory-kind` | the written memory is not a byte memory indexed by `!sea.ptr<64>` | |
| `summarize.mem-pointer-pieces`, `summarize.mem-tracked` | the program stores pointers into memory, or uses modification tracking | summaries do not cover these yet |

## Further reading

- [LoopWriteRules.md](https://github.com/seahorn/sea-mlir/blob/main/docs/design/LoopWriteRules.md) (in the repository):
  the rules, the theorems behind them, and every refusal (section 4.4).
- [PureLoops.md](https://github.com/seahorn/sea-mlir/blob/main/docs/design/PureLoops.md) (in the repository): `sea.loop`,
  summaries, and "Summaries in two stages".
- [sea-vc unroll](../agents/sea-vc/unroll.md): every summary and rule
  option and output line in one reference paragraph.
- [Loops file](../reference/loops-file.md): head ids and per-loop bounds.
- `sea-vc --agent=loop-rules`, `sea-vc --agent=unroll`,
  `sea-vc --agent=checks`.
