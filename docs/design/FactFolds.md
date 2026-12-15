# Fact folds: sources, regions and the rule table

The facts the lowering uses to simplify a program, where each fact holds,
and the rewrites that may use it. One table for the passes that fold by
facts: `sea-assume-fold` (docs/design/AssumeFold.md),
`sea-prune-edges` (docs/design/PruneEdges.md), `sea-range-fold`
(docs/design/RangeFold.md), the constant folds of canonicalize and
`sea-merge-asserts`. Each of those notes describes its pass; this one
states what they share.

Status: draft. Levels L0 (constant rows), L1, L2 (edge facts, select
form), L3 (integer equalities) and L4 (edge pruning): implemented; their
rows follow the passes' design notes. The identity rows of L0 (K7):
implemented. L5: implemented, off by default, on simple bounds of checks;
L5 on the source table and the range derivations B1-B3: designed, not
implemented (RangeFold.md, "Facts").

## Terms

- A *fact* is a pair `v = k`: an SSA value and a constant of its type.
- A *use* is an operand of an op. The values a terminator passes to a
  successor's block arguments are operands of the terminator.
- A fact *holds at an op U* if in every execution that executes U, the
  value of `v` at that moment is `k`.
- An op A *properly dominates* an op U (`mlir::DominanceInfo::
  properlyDominates`): they are in one block and A is before U, or A's
  block dominates U's block and is not U's block. Only blocks reachable
  from the entry count; nothing is claimed about the others.
- An execution *is observed* if it reaches a `sea.assert` or a `sea.halt`.
  The safety query asks about observed executions only: an assert fails or
  holds, a halt is a run that ends well. An execution that blocks at an
  assume or stops at `sea.unreachable` is not observed.
- `sea-vc --reach` asks about prefixes of executions (does a run reach a
  site), so it observes more: every check and block of the program. The
  rows remove checks they make constant and blocks they make dead, so
  under `--reach` the fact folds do not run (vacuity reports must see
  every site); `--reach-fold-facts` runs them anyway, for performance
  work, at the cost of those sites. sea-range-fold, off by default, runs
  under `--reach` when `--range-fold` asks for it (open,
  RangeFold.md, "Open").

A row is *exact* if the program after the rewrite has the same executions,
with the same values, ending the same way and failing the same assert.
Rows of L4 are *exact for the safety query*: the same for observed
executions only.

## Sources and regions

A source makes a fact and gives the region where it holds. A rewrite may
use a fact only at an op in its region. The region conditions are the part
of this note that soundness rests on.

| source | fact | region |
|---|---|---|
| `sea.assume %c` at A | `c = 1` | every op A properly dominates |
| `sea.assert %c` at A | `c = 1` | every op A properly dominates |
| edge of `sea.cond_br %c, ^t, ^f`, `^t` and `^f` distinct | `c = 1` on the true edge, `c = 0` on the false edge | the edge; then by the entry rule below |
| definition `%v = op(%a, ...)` | `v = op(a, ...)` | every op that uses `v` |
| L3: a fact `(icmp eq x, K) = 1` or `(icmp ne x, K) = 0`, `x : iN`, `K` constant | `x = K` | the region of the fact it comes from |

Why each region is right:

- Assume: an execution that executes U passed A (dominance) and went on,
  so `c` was 1 at A. `c` is an SSA value and A is between its definition
  and U, so it is 1 at U.
- Assert: the same. An execution goes past an assert only if it held; a
  failed assert ends the execution. This rests on first-failure semantics,
  not on the assert being proved.
- Not the check's own condition operand: A does not properly dominate
  itself.
- Edge: an execution that takes the true edge evaluated `c` to 1 at the
  branch. A cond_br whose two edges enter one block makes no fact.
- Definition: `v` and its operands are SSA values; the equation holds
  wherever `v` can be used. It is used only in derivations.

Entry rule (L2). A fact holds on entry of a block B if, for every edge
into B whose source is reachable from the entry, one of these is true:
the edge makes the fact; or the fact holds at the end of the edge's source
(a check that properly dominates the source's terminator makes it, or it
holds on entry of a block that dominates the source). Then it holds at
every op in every block B dominates, B included. A block with one such
edge, a cond_br edge, takes what that edge makes; every cond_br target of
the BMC form is of this kind.

