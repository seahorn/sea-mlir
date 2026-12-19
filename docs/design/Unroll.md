# Loops and functions by bounded unrolling (proposal)

Status: steps 1-5 implemented (the WTO, the context of sites, sea-lcssa,
sea-unroll, `sea-vc --unroll=k`, the interpreter's contexts and replay,
the cut check `--unroll-check-cuts`, also with `--check-inb` and
`--reach`); steps 6-7 proposed.
Decisions marked "proposed" wait for the maintainer; the decisions taken
are at the end.

sea-vc reads programs in BMC form: loop-free, no calls
([SeaImp.md](SeaImp.md), the BMC form check in `include/sea/VC/VCGen.h`).
This note proposes loops and functions in the input, removed by bounded
unrolling and bounded inlining before the VC lowering. A weak topological
order (WTO, Bourdoncle 1993) of the CFG fixes which blocks form a loop and
where it is cut. Unrolled copies, and the nondet sites they contain, get
names from their source plus a context, so a counterexample names the
source site and the iteration it came from.

## Goals

- Loops as plain control flow: back edges in the CFG of a `sea.program`,
  with `break`, `continue` (also of an outer loop) and early exit as
  ordinary branches. No structured loop op is required.
- Functions with calls; non-recursive calls are inlined, recursion is
  inlined to a bound.
- Deterministic: the same program and bounds give the same unrolled
  program, op for op.
- Bound-stable names for sites and blocks (scope in "Names").
- The bound is visible: a cut is never silent, and an answer that depends
  on it says so.

Not goals: loop invariants or summaries, loops in the VC itself, unbounded
verification.

## The weak topological order

A WTO of a CFG is a hierarchical order of its blocks: a sequence of
elements, each a block or a component `(h e1 ... en)` with a head `h` and a
WTO of the component's other blocks. Every cycle passes through the head
of a component that contains it. An edge `u -> v` with `v` not after `u` in
the order is a feedback edge: `v` is the head of a component containing
`u`. Bourdoncle's algorithm computes a WTO from a depth-first search in
O(nesting depth x edges) time (each component's body is searched again). Removing the feedback edges leaves a DAG, which is why the
unrolled program is loop-free.

For a reducible CFG the heads are the natural-loop headers, whatever the
search order: the WTO is the loop forest of `CFGLoopInfo`, and what the WTO
adds is a uniform treatment of irreducible CFGs. For an irreducible CFG
the head of a component depends on the search order. To keep that
deterministic:

- the search starts at the entry block and visits successors in the order
  of the terminator's successor operands (`sea.cond_br %c, ^t, ^f`: `^t`
  first);
- unrolling runs first in the lowering, on the program as read, before any
  pass can reorder blocks or swap branch targets;
- each component is named by its head's id, which must be stable: the
  head's `sea.block_ids` entry, or an id stamped by a pass that runs on the
  input as read. Position in region order is not used (any block insertion
  shifts it).

Loops that share a header are one component; the bound counts their
iterations together.

Implemented (step 2): `sea::Wto` in `include/sea/Analysis/Wto.h` (library
SeaAnalysis, no dependence on the sea dialect, so the unroller and the
interpreter can both use it), Bourdoncle's recursive algorithm run on an
explicit stack. Queries: the head of a component, the nesting depth of a
block, its innermost component, whether an edge is a feedback edge, and the
components an edge exits (innermost first) and enters (outermost first).
The CFG is irreducible iff some edge enters a component other than at its
head; the WTO is computed either way. `sea-opt
--sea-dump-loops=format=wto` prints it (`wto: ^bb0 (^bb1 ^bb2) ^bb3`,
`wto.cfg: reducible | irreducible block=...`; `format=wto edges=true` adds
the edge queries), naming blocks by the first entry of their
`sea.block_ids` when every block has a distinct one, by `^bbN` otherwise (`wto.names:` says which). On reducible CFGs it checks
the heads, depths and innermost loops against `CFGLoopInfo`;
`unittests/Wto` does so on random CFGs, and checks the irreducible flag
against the dominance characterization of reducibility.

First step: reducible CFGs only. An irreducible CFG is refused
(`unroll.irreducible`, naming a block of the cycle) until the head choice
above is implemented and tested.

## Before unrolling: loop-closed SSA

MLIR does not require loop-closed form, so a value defined in a loop may be
used after it:

```mlir
^h(%i: i32):
  sea.cond_br %c, ^body, ^exit
^exit:
  ... %i ...
```

After unrolling, `^exit` has one predecessor per copy of `^h` and as many
copies of `%i`, none of which dominates the use. So unrolling runs on
loop-closed SSA (LCSSA), made by a pass `sea-lcssa`:
for every WTO component, each value defined in it and used outside it is
passed on the exit edges into block arguments of the exit blocks, and the
outside uses read those arguments. Integers, pointers and memory versions
are treated alike: a memory version passed on an exit edge is still used
once, since only one edge of a branch runs.

