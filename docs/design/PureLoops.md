# Pure loops in sea (proposal)

Status: first step implemented: the ops and their verifier,
the interpreter, `sea-inline-loops` (run by `sea-vc --lower --unroll`),
the `vc.loop-unlowered` refusal, and the differential oracle
(`test/Transforms/inline-loops-random.test`); see "Minimal first step"
for what is in and out. `assert-ctx:` (D7) is implemented. Summaries, first
slice: the `inv` / `post j` regions, the context entry `*`,
`sea-summarize-loops` (`sea-vc --summarize-loops`) and its oracle; see
"Summaries: first slice". `sea-lift-loops` is implemented as a standalone
pass (section 2, "Implemented"; oracle
`test/Transforms/lift-loops-random.test`); sea-vc does not lift (D5). Not
implemented: the footprint-restricted havoc (D8). Two stages (an
obligation program without the summary markers, and a manifest):
"Summaries in two stages": the plain output, generated summary
functions and `sea-stamp-block-ids` implemented.

Today loops exist only as cycles in the CFG of a `sea.program`. `seaimp`
has no functions, and neither dialect has a loop or function op. Loops are
unrolled by `sea-lcssa` and `sea-unroll` before the VC lowering
([Unroll.md](Unroll.md)). This note proposes a structured, functional loop
op in sea. The body of a `sea.loop` is a function from the loop state
(integers, pointers, Mem-SSA memory values) to either the next state or an
exit. The footprint of the loop is its signature. An iteration applies the
body once.

Pure functions (`sea.func`, application as a call) follow the same model.
They are later work: first without memory, and limited to what SeaHorn can
export. This note covers loops only.

Words: [Unroll.md](Unroll.md) uses "context" for the stack of iteration
indices that names a site copy (`nd.7.3.0`). This note keeps that meaning.
The values a loop takes and returns are its *state*.

## Facts the design rests on

- The VC reads only BMC form: loop-free, one halt, one assert
  (`lib/VC/VCGen.cpp:95-115` refuses a cycle with "BMC form: the program
  has a loop"). Region ops are refused before OpSem. `sea.box.all` is the
  precedent: `vc.box-all-unlowered`, `lib/VC/VCGen.cpp:40-49`.
- `sea.box.all` is the only sea op with a region other than
  `sea.program` (`include/sea/Dialect/Sea/SeaOps.td:1190`). The interpreter
  evaluates its body directly (`execBoxAll`,
  `lib/Interp/Interpreter.cpp:2191`). The VC needs it lowered
  (`sea-lower-box-all`, `lib/Transforms/Passes.cpp:408`).
  `utils/check-semantics.py` does not mention it: the z3 oracle covers
  value ops, not control ops.
- `sea.halt` and `sea.unreachable` are `HasParent<"ProgramOp">`
  (`SeaOps.td:76`, `:82`).
- sea-vc runs `sea-lcssa` and `sea-unroll` on the program as read, before
  the seaimp pre-pass (`tools/sea-vc/sea-vc.cpp:6188-6222`, then `:6276-6296`;
  Unroll.md decision 6).
- `sea-lower-seaimp` works on programs with loops: Mem2Reg gives the head a
  block argument for every variable and region the loop updates
  (SeaImp.md, "Lowering"). `--replay-original` already relies on this when
  it lowers the looped original (`sea-vc.cpp:6782-6793`). After Mem2Reg,
  the head's block arguments are exactly the loop-carried state. Values
  defined before the loop and only read in it stay free values.
- After `sea-lcssa`, a value defined in a loop reaches outside uses only
  through block arguments of exit blocks (`include/sea/Transforms/Lcssa.h`,
  `checkLcssa`).
- The seaimp verifier admits a variable handle only in its own region,
  except for reads in a `sea.box.all` body
  (`lib/Dialect/SeaImp/SeaImpOps.cpp:160-172`).
- Upstream Mem2Reg at the `LLVM_REVISION` pin promotes through region ops
  that implement `PromotableRegionOpInterface`
  (`mlir/include/mlir/Interfaces/MemorySlotInterfaces.td`, upstream).
  `scf.for` and `scf.while` implement it
  (`mlir/lib/Dialect/SCF/IR/MemorySlot.cpp`, `WhileOp::setupPromotion`):
  a promoted slot becomes an added iteration argument.
- sea-unroll's edge rule (`lib/Transforms/Unroll.cpp:242-256`) drops the
  indices of the exited components, increments the last index on a
  feedback edge (or goes to the cut at the bound), and appends 0 for each
  entered component. The interpreter applies the same rule without the
  bound (`stepCtx`, `Interpreter.cpp:2260`). Its WTO covers the program's
  region only (`Interpreter.cpp:2501-2504`).
- sea-unroll sets the copy's context on every site in an op's nested
  regions, overwriting any context already there (`Unroll.cpp:232-236`).
- SeaHorn's exporter emits loop-free programs. Loops are unrolled by the
  front end or replaced by cuts in the harness
  (`docs/reference/limitations.md:14-16`).

## 1. The op

```mlir
// for (i = 0; i < n; ++i) a[i] = 0;
^bb0:
  sea.loop iter(%c0_i32, %m0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>)
      exits [^done] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):  // sea.block_ids ["1"]
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:                                                // sea.block_ids ["2"]
    %p = sea.ptr.index %a_, ...
    %m1 = sea.store %m[%p], %z inplace align 4 : !m, i32
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  }
^done(%m2: !m):
  ...
```

- `sea.loop` is a terminator of its block. Its operands are the initial
  state (`iter`, the carried values) and the read-only inputs (`ins`). Its
  region is a CFG, and the entry block is the loop head. The entry block's
  arguments are the state followed by the inputs. The successors (`exits`)
  are blocks of the enclosing region.
- `sea.loop.next %s'` ends an iteration. It passes the next state, with
  the types of `iter`.
- `sea.loop.exit j (%v...)` leaves the loop to exit successor j with
  operands of that block's argument types. Leaving by different exits with
  different values needs no placeholder values.
- The op is `IsolatedFromAbove`: everything the body reads is an operand,
  so the footprint is in the signature (decision D2). Constants are
  rematerialized inside the region.
- The body may contain any sea op allowed in a program block, nested
  `sea.loop`s included. It may not contain `sea.halt` or `sea.unreachable`
  (already `HasParent<ProgramOp>`). It may not contain a CFG cycle that is
  not a nested `sea.loop`: an MLIR region's entry block has no
  predecessors, so the only way back to the head is `loop.next`, and a
  cycle elsewhere in the body would be an unstructured inner loop (refused
  in the first slice, see section 4).
- Memory follows Mem-SSA as everywhere else. `iter` consumes the initial
  version, as a branch to a block argument does. Linearity and `inplace`
  stay as in Memory.md. A memory the loop only reads is an `ins` operand.
- Verifier rule (last version): `loop.next` and `loop.exit` pass the
  last version of each memory on their path, never an earlier version.
  Precisely: no consumer of a memory operand (Memory.md, "In place": an
  update's memory operand, a branch operand, a nested loop's `iter`
  operand; `sea::isMemConsumer`) other than the terminator itself may run
  before the terminator on its path in the (acyclic) body, and no memory
  version is passed twice. An update or a nested loop consumes the version
  in its own block; a branch consumes it only on the edges that carry it
  (`cond_br %c, ^x(%m), ^y` with `^y: loop.exit 0 (%m)` is linear). The
  rule tests the terminator's own operand: a plain update of `%m`, then
  `sea.br ^e(%m)` and `^e(%x): loop.exit 0 (%x)`, verifies (Memory.md
  allows plain consumers to share a version).
- Verifier rule (in place): Memory.md's, on the body: a version that an
  `inplace` update consumes has no other consumer on its path, where a
  block argument counts as the version an edge of the path binds to it. So
  `sea.memset %m ... inplace` then `cond_br %c, ^e(%m), ^e(%m)` does not
  verify, nor `cond_br %c, ^j(%m), ^j(%m)` then an in-place update of `%m`
  in `^j`, nor `sea.br ^e(%m, %m)` when one of the two arguments is
  updated in place. A nested loop's `iter` operand is treated like a
  branch to a block argument: it counts as an in-place update when the
  nested body updates its head argument, or an argument forwarded from it
  or carried to a head argument by `loop.next`, in place (so a nested loop
  that writes `%m` in place, then `sea.br ^e(%m)`, does not verify), and
  it binds the argument of an exit block of the nested loop when the
  nested body passes its head argument, or such an alias (forwarded, or
  carried to a head argument by `loop.next`), unchanged to that
  `loop.exit` (on some path: a possible alias counts as one). So when a
  nested loop passes `%m` through, an in-place update of its result
  conflicts with any other consumer of `%m` on the path; when the nested
  body updates the version first (a plain update too), its result is a new
  version. Two plain updates of one version are a persistent fork and
  verify. `sea::MemIteration` (SeaOps.h) checks it, and sea-lift-loops
  runs it on the loops it makes.
  A memory input (`ins`) has no consumer in the body, and no version is
  both state and input of one loop. Reads of an earlier version are
  where sea-run and the formal semantics diverge: sea-run reads the
  current buffer, and the semantics reads the version named (Memory.md,
  "In place"). A state that carries such a version would make the loop's
  meaning depend on that divergence.
- Verifier rule (first slice): no op that creates an object in the body:
  `sea.alloca`, `sea.malloc` and `sea.ptr.nondet` (which creates object
  `nondet.<site>`, `Interpreter.cpp:1887-1895`), and no op that names an
  object made on its first execution, `sea.global` and `sea.segment`, so
  that "the object table is unchanged across the loop" holds literally. The interpreter names an
  object by its site and context, plus a counter `#n` for repeats in one
  context (`allocCount`, `lib/Interp/Interpreter.cpp:1848-1858`). That
  counter lives in the object table, which is state outside `iter`, so B
  below would not be a function of (s, x, n). With these three ops
  excluded, the object table is the same before and after the loop: the
  frame the summary theorem needs. Later alternative: objects named by
  context alone, `heap.<site>@c·[n]`, and a summary clause "the object
  table only grows".
- A site op in the body carries no `ctx` attribute. Its context is
  computed when it runs (below). (Considered and rejected for now: a
  `ctx` on body sites as the context of an unrolled copy that holds the
  loop, which sea-unroll of a CFG loop around a `sea.loop` would need;
  instead sea-unroll refuses a `sea.loop`, `unroll.loop-op`, and sea-vc
  inlines every loop first.)

### Semantics

Fix the run's inputs I, a map from (site, context) to values, as in
Unroll.md "Nondet in a loop and replay". Let c be the context of the
`sea.loop` op. One run of the body region from its entry, with state s,
inputs x and iteration n, has one outcome:

    B(s, x, n) in { next(s'), exit_j(v), assert-failed, assume-blocked,
                    error }

Sites in the body read I at context c·[n]. Given I, B is a function. This
is the sense in which the loop is pure: its state is its signature, and
nondeterminism comes only from inputs indexed by (site, context). The
loop's outcome is L(s0, 0), where

    L(s, n) = B(s, x, n)        if that is not next(_)
    L(s, n) = L(s', n + 1)      if B(s, x, n) = next(s')

This is the least fixpoint: L is defined when some iteration n ends in a
non-`next` outcome. Otherwise the run does not terminate. A
non-terminating run has no final state and fails no assert: it is safe
(partial correctness). exit_j(v) continues at exit successor j with
arguments v. assert-failed and assume-blocked end the run, as they do in
a CFG body. `step-limit` is not an outcome: a run cut off by `--max-steps`
is a prefix of a longer or non-terminating run.

- Interpreter (the golden semantics, `lib/Interp/Interpreter.cpp`):
  `sea.loop` is a terminator, so the block loop of `run()` needs no
  region of its own: entering binds the head arguments (`enterLoop`),
  pushes 0 on `runCtx` and continues at the head, a block of the body;
  `loop.next` rebinds the state and increments the last index;
  `loop.exit j` pops the index, binds exit j's arguments and continues
  there (and applies the WTO edge rule to the edge sea.loop -> exit j when
  the loop is in the program's region, so a sea.loop inside a CFG loop
  works). Branches inside a body change no context. Sites read with
  `runCtx`, so (site, context) is the same as for the CFG loop and as
  sea-unroll gives its copies. A memory input is
  read in place: it must be the current version of its chain and no
  state's buffer (error `interp.loop-input-version`); on exit the buffer
  goes back to the outer version. A long or non-terminating loop stops at
  `--max-steps`, and sea-run reports `step-limit` as an interpreter
  cut-off, not a verdict, as for a CFG loop.
- `Semantics.cpp` / `evalPureOp`: nothing. `sea.loop` is control and
  computes no value, the same as `sea.br` and `sea.box.all`. The new-op
  rule's oracle part (`check-semantics.py`) does not apply. The oracle is
  the differential against the CFG loop (section 5).
- VC (OpSem): no encoding. `verifyBmcForm` (or a check next to the
  box.all one) refuses it with `vc.loop-unlowered`, so the error is not
  the generic `vc.unsupported-op` (`OpSem.cpp:1130`). The VC sees either
  the unrolled program L_k (L with the call at n = k replaced by the cut,
  blocked) or a summary (section 3). L_k under-approximates L by the
  executions whose head runs at most k times. The cut query decides
  whether that loses a reachable state, exactly as now.

## 2. Where it comes from

### Lifting CFG loops: `sea-lift-loops`

Input: a reducible program in sea form after `sea-lower-seaimp` (Mem2Reg on
the loops) and `sea-lcssa`. For each WTO component, outermost first:

1. State: the head's block arguments. After Mem2Reg these include every
   seaimp variable and region the loop sets. Inputs: the values defined
   outside the component and used in it.
2. Preheader: a new block P with the head's argument types. Every edge
   into the head from outside the component goes to P. P ends with
   `sea.loop iter(P's arguments) ins(...)`.
3. Exits: the distinct blocks outside the component that it branches to,
   in WTO order, become `exits`. sea-lcssa has already put the escaping
   values on those edges.
4. The component's blocks move into the region, head first, with their
   `sea.block_ids`. A feedback edge u -> head becomes `loop.next`. An edge
   to exit j becomes `loop.exit j`. A `sea.br` is replaced in place; a
   `cond_br` edge goes through a new one-op block. An edge that leaves two
   levels gets one such block per level: the inner loop exits to a block
   of the outer body that does `loop.exit` of the outer loop. `continue`
   of an outer loop is an inner exit to a block that does the outer
   `loop.next`.
5. The pass recurses into the new region, using the WTO of that region
   (`Wto(Region &)`, `include/sea/Analysis/Wto.h:106`).

Names: when the program has no `sea.block_ids`, the lifter first stamps
position ids, as sea-unroll does (`Unroll.cpp:37`, `tagBlockIds`).
Otherwise the moved blocks would change position and head ids would
change. The head of a `sea.loop` is its entry block's id, the same id the
WTO component had. The pass refuses an irreducible CFG
(`lift.irreducible`), as sea-unroll does until Unroll.md step 6. It
lifts a loop nest (an outermost component with its inner ones) whole or
not at all, so no CFG cycle is in a `sea.loop` body and no `sea.loop` it
makes is inside a CFG loop (section 4). Nests side by side may differ:
one lifted, one kept.

Implemented (`lib/Transforms/LiftLoops.cpp`, `sea-opt --sea-lift-loops`),
with these choices beyond the steps above:

- Refusal per nest. A loop that cannot be lifted stays a CFG loop with
  its whole nest, with one warning per loop: `lift.<reason>` for the loop
  that fails a check, `lift.nest` for the others of its nest. The checks
  run on the input's WTO before anything changes: `irreducible` (the
  whole program), `allocation` (sea.alloca, malloc, ptr.nondet, global,
  segment in the loop), `site-context` (a site with a `ctx`), `seaimp` (a
  seaimp op), `not-lcssa` (a value of the loop used outside it in a
  reachable block), `memory-linearity` (the verifier's memory rules
  stated on the CFG, below), `dead-code` (an unreachable block uses a
  value of the loop, which sea-lcssa leaves alone, or branches into it
  other than at the head: the moved blocks would be referenced from
  outside their region), `terminator` (a terminator other than the five
  a loop can have; none is known). `sea.halt` and `sea.unreachable` end
  blocks without successors, which are never in a component, so they need
  no check: they stay exit blocks. The postcondition
  (`sea-lift-loops.postcondition`) checks that the program verifies, that
  the CFG loops left are exactly the refused ones and that one sea.loop
  was made per accepted loop; the WTO is checked against CFGLoopInfo first.
- Trivial arguments. Before the checks, the pass drops every block
  argument whose incoming values are all one value v or the argument
  itself, to a fixpoint (a drop can make another one trivial: the head of
  an inner loop, then its exit argument, then the outer head): v replaces
  it. Otherwise a value the loop carries unchanged, typically a memory
  it only reads, would be state, which a summary havocs; upstream
  canonicalize keeps such an argument when it has uses (its
  `dropRedundantArguments` does not count the self-reference). Exact
  (v dominates the block: every first entry passes v). Kept: an argument
  whose v is defined in a loop that does not contain the block (the exit
  arguments of loop-closed form), and a memory argument whose drop
  would break the memory rules for an input below (the sea.loop rules
  forbid consuming an input memory): in the outermost loop that
  contains the block and not v's definition (where v would be an
  input), another consumer of v in that loop or on a path into it (a
  consumer on a path that never enters the loop, such as an error
  branch, is fine), or a consumer of the argument itself other than an
  exit edge of that loop (an update of it in the loop). The log event
  `lift.loops` counts the drops (`trivial-args=<n>`);
  `test/Transforms/lift-loops-trivial-args.mlir`.
