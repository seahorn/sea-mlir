# Recovering assertions from SeaHorn's error block

`sea-recover-asserts` (`lib/Transforms/RecoverAsserts.cpp`) is the inverse
of `sea-merge-asserts` on programs exported by SeaHorn. SeaHorn gives a C
program one error location; the pass puts one `sea.assert` back at each
place where a path enters that location. `sea-split-asserts` can then make
one query per assertion (with the earlier assertions assumed), and
`sea-merge-asserts` (part of `--lower`) gives back a one-assert program.

Status: prototype. `sea-vc --recover-asserts` runs the pass and
`sea-vc --split-asserts` checks the recovered asserts one part at a time
(see "Command line").

## What SeaHorn exports

`sassert(X)` expands to `(X) || (__VERIFIER_error(), 0)`. SeaHorn's
pipeline turns every error call into a branch to one error block, slices
the program to the paths that reach it, and the exporter writes the error
block as `sea.assert 0; sea.halt`. The exporter does not export the
per-assertion calls (`verifier.assert`, `sea.assert.if`). Every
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

Ops the rewrite leaves dead are erased too: the condition of a replaced
branch or assume when nothing else uses it, and then its operands' ops
that this leaves dead (the select and constant arm of a split `or.cond`,
the `xor 1` of an `assume (X xor 1)`), the negation the pass built for a
whole condition that its conjuncts' asserts replace, and the ops of
reachable blocks that only an erased block used (a print in E). Only
ops without side effects go (a `sea.nondet` stays), and never an op
that was dead in the input.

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
location otherwise. The second and later compares of merged sasserts
often have none: when SimplifyCFG folds a sassert's branch into the one
before it, it hoists the compare and drops its debug location, and the
selects and the branch carry the first sassert's position (clang 23
`-O3 -g` on three adjacent sasserts). Those conjuncts then show the first
sassert's position; the program holds no other position for them. Each
assert made of a split condition carries `sea.recovered_conjunct =
array<i64: i, n>` (conjunct i of the site's n, from 1), and
`--split-asserts` shows it on the part's line as `conjunct=i/n`, so
parts at one position stay apart. A conjunct that is the constant 1 (an
arm that sccp has not folded, as in the excerpt above) gets no assert. A
site whose conjuncts are all 1 gets no assert at all and is counted as
`trivial`.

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
share one location. The negation the pass builds (`not c`, its `true`
constant) takes the location without its NameLoc names: the location may
be c's own, and c's name must not name `not c` (a weak print of it would
show the negated value; FactFolds.md K8). Each recovered assert carries
`sea.recovered = "edge"` or `"assume"`. A replay reports the assert's
location as `assert-op` and the condition's defining op as `assert-at`
(`sea-vc --agent`, LOCATIONS).

## Markers (mode B)

In SeaHorn's vacuity configuration (`-DVACCHECK`), `sassert(X)` is
`verifier.assert(X)` plus the branch to the error. `verifier.assert` marks
the exact assertion site. SeaHorn's exporter drops it, by design, and no
producer emits markers. Mode B is an option, off by default
(`sea-recover-asserts{markers=true}`, `sea-vc --recover-asserts-markers`),
kept to be judged by use. Without it, the other asserts of the input are
left alone and nothing is reported about them. With it, the pass treats
every assert in a reachable block outside F as a marker, runs the
structural recovery and then cross-checks:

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

Open: the marker form above is an assumption about an export that keeps
`verifier.assert`, tested only on hand-written input
(`test/Transforms/recover-asserts-markers.mlir`). The match uses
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
  It also refuses a module with `sea.lemma` or `sea.apply`
  (`split-asserts.lemma`): an application after a program's last assert is
  in no part, so its requires would be checked by none. Lower the lemmas
  first (`sea-lower-lemmas`; `sea-vc --split-asserts` does).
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

```bash
sea-vc job.mlir --lower --recover-asserts ...                  # one query
sea-vc job.mlir --lower --recover-asserts --split-asserts ...  # one per assert
```

`--recover-asserts` runs the pass on the selected program first, before
`--summarize-loops`, `--unroll` and `--lower`, and prints
`vc.recover-asserts: edge= assume= residual= conjuncts= trivial= markers=
matched=` (with `program=` when it recovers several programs). The pass
refuses a `sea.loop` (`recover-asserts.loop-op`), so the flag does not
combine with `--summarize-loops`, nor with `--unroll` on a program with
`sea.loop`; CFG loops are fine. `--recover-asserts-markers` turns on mode B. It needs `--lower`
(the recovered program is not in BMC form) and is refused with the jobs
that drop the program's asserts (`--check-inb`, `--check-align`,
`--check-ptr-index`; error `vc.recover-asserts-job`).

`--split-asserts` is the `--check-inb` driver
(`tools/sea-vc/CheckInbJob.h`) without the bounds instrumentation: the
lowering up to the fold of facts, `sea-split-asserts`, then each part
lowered to the end and run as a sea-vc process of its own, with the
command line's solver and options. It prints, per part as it ends,

