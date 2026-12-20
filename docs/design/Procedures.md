# Procedures in seaimp

Status: stages 0 and 1 implemented. Stage 0: sea-run runs
seaimp through its elaboration (`tools/sea-run/sea-run.cpp`; tests
`test/VC/seaimp.mlir`, `test/VC/seaimp-mem.mlir`). Stage 1: the ops and
their verifiers (`include/sea/Dialect/SeaImp/SeaImpOps.td`,
`lib/Dialect/SeaImp/SeaImpOps.cpp`; kinds `proc.*`), `sea-inline-procs`
(`lib/Transforms/InlineProcs.cpp`, `sea::inlineProcs`, called by sea-vc
and sea-run right after parsing and `--link`), `sea::lowerSeaImp` on a
procedure, `lower.proc-call`; tests `test/Dialect/SeaImp/proc-*.mlir`,
`test/Transforms/inline-procs*.mlir`, `test/VC/seaimp-procs.mlir`, oracle
`test/Transforms/inline-procs-random.test` (`unittests/InlineProcs`).
Stages 2 and 3: not started. Implementation notes: `sea-lower-seaimp` as
a pass stays anchored on `sea.program` (its command-line form nests under
the module); the lowering it runs is `sea::lowerSeaImp`, which takes a
`sea.program` or a `seaimp.proc`, and which sea-inline-procs calls on
each procedure. A standalone `sea-lower-seaimp` on a program with a
`seaimp.call` is `lower.proc-call` too.

See also [SeaImp.md](SeaImp.md) and [PureFunctions.md](PureFunctions.md) (macros). Decided: the ops are seaimp ops (`seaimp.proc`,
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
  `FunctionOpInterface`), next to `sea.program` and `sea.func`; the entry
  block's arguments are the parameters. Arguments and results: integers,
  floats and pointers (structs and memory: not until a use); zero or more
  results.
- Body: a CFG region of `sea.br` / `sea.cond_br` blocks, as a program's,
  CFG loops included (elaboration inlines before unrolling, so the
  unroller sees them as program loops). Admitted: the pure sea ops,
  `sea.nondet` / `sea.ptr.nondet`, `sea.assume`, `sea.assert`, strong
  prints, `sea.call` of macros and `sea.uf` functions, `sea.box.all`,
  `seaimp.var` / `get` / `set` of register type (in the entry block, as
  in a program), and in stage 2 `seaimp.call`. A path that blocks is
  `sea.assume` of 0 followed by a `seaimp.return` (`sea.unreachable` and
  `sea.halt` belong to programs).
- `seaimp.return %v...`: the terminator of every exit block, with the
  result types. Several blocks may return; none may (a procedure that
  always blocks), and then the call's continuation has no predecessor.
- `seaimp.call @p(args)`: from a program block or a procedure block only
  (not a box body, an `inv` / `post` region, a `sea.loop` body or a
  macro). It has effects (nondet, may block, may fail): never merged,
  moved or dropped. `verifySymbolUses`: the callee is a `seaimp.proc`,
  the types match.
- Sites: a procedure's site ops are unique within the procedure (its own
  namespace, checked by its verifier as a program's are).

Refused in the first version, each a verifier error of its own: memory
arguments, memory variables, allocations, loads and stores; `sea.halt`,
`sea.unreachable`, `sea.cover`; `sea.apply` (already refused outside a
program block or a lemma body, `lemma.apply-place`); `sea.loop` (the
structured loop, with or without summaries: no interaction with
sea-inline-loops, sea-summarize-loops or loop names); weak prints (their
`nd.<site>` names are strings that no pass renumbers); `sea.block_ids` /
`sea.loop_name` in a procedure body, and in a program that has a
`seaimp.call` (`proc.block-ids`: the split at a call moves a
terminator's ids to the continuation, and two copies of a procedure
would repeat its ids; sea-unroll stamps fresh ids on the inlined program
instead); a site with a context in a procedure body (`proc.site-context`:
contexts come from unrolling, which runs after inlining); `seaimp.proc` in a `--link` side file (side files stay
`sea.func` only, `link.side-op`). `sea.func_addr @p` of a procedure is
refused by sea-inline-procs (the sea dialect cannot name a seaimp op).

Top-level lists: the input check of sea-run / sea-vc
(`sea::checkTopLevelOps`, `input.top-level-op`) and sea-split-lemmas'
list admit `seaimp.proc`.

## 3. Elaboration: inlining

`sea-inline-procs` (module pass, seaimp level): every `seaimp.call` in a
program becomes a copy of the callee's body, until none is left.

- Callee first: each procedure is lowered on its own by
  `sea-lower-seaimp` before it is copied (the pass and `seaimp.var`'s
  verifier admit a `seaimp.proc` as well as a `sea.program`). Its
  variables become SSA values, and a read of an unset variable becomes
  the variable's initial value by type (SeaImp.md: `sea.nondet` /
  `sea.struct.nondet` with its site, `sea.ptr.null`), made at the
  procedure's entry and only if some read needs it. A copy therefore
  carries no variables: each call makes its own initial values, a call
  in a loop gets one per iteration (unrolling gives them contexts), and
  no new rule is needed. This is what sea-vc already does for the looped
  original kept for replay.
