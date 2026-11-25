# Loops and functions by bounded unrolling (proposal)

Status: proposal, not implemented. Nothing in this note is built yet; the
open questions at the end are decisions to take before code.

sea-vc reads programs in BMC form: loop-free, no calls
([SeaImp.md](SeaImp.md), the BMC form check in `include/sea/VC/VCGen.h`).
This note proposes loops and functions in the input, removed by bounded
unrolling and bounded inlining before the VC lowering. The structure that
drives both is a weak topological order (WTO, Bourdoncle 1993): it fixes
which blocks form a loop and where it is cut, independently of the bound,
so unrolled copies get deterministic names. Those names extend to the
nondet sites the copies contain, and therefore to the counterexample.

## Goals

- Loops as plain control flow: back edges in the CFG of a `sea.program`,
  with `break`, `continue` and early exit as ordinary branches. No
  structured loop op is required.
- Functions with calls; non-recursive calls are inlined, recursion is
  inlined to a bound.
- Deterministic: the same program and bound give the same unrolled program,
  op for op, and the same names.
- Bound-stable names: the copy of a block or site in iteration i has the
  same name for every bound k > i. Runs at different bounds can be
  compared, and a model of bound k is a partial model of bound k + 1.
- Counterexamples name the source: a value is reported as the source site
  plus its context (call string, iteration indices), not as a copy number.
- The bound is visible: what happens at the bound is a named mode, with
  counters, never a silent cut.

Not goals: loop invariants or summaries (those are other tools' work),
loops in the VC itself, unbounded verification.

## The weak topological order

A WTO of a CFG is a hierarchical order of its blocks: a sequence of
elements, each a block or a component `(h e1 ... en)` with a head `h` and
a WTO of the component's other blocks. Every cycle of the CFG lies inside
a component and passes through its head; an edge `u -> v` with `v` not
after `u` in the order targets the head of a component containing `u`.
Bourdoncle's recursive algorithm computes one from a depth-first search in
time linear in the CFG (with a Tarjan-style stack).

The WTO depends on the order of the search. This note fixes it:

- the search starts at the entry block of the region;
- the successors of a block are visited in the order of the terminator's
  successor operands (`sea.cond_br %c, ^t, ^f`: `^t` first);
- blocks are otherwise taken in region order.

MLIR keeps block order and successor order in the IR text, so the WTO is a
function of the program text. The algorithm also handles irreducible
CFGs: a component may be entered at a block other than its head. Natural
loops (`CFGLoopInfo`) need the header to dominate the body, so they would
refuse those programs; the WTO does not.

Each component gets a stable id: its head block's id (`sea.block_ids` if
present, else its position in region order), so a context names loops by
their heads.

## Unrolling by the WTO

`sea-unroll{bound=k}` (a pass on `sea.program`) replaces each outermost
component by k copies, recursively for nested ones, in WTO order:

- Copy i of a component contains copies of all its blocks, with the
  iteration index i appended to the context of every op cloned
  (`IRMapping`; block arguments are cloned with their blocks, so no phi
  construction is needed at the sea level, and in seaimp Mem2Reg builds
  the arguments later).
- An edge inside the component to its head (the back edge) goes in copy i
  to the head of copy i + 1.
- An edge leaving the component goes to the single target outside; exits
  from different iterations join there.
- An edge entering the component (the entry edge to the head, or, in an
  irreducible CFG, an edge to another block of the component) enters
  copy 0.
- In copy k - 1 the back edge goes to the cut (below).

A nested component is unrolled inside each copy of its parent, with its
own index appended: a block in a loop nest of depth d has a context of d
indices.

### The cut

The back edge of the last copy reaches a block that ends the paths that
would iterate again. Two modes, `--unroll-cut`:

- `assume`: `sea.assume false` (the paths that need more iterations are
  dropped). Sound for finding bugs within the bound, not for proving
  safety.
- `assert` (the unwinding assertion): `sea.assert false` (a path that
  needs more iterations is a failure). A proof with this mode holds for all
  iteration counts.

Neither is a default chosen silently: sea-vc prints the mode, the bound and
the number of cuts (`unroll: bound=k cut=assert cuts=n`), and an unsafe
answer in assert mode that ends at a cut is reported as
`unroll-bound-reached`, distinct from an assertion failure of the program.

Hypothesis (to check against the BMC form): the cut adds a second
assertion when the program already has one. The BMC form allows one
assert; the cut would be merged by `sea-merge-asserts` as other asserts
are, with its own reason recorded for the counterexample.

## Functions

Proposed ops (dialect: open question 1): `func` with a CFG region and
block arguments as parameters, `call`, `return`. A parameter may be a
`!seaimp.var<T>` handle: after inlining it is the caller's variable, so a
memory region passed by reference costs nothing.