```text
split-asserts.part: <i> at=<loc> [inlined-at=<loc>,...] [name=<name>] [conjunct=<i>/<n>] [ctx=[i,...]] assumed=<n> result=<r> status=<s> time=<s> [solve-time=<s>] [fail-at=<loc> [fail-at-inlined=<loc>,...]] [error=<kind>]
```

`at=` is the part's assert location (the recovered sassert's; of an
inlined one, its innermost position, and ` inlined-at=` its call sites,
innermost caller first), `name=` the name of that location when it has
one (a `loc("<name>"(...))`; on a recovered assert, the exporter's name
of the condition's value),
`conjunct=` (only on a part made of a split condition) which conjunct of
how many it is, `ctx=` (only on a copy `--unroll` made of an assert in a
loop; jsonl `ctx`, the manifest's part entry `ctx`) the context of the
copy, as on the `nondet:` lines (Unroll.md, "Names"), and `assumed=` the number of asserts on a path to it
that the part assumes. The model lines of a part that printed them (a sat
answer; a part whose replay is impossible may print them too) follow its
line: the part's
`nondet:`, `memread:` and `print:` lines, each with ` part=<i>` at the
end (jsonl: the same records with field `part`).

An assert settled before any solver has a line too, `result=unsat
status=0` and no time:

```text
split-asserts.part: <i> at=<loc> [inlined-at=<loc>,...] [name=<name>] [conjunct=<i>/<n>] [ctx=[i,...]] [assumed=<n>] result=unsat status=0 folded=part|split
```

`folded=part`: the optimize of its own part folded its assert to true
(counted by `trivial=` on `split-asserts.split:`), in its place among
the parts; `folded=split`: the lowering before the split removed it or
folded it to true (counted by `folded=`; the job marks the asserts
before the lowering's first fold, so a literal true, `x == x`, a macro
call returning true and an unrolled copy its context settles get this
line), numbered after the parts, without `assumed=` (the facts it was
folded with are not tracked). Like a part, it holds under the asserts
before it. With the lines of the parts, every assert of the program as
given, and every premise assert the memory lowering made, has a line
(the manifest's `counters` count them, `asserts`);
`split-asserts.parts:` counts the parts run only. With
`--recover-asserts`, "as given" means after the recovery: a site whose
condition is constant true when it is recovered gets no assert (counted
by `trivial=` of `vc.recover-asserts:`), so no line.
`--split-asserts-log` adds `split-asserts.assumed: <i> <loc> ...` with
the asserts the part assumes: each by its location, its name when it has
one, its unroll context (`ctx=`) when it has one and `part=<j>`, the
part that checks it. A part that
`--split-asserts-max-time` did not start has a line with
`result=skipped reason=max-time`. The full set of lines is in
[the output formats](../reference/output-formats.md). Without
`--recover-asserts` a SeaHorn export has one assert, so one part.

The answer combines the parts as `--check-inb` does. A part's error status
(5, 2, 6, 4, 1, in that order, over a budget stop, 8) is the run's, with
`result: unknown`. Otherwise the result is sat if some part is sat (its
`at=` names the failing assert), unsat if every part is unsat and none
was skipped (`--split-asserts-max-time`), and unknown with status 3
otherwise. A part's sat is a counterexample of the program: it fails
assert i after passing every assert before it.

Under `--seam` (premises on, an abstract program), a sat whose replay
fails is classified on the abstract program, as in the one query: the job
writes the program before the lowering into its directory
(`abstract.mlir`) and each part runs with `--abstract-in`, so a part whose
run leaves an object reports `vc.seam-inb-spurious` with status 4, not a
replay mismatch (status 2). The other uses of the input program in the
one query (`--replay-original`, `--reach`) are refused with
`--split-asserts`.

`--split-asserts` does not run the range fold by itself (unlike
`--check-inb`, whose own fold is `--check-inb-range-fold`). With
`--range-fold=on` each part's lowering runs the fold; a part whose assert
it settles is `folded=part`. The parts' folds that met an `nsw` / `nuw`
flag are summed as `wrap-flags=` on the `split-asserts.split` line and
listed as `wrap-flags` in `split-asserts.under` (RangeFold.md).

`--split-asserts` needs `--lower` (`vc.split-asserts-config`) and is
refused with `--check-inb`, `--check-align`, `--check-ptr-index`,
`--check-shadow-start`, `--reach`, `--range-fold=check`, `--ptr-companion=check`,
`--unroll-check-cuts`, `--replay-original` and the options only the
`--check-inb` job reads (`--check-inb-dir`, `--check-inb-keep`,
`--check-inb-static`, `--check-inb-max-time`, `--check-inb-range-fold`)
(`vc.split-asserts-job`), and by `--summarize-loops`: jobs whose property
is not the program's asserts, checks the parts do not compose yet, or
options the split would ignore. It is also refused with an option that
writes one output every part would share (`split-asserts.unsupported`; the
list is in CheckInb.md) or `--rewrite-log`, with `--terms` and `--split-candidates` (a part
would give no answer), and with `--split` / `--split-leaves` by a value or
block name (`vc.split-job-name`). `--split-asserts-dir`
keeps the parts and the manifest, as `--check-inb-dir` does.

### Checking one assert

`--split-asserts-only=<selector>` checks one assert of the split, for
debugging and exploration. The selector is made of the fields of the
assert's `split-asserts.part` line, separated by blanks, so a selector
can be copied from the output of a run without the option:

| field | matches |
|---|---|
| `name=<n>` | `name=` (the location's name); a word without `=` is a name |
| `at=<loc>` | `at=`, as printed (`<file>:<line>:<col>`) |
| `inlined-at=<loc>,...` | `inlined-at=`, the whole list as printed |
| `conjunct=<i>/<n>` | `conjunct=` |
| `ctx=[i,...]` | `ctx=`, the unroll context of the assert's copy, compared as a context |
| `part=<i>` | the number after `split-asserts.part:` |

An assert matches when every given field equals its own; a field the
assert's line does not have (`name=` of an unnamed assert) matches
nothing. Exactly one assert must match. A name or location that contains a blank
cannot be written as a field; select it by `part=`. Unrolled copies of
one assert share `at=`, `name=` and `inlined-at=` and are told apart by
`ctx=` (a name alone matches every copy: ambiguous); `ctx=[]` is a
syntax error (an assert outside every unrolled copy has no `ctx=`).
With none the run stops with
error `vc.split-asserts-only-none`, with several with
`vc.split-asserts-only-ambiguous`, status 1 and no part run; both list
the candidates as selectors (the matches, or the first ten asserts). One
name at several call sites (a helper inlined twice) or several
conjuncts of one site are told apart by adding `inlined-at=` or
`conjunct=`, the copies of one assert by `ctx=`; `part=` tells apart any
two, but its number holds only for the same input and options. The
identity this promises: `at=` with `inlined-at=`, `conjunct=` and `ctx=`
names one assert of the program, unless two asserts of the input share a
location (one macro expansion: select by `part=`), for every run with
the same input and the same lowering options; the context of iteration i is the same for
every bound above i (Unroll.md), so a selector with `ctx=` survives a
change of the bounds. `name=` with `ctx=` names one when the name is
unique in the program as written (an application's `apply.L.k.requires`
is, Lemmas.md). A copy whose condition becomes constant after unrolling
has its `folded=split` line and is selected by `ctx=` like any other. A malformed selector (an unknown field, an
empty value, a field twice) is `vc.split-asserts-only-syntax`; the
option without `--split-asserts` is `vc.split-asserts-config`.

The selected assert is checked in its part of the full split: the
asserts before it on a path are assumed, as in every part, but here no
other part checks them. Its answer is the run's `result:`. A sat is a
counterexample of the program (it fails the assert after passing the
asserts before it); an unsat holds only under the assumed asserts, so
`split-asserts.under:` lists `earlier-asserts` when the part assumes any
(`assumed=` above 0) and for an assert settled before the split
(`folded=split`), whose folds may have used them. An assert settled
before the solver is selected like any other and prints its `folded=`
line; no part runs. The run prints `split-asserts.only: part=<i>
asserts=<n> unchecked=<n>` after `split-asserts.split:` and only the
selected assert's line; the split line keeps the counts of the whole
split. Only the selected part is resolved for `--split` /
`--split-leaves`, run, and written to `--split-asserts-dir` (the
manifest names the selection in `only`). The options refused with
`--split-asserts` (`--check-inb`, `--reach`, ...) stay refused.

### Workflow: lemma chains

1. Write the lemmas as `sassert`s in the C harness, in the order they
   build on each other, then the property.
2. Export with SeaHorn as usual (one error block), with assumes kept
   separate: the `sea yama -y sea-mlir-export` profile sets
   `horn-unify-assumes: false`, while a hand-made yama config or
   `--horn-unify-assumes=true` (SeaHorn's own vacuity configs, for one)
   merges every assume into the error block, and recovery then finds one
   assume site and nothing per sassert (see
   [Unified assumptions](../reference/limitations.md#programs-exported-by-seahorn)).
3. Run `sea-vc job.mlir --lower --recover-asserts --split-asserts
   --split-asserts-log <options>`.
4. Read the part lines: part k checks lemma k with the lemmas before it
   assumed. A sat part names the lemma that fails (`at=`, `fail-at=`); a
   part that times out (`result=unknown`) names the lemma to strengthen
   or split.

What else lemma chains need (grouping, reuse of answers across runs) is
left until there is use to learn from.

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
6. The mode B marker form is an assumption (above); the option is off
   by default and stays to be judged by use.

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

Through the command line (`sea-vc --lower --seam --widen-memory=8`, then
with `--recover-asserts`, then with `--recover-asserts --split-asserts`)
the three runs agree on all 12 jobs. The split lowers before it splits:
10 of the 91 recovered asserts fold to true there (`folded=10`), which
leaves 81 parts, all unsat but part 1 of `mem_realloc_unsafe` (sat, at
its second recovered assert, with the first assumed). The split runs
took 0.1 to 6.1 seconds each, against 0.1 to 1.9 for the one query.
