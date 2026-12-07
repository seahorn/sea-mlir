# Recovering assertions from SeaHorn's error block

`sea-recover-asserts` (`lib/Transforms/RecoverAsserts.cpp`) is the inverse
of `sea-merge-asserts` on programs exported by SeaHorn. SeaHorn gives a C
program one error location; the pass puts one `sea.assert` back at each
place where a path enters that location. `sea-split-asserts` can then make
one query per assertion (with the earlier assertions assumed), and
`sea-merge-asserts` (part of `--lower`) gives back a one-assert program.

Status: prototype. The pass and its tests exist; no `sea-vc` flag drives
it yet (see "Command line").

## What SeaHorn exports

`sassert(X)` expands to `(X) || (__VERIFIER_error(), 0)`. SeaHorn's
pipeline turns every error call into a branch to one error block, slices
the program to the paths that reach it, and the exporter writes the error
block as `sea.assert 0; sea.halt`. The exporter does not export the
per-assertion calls (`verifier.assert`, `sea.assert.if`) today. Every
exported vcc job (the `vcc` benchmark family, 234 programs) has exactly
one `sea.assert`: the constant 0 before the only `sea.halt`.

The paths into the error block take three shapes.

**Edge.** A branch whose pass side still reaches the error (a later
sassert, a later bounds check) stays a `cond_br` into it. From
`byte_cursor_advance` (harness lines 38-40 are sasserts; `^bb61` is an
empty block that branches to the error block):

```mlir
^bb48:
  sea.cond_br %v95, ^bb49, ^bb61 loc("...harness.c":38:9)
^bb49:
  sea.cond_br %v96, ^bb50, ^bb61 loc("...harness.c":39:9)
```

SeaHorn's fat-pointer bounds checks (the `fpf` pipeline) have the same
shape, without a location on the branch:

```mlir
  %v46 = sea.ptr.dereferenceable %v44, %v45 : !sea.ptr<64>, i64 loc("_29"("seahorn/lib/utils.c":49:21))
  sea.cond_br %v46, ^bb19, ^bb61
```

**Assume.** A branch whose pass side can no longer reach the error was
pruned by the slicing to `assume !X` and a branch towards the error. From
`add_size_checked` (harness line 16 is a sassert):

```mlir
^bb8:
  ...
  %v32 = sea.select %v27, %v30, %v31 : i1 loc("_11"("...harness.c":16:13))
  %v33 = sea.const 1 : i1
  %v34 = sea.xor %v32, %v33 : i1
  sea.assume %v34 loc("...harness.c":16:13)
  sea.br ^bb9 loc("...harness.c":16:13)
^bb9:
  sea.br ^bb10
^bb10:
  %v35 = sea.const 0 : i1
  sea.assert %v35
  sea.halt
```

A sassert that the optimizer proved is an assume of a constant 0
(`is_power_of_two`: `sea.assume (1 xor 1)`, then the error).

**Merged condition.** `-O3` merges adjacent sasserts into one branch
(`or.cond`). The exporter keeps the value name as the location:

```mlir
  %v449 = sea.const 1 : i1 loc("or.cond")
  %v450 = sea.const 0 : i1 loc("or.cond")
  %v451 = sea.select %v449, %v446, %v450 : i1 loc("or.cond")
  sea.cond_br %v451, ^bb158, ^bb165
```

## The transformation

