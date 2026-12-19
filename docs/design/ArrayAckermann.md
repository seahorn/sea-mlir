# Ackermann reduction of base arrays, as a logged step

Status: design and prototype. `sea-vc --simplify-ackermann` (hidden, needs
`--simplify-arrays`), `include/sea/Expr/FlatArrayAckermann.hh`, the log
step `ack` (`RewriteLog::ackermann`), its check in `utils/arena_arrays.py`
(`check_ack`) and `utils/arena-check.py` (`do_ack`, the claim at `q`).
Tests: `test/VC/simplify-ackermann.test`, `test/Expr/arena-check-ack.test`.
The Lean checker of sea-arena-lean checks the step (`sea-arena-elab`, then
`sea-arena-vcheck` on the elaborated log; `utils/sea-qfabv` runs them);
the lemmas it rests on are stated below.

## Where it fits

The flat array rules (`--simplify-arrays`, RewriteLog.md "Arrays") walk
every read down to a read of a base array. What is left of the arrays
after them is only `select(M, i)` with `M` an array constant (an initial
memory `nd.<site>`, a havoc): no store, no ite of arrays, no array
equality. On the inputs below this holds for every query (163 such reads
on 26 bench queries, 554 on 54 test/VC queries, no other array term).

Ackermann's reduction then removes the arrays: each read becomes a fresh
constant of the cell sort, and two reads whose indices may be equal must
have equal values. The query becomes bit-vector only, so it can go the
bit-vector path of the arena (and its LRAT certificate) with nothing of
the array theory left.

This is not the production lowering of Ackermann.md, which runs after the
solver boundary, takes premises (layout values, the stride rule, `--ack-own`)
and is not logged. The reduction here runs on the rewriter's output, before
the boundary, decides pairs only as the checker does, and is one step of
the rewrite log. With it on, the production lowering finds no array left.

## The step

For a query `a` and the base arrays `M_1..M_m` it reduces:

- each distinct read `S = select(M, i)` gets a cell; its index with the
  reads below it replaced is `J` (a read inside an index, `M[M[p] + 16]`,
  is replaced first: the reduction is bottom-up);
- two reads of one array whose `J`s are decided equal share one cell; else
  the cell is a fresh constant `V = ack.<M>.<k>`;
- `body` is `a` with every read replaced by its cell's `V`;
- for each pair of cells `c, d` of one array whose indices are not decided
  distinct, the lemma `not(J_c = J_d) or V_c = V_d` (`ptr-eq` for
  pointer-sorted indices);
- the result is `b = and(body, lemmas...)`, or `body` without lemmas.

Index decisions are `FlatArrayRules::decide`, the same test the checker
uses (`arena_arrays.decide`): the difference of the two erased indices as
a linear form mod 2^w; equal when it is 0, distinct when its constant is
not 0 mod 2^t (t the least trailing-zero count of the coefficients). A
`ptr-segment` below an index leaves the pair undecided. No premise and no
layout value: a pair the checker cannot decide keeps its lemma.

An array is kept (counted `ackred.kept`, warning `vc.ack-reduction-kept`)
when it occurs other than as the array of a read, its index sort is not a
bit-vector or pointer sort or its cell sort not a bit-vector sort, or the
query has a binder. None was kept on the inputs below.

### Why not an equivalence

The step is not a rewrite `a = b`: `b` has the fresh `V`, `a` has `M`, and
neither formula is a consequence of the other for all values of the
symbols. It is equisatisfiable, and more precisely

    exists M . a   <=>   exists V . b

for every value of the other symbols:

- (=>) given a value of `M` that satisfies `a`, set each `V` to `M` at the
  value of its read's index. By induction from the innermost read up, each
  `J` has the value of its read's index, so `body` has the value of `a`,
  and each lemma holds because `M` is a function.
- (<=) given values of `V` that satisfy `b`, let `M(x) = V_c` for a cell
  `c` whose `J_c` has the value `x` (any value elsewhere). This is a
  function: two cells with `J`s of equal value have equal `V`s, by their
  lemma, or because their pair was decided distinct and cannot have equal
  values. Reads that share a cell have `J`s decided equal. Then each read
  of `M` has the value of its `V` (again from the innermost up), and `a`
  has the value of `body`.

