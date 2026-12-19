# Range folding

`lib/Transforms/RangeFold.cpp` (`sea-range-fold`), the integer ranges of
the sea value ops in `lib/Dialect/Sea/SeaIntRanges.cpp`, the fact helpers
in `include/sea/Transforms/RangeFold.h`; `sea-vc --lower --range-fold=on`
(`check`: the paranoid job). Tests: `test/Transforms/range-fold.mlir`,
`test/VC/range-fold.mlir`, the oracle `test/Transforms/int-ranges.test`.

Status: implemented, off by default (untuned). Facts from the shared
sources (section "Facts", "Cycles"): designed, not implemented; until then
the pass reads simple bounds of dominating assumes and asserts only
(section "Facts", "Until the shared sources land").

## Why

A harness often bounds an input with an assume and then guards a computed
index with a comparison that the bound already implies. A guarded store
writes row `p` at the destination `select(in_range, lo, sink)` with
`lo = base + sext(slot) * row` and `in_range = (lo >= base) && (lo + row <
end)`, after `assume(0 <= sext(slot) < T)`. The bound implies `in_range`,
but no pass folds it, so every access through the select carries both
addresses, and each read of the memory gets Ackermann constraints against
both. sccp folds only constants and SeaM does no path-condition reasoning.
The pass folds the comparison in the program, before the VC.

## What it folds

Candidates: every `sea.icmp`, every i1 `sea.and` / `sea.or` / `sea.xor`,
the condition of every `sea.select`, and every `sea.addr.cmp` (below,
"Address compares"). A candidate whose range at its
position is one value is replaced: the icmp or i1 op by `sea.const`, the
select by the arm it takes. An op whose operands are all constants is left
to the folders (canonicalize). canonicalize then folds what the constants
leave: `and`s of constants, asserts and assumes of `true`, branches.

## How a range is computed

Value tracking at fold time, not a
dataflow analysis: the facts that hold depend on the position of the use,
which a global per-value analysis does not give.

The range of a value `v` at the candidate `P` (a `ConstantIntRanges`:
an unsigned and a signed interval):

1. If `v`'s op implements `InferIntRangeInterface` and has integer operands:
   its `inferResultRanges` on the ranges of its operands, computed the same
   way, recursively, up to `max-depth` ops deep (12, untuned; the depth cap
   gives the full range and is counted). Otherwise (a load, a nondet, a
   block argument, a memory, address or pointer op): the full range. There
   is no memory reasoning: a load is a leaf, refined only by facts on that
   same SSA value.