- Nested components: inner exits first, then outer (the components an
  edge exits, `Wto::edge`, innermost first). A value of an inner loop used
  in the outer loop's body reads the inner loop's exit argument; one used
  after both loops reads the outer loop's exit argument, fed by the inner
  one's.
- Several exits, or exits that merge before the use: the outside uses are
  rewritten by on-demand SSA reconstruction (Braun et al., "Simple and
  Efficient Construction of Static Single Assignment Form", CC 2013),
  walking back from each use to the exit arguments; a join on the way gets
  a block argument, removed again when all its incoming values are one
  (exit arguments are never removed: they are the loop-closed form). The
  walk never enters the loop (it stops at the exit arguments) and stays in
  blocks the definition dominates. Upstream MLIR has no LCSSA or SSA
  updater for CFG regions (CFGToSCF has its own restricted form).
- Unreachable blocks are not in the WTO: their uses are left alone, and an
  edge from one passes the value itself (the verifier does not check
  dominance there).

`sea-unroll` then routes the values of each copied exit edge into the exit
block's arguments.

Both passes run at the seaimp level, before `sea-lower-seaimp`. seaimp
variables and region memories are not SSA values, so nothing about them
crosses a loop boundary: the unroller copies `seaimp.get` / `set` and the
region ops like other ops, and Mem2Reg builds their joins on the
loop-free result. sea-lcssa handles only the SSA values that do cross:
integers, pointers and Mem-SSA memory versions, in programs written in sea
form or in a mix of sea and seaimp. `seaimp.var` stays in the entry
block, outside every loop (its verifier).

## Unrolling by context

`sea-unroll{bound=k}` gives every block copy a context: the stack of the
iteration indices of its enclosing components, outermost first (calls add
entries, below). The edge rule, for an edge `u -> v` from the copy of `u`
with context `c`, in terms of `Wto::edge(u, v)` (`exits`, `entries`,
`feedback`), applied in this order:

1. drop the last |exits| indices of `c` (the components the edge leaves,
   possibly several levels);
2. on a feedback edge (`v` heads a component containing `u`, including
   `continue` of an outer loop), increment the last index, that of the
   component `v` heads; if it reaches k, the edge goes to the cut;
3. append one 0 per entered component.

An edge may do 1 and 3 at once: one that exits a loop straight into the
head of another loop drops the first loop's index and appends 0 for the
second (truncating `c` to `v`'s nesting depth would keep the first loop's
index for the second one).

Copies are created on demand from the entry: only reachable (block,
context) pairs exist. Cloning uses `IRMapping`; block arguments are cloned
with their blocks.

The bound counts head visits: k copies of a component give k executions of
its head, so a loop that tests at the head runs its body at most k - 1
times. Tests and documentation use this count.

Per-loop bounds (decision 2, implemented): `sea-unroll{bound=k
at=<head>=<k'>,...}` gives the component headed by `<head>` the bound
k' instead of k; in step 2 of the edge rule the last index is compared
with the bound of the component v heads. The head id is the one the cuts
report (`unroll-bound-reached: head=`), the first entry of the head's
`sea.block_ids` or the position id sea-unroll stamps. A loop inside
another gets its bound per iteration of the outer one, as with k. An id
that heads no loop of the program is error `unroll.unknown-head`, naming
the heads; a bound of 0 is `unroll.bound`. Names stay stable: the copies
of iteration i of a loop are the same for every bound of that loop above
i, whatever the bounds of the others. sea-vc takes them from
`--unroll-at=<head>=<k>` (repeatable) and from a loops file,
`--unroll-bounds=<file>` ([the loops file](../reference/loops-file.md):
the loop tree of each program with each loop's bound as versioned JSON,
written by `--unroll-loops-out` and by `sea-dump-loops{out= bound=
at=}`); the command line wins over the file, and `--unroll=k` is the
bound of every loop neither names (still required: there is no default).
The `unroll:` line and `assume.unroll-bound` add `at=<head>:<k>,...`
when some loop has its own bound, and keep their form otherwise. After a
cut check the loops file lists the reached cuts per loop, so a tool can
raise exactly those bounds and run again (test
`VC/unroll-loops-file.mlir`).

Size: a loop nest of depth d gives up to k^d copies of its innermost
body; recursion that branches gives exponentially many. sea-vc reports
the copies and cuts (`unroll: bound=k copies=n cuts=m loops=l`); the cuts
left after the lowering's folds are not reported yet.

Exits from several copies join at one block and make critical edges; the
lowering's existing `sea-split-critical-edges` splits them.

Block names: a component is named by its head's id. A program with a loop
and without `sea.block_ids` gets position ids from `sea-unroll` (as
`tagBlockIds` gives them under `--reach`) before it copies anything; a
loop-free program gets none and is unchanged. A copy keeps its source
block's ids and carries its context on its terminator; its name is the
two together.

Implemented (step 3): `sea-lcssa` (`include/sea/Transforms/Lcssa.h`)
and `sea-unroll{bound=k}` (`include/sea/Transforms/Unroll.h`). The pass:

- refuses an irreducible CFG (`unroll.irreducible`, naming the target of
  `Wto::irreducibleEdge`), input not in loop-closed form
  (`unroll.not-lcssa`), a site in a loop that already has a context
  (`unroll.site-context`; a site with a context outside every loop is
  never copied and keeps its context: the summarized iteration of a
  `sea.loop`, at `[*]`, PureLoops.md), partial or shared head ids
  (`unroll.block-ids`), and a missing or zero bound (`unroll.bound`; there
  is no default);
- copies from the entry copy through a FIFO, successors in order, ops
  cloned in order, so the output is deterministic; a value used in a copy
  comes from the copy of its defining block in the use's context
  truncated to that block's depth, which loop-closed form makes the right
  one;
- drops blocks not reachable from the entry (they have no copy);
- leaves a program without a loop unchanged (no ids, no attribute);
- records `sea.unroll = {bound, copies, cuts, loops}` on the program,
  and `at = {"<head>" = k, ...}` when some loop has a bound of its own
  (below).

Not yet in step 3: the cut check (step 5), the interpreter's context
tracking (step 4), the count of cuts left after the lowering's folds,
irreducible CFGs (step 6). A context on a block's terminator
(`sea.block_ctx`) follows the terminator through later passes: a block
split by a later pass gets no context (`sea.block_ctx` is not copied to
the new block), and a merge of blocks concatenates their ids across
contexts while keeping only the surviving terminator's context. So a
block name (ids, context) holds only on sea-unroll's output; the cut
check (step 5) must read the cuts and copies there, or carry the names
through the lowering.

## The cut

A feedback edge at index k goes to a cut block ending in `sea.unreachable`
(not `sea.assume false`, which the canonicalizer reports as
`fold.assume-false`). Each cut records, for the cut check, the head's id
and the context of the head copy that would exist (its last index is k).
All feedback edges to that missing copy share its cut block, which has
the head's argument types (`sea.unreachable {sea.unroll_cut = {ctx = [0,
3], head = "3"}}`).

Checking a program then follows the rule of assumptions discharged by a
separate check:

1. The program's assertion with every cut assumed unreachable. sat is a
   real counterexample within the bound: replayed as now. unsat means no
   counterexample within the bound.
2. Only when step 1 is unsat and the user asks for a proof
   (`--unroll-check-cuts`): the cuts as a separate query, "some cut is
   reachable" (the program's assertion assumed). unsat: the bound covers
   every execution, and the step-1 answer holds for all iteration counts.
   sat: `unroll-bound-reached` with the cut and its context; the answer is
   unknown, with its own exit code, not unsafe. A path that reaches a cut
   may be blocked by an assume after the loop in the original program, so
   a reachable cut is not a failure.

Without the cut check, an answer of `sea-vc --unroll=k` with cuts
rests on the named assumption `assume.unroll-bound: cuts=<m> bound=<k>`
(the cuts as sea-unroll made them, before the lowering's folds): an
unsat holds only for executions within the bound, and is vacuous if
every execution reaches a cut.

Implemented (step 5): `sea-vc --unroll=k --unroll-check-cuts`. Right
after sea-unroll, before anything else reads the program, the selected
program is cloned and `sea-unroll-cut-query` (`makeCutQuery`,
`include/sea/Transforms/Unroll.h`) makes the cut query of it: every
`sea.assert c` becomes `sea.assume c` (the assertion assumed), every cut's
`sea.unreachable {sea.unroll_cut}` becomes `sea.assert false; sea.halt`,
the assert located at `loc("unroll.cut.<n>"(...))`, n the cut's index in
the list of (head, ctx) read there. That list is the answer to the
block-name limitation of step 3: the names are read before the lowering,
and the location carries the index through it (sea-merge-asserts keeps an
assert's location on the branches it makes; it does not warn
`fold.assert-false` for these asserts). When the main query is unsat, the
cut query is a sea-vc run of its own (`tools/sea-vc/CutCheck.h`, as
`--check-inb` runs its parts: sea-vc's flow is one main() with global
state), with the command line's options but `--unroll`,
`--replay-original`, `--program`, `--format` and the options that write
files; its stderr is relayed. So the encoding, the premises and the
replay are the main query's: a sat counts only when its replay (step 4)
reaches the cut. The check runs in rounds, to report every reachable
cut: after a sat whose replay reaches cut c, c's assert of false becomes
the `sea.unreachable` of the unrolled program again (`blockCut`: c is
assumed not reached) and the job runs again on the query, until unsat,
unknown, an error, or every cut reached; so at most one round per cut,
plus the last. Each round is a sea-vc process of its own: sea-vc has no
incremental mode that would keep one solver across the rounds, and its
flow (one main() with global state) cannot run a second query in the
same process. Answers: unsat in the first round, `unroll-cuts:
unreachable cuts=<m> reached=0`, and the answer has no
`assume.unroll-bound` (with the check requested it is never listed: an
answer that is not unsat does not rest on it); some cut reached, one
`unroll-bound-reached: head=<id> ctx=[...]` per reached cut (ordered by
head id, then context, not by the round that found it, so the output
does not depend on the solver's models), then `unroll-cuts: reached cuts=<m>
reached=<r>`, exit status 9 (result: unknown). Precedence: an unknown
round gives status 3 only when no cut was reached before it; after a
reached cut it gives 9 with `incomplete=unknown` (warning
`unroll.cuts-incomplete`: other cuts may be reachable). Any other status
of a round's job is the run's, in any round (error `unroll.cut-check`;
`incomplete=error` when cuts were reached before it): a failure of the
job, such as a replay that disagrees with its model, outranks the
answer. A cut that the job's
lowering folds or prunes away is unreachable by construction: it is not
in the job's query, and the job's unsat covers it. The job's ledger lines
(`assume.*`, `seam.premises`, `seam.out-of-object*`, `seam.ptrint*`,
`seam.inb-violation*`, `premise.failed`), on which its unsat rests, the
lines that explain a failure status of the job (`seam-check*`,
`narrow-check*`, `budget*`), and under `sea-vc --fp-math=uf` the lines of
its two runs (`uf-cex*`, `uf.value`, `vc.uf-model`) are relayed with the
prefix `unroll-cuts.`, those of the last round only: its answer (unsat,
unknown or an error)
is the claim that no other cut is reachable, and rests on its premises;
the reached cuts are replayed executions, and the premise-dependent
statuses of their rounds already decide the run's status. When every cut
is reached, the last (sat) round's ledger. An assert whose condition is
built from a `sea.box.all` is dropped from the cut query, not assumed (a
box.all has no assume form; assuming less is sound). With a job, see
"Composition with a job" below.

Which cuts are reached depends on the bounds of the loops before them.
A cut ends its execution (a cut block is a sink of the unrolled
program), so a cut that only executions running c's loop past its bound
would reach is unreachable in this unrolling, in every round; assuming c
unreachable removes only the executions that end at c. Such a cut is
reported once c's bound is raised (test `VC/unroll-check-cuts-all.mlir`,
`@behind`). The list is the cuts reachable in this unrolling, not every
cut some bound would reach; a tool that raises the bounds of the
reported cuts and runs again may find new ones. Likewise, when one input
drives an inner loop in every outer iteration, the inner cut of a later
iteration is unreachable: every such execution ends at the earlier
iteration's cut, so only that one is reported.

The cut check is a vacuity query, as `--reach` is: it asks whether the
bound's assumption can fail, not whether the program's assertion can.
With a job, it asks the same of the executions the job considers (next
section).
Without `--unroll-check-cuts`, `--unroll=k` with a job runs the job on
the unrolled program, and the job's answer rests on the bound: it prints
`assume.unroll-bound: cuts=<m> bound=<k>` (`--check-inb` also lists
`unroll-bound` in `check-inb.discharges ... under=`; a written query,
`--smt2` or `--split-smt2`, starts with the comment `; sea.assume
unroll-bound cuts=<m> bound=<k>`). The cuts are read from sea-unroll's
`sea.unroll` attribute on the program, which a dump keeps. To ask a
question of one of the two programs as an ordinary program:

```console
# a job on the unrolled program (the same as --unroll=3 with the job)
$ sea-opt --sea-lcssa --sea-unroll=bound=3 p.mlir -o p.unrolled.mlir
$ sea-vc --lower --seam --ackermannize=off --check-inb p.unrolled.mlir
assume.unroll-bound: cuts=1 bound=3
check-inb.discharges: a-inb a-sep a-null a-nowrap under=addr0-is-null,unroll-bound