### How it enters the log

Options considered:

1. A query-level weak step, `ack`, from the root `a` to the root `b`, that
   the checker checks whole: the substitution, freshness, the lemmas, and
   the index decision of every pair without a lemma. One step; the log
   grows by the lemmas the query keeps.
2. Two phases: an equivalence step that conjoins the lemmas for all pairs
   over the reads (valid by congruence of `select`), then an abstraction
   step that only replaces reads by fresh constants when every pair has
   its lemma, then ordinary rewrites (class `lin`, `bool`, `ac(and)`)
   that drop the lemmas whose indices are distinct. The new trusted step
   is the smallest (no index reasoning), but the log holds all n(n-1)/2
   lemmas before the drops: 12332 pairs on test/VC against 1132 kept, and
   the drops are several steps each.

Recommended and prototyped: option 1. The index decision it needs is the
one the class `array` already trusts for read over write, so the step adds
no new kind of reasoning to the trusted base, only its use for pairs. The
log stays linear in the output.

The step (JSON line, after every `e` step):

```
{"t":"ack","a":A,"b":B,"body":Y,"arrays":[M..],"reads":[[S,V,J]..],
 "lemmas":[L..],"rule":"ackermann"}
```

It is a weak edge like drop-def's `w` (SolveEqs.md, "drop-def"): no union,
no patch, the final phase (an `e` step after it is `w.phase`), at most one
weak edge out of a class. Its hidden atoms are on both sides: the arrays
on the input side, the cell values on the output side. At `q` the claim is
then

    claim: exists hidden-out . output <=> exists hidden . input

with `hidden:` the arrays and `hidden-out:` the cells.

## What the Python checker checks

`check_ack` (utils/arena_arrays.py), only in a log with the layer arrays
(`ack.layer` otherwise):

- each `M` is an atom of an array sort, listed once; each `S` a `select`
  of a listed array, listed once; each `V` an atom of the cell sort; each
  `J` of the index sort (`ack.def`);
- reads sharing a `V` belong to one array and have indices decided equal
  (`ack.pair`);
- one walk over pairs from `(a, body)` and from each read's
  `(index, J)`: a listed read must meet its `V`; any other node must meet
  a node of the same head, sort and arity, and the walk goes on in the
  arguments; an array atom met outside a listed read is `ack.occurs`, any
  other difference `ack.shape`;
- `b` is `and(body, lemmas...)` in that order, or `body` (`ack.shape`);
- no `V` occurs in `a`, no `M` in `b` (`ack.occurs`);
- each lemma is `not(E) or F` or `E => F`, `F` an equation of the values
  of two cells of one array, `E` an equation (or `ptr-eq`) of their `J`s,
  either order, up to the log's classes (`ack.lemma`);
- every pair of cells of one array without a lemma has indices decided
  distinct (`ack.pair`);
- `a` has no users (`ack.used`).

At `q`, besides drop-def's checks, the output-side atoms are fresh (in no
input root and no premise) and belong to one root (in no other output
root); `q.hidden` otherwise. Output line `ackermann: steps= cells= pairs=
lemmas=`.

The cost is linear in the cones for the walks and quadratic in the cells
of one array for the pairs (each pair one linear difference). On the
inputs below the check of a whole log took at most 6.6 s, most under 1 s
(the largest array: 100 cells, 4950 pairs).

## What the Lean side needs

On top of the A5 array target (arrays as functions `BitVec I -> BitVec E`):

- The core lemma, consistent values have an array:

  ```
  theorem exists_array_of_consistent {I E : Nat} {n : Nat}
      (idx : Fin n -> BitVec I) (val : Fin n -> BitVec E)
      (h : forall k l, idx k = idx l -> val k = val l) :
      exists M : BitVec I -> BitVec E, forall k, M (idx k) = val k
  ```

  (`M x = if h : exists k, idx k = x then val (Classical.choose h) else 0`;
  `Fintype`/`Finset` versions are equivalent.)