Why: an execution in a block B dominates entered B, by one of its edges,
on each of which the fact holds. The value was not defined again since:
its definition dominates B, so an execution that passes the definition
again passes B again before it reaches the op.

What is not in a region, and has been a wrong fold when treated as if it
were:

- an op before the check, or in a block the check's block does not
  dominate;
- an op after the join of a sibling that assumes the value
  (`test/VC/assume-fold.mlir` @sibling: the fold gives a wrong unsat);
- a join entered on one edge that makes the fact and one that does not
  (`test/Transforms/assume-fold.mlir` @join_no_fold).

Consumers. sea-assume-fold and sea-prune-edges substitute at a use U:
the fact's region must contain U's owner. sea-range-fold folds at the
candidate's definition P, for every use: the region must contain P. All
three read the same sources (`collectAssumedValues`, `collectEdgeFacts`,
`include/sea/Transforms/AssumeFold.h`) and test the region with one
query, `factHoldsAt(dom, fact, op)`: a check's source properly dominates
`op`, or an edge fact's block dominates `op`'s block (`op` in a block
reachable from the entry). A join's fact can rest on a check at the end
of an edge's source; when that check is an assert, a job that drops the
assert must keep it as an assume, so `collectEdgeFacts` reports the
asserts each such fact rests on (RangeFold.md, "The paranoid job").

The lowering is loop-free where these passes run. The arguments above use
only that a definition dominates its uses, so they hold with loops too,
but no pass relies on that: `sea-assume-fold` gives a back edge's source
the checks' facts only, and `sea-prune-edges` leaves a program with a
cycle alone.

## Derivations

From a fact and the definitions, more facts with the same region. Each is
a bit-vector identity over i1 (L1, L2) or `iN` (L3).

| id | from | derives |
|---|---|---|
| D1 | `(and a, b) = 1` | `a = 1`, `b = 1` |
| D2 | `(or a, b) = 0` | `a = 0`, `b = 0` |
| D3 | `(xor a, k) = b`, `(icmp eq a, k) = b`, `(icmp ne a, k) = b`, `a : i1`, `k` constant | the one value of `a` |
| D4 | `a = 0` and a user `w = and a, x` | `w = 0` |
| D5 | `a = 1` and a user `w = or a, x` | `w = 1` |
| D6 | `a = b` and a user `w = xor a, k` / `icmp eq a, k` / `icmp ne a, k` | the value of `w` |
| D7 (L3) | `(icmp eq x, K) = 1`, `(icmp ne x, K) = 0`, `x : iN` | `x = K` |

The derived fact is used at an op in the source's region that uses the
derived value. The value's definition dominates that op (SSA), and so do
the definitions the derivation went through, so every equation of the
derivation holds there.

### Range derivations (L5)

From a fact and the ranges of values at an op P in its region, a range
that holds every value a value has at P. These are containments, not
equations: they never rewrite anything themselves; the fold G1 uses
them, and is exact when the range it gets is one value.

| id | from | derives, at P |
|---|---|---|
| B1 | `v = b`, `v : i1` | `v` in `{b}` |
| B2 | `(icmp pred x, y) = b`; `p = pred` if `b = 1`, its inverse if `b = 0` | `x` in `allowed(p, range(y) at P)`, `y` in `allowed(swap(p), range(x) at P)` |
| B3 | `ext(z)` in `R`, ext a sext or zext | `z` in `rangeBeforeExt(R)` |

`allowed(p, Y)`, the least unsigned-and-signed range holding every `a`
with `a p e` for some `e` in `Y`: `eq`: `Y`; `ult` / `ule`: from 0 to
`umax(Y) - 1` / `umax(Y)`; `ugt` / `uge`: from `umin(Y) + 1` / `umin(Y)`
to the largest value; the signed ones alike; `ne`: the bound of `ne k` when `Y = {k}`
(an interval only at an end of a range), else everything (RangeFold.md,
"Facts", has the table).

