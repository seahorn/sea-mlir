# Procedures in seaimp (proposal)

Status: proposal. See also [SeaImp.md](SeaImp.md) and [PureFunctions.md](PureFunctions.md) (macros). Decided: the ops are seaimp ops (`seaimp.proc`,
`seaimp.call`, `seaimp.return`); seaimp is the imperative subset that
elaborates to sea, and elaboration removes every procedure. There is no
current application: this note designs only what is small and clearly
right, and refuses the rest.

## 1. What and why

A procedure is a named piece of imperative code with register arguments
and results. Its body is a CFG like a program's: it may make nondet
values, assume, assert, branch and loop, and use seaimp variables. It is
not a macro: `sea.func` / `sea.call` (docs/design/PureFunctions.md) are
pure, one block, total, and `sea.call` is `Pure`, so cse may merge two
calls and DCE may drop one. A procedure call has effects and stays where
it is. The two stay separate concepts; a procedure may call macros.

Procedures exist only in seaimp. sea has none: elaboration
(`sea-lower-seaimp` and the passes before it) inlines every call, as it
turns variables into SSA values. Everything downstream of seaimp (the VC
lowering, the VC, sea-run's interpreter, replay) sees programs without
procedures and needs no change.

## 2. Ops

```mlir
seaimp.proc @clamp(%x: i32, %hi: i32) -> i32 {
  %t = seaimp.var "t" [0] : !seaimp.var<i32>
  %gt = sea.icmp sgt, %x, %hi : i32
  sea.cond_br %gt, ^big, ^small
^big:
  seaimp.return %hi : i32
^small:
  %n = sea.nondet "nd_int" [1] : i32
  sea.assume ...
  seaimp.return %x : i32
}

sea.program @main {
  ...
  %r = seaimp.call @clamp(%a, %b) : (i32, i32) -> i32
  ...
}
```

- `seaimp.proc`: a top-level symbol (`IsolatedFromAbove`, `Symbol`,
  `FunctionOpInterface`), next to `sea.program` and `sea.func`. Arguments
  and results: integers, floats, pointers, structs (the register types of
  `seaimp.var`, without memory); zero or more results.
- Body: a CFG region of `sea.br` / `sea.cond_br` blocks, as a program's.
  Admitted: the sea ops a program admits except `sea.halt`, memory ops
  and allocations; `sea.nondet`, `sea.assume`, `sea.assert`, prints,
  `sea.call` of macros, `seaimp.var` / `get` / `set` of register type
  (in the entry block, as in a program), `seaimp.call`. Loops are
  admitted: elaboration inlines before unrolling, so the unroller sees
  them as program loops.
- `seaimp.return %v...`: the terminator of every exit block, with the
  result types. Several blocks may return.
- `seaimp.call @p(args)`: from a program block or a procedure block only
  (not a box body, an `inv` / `post` region, a `sea.loop` body or a
  macro). It has effects (nondet, may block, may fail): never merged,
  moved or dropped. `verifySymbolUses`: the callee is a `seaimp.proc`,
  the types match.
- Sites: a procedure's nondet and variable sites are unique within the
  procedure (its own namespace, checked by its verifier as a program's
  are).

Refused in the first version (each its own verifier error): memory
arguments, memory variables, allocations, loads and stores, `sea.halt`,
`sea.loop` with summaries, `sea.func_addr` of a procedure.

## 3. Elaboration: inlining

`sea-inline-procs` (module pass, seaimp level): every `seaimp.call` in a
program becomes a copy of the callee's body, until none is left.

- The call's block is split at the call. The copy's entry takes the
  arguments; each `seaimp.return` becomes a branch to the continuation
  block, whose block arguments are the results.
- Locations: `callsite(<callee op> at <call>)`, as `sea-inline-calls`
  does for macros, so reports print `assert-at: <callee position>
  inlined-at=<call>` with no new reporting code.
- Variables: a callee's `seaimp.var` moves to the program's entry block
  (the seaimp verifier wants it there), one variable per copy. Its
  initial value must be fresh per call, not per program: a copy inside a
  loop otherwise sees the previous iteration's value where the procedure
  reads an unset variable. So the copy's entry block sets each moved
  variable to a fresh `sea.nondet` with the variable's name. This is the
  one rule here that is not a plain clone.
- Sites: each copied nondet and variable gets a fresh program site; the
  callee's site is kept in the location (`callsite`) and in an attribute
  naming the procedure and its site, so a counterexample value can be
  traced to the procedure.
- Order in sea-vc (`--lower`) and in `sea-opt --sea-vc-lower`: first, before
  `sea-lcssa` / `sea-unroll` / `sea-lower-seaimp`, where `sea-unroll`
  already works at the seaimp level. Mem2Reg then builds the joins of the
  inlined variables and results on the loop-free program.
- Postcondition: no `seaimp.call` left (or only cut calls, section 5).
  Leftover procedures are dropped from the module after inlining.

## 4. sea-run

seaimp is executable through its elaboration: sea-run elaborates a module
with seaimp ops (the passes sea-vc runs first) and runs the result,
instead of refusing it (`run.seaimp` today). The run reports the
elaborated program: nondet names are its sites, positions follow the
`callsite` locations. No interpreter change: the interpreter never sees a
procedure. Without recursion (stages 1-2) the elaborated program behaves
as the procedures would, with no bound involved.

## 5. Recursion: bounded inlining (planned, not implemented)

This section is a plan, kept so that stages 1-2 do not block it. It is
implemented only when a use needs recursion; until then the verifier
refuses a cycle of calls (stage 2).

With recursion, inlining stops at a bound: `--inline-bound=k` (sea-vc and
sea-run; a default to be set by use, visible in the output).

- Rule: the same as for loops. Take a weak topological order of the call
  graph (procedures as nodes, one edge per call site). Its components are
  the recursive cycles, nested, each with a head, as a CFG's loops are.
  Inlining follows the order and counts unfoldings per head, exactly as
  `sea-unroll` counts iterations per loop head (`Wto::edge` rule): a call
  into a head at its k-th unfolding becomes a cut; a nested component's
  count starts again in each unfolding of the enclosing one, as an inner
  loop's does in each outer iteration.
- Why the WTO and not a plain count of frames on the call string: the
  order is deterministic, so the unfolding at bound k is a prefix of the
  one at k + 1 (the cuts of k are the places where k + 1 goes on), and the
  copies are named by the same contexts at every bound. The bounds also
  mean the same thing for loops and recursion: per head (`at=@f=k`, as
  `at=<head>=k` for loops), and nested components reset like nested
  loops. A plain frame count is monotone too, but it does not reset per
  enclosing unfolding, so its bound means something else than a loop
  bound.
- Contexts: an inlined copy's sites take the context of its unfolding,
  as an unrolled block's do (`ctx [...]`, `nd.<site>.<ctx>`), not fresh
  site ids; section 3's fresh sites apply to stages 1-2, where a site is
  copied once per call site and needs no context. [OPEN] the context of a
  copy that is inside a loop of its caller and in a recursive unfolding
  (both nestings in one context list).
- The existing `Wto` (include/sea/Analysis/Wto.h) is over the blocks of
  a region. The call-graph order needs the same algorithm (Bourdoncle)
  over another graph: make the implementation generic over the node type,
  or build the call graph as a region of blocks (one per procedure) and
  reuse it as is. Stage 3 work.
- The cut reuses the unroll cut: `sea.unreachable {sea.unroll_cut}` in
  place of the call, with its location. So `unroll-bound-reached:`,
  `--unroll-check-cuts` (the cut query: is a cut reachable) and the loops
  file's bound reporting apply as they are.
- sea-run: a run that reaches a cut stops with its own status (today an
  unreachable ends as `assume-blocked`, which would read as a blocked
  path). A golden run must not mistake the bound for program behaviour.

## 6. Stages

1. Leaf procedures: the ops and their verifier (no `seaimp.call` in a
   procedure body yet), `sea-inline-procs`, sea-run elaborating seaimp.
   Tests: roundtrip / invalid, inlining (several returns, a call in a
   loop: a fresh variable value per iteration, callsite locations), VC
   proof and sat with `assert-at` in the procedure, sea-run on a
   procedure call. Oracle: sea-run on the elaborated module vs a
   hand-inlined program over sampled inputs.
2. Calls between procedures without recursion: `seaimp.call` admitted in
   bodies; the verifier refuses a cycle (`proc.recursive`, the walk
   `sea.call` uses for macros); inlining to the end.
3. Recursion, only with a use: the cycle refusal lifted, `--inline-bound`, the cut, the
   sea-run status.

## 7. Read-only memory (later, stage 2b)

A memory argument the procedure only reads. In seaimp a memory is a
region, so the call names the region: `seaimp.call @p(%args) reads(%r)`,
and the body reads it with `seaimp.load` / `is_modified`. Elaboration
inlines the reads as region reads of `%r` at the call: under every VC
encoding they are ordinary program reads. A read that can fail is no
problem here (a procedure may fail). Pointer arguments become useful
with it. Small, but deferred until a use: only data memories at first
(a shadow memory's role is computed per program).

## 8. Open decisions

- D1. The sea-run status of a cut: a new `bound-reached`
  (recommended; also for an unrolled program run in sea-run, which ends
  as `assume-blocked` today) or keep `assume-blocked` with a field.
- D2. A default for `--inline-bound`: none until a use (an error when a
  recursive call is met without the option), or a small k with the
  bound reported.
- D3. Read-only memory: stage 2b as in section 7, or not until a use.