- The step lemma, from it and the structural checks: with `a`, `body`,
  `b` and the read table as above, `(exists M, eval a) <-> (exists V, eval
  b)` under any assignment of the other atoms. The induction is over the
  term DAG: the value of a read's `J` under `V` equals the value of its
  index under `M` when every `V` is `M` at its read's index.
- The pair decision: `h` for a pair without a lemma comes from the `lin`
  normal form (the difference is a nonzero constant mod 2^t), which the BV
  checker already proves; for a shared cell the same form with difference
  0.
- The claim with hidden atoms on both sides, `ClaimUpTo` extended by an
  output-side set, and its composition with the equivalence steps before
  (the drop-def claim is the special case with no output-side atoms).

## Measurements

Inputs: the queries on which `--simplify-arrays` leaves reads of base
arrays (`sea-vc --lower --simplify --simplify-arrays --ackermannize=off
--vc-fold-top-eqs=false`): 26 bench queries (firedancer hpack, nki
sweep-gather, vcc) and 54 of test/VC.

| | bench | test/VC |
|---|---|---|
| queries | 26 | 54 |
| arrays reduced (kept) | 34 (0) | 57 (0) |
| reads | 163 | 554 |
| reads in another read's index (nested) | 59 | 72 |
| cells (reads sharing a cell) | 149 (14) | 554 (0) |
| pairs of cells | 516 | 12332 |
| decided distinct | 374 | 11200 |
| lemmas | 142 | 1132 |
| logs checked `ok` | 26 | 54 |

Worst cases: nki-dyn-add (100 cells, 4950 pairs, all decided distinct by the
linear difference), nki-scatter (40 cells, 780
pairs, 140 lemmas), ackermann/sat (two arrays, 20 cells, 188 lemmas; the
production lowering keeps 173 of them). On bench the largest is
vcc string_destroy_secure (17 cells, 136 pairs, 16 lemmas).

Against the production lowering on the same queries (`--ackermannize=on`,
its default reductions): 72 constraints on bench and 1004 on test/VC,
against 142 and 1132 lemmas here. The difference is what its decider and
leaf splitting drop and the linear difference does not: interval and
congruence classes over zext / extract ranges (nki sweep-gather 12 -> 4,
vc-defs cursor 15 -> 0) and leaf-by-leaf decisions through ites with the
layout values (fold-top-eqs layout-facts 48 -> 0). Each would need a fact
class the checker can check (a `range` fact; ite leaves with the layout
facts as cited premises of the query).

Solving: z3 (pinned) on the A4 query and on the reduced one, each with
`rlimit=300000000`, 4 jobs: the same answer on all 80 (40 sat, 40 unsat);
total time 16.6 s -> 10.1 s, total rlimit 34.5 M -> 13.6 M. The largest
change is nki-scatter (9.0 s -> 1.4 s, unsat). The one query that is slower
by more than 0.5 s, hpack-skip-mut-shift (0.4 s -> 1.0 s), has no lemma
(two reads of two arrays); over four seeds its rlimit is 0.88-1.02 M
before and 0.21-0.93 M after: seed variance, not the reduction. Each
reduced query has no array sort or `select` in its SMT-LIB form, and with
`sea-vc` the answers with and without the flag agree; sat models replay
through the arrays rebuilt from the cells (`ackred.model:
inconsistent=0`).

## Open

- The pair decision is the linear difference only. The gap to the
  production lowering above is the work item; it needs checker classes
  (ranges, ite leaves), not a weaker check.
- Model conversion for a sat answer is in sea-vc
  (`AckermannReductionModel`: each array as a store chain of its cells
  over a constant 0); the arena's `--model` would need the same table.
- The reduction is quadratic in the cells of one array. No cap: on these
  inputs the largest array has 100 cells. A cap would leave a query with
  arrays, which this step exists to avoid; if one is needed, it should be
  a selectable mode with a counter.
- Yices and Bitwuzla models through the rebuilt arrays (the store chain
  over a const-array is what the model evaluates) were checked by hand on
  test/VC/ackermann/sat.mlir (`ackred.model: inconsistent=0`, `result:
  sat`); no lit test pins them.
