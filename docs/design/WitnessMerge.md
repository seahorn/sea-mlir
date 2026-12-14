# Witness merging: sea-merge-witnesses

`sea-merge-witnesses` (`lib/Transforms/MergeWitnesses.cpp`) and the witness
form of `sea-lower-box-all` (`lib/Transforms/LowerBoxAll.cpp`, option
`witness`), run by `sea-vc --lower --merge-witnesses`. Tests:
`test/Transforms/merge-witnesses.mlir`,
`test/Transforms/lower-box-all-witness.mlir`, `test/VC/merge-witnesses.mlir`.

Status: implemented. Off by default (see "Default").

## Why

`sea-lower-box-all` replaces each claim `sea.box.all` by its body at one
nondet index t ([BoxAll.md](BoxAll.md)). A program with K claims gets K
independent indices. When the claims read a memory that m writes have
updated (the pair program of `sea-summarize-loops`: each write of copy B
reads the marks of copy A's writes, [LoopWriteRules.md](LoopWriteRules.md)),
each read `G[q_k + t_k]` meets each write's range test: K x m range tests,
each with its own subtraction and comparison. With K = m = 256 that query
had a DAG of 144483 nodes and z3 did not decide it in 300 s (17 GB).

The indices are witnesses: an index only chooses where a claim is checked.
One shared index c, and per claim the index `c - off_k` (with `q_k = b +
off_k`), makes every read `G[b + c]`: one read term, m range tests in
total. The same query: 11107 nodes, unsat, z3 solve time 2.6 s (wall
3.3 s for the whole sea-vc run), 183 MB peak RSS.

## Program model and theorem

The statement is the one of the formal (shallow) model; the pass's
conditions below establish its hypotheses.

Model. A program is a list of steps run in order on a state. A step is

- an *action*: a function of the state only (it never reads a witness);
  it may block (an assume that is false) or update the state; or
- an *assert*: a pure condition φ(state, witnesses), which may read
  witnesses. Loads that depend on a witness are part of φ: total reads,
  never a failure of their own (in the VC loads are total; memory errors
  exist only as explicit inserted asserts).

Witnesses are input sites, distinct from each other and from the merged
site c; actions ignore every witness site and c. A run fails at the
first assert whose φ is 0 (first-failure semantics); a program *fails*
from an initial state if some run from it fails, and is *safe* if none
does.

Hypotheses.

- (H1, distinct sites) the merged witnesses w_1, ..., w_K have distinct
  sites, and c is a fresh one;
- (H2, OneWitness) each assert reads at most one of w_1, ..., w_K.
  Necessary: with `assert(x1 = x2)` the original fails (x1 = 0, x2 = 1)
  and the merged program `assert(c = c)` cannot;
- (H3, re-index) member k reads `f_k(c)` with a right inverse g_k,
  `f_k(g_k(v)) = v`; for `f_k(c) = c - off_k`, `g_k(v) = v + off_k`
  (off_k computed by actions, so independent of every witness).

Results (per initial state).

- The merged program fails iff the original fails; it is safe iff the
  original is safe.
- Every run of the merged program is a run of the original (each w_k set
  to f_k(c)).
- For every run of the original there is a merged oracle, differing
  only at the merged site, that fails no later than the original's first
  failing assert: c = g_k(value of w_k) for the w_k that assert reads.
- An assume (an action) that reads a witness breaks it: there is a
  counterexample. So the pass refuses any witness whose cone reaches an
  assume.
- Nondets on mutually exclusive paths may share one site for any use
  (proved exact as well; not implemented, see "Open").

Not covered: witnesses inside loops (a nondet run more than once per
run). The VC's programs are loop-free; the pass merges nothing in a
program whose CFG has a cycle (counter `cyclic=1`). Mixed widths: the
pass merges per type.

Which assert fails first may differ: the oracle fails *no later* than
the original. A counterexample of the merged program is replayed on it
(`replay: assert-at` names the assert it fails); on the original the same
inputs may fail another assert ("Which assert fails").

## How the pass meets the hypotheses

Let w be a `sea.nondet` of integer type T. Its forward cone C(w) is the
least set of values that contains w and

- the results of an op with an operand in C(w), if the op has no memory
  effect, no region and no successor (a pure value op), or is `sea.load`
  (any operand: a total read; its memory or address may be in C(w));
- the block argument a `sea.br` / `sea.cond_br` passes a value of C(w) to
  (as a successor operand; not the condition).

w is a *witness* iff every use of a value of C(w) by an op outside those
rules is the condition of a `sea.assert`. So no value of C(w) reaches an
assume, a branch condition, a store or other memory update, a call, an
allocation, a strong print, or any other effect; and no op of C(w)
carries a no-wrap promise (`nsw` / `nuw`, a flagged `sea.ptr.index`):
`sea-wrap-flags` would turn a promise into an assume or an assert of its
own. In the model's terms: every op outside the cones is an action that
does not read w, and the cone ops are part of an assert's φ.

Obligations (H2). The condition of each assert, split at i1 `sea.and`,
is a conjunction of leaves l_1, ..., l_n; `assert(and(a, b))` fails
exactly when `assert a; assert b` fails (first failure), so each leaf is
an assert of the model. The *obligations* of w are the leaves in C(w).
Witnesses of one type form classes, greedily in program order: a witness
joins the first class with which it shares no obligation. A class of two
or more gets one nondet c at the entry (fresh site, H1). H2 is then
checked again on each class, separately from the classing: no leaf in
the cones of two members (`sea-merge-witnesses.postcondition`
otherwise). A 2-dimensional box has two indices in one claim: never one
nondet.

### Re-index

A member w used as `ptr.add q, w`, with q a chain
`ptr.add(... ptr.add(b, o_1) ..., o_m)` (m >= 0) whose base b and offsets
o_i are outside every witness cone and whose offsets dominate w, is
re-indexed to a base p of its chain: the deepest pointer of the chain
(b, `ptr.add(b, o_1)`, ..., q) that the chains of every such member of
its class with the same b contain (the same SSA value). With q =
`ptr.add(... ptr.add(p, o_k) ..., o_m)` it gets `w := c - (o_k + ... +
o_m)`, and `ptr.add q, w` becomes `ptr.add p, c` (the same pointer:
offsets add modulo 2^n, `sea.ptr.add` keeps the object). This is H3 with
`f(c) = c - o_w`, `g(v) = v + o_w`. The base and offsets being outside
every cone makes o_w a value of the actions, independent of the members;
the plans are made on the program before any rewrite.

Why the deepest shared base, not b. Claims stated over a row base r =
`ptr.add(b, s)` (s = 512 * row, say) read `r + o_k + t`, and the writes
of the row are at `r + j`: the difference of the two addresses is `o_k +
t - j`, in which s cancels. Re-indexed to b, the read is `b + c` and the
difference `c - (s + j)`: s stays, one adder per write, and the claim's
bound reads `c - (s + o_k)`. Re-indexed to r, the read is `r + c` and s
cancels again. The members of a class still read one address term per
base p. A member alone with its b keeps its own address (`p = q`,
`w := c`). Bases are compared by SSA value: chains that recompute the
same row base separately (no CSE before the merge) share only b.

### Witness form of a box

The default one-index lowering assumes `t <u N`: the index reaches an
assume and is no witness. With `witness=true`, `sea-lower-box-all` puts
the bound into the claim:

    t_d = sea.nondet {sea.witness}
    out = OR_d (t_d >=u N_d)    (a dimension with a non-constant bound
                                 also ub_d <=u lo_d)
    claim = or(out, body(lo + step * t))

straight-line, no guard block. Exact with B'(t) = out(t) or B(t): A <=
B'(t) for every t (B' is 1 outside the box) and A = B'(t0) for some t0 (a
false index when A = 0; any t when A = 1; out is 1 for every t when the
box is empty). With the polarity rule of [BoxAll.md](BoxAll.md) the
program fails iff the original does. This is the implication form
`assert(t in box -> body(t))`: the body is evaluated outside the box too,
a value the claim ignores there (loads are total; see "Premises").