2. Intersected with the bound of every fact on `v` whose region contains
   `P` (section "Facts": a check that properly dominates `P`, or the entry
   of a block that dominates `P`'s block). Facts apply at every value of
   the walk, not only at leaves (`sext x` in the motivating case). The
   bound of a comparison with a non-constant other side is computed from
   that side's range at `P`, by the same walk (section "Cycles").
3. Tightened: an unsigned interval inside one sign half is the same signed
   interval, and the other way round (`ConstantIntRanges` keeps the two
   apart; `x sge 0 && x slt 6` is a signed fact that `x ult 6` needs as an
   unsigned one).

The walk is memoized per candidate. An empty range (contradictory facts:
`P` is unreachable) stops the candidate without a fold, counted (`empty`).

## Facts

The pass reads the facts of the shared sources of
docs/design/FactFolds.md ("Sources and regions"), the ones sea-assume-fold
uses, with their regions; it has no fact scan and no path sensitivity of
its own:

- `collectAssumedValues` (`include/sea/Transforms/AssumeFold.h`): the i1
  values each `sea.assume` and `sea.assert` fixes, through the derivations
  D1-D6 (conjuncts of an `and` or its select form, operands of an `or`
  that is 0, negations);
- `collectEdgeFacts`: the i1 values fixed on entry of a block by the
  edges into it (the true edge of `cond_br %c` fixes `%c` to 1, the false
  edge to 0, with the same derivations), with the join rule of
  FactFolds.md ("Entry rule").

Each fact is an `AssumedValue`: a value `v`, its truth `b`, its source,
and for an edge fact the block on whose entry it holds. It is used at the
candidate `P` iff its region contains `P`: the source properly dominates
`P` (a check), or the block dominates `P`'s block (an edge fact). That is
the test sea-assume-fold applies to a use's owner; here it is applied to
`P`, the candidate's definition, because the fold replaces every use of
`P`'s result. One shared query, `factHoldsAt(dom, fact, op)`, gives both
passes the region test, so a branch condition is a fact for the range
fold exactly where it is one for sea-assume-fold.

A fixed value bounds ranges by the rules B1-B3 of FactFolds.md
("Range derivations"):

- B1 (point). An i1 `v` fixed to `b` has the range `{b}`.
- B2 (comparison). A fixed `c = sea.icmp pred x, y`: with `p = pred` if
  `b = 1` and its inverse if `b = 0` (`!(x P y) = x P' y`, the inverse
  comparison of K8), `x p y` holds at `P`. Then `x`'s range is intersected
  with `allowed(p, range(y) at P)` and `y`'s with `allowed(swap(p),
  range(x) at P)`, each side from the other's range at `P`. A constant
  side gets no bound.
- B3 (extensions). A bound on `sext(z)` or `zext(z)` is one on `z`,
  inverted exactly (`rangeBeforeExt`), as before. Since a B2 bound
  depends on `P`, the step is taken when the walk reads the fact, not
  when the facts are collected: the index lists a comparison under each
  side and under each value that side is an extension of (through
  repeated sext / zext).

`allowed(p, Y)` is the least range (an unsigned and a signed interval)
that holds every `a` with `a p e` for some `e` in `Y`, as LLVM's
`ConstantRange::makeAllowedICmpRegion` (MLIR's `ConstantIntRanges` has
no counterpart):

| p | allowed(p, Y) |
|---|---|
| eq | `Y` |
| ne | `Y` one value `k`: the bound of `ne k` (an interval only when `k` is an end of the unsigned or the signed range); otherwise the full range |
| ult, ule | unsigned `[0, umax(Y) - 1]` (empty when `umax(Y) = 0`), `[0, umax(Y)]` |
| ugt, uge | unsigned `[umin(Y) + 1, 2^w - 1]` (empty when `umin(Y) = 2^w - 1`), `[umin(Y), 2^w - 1]` |
| slt, sle, sgt, sge | the same in the signed order, with `smin(Y)` / `smax(Y)` |

For a constant `y = k`, `allowed(p, {k})` is the simple bound of before
(`boundOfPredicate`), which becomes its special case: `{a | a p k}`
exactly, for every predicate but an `ne` inside the range (a hole,
nothing taken). For a range `Y`, the bound reads `Y`'s unsigned ends
for an unsigned predicate and its signed ends for a signed one: a hull,
never smaller than the set it bounds. The oracle checks it (below,
"Transfer functions": `allowed` joins the fact helpers).

Why `range(y) at P`. `y` is an SSA value: its value at `P` is the one it
had at the source, and every fact whose region contains `P` holds of it
at `P`. So `range(y)` at `P` holds every value `y` has in an execution
that reaches `P`, `x p y` holds in each such execution, and `x` is in
`allowed(p, range(y))`.

Where the other side is defined. A fact is read only when the walk
reaches one side `x` of the comparison, so `x` is defined at `P`; the
other side `y` must be too. It is: an integer comparison is fixed only
by the backward derivations (D1, D2 from a condition to its operands, D3
through a negation), whose values are in the cone of the source's
condition, so their definitions dominate the source; the forward ones
(D4-D6) reach i1 users whose other operand is a constant or the fixed
value itself. For an edge fact the condition is the operand of the
cond_br, and at a join every edge makes or keeps the fact, so the
definition dominates the source of every edge into the block, and the
block. The walk checks it all the same
(`DominanceInfo::properlyDominates(y, P)`) and skips a fact that fails
it; skipping a fact only widens a range.

An assert is a source as in sea-assume-fold (AssumeFold.md, "Exact"): an
execution continues past an assert only if it held, and one that fails
it stops there, failing the same first assert with the fold or without
it. A later assert is never a fact for an earlier point. In `sea-vc
--lower` the pass runs after sea-merge-asserts, whose program has one
assert, before the halt (no fact); the continue edge of a merged assert's
branch is an edge fact, and its block also starts with an assume of the
same condition. The `--check-inb` job runs it
with every bounds check in place (CheckInb.md, "Range fold"), where the
earlier checks are the facts that settle later ones, and the branches of
the program (a loop head's `cond_br (i < n)` in an iteration or pair
program) are edge facts.

No per-value cache of facts. Caching a fact as a value's range for all uses
when its assume "dominates every use" is not sound as stated: the assume's
own condition uses the value before the assume, and a candidate there (the
icmp the assume tests) would fold to `true` by its own fact. The region
test per fact and candidate is cheap (one dominator-tree query).

The motivating loop shape. A summarized loop's iteration (or pair)
program starts from a fresh state with the invariant assumed, `0 <= i &&
i <= 2 && sext(cell) == sext(i) * 128`, then branches on `i < n` (`n`
fixed to 2 by an assume `n == 2`) into the body, whose accesses are at
`base + sext(cell) * 1024 + k`. With simple bounds only, `sext(cell) ==
...` is not a fact (no constant side) and `i < n` is a branch: no check
of the body is settled (`--check-inb` on one gate-size pair program: 512
parts). With the shared sources, the true edge gives `i < n`, B2 with
`range(n) = {2}` gives `i <=s 1`, the invariant's `0 <= i` and B2 on the
equality give `sext(cell)` in `[0, 128]`, and every check's comparison
and null test is settled (the same program with `cell <= 128` assumed by
hand: no part). `cell <= 256`, what the invariant gives without the
branch, settles one check of 259 in the iteration program: the branch
is needed.

### Until the shared sources land

The pass builds its own index (`FactIndex`, RangeFold.cpp): `sea.assume
c` or `sea.assert c` where `c` is `sea.icmp pred x, C` or `sea.icmp pred
C, x` (C a constant), or a nested i1 `and` (or its select form) of such
conjuncts; a disjunction, a comparison of two values, an i1 value are
skipped (`facts-skipped`); no edge facts. The design above replaces it.

## Cycles

B2 makes the walk follow facts as well as operands: `range(x)` reads
`range(y)` for a fact `x p y`, and `range(y)` reads `range(x)` for the
same fact from the other side (`x == y`), or through a chain of facts.
Operands form no cycle (SSA; a block argument is a leaf), facts can.

Not a fixpoint. Iterating the ranges until none changes can take 2^w
rounds: `x <u y` and `y <u x + 1`-like pairs narrow each other by one
value per round. LLVM's LazyValueInfo cuts such cycles too (a value
already on its stack is overdefined there).

The rule. A value whose range the walk is computing (in progress) and
that the walk reaches again returns its partial range: the range of its
op, computed first (its operands are never in progress), intersected
with the facts applied so far. Each step of the walk is then:

1. the range of the op (operands, by the walk);
2. the value marked in progress;
3. the facts of the value in index order, each intersected in turn
   (an B2 fact reads the other side's range, by the walk);
4. the mark removed, the result memoized.

Sound: the partial range holds every value the value has at `P` (each
bound intersected so far does), and any range that holds them is sound
for the caller; the final range of the value is narrower or equal.
Deterministic: the order of the walk is fixed (operands in operand
order; facts in index order: the checks' facts in program order of
their sources, then the edge facts in reverse post-order of their
blocks, as `collectAssumedValues` and `collectEdgeFacts` give them).
What a cycle loses: the side entered first sees the other side's range
without the fact that leads back, so the result can depend on which
value a candidate reaches first. Counted (`cycle-cut`: candidates whose
walk met a value in progress).

Depth. A step through a fact counts as one level of `max-depth`, as a
step to an operand: the walk stays bounded in depth (and in stack) on a
long chain of facts, and the cap is the existing one (untuned, 12).

Memo. A range is memoized with the depth it was computed at; a visit at
that depth or deeper reuses it, a shallower visit (more budget left)
computes it again. Ranges computed under a cycle cut are memoized the
same way. Each value is then computed at most `max-depth` times per
candidate, whatever the facts. The rule of before (a range the cap cut
is not memoized at all) would recompute a value on every path that
reaches it, and the facts add paths: exponential in the depth.

## Address compares

`sea.addr.cmp pred, a, b` compares the two addresses as w-bit numbers
(`evalICmp`, Semantics.cpp). The range of an address: a `sea.segment`'s
base; `sea.addr.add a, x`, the sum of the ranges of `a` and `x` by the
transfer function of `sea.add` without flags (addr.add is that sum,
modulo 2^w: a possible wrap gives the full range); `sea.addr.from_int` /
`from_bits` of an integer, its range; anything else (a block argument, a
load, `sea.ptr.index`) the full range. No fact is on an address; the
offsets' facts reach it through the sum. The fold this is for: the null
test of a bounds check, `base + off != null` (null is the segment of base
0), settled when `off`'s range keeps the sum away from 0. It uses no
premise (not A-NOWRAP): the range shows the sum does not wrap. Counted
`addr`.

## Soundness

Let the assume `A` dominate the candidate `P`. Every execution that reaches
`P` passed `A` with its condition 1, and SSA values do not change, so at `P`
the fact holds of its value. The transfer functions over-approximate sea's
semantics (below), so the range of a value at `P` contains every value it
has at `P`; a range of one value is its value in every execution reaching
`P`, and every use of `P`'s result is dominated by `P`. There is no
circularity: a fact from `A` is used only at points `A` dominates, while
`A`'s condition is computed before `A`.

A dominating assert `S` is a fact by first failure (AssumeFold.md,
"Exact"): an execution that reaches `P` passed `S` holding, so the fact
holds at `P` as for an assume; one that fails `S` stops there, the first
failure of its path, before `P`, and fails the same first assert with the
fold or without it. The answer (the first failing assert, or none) is
unchanged. An assert after `P` or in a sibling branch is never used
(`test/Transforms/range-fold.mlir` @assert_later, @assert_sibling).

An edge fact whose block `B` dominates `P`'s block holds at `P` by the
entry rule (FactFolds.md): an execution at `P` entered `B` last on one of
its executable edges, on each of which the fact held (by the branch's
condition, or by a check or entry fact that dominates the edge's
source), and the value was not defined again since. A join where one
edge does not make the fact gives none (the planned tests mirror
sea-assume-fold's @join_no_fold, @join_agree); a sibling block, which
`B` does not dominate, gets none.

A bound from a comparison of two values (B2) holds at `P` because the
comparison holds there and the other side's range at `P` holds every
value it has there (section "Facts"); the range computed for the other
side is an over-approximation by the same argument, recursively, cut at
cycles and at the depth cap by ranges that are wider, never narrower
(section "Cycles"). The rows are not exact equalities: each gives a
range that holds every value; the fold (G1 of FactFolds.md) is exact
when that range is one value.

An address compare folds by the same ranges: the range of `base + off`
is the sum of the two ranges modulo 2^w (`sea.addr.add` is that sum), so
an address outside it is not a value of the sum on any execution; no
premise (A-NOWRAP or another) is used (@addr_null, @addr_wrap_edge,
@addr_below_edge).

A fact whose region does not contain `P` is never used: a sibling
branch's assume or branch condition, an assume after the use, the
condition of a join that one edge does not fix (such a fact can give a
wrong unsat);
`test/Transforms/range-fold.mlir` (@sibling, @def_before_arm,
@later) and `test/VC/range-fold.mlir` (@sibling stays sat and replays) pin
it.

A candidate in the operand cone of an axiom instance
(`sea::axiomInstanceCone`) is not decided: the instance is a global
conjunct of the query (UninterpretedFunctions.md, 9.2), and the facts
are those of some paths (`test/VC/uf-axiom-instance-cone.test`, range.mlir).

## Transfer functions: upstream, checked against sea's semantics

The sea value ops implement `InferIntRangeInterface` with the upstream
functions of `mlir/Interfaces/Utils/InferIntRangeCommon.h`. Those are
written for `arith`, where some inputs are poison or UB; sea's ops are total
SMT-LIB bit-vector ops. Per op:

| op | range | sea difference handled |
|---|---|---|
| add, sub, mul | inferAdd / inferSub / inferMul | a possible wrap gives the full range |
| shl | inferShl | flags used only when every shift amount is below the width: under a flag upstream saturates a shift by >= width, while sea's `0 << k` keeps the promise and is 0 |
| lshr, ashr | inferShrU / inferShrS | shift by >= width: full range |
| udiv | inferDivU | `x / 0 = ~0`: added when the divisor may be 0 |
| urem | inferRemU | `x % 0 = x`: the dividend's range added when the divisor may be 0 |
| sdiv | inferDivS | `x / 0` is -1 for `x >= 0`, 1 for `x < 0` (upstream bounds the nonzero divisors only, since llvm-project 35bf6e7d2acb): added when the divisor may be 0; `INT_MIN / -1` is an overflow: full range |
| srem | inferRemS | `x % 0 = x`: the dividend's range added when the divisor may be 0 |
| and, or, xor, umin, umax, smin, smax | upstream | total |
| zext, sext, trunc | extUIRange / extSIRange / truncRange | total |
| icmp | evaluatePred | 0 or 1 when the ranges decide, else [0, 1] |
| select | the arm's range if the condition is one value, else the union | integer results only |
| const | the value | |

The oracle `sea-int-ranges-test` (`test/Transforms/int-ranges.test`) checks
every op against `evalPureOp` at widths 1-3: for every tuple of operand
ranges (every unsigned and signed interval, and intersections of the two:
all of them at widths 1-2, every 7th pair at width 3) and every tuple of
values in them, the value is in the inferred range.
It also checks the fact helpers (the bound of each predicate and constant,
`swapPredicate`, `rangeBeforeExt`, `tightenRange`) up to width 4. Without
the `udiv` / `urem` / `shl` adjustments it fails. With the shared
sources (planned) it also checks `allowed(p, Y)` for every predicate and
every range `Y` of the generated set up to width 4: every `a` with `a p
e` for some value `e` of `Y` is in it, and for `Y = {k}` it is the bound
of `p k`.

`nsw` / `nuw` are binding semantics in sea-mlir, not assumptions: a front
end that does not trust its flags strips them (`sea-wrap-flags mode=drop`);
otherwise sea-mlir would need poison semantics. The VC encoding ignores the
flags (the value wraps, as in SeaHorn), an over-approximation of the flag
semantics. The upstream functions use the flags when the op carries them
(add, sub, mul, shl), so a range fold can be stronger than the encoding:
`test/VC/range-fold.mlir` @wrap (x in [0, 10], `x + 250 nuw`) is sat
without the fold (the encoding wraps) and unsat with it (the flag says no
wrap), the intended answer. Folds whose walk met a flagged op are counted
(`wrap-flags`, informational). The count is an upper bound: it counts every
fold whose range walk passed a flagged op, whether or not the flag changed
the result.

## The paranoid job: `--range-fold=check`

`mode=check` folds nothing: after each candidate it would fold (before a
select) it inserts `sea.assert (icmp eq v, k)` for the settled value `k`,
and drops the program's own asserts (reach-site markers kept, as
`sea-check-align`), except those whose fact a fold used: they become
assumes, so the fold's check has the fact (a failure of a fold's check is
the first failure of its path; the merged and split forms do not let a
later assume restrict it). `keep-asserts=true` turns every assert into
an assume (the `--check-inb` job: the bounds checks, on which the parts'
premises rest). `sea-vc --lower --range-fold=check` answers unsat iff
every fold the pass would make is valid on every execution (within the
bound) of the VC encoding with every nsw / nuw flag assumed (the encoding
itself ignores them). Both the standalone check and the `--check-inb`
job's check (`--check-inb-range-fold=check`) run
`sea-wrap-flags{mode=assume}` after the pass (then expand the intrinsics
it makes), so the folds are checked under every flag of the program: a
flag is an assume before its op, a fold that needs it is valid (@wrap:
check unsat), and a sat is a wrong fold, not a broken flag. `wrap-flags=`
is printed on the `vc.range-fold` line in check mode too (CheckInb.md,
"Range fold"). Not combined with `--check-align` or `--check-ptr-index`
(`vc.check-jobs`).

With the shared sources, "the asserts whose fact a fold used" are the
asserts that are the source of a fact the fold's walk intersected, and
the asserts that the join rule read for an edge fact it intersected (a
join's fact holds on an edge because a check dominates the edge's
source: if that check is an assert and the job drops it, the edge no
longer keeps the fact, and the fold's check would fail on executions the
fold is right about). `collectEdgeFacts` reports, per edge fact, the
asserts its join rule read, through the entry facts of dominating blocks
too. Edge facts need nothing else: the check program keeps its
branches. In `sea-vc --lower` the pass runs after sea-merge-asserts (no
assert but the last), and the `--check-inb` job keeps every assert as an
assume, so the case arises only in a standalone run (`sea-opt
--sea-range-fold=mode=check`).

Both modes decide every candidate first, on the
unmodified program, and only then fold or insert the checks, so the check
job covers exactly the folds a fold run makes (deciding and folding in one
sweep would let a later candidate see an earlier fold's constant).

## Position in the lowering

In `buildVCLoweringPipeline` (`lib/Transforms/Passes.cpp`, step 6'), after
`sea-expand-intrinsics` and right before the final canonicalize, preceded by
its own cse (with `--lower-opt`). There it sees:

- the program after sccp and cse (constants folded, one value per
  computation, so a fact on one copy of `sext x` is on every use);
- the comparisons the lowerings made: expanded min / max intrinsics,
  fat-pointer bounds, the bound assumes of `sea-expand-memset`;
- and canonicalize runs right after it, folding the constants, assumes,
  asserts and branches it leaves; the second `sea-merge-asserts` restores
  BMC form after the check job's asserts.

Earlier (right after the first cse) it would see fewer comparisons and
leave the clean-up to the same canonicalize.

## Counters

On the program as the attribute `sea.range_fold`, printed by sea-vc as
`vc.range-fold: mode=on|check ...` and by the log `lower.range-fold`
(level 1 per run, level 2 per fold with its location):

- `icmp`, `addr`, `bool`, `select`: folds by kind; `checks`: asserts of
  the check job; `assert-facts`: folds that used an assert's fact;
- `queries`: candidates looked at; `facts`: simple bounds found (before the
  steps through extensions); `facts-skipped`: conjuncts that are not simple
  bounds; `facts-used`: fact intersections that narrowed a range in a fold;
  `no-facts`: folds that used no fact (the ranges alone decide);
- `depth-cap`: candidates whose walk hit `max-depth`; `empty`: candidates
  under contradictory facts; `wrap-flags`: folds that met a flagged op
  (an upper bound: the flag may not have changed the result).

With the shared sources (planned; the counters of a run change, no
consumer reads more than the keys of the `check-inb.range-fold` line,
which stay): `facts` counts the fixed comparisons and i1 values indexed
(checks' and edges'), `facts-skipped` goes (every fixed value is
indexed; a comparison whose bound is no interval, an `ne` hole, gives
the full range where it is read), and new keys: `edge-facts` (folds that
used an edge fact), `rel-facts` (folds that used a comparison of two
non-constant values), `cycle-cut` (section "Cycles"). `assert-facts`
also counts folds whose edge fact rests on an assert (the join rule).

## Loads of the same cell

No memory reasoning: when the assume bounds one load of a cell and the
guard uses another load of the same cell (from a later memory version), the
two are different SSA values and the fact does not reach the guard. The
fold fires when the harness loads the bounded value once and reuses it, or
after a load-over-store pass.

## Open

- Default off in the lowering: untuned; on only if the corpus gates show
  only query reductions with identical verdicts. On by default in the
  `--check-inb` job (`--check-inb-range-fold=on`), whose queries the
  shared sources change.
- Facts from branch conditions: designed (section "Facts": the edge
  facts of the shared sources), not implemented yet.
- `max-depth` 12 is untuned (long `and` chains of check accumulators hit
  it); it also bounds the steps through facts (section "Cycles"). Today a
  range the cap cut is not memoized within a candidate's walk; the design
  memoizes it with its depth. There is no cache across candidates.
- `--reach`: sea-assume-fold and sea-prune-edges do not run under
  `--reach` unless `--reach-fold-facts` (FactFolds.md: the reach sites
  must all stay), but `--range-fold=on` runs when asked, also under
  `--reach`. A fold of a branch condition, which edge facts make more
  frequent, lets canonicalize erase a block and its sites. Open: whether
  `--range-fold` under `--reach` follows `--reach-fold-facts` (refused
  or skipped without it) or stays as asked.
- i1 facts (`assume %c`, then a branch or select on `%c`) are
  `sea-assume-fold`'s, on by default (docs/design/AssumeFold.md); this pass
  folds a select on such a value too when it runs.
- A use-point fold (a fact between a value's definition and one of its uses
  folds that use only) is not done: the point is the candidate's
  definition.