# a job on the cut query (the vacuity query: each cut an assert of
# false, the program's asserts assumed); nothing rests on the bound
$ sea-opt --sea-lcssa --sea-unroll=bound=3 --sea-unroll-cut-query p.mlir -o p.cuts.mlir
$ sea-vc --lower --seam --ackermannize=off --check-inb p.cuts.mlir
$ sea-vc --lower --reach p.cuts.mlir
```

The cut query stops at the cut: an assume after the loop that every
execution through the cut would fail does not make the cut unreachable
(test `VC/unroll-check-cuts.mlir`, `@assume_after`). That is why a
reachable cut is status 9, not unsafe; an assume on the path to the cut
does block it (`@blocked_in_loop`).

Merging the cut into the program's single assertion is rejected: in that
query the solver may return a model that ends at a cut while a real
counterexample exists within the bound, and the user would see
`unroll-bound-reached` instead of the bug.

### Composition with a job

`--unroll-check-cuts` with a job asks: can an execution that the job
considers reach a cut? The job's answer is about the executions of its
instrumented program I(P_k), P_k the unrolled program. A job that
instruments each op where it stands (a check before an access, an
assert dropped) instruments the program with loops the same way, so
I(P_k) is the unrolling of I(P). An execution of I(P) that fails one of
I's asserts past the bound runs through a cut first, and the prefix up
to the cut holds every assume and every assert of I. So the cut query of
the job is the cut query of I(P_k): I's asserts assumed, I's assumes
kept, each cut an assert of false. Its unsat extends an unsat of the job
to every iteration count. Its assumes are those the job's answer rests
on, and only those: the program's asserts are assumed only when the job
keeps them. Assuming what the job drops would hide cuts that the job's
executions reach; dropping what it assumes would report cuts that no
execution the job considers reaches.

Uninterpreted functions (`--fp-math=uf`,
UninterpretedFunctions.md): a cut the job reaches only with the model's
tables (its sat is `uf-cex: unconfirmed`, the job's status 10) is
reported as reached, `unroll-bound-reached: ... uf=model`, and
`unroll-cuts:` ends with `uf-model=<n>`; under `--reach` the cut target's
`reach:` line carries `uf=model` and the cut lines the same marks. The
run's status is 9 also when every reached cut is `uf=model`: the bound
is reached for some interpretation of the functions, the model's, so
the unroll bound is not discharged (an unsat of the cut query, which
holds for every function, would be); whether run B (the values the ops'
declarations allow, FpMath.md 7.3) reaches the cut is open. A cut run B
reaches too has no mark.

When the cut check runs, and which answer wins:

- After an unsat of the job (status 0), as for the safety query. The
  cut check's status is the run's: 0 (no cut reachable, the bound
  discharged), 9 (some cut reachable, `result: unknown`), 3, or an
  error, with the precedence of the rounds above.
- Not after a finding (sat). A finding is a replayed execution within
  the bound; it is an execution at every bound, so nothing rests on the
  bound. The finding wins: the run's status and result are the job's,
  and no `unroll-cuts:` line is printed. Status 9 is for answers that
  the bound leaves open.
- Not after unknown or an error: the job's status stands.

The allowed combinations:

- `--check-inb`. Its instrumentation adds asserts only (a bounds check
  before every access), drops the program's asserts and keeps its
  assumes. Right after the instrumentation (sea-apply-tracking,
  sea-lower-box-all, sea-check-inb with its static discharge), before the
  job's optimize and lowering, the program is copied and the copy is
  made the cut query (`makeCutQuery`): the bounds checks are assumed,
  the program's asserts are gone. The cut query made after sea-unroll is
  replaced; the instrumentation keeps the cuts, so the list of cuts is
  the same (checked: error `unroll.cut-query`). After the parts, if
  every part is unsat, the cut query runs as above, a safety job with
  the command line's options but `--check-inb*`. The A-INB premises the
  cut query's `--seam` encoding uses hold on its executions up to the
  cut, because every access there is a check it assumes; the same
  argument justifies the premises of the job's parts
  ([CheckInb.md](CheckInb.md)). Output, in order: the parts' lines, the
  relayed ledger of the cut query (`unroll-cuts.*`), the
  `unroll-bound-reached:` lines and `unroll-cuts:`, then
  `check-inb.discharges:`, then `result:`. Its `under=` names
  `unroll-bound` unless the cut check answered unreachable. Then the
  discharge of the bound rests on the cut query's own assumptions, so
  `under=` adds the `assume.*` names in effect of the cut query's last
  round (relayed as `unroll-cuts.assume.*`), but A-SEP, A-NULL and
  A-NOWRAP (when the job lists it), which the job discharges, by the
  argument above. Both are lowerings of the same instrumented program
  with the same options, so the sets usually agree (addr0-is-null); the
  union is the rule for when they do not. The cut query's `*-assume`
  warnings are not read (its stderr is relayed); the job's own lowering
  of the same program reports them in `under=`. `assume.unroll-bound`
  is not printed. Test `VC/unroll-check-cuts-jobs.mlir`, `@past_assert`:
  the program's assert inside the loop fails before the cut; the cut
  query of the uninstrumented program assumes it and finds the cut
  unreachable, while the job's executions continue past it and reach the
  cut (status 9).
- `--reach` (`=checks`). Reach adds no instrumentation, and its targets
  are every assume, assert and `sea.unreachable` of the lowered program,
  the cuts included. A cut target's answer is reachability with every
  earlier assume holding, the semantics of every other target. A target
  that is unreachable within the bound is unreachable at every bound if
  no cut is reachable: an execution that reaches it past the bound runs
  through a cut first. So the cut check under `--reach` is the run's own
  answers for the cut targets, with no cut query and no rounds (one run
  answers every cut). Invariant A3: under `--reach` (=checks, without
  `--reach-fold-facts`) no pass of the lowering removes a reachable
  cut. Only sea-prune-edges rewrites an edge into a `sea.unreachable`,
  and it is off under `--reach`; the canonicalizer erases a cut only
  with its dead block. So a cut that is no target is unreachable, as in
  the plain flow, and `unroll-cuts:` counts these as `folded=<n>` (when
  n > 0), the visible trace of A3. A cut whose `sea.unreachable` lost its
  attribute while its block stays live would look the same; telling the
  two apart needs the cut blocks tagged before the lowering and tracked
  through it, which is not done. Output: the `reach:` lines and
  `reach.summary:`, then the `unroll-bound-reached:` lines and
  `unroll-cuts:` (no relayed lines: the ledger is the run's own;
  `--reach` prints no `result:`). Status: a reachable cut gives 9 (with
  `incomplete=unknown` when another cut is unknown), over reach's 0 and
  3; no cut reached and one unknown gives 3; no cut reachable keeps
  reach's status; reach's other statuses (1, 2, 4) stand, with
  `unroll-cuts: error`. Here a finding and a reached cut come together:
  the reachable targets stand, and status 9 says that the unreachable
  ones hold within the bound only.

Refused, each with error `unroll.cut-check-job` and its reason:

- `--check-align`, `--check-ptr-index`, `--check-shadow-start`: meaningful, the same case as
  `--check-inb` (asserts only, the program's asserts dropped), but the
  instrumentation runs inside the job's lowering pipeline, where no cut
  query is made. Not composed until there is a use.
- `--check-ptr-index-assume-asserts`: a diagnostic, never a discharge;
  there is no answer to extend past the bound.
- `--range-fold=check`: its answer is about the folds of the unrolled
  program's own lowering, a check of the tool, not about executions past
  the bound; nothing in it rests on the bound.
- `--ptr-companion=check`: its property is in the encoding (the split
  pointer loads), not in a program that a cut query can be made of.
- `--reach=blocks`: a target is the top of a block, and the lowering
  merges a cut into a block with other ops, so the block's answer is not
  the cut's. `--reach` (=checks) has each cut as a target.
- `--reach-fold-facts`: its sea-prune-edges turns the edge into a cut
  into an assume (a cut reaches no assert or halt), so a reachable cut
  would leave the targets and look unreachable.
- `--reach-programs`, `--vcgen-only`, `--smt2`, `--split*`: no answer to
  check the cuts after.

The cut query's own job is a safety job: `--x-cut-query-arg` (test only)
cannot bring a job into it, and under `--reach`, which has no cut query
job, it is an error.

## Functions (after loops)

Proposed: functions live in seaimp. They mean their inlining, as seaimp
ops mean their lowering; sea-run refuses them. Ops: `seaimp.func` with a
CFG region and block arguments as parameters, `seaimp.call` with a site id
(a stable integer, unique in the program, like a nondet site), and
`seaimp.return`. A parameter may be a `!seaimp.var<T>` handle, passed
directly to the callee's uses: after inlining it is the caller's variable,
so a memory region passed by reference costs nothing.

Inlining:

- MLIR's inliner step (`InlinerInterface`, `DialectInlinerInterface` with
  `isLegalToInline` on the sea and seaimp ops) clones the callee, maps the
  arguments, and splits the caller's block for several blocks and returns.
- The driver is ours: a call is inlined unless its callee already occurs
  k times in the call's context (the recursion bound, `--inline-bound`,
  separate from the loop bound); such a call goes to a cut, checked as
  above. Recursion is found with `llvm::scc_iterator` over the call graph
  only to report it; no head choice is needed.
- Order: inline first, then unroll; a loop in a function inlined twice is
  unrolled once per inlined copy.

## Names

The context is one stack, in nesting order, of call-site ids and iteration
indices, for example `[3, f@12, 0]`: iteration 3 of an outer loop, inside
the call at site 12 to `f`, iteration 0 of a loop in `f`.

- A copied nondet op keeps its integer site and gets the context in a
  separate attribute: `sea.nondet "nd_int" [7] ctx [3, 0]`. An empty
  context prints as today, so loop-free programs and their consumers do
  not change. The verifier checks that (site, context) is unique in a
  program. The VC name is built from both: `nd.7.3.0` (`Names.h`).
- The same applies to every op with a site: `sea.mem.nondet`,
  `sea.struct.nondet`, `sea.memhavoc`, `sea.alloca`, `sea.malloc`,
  `sea.ptr.nondet` (each copy allocates its own object, as in BMC form
  now), and the seaimp region ops with a site (`seaimp.memhavoc`,
  `seaimp.alloca`, `seaimp.malloc`), whose lowering keeps it.
  `seaimp.var` has none: it is in the entry block, never in a loop.

Implemented: the attribute (`getCtxAttr` of `NondetSiteOpInterface`, an
ArrayAttr of i64 entries; call entries will be a second element kind),
its syntax and verifier, and the names built from it (`sea::siteKey`,
`<site>.<e1>.<e2>...`): VC constants and memhavoc arrays (`nd.7.3.0`),
placed objects (`stack.4.2.0`), weak print names, sea-seam-export
sources (`"ctx"`), the interpreter's objects (`stack.4.2.0`) and its
lookup of nondet values (step 4).
- A copied block's name is its source name plus the context.
- A copied `sea.assert` keeps its location (so its name, `at=` and
  `inlined-at=`) and gets the context in the discardable attribute
  `sea.assert_ctx` (`kAssertCtxAttr`, Passes.h; an ArrayAttr as a site's
  `ctx`, nothing for the empty context). Unlike the block's context on
  its terminator (below, "Implemented (step 3)"), it stays on the op
  through the lowering, so the copies of one assert stay apart:
  sea-vc `--split-asserts` prints it as ` ctx=[3,0]` on each part's line
  (ctxText, the text of `nondet:` lines and inputs; jsonl `ctx`) and
  `--split-asserts-only` selects a copy by it (`name=... ctx=[3,0]`;
  RecoverAsserts.md, "Checking one assert"); sea-merge-asserts copies it
  onto the branch it makes of the assert, and a replay of the unrolled
  program reports it as `replay: assert-ctx: [3,0]` (jsonl
  `assert_ctx`). An assert outside every loop gets none, so loop-free
  programs do not change, and neither do unrolled ones: the lowering
  merges no identical blocks (sea-canonicalize simplifies regions at
  level normal, Canonicalize.cpp; MLIR merges blocks only at aggressive)
  and cse leaves asserts and branches alone, so the attribute changes no
  op of the lowered program (the lowered programs and `--smt2` of the
  unrolled tests are identical with and without it). Asserts that a pass makes
  after sea-unroll (the bounds checks of `--check-inb`, the promises of
  `--check-align` / `--check-ptr-index`, premise asserts of the memory
  lowering) have no context: a `check-inb.part` line has `ctx=` only when
  its assert has one, which today none has (its `id=` tells the checks
  apart).

Stability: with cut = assume, the names of sites and blocks in iteration
i are the same for every bound k > i, and a model of bound k restricted to
the copies that exist at bound k + 1 assigns them the same values (ops are
total, so the copies new at k + 1 can take any values). This does not
extend to SSA value names: `Names.h` takes `%x_0`-style names from MLIR's
printer, which numbers them by order, so they shift with the number of
copies. Either value names are derived from source names plus context, or
only site and block names are stable (open question 4).

Renumbering sites densely (copy n gets a fresh integer) is rejected: the
numbers would shift with the bound.

## Nondet in a loop and replay

Decided: one value per (site, context). That is the source semantics (a C
program calling a nondet function in a loop gets a new value each time,
as SeaHorn's exports assume), and the unrolled VC has it anyway. Today the
interpreter gives a site one value per run: a loop that reads a site again
reads the same value ([fuzzing.md](../reference/fuzzing.md), "a site has
one value per trial"). That choice was never observable in the BMC-form
input sea-vc accepts.

With the proposal, the interpreter tracks the context at run time (it
computes the same WTO; entering a head pushes or increments that
component's index, leaving the component pops it; a call pushes its site),
and the nondet lookup uses (site, context). This gives:

- replay of a counterexample on the original program with loops
  (`--replay-original`);
- a differential test of the unroller: the interpreter on the original and
  on the unrolled program, same inputs, same run up to the bound.

Input files stay compatible: `7=v` gives site 7 the value v in every
context; `7@<ctx>=v` overrides one context. Fuzz ranges stay per site.

Implemented (step 4). The interpreter (`ProgramFacts::wto`,
`Interpreter.cpp` "Contexts") computes the WTO of a program with a loop
(not of an irreducible one, which sea-unroll refuses: it runs without
contexts, one value per site, until step 6) and updates the context on every edge by sea-unroll's edge rule without
the bound, so a site gets the context sea-unroll gives its copy, by
construction. A site op that carries a context (an unrolled copy) uses
it; one that has a context and is in a loop of the program is refused
(`interp.site-context`). The nondet sources (`NondetSource`) are asked
with the context; a memory site's context is recorded when it executes
(a havoc layer), not when its cells are read. Objects are named
`<kind>.<siteKey>` in the run's context, as sea-place-static names the
copies. Text syntax: `<ctx>` is `[i,j,...]` (ctxText; no spaces in
output, spaces after commas accepted; `[]` the empty context: `7@[]=v` holds
there only; `7=v`, no context, holds in every context, the empty one too), so `7@[3,0]=v`, and a cell `2@[1]@16=v`; the brackets
tell a context from a cell address. Run reports add `ctx=[3,0]` to
`nondet:` / `memread:` lines (jsonl field `ctx`), which read back as
inputs. The fuzzer keys values by (site, context, cell). Replay: sea-vc
replays an unrolled program's sat (the model names each copy's input),
and `--replay-original` runs the program with its loops (cloned before
sea-unroll; its seaimp lowered by Mem2Reg on the loops), finding the
lowered program's op by (kind, site, context, callee). Tested by
`unittests/Lcssa` (random reducible CFGs with nondet reads and
nondet-dependent branches in loops: the unrolled program, given exactly
the original run's (site, context) values, reads the same sequence and
runs the same, or, past the bound, stops at a cut after a prefix of it),
`test/VC/unroll-replay.mlir` (exits across two levels, into another
head, continue of the outer loop) and `test/Interp/loop-context.mlir`.

## Where it runs

At the start of the VC lowering, on the program as read:
inline, `sea-lcssa`, `sea-unroll`, then `sea-lower-seaimp` (Mem2Reg, on
the loop-free result) and the rest. `sea-vc --lower --unroll=k` runs
sea-lcssa and sea-unroll on each program right after parsing, before its
seaimp pre-pass and before anything reads the program, so the copies kept
for replay are of the unrolled program.
The BMC form check after the lowering verifies the result (loop-free,
call-free).

## What MLIR provides, what we write

- Provided: block and region cloning with value maps (`IRMapping`), the
  inliner step and its interfaces, the LLVM graph traits over
  MLIR blocks (`llvm::scc_iterator`), `CFGLoopInfo` as a cross-check of the
  WTO on reducible CFGs.
- Ours: the WTO (Bourdoncle's algorithm, a few hundred lines), the
  LCSSA pass and its SSA reconstruction, the unroll pass, the cut check, the
  inlining driver, the context attribute and its names, the interpreter's
  context tracking.

## Steps

1. Decided: nondet per (site, context).
2. The WTO with a print mode (`sea-dump-loops{format=wto}`, first
   `sea-print-wto`) and tests: reducible and nested CFGs, heads equal to
   `CFGLoopInfo`'s headers, the same WTO after a print/parse round trip.
3. The context attribute on site ops (done); `sea-lcssa`; `sea-unroll` on
   reducible CFGs (irreducible refused), cut = assume.
4. Interpreter context tracking and the differential test (original vs
   unrolled, same inputs).
5. The cut check (`--unroll-check-cuts`, `unroll-bound-reached`, its exit
   code).
6. Irreducible CFGs (stamped head ids).
7. Functions.

Tests along the way: block counts per bound; site and block names of
iteration i equal for k and k + 1; exits across two levels; `continue` of
an outer loop; a value used after the loop; a loop whose body runs k - 1
times is fully covered at bound k and cut at k - 1.

## Structured loops (later)

The unroller works on unrestricted CFG loops in loop-closed form. Loops that
carry more information are a later step:

- a loop whose body is a function: what it reads and modifies is its
  parameters and results, so a loop can be cut by havocking only that
  state, or summarized;
- an affine loop: its trip count is known (or bounded), so it terminates
  and the bound needed to unroll it fully is known.

Open: whether such loops belong in the sea dialect. A sea loop would be
functional, unlike a CFG loop: an op whose region maps the loop
state (values and memories, as Mem-SSA operands) to the next state, with
no other effects, so its footprint is in its signature. Unrolling does not
need it (it runs on CFG loops in LCSSA form); a consumer that keeps
loops (cut by havoc, summaries, a VC on loops) would.

## Decisions

1. Nondet in a loop: one value per (site, context).
2. Bounds: one loop bound and a separate recursion bound; per-head
   overrides (`--unroll-at`, `--unroll-bounds`; implemented, "Unrolling
   by context").
3. A reachable cut is an unwinding assertion that fails: `sea-vc`
   reports `unroll-bound-reached` with its own exit status, 9, distinct
   from an unknown and from unsafe. sea-vc's statuses: 0 safe, 1 error,
   2 bug, 3 unknown, 4 premise-dependent answer, 5 premise false, 6
   `--replay-original` mismatch, 7 `--narrow-check`, 8 budget, 16 out of
   memory.
4. Names: only site and block names are stable across bounds; SSA value
   names may shift.
5. Context syntax: a `ctx` list after the site, outermost first;
   iteration indices as integers, call sites (with functions) as
   `@<site>`: `sea.nondet "nd_int" [7] ctx [3, 0]`, later
   `ctx [3, @12, 0]`. An empty context prints nothing (loop-free
   programs unchanged). The VC name appends the entries: `nd.7.3.0`.
6. Values that leave a loop: loop-closed SSA (`sea-lcssa`), not a
   demotion to seaimp variables. Unrolling runs at the seaimp level:
   sea-lcssa, sea-unroll, then sea-lower-seaimp, first in the lowering.
7. Block names and cuts: `sea-unroll` stamps position ids only when the
   program has a loop; a copy keeps its source ids and puts the context
   on its terminator; a cut holds the head id and the context of the
   head copy that would exist (last index k).

## Open questions

None for steps 3-6. Functions (step 7) revisit the names of call
entries.
