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
| `effect-mask=<h>` | as `effect`, for tiles with gaps (rows of a pitched block): the iteration writes only the offsets `effect.mask` selects; the memory after the loop holds `value(e)` there and `effect.gap(e)` elsewhere in the range, which the gaps must hold before the loop | as `effect`, and `effect.mask`, `effect.gap` |
| `pair=<h>` | no byte is written by two different iterations | `rank` |
| `effect=<h1>+<h2>` | two loops in sequence write interleaved tiles; the memory after the second is one `sea.box.set` | per loop `tile.lo`, `tile.len`, `rank`, `trips.0`; one `effect.value` |
| `pair=<h1>+<h2>` | no byte is written by an iteration of each of two loops in sequence | none |

`<h>` is the loop's name: its head id, or the name the program gives it
([Names that survive edits and mutants](#names-that-survive-edits-and-mutants));
`<h>@<k>` also names the memory the rules
are about, state component `k`, when the loop writes more than one
([A loop that writes two memories](#a-loop-that-writes-two-memories)).
A function is named
`@<program>.loop.<head>.<role>`; `generate=inv` adds `@<program>.loop.<head>.inv`,
the loop's invariant, which you define too. Rules combine, for example
`effect=1 pair=1`; `effect` and `effect-mask` include `footprint`.

## What a rule reduces to

The templates below show, in C-like pseudocode, the programs that a rule
turns a loop into: the program `sea-vc` checks, and any further program
the proof rests on. The running example is one loop:

```c
// state s = (i, m): the counter and the memory, from (i0, m0)
// inputs x = (n, a): read-only, a is the base pointer
for (i = i0; cond(i, x); i = step(i, x))
  memset(a + o(i, x), c, L);    // writes L bytes at offset o(i, x) from a
claim(i, m);                    // the rest of the program
```

The loop's head is where `cond` is tested; the loop leaves through exit
0, which passes the state `(i, m)` to the rest of the program.

### Reading the templates

- `nondet()`: an arbitrary value. `i = nondet(); m = nondet();` starts
  from an arbitrary state: any counter, any memory.
- `assume(e)`: only the runs where `e` holds count. `assume(false)`
  blocks the path: nothing after it is checked.
- `assert(e)`: a check, labelled in a comment with its sea name. A
  failing assert is a `sat` answer, and the replay names it.
- `return;`: the run ends here (`sea.halt`); it is not blocked, and every
  assert before it was checked.
- `m[p]`: the byte of memory `m` at pointer `p`. `memset` writes the
  current memory `m`.
- `box_set(m0, p, k, value)`: the memory `m0` with the byte at `p + t`
  set to `value(d + t, x)` for every `t < k`, where `d` is the offset of
  `p` from `a`; every other byte unchanged.
- `G`, `D`, `W`: ghost memories (shadow memories). `zero()` is one with
  every byte 0. `mark(G, p, k)` sets the `k` bytes from `p` to 1;
  `unmarked(G, p, k)` says that all `k` bytes from `p` are 0. A ghost
  memory is not program memory: its accesses get no bounds checks.
- `Inv`, `fp_lo`, `fp_len`, `value`, `count_0`, `rank`, `tile_lo`,
  `tile_len`, `trips`: the functions you define in the side file
  (`@<program>.loop.<head>.inv`, `.fp.lo`, `.fp.len`, `.effect.value`,
  `.effect.count.0`, `.rank`, `.tile.lo`, `.tile.len`, `.trips.0`). A
  call passes the integer and float components only: `fp_lo(i, x)` is
  `fp_lo(i, n)`; memories and pointers are left out. With two loops, a
  suffix `1` or `2` names the loop: `tile_lo1` is
  `@<program>.loop.<h1>.tile.lo`, and `Inv1`, `cond1`, `o1` belong to
  L1.
- Comparisons of offsets, lengths and ranks are unsigned, and `+` and `-`
  wrap modulo 2^64.

### The loop summary

Every rule needs the loop's summary; all but instrument-only use it.
The obligation program (the
iteration program) checks the invariant and runs one iteration from an
arbitrary state:

```c
assert(Inv(i0, x));               // sea.summary.init
i = nondet(); m = nondet();       // arbitrary state (sea.summary.state)
assume(Inv(i, x));
if (cond(i, x)) {                 // the iteration continues
  memset(a + o(i, x), c, L);
  i = step(i, x);
  assert(Inv(i, x));              // sea.summary.step
  assume(false);                  // later iterations start from another arbitrary state
}
claim(i, m);                      // exit 0, from the arbitrary state
```

An exit with a post-condition `Post_0` checks it on the exit values `v`
and continues from fresh ones: `assert(Post_0(x, i0, v))`
(`sea.summary.exit`), then `v = nondet(); assume(Post_0(x, i0, v));`.
Without the rules, `m` after the loop is an arbitrary memory, so a claim
about the written bytes fails.
The rules add asserts to the loop body (the templates below show the
body) and, for `effect`, a memory after the loop.

### footprint

```c
for (i = i0; ; i = step(i, x)) {
  lo = fp_lo(i, x); len = fp_len(i, x);     // at the head, on the iteration's state
  if (!cond(i, x)) break;
  memset(a + o(i, x), c, L);
  assert(L == 0 ||                          // sea.loop.within, after each write
         (o(i, x) - lo <= len && L <= len - (o(i, x) - lo)));
}
```

The assert follows every write of the iteration, on the path that makes
it: each write lies in the tile `[lo, lo + len)` from `a`. The rule has
no premise of its own; under `--seam` the program's memory accesses
assume that they stay in their objects, so it rests on the bounds check
of the iteration program (`--check-inb`), as every rule does.

### distinct

```c
for (i = i0; cond(i, x); i = step(i, x)) {
  D = zero();                               // ghost, local to the iteration
  assert(unmarked(D, a + o(i, x), L));      // sea.loop.distinct, before each write
  mark(D, a + o(i, x), L);
  memset(a + o(i, x), c, L);
}
```

`D` starts at the top of the block that holds the writes, unmarked in
every iteration; it is not loop state. So distinct compares the writes
of one iteration with each other; with one write, as here, it always
holds. Writes of different iterations are the pair rule's. The rule rests on the bounds check
of the iteration program (`--check-inb`): a mark covers the bytes that
the check reads only if the write's offsets do not wrap, which the
write's bounds check gives.

### effect, one loop

```c
lo0 = fp_lo(i0, x);
assert(Inv(i0, x));                         // sea.summary.init
i = nondet(); m = nondet(); assume(Inv(i, x));
lo = fp_lo(i, x); len = fp_len(i, x);
if (cond(i, x)) {
  memset(a + o(i, x), c, L);
  assert(within(o(i, x), L, lo, len));      // sea.loop.within
  i = step(i, x);
  assert(forall t < len:                    // sea.loop.value
           m[a + lo + t] == value(lo + t, x));
  assert(fp_lo(i, x) == lo + len            // sea.loop.tile
         && lo + len >= lo);
  assert(Inv(i, x));                        // sea.summary.step
  assume(false);
}
assert(count_0(x, i) == lo);                // sea.loop.count
m = box_set(m0, a + lo0, count_0(x, i) - lo0, value);
claim(i, m);
```

`within(...)` is the footprint test above. The value assert reads the
memory at the end of the iteration; the tile assert's second conjunct
says that the tiles do not wrap. After the exit the memory is not
arbitrary: it is the initial memory with `value` on the bytes from
`lo0` up to `count_0`. With a `Post_0`, `count_0` is computed on the
fresh exit values; the memory is never fresh. The rule takes memsets
(of any length, a loop input or a value of the body as well as a
constant) and stores of integers, and an exit that passes the memory of
the head (the exit test before the writes, as here).

`value` gives one byte. For a loop that stores words, it gives the byte
of the word at each offset, little-endian: with `*(uint32_t *)(a + 4 *
i) = w(i)`, `value(e) = (w(e / 4) >> (8 * (e % 4))) & 0xff`. The value
assert compares the tile byte by byte, so a loop that writes fewer bytes
than its tile (an `i16` store where the tile is 4 bytes) fails it: the
bytes left out hold whatever the memory held. A write past the tile
fails `sea.loop.within`, and a loop that stops an iteration early fails
`sea.loop.count` when the count says where the full loop would end.

The rule rests on a second job, the bounds check of the same program:

```c
// sea-vc --check-inb on the iteration program above: its asserts are
// dropped; a check that the access stays in its object stands before
// every memory access
assert(in_bounds(a + o(i, x), L));          // the memset
assert(in_bounds(a + lo + t, 1));           // each load of the value assert
assert(in_bounds(a + lo0, count_0(x, i) - lo0));  // the box_set
// ... and every access of the rest of the program
```

The `box_set` is the loop's memory only if its range lies in the
object; its own bounds check says so.

### effect with a mask: tiles with gaps

A loop over a pitched two-dimensional block writes rows of width `w` at
a pitch `P > w`, `R` rows per iteration. Its tile is the hull of those
rows, `[lo, lo + R * P)`; the bytes between the rows are not written,
so the value assert of `effect` fails there. `effect-mask=<h>` adds two
functions: `mask(e, x)`, true at the offsets the loop writes (for rows
from offset 0 at a pitch of 8, `(e & 7) < w`), and `gap(e, x)`, the byte
the other offsets hold before the loop.

```c
// as effect, one loop, with:
  memset(a + o(i, x), c, L);
  assert(within(o(i, x), L, lo, len));      // sea.loop.within
  assert(forall t < L: mask(o(i, x) + t, x));  // sea.loop.mask
  ...
  assert(forall t < len:                    // sea.loop.value
           !mask(lo + t, x) || m[a + lo + t] == value(lo + t, x));
  ...
assert(count_0(x, i) == lo);                // sea.loop.count
assert(forall t < count_0(x, i) - lo0:      // sea.loop.gap
         mask(lo0 + t, x) || m0[a + lo0 + t] == gap(lo0 + t, x));
m = box_set(m0, a + lo0, count_0(x, i) - lo0,
            e -> mask(e, x) ? value(e, x) : gap(e, x));
```

A write into a gap fails `sea.loop.mask` (it is inside the hull, so
`within` holds), a row one byte short fails `sea.loop.value`, and gaps
that do not hold `gap` before the loop fail `sea.loop.gap`. The gap
assert reads the loop's initial memory `m0` once, after the loop, over
the range the loop wrote: clear the block before the loop and declare
`gap` as 0, or, for a shadow memory rooted at `sea.mem.const 0 shadow`,
declare 0 and the assert holds. With `instrument-only` the mask and
value asserts are added, the gap assert is not (there is no box set).
The masked effect is for one loop; `effect-mask=<h1>+<h2>` is refused.
`test/VC/loop-rules-effect-masked.test` carries a complete example with
its side files.

### pair, one loop

The iteration program gets one more assert, at the end of a continuing
iteration:

```c
r = rank(i, x);                             // at the head
...
i = step(i, x);
assert(r < rank(i, x));                     // sea.loop.rank
```

The rule adds a second program, the pair program
`@<program>.pair.<head>`: two copies of the loop body, A and B, from two
arbitrary states.

```c
// the program up to the loop, its asserts assumed
i = nondet(); m = nondet(); assume(Inv(i, x));   // A (sea.pair.a.state)
ia = i;
G = zero();                                 // ghost: the bytes A writes
if (!cond(i, x)) assume(false);             // an exiting iteration has no later one
memset(a + o(i, x), c, L);
mark(G, a + o(i, x), L);                    // after each write
i = step(i, x);
// A's other asserts assumed: within, tile, rank, ...

i = nondet(); m = nondet(); assume(Inv(i, x));   // B (sea.pair.b.state)
assume(rank(ia, x) < rank(i, x));           // B is a later iteration
if (!cond(i, x)) return;
assert(unmarked(G, a + o(i, x), L));        // sea.pair.disjoint, before each write
memset(a + o(i, x), c, L);
return;                                     // B's other asserts assumed
```

Every assert of the pair program but `sea.pair.disjoint` is an assume
(an assert over a range, `sea.loop.value` and `sea.loop.distinct`, is
dropped). Its `unsat` counts only with the jobs under `rests_on`: the
iteration program (whose asserts it assumed), its bounds check, and the
bounds check of the pair program. A loop before the pair's loop is
summarized in the pair program, its asserts assumed too. The writes must
lie in one block that every continuing iteration passes, and no exit
may follow a write.

### effect over two loops

The two loops, L1 and then L2, write from one base `a` with the same
inputs `x`; L2 starts from L1's exit memory, and its initial state `j0`
is computed before L1.

```c
assert(rank1(i0, x) == 0);                  // sea.loop.rank.init
lo0 = tile_lo1(0, x);
assert(Inv1(i0, x));                        // sea.summary.init
i = nondet(); m = nondet(); assume(Inv1(i, x));   // L1's iteration
r = rank1(i, x); lo = tile_lo1(r, x); len = tile_len1(r, x);
if (cond1(i, x)) {
  memset(a + o1(i, x), c1, K1);
  assert(within(o1(i, x), K1, lo, len));    // sea.loop.within
  i = step1(i, x);
  assert(forall t < len:                    // sea.loop.value
           m[a + lo + t] == value(lo + t, x));
  assert(rank1(i, x) == r + 1 && r + 1 > r);     // sea.loop.rank.step
  lo2 = tile_lo2(r, x); len2 = tile_len2(r, x);
  assert(lo2 == lo + len && lo + len >= lo       // sea.loop.adjacent
         && tile_lo1(r + 1, x) == lo2 + len2 && lo2 + len2 >= lo2);
  assert(Inv1(i, x));                       // sea.summary.step
  assume(false);
}
assert(r == trips1(x, i));                  // sea.loop.trips, L1's exit
// between the loops
assert(rank2(j0, x) == 0);                  // sea.loop.rank.init
T = trips1(x, i); end = tile_lo1(T, x);
assert(Inv2(j0, x));                        // sea.summary.init
j = nondet(); m = nondet(); assume(Inv2(j, x));   // L2's iteration
r = rank2(j, x); lo = tile_lo2(r, x); len = tile_len2(r, x);
if (cond2(j, x)) {
  memset(a + o2(j, x), c2, K2);
  assert(within(o2(j, x), K2, lo, len));    // sea.loop.within
  j = step2(j, x);
  assert(forall t < len:                    // sea.loop.value
           m[a + lo + t] == value(lo + t, x));
  assert(rank2(j, x) == r + 1 && r + 1 > r);     // sea.loop.rank.step
  assert(Inv2(j, x));                       // sea.summary.step
  assume(false);
}
assert(r == trips2(x, j));                  // sea.loop.trips, L2's exit
m = box_set(m0, a + lo0, end - lo0, value);
assert(trips2(x, j) == T);                  // sea.loop.trips, after L2
claim(j, m);
```

The tiles lie in memory in round order: L1's tile of round `r`, L2's
right after it, then L1's tile of round `r + 1` (L1 still runs to its
end before L2 starts); the adjacency is checked in L1's iteration only, where
both loops' tiles are called at the same `r`. `rank` numbers the
iterations exactly (0 first, one more each time), so `r` is the round.
`trips1` and `trips2` are functions of each loop's exit values; the
assert after L2 says that both loops ran the same number of rounds. One
`value` serves both loops. Each loop has one exit, and like one loop the
rule rests on `--check-inb` of the program.

### pair over two loops

The pair program `@<program>.pair.<h1>.<h2>` runs an iteration of L1
and then one of L2; no rank is needed, since L2 runs after L1:

```c
// the program up to L1, its asserts assumed
i = nondet(); m = nondet(); assume(Inv1(i, x));  // A: an iteration of L1
G = zero();
if (cond1(i, x)) {
  memset(a + o1(i, x), c1, K1);
  mark(G, a + o1(i, x), K1);
  i = step1(i, x);
}
// A's next and A's exit both go to B
j = nondet(); m = nondet(); assume(Inv2(j, x2));  // B: an iteration of L2
if (!cond2(j, x2)) return;
assert(unmarked(G, a + o2(j, x2), K2));     // sea.pair.disjoint
memset(a + o2(j, x2), c2, K2);
return;
```

A's exit goes to B too: an L1 that writes before its exit test writes in
its last iteration as well. L2's inputs `x2` must be defined before L1;
L2's initial state may come from L1, since B starts from an arbitrary
state. `rests_on` is as for one loop.

### instrument-only: the loop for bounded runs

`instrument-only=true` writes the original program with the rules'
asserts in the loop body, as in the footprint and distinct templates,
and summarizes nothing. With `pair`, it adds the write-once claim:

```c
W = zero();                                 // ghost, part of the loop state
for (i = i0; cond(i, x); i = step(i, x)) {
  assert(unmarked(W, a + o(i, x), L));      // sea.loop.once, before each write
  mark(W, a + o(i, x), L);
  memset(a + o(i, x), c, L);
  // the other rules' asserts: within, value, tile, rank (count at the exit)
}
claim(i, m);
```

`sea-vc --unroll=k` checks this program on runs of up to `k` iterations,
so a `sat` is a real run that fails an assert: for `sea.loop.once`, a
byte written twice. For a pair of loops, `W` leaves L1 at its exit and
enters L2's state, so the claim covers both loops.

### Shadow written memories

The written memory `m` may also be a pointer-indexed shadow memory of
bytes (`!sea.mem<!sea.ptr<64>, i8>` made by `sea.mem.const ... shadow`
or `sea.mem.nondet ... shadow`): flags an application keeps beside its
data. A shadow memory has a byte at every (object, offset), whatever the
object's size, so its accesses get no bounds check. Its offsets do not
wrap: `memset(p, c, L)` writes the offsets `off(p)` to `off(p) + L - 1`
as integers, past 2^64 if need be, where `m[p + t]` reads `off(p) + t`
modulo 2^64; `off(p)` is the offset of `p` in its object. The templates
change in these places:

```c
// footprint: the write's offsets in the tile's, as integers
k0 = off(a + o(i, x)); t0 = off(a + lo);
assert(L == 0 ||                            // sea.loop.within, after each write
       (k0 >= t0 && k0 - t0 <= len && L <= len - (k0 - t0)));

// effect, one loop: the tile ends below offset 2^64
  i = step(i, x);
  assert(t0 == 0 || len < 0 - t0);          // sea.loop.nowrap, before the value assert
  assert(forall t < len: ...);              // sea.loop.value

// effect over two loops: in L1's iteration, both tiles of round r
  assert(nowrap(tile_lo1(r, x), tile_len1(r, x))
         && nowrap(tile_lo2(r, x), tile_len2(r, x)));   // sea.loop.nowrap

// pair: A and B start from arbitrary shadow memories
i = nondet(); m = nondet_shadow(); assume(Inv(i, x));
```

`nowrap(lo, len)` is the one-loop test on `t0 = off(a + lo)`. A tile
that ends at 2^64 fails it: the next writes wrap to offset 0, while
`box_set` would continue at 2^64. The bounds-check jobs go where nothing
needs them: each program (the iteration program and the pair program)
rests on its own `--check-inb` exactly when it accesses a data memory,
in the loop or anywhere else. A program whose only accesses are to
shadow memories rests on none, so `footprint`, `distinct` and `effect`
have `rests_on: []` and the pair program rests on the iteration
program's asserts alone. The `box_set` needs `--seam` or `--mem=lambda`, as for a
data memory. Shadow memories indexed by addresses, keyed, or of words
are refused, `summarize.write-memory-kind`. The tests
`test/VC/loop-rules-shadow.test` and `test/VC/loop-rules-shadow2.test`
carry the fill of this page and the two-loop example with a shadow flag
memory.

### What the templates leave out

The templates show one write and one exit, and no post-condition (as
`generate=inv` makes). With several writes in an iteration each gets
its asserts and marks, in order; with several exits each exit `j` gets
its own `count_j`. `within(...)` and `in_bounds(...)` are shorthands
for the footprint test and for the bounds check of `--check-inb`.
`o(i, x)` and `L` stand for the write's offset and length as the pass
computes them, from anything the body computes: the state, the inputs,
a nondet, a load ([Offsets from a table, a nondet or
memory](#offsets-from-a-table-a-nondet-or-memory)). The arbitrary state covers every state
component, the memory included; the functions see only its integer
components. Where the templates put a computation before the loop, they
follow the generated code; the order of such computations does not
change what is checked. The templates follow the generator; the tests
`test/Transforms/loop-rules-*.mlir` in the repository pin its exact
output.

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

### Names that survive edits and mutants

A head id is a position: a block added before the loop renumbers it, and
every function of the side file with it. The side file also names the
program, so a mutant `@fill_m3` of `@fill` would need a renamed copy.
Two things keep one side file valid for both.

Name the loop in the program. `sea.loop_name` on the branch that ends
the loop's head block replaces the head id in every name and option:

```mlir
  ^head(%i: i64, %m: !m, %n_: i64, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i64
    sea.cond_br %lt, ^body, ^out {sea.loop_name = "tiles"}
```

The functions are then `@fill.loop.tiles.inv`, `@fill.loop.tiles.fp.lo`,
and so on, and the rules take the name: `effect=tiles pair=tiles`. A
CFG program carries the name on its head's branch through
`sea-lift-loops`. A name is letters, digits and `_`, not starting with
a digit; two loops of one program with one name are refused
(`summarize.loop-name-clash`).

Give the mutant the side file's prefix. `side-prefix=<program>=<prefix>`
names the functions of `<program>` with `<prefix>` instead of the
program's name:

```text
sea-opt --mlir-print-debuginfo --sea-stamp-block-ids \
  --sea-summarize-loops='generate=inv effect=tiles side-prefix=fill_m3=fill strip-markers=true manifest=m3.json' \
  fill_m3.mlir -o obl-m3.mlir
sea-vc obl-m3.mlir --link=defs.mlir --lower --seam --program=fill_m3
```

The program keeps its name (`--program=fill_m3`, and its pair program
`@fill_m3.pair.tiles`); only the functions take the prefix. A function
the side file does not define is still an error in sea-vc
(`call.undefined`), so a prefix or name the side file does not define
fails; a side-file function bound to another loop is still checked by
its obligations. The
manifest records the loop's `name` and the program's `side_prefix`.
`test/VC/loop-summary-names.test` runs a program and two mutants on one
side file.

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
`fp.lo` and `fp.len` take the integer and float state and the integer
and float inputs `(i, n)`; `effect.value` takes the byte offset `e` and the inputs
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
this program, `@fill` here, the iteration program;
[template](#effect-one-loop)), and checks:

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
  { "rests_on": [ { "check": "check-inb", "program": "fill" } ],
    "rule": "footprint", "status": "applied" },
  { "rests_on": [ { "check": "check-inb", "program": "fill" } ],
    "rule": "effect", "status": "applied" }
]
```

The effect rule rests on the bounds check of the same program (the
second job of the [template](#effect-one-loop)): the
`sea.box.set` is only the loop's memory if its range stays in the
object. Each rule lists its own jobs: `footprint`, `distinct` and
`effect` the bounds check of the iteration program (for `footprint` the
A-INB premise of the `--seam` run alone), a pair program (below) the
iteration program and both bounds checks. Run it:

```console
$ sea-vc obl.mlir --link=fill-defs.mlir --lower --seam --ackermannize=off --check-inb
...
check-inb.range-fold: mode=on checks-folded=1 ...
...
check-inb.part: 0 id=0 at=fill.mlir:23:11 result=unsat status=0 ...
check-inb.part: 1 id=2 at=fill.mlir:26:5 result=unsat status=0 ...
...
check-inb.part: 8 id=9 at=fill.mlir:28:5 result=unsat status=0 ...
check-inb.part: 9 id=10 at=fill.mlir:36:9 result=unsat status=0 ...
check-inb.parts: total=10 unsat=10 sat=0 unknown=0 other=0 skipped=0 ...
check-inb.discharges: a-inb a-sep a-null a-nowrap under=addr0-is-null,range-fold
result: unsat
```

One check per access: the memset (line 23), the eight loads of the value
assertion at `sea.loop.next` (line 26), the `sea.box.set` at the exit
(line 28), and the claim's load (line 36). The job's range fold settles
the first load's check (id 1) with the memset's check as a fact, so it
has no part, and the answer rests on that fold (`range-fold` in
`under=`, [checked by its own job](../design/CheckInb.md#range-fold)). The loop is proved when the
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
print: loop.1.init.0 = 0 : ui64
print: loop.1.in.0 = 4 : ui64
print.object: stack.1 kind=stack size=64 at=fill-bad.mlir:11:8 base=0xbfffff80
print: loop.1.in.1 = &stack.1[0]
print: loop.1.state.0 = 1 : ui64
validate: checked=27 mismatches=0 dontcare=0
result: sat
```

`name=sea.loop.within` says which obligation failed. The `print:` lines
are the pass's: the values of loop `1` that the obligations read, `init`
the state the loop starts with, `in` its inputs, `state` the arbitrary
state the iteration starts from, and, when the run gets that far,
`next` the state `loop.next` passes and `exit.<j>` the values of an
exit. Each value is named by its block argument's location name
(`^head(%i: i64 loc("i"), ...)` gives `loop.1.state.i`), else by its
position; only integer, address, pointer and struct values are
printed (not memories). In the run shown, the memset of the
iteration with `i = 1` (`loop.1.state.0`) writes the bytes `[9, 17)`,
which leave its tile `[8, 16)`.
The replay is exact on the obligation program. The state comes from the
invariant, not from a run, so for the source program a `sat` is a
state that the invariant allows; it is a run of the source only if that
state is reachable. A `sat` can also mean that the invariant or one of
the functions is wrong, not the loop.

### Confirm with a bounded run

`instrument-only=true` writes the source program with the rule
assertions in the loop body, without summarizing it
([template](#instrument-only-the-loop-for-bounded-runs)). Unrolled, its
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

Under `--seam`, unrolling one past the bound prints `vc.seam-out-of-object`
warnings for the last body copy. That copy cannot run: it needs `n > 8`, and
its only successor is the cut, which is unreachable. The warning is static
and does not check reachability. `--check-inb` with `--unroll-check-cuts`
discharges the in-bounds premise (A-INB) for every run. The explanation is in
[LoopWriteRules.md](../design/LoopWriteRules.md), section 9, item 5 (effect,
one loop).

## Write-once: the pair program

The pair rule claims that no byte is written by two different iterations.
It adds a second program, the pair program: two copies of the iteration
from two arbitrary states A and B that satisfy the invariant, with
`rank(A) < rank(B)`. Copy A marks the bytes it writes; copy B asserts
that the bytes it writes are unmarked (`sea.pair.disjoint`). The
iteration program asserts that `rank` grows by at least one per
iteration (`sea.loop.rank`). Here `rank` is the counter `i`. The
[template](#pair-one-loop) shows both programs.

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

The pair rule needs no footprint functions, and its write offsets may
come from anything the body computes, as for the other rules (next
sections).

A loop with many writes per iteration (dozens to hundreds of stores or
memsets per iteration, as an unrolled or vectorized body has) should use
`--merge-witnesses` on the `sea-vc` runs of the iteration program and
the pair program. Each write's assertion holds a claim over its bytes (a
`sea.box.all`), and each claim gets its own index when it is lowered. In
the pair program, every claim of copy B reads the marks that copy A's
chain of writes made, so each claim's read meets each write's range
test: with K claims and m writes, K x m range tests, a query that grows
quadratically. `--merge-witnesses` gives the claims one shared index, so
every read is the same term and the range tests are m in total; the
answer is the same ([Quantified claims](quantifiers.md#many-claims-over-one-memory-merge-witnesses)).
The option stays off by default; the jobs that assume or drop assertions
(`--split-asserts`, `--check-inb`) run without it.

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
  the same integer and float inputs
  ([template](#effect-over-two-loops)).
- `pair=<h1>+<h2>`: the pair program `@<program>.pair.<h1>.<h2>` runs an
  iteration of the first loop and one of the second and asserts that
  their writes are disjoint. No rank is needed
  ([template](#pair-over-two-loops)).

The tests `test/VC/loop-rules-effect2.test` and
`test/VC/loop-rules-pair2.test` in the repository carry complete
examples with their side files.

## Offsets from a table, a nondet or memory

A write's offset need not be a function of the loop state. Every rule
takes offsets the body loads from a table, draws from a nondet, or reads
from memory: the theorems behind the rules hold for every state, every
nondet value and every memory of an iteration, and the obligation
programs check exactly that. What the source changes is whether the
checks can succeed. The manifest's `writes` lists, for each write,
`offset_sources` and `length_sources`:

- `state`, `invariant`: computed from state components and from `ins`
  operands;
- `nondet`: a nondet of the body. Its assumes are in the iteration
  program and in both copies of the pair program, so a choice such as
  "r < 2 picks which half of the tile goes first" proves as it is;
- `unwritten-memory`: a load from a memory the loop does not carry as
  state, usually an `ins` memory such as a read-only table. The loop's
  own table is read, so facts about it before the loop hold: state the
  table's contract as a `sea.box.all` assume before the loop and
  instantiate it at the loads with `sea-instantiate-assumes`;
- `state-memory`, `written-memory`: a load from a memory the loop
  carries as state, not written or written. The obligation programs
  start from an arbitrary state, so such an offset is arbitrary there:
  the rules apply and an unsat is still a proof, but an obligation may
  fail on a correct loop. The pass warns,
  `summarize.write-from-state-memory`. A counter kept in a stack cell is
  the usual cause: [Loops of a CFG program](#loops-of-a-cfg-program).

A table contract, tab[t] = 16 t for t < 4, in the program before the
loop:

```mlir
%all = sea.box.all (%t) = (0) to (%c4) {
  %k8 = sea.const 8 : i64
  %o = sea.mul %t, %k8 : i64
  %p = sea.ptr.add %tab, %o : !sea.ptr<64>, i64
  %v = sea.load %tm[%p] : !m -> i64
  %k16 = sea.const 16 : i64
  %w = sea.mul %t, %k16 : i64
  %eq = sea.icmp eq, %v, %w : i64
  sea.yield %eq
}
sea.assume %all
```

and the obligation program instantiated, `canonicalize` first (the pair
program hands the table's pointer to its copies of the body through
block arguments, which `canonicalize` folds, so the loads chain from the
table's object):

```console
$ sea-opt --mlir-print-debuginfo --sea-stamp-block-ids --sea-summarize-loops='generate=inv footprint=1 distinct=1 effect=1 pair=1 strip-markers=true manifest=table.json' table.mlir -o table.s.mlir
$ sea-opt --mlir-print-debuginfo --canonicalize --sea-instantiate-assumes='manifest=table.i.json' table.s.mlir -o table.obl.mlir
```

The test `test/VC/loop-rules-offset-source.test` in the repository
carries the three cases (a table, a nondet, a load of the written
memory), with a wrong write for each that fails at its assert.

## A loop that writes two memories

A rule makes claims about one memory. When the loop writes two memory
state components, say the tile's marks and a scratch buffer, the rules
refuse the loop (`summarize.write-memories`) until you name the memory
the claims are about: append `@<k>`, its state component index (after sea-lift-loops drops
trivial head arguments; read the head's arguments in the lifted
program), to the head id in a rule option:

```console
$ sea-opt --mlir-print-debuginfo --sea-stamp-block-ids --sea-summarize-loops='generate=inv footprint=1@1 distinct=1@1 effect=1@1 pair=1@1 strip-markers=true manifest=marks.json' marks.mlir -o marks.s.mlir
```

Every other memory component is then ordinary loop state: the rules
check and mark the claimed memory's writes only, and the summary gives
the other memories arbitrary values, as it does for any state (after the
loop too: a claim after the loop about the scratch buffer needs its own
rule or fails as `summary-cex`). For two loops each head carries its own
index, `pair=1@2+5@1`. A loop has one claimed memory: name it in one
option or repeat the same index; two different indices for one loop are
an error (`summarize.rule-memory`), as is an index that is not a memory
state component. The manifest's `writes` records the choice: `memory`
(the index), `memory_by` (`option`, or `writes` for the one written
memory of an unnamed loop) and `other_written` (the other memories the
loop writes).

For `effect=<h1>+<h2>`, the second loop must start from the first
loop's claimed memory and from values computed before the first loop:
its other memories may not come from the first loop
(`summarize.pair-operands`). `pair=<h1>+<h2>` has no such restriction.

The test `test/VC/loop-rules-claimed-memory.test` in the repository
proves all four rules on a loop that marks tiles and keeps a counter in
a private memory, and the two-loop rules on two such loops, with a
mutant of the marks failing at its assert and a mutant of the counter
memory changing no verdict.

## Loops of a CFG program

The rules take `sea.loop`s. A program in CFG form (a loop of branches,
as SeaHorn exports it) gets them from `sea-lift-loops`, which needs the
program in sea form and loop-closed:

```console
$ sea-opt --mlir-print-debuginfo --sea-promote-allocas --sea-lower-seaimp --canonicalize --sea-lcssa --sea-lift-loops --sea-stamp-block-ids --sea-summarize-loops='generate=inv footprint=1 distinct=1 pair=1 strip-markers=true manifest=m.json' prog.mlir -o obl.mlir
```

- `sea-promote-allocas` turns stack cells that are only loaded and stored
  whole, at constant offsets, into variables (one per slot), and
  `sea-lower-seaimp` makes them SSA values. A loop counter kept in such a
  cell becomes an integer state component of the lifted loop. Without it
  the counter's stores are writes of the loop to a second object, and the
  rules refuse the loop (`summarize.write-base`), or its offsets are loads
  from memory the loop writes: the rules apply but the iteration program
  reads an arbitrary counter (warning `summarize.write-from-state-memory`).
  The pass prints `promote: program=<p> objects=<n> promoted=<p>
  kept=<k> slots=<s>` and a `promote.kept:` line per reason. A cell it
  keeps in memory gets a warning `promote.kept-<reason>`, unless the
  reason only says it is an array (docs/design/PromoteAllocas.md lists
  the reasons). A buffer through which the loop itself writes with a
  memset, or at offsets that are not constants (the tile's buffer),
  stays without a warning: `range-op` / `symbolic-offset`, counted
  (`--log=promote.kept-array:2` names each).
- `sea-isolate-allocas` (after `sea-promote-allocas`, before
  `sea-lower-seaimp`) moves a private stack array that the loop writes
  beside the memory your claims are about into a memory of its own. The
  loop then writes two memories; name the claimed one, `<h>@<k>`
  ([A loop that writes two memories](#a-loop-that-writes-two-memories)).
  An array written at offsets that are not constants (`a[i]` in the
  loop) needs `--sea-isolate-allocas=symbolic-offsets=true`; answers then
  rest on the program's `--check-inb` for those writes too, so run it. The
  pass prints `isolate: program=<p> objects=<n> isolated=<i> kept=<k>
  memories=<m> symbolic=<s>`, and an object it keeps gets a warning
  `isolate.kept-<reason>`, the array reasons a count only
  (docs/design/PromoteAllocas.md, section 6).
  `test/VC/isolate-allocas-loop-rules.test` is a complete example.
- Run `canonicalize` before `sea-lift-loops`: it removes the pointer
  arithmetic the promotion leaves without uses, and arguments of the head
  that nothing uses.
- A memory that the loop does not write, but that the CFG passes around
  the loop as an argument of the head (the back edge passes it back
  unchanged), is an input of the lifted loop: `sea-lift-loops` drops such
  arguments first (`canonicalize` keeps them when the loop reads them).
  Offsets the loop loads from that memory then read the memory before the
  loop, so a contract on it holds there. It stays loop state when, as an
  input of the outermost loop that contains the head and not the
  memory's definition, it would break the rule that a `sea.loop` reads
  an input memory and never updates it: a loop updates it without
  keeping the result, or an update of it runs before that loop on a path
  into it (an update on a path that never reaches the loop, such as an
  error branch, is fine). The log event `lift.loops` counts the dropped
  arguments (`trivial-args=<n>`).
- `sea-stamp-block-ids` runs after the lift: the head ids name the
  `sea.loop` ops. Read the id with `--sea-dump-loops=format=wto` on the
  lifted program.
- For `effect=<h1>+<h2>`, run `canonicalize` after `sea-lift-loops` too,
  before or after `sea-stamp-block-ids`: it folds the block that the
  lifter puts before the second loop into the first loop's exit block,
  which the chain check needs (`summarize.effect-loops-chain` otherwise).
- The generated functions take the lifted loop's integer and float
  state in the order of the head's arguments, then the integer and float
  inputs; the manifest's
  `functions` entry lists them.

The tests in the repository carry complete examples.
`test/VC/loop-rules-effect-lifted.test` lifts one loop and two loops and
proves their effect. `test/VC/promote-allocas-loop-rules.test` starts
from a counter cell that is the offset of a 32-byte tile and proves
footprint, distinct, pair and, with a claim after the loop, effect. Its
mutants: a short step fails the summary, an overlapping step fails the
pair program, a tile one byte short fails `sea.loop.value`.

## End-to-end recipe for a CFG program

The steps of the sections above, for one loop `<h>` of a program
`<p>` in CFG form, with the side file `defs.mlir` that defines the
generated functions:

```text
sea-opt --mlir-print-debuginfo --sea-promote-allocas [--sea-isolate-allocas=symbolic-offsets=true] \
  --sea-lower-seaimp --canonicalize --sea-lcssa --sea-lift-loops --sea-stamp-block-ids \
  --sea-summarize-loops='generate=inv footprint=<h> distinct=<h> effect=<h> pair=<h> strip-markers=true manifest=m.json' \
  prog.mlir -o obl.mlir
sea-opt --mlir-print-debuginfo --canonicalize --sea-instantiate-assumes='manifest=i.json' obl.mlir -o obl.mlir
sea-vc obl.mlir --link=defs.mlir --lower --seam --merge-witnesses --program=<p>
sea-vc obl.mlir --link=defs.mlir --lower --seam --merge-witnesses --program=<p>.pair.<h>
sea-vc obl.mlir --link=defs.mlir --lower --seam --ackermannize=off --check-inb --program=<p>
sea-vc obl.mlir --link=defs.mlir --lower --seam --ackermannize=off --check-inb --program=<p>.pair.<h>
```

- The first command makes the obligation program: the iteration program
  `@<p>` and the pair program `@<p>.pair.<h>`. `sea-isolate-allocas` is
  for a loop that also writes a private stack array; `effect=<h>` needs
  a loop whose exits pass the written memory on (a claim after the loop
  reads it); drop the rules you do not claim.
- The second turns a contract on an input memory, a `sea.box.all`
  assumption such as a table the loop reads, into instances
  (docs/design/LoopWriteRules.md, section 5.6); `i.json` says whether
  each is complete. A program without such an assumption passes through
  unchanged.
- The next two prove the iteration program and the pair program,
  `--merge-witnesses` for many writes per iteration (the pair section
  above says why). The last two are the bounds checks in the pair
  program's `rests_on` (the manifest lists them, with the asserts of
  `@<p>` that the pair program assumes).
- On `sat`, rerun the failing program without `--merge-witnesses` and
  with `--split-asserts`: one line per assertion, so every failing
  obligation is listed, not only the first one the model fails.
- For a control with a mutant that breaks write-once (two iterations
  that write a common byte), run `pair=<h>` alone: the functions of the
  other rules, written for the correct loop, may make the mutant's
  iteration program fail first, and the pair program assumes that
  program's assertions; alone, the pair program's `sat` is the control's
  answer.

`test/Docs/loop-rules.test` runs these commands on the program of
[Loops of a CFG program](#loops-of-a-cfg-program), without `effect`
(that program reads nothing after its loop).

## What this rests on

The rules are derived from theorems stated in
[LoopWriteRules.md](https://github.com/seahorn/sea-mlir/blob/main/docs/design/LoopWriteRules.md);
[Formal developments](../trust/formal.md) says where the proved ones
are. Proved in sea-bed: the memory at the exit of one effect loop
(Lemma E, `tile_effect`), the disjointness of the updates of one
iteration that `distinct` checks (Theorem D, `distinct_of_ghost`), and
the memory after two effect loops with the trip counts read at their
exits (Theorem E-k for two loops, `two_loop_effect_count`), and the
memory at the exit of one loop with masked tiles (`masked_tile_effect`,
with the gap condition of the exit taken). Their forms
for shadow written memories (`tile_effect_shadow`,
`two_loop_effect_count_shadow`, `two_loop_effect_shadow`,
`masked_tile_effect_shadow`, `distinct_of_ghost_shadow`) are proved in
sea-bed too. Not proved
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
| `summarize.rule-head` | the head id names no loop (no block ids, or a wrong id) or two loops of one program, or the loop has no summary and no `generate=` | add `--sea-stamp-block-ids` before the pass; read the id from `--sea-dump-loops=format=wto` |
| `summarize.loop-name-clash` | two loops of one program with one name (a `sea.loop_name`, or a name equal to a head id) | give each loop its own name |
| `summarize.loop-name` | a `sea.loop_name` that is not letters, digits and `_` starting with a letter or `_` | rename it |
| `summarize.side-prefix` | `side-prefix=` names a program the module does not have, is not `<program>=<prefix>`, or gives one program two prefixes | |
| `summarize.manifest-no-debuginfo` | text output without locations | add `--mlir-print-debuginfo` (or `--emit-bytecode`) |
| `call.undefined` (sea-vc) | a declared function without a definition | pass the side file with `--link` and define every declaration with its exact signature |
| `vc.box-set-symbolic` (sea-vc) | the effect's count is symbolic | run with `--seam` or `--mem=lambda` |
| `summarize.effect-write-op` | an effect loop writes with something other than a `sea.memset` or a `sea.store` of an integer (a memmove, memhavoc, `sea.mem.fill`, `sea.box.set`, a pointer store) | the effect rule covers memsets and integer stores only; use `footprint` or `pair` |
| `summarize.effect-exit-writes` | an exit passes a memory written in the exiting iteration | put the exit test before the iteration's writes |
| `summarize.effect-mask-loops` | `effect-mask=<h1>+<h2>` | the masked effect is for one loop |
| `summarize.write-memories` | the loop writes two memory state components | name the one the rules are about, `<h>@<k>`: [A loop that writes two memories](#a-loop-that-writes-two-memories) |
| `summarize.rule-memory` | `<h>@<k>` with `k` not the index of a memory state component, or two indices for one loop | read the head's arguments (state first, then inputs) in the lifted program |
| `summarize.write-from-state-memory` (a warning) | a write offset or length read from a memory the loop carries as state; the rules apply, but the offset is arbitrary in the obligation programs | a counter in a stack cell: [Loops of a CFG program](#loops-of-a-cfg-program) |
| `summarize.write-base` | the loop writes through two `ins` pointers (for a CFG loop: often a counter kept in a stack cell, or a scratch array) | [Loops of a CFG program](#loops-of-a-cfg-program): `sea-promote-allocas` first, `sea-isolate-allocas` for an array |
| `summarize.write-memory-kind` | the written memory is not a byte memory (data or shadow) indexed by `!sea.ptr<64>` | |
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