Let E be the error block. F is decided on the ops, never assumed for E.
A blocking op can end an execution without a failure: `sea.assume` (of
0), `sea.unreachable`, `sea.halt`, a premise assert (`sea.premise`: its
failure is not the property's), and every op that sea-vc's lowering turns
into an assume (listed under "Exactness"). An ordinary assert is not
blocking: it fails, or the execution goes on.

If E holds an assume before its `assert 0`, entering E fails only if the
assume holds. `sea-sink-assumes` produces this shape, and SeaHorn's
unified assumes give the same one. In that case E is split right after its
last blocking op: the head becomes an ordinary block (an assume site
under the rule below) and only the tail is E. On that shape every path
goes through E's head, so the result is one assume site and nothing more
is recovered.

The failing region F is the least set of blocks that contains E and every
block with no blocking op whose successors are all in F. On every path
from a block of F to E's `assert 0`, an execution can only fail an assert
or go on, so an execution that enters F fails. F is a least fixpoint, so a
cycle of empty blocks that never reaches E is not in it. An assert inside
F (a marker in E, say) is erased with F: it fails only executions that
fail anyway.

A site is an edge into F from a block B outside F that the entry reaches.
Blocks that the entry does not reach give no site, no residual edge and
no marker; they are erased.

| shape | input | output |
|---|---|---|
| edge | `cond_br c, ^t, ^f`, exactly one target in F | `assert c'; br <other target>`, where c' = c if ^f is in F and `not c` if ^t is |
| assume | B ends in a branch into F (a `br`, or a `cond_br` with both targets in F), and B's last check or blocking op is `assume a` (no assert and no blocking op after it) | `assert (not a)` in place of the assume; B ends in `sea.unreachable` |
| residual | any other edge into F (B's last check or blocking op is an assert or an op the lowering turns into an assume) | unchanged; E stays (warning `recover-asserts.residual`) |

`not a` removes an existing `xor 1` (`assume (X xor 1)` becomes
`assert X`) instead of adding another one. Blocks that the entry no longer
reaches (F, unless a residual edge keeps it) are erased. If the entry
block is in F, every execution fails: the pass warns
(`recover-asserts.entry-fails`) and changes nothing.

### Exactness

Each rewrite has the same set of failing executions as the input:

- edge: an execution takes the edge into F iff c' is 0 at the branch,
  and it fails (at an assert in F or at E) iff it takes that edge. The
  recovered assert fails at the same point under the same condition. Otherwise both versions continue to
  the same target with the same block arguments.
- assume: an execution that reaches `assume a` with a = 1 continues into
  F and fails; with a = 0 it is blocked. After the rewrite, `assert (not
  a)` fails iff a = 1, and with a = 0 it reaches `sea.unreachable`, which
  is also blocked. The ops between the assume and the branch contain no
  check and no blocking op, so they neither block nor fail an execution.
  An assert or a blocking op after the assume would: with a = 0 the input
  blocks first, while the rewrite would run the assert, and with a = 1 the
  input can block at the op, while the rewrite fails. Such a block is
  residual.

So the recovered program fails iff the input fails, execution by
execution. This holds for the IR and for sea-vc's lowering of it, because
the ops that a lowering pass turns into a `sea.assume` count as blocking:

- an allocation (`sea.alloca`, `sea.malloc`) of non-constant size:
  sea-place-static assumes that it fits its room (`symbolic-size=assume`,
  the default; `=assert` makes a premise assert, which blocks too);
- a `sea.memset` or `sea.memmove` of non-constant length:
  sea-expand-memset assumes a bound (mode `assume`; it runs without
  `--seam`);
- a `sea.box.all`: sea-lower-box-all assumes its fresh index is in the
  box;
- an op with a no-wrap flag (`nsw`, `nuw`): sea-wrap-flags with
  `mode=assume`. It is not part of sea-vc's lowering; the op counts so
  that a later run of the pass keeps the recovery exact;
- the seaimp forms of the allocations and memory operations, when any
  integer operand is not a constant.

The other passes of the lowering that create assumes (sea-prune-edges,
sea-merge-asserts, sea-split-asserts, sea-sink-assumes, the unroll cut
query) turn existing branches and checks into assumes. They do not turn
an op of F into one. `sea-check-ptr-index` with `assume-asserts` turns
asserts into assumes; it is a job of its own, which drops the program's
asserts. Counting more ops as blocking than necessary is still exact: a
block that holds one only stays out of F. On vcc the counts do not change
(F there holds only empty forwarding blocks and E).

The pass does not rely on a premise, so it adds no `assume.*` line.

### What split-asserts adds

`sea-split-asserts` makes part i from assert i, with every other assert
turned into an assume and the program cut to assert i's cone (its block
and that block's ancestors). The cone of a site contains only sites that
come before it on some path. In the sliced program, a later site is never
an ancestor. Part i therefore asks: "is there an execution that reaches
site i with its condition false, while every earlier site on its path
held?" This is the lemma chain (`assert L1; assert L2` assuming L1). The
first site that an execution fails belongs to a part that fails, so the
program is safe iff every part is. The assumed earlier sites are sound
because a part only assumes facts that another part checks.

Consider SeaHorn's pruning. A site whose pass side cannot reach the error
(the assume shape) ends in `sea.unreachable`. Nothing after it is
checked, so no later part can assume it. This loses nothing: no later
site lies on that path.

### Round trip with sea-merge-asserts

The recovered form is what `sea-merge-asserts` accepts: any number of
asserts and at most one halt (none when there is no residual edge).
`merge(recover(P))` is close to P:

- An edge site becomes `cond_br c', ^cont, ^land` with `assume c'` in
  `^cont`. This is P's branch with a landing block and a redundant
  assume.
- An assume site becomes `cond_br (not a), ^cont, ^land`, and `^cont` is
  blocked. Canonicalize folds this to P's `assume a` and a branch to the
  failure.

`test/VC/recover-asserts-roundtrip.mlir` checks that P, recover(P) under
`--lower`, and the parts of the split all give the expected verdicts, and
that merge(recover(P)) has one assert right before its one halt.

## Merged conditions (-O3 `or.cond`)

The option `split-conjuncts` is on by default; `=false` gives one assert
per site. A recovered condition that is a conjunction becomes one assert
per conjunct. Conjunctions are `and`, `select c, x, 0`, a negated `or`, or
a negated `select c, 1, x`; the walk goes through `xor 1` negations. The
error edge of `or.cond` is taken when either failing condition holds, so
the assert is `not (p or q)`, which becomes `assert (not p); assert (not
q)`. This is exact: `assert a; assert b` fails on the same executions as
`assert (a and b)`. Only the condition of a recovered site is split, never
another branch of the program. Each conjunct takes the location of its
defining op when that location has a source position, and the site's
location otherwise. A conjunct that is the constant 1 (an arm that sccp
has not folded, as in the excerpt above) gets no assert. A site whose
conjuncts are all 1 gets no assert at all and is counted as `trivial`.

What stays one assert:

- a condition joined through the CFG (`a && b` evaluated with branches
  and joined by a block argument): the pass does not look through block
  arguments; 57 sites in vcc branch on a block argument;
- a disjunction of passing conditions (`assert (a or b)`), or any shape
  that is not and/or/select/xor-1 (e.g. `xor a, b`);
- a condition that the optimizer rewrote arithmetically (e.g. two range
  checks folded into one unsigned compare). Reshaping arithmetic belongs
  to the rewriter, not to this pass.

What cannot be recovered at all:

- a sassert that the optimizer proved: it is gone, or it is an assume of
  constant 0 (a trivial site, 44 in vcc);
- the number of source sasserts: unrolling, inlining and jump threading
  copy a sassert into several sites, and one site can hold several
  sasserts that do not have the and/or shape;
- a source position that the export does not have. 470 of the 7527 vcc
  asserts have none (no debug location on the branch or on the condition
  op); they show their `.mlir` position.

## Locations

A recovered assert takes, in this order:

1. the branch's location (edge) or the assume's location (assume), if it
   has a source position;
2. otherwise, the location of the condition's defining op, if that has a
   source position;
3. otherwise, the branch's or assume's location as it is.

The location is kept whole, with `callsite(... at ...)` when the exporter
wrote one (newer exports do, e.g. the `-fill` jobs). Older exports give a
sassert inside an inlined helper the helper's line only (`seahorn/lib/
utils.c:40:5` in `byte_cursor_advance`), so the sites of different calls
share one location. Each recovered assert carries `sea.recovered = "edge"`
or `"assume"`. A replay reports the assert's location as `assert-op` and
the condition's defining op as `assert-at` (`sea-vc --agent`, LOCATIONS).

## Markers (mode B)

In SeaHorn's vacuity configuration (`-DVACCHECK`), `sassert(X)` is
`verifier.assert(X)` plus the branch to the error. `verifier.assert` marks
the exact assertion site. The exporter drops it today. If an exporter
option writes it as `sea.assert X` and keeps the error block, the pass
treats every assert in a reachable block outside F as a marker. Mode B is
always on. The pass runs the structural recovery and then cross-checks:

- A recovered assert whose condition equals a marker's condition (up to
  `xor 1` negations), with the marker dominating it, is matched. It
  becomes `sea.assume`. This is exact: the marker already failed every
  execution in which the condition is 0 at that point. The marker is the
  assert that remains, at the source site.
- A recovered assert with no matching marker stays an assert (warning
  `recover-asserts.unmatched-site`). Examples are a bounds check, or a
  sassert whose marker the optimizer moved.
- A marker that matches no site stays (warning
  `recover-asserts.unmatched-marker`). An example is a sassert whose
  branch the optimizer folded but whose marker survived.

The counts are `markers` and `matched`. If the export instead keeps the
markers and cuts the error paths (no error block), the program already
has one assert per site. The pass leaves it as it is, with warning
`recover-asserts.no-error-block`.

Open: no vacuity-mode export exists yet, so the marker form above is an
assumption about a future exporter option, tested only on hand-written
input (`test/Transforms/recover-asserts.mlir` @markers). The match uses
SSA identity of the conditions. A marker whose condition the optimizer
computed separately from the branch condition (two `icmp` ops) does not
match, and the result is a duplicate check, not an error.

## Where it runs

On the exported program, before everything else:

- **Unroll.** vcc exports are loop-free (SeaHorn unrolled them). The pass
  is structural and also accepts CFG loops (F is a least fixpoint). It
  refuses `sea.loop` (`recover-asserts.loop-op`; run sea-inline-loops
  first), as merge-asserts does. Run it before `--unroll`: `sea-unroll`
  copies asserts with their contexts. `sea-split-asserts` needs the
  unrolled, loop-free program (`split-asserts.cycle`).
- **--lower.** `sea-merge-asserts` in the lowering merges the recovered
  asserts again. `sea-assume-fold`, which runs before the merge, uses the
  recovered asserts as facts. An edge site gives the same fact that the
  edge gave before (`by-edge` becomes `by-assert`). With
  `split-conjuncts=false`, the lowered query of recover(P) equals P's up
  to block names (hypothesis, `utils/query-diff.py --project-blocks`).
  With the default, the conjunct asserts add blocks after the merge, so
  the query differs (add_size_checked does), while failing on the same
  inputs (checked in both directions on three vcc jobs).
- **--reach.** Reach targets are check sites. Recovery turns `assume !X`
  targets into assert targets. An assert inside F has no reach target
  after recovery, and no failure target with `--reach-failures`: every run
  that reaches it fails anyway. With `--reach-failures` each recovered
  assert gets a failure target. The question "can sassert i fail" becomes
  a reach query. The reach-site lists of P and recover(P) differ.
- **seaimp exports** (`--horn-sea-mlir-mem-ssa=erase`): seaimp ops are not
  checks, so the pass works unchanged. It is not tested on them.

## Command line

Today:

```bash
sea-opt job.mlir --sea-recover-asserts -o rec.mlir           # k asserts
sea-vc rec.mlir --lower ...                                  # merged again: one query
sea-opt job.mlir --sea-recover-asserts --sea-split-asserts -o parts.mlir
sea-vc parts.mlir --program=main.assert<i> --lower ...       # one query per part
```

`sea-vc` reads a module of several programs and checks the one that
`--program` names. Merge is part of `--lower`. Split is user-facing only
through `sea-opt`; inside `sea-vc` it drives the `--check-inb` job
(`tools/sea-vc/CheckInbJob.h`), which runs each part as its own process.

Proposed, not built:

- `sea-vc --recover-asserts`: run the pass first, before `--unroll` and
  `--lower`, and print `vc.recover-asserts: edge= assume= residual=
  conjuncts= trivial= markers= matched=`.
- `sea-vc --split-asserts`: one query per part, the `--check-inb` driver
  without the bounds instrumentation. It prints a result line per part
  with the part's assert location, and the program's answer (sat if a part
  is sat, unsat if every part is).

## Open choices

1. `split-conjuncts` is on by default. With it, k counts conjuncts, not
   source sasserts. One `sassert(a && b)` becomes two asserts at
   one line.
2. Residual edges keep E, which `sea-merge-asserts` then reports as
   `fold.assert-false` (k > 1 asserts). The alternative is an `assert 0`
   at the end of each residual block, with that block's location. vcc has
   no residual edge.
3. Bounds checks and sasserts are recovered alike. In vcc, 5908 of the
   7527 recovered asserts check `sea.ptr.dereferenceable`. Tagging them
   (`sea.recovered = "bounds"`) would let a split or a report treat them
   apart. The rule "condition is a dereferenceable" is a heuristic,
   because a harness can sassert one.
4. Print ops in F (counterexample prints on the failing path) are erased
   with F. No vcc job has any. Moving them before the recovered assert is
   possible.
5. Locations without a source position (470 in vcc): the nearest located
   op before the site is a candidate, and a heuristic.
6. The mode B marker form is an assumption (above).
7. Mode B is always on. Every assert in the input other than E's (outside
   F) counts as a marker, so a program with ordinary extra asserts gets
   `unmatched-marker` / `unmatched-site` warnings. These warnings are
   noise; the result stays exact.

## Measured on vcc

On all 234 vcc jobs (`sea-opt --sea-recover-asserts`, no solver), the
pass found 7244 sites: 6893 edge, 351 assume, 0 residual, 44 trivial. It
produced 7527 asserts, 455 of them made by splitting conjunctions. The
number of sites per job ranges from 1 to 645. No job was
refused.

On 12 jobs (11 safe smoke jobs and `mem_realloc_unsafe`), with
`--lower --seam --widen-memory=8`, P and recover(P) gave the same verdict
(11 unsat, 1 sat). The split gave 91 parts: in the 11 unsat jobs every
part was unsat, and in `mem_realloc_unsafe` 1 of 2 parts was sat.