Calls are removed by inlining, driven by the call graph:

- The call graph's WTO gives the recursive components and their heads,
  with the same determinism rules (search from the program's entry
  function; callees in call order).
- A call outside any recursive component is inlined once per call site.
- A call inside a recursive component is inlined to depth k (the
  recursion bound, `--inline-bound`); a call at depth k is replaced by the
  cut, in the same modes as loops.

MLIR's inliner (`InlinerInterface`, `DialectInlinerInterface` with
`isLegalToInline` on the sea and seaimp ops) does the work of one inlining
step: it clones the callee, maps the arguments, and splits the caller's
block for a callee with several blocks and returns. The driver (which call
next, to what depth) is ours; MLIR's own inliner pass leaves recursive
calls alone.

Each inlined op gets the call site id appended to its context (the call
string). Order: inline first, then unroll the loops of the result; a loop
in a function inlined twice is unrolled once per inlined copy.

## Names: context vectors

Every op cloned by inlining or unrolling carries a context: the call string
followed by the iteration indices of its enclosing components, outermost
first, for example `[f:2][1,0]` (inlined at call site 2 of `f`, outer
iteration 1, inner iteration 0).

- A copied block's name is its source name plus the context.
- A copied nondet op keeps its source site and gets the context:
  `sea.nondet "nd_int" [7] ctx [2; 1, 0]` (syntax open). Its VC name is
  built from both (`Names.h`, today `nd.<site>`).
- The same applies to every op with a site: `sea.mem.nondet`,
  `sea.struct.nondet`, `sea.memhavoc`, allocations (`sea.alloca`,
  `sea.malloc`: each copy allocates a distinct object, as in BMC form now).

Uniqueness becomes: the pair (site, context) is unique in a program.
Renumbering sites densely (copy n gets a fresh integer) is rejected: the
numbers would shift with the bound and break bound-stable names.

### Replay

A counterexample is a model of the unrolled program, replayed by the
interpreter on the unrolled program, as now. Replaying it on the original
program with loops is possible as well: the interpreter can compute the
context at run time (it knows the WTO; each entry to a component's head
increments that component's index, each exit resets it; each call pushes
its site). The nondet lookup then uses (site, context). This makes
`--replay-original` work across the unrolling.

That changes the interpreter's semantics of a nondet in a loop. Today a
site has one value per run: a loop that reads a site again reads the same
value ([fuzzing.md](../reference/fuzzing.md), "a site has one value per
trial"). With contexts, each iteration reads its own value, as a C program
calling a nondet function in a loop does. This is open question 3.

## Where it runs

In the VC lowering, first: inline, unroll, then the existing passes
(`sea-lower-seaimp` and the rest). Both passes also run on sea programs
without seaimp ops; the interpreter already runs sea programs with loops.
The BMC form check after the lowering verifies the result: loop-free and
call-free.

## What MLIR provides, what we write

- Provided: block and region cloning with value maps (`IRMapping`,
  `Region::cloneInto`), the inliner step and its interfaces, Mem2Reg, the
  LLVM graph traits over MLIR blocks (`llvm::scc_iterator` works on a
  region's CFG).
- Ours: the WTO (Bourdoncle's algorithm, a few hundred lines; Crab and
  IKOS have implementations to compare against), the unroll pass, the
  inlining driver over the call-graph WTO, the context attribute and its
  names, and the interpreter's context tracking.

## Tests

- WTO: the order and the heads of reducible, irreducible and nested CFGs;
  the same WTO after a print/parse round trip.
- Unrolling: block counts per bound; names of copy i equal for k and
  k + 1; exits from several iterations joining; an irreducible entry.
- Cut modes: a loop that needs k + 1 iterations is safe under `assume`,
  `unroll-bound-reached` under `assert`.
- Replay: a counterexample of the unrolled program replays on the
  original with matching values (open question 3).
- Functions: inlining of non-recursive calls; recursion to depth k;
  variable handles passed by reference; a loop inside a recursive
  function.

## Open questions

1. Where functions live: in seaimp only (they mean their inlining, as
   seaimp ops mean their lowering, and sea-run refuses them), or in sea
   (the interpreter runs calls; replay on the original works for
   functions too).
2. The context's representation: an attribute next to the site (an array
   of integers, the call string as symbol references), or a structured
   site attribute that replaces the integer.
3. Nondet in a loop: one value per (site, context) in the interpreter, as
   the unrolled VC has, or keep one value per site and refuse replay on
   the original program. The first changes `sea-run --input` files (keys
   with contexts) and the fuzzer's notion of a site.
4. One bound for all loops, or per loop (by head id), and whether the
   recursion bound is separate from the loop bound.
5. Whether the cut counts as the program's assert (merged by
   `sea-merge-asserts`) or as a separate check, given the BMC form's single
   assert.