Why B2 holds: P is in the fact's region, so `x p y` holds at P in every
execution that reaches it. `range(y) at P` holds every value of `y` at P
(by the walk, inductively: transfer functions, B1-B3 of facts whose
region contains P), so `x` at P is some `a` with `a p e`, `e` in
`range(y)`: `a` is in `allowed(p, range(y))`. For a constant `y = k` the
range is `{a | a p k}` itself (an interval for every predicate but an
inner `ne`), the simple bound of before. B2 needs `y` defined at P: the
comparisons a source fixes are in the backward cone of its condition
(D1-D3), so `y`'s definition dominates the source and its region
(RangeFold.md, "Facts"). The walk reads a cycle of B2 facts once and
cuts it with a wider range (RangeFold.md, "Cycles"); a wider range is
never wrong.

D7 is for integers only. `sea.ptr.cmp eq` compares addresses, and two
pointers with one address can differ in their object; an equal pointer is
not a substitute.

A source that fixes one value both ways is a contradiction: no execution
reaches its region, and either constant is exact there. The same when two
sources disagree at an op.

## The rule table

Each row: what must hold, what is rewritten, the result, why exact.

### L0: constants (no fact)

| id | shape | result | why exact |
|---|---|---|---|
| K1 | pure op, all operands constant, no nsw / nuw | `sea.const` | `evalPureOp`, the one definition of the op |
| K2 | `assume 1`, `assert 1` | erased | it never blocks / never fails |
| K3 | `assume 0` | canonicalize erases the assume; the block ends in `sea.unreachable` | reaching `sea.unreachable` is an infeasible execution, like `sea.assume 0` (interpreter: assume-blocked; the VC constrains the block not to execute). Only the op a blocked run stops at differs, so reach-site lists may differ; outcomes do not |
| K4 | `assert 0` | a direct failure: `sea.br` into its landing block (merge-asserts), or the assert followed by `sea.halt` (canonicalize); the rest of the block is dead | every execution that reaches it fails it |
| K5 | `cond_br k, ^t, ^f`, `k` constant | `sea.br` to the target it takes | the other edge is never taken |
| K6 | `select k, x, y`, `k` constant | the arm | the op's definition |
| K7 | identities: `x&0`, `x&-1`, `x&x`, `x\|0`, `x\|-1`, `x\|x`, `x^x`, `x^0`, `(x^k)^k`, `x+0`, `x-0`, `x-x`, `x*0`, `x*1`, `x<<0`; `icmp` of a value with itself (every predicate), `icmp ult x, 0` / `uge x, 0` (and with 0 on the left); `addr.cmp p, p`; `addr.cmp` of two constant addresses; an all-constant op with nsw / nuw whose evaluation keeps the promise | the operand, or the value evalPureOp gives | an identity for every `x` (z3, every width); a flagged identity folds only where it can never wrap (`x*1 nsw` at i1 does not); constant addresses compare as the VC does (`ADDR(obj) = base`, pointer equality is address equality) |
| K8 | i1 normal forms: `select x, true, false` (i1); `icmp P v, K` with v an i1 or its zext / sext and K a constant; `xor c, true` with c an `icmp` / `addr.cmp` of no other use | `x`; 0, 1, `x`, or `icmp ne x, true`; the inverse comparison | section "i1 normal forms" below |

K5 on a branch `sea-merge-asserts` made of an assert (location
`loc("sea.assert"(...))`): if the constant is 1 the assert held, and the
new br has no marker and no assert id; if 0 it failed, and the br keeps
both. A marked branch on a path that an execution takes after the assert
held makes a replay name that assert for a later failure.

### i1 normal forms (K8)

Programs exported from C by SeaHorn (LLVM -O3) carry i1 values in forms
that the fact folds read as different values and that the VC encodes as
bit-vector terms:

- `xor c, true` with c an `icmp` or `addr.cmp`: the exporter's form of an
  assume of a negated condition (`assume(!c)` on the path to a check; the
  op has the check's source location and no LLVM name). In the VC an
  assume of it is `(= (bvxor (ite c' #b1 #b0) #b1) #b1)`. When the program
  also computes the inverse comparison (`icmp ne a, b` next to `xor (icmp
  eq a, b), true`), the two are different SSA values: a fact on one does
  not reach the uses of the other, and a branch on the second stays below
  an edge that decides it.
- `icmp eq|ne (zext c), 0` with c an i1: a C `bool` stored as a byte and
  read back; the canonicalize fold of the load leaves the compare of the
  zext.
- `select c, true, false`: an i1 select whose arm a fold made constant
  (`select c, x, false` after x became true).

The rows of K8, each an identity of total bit-vector semantics:

- `select x, true, false` = x (a fold).
- `icmp P v, K` with v = x, `zext x` or `sext x` (x : i1) and K a constant:
  x has two values, so the compare is one of 0, 1, x, !x. Which one is
  evalPureOp's value at x = 0 and x = 1. 0, 1 and x are folds; !x is a
  pattern that makes it `icmp ne x, true` (unless the op is that
  already).
- `xor c, true` with c an `icmp` / `addr.cmp` that has no other use: the
  comparison with the inverse predicate (`!(a P b) = a P' b` for every
  predicate and width, z3; `addr.cmp ne` is the negation of `addr.cmp eq`
  in the VC too, `NEG(PTR_EQ)`), at the xor. Its location is the xor's
  when that has a source position (the exporter gives the negation the
  position of the check it guards), else the comparison's source position
  without its name: the name is the comparison's, and a weak print or a
  replay line naming it must not show the negated value. A weak print
  of the erased comparison then shows `<dangling: name>` (Print.md), where
  before it showed the value. Not when any use
  of the xor is the negation sea-prune-edges makes of a pruned merged
  assert (J1: `assume (xor P, true)` before the marked br), which the
  replay reads P from (also after cse merged that xor with an identical
  one); strong prints of the comparison are no use here (they keep it,
  the query does not change).

Why each never hurts, whatever the engine: each removes ops and adds none
but its replacement (and a `true` constant for the negation form); no case
split, no new block, no new atom (a comparison with another use is not
inverted, so the program never holds `a P b` and `a P' b` where it held
one). In the VC each is the same term or a smaller one: `x` for `(ite (=
x #b1) #b1 #b0)`, a compare of x for a compare of `zext x`, `(bvuge a b)`
for `(bvxor (ite (bvult a b) #b1 #b0) #b1)`; the negation form reuses the
atom of x (below). One exception in node count, not in atoms: the
negation of an x that is never a condition itself (a C bool only stored)
is `(not (= x #b1))` where it was `(= (zext x) #x00)` over a zext the
store keeps, one `not` node more. The fact folds read the results as
before: `icmp eq|ne x, k` of an i1 is D3 / D6, and an inverse comparison
is a plain i1.

Measured on the public suites' smoke and quick jobs (`--vcgen-only
--dag-stats`, the suites' arguments): `vc.dag-size` -0.17% on vcc (186 of
234 jobs smaller, none larger), -0.45% on firedancer (54 of 72 smaller),
-0.08% on stellar (70 of 114 smaller, 4 larger by 1-2 nodes: the `not`
above), nki and crafted unchanged (no such forms). Verdicts of 68 changed
jobs: no conflicting verdict; one quick job, txn-pf-legacy-mut-read, went
from unknown (z3 timeout at 150 s) to sat in 2 s.

z3 (the pinned master) is slower on three firedancer jobs
(txn-pf-v1-writes, hpack-huff-fill-reach,
hpack-huff-fill-erase-proof-noaxiom), up to 3x in sea-vc
(hpack-huff-fill-reach 5 s -> 16 s). This is an
order effect in z3's bit-vector search, not a harder VC:

- The rewrite responsible is the xor of a comparison -> the inverse
  comparison, applied to the negated assumes J1 makes (`assume (xor c,
  1)`) by the canonicalize inside the prune-edges rounds. With it off
  the query is the base query byte for byte; the other K8 rows and the
  early `sea-normalize-bool` run change nothing on these jobs.
- The base and new queries are the same formula after z3's word-level
  preprocessing (simplify, propagate-values, solve-eqs, elim-uncnstr):
  the same expression count after every step, the same eliminations;
  the goals differ only in the argument order of commutative nodes
  (`or`, sums). z3 orders those arguments by term creation order, and
  `bvuge a b` creates its terms in a different order than `(not (bvult a
  b))`. The bit-blasted and SAT problems then differ in variable order
  only.
- txn-pf-v1-writes, z3 on the `--smt2` query, medians over 6-7 seeds:
  base 29 s; the base query with the J1 negations written `(not C)`
  27 s; the same with the inverse comparison 41 s; the new query 42 s.
  The two hand-written forms are identical after preprocessing, so the
  gap comes from the order alone. With a fixed SAT phase the ranking
  flips (`always_false`: the new query needs fewer conflicts).
- hpack-huff-fill-reach and hpack-huff-fill-erase-proof-noaxiom differ
  from base in two atoms. z3 on the `--smt2` query shows no gap (10-13 s
  for base and new). In sea-vc, which builds the terms in another order,
  base solves in 5 s on hpack-huff-fill-reach and new in 16 s; the
  unchanged base query itself takes 5 s in sea-vc and 10 s on the
  command line.
- Yices and Bitwuzla are faster on the new txn-pf-v1-writes query (14.7
  -> 9.7 s, 9.3 -> 7.5 s).

No negation form is preferred: either one is fast or slow depending on
the order z3 sees. Timings on these jobs should be compared across term
orders (sea-vc and the command line, or reordered queries), not from
one order per build. Several jobs also cross z3's 300 MB aig guard
(`smt.aig-limit-exceeded`) in sea-vc, so the in-process solve skips the
steps after bit-blasting that the command line runs: txn-pf-v1-writes,
txn-pf-v1-reads, txn-pf-v1-mut-idx, txn-pf-v1-mut-read,
txn-pf-v1-reach-acct, txn-pf-legacy-mut-read (base only) and vcc
hash_table_eq, with and without K8.

Where they run: the folders and patterns are the ops' own (canonicalize,
sea-canonicalize, and the folders in sccp). `sea-normalize-bool` applies
the same rewrites to the i1-result ops only, in the VC lowering after the first
sccp and before its cse: cse then merges a new inverse comparison with
the one the program had, and the first `sea-assume-fold` sees one value.
The `--check-inb` job runs it at the same point of its own pipeline
(after sccp in each optimize stage, before cse and sea-assume-fold); its
parts after sea-split-asserts get canonicalize only, on a program
already normalized. `sea-vc --lower-disable=normalize-bool` leaves the
early run out in both (canonicalize still applies the rewrites later,
after the fact fold); `sea-vc-lower{normalize-bool=false}` likewise.

The pass runs the rewrites on every candidate, then in rounds on the
negations still left that the row applies to, until there is none (at
most 8; a rewrite left after that fails the postcondition). One round is
not enough: the negation row depends on the comparison's other uses, not
on the xor, so a rewrite that drops such a use (the driver erasing a
dead select of the comparison, an `icmp ule c, true` of it folding to 1)
enables the xor, and MLIR's greedy driver then revisits the comparison
only, whose patterns are not the xor's. The other rows depend on their
operands only: those folds read operand values, not defining ops (except
an i1's zext / sext), so a negation rewritten in a later round enables
only another negation, which the next round's walk finds. A later round
lists the negated comparison with its xor, so that the driver erases it
once it is dead. Canonicalize iterates to a fixpoint and was not
affected; the postcondition caught the gap on the output of
sea-recover-asserts, which left a dead or.cond select.

Checked: the i1 identities by `check-semantics.py --fold`; every case
of the icmp row (an i1, its zext or sext, the edge constants of widths 1,
2, 3 and 8, either side) and of the inverse comparison (every predicate,
widths 1-3) against the interpreter by `utils/check-bool-normal-forms.py`
(`test/Transforms/bool-normal-forms-exhaustive.test`).

Not in K8, and why:

- `select c, x, false` / `select c, true, x` -> `and` / `or`: measured
  and rejected before ("Select form" in AssumeFold.md); unchanged.
- `select c, false, true` -> a negation form: no occurrence in the public
  suites; left out until one shows up.
- the negation of a comparison with other uses: inverting it would add a
  second comparison of the same operands. The program keeps `xor c,
  true`. A variant that replaces the xor by an inverse comparison that
  already dominates it needs dominance in the rewrite; open.
- `xor c, true` of a non-comparison (a select, an and / or, a block
  argument, a nondet): there is no smaller MLIR form. Its VC term stays
  `(= (bvxor X #b1) #b1)`; the term rewriter could make it `(= X #b0)`
  (and, for `X = (ite p #b1 #b0)`, `(not p)`). That is a rule of the VC
  rewriter (BvRules.hh), not of this table: open.
- arms swapped under a negated condition (`select (xor c, true), a, b` ->
  `select c, b, a`, and the same for cond_br): every such select in the
  public suites is an and / or form, which the swap would turn into a
  form matchConnective does not read, and a marked cond_br of a merged
  assert has a fixed edge order; left out.
- `icmp ult a, b` vs `icmp ugt b, a` (one comparison written two ways):
  a canonical operand order needs an order of SSA values; few
  occurrences; left out.
- arithmetic shapes (shl vs mul, forms for bit-blasting vs int-blasting):
  they depend on the solver; they belong to the VC / arena rewriter.

Open choice: three negation forms remain. `xor x, true` (LLVM's, the
exporter's, J1's) stays where x is no single-use comparison; `icmp ne x,
true` is K8's for the compares of x it rewrites; the inverse comparison
is K8's for `xor c, true` of a single-use comparison c. Which one a
negation of c ends in depends on the form it was written in: `icmp eq
(zext c), 0` becomes `icmp ne c, true`, which no row inverts, while `xor
c, true` becomes the inverse comparison. cse merges negations within one
form only. K8 picks `ne x, true` because its VC term is `(not (= x #b1))`,
over the atom `(= x #b1)` that every use of x as a condition already has
(`SeaOpSem::toBool`); `icmp eq x, false` would give `(= x #b0)`, a second
atom of x, and a first version with it made 7 stellar queries 1-2 nodes
larger. Rewriting every `xor x, true` to `icmp ne x, true` is not in K8:
without `--simplify` the xor form is one node smaller, with it the icmp
form is a Boolean `not`. A VC rule that gives both the same term would
let one of them be the only form.

### L1: i1 facts of checks

| id | needs | rewrites | result |
|---|---|---|---|
| F1 | `v = k` from an assume or assert A, by D1-D6; A properly dominates U; U uses `v` | that operand of U | `sea.const k`, without a location |

Every kind of use: branch and select conditions, connective operands,
values passed to block arguments, conditions of later checks. Exact by the
region: the operand reads the same value in every execution that executes
U. Operands only; K2, K4, K5, K6 then act on the constants.

### L2: i1 facts of edges, select form

| id | needs | rewrites | result |
|---|---|---|---|
| F2 | `v = k` holds on entry of B (entry rule), by D1-D6; U is in a block B dominates; U uses `v` | that operand of U | `sea.const k` |
| N1 | `select c, x, 0`, all i1 | nothing: read as `and c, x` by D1, D2 | (none) |
| N2 | `select c, 1, x`, all i1 | nothing: read as `or c, x` by D1, D2 | (none) |

N1 and N2 use no fact and rewrite nothing: the select and the connective
are one function on i1 (no poison in sea), so the fact collectors read the
select form as the connective, and the program keeps its select. A
rewrite to `and` / `or` was measured and rejected: it made VCs larger,
because `and c, 0` and `and 1, x` have no folders yet while the select
folders do (AssumeFold.md, "Select form").

### L3: integer equalities

| id | needs | rewrites | result |
|---|---|---|---|
| F3 | `x = K` by D7 from a fact of L1 or L2; U in that fact's region; U uses `x` | that operand of U | `sea.const K` |

### L4: dead edges

An edge is *dead* if no execution that takes it is observed:

- by its arguments: the target has a `sea.assume`, before its first
  assert or halt, whose condition is 0 when the edge's constant arguments
  are put in (evaluated by `evalPureOp` over the pure ops of the target
  that compute it);
- by its target: every path from the target stops (a `sea.unreachable`,
  an `assume 0`, a dead edge) before an assert or a halt.

| id | needs | rewrites | result |
|---|---|---|---|
| J1 | `cond_br c, ^t, ^f`, one edge dead | the branch | `sea.assume` of the other edge's condition (`c`, or `xor c, 1`), then `sea.br` on the live edge |
| J2 | a branch with no live edge | the branch | `sea.unreachable` |

Exact for the safety query: an execution on a dead edge blocks before any
assert or halt, so it is not observed; the observed executions are the
same, with the same values and failures. The side condition "before its
first assert or halt" is what makes this sound: with an assert between the
edge and the assume, an execution on the edge can fail that assert, and
pruning the edge would lose the failure.

Not exact for reachability: a prefix that blocks later still reaches the
sites on the dead edge. These rows are off under `sea-vc --reach`.

J1 on a marked branch of a merged assert whose continue edge is dead:
`assume !P`, then the marked br with the assert id into the landing block.
The assume J1 makes is a source of L1 for the ops it dominates, so L4 runs
in rounds with L0-L2.

### L5: ranges (off by default)

| id | needs | rewrites | result |
|---|---|---|---|
| G1 | the range of an icmp, an i1 `and` / `or` / `xor`, or a select's condition, at the op P, is one value; the range uses B1-B3 of facts whose region contains P (any source above: assumes, asserts, edges) | P (the icmp or i1 op), or the select | `sea.const`, or the arm |

The fold is at the definition P, for all its uses, so the fact's region
must contain P, not only a use. (Implemented today: B2 with a constant
side and B3, from assumes and asserts that properly dominate P.) The
range walk reads nsw / nuw flags, which are trusted: G1 is exact given the flags, and can be stronger than the VC's
encoding of the same ops (docs/design/RangeFold.md).

## Fully simplified at level L

A program is fully simplified at level L if no row of levels 0 to L
applies at any op of a block reachable from the entry. For L1 that reads:
no constant check or branch, and no operand of a non-constant value that a
properly dominating check fixes through D1-D6.

It is a property of a program, checked without running a pass: collect
the facts, test every use. The postconditions of `sea-assume-fold`,
and `sea-prune-edges` each check their own rows on
their own output. The lowering's output should be fully simplified at the
level its switches select; a later pass that makes a new constant or a new
assume (J1) can break an earlier level, which is why L4 runs rounds.

Fully simplified at level L does not say that no simplification is left.
Known cases outside every row, each listed in its pass's note:

- the cond_br's own edge operands (`cond_br %c, ^a(%c), ^b`): the fact
  holds on the edge, the operand is not in a block the target dominates;
- a join whose edges fix a value by checks only (each sibling assumes it):
  the entry rule takes its candidates from cond_br edges;
- `select c, 0, x` and `select c, x, 1` (they need a negation);
- an edge whose non-constant argument a dominating fact fixes (L4 after
  L3);
- an assume that post-dominates a branch on its value: below.

## Not in the table: facts from later assumes

Every source above gives a fact about what is true *after* it. An assume
also says something about the executions *before* it: the ones that reach
it with its condition 0 block there. It is tempting to use `c = 1` at an
op the assume post-dominates. That is not a fact in the sense of this
note: `c` can be 0 at that op in an execution, and the execution is real
up to the assume. A fold of `c` to 1 there is wrong whenever something
between the op and the assume observes the execution:

- an assert between them can fail with `c = 0`; after the fold that
  failure is gone, or the assert that fails first changes;
- a halt between them ends a run that the fold has changed;
- post-dominance computed to the exit does not see either: it must be
  taken to the first assert or halt, per path.

The one use of this reasoning the table admits is L4, in a form that
changes control only and carries its side condition: an edge is removed
when every execution on it blocks before any assert or halt. It never
gives a value at an earlier op. A branch that such an assume makes
one-sided is folded by J1 turning the branch into an assume, which is then
an ordinary source of L1 for what it dominates. A general row for
post-dominating assumes would need a second region notion (holds for the
executions that are observed, at the ops from which no assert or halt is
reached before the assume) and its own argument for failure attribution.
Until that is written and checked, `vc.assumed-branches` reports such
branches and no pass folds them.