The mark `sea.witness` selects candidates only. The pass checks the cone
of each; a marked nondet whose cone reaches an assume is refused
(`refused-assume`), as any other.

## Assumed asserts and jobs

The theorem is about asserts. An assert turned into an assume makes its
witnesses reach an assume, and the merge is then not exact (merged, one
value must satisfy every assumed claim at once). So:

- `sea-split-asserts` refuses a merged program
  (`split-asserts.merged-witnesses`, from the program's
  `sea.merge_witnesses` counters, merged > 0). `sea-vc --split-asserts`
  lowers its program without the merge.
- `sea-vc` runs the merge only in the plain safety job: with
  `--split-asserts`, `--check-inb`, `--check-align`, `--check-ptr-index`,
  `--check-shadow-start`, `--range-fold=check`, `--ptr-companion=check`,
  `--seam-check-inb-premise` or `--reach` it is not run (warning
  `vc.merge-witnesses-job`). The check jobs drop the program's asserts and
  add checks of their own, which would sit on witness-dependent addresses
  without the range condition (a bounds, alignment or pointer-companion
  check at an index outside the box would fail spuriously; so would the
  in-object check of `--seam-check-inb-premise` on a merged load outside
  its box); `--reach` asks about
  reachability past asserts, for which the merge is not exact. The cut
  query of `--unroll-check-cuts` (the program's asserts assumed) gets no
  `--merge-witnesses`.
- Passes after the merge in the lowering (assume-fold, merge-asserts,
  canonicalize) are exact for the safety query of the merged program; the
  cone condition is needed at the merge only.

## Premises

Under `--seam` the rewrites rest on A-SEP / A-INB about the accesses of
the program, discharged by `--check-inb` on the program without the merge
(its own lowering: the default box form, every load inside its box). In
the merged program a load at `b + c` may lie outside the object for
claims whose box c misses. Such a claim is 1 whatever the load gives:
`c - o_k` outside the box means the address is outside the box's
addresses. Hypothesis (HYP, not proved here): SeaM's premise-dependent
rewrites change only the values of accesses that break the premise and
add no constraint, so those values do not reach the verdict. The pair
query above and the sat mutant of `test/VC/merge-witnesses.mlir` (replay
validated under `--seam`) are consistent with it.

## Which assert fails

The replay of a counterexample runs the merged program and names the
assert it fails. `--replay-original` runs the input program, which
evaluates each claim whole: on the same inputs it may fail an earlier
claim first (a box that is false at another index than the shared one).
That run is a counterexample of the original too: `match=other-assert`,
exit status unchanged, with `expected:` / `got:` lines, when the assert
the original fails holds a `sea.box.all` in its condition (merged or
not: the default one-index lowering can do the same). Any other
assert is `match=no`, exit 6: the oracle of a lowering bug stays.

Sites. The shared nondet has a fresh site (callee `witness.<k>`), which
the original program does not have; the box indices it replaces are not
in the original either. With `all=true` (standalone) a merged input nondet
of the original has no site in the merged program: `--replay-original`
reads it as 0, `unmapped` (undetermined). sea-vc merges marked nondets
only.

## Counters

On the program (`sea.merge_witnesses`) and in sea-vc's output:
`vc.merge-witnesses: candidates= merged= refused= [refused-<why>=]
reindexed= shared= unused= witnesses=` (candidates: nondets tried;
witnesses: those whose cone passed; unused: witnesses that reach no
assert; merged: witnesses replaced by a shared nondet; shared: the shared
nondets; reindexed: members whose address reads the shared nondet
directly (a member alone with its base, p = q, included); refused-assume
/ -branch / -control / -print / -flags / -effect / -nested, nested: a
nondet in a nested region such as a sea.loop body). A program with a CFG cycle gets
`cyclic=1 merged=0` only. `vc.box-all` gains `witness=` (the indices made
in witness form). Log tag `lower.merge-witnesses`.

## Measurements

Release build, z3 pin of the build, `--lower --seam`, one run each;
solve is z3's time (`solve-time`), RSS the whole sea-vc process.

The pair program of a loop with 256 writes per iteration (`--program=<p>.pair.1`):

| | DAG | result | solve | peak RSS |
|---|---|---|---|---|
| default | 144483 | unknown at 300 s | | 17 GB |
| --merge-witnesses | 11107 | unsat | 2.6 s | 183 MB |

Its iteration program (distinct rule; 257 claims):

| | DAG | result | solve | peak RSS |
|---|---|---|---|---|
| default | 80560 | unknown (memory limit 10 GB at 59 s) | | 9.3 GB |
| --merge-witnesses | 13232 | unsat | 1.6 s | 158 MB |

A synthetic loop with K memsets of 8 bytes per iteration (pair program;
`--box-all-expand=0` so that every claim is one box):

| K | DAG default | DAG merged | solve default | solve merged |
|---|---|---|---|---|
| 8 | 480 | 287 | | 0.07 s |
| 16 | 1136 | 495 | | 0.11 s |
| 32 | 3216 | 911 | 8.2 s | 0.34 s |
| 64 | 10448 | 1743 | 49.6 s | 0.66 s |
| 128 | 37200 | 3407 | unknown at 120 s | 1.7 s |

Linear in K merged, quadratic without. With the default expansion
(K <= 16 cells per claim expanded, no witness left) the solve times were
1.4 s, 5.7 s, 23.1 s at K = 32, 64, 128: expansion keeps the quadratic
shape.
A mutant with overlapping writes stays sat, replays (mismatches 0) and
`--replay-original` matches.

A synthetic row-base family: a tile of 64 rows of 1024 bytes, a
nondet row r, the row written by a box.set at r = obj + 1024 * r and 1024
one-byte memsets at r + j, 8 claims over [r + o_k, +8) (the program of
`test/VC/merge-witnesses.mlir` @rows, scaled). All three rows use
`--box-all-expand=0` and are single runs of z3 (the build's pin) on the
`--smt2` query: bit-blast expressions, conflicts, and z3's total-time:

| | bit-blast | conflicts | time |
|---|---|---|---|
| no merge | 330437 | 429 | 2.97 s |
| merged, re-indexed to obj | 466441 | 154 | 6.16 s |
| merged, re-indexed to r | 17528 | 135 | 0.21 s |

The shape of the K-memset family (`test/VC/merge-witnesses.mlir` @apart
at K = 32, 64, 128) gives a byte-identical `--smt2` query with either
rule: its claims share only the object base.

## Default

Off: a speed pass that clients turn on, measured on one application
family and a synthetic one. It is exact; turning it on by default is an
open choice.

`--merge-witnesses` sets `--box-all-expand=0` unless `--box-all-expand`
is given (an explicit value wins). Expansion makes a small constant claim
one check per cell at concrete addresses, which leaves no index to merge
and keeps the quadratic shape (the synthetic family above: 5.7 s expanded
against 0.66 s merged at K = 64). [BoxAll.md](BoxAll.md) measured
expansion as faster for one claim of few cells; give `--box-all-expand`
for such a program. A job that runs without the merge
(`vc.merge-witnesses-job`) keeps the expansion default.

## Open

- Nondets on mutually exclusive paths could share one nondet for any use
  (one runs per execution; exact in the formal model); not implemented.
- Row bases are matched by SSA value. A program that recomputes the same
  row base in each claim (the merge runs before CSE) is re-indexed to the
  object base and keeps s; matching bases by structure, or a CSE before
  the merge, is not implemented.
- Re-indexing of a member scaled by a step (`ptr.add q, t * s`): not a
  bijection for even s; only `t` itself as the offset is re-indexed.
- The premise hypothesis above, as a lemma of SeaM's rewrites.