- The call's block is split at the call. The copy's entry block is
  merged in with its arguments mapped to the call's operands (no block
  arguments); each `seaimp.return` becomes a `sea.br` to the continuation
  block, whose block arguments are the results. Copied blocks go right
  after the call's block, in the callee's order, then the continuation.
- Locations: `callsite(<callee op> at <call>)`, as `sea-inline-calls`
  does for macros, so reports print `assert-at: <callee position>
  inlined-at=<call>` with no new reporting code.
- Sites: every copied site op (`NondetSiteOpInterface`: `sea.nondet`,
  `sea.ptr.nondet`, `sea.struct.nondet`) gets a fresh program site,
  numbered after the program's largest site as sea-lower-lemmas numbers
  its selectors: calls in block order, a copy's ops in the callee's
  order, nested calls (stage 2) depth first. The numbering is a function
  of the module, so sea-vc and sea-run number alike, and a sea-vc
  counterexample's `nondet: site=` values feed sea-run. Adding or
  removing a call renumbers the later copies (`sea-run --fuzz-sites`
  lists the sites). The callsite location already names the procedure's
  position; no extra attribute.
- Order: sea-vc and sea-run run sea-inline-procs right after parsing and
  `--link`, before sea-instantiate-axioms, sea-lower-lemmas,
  sea-inline-calls and any copy kept for replay (`--replay-original`
  must run an inlined program). Both call one shared function. A macro
  call or a `sea.uf` application inside a procedure is then an ordinary
  program call for those steps. `sea-opt --sea-vc-lower` does not
  inline: it refuses a leftover `seaimp.call` (`lower.proc-call`), as it
  refuses `sea.call` (`lower.call-op`), so a missed call is a named
  error, not a `sea-lower-seaimp.postcondition`.
- Postcondition: no `seaimp.call` left. The procedures are then dropped
  from the module (unlike macros, which stay): a module with a
  `seaimp.proc` would still count as seaimp input (`vc.seaimp`).

## 4. sea-run (stage 0)

A decision of its own, needed before procedures and useful without
them: seaimp is executable through its elaboration. sea-run runs
`sea-inline-procs` (from stage 1) and `sea-lower-seaimp` on a module with
seaimp ops and runs the result, instead of refusing it (`run.seaimp`
today). Only these two: sea-run runs loops itself, with the contexts
sea-unroll would give, so no lcssa / unroll. The run reports the
elaborated program: nondet names are its sites, positions follow the
`callsite` locations. The interpreter never sees a procedure. Without
recursion the elaborated program behaves as the procedures would, with no
bound involved.

What pins the refusal today and changes: test/VC/seaimp.mlir
(`run.seaimp`), the sea-run agent guide (tools/sea-run/AgentGuideText.h,
budget test test/Tools/sea-run-agent-guide.test), docs/agents/sea-run/run.md,
docs/design/SeaImp.md ("No runtime semantics"), the seaimp paragraph of
CLAUDE.md, docs/design/Unroll.md ("Functions").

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

0. sea-run elaborates seaimp (section 4), a commit of its own: the
   agreement with sea-vc's replay (sea-run on sea-vc's counterexample
   fails at the same assert) is tested on `test/VC/seaimp.mlir` and
   `test/VC/seaimp-mem.mlir`; the other seaimp tests run through sea-vc
   only.
1. Leaf procedures: the ops and their verifier (no `seaimp.call` in a
   procedure body), the refusals of section 2, sea-lower-seaimp on a
   procedure, `sea-inline-procs`, the order of section 3, the top-level
   lists. Tests: roundtrip / invalid (each refusal), inlining (several
   returns, no return, a call in a loop and in a loop head, a callee with
   a loop, site numbering, callsite locations), VC proof and sat with
   `assert-at` in the procedure and `--replay-original`, sea-run on a
   procedure call with inputs taken from a sea-vc counterexample. Oracle:
   sea-run on the elaborated module vs a hand-inlined program over
   sampled inputs.
2. Calls between procedures without recursion: `seaimp.call` admitted in
   bodies; the verifier refuses a cycle (`proc.recursive`, the walk
   `sea.call` uses for macros); inlining to the end, nested calls depth
   first.
3. Recursion, only with a use: section 5.

## 7. Read-only memory (later, stage 2b)

A memory argument the procedure only reads. In seaimp a memory is a
region, so the call names the region: `seaimp.call @p(%args) reads(%r)`,
and the body reads it with `seaimp.load` / `is_modified`. Elaboration
inlines the reads as region reads of `%r` at the call: under every VC
encoding they are ordinary program reads. A read that can fail is no
problem here (a procedure may fail). Pointer arguments become useful
with it. An earlier sketch (Unroll.md) passed a `!seaimp.var<T>` handle
as a parameter, so that after inlining the callee uses the caller's
variable; for a region that is the same as naming it on the call, and
either form fits. Small, but deferred until a use: only data memories at first
(a shadow memory's role is computed per program).

## 8. Open decisions

- D1. The sea-run status of a cut: a new `bound-reached`
  (recommended; also for an unrolled program run in sea-run, which ends
  as `assume-blocked` today) or keep `assume-blocked` with a field.
- D2. A default for `--inline-bound`: none until a use (an error when a
  recursive call is met without the option), or a small k with the
  bound reported.
- D3. Read-only memory: stage 2b as in section 7, or not until a use.