- Memory rules on the CFG, with reachability through the edges of one
  iteration (no feedback edge): a memory input (defined outside, used in
  the loop) is consumed in the loop only on an exit edge; no consumer of
  it reaches the head (it is the current version at entry, which the
  interpreter requires, and no version is both state and input); an exit
  or feedback edge passes a version once, and no other consumer of it
  reaches the edge's block in the same iteration. For a `sea.br` back
  edge these are the verifier's rules on the lifted loop, which the
  postcondition checks again; for an edge of a `cond_br`, which goes
  through a new body block, the CFG check is the guard. Then the memory
  rules of the verifier itself: the pass lifts a clone of the program and
  runs `sea::loopMemoryViolation` (the sea.loop verifier's memory check)
  on every sea.loop it makes; a nest with a loop that breaks one stays a
  CFG nest (`lift.memory-linearity`, naming the rule and the op). So the
  lifter and the verifier cannot disagree on memory, at the cost of
  lifting twice.
- An exit edge that passes a memory input goes to a new block outside
  the body (`<id>.w<k>`), which passes the input itself; the body passes
  only the values it defines (a `loop.exit` of an input would consume
  it). A `continue` of the outer loop that passes the outer state
  memory, which the inner loop only reads, takes this path. No block of
  a loop ends in the next / exit of an enclosing sea.loop, nor in a
  `sea.br` that leaves the loop: such a block has one successor, outside
  the loop, so it is on no cycle of it. Both are internal errors
  (`sea-lift-loops.postcondition`).
- Always a new preheader P (`<id>.p<k>`, the id on the sea.loop) and,
  for an exit or feedback edge of a `cond_br` or of a nested sea.loop, a
  new body block (`<id>.e<k>`) that takes the edge's values. Exits are
  numbered in the WTO order of their first edge. Constants used from
  outside are cloned at the start of the head, not passed as inputs.
- Input: the pass is meant for sea form after sea-lower-seaimp and
  sea-lcssa (D4 a). sea-inline-loops' output is not in loop-closed form
  for the WTO (a body block that ends in `loop.exit` is outside the
  component it came from and may read the head's arguments), so
  `inline` then `lift` needs sea-lcssa in between. Lifting the inlined
  program again adds a new preheader and edge blocks each time: lift and
  inline are inverse up to these one-op blocks, not exactly.
- Contexts. The interpreter's contexts agree: the edge into P changes
  nothing (P is outside every component of the remaining CFG), entering
  the sea.loop pushes 0 where the CFG edge into the head appended 0,
  `loop.next` increments where the feedback edge did, and an edge that
  left k loops is k nested `loop.exit`s, each popping one index; a
  `continue` of an outer loop is an inner exit then the outer
  `loop.next`; the exit of a sea.loop in the program's region also takes
  the WTO edge rule of P -> exit (entering a head that stays a CFG head
  appends 0). The oracle checks it: `unittests/LiftLoops` (random
  seaimp programs over random CFGs, lowered by sea-lower-seaimp and
  sea-lcssa: the same status, prints and (site, context) reads for P,
  lift(P) and inline(lift(P)), and the same cuts and runs for
  sea-unroll(P) and sea-unroll(sea-lcssa(inline(lift(P)))); it lifts
  over 80% of the loops of its reducible programs, the rest are its
  injected objects, stale memory reads and dead code; it covers exits
  that pass a memory input and `lift.memory-linearity` refusals).
- No sea-vc flag (D5 a): the pass is for `sea-opt`, for example to put
  summaries on loops that came from a CFG.
- Follow-up: lift the reducible nests of an irreducible program (today
  every loop of an irreducible CFG stays a CFG loop).

The footprint comes out of SSA form. The pass never looks at seaimp ops.
Lifting at the seaimp level instead would need the set of variables and
regions the component writes, computed from `seaimp.set` and the region
ops. Mem2Reg already computes that set. Also, the seaimp verifier does not
allow a handle inside a nested region (SeaImpOps.cpp:160-172).

### Structured input: `seaimp.loop` (later)

A structured imperative loop over variables (`seaimp.loop`) is another
possible source. Its lowering would be Mem2Reg with
`PromotableRegionOpInterface` on `seaimp.loop`, the way `scf.while` adds
an iteration argument per promoted slot. Upstream has the mechanism at our
pin. [HYP] The interface forbids changing successor-bearing terminators
in `setupPromotion`, so a terminator-with-exits form (D1 a) would need a
single-exit `seaimp.loop`, or exits handled after promotion. No producer
needs this today.

### The SeaHorn exporter

Recommendation: the exporter never emits `sea.loop`. If SeaHorn exports
loops at all, it emits them as CFG cycles with its Mem-SSA phis at the
heads. That is already the input `sea-lcssa` / `sea-lift-loops` expects,
so the exporter's contract stays CFG plus Mem-SSA. [HYP] SeaHorn's shadow
memory phis at loop heads map to head block arguments with no new export
code. This is untested: the exporter emits loop-free programs today.
Pure functions differ: their boundary is the C function, which only the
exporter knows. That is one reason they wait.

## 3. What consumers do with it

### Unrolling

Unrolling is k-fold application: copy n of the body gets state
s_n = next of copy n-1 and context c·[n]. `loop.next` of copy k-1 goes to
a cut, and `loop.exit j` goes to exit successor j. This is sea-unroll's
edge rule, with the WTO component replaced by the op:

| sea-unroll on the CFG | k-fold on `sea.loop` |
|---|---|
| entering edge appends 0 | entering the op: context c·[0] |
| feedback edge increments the last index | `loop.next`: c·[n+1] |
| at index k: cut block, `sea.unroll_cut = {head, ctx}` | `loop.next` of copy k-1: the same cut, ctx c·[k] |
| exit edge drops the indices of exited components | `loop.exit j` |
| copy keeps `sea.block_ids`, `sea.block_ctx` on its terminator | same |

Site contexts and VC names (`nd.7.3.0`, `stack.4.2.0`), block names, and
cut names (head id, ctx) can all be preserved. The head is the region's
entry block and has the component's id, and the op nesting equals the WTO
component nesting. The bound counts head visits as before: k copies of the
body.

There are two ways to get it:

- (a) `sea-inline-loops`: turn `sea.loop` back into a CFG loop. The region
  is inlined, the head takes the `iter` operands from the preheader,
  `loop.next` becomes `sea.br` to the head, `loop.exit j` becomes `sea.br`
  to successor j, and the `ins` arguments are replaced by the operands.
  Then sea-unroll runs unchanged. This is the definition for the VC, the
  way the seaimp lowering defines seaimp.
- (b) a direct unroller on `sea.loop`. It needs its own copy of the cut
  bookkeeping, and the fix of `Unroll.cpp:232-236` (overwriting nested
  contexts) for a `sea.loop` inside a CFG loop.

Recommendation: (a). It reuses the contexts, the cuts, `makeCutQuery`, the
loops file and the per-loop bounds as they are. Counts such as
`unroll: copies=` change by the one-op blocks that the lift adds. That is
incidental output.

### What changes

- `--unroll-check-cuts`: with (a), nothing. The cut query is made from
  sea-unroll's output (`sea-vc.cpp:6225-6240`), after inlining.
- Loops file: `loopsOf` reads the WTO of the program's region
  (`UnrollLoops.h`). A program given with `sea.loop` ops has no top-level
  components. sea-vc writes the file after `sea-inline-loops`, or
  `loopsOf` walks `sea.loop` nesting (same heads, depths and exits).
  Format version 1 is unchanged.
- Replay: replay of the unrolled program is unchanged. `--replay-original`
  on input with `sea.loop` runs it through `execLoop`. Input files
  (`7@[3,0]=v`) and `ctx=` report fields do not change.
- Pipeline: for input with `sea.loop`, `sea-inline-loops` runs first in
  `sea-vc --lower`, before `sea-lcssa` and `sea-unroll`. CFG input keeps
  the decision-6 order. sea-vc does not lift unless asked (D5).

### The interpreter

The interpreter runs `sea.loop` directly (section 1). That is the point of
having its semantics: a counterexample of the unrolled program replays on
the program with loops.

### Summaries and havoc cuts

First slice implemented: "Summaries: first slice" below.

A summary is keyed by the signature: the state types, the input types, and
the head id. Its contract and the summarized program are in "Formal
semantics and summaries" below. Only the state is havocked, and the inputs
stay fixed. That is exact for the footprint. The memory granularity is the region: a carried memory is
havocked whole, including objects the loop never writes. [HYP] With the
one or few regions of a SeaHorn export this will be too coarse for C
loops. A per-object or written-range footprint is future work.

The fresh state needs sites, with names disjoint from every c·[n] (D6).
A `sat` of a cut
program is not a run of the original. Under "Counterexamples are runs"
(docs/agents/rules.md) it is an unknown unless it replays on the original
program. The verdict rests on Inv, a named premise discharged by the
`assert`s above.

## 4. Nesting, exits, asserts

- Nesting: an inner loop is a `sea.loop` in the outer body. Its context is
  c·[n_outer]·[n_inner], which is Unroll.md's context.
- Break or exit from several levels: one `loop.exit` per level through a
  one-op block (section 2). A loop with several exits has several `exits`.
  No exit index value or union of exit values is needed.
- Mixed forms: a CFG cycle inside a `sea.loop` body is refused in the
  first slice. The interpreter's WTO covers the program region only. A
  `sea.loop` inside a CFG loop works for the interpreter, since `runCtx`
  is one stack, but needs (b)'s nested-context fix for a direct unroller.
  The lifter lifts whole nests, so neither case arises from it.
- assert, assume, nondet, memhavoc and print in the body are allowed as
  run effects (D3 a). Under fixed inputs the body is still a function.
  Object creation (`sea.alloca`, `sea.malloc`, `sea.ptr.nondet`) is not
  allowed in the first slice (section 1). The lifter refuses a CFG loop
  that creates an object (`lift.allocation`); that loop's nest stays a
  CFG nest.
- A failing assert in iteration n ends the run with `assert-failed`, at
  that assert, with context c·[n]. `assert-ctx: [i,j]` is printed on
  `assert-failed` when the context is not empty, for both CFG loops (from
  `runCtx`) and `sea.loop`.
  In the unrolled program the asserts are merged by the lowering, and
  `sea.block_ctx` does not survive it (Unroll.md, step 3); the context
  of a copied assert comes from the attribute sea-unroll puts on it,
  `sea.assert_ctx`, which sea-merge-asserts keeps on the branch it makes
  (Unroll.md, "Names"), and `--replay-original` gives it for the
  original program's run.

## Formal semantics and summaries

This is the plan. It is to be proved in the formal semantics of the
dialect (see docs/reference/semantics.md), not in sea-mlir. sea's meaning
of `sea.loop`, the interpreter and this note follow that formalization
and are kept in sync with it.

Definition. The loop's semantics is fuel-indexed: L_f runs at most f
iterations, and an execution that needs more has no outcome under L_f.
L is the union over f, which is the least fixpoint of section 1. Iteration
n reads inputs only at keys c·[n], so distinct iterations have disjoint
input keys. This is what makes havoc-based summaries sound: one iteration
with inputs at a key no other part of the program reads stands for every
iteration n.

Summary contract, carried by the `inv` and `post j` regions of `sea.loop`:

- an `Inv` region over (state..., ins...) -> i1;
- optional `Post_j` regions, one per exit, over (ins..., s0..., v_j...)
  -> i1. There is no default: an exit without `Post_j` continues with the
  value the summarized iteration computes.
- Both are pure: no nondet, no object creation, no asserts. Both must not
  fail: Inv (Post_j) evaluates without error in every state it is applied
  to. The verifier checks this where it is decidable (no op that can fail,
  such as a load); otherwise it is a VC obligation.

Obligations. Step, Exit and Body safety hold for all inputs I and all
iterations n:

- Init: Inv(s0, x). In the summarized program this is the `assert` below,
  so a VC discharges it.
- Step: Inv(s, x) and B(s, x, n) = next(s') imply Inv(s', x).
- Exit (only for an exit with `Post_j`): Inv(s, x) and B(s, x, n) =
  exit_j(v) imply Post_j(x, s0, v).
- Body safety: Inv(s, x) implies that B(s, x, n) is not a violation: not
  assert-failed, not a memory error, not a limit or another error kind.
  Keeping the body's asserts in the summarized program replaces this
  obligation. The summarized program below keeps them (the body runs once
  in it), so there it is implied.

Summary context. The summarized iteration reads its inputs at c·[*], a
context entry `*` that no execution produces: iteration indices are
integers, and call entries (`@<site>`, Unroll.md decision 5) are another
kind. So c·[*] is disjoint from every key the rest of the program reads,
by construction. The alternative, c·[k] for some k, is rejected: every
integer k is the key of a real iteration of the original, so a model of
the summarized program would replay as iteration k of the original, and
the key would be "fresh" only because the loop was removed. The VC and
the formal semantics use the same c·[*]; the fresh state s is read there
too, at sites of its own (D6).

The summarized program replaces the loop by:

    assert Inv(s0, x)
    s := fresh at c·[*];  assume Inv(s, x)
    one iteration of the body, inputs at c·[*]:
      next(s')   -> assert Inv(s', x); block
      exit_j(v)  -> without Post_j: continue at exit j with v
                    with Post_j:    assert Post_j(x, s0, v);
                                    v' := fresh at c·[*];
                                    assume Post_j(x, s0, v');
                                    continue at exit j with v'

Assuming Post_j without the assert would be unsound: a wrong Post_j would
be taken silently.

Theorem (planned), as a simulation, under the obligations and with no
object creation in the body:

- every run of the original that reaches exit j of the loop with v (and
  the same object table) has a run of the summarized program that reaches
  exit j with v;
- every violating outcome of the original inside the loop is reachable in
  the summarized program, or is ruled out by the obligations.

Safety follows: if the summarized program is safe, so is the original
(partial correctness).

## 5. Open decisions

D1. Exit form.
- (a) `sea.loop` is a terminator with exit successors; `loop.exit j`
  passes that exit's values.
- (b) A value op returning (exit index, the values of every exit). The
  fields of the untaken exits need a value, and sea has no undef.
- (c) Single exit only. A pre-pass funnels the exits into one block with a
  tag argument, which has the same placeholder problem as (b).

Recommendation: (a). MLIR accepts an op with both regions and successors
(checked at the `LLVM_REVISION` pin of the first step: ODS with a region,
variadic successors and `Terminator` parses, prints and verifies;
block predecessors count the loop's exits; canonicalize, cse and sccp
treat it as a terminator that is no `BranchOpInterface`, so they keep
the exit blocks' arguments). The fallback was (b) with zero placeholders.

D2. Read-only values.
- (a) Implicit capture (non-isolated region, like `scf.for`).
- (b) `IsolatedFromAbove` with explicit `ins`.
- (c) Implicit capture, with the footprint computed on demand
  (`getUsedValuesDefinedAbove`).

Recommendation: (b). The footprint is in the printed op, which is what
summaries key on. The cost is rematerialized constants.

D3. Effects in the body.
- (a) assert, assume, nondet and memhavoc allowed, with sites per (site,
  context). No object creation (`sea.alloca`, `sea.malloc`,
  `sea.ptr.nondet`) and no object naming on first execution (`sea.global`,
  `sea.segment`; section 1) until objects are named by context and
  summaries get the "table only grows" clause.
- (b) Strict: assert becomes a carried "ok" flag, and nondet becomes
  explicit input operands.
- (c) As (a), and the summary consumer refuses the bodies it cannot
  handle.

Recommendation: (a) now, and (c) when summaries come. (b) changes the
program's shape and its replay names.

D4. Where lifting runs.
- (a) Sea form after `sea-lower-seaimp` and `sea-lcssa` (`sea-lift-loops`).
- (b) The seaimp level, with the footprint computed from seaimp ops. This
  conflicts with the seaimp verifier.
- (c) A structured `seaimp.loop` from front ends, lowered by Mem2Reg.

Recommendation: (a). (c) only when a front end produces structured loops.

D5. VC elimination and pipeline.
- (a) `sea-inline-loops` then sea-unroll; sea-vc lifts only on request.
- (b) A direct k-fold unroller.
- (c) Always lift CFG loops (one path).

Recommendation: (a). Lifting by default would change the decision-6
order for every looped program with no consumer that gains from it.
Lifting pays once summaries exist.

D6. Names of a havoc cut's fresh values. The note picks the context c·[*]
(section "Formal semantics and summaries"), disjoint from every c·[n].
Resolved in the summaries step ("Summaries: first slice"): `*` is a
context entry, written `ctx [3, *]` in the IR, `[3,*]` in input files
and run reports (`7@[3,*]=v`, `ctx=[3,*]`), and `s` in VC names
(`nd.7.3.s`); stored as the i64 entry -1 (`sea::kSummaryCtxEntry`), which
no iteration index takes. The fresh state and `v'` get new sites, numbered
after every site of the program (as `sea-lower-box-all` numbers its
indices), one per value, read at c·[*]. Post_j's fresh `v'` have sites
of their own, distinct from the fresh state's and from the body's (which
keep their sites, at c·[*]); the numbering continues across loops, so
two summarized loops never share a fresh site
(`test/Transforms/summarize-loops.mlir`, `@two`).

- Formal encoding: a context entry is either an iteration index n or the
  summary entry `*`. A loop nested in a summarized body extends the
  context as usual, so its iteration m reads at c·[*]·[m].
- Why disjointness is what the proof needs: take a run of the original
  with inputs I that violates or exits in iteration n. The summarized run
  uses I' with I' = I outside the loop and I'(c·[*]·rest) =
  I(c·[n]·rest). I' is well defined only because no execution of the
  original reads a c·[*] key. With c·[k] instead, I'(c·[k]·rest) would
  have to equal both I(c·[n]·rest) and the value I gives at iteration k.
- Replay: a model of the summarized program that reads c·[*] keys is not
  an input of the original, so it does not replay there. This is
  expected. A summary's counterexample is spurious until it is confirmed,
  for example by unrolling or by a concrete run.

D7. `assert-ctx:` in run reports (section 4). It is independent of
`sea.loop` and useful for CFG loops now. Implemented: `sea-run` prints
`assert-ctx: [i,j]` (jsonl `assert_ctx`) from the interpreter's run
context, and `sea-vc --replay-original` prints `replay.original:
assert-ctx:` for the original program's run; the replay of an unrolled
program prints `replay: assert-ctx:` from the copied assert's
`sea.assert_ctx` (Unroll.md, "Names").

D8. Summary havoc of a carried memory with pointer pieces or tracked
marks. Havocking a carried memory whole (section 3, "Summaries") also
havocs the pointer pieces it holds (fat-pointer companions, provenance)
and its tracked marks, which the body may never touch.
- First slice of summaries: summarize only loops whose carried memories
  have no pointer pieces and no tracked marks; other loops keep
  unrolling. Implemented as a program-wide check ("Summaries: first
  slice").
- Later: a havoc restricted to the body's write footprint: the written
  cells are havocked, the others (pieces and marks included) are kept
  from s0, and Inv may refer to s0.
- Open: summaries of abstract programs vs of placed ones.

### Minimal first step

The smallest useful slice: the op, its interpreter semantics, and its
elimination for the VC.

1. ODS for `sea.loop`, `sea.loop.next` and `sea.loop.exit`, with parser,
   printer and verifier. The verifier checks: state and `next` types equal;
   `exit j` types equal successor j's arguments; entry arguments = state
   followed by inputs; no `ctx` on sites inside; no CFG cycle in the region
   other than through nested `sea.loop`; no `sea.alloca`, `sea.malloc` or
   `sea.ptr.nondet`; `next` / `exit`
   pass the last version of each memory. Tests:
   `test/Dialect/Sea/loop.mlir`, `loop-invalid.mlir`.
2. Interpreter `execLoop` with contexts. Test `test/Interp/sea-loop.mlir`:
   a nondet read per iteration reported with `ctx=[n]`; nested loops with
   `ctx=[i,j]`; break of the outer loop from the inner one; a failing
   assert in iteration 2; a loop that does not terminate stops with the
   `step-limit` cut-off and no assert failure.
3. `sea-inline-loops`, first in `sea-vc --lower`, and the `vc.loop-unlowered`
   refusal without `--lower`. Test `test/VC/sea-loop-unroll.mlir`: a
   `sea.loop` program and its hand-written CFG twin give the same cut
   (head, ctx), the same `nd.<site>.<ctx>` names in the model, and the same
   verdicts at bounds below and at the trip count, including
   `--unroll-check-cuts` exit 9.
4. Oracle: a differential unittest. It generates random structured
   `sea.loop` programs and checks that the interpreter on P and on
   `sea-inline-loops(P)`, given the same (site, context) inputs, takes the
   same run (same reads, same outcome). This follows `unittests/Lcssa`.

Implemented, with these choices beyond the list above:

- Step 0 held (D1 above). `sea.loop` has no successor operands: the exit
  blocks' arguments come from `loop.exit` inside the region, so the loop
  does not implement `BranchOpInterface`. Passes of the VC lowering that
  rewrite edges do not handle a `sea.loop`; in sea-vc none sees one,
  since `sea-inline-loops` runs first, and run alone they refuse it:
  sea-split-critical-edges, sea-prune-edges and sea-unroll any `sea.loop`
  (`*.loop-op`), sea-lcssa a value that needs a block argument in a block
  a `sea.loop` branches to (`lcssa.loop-exit`). The first pass of the VC
  lowering refuses a `sea.loop` (`lower.loop-op`), so no lowering pass
  sees one.
- A `sea.loop` inside a CFG loop runs in the interpreter (its context
  follows the CFG loop's, and its exit edge takes the WTO edge rule); for
  the VC it is inlined first like any other.
- sea-vc: `sea-inline-loops` runs in the `--unroll` pre-pass, before
  `sea-lcssa` and `sea-unroll`. Without `--unroll` a selected program with
  a `sea.loop` is refused right after parsing (`vc.loop-unlowered`), with
  or without `--lower`; `verifyBmcForm` refuses one too. The loops file
  (`--unroll-loops-out`, `sea-dump-loops`) is computed on an inlined
  copy; the program kept for `--replay-original` keeps its `sea.loop` ops.
  Programs `--program` does not select are inlined (the lowering runs
  over the module).
- Interpreter: a memory input must be the current version of its chain
  and share no buffer with the state (`interp.loop-input-version`).
- The oracle also runs `sea-lcssa` + `sea-unroll` (bound 6, above every
  head count of the generated programs) on the inlined form, against the
  `sea.loop` run.
- The oracle also runs two more generator modes: `--level=abstract`
  (`!sea.ptr` memories, an object made before the loops and passed in as
  an `ins`, no addresses) and `--level=abstract --outer=loop` (the loop
  around the `sea.loop` is a `sea.loop` too, so the program has no CFG
  cycle; the contexts stay `[k, i]`). `--float=f32|f64` adds a float
  accumulator and a float `ins` to every `sea.loop` of either mode
  (docs/design/FloatingPoint.md, "As implemented (numerics)"). `--dump <dir>` writes the programs
  and their inputs for an external checker.

### Summaries: first slice

The contract is "Formal semantics and summaries" above; this is how sea
carries it. Rule followed: restrict and refuse by name rather than add
special forms, until a use needs more.

- Attachment: optional regions of `sea.loop` itself, after the body:
  `inv { ^bb0(state..., ins...): ... sea.yield %ok }` and `post j {
  ^bb0(ins..., s0..., v_j...): ... }`, at most one per exit, in exit
  order. In the op, `inv` is an optional region and `posts` a variadic
  region with one entry per exit (empty for an exit without Post_j)
  when there is an `inv`, none otherwise. Rejected: a separate summary
  op (it would have to name its loop and repeat the signature; the op
  is keyed by the signature already, D2). `sea.yield` (the terminator of
  a `sea.box.all` body) ends a summary region; the verifier refuses it in
  the body, and `loop.next` / `loop.exit` in a summary.
- Purity and no failure, checked by the verifier: a summary region is
  one block whose ops are sea ops without memory effects, regions or
  successors, with integer operands and results only, and no `nsw` /
  `nuw`. Integer ops are total, so Inv and Post_j cannot fail; a load
  (a memory operand) or a pointer op could, and is refused rather than
  made a VC obligation. A memory or pointer argument is allowed but
  unusable: an invariant about memory contents needs loads (later).
- The interpreter and `sea-inline-loops` ignore summaries: the loop
  means its body (section 1), the summary is a claim about it. No
  run-time check of Inv at the head: the VC checks the obligations for
  every state, a run-time check would add a second semantics of Inv (a
  failure kind and output) for a debugging aid only, and a Step failure
  of the VC is a state at c·[*], which no run of the original visits.
- `sea-summarize-loops` (`lib/Transforms/SummarizeLoops.cpp`) replaces a
  summarized loop in block P by the program of "Formal semantics and
  summaries": in P `assert Inv(s0, x)`, the fresh state (`sea.nondet` /
  `sea.mem.nondet` "sea.summary.state" at c·[*]), `assume Inv(s, x)`,
  a branch to the head; the body's blocks moved into P's region, the
  inputs replaced by the operands, its sites at c·[*]; `loop.next s'`
  becomes `assert Inv(s', x)` and `sea.unreachable`; `loop.exit j (v)`
  a branch to exit j, after `assert Post_j(x, s0, v)`, fresh v'
  ("sea.summary.exit") and `assume Post_j(x, s0, v')` when Post_j is
  given. The three obligation asserts carry the names `sea.summary.init`,
  `.step`, `.exit` (a NameLoc around the loop's or the terminator's
  location), which a replay prints with the failing assert; strong
  prints show the values they read ("Replay prints"). The program
  gets `sea.summarized = <n>`.
- Refusals (warning `summarize.<why>`, the loop and its summary stay):
  `nested` (in a sea.loop body or a CFG loop: c is not a constant, so
  the copy's sites cannot carry c·[*] as attributes; a sea.loop body's
  sites carry no ctx at all), `inner-loop` (a sea.loop in the body: its
  sites would need c·[*]·[m]), `state-type` (a fresh value that is not an
  integer, a float or a memory: `sea.ptr.nondet` makes an object, against the
  frame of section 1, and `sea.struct.nondet` makes null pointer
  leaves), and D8's `mem-pointer-pieces` / `mem-tracked`: some memory is
  havocked (a memory state, or a memory value of an exit with Post) and
  the program has a `sea.store` of an address or pointer value (pointer pieces
  can enter a memory only that way, a memmove copies what is there) or
  a tracked update or tracking marker. A fresh memory has neither, so it
  would not cover such a state. The check is program-wide, not per
  chain: conservative. A havocked shadow memory alone does not count for
  `mem-pointer-pieces` (a shadow cell holds no pointer). `shadow-state`:
  a memory in the state or in the values of an exit with Post that is a
  shadow memory on some runs and a data memory on others (no fresh value
  has both roles). A shadow memory alone gets an arbitrary shadow
  memory, `sea.mem.nondet ... shadow` at `[*]`
  (docs/design/ShadowMemories.md, section 11), also in a loop that gets
  a loop write rule (docs/design/LoopWriteRules.md, section 4.5).
  Open, D8: summaries of abstract programs vs placed ones (the pass runs
  on the program as read, before placement).
- `sea-vc --summarize-loops` (needs `--lower`) runs the pass first, on
  the selected programs, before the loops file (which lists the loops
  left to unroll, refused ones included), `sea-inline-loops` and
  `sea-unroll`; refused and unsummarized loops then take the `--unroll`
  path (or `vc.loop-unlowered` without it). sea-unroll keeps a site
  with a context outside every loop (the summarized iteration at `[*]`:
  never copied), and still refuses one inside a loop
  (`unroll.site-context`), so a summarized loop and an unrolled one
  compose (`test/VC/loop-summary-mixed.mlir`). Without the flag summaries
  are ignored. unsat proves the original, under the theorem, with no
  separate premise: the obligations are asserts of the same query. A
  confirmed sat is a run of the summarized program, not of the original:
  `summary-cex: unconfirmed loops=<n>`, `result: unknown`, exit status
  10, decided from the program's `sea.summarized` attribute or from any
  site at a context with `*` (so a dumped summarized program keeps it).
  The failing assert's name says whether an obligation failed. Every sat
  is unconfirmed, also one that reads no `[*]` key and fails an assert
  outside the summarized iteration (in a loop unrolled after it): the
  run is not classified yet. Not yet with `--replay-original` (its exit
  6 would call a summary's run a lowering bug), `--check-inb`,
  `--split-asserts` or `--reach` (refused, `vc.summarize-loops-job`;
  without `--lower`, `vc.summarize-loops-config`). The cut check of
  `--unroll-check-cuts` runs on the summarized program, marked
  `sea.summary_cut_query` so that its sat is a reached cut, reported as
  usual (exit 9).
- `--seam` is refused (`summarize.seam`): an unsat under `--seam` rests
  on A-INB, discharged by `--check-inb`, which does not run on a
  summarized program yet. Follow-up: a summarized `--check-inb` job.
  [HYP] By the simulation argument, A-INB discharged on the original (the
  unrolled loop, with its cuts checked) might suffice: every access of
  a mapped run of the summarized program is an access of a run of the
  original, but the summarized program has runs no original run maps to
  (fresh states that satisfy Inv only), whose accesses that discharge
  does not cover; so it would need A-INB as an obligation of the
  summarized program, or Inv strong enough.
- The premises plain `--lower` reports, against a summarized program
  ([HYP], argued, not proved): `assume.addr0-is-null` is a fact of
  placement, the same for both programs; `assume.memset-bound` and
  `assume.symbolic-size-bound` are per-run premises the summarized
  program states over its own runs, a superset of the mapped ones
  (`--symbolic-size=assert` checks them in the same query; no object is
  made in a summarized body, section 1); `assume.ptr-meta-intact` is
  about pointers loaded from memory, and a havocked memory holds no
  pointer (D8 refusal); `assume.unroll-bound` is the other loops', and
  `--unroll-check-cuts` discharges it as before. None is relied on in a
  way the summary changes.
- Tests: `test/Dialect/Sea/loop-summary.mlir`, `loop-summary-invalid.mlir`,
  `test/Transforms/summarize-loops.mlir` (the rewrite and each refusal),
  `test/VC/loop-summary.mlir` (a counter to a nondet bound that
  unrolling cannot bound, proved by its invariant; a wrong Init, Step,
  Post; Body safety), `test/VC/loop-summary-d8.mlir`,
  `test/Interp/loop-summary.mlir` (the interpreter ignores a summary;
  inputs at `[*]`), `test/VC/loop-summary-mixed.mlir` (a summarized
  loop before an unrolled sea.loop or CFG loop: safe, unsafe, a reached
  cut, the loops file). Oracle `test/Transforms/summarize-loops-random.test`
  (`unittests/SummarizeLoops`): the simulation half of the theorem on
  sampled runs. For a run of the original that ends in or leaves
  iteration n, the summarized program with the inputs of D6 (body sites
  at [*] as at [n], the fresh state as the state at iteration n, a
  memory state included, fresh exit values as the values the run leaves
  with, except an exit value no Post constrains, which is changed and
  must show in the prints) ends with the same status at the same op and
  prints the same after the loop. The
  generated summaries hold on every run (Inv `true` or `i <= T`; Post
  `v_i == T` / `v_i < T`), not necessarily inductively: the oracle
  checks the construction of the summarized program, not the
  obligations, which the VC tests cover. `--float=f32|f64` adds a float
  accumulator to the state (fresh float values at [*], a changed fresh
  float exit value expected in the prints) and to the rules' loops
  (docs/design/FloatingPoint.md, "As implemented (passes)").

Follow-ups of the summaries (open, none started):
- loads in Inv / Post, so an invariant can speak of memory contents (the
  next widening, when a use needs it); no-failure then becomes a VC
  obligation (or a bounds premise);
- a havoc restricted to the body's write footprint, per object or range,
  with Inv over s0 (D8), and a per-chain D8 check instead of the
  program-wide one;
- summaries of a loop in a CFG loop or a sea.loop body (a context that is
  not a constant), and of a body that holds a sea.loop (c·[*]·[m]);
- a fresh pointer or struct state (object creation by context, section
  1);
- classifying a summarized sat: which assert failed, whether the run
  read a `[*]` key; a run that reads none and fails outside the
  summarized iteration could be confirmed on the original;
- `--replay-original`, `--check-inb` (with the A-INB question above),
  `--reach` and `--seam` with summaries;
- summaries of abstract vs placed programs (D8, open).

Next step, done: `sea-lift-loops` (section 2, "Implemented"). Its oracle
checks that run(lift(P)) = run(P) and that sea-unroll(inline(lift(P)))
has the same cuts and runs as sea-unroll(P). [HYP] Mem2Reg before
unrolling instead of after gives the same program up to trivial block
arguments; the lift oracle unrolls after Mem2Reg on both sides, so it
does not test this.

## Summaries in two stages

Status: implemented: the plain output (`sea-summarize-loops{strip-markers
manifest=}`), generated summary functions (`generate=`), loop names
(`sea-stamp-block-ids`) and the loop write rules footprint and distinct
("Loop write rules").

"Summaries: first slice" makes one tool answer for a summarized program:
`sea-vc --summarize-loops` summarizes, solves, and reports a sat as
`summary-cex: unconfirmed`, `result: unknown`, exit 10, and refuses the
jobs whose answers would mean something else (`--replay-original`,
`--check-inb`, `--split-asserts`, `--reach`, `--seam`). That stays as it
is, for clients that do not read the obligations themselves.

A client that owns the proof rule wants two stages instead:

1. summarization: `sea-opt --sea-summarize-loops` turns the loops into
   their obligations and writes a plain program, an *obligation
   program*, and a manifest that says which assert is which obligation
   and which inputs belong to the summarized iteration;
2. verification: `sea-vc` on the obligation program, with any flags
   (`--split-asserts`, `--reach`, `--check-inb`, `--seam`, ...), as on
   any program. A sat is a run of the obligation program, replayed
   exactly. What it means for the source is the client's reading, with
   the manifest.

### Plain output: an option that drops the markers

Where it lives: options of the pass, not a separate pass and not a
sea-vc flag.

    sea-opt --mlir-print-debuginfo \
      --sea-summarize-loops='strip-markers=true manifest=<file>' in.mlir -o obl.mlir

- `manifest=<file>` writes the manifest (below), with or without
  `strip-markers`; `-` is stdout, which the printed module shares, so
  give sea-opt `-o`. A file that cannot be written is error
  `summarize.manifest-out`.
- `strip-markers=true` drops the markers (below). It needs `manifest`
  (error `summarize.strip-no-manifest`): the markers are the only place
  that says a sat is not a run of the source, and the manifest is where
  that goes when they are dropped.
- The pass is a module pass (one manifest for the module's programs, as
  `sea-dump-loops` writes one loops file): pipelines name it at the
  module level, `builtin.module(sea-summarize-loops{...})`.

A separate `sea-strip-summary` pass was rejected: it would have to
recover the roles of the asserts, the loop of each fresh site and the
state component of each fresh value from the markers and names, the
reconstruction the manifest exists to avoid. No sea-vc flag: a client
that wants the plain program runs the two stages; a flag would make
sea-vc report a summarized program's sat as `sat` in one run, the
answer its checks exist to stop for other clients.

What is dropped:

- the program attribute `sea.summarized`;
- the context entry `*` of every site op of the summarized iteration:
  the fresh state (`sea.summary.state`), the fresh exit values
  (`sea.summary.exit`) and the body's sites. The summarized loop is
  top-level (`summarize.nested` refuses the others), so its context c
  is empty and c·[*] becomes the empty context: the sites become
  ordinary sites, VC names `nd.<site>`.

Nothing else changes: the asserts, their names (the `sea.summary.init` /
`.step` / `.exit` NameLocs), the nondet callee names, the program's own
asserts, a refused loop with its summary. The output has no
`sea.summarized` and no site at a context with `*`, so sea-vc treats it
as any program: no `summary-cex`, no exit 10, no `--summarize-loops`
refusals (the flag is not given).

Site numbers stay unique: fresh sites are numbered after every site of
the program, and the body's sites occur once (the loop is gone). The
postcondition checks that (site, context) stays unique
(`sea-summarize-loops.postcondition`). The input must carry no markers
(error `summarize.strip-marked-input`): a program summarized earlier, or
with a site at a `*` context, would lose its markers with no manifest
entry for them.

Replay is exact. A stripped site is an ordinary site of a block outside
every loop (the body was moved into the program's region and `loop.next`
became `sea.unreachable`, so no cycle is added): the interpreter reads
it at the empty context, the key the VC names it by. A sat of the
stripped program replays as any sat does, its values validated (exit 2
on a disagreement). The replay is a run of the obligation program, not
of the source; the manifest says which inputs are the arbitrary
iteration's.

Positions: the manifest names asserts by their locations, as sea-vc's
`assert-op:` prints them. The obligation program must keep them: printed
as text with `--mlir-print-debuginfo`, or as bytecode (`--emit-bytecode`).
Text without debug info would give sea-vc positions in the printed file
and no names (the rule for every name in a location,
docs/agents/sea-vc/replay.md, "LOCATIONS"), so the manifest's roles
would name the wrong asserts: with `manifest`, the pass refuses that case,
error `summarize.manifest-no-debuginfo`. It reads the printing flags
(`OpPrintingFlags`) and the value of sea-opt's `--emit-bytecode` (a query
sea-opt sets, `sea::setBytecodeOutputQuery`; other drivers count as text).
A pipeline that keeps the module in memory, or prints it some other way,
is the caller's to keep the locations.

### The manifest

JSON, one object, keys in alphabetical order (readers must not depend on
the order), versioned like the loops file (docs/reference/loops-file.md):

```json
{
  "format": "sea-summary-manifest",
  "programs": {
    "count": {
      "loops": [
        {
          "asserts": [
            {"at": "in.mlir:4:3", "at_name": "sea.summary.init", "role": "init"},
            {"at": "in.mlir:9:5", "role": "body"},
            {"at": "in.mlir:12:5", "at_name": "sea.summary.step", "role": "step"},
            {"at": "in.mlir:14:5", "at_name": "sea.summary.exit", "exit": 0, "role": "exit"}
          ],
          "at": "in.mlir:4:3",
          "exits": [{"fresh_sites": [4], "index": 0, "post": true,
                     "values": [{"name": "r", "type": "i32"}]}],
          "head": "1",
          "index": 0,
          "ins": [{"type": "i32"}],
          "iteration_sites": [2],
          "state": [{"fresh_site": 3, "name": "i", "type": "i32"}],
          "status": "summarized"
        }
      ]
    }
  },
  "stripped": true,
  "version": 2
}
```

- `programs.<name>.loops`: every sea.loop of the program that carries a
  summary, in pre-order (`index`); loops without one are not listed, nor
  are programs without such a loop.
- `head`: the first `sea.block_ids` entry of the loop's entry block (the
  id of the loops file and of sea-unroll's cuts); absent when it has
  none (a hand-written loop).
- `name`: the loop's `sea.loop_name`, when it has one ("Loop names");
  then the name of its declarations and rule options.
- `programs.<name>.side_prefix`: the prefix of the program's
  declarations, when `side-prefix` gives one.
- `at`: the loop op's position (`at_inlined` when it came from a macro).
- `status`: `summarized`, or `refused` with `refusal`, the warning kind
  (`summarize.nested`, ...); a refused loop has only `index`, `head`,
  `at`, `status` and `refusal`.
- `state`: per state component, in order: `type` (the printed MLIR
  type), `name` when the head block's argument has a NameLoc at the top
  of its location (`loc("i")`, `loc("i"(...))`; a NameLoc nested in a
  callsite or fused location, which `--mlir-use-nameloc-as-prefix` also
  prints, gives no name), and `fresh_site`, the site of its fresh value.
  Without such a NameLoc there is no `name`.
- `ins`: per input, `type` and `name`: the head block argument's, else
  that of the loop's operand (the same value outside the loop).
- `exits`: per exit, `index`, `post` (Post_j given), `values` (per exit
  value, in order: `type`, and `name` from the exit block's argument as
  for the state) and `fresh_sites`
  (the sites of the fresh exit values, one per value; an exit left from
  several blocks gets fresh values at each, listed in body order, so
  `fresh_sites[i]` belongs to `values[i mod n]` for n values; empty
  without Post_j; `null` at the memory an effect loop's `sea.box.set`
  gives, which gets no fresh site, named by `effect_value`, LoopWriteRules.md).
- `iteration_sites`: the sites of the body, which read the summarized
  iteration's inputs (at `[*]` before stripping), sorted. With the fresh
  sites, these are the inputs no run of the source has.
- `asserts`: the obligations and the body's asserts: `role` `init` |
  `step` | `exit` (with `exit`, the exit index) | `body` (an assert of the
  body in the summarized iteration: Body safety). Every other assert of
  the program is the program's own. Each is named by its location, in
  the fields of sea-vc's jsonl `assert-op` record (`op`, `op_inlined`,
  `op_name`), here `at`, `at_inlined`, `at_name`; the text report's
  `assert-op: <at> [inlined-at=..] [name=<at_name>]` matches it. An
  assert the pass adds (a role other than `body`) for an op whose
  location is a name has the op's position: sea-opt reads `loc("w0")`
  in a text file with the op's position there, as sea-vc does
  (docs/reference/output-formats.md, "Locations"). A name that still has
  no position (bytecode written without the fill) is located `w0:0:0`,
  the name as the file and no line: sea-vc would give it the position of
  its op in sea-vc's own input, which the manifest cannot know, so the
  pass gives it one that both name alike. Two asserts of a program at one
  location make the match ambiguous: warning
  `summarize.manifest-ambiguous`, naming the location.
- `stripped`: whether the markers were dropped.

Sites are site numbers, stable within the obligation program (VC name
`nd.<site>` when stripped, `nd.<site>.s` with the markers kept; the
replay's `nondet:` lines name them so). No line
numbers: they change with printing.

The client keeps: the reading of a sat (rerun the source with
`--unroll=k`, or other evidence), the bound, the prints it inserts, and
vacuity (`--reach` on the obligation program, which is plain). The
premises of a verdict on the obligation program are the client's too:
A-INB of a `--seam` run is discharged by the client's `--check-inb` run
on the obligation program, not by the pass.

### Generated summary functions

A client keeps invariants in a side file of `sea.func` macros
([PureFunctions.md](PureFunctions.md), section 4). The pass writes the
`inv` / `post j` regions, each one call of a per-loop function the
client defines.

    sea-opt --mlir-print-debuginfo --sea-stamp-block-ids \
      --sea-summarize-loops='generate=inv strip-markers=true manifest=m.json' \
      in.mlir -o obl.mlir
    sea-vc --link=defs.mlir --lower obl.mlir

- `generate=inv`: every sea.loop without a summary that the first slice
  accepts (the refusal checks run first, unchanged; a refused loop gets
  nothing, with its warning) gets `inv { ^bb0(state..., ins...): %ok =
  sea.call @<f>(<args>); sea.yield %ok }`; `generate=inv-post` also a
  `post j { ^bb0(ins..., s0..., v_j...): ... }` calling `@<g_j>` for every
  exit. No default: without `generate` nothing is generated; another
  value is error `summarize.generate-option`. A loop with a summary keeps
  its own (manifest `summary: given` vs `generated`). The loops are then
  summarized as any other.
- Names: `@<program>.loop.<head>.inv` and `@<program>.loop.<head>.post.<j>`,
  `<head>` the loop's name: its `sea.loop_name`, else the first
  `sea.block_ids` id of the loop's head (MLIR quotes a name that is no
  bare identifier); `<program>` the program's name, or the prefix
  `side-prefix=<program>=<prefix>` gives it ("Loop names" below). A loop
  with neither is refused, warning `summarize.generate-no-head` (run
  `sea-stamp-block-ids` first); a name the module has already (two loops
  with one head id, a sea.func of that name, or another program's
  declaration under the same prefix) is error
  `summarize.generate-name-clash`. The generated name is the only key.
- Signatures: `sea.func` takes integers and floats (PureFunctions.md, D4;
  floats since FloatingPoint.md S3), so the arguments are the integer and
  float components, in order: inv (state..., ins...) -> i1; post j
  (ins..., s0..., v_j...) -> i1. Memory, pointer and struct components are
  left out (a summary region cannot use them: no loads); the manifest
  lists them per function (`omitted`), and the log event
  `lower.summarize-loops` counts them (`omitted-args=`).
- Declarations: the pass adds one `sea.func private @f(<types>) -> i1`
  without a body per function, at the end of the module, tagged
  `sea.summary.generated = {program, head, role, exit}` (`head`: the
  loop's name, "Loop names"). A call always
  names a declared or defined `sea.func`. `--link` replaces a declaration
  by the side file's definition of the same signature
  (`link.signature-mismatch` otherwise). A declaration left without a
  definition is error `call.undefined` in `sea-inline-calls` (sea-vc: right
  after linking and inlining, before anything else) and
  `interp.call-undefined` in sea-run (once, before a run, a fuzz loop or
  `--fuzz-serve`; exit 1, bad input) and the interpreter: one rule over
  the whole module, every program (selected or not) and every macro.
- Refusals come first: under `generate=inv-post` the checks treat every
  exit as having a Post, so a loop that would be refused (a pointer exit
  value: `summarize.state-type`) gets no declaration and no generated
  summary.
- The calls are cloned with the region, as for any summary: the obligation
  program holds a `sea.call` at each use (Init, the assume, Step; Post
  twice), located at the loop; a failing obligation's `assert-at` names
  the side file's op with `inlined-at=` the loop.
- Manifest, per loop with a generated summary: `summary: generated` and
  `functions: [{name, role: inv | post, exit (post), args: [{from: state |
  ins | s0 | exit, index, type}], omitted: [...]}]`, the definitions the
  side file must provide, with their signatures. A loop that generation
  refused is listed with `status: refused` and its kind.

Rejected: unresolved names without declarations (the module would not
verify, so sea-opt fails after the pass) and a default definition `true`
(a missing definition would pass as the weakest invariant).

### Loop write rules

`footprint=<h>,...`, `distinct=<h>,...`, `effect=<h>|<h1>+<h2>,...`, `effect-mask=<h>,...`, `pair=<h>|<h1>+<h2>,...`
and `instrument-only=true` apply the loop write rules of
[LoopWriteRules.md](LoopWriteRules.md) (sections 4.1, 4.3 and 4.2) to the
loops with those head ids, before summarization:

    sea-opt --mlir-print-debuginfo --sea-stamp-block-ids \
      --sea-summarize-loops='generate=inv footprint=1 distinct=1 pair=1 strip-markers=true manifest=m.json' \
      in.mlir -o obl.mlir
    sea-vc --link=defs.mlir --lower --seam --program=<p> obl.mlir         # summary, within, distinct, rank
    sea-vc --link=defs.mlir --lower --seam --ackermannize=off --check-inb --program=<p> obl.mlir   # in bounds (rests_on)
    sea-vc --link=defs.mlir --lower --seam --program=<p>.pair.1 obl.mlir  # pair
    sea-vc --link=defs.mlir --lower --seam --ackermannize=off --check-inb --program=<p>.pair.1 obl.mlir   # its A-INB (rests_on)

- They need the two-stage form, `strip-markers=true manifest=<file>`
  (`instrument-only`: `manifest=<file>`); otherwise error
  `summarize.rules-two-stage`. The named loop must have a summary, given
  or from `generate=` (`summarize.rule-head`, also for a head id that
  names no loop of the module).
- footprint declares `@<program>.loop.<head>.fp.lo` / `.fp.len` (the
  integer state components, then the integer inputs -> i64), defined by
  the `--link` side file, and asserts after each write of the written
  memory that it lies in the bytes `[lo, lo + len)` from the write's base
  (`sea.loop.within`).
- distinct asserts before each write that its bytes are unmarked in a
  ghost shadow memory local to the iteration, then marks them
  (`sea.loop.distinct`): no byte is written twice in one iteration.
- effect (one loop) adds footprint, declares
  `@<program>.loop.<head>.effect.value` ((offset, integer inputs) -> i8)
  and `.effect.count.<j>` per exit ((integer inputs, integer exit values)
  -> i64), and asserts at each `loop.next` that every byte of the tile
  holds its value (`sea.loop.value`) and that the next tile starts where
  this one ends without wrap (`sea.loop.tile`), and at each `loop.exit`
  that the count is the tile start (`sea.loop.count`). In the summarized
  program the written memory at each exit is a `sea.box.set` over the
  loop's initial memory, `count - lo0` bytes from `b + lo0` (no fresh
  memory: the manifest's exit entry names it, `effect_value`, and its
  `fresh_sites` entry is `null`); the code after the loop runs on it. A
  symbolic count needs `sea-vc --seam` or `--mem=lambda`. The updates
  are memsets of any length and integer stores, and every exit passes
  the head's memory unchanged.
- effect over two loops, `effect=<h1>+<h2>` (L1 before L2, L2's memory
  L1's exit memory, tiles interleaved: round r writes L1's tile, then
  L2's right after it): per loop `.tile.lo` / `.tile.len` ((r: i64,
  integer inputs) -> i64), `.rank` ((integer state, integer inputs) ->
  i64), `.trips.0` ((integer inputs, integer exit values) -> i64), and
  one `@<program>.loop.<h1>.effect.value`; asserts `rank(s0) == 0`
  before each loop (`sea.loop.rank.init`), within and value as for one
  loop, the exact rank step without wrap (`sea.loop.rank.step`), at L1's
  `loop.next` the adjacency of L1's tile, L2's tile and L1's next tile
  (`sea.loop.adjacent`), and the trip counts at each exit and their
  equality after L2 (`sea.loop.trips`). In the summarized program L2's
  exit memory is one `sea.box.set` over L1's initial memory, from
  `tile.lo_1(0)` to `tile.lo_1(T)`. Refusals besides those of one loop:
  `summarize.effect-loops-chain`, `-base`, `-inputs`, `-count`,
  `summarize.pair-operands`.
- pair (one loop) declares `@<program>.loop.<head>.rank` (the integer
  state components, then the integer inputs -> i64) and asserts at each
  `loop.next` that the rank grows, unsigned (`sea.loop.rank`). It adds
  the pair program `@<program>.pair.<head>` after the program: the
  program's prefix (earlier loops summarized, their asserts assumed),
  then copy A of the body from a fresh state with Inv, which marks its
  writes in a ghost shadow memory G, then copy B from a fresh state with
  Inv and a larger rank, which asserts before each write that its bytes
  are unmarked in G (`sea.pair.disjoint`). Every other assert of the
  pair program is an assume, so its unsat proves that no byte is written
  by two iterations only together with the iteration program and the
  `--check-inb` jobs of both programs (the manifest's `rests_on`); every
  sea-vc run of the pair program says so, `assume.pair-iteration:
  program=<p> asserts=<n>` (LoopWriteRules.md, section 6). Under `instrument-only` pair adds the
  write-once claim instead: a shadow memory in the loop's state, checked
  and marked at each write (`sea.loop.once`), for bounded runs.
- pair of two loops, `pair=<h1>+<h2>` (L1 before L2, L2's memory L1's
  exit memory): the pair program `@<program>.pair.<h1>.<h2>`, copy A of
  L1's body, whose `loop.next` and `loop.exit` both go to copy B of L2's
  body (the exiting iteration of L1 may write), no rank. Under
  `instrument-only` the write-once claim runs through both loops (L1's
  exits pass it into L2's state). Refusals besides those of pair:
  `summarize.pair-chain`, `summarize.pair-operands`.
- `instrument-only=true` writes the instrumented loop and summarizes
  nothing: the program for bounded runs (`sea-vc --unroll`), whose sat is
  a run of the source.
- Refusals are errors (LoopWriteRules.md, section 4.4): the summary
  refusals, `summarize.write-memories` / `-memory-kind` / `-op` / `-base`,
  and `summarize.pair-cfg` (distinct: writes
  in more than one block; pair: writes not in one block that dominates
  every `loop.next` and reaches no `loop.exit`),
  `summarize.pair-prefix-loop` (pair: a loop before it that the prefix
  cannot summarize), `summarize.pair-chain` and `summarize.pair-operands`
  (a pair of loops), `summarize.effect-exit-writes`,
  `-exit-memory`, `-other-memory`, `-write-op` (effect),
  `summarize.effect-loops-chain`, `-base`, `-inputs`, `-count` (effect
  over two loops),
  `summarize.rule-name-clash`,
  `summarize.rules-no-module` (a program outside a module: the
  declarations have nowhere to go). The pass
  still writes the manifest, with the loop `status: refused`.
- The manifest is version 2. Per ruled loop: `rules` (`{rule, status:
  applied | refused | skipped, refusal, rests_on}`; footprint, distinct
  and effect rest on `--check-inb` of their program when it accesses a
  data memory, docs/design/LoopWriteRules.md section 4.5), `writes` (`memory`: the state
  index, `base`: the `ins` index, `updates`: `{at, op}`), the
  declarations in `functions` (roles `fp.lo`, `fp.len`, `effect.value`,
  `effect.count`, `rank`, `tile.lo`, `tile.len`, `trips`), the assert
  roles `within`, `distinct`, `value`, `tile`, `count`, `rank`, `once`,
  `rank.init`, `rank.step`, `adjacent` and `trips` (an effect over two
  loops lists both heads in its rule, `heads`), and per exit of an effect
  loop `effect_value` (its `fresh_sites` entry is `null`). A pair
  program is an entry of its own under `programs`, `kind: pair`
  (LoopWriteRules.md, section 6). effect's `--check-inb` checks the
  box.set's range at the exit. Under
  `instrument-only` the loop's `status` is `instrumented`, and `asserts`
  lists the rule asserts only. Version 1 fields are unchanged.

### Loop names

`sea-stamp-block-ids` stamps `["<n>"]` on the terminator of every CFG
block of a program that has no `sea.block_ids` (the program's region and
every sea.loop body, nested ones included; not summary regions or box
bodies), n counting in pre-order: a block, then the body blocks of the
sea.loop that ends it, then the next block. That is the block order after
`sea-inline-loops`, which moves a body's blocks right after the loop's
block, so the ids are the position ids sea-unroll and the loops file give
the inlined program: stamping first changes no head id they report
(`test/Transforms/stamp-block-ids.mlir`). A program without sea.loop gets
the ids `tagBlockIds` (sea-vc --reach) gives. A program some block of
which has ids is left as it is; when only some of its blocks have ids,
warning `stamp.partial-ids` (its loops without ids stay unnamed).

Stability: an id is a position. Edits inside blocks keep every id;
adding, removing or moving a block renumbers the blocks after it in that
order, so a side file keyed by those names follows such edits only if the
producer gives stable ids (the exporter's, which the pass never changes).

Given names. A producer names a loop with `sea.loop_name = "<name>"` on
the terminator of its head block (the entry block of the sea.loop body;
for a CFG loop, the branch at the end of its head, which
`sea-lift-loops` makes that entry block, keeping the attribute):

    sea.cond_br %lt, ^body, ^out {sea.loop_name = "tiles"}

sea-summarize-loops names a loop with a `sea.loop_name` by it, and every
other loop by its head id, as before: in the generated declarations
(`@<program>.loop.tiles.inv`, `.fp.lo`, `.rank`, ...), in the pair
programs (`@<program>.pair.tiles`), and in the rule options
(`footprint=tiles`, `pair=tiles+copy`, `effect=tiles@2`). A named loop
is not named by its head id: `footprint=1` on it is
`summarize.rule-head`. Adding a block before the loop changes its head
id, not its name, so the side file stays valid. The sea canonicalizer
keeps the attribute where it keeps a block's ids (the merge of the
head's only successor into the head; a fold that ends the head early).
Positional ids stay the names of the loops file, of `sea-unroll{at=}`
and of `--sea-dump-loops`, which do not read `sea.loop_name`.

- A name is a string `[A-Za-z_][A-Za-z0-9_]*`, otherwise error
  `summarize.loop-name`: no `.` (the roles of a declaration name follow
  the loop's name after a `.`), none of the separators of the rule
  options (`,` `+` `@`), and never a number, so never a position id.
- Two loops of a program with one name, one of them given, are error
  `summarize.loop-name-clash` (the name keys the declarations and the
  options). Two loops with one head id and no given name stay as
  before (`summarize.generate-name-clash` under generate).
- A `sea.loop_name` on any other op names nothing: warning
  `summarize.loop-name-ignored` (for example a CFG loop that
  `sea-lift-loops` refused). The pass's output keeps a `sea.loop_name`
  only on the head of a `sea.loop`: the head of a summarized loop is a
  block of the obligation program, and the pair programs' copies are no
  loops, so their names are dropped.
- Two loops of a program with one name, given or a head id, that a rule
  option names (either side of `<h1>+<h2>` too) are error
  `summarize.rule-head`: the option cannot tell them apart.
- These checks run when generate or a rule asks for names.

Side prefix. `side-prefix=<program>=<prefix>,...` names the
declarations of the loops of `<program>` `@<prefix>.loop.<name>.<role>`
instead of `@<program>.loop.<name>.<role>`, so a side file written for
one program serves a program of another name, such as a mutant:

    sea-opt --mlir-print-debuginfo --sea-stamp-block-ids \
      --sea-summarize-loops='generate=inv footprint=tiles side-prefix=fill_m3=fill strip-markers=true manifest=m.json' \
      fill_m3.mlir -o obl.mlir
    sea-vc --link=fill-defs.mlir --lower --program=fill_m3 obl.mlir

- The prefix names the declarations only. Programs keep their names, the
  pair program too (`@fill_m3.pair.tiles`), and so does the
  `sea.summary.generated` tag's `program`.
- A program the module does not have, an item not of the form
  `<program>=<prefix>`, or two prefixes for one program are error
  `summarize.side-prefix`. Without the option nothing changes.
- Two programs of one module given one prefix, with loops of one name,
  would share a declaration: refused, `summarize.generate-name-clash`
  (or `summarize.rule-name-clash`), as two loops of one name. Run them
  as separate modules.
- A declaration the side file does not define is still error
  `call.undefined` in sea-vc: a prefix or name the side file does not
  define fails; a side-file function bound to another loop is still
  checked by its obligations.

The manifest records the names: a loop entry's `name` (its
`sea.loop_name`, next to `head`, the head id, when it has one), and a
program entry's `side_prefix` when the option gives one; each
declaration's name is in `functions`. In the rule entries (`heads`, a
pair program's `rests_on`), `head` is the loop's name as the options
take it. Without a `sea.loop_name` and without `side-prefix` the
manifest is as before.

Rejected: a name from the loop's location (a NameLoc, or the file
position the client emits). The location of a lifted loop is that of its
head's first op, which may be a value's name; positions are not unique
(two loops on one line, a macro) and change with source edits; and every
program with such locations would get new names, not only the ones that
ask. A `loop-names=<program>:<head>=<name>` option keys on the head id,
so it moves with the blocks as the side file does.

`sea-dump-loops` gives each loop's head, position, depth and exits (the
loops file, a stable contract for bounds), not its signature; the
signature of each function to define is in the summary manifest, which a
client gets without keeping the output (`generate=... manifest=<f>`); the
manifest still needs `--mlir-print-debuginfo` or `--emit-bytecode`, since
the pass refuses a manifest with text output without debug info,
`-o /dev/null` included (`summarize.manifest-no-debuginfo`).

### Replay prints

A sat of an obligation says which assert failed; to read it one needs
the values the assert read, most of which are no input of the replay:
the successor state is computed in the body, and an exit value often
too. `sea-summarize-loops` therefore adds print ops of those values to
the iteration program, so neither the user nor a client inserts
`sea.print`s by hand. Per summarized loop, scopes `loop.<head>.<what>`,
`<head>` the loop's name of "Loop names" (its `sea.loop_name`, else its
head id; `loop.#<index>`, the manifest's index, for a loop with neither):

| scope | values | where |
|---|---|---|
| `init` | s0 | in P, before `sea.summary.init` |
| `in` | the ins x | in P, before `sea.summary.init` |
| `state` | the fresh state s | in P, after `assume Inv(s, x)` |
| `next` | s', the values of `loop.next` | in its block, once all are defined |
| `exit.<j>` | v, the values of `loop.exit j` (every exit, with or without Post_j) | in its block, once all are defined |

Each value is tagged by the NameLoc name of its block argument (the
head's for s0, s and s'; the head's or the operand's for x; the exit
block's for v), the manifest's `name`, else by its position:

    print: loop.1.state.i = 9 : ui32
    print: loop.1.next.i = 11 : ui32

and, for a loop with `sea.loop_name = "scan"`, `print: loop.scan.next.i
= 11 : ui32`, which stays when a block is added before the loop.

`next` and `exit.<j>` sit right after the last of their values defined
in the terminator's block (at its start when none is), so they come
before the loop rules' asserts at the terminator (`sea.loop.rank`,
`sea.loop.count`, ...) and before the body's asserts that follow the
values, and a failure of any of those shows them too. Only integer,
address, pointer and struct values are printed: a memory (or a value of
any other type) is not (a sea.print shows a register value; a range
would need an address and a length the pass does not know), and its
position is skipped.

A sea.box.all claim is not printed either: a value that is one, or an
i1 `sea.and` / `sea.or` tree over one (`sea::mayPrintStrong`), gets the
tag line `print: loop.<head>.<what>.<name> = <unprinted: box.all claim>`
instead. A strong print would be a use of the claim out of assert
polarity, which sea-lower-box-all refuses (error `box-all.use-print`,
on a program that proves without the print), and a use in the cone of
the box's index, which keeps sea-merge-witnesses from merging it
(Print.md, "Strong prints made by passes";
test/VC/loop-summary-prints-box.mlir).

Strong prints, not weak ones: the successor and exit values are
computed, rarely carry a name, and a weak print would need a fresh
NameLoc (which renames the value's VC symbol) and would dangle where
the lowering folds the value. OpSem encodes no print, and the VC takes
the cone of the asserts, so the query is byte-identical without the
prints (test/VC/loop-summary-prints.mlir, with and without
`strip-markers` and `--seam`). A print may keep a value alive that
nothing else uses (a component Inv ignores, an exit value nothing after
the loop reads); the lowering and the replay then compute it, so counter
lines may change (`validate: checked=`, `vc.assume-fold`'s
`int-uses`, `lambda.*` under `--mem=lambda`), the query does not.
`--print=off` hides the output only; `--print-refs=weak` turns the
prints into weak ones, which removes the strong uses (and renames
values, Print.md).

The prints are ordinary ops, so they stay in the plain obligation
program of `strip-markers=true` and print in a client's own sea-vc
run, and in sea-run. Not printed: the pair programs' copies of the
body (`@<program>.pair.<head>`), the instrument-only program (no
summary; its prints would be the source's), the fresh exit values v'
(their `nondet:` lines show them). The oracles `sea-summarize-loops-test`,
`sea-loop-effect-test` and `sea-loop-effect2-test` compare the prints
of the original and the summarized program after the loop: they leave
out the `loop.` scopes, which the original has no counterpart of.

Names: the MLIR parser keeps no SSA names, so a hand-written program
gets names only from locations (`^head(%i: i64 loc("i"), ...)`); a
producer that has names (the SeaHorn exporter, a front end) puts them
in NameLocs, and `--mlir-print-debuginfo` keeps them between tools.
A value printed without one, and a value that `--print-refs=weak`
leaves without one, are still a strong value at a stable position.

### Open decisions

- O1. `strip-markers` without `manifest`: an error (implemented) or
  allowed. Recommendation: error; the markers' information has to go
  somewhere.
- O2. Assert identity: locations plus the `summarize.manifest-ambiguous`
  warning (implemented), or a unique name per obligation
  (`sea.summary.step.<loop>.<k>`), which changes the names every
  summarized program reports today. Recommendation: locations; names if
  a client hits the ambiguity.
- O3. A sea-vc flag that strips. Recommendation: none; the two stages
  are the interface.
- O4. Closed: the pass prints the initial state, the ins, the fresh
  state, the successor state and the exit values ("Replay prints"); the
  use was a failing step whose replay showed neither the successor nor
  the components' names.
- O5. Two programs of one module that share a prefix and a loop name:
  refused (implemented), or one declaration that both call when the
  signatures match. Recommendation: refuse until a client runs mutants in
  one module.
- Decided: declarations resolved by `--link`, names from `sea.loop_name`
  or `sea.block_ids` with a refusal without them, the program's name or
  a `side-prefix` before them, integer-only signatures with the omitted
  components in the manifest, `generate=inv|inv-post` without a default
  ("Generated summary functions").
