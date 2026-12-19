# Loops that write memory: footprint, effect and pair (proposal)

Status: proposal. Implemented: stage 2 of the plan (section 9), the
analysis `sea::loopWrites` of section 3; stage 3, the instances of
input-memory preconditions (`sea-instantiate-assumes`, section 5.6);
stage 4, the rules footprint and distinct (sections 4.1 and 4.3); stage
5, the effect of one loop (section 4.2); stage 6, the pair of one
loop, and stage 7, the pair of two loops (section 4.3); stage 8, the
effect over two loops (section 4.2); stage 9, the rules on shadow
written memories (section 4.5). The rest is not implemented. Section
1.2 lists the uses that set the scope and the order of the plan. Sections 2 to 4 state
the rules and their theorems; section 5 adds universal assumptions at
representatives; section 7 relates the rules to the PCMC proof rule;
section 9 is the staged plan and section 10 the open decisions.

A loop summary ([PureLoops.md](PureLoops.md), "Formal semantics and
summaries") proves facts about a loop's integer state. A loop that writes
memory gets nothing from it: the summarized iteration starts from a fresh
memory, and the code after the loop continues with whatever memory that
iteration computes, which is an arbitrary memory. A claim after the loop
about the cells the loop wrote ("every byte of `a[0, n)` is 7", "no
cell was written twice") has no proof today except unrolling.

This note proposes three transformations for loops that write memory. Each
is a deterministic rewrite of a `sea.loop` into obligations, with a
theorem that says what a proof of the obligations proves about the loop:

- `footprint`: what one iteration writes. Each write of the body is
  checked against a declared range of cells. The obligations are asserts
  in the loop body, so they are claims about the original loop.
- `effect`: the whole loop as one `sea.box.set`. With a footprint that
  tiles a range of cells and a value per cell, the memory after the loop is
  the memory before it with that range set. The code after the loop runs
  on that memory.
- `pair`: two arbitrary iterations of a loop, or one iteration of each of
  two loops, write disjoint cells. This is interference freedom by pairs.

They follow the two-stage interface of [PureLoops.md](PureLoops.md),
"Summaries in two stages": the transformation writes obligation programs
and a manifest, `sea-vc` answers one question about one program, and the
client combines the verdicts by the theorems stated here.

The rules are an instance of the PCMC proof rule (parameterized
compositional model checking) as Wesley et al. apply it to smart contracts:
a few representatives (the arbitrary iteration, the pair of iterations,
the cells they touch) and an interference invariant for everything else
(section 7). Section 5 adds universal assumptions over memory cells (a
`sea.box.all` in assume position), instantiated at the cells the program
reads: inside the rules, and for preconditions on input memories at the
top level of a program (section 5.5).

The theorems are stated against the shallow semantics of
[sea-bed](https://github.com/seahorn/sea-bed) (`SeaBed.Shallow.Loop`,
`SeaBed.Shallow.Memory`, `SeaBed.Shallow.BoxSet`, `SeaBed.Shallow.Box`), in
its names, so that each can be written as a Lean statement. Section 8 lists
what sea-bed lacks for them.

## 1. In plain terms, and the uses that drive the scope

### 1.1 One example per rule

One example per rule. All three use byte memories
`!m = !sea.mem<!sea.ptr<64>, i8>` and a top-level loop with head id 1
(`sea-stamp-block-ids`).

**footprint.** The loop

```mlir
// for (i = 0; i < n; ++i) a[i] = 7;    n <= 4096, a has 4096 bytes
sea.loop iter(%c0, %m0 : i64, !m) ins(%n, %a : i64, !sea.ptr<64>) exits [^done] {
^head(%i: i64, %m: !m, %n_: i64, %a_: !sea.ptr<64>):
  %lt = sea.icmp ult, %i, %n_ : i64
  sea.cond_br %lt, ^body, ^out
^body:
  %p = sea.ptr.add %a_, %i : !sea.ptr<64>, i64
  %v = sea.const 7 : i8
  %m1 = sea.store %m[%p], %v inplace : !m, i8
  %c1 = sea.const 1 : i64
  %i1 = sea.add %i, %c1 : i64
  sea.loop.next %i1, %m1 : i64, !m
^out:
  sea.loop.exit 0 (%i, %m : i64, !m)
}
```

writes in iteration i the byte `a + i` and nothing else. The user declares
the footprint as two integer functions of the state and the inputs,
`lo(i, n) = i` and `len(i, n) = 1`: the bytes `a + lo .. a + lo + len - 1`.
The transformation puts an assert after the store: the store's offset from
`a` (here `i`) and its length (1) lie inside `[lo, lo + len)`. If the
store wrote `a + i + 1`, that assert fails; summarized, it fails at the
arbitrary iteration; unrolled, it fails at iteration 0 of a real run.

**effect.** The same loop, with the footprint above, the value function
`value(e, n) = 7` (the byte at offset e) and the count `count(n, k) = k`
over the exit value k (the final i). Three more asserts go into the loop:
at `sea.loop.next`, every byte of the tile `[lo, lo + len)` holds
`value(e)` (a `sea.box.all` over the tile, in assert position); the next
tile starts where this one ends, `lo(i + 1) = lo(i) + len(i)`; at
`sea.loop.exit`, `count(n, k) = lo(i)`, and the exit passes the memory
the iteration started with (it writes nothing). If all hold, the memory
after the loop is

```mlir
%mo = sea.box.set %m0[%a0] (%t) = 0 to %cnt {      // %a0 = a + lo(0, n), %cnt = count - lo(0, n)
  %v = sea.const 7 : i8
  sea.yield %v : i8
} inplace : !m
```

and the program after the loop is checked on `%mo`: an assert
`a[j] == 7` for `j < n` holds, for any n, with no unrolling.

**pair.** A scatter through an index table:

```mlir
// for (i = 0; i < n; ++i) a[idx[i]] = 1;   idx: a read-only input memory of byte entries
```

Its footprint is not a range that can be declared from the state (the
offset is read from memory), and its effect is no `sea.box.set`. What can
be proved is that no byte is written twice. The pair program runs two
copies of one iteration: copy A from a fresh state `i_a`, copy B from a
fresh state `i_b`, both satisfying the invariant, with `rank(i_a) <
rank(i_b)` for a user function `rank` that grows along the iterations
(here `rank = i`). Copy A marks the bytes it writes in a ghost shadow
memory; copy B asserts, before each write, that the bytes it writes are
unmarked. If the pair program is safe, no two distinct iterations of a run
write a common byte; a failure is a pair of states the invariant allows,
which the client checks against real runs. Here a proof needs a fact about
the table, that `idx` has no repeated entry below `n`, a universal
statement over pairs of table entries. Section 5 shows how it is assumed
at the two entries the pair reads: a proof under those two instances is a
proof under the universal, but a failure may be spurious (a property of
two entries at once is outside the completeness theorem), so it is
labelled as such.

A fourth rule, `cells`, comes out of section 5: a per-cell invariant
assumed for every cell, as an interference invariant. Example: the loop
`a[2 * i] = 1` (stride 2 on a data memory, no `sea.box.set`) keeps
"every even byte below `2 * i` holds 1", which proves the claim after the
loop over all even bytes below `2 * n`.

### 1.2 Uses that drive the scope

The rules come from one application, whose verification jobs are written
as sea programs by a generator. Its loops that write memory have the
shapes below; the first stages of the plan (section 9) cover them end to
end, and everything else in this note comes after them. Common to all:
a top-level `sea.loop` with integer state (an i32 counter `i` and an i32
offset counter, `cell = step * i`, widened by `sext` in the offsets), one
exit at the head test `i < n`, a trip count `n` computed before the loop
from an argument (an exact value, an upper bound, or a clamp), a body of
one straight-line block, and writes that are `sea.memset`s of constant
length (512 bytes) and constant value 1 into a flag memory: a byte
pointer-indexed data memory, one `sea.alloca` of a few hundred KiB,
cleared by a `sea.memset` of 0 before the loop. No write reads memory;
values never depend on the index, on earlier writes or on the initial
memory. None of these loops needs a universal fact about memory; the
uses of universal assumptions (uses 6 to 8 below) are preconditions on
input memories, mostly outside loops.

1. **Tiled fill, one loop.** Iteration i writes 256 memsets of 512 bytes
   that together cover one contiguous tile of 128 KiB at offset `131072 *
   i`, in an order that is not ascending. Tiles of consecutive iterations
   are adjacent and ascending. Claims proved with the rules: every write
   is in bounds (the summary and `--check-inb`, which exist), no byte is
   written twice by two iterations (pair, same loop), the memsets of one
   iteration are disjoint (distinct), and after the loop an arbitrary
   byte below the expected end is nonzero, for every trip count the
   contract allows (effect). With a weaker contract on `n` the last claim is false, and
   the failure is replayed. Mutants that must fail: a write one tile too
   far (range), one memset duplicated onto another's offset (distinct; the
   tile is then not covered), a counter step that is short by one (the
   summary's step; with an invariant that follows the mutant, pair).
2. **Duplicated fill, two loops.** The same loop twice in sequence,
   modelling two workers that should split the work but both write
   everything; the second loop's initial memory is the first loop's exit
   memory, both read the same inputs. Claim: no byte is written by both
   loops (pair, two loops). Expected to fail; the failure is confirmed by
   the write-once claim over both loops, unrolled.
3. **Interleaved halves, two loops.** Two loops in sequence with the same
   trip count; iteration i of the first writes the 64 KiB half-tile at
   `131072 * i`, iteration i of the second the half-tile at `131072 * i +
   65536`. Per loop the tiles are strided (stride 128 KiB, length 64 KiB);
   their union is one contiguous range. Claims: each loop writes no byte
   twice (pair, same loop, the second loop with the first in the pair
   program's prefix), the loops write disjoint bytes (pair, two loops), and
   after both loops every byte below `131072 * n` is nonzero and the count
   of written bytes is as expected. The last claims need an effect over the
   two loops together: neither loop alone is a `sea.box.set`.
4. **Counter in a memory cell.** As use 1, but the offset counter is an
   i32 cell of a second object in the same memory, loaded at the top of
   the body and stored back at its end; tiles of 8 bytes made of four
   2-byte memsets. The offset is not a function of the integer state, so
   no footprint can be declared from the state, and the body writes two
   objects. Not covered by these rules; it needs the counter as SSA state
   (a generator change), loads in Inv (section 11), or a per-cell
   invariant of the counter's object (the cells rule, with a footprint over
   two objects).
5. **Flags in a shadow memory.** As use 1 with the flag memory a
   pointer-indexed shadow memory carried by the loop. The application
   wants to move its flag memories to shadow memories. The summary havocs
   such a state with an arbitrary shadow memory (`sea.mem.nondet ...
   shadow`, ShadowMemories.md, section 11), and the rules take a
   pointer-indexed shadow written memory (stage 9, section 4.5). The
   effect's `sea.box.set` with a symbolic count is one term under `--seam`
   and `--mem=lambda`; the array encoding refuses it
   (`vc.box-set-symbolic`).

The same application asks for `sea.box.all` as an assumption: facts about
every cell of an input memory, today refused (`box-all.use-assume`). Its
uses are preconditions stated before any loop or at the top of a job, on
memories nothing writes before the assumption:

6. **Initial memory as a function of the index.** A metadata memory
   whose cell `e` holds `f(e)` (a coordinate of element `e`, computed with
   `udiv` / `urem` from the element index for multi-axis arguments): `assume
   box.all (e) = (0) to (N) { load T[e] == f(e) }` on a root
   `sea.mem.nondet`. Memories: a keyed data memory of i64 cells
   (`!sea.mem<!sea.addr<64>, i64, keyed>`), or byte planes, one per byte of
   the value. One dimension over the flattened element index; per entry.
   Reads: loads at symbolic element indices (one per check), and range
   copies (`sea.memmove`) out of the memory. Today: the generator computes
   `f(e)` at each read and stores no tags, so that part of the model is
   outside the program (no review, no `sea-run` check), or one assume per
   cell (O(N): about 14 s at 16384 cells), or a `sea.box.set` on the root
   (exact, one term; available for byte data and shadow memories, not for
   keyed data memories, where it is expanded or refused).
7. **Range contract on an index table.** `0 <= idx[j] < rows` for every
   row j of an index argument. Memories: a keyed data memory of i32 cells
   (top-level jobs), or i32 entries of a byte data memory, stride 4, read
   by a loop body at `table[i]` (a summarized loop; four entries). One
   dimension; per entry. Reads: the index loads of the obligation (two
   arbitrary rows p, q, or the iteration's row i). Today: assumed by the
   generator at each load (an instance at each read, done by hand), or
   entry by entry before the loop.
8. **Distinct indices.** `idx[p] != idx[q]` for distinct rows p, q of one
   tile, or of the whole table. Keyed i32 cells, one dimension of rows, a
   two-index box; cross-cell. Reads: the two rows the obligation picks.
   Today: instantiated by the generator at that pair (sound, and the
   generator says so); a related contract over scalar slots (not a memory)
   is expanded pairwise, quadratic in the number of slots.

What the uses fix in the design:

- one written memory, one base pointer (`ins`), byte cells of the exact
  layout, footprint one contiguous range per iteration (Q5, Q12): enough;
- a user `rank` function (Q3): their side files declare one; the
  interleaved effect needs it to number iterations exactly (rank 0 at
  entry, +1 per iteration);
- `distinct` (one iteration writes no byte twice) is needed now, not as a
  later widening;
- the effect over interleaved tiles of several loops is needed now
  (section 4.2, "Several loops");
- the pair program's ghost needs no threading through a CFG: every update
  is in one block. General threading waits for a use (Q11);
- write lengths are constants, so the ghosts' memsets rest on no
  `assume.memset-bound` premise; the uses run under `--seam`, where
  whether a memset on a pointer-indexed shadow memory stays one term (Q16)
  has to be checked in stage 4, the first stage with a ghost;
- instances of a `sea.box.all` assumption are needed now, for
  preconditions on root input memories at the top level of a program
  (uses 6 to 8) and in a summarized loop's iteration program (use 7):
  section 5.5 widens the scope from "inside the rules" to these, and the
  stage comes first, independent of the loop stages (stage 3);
- instance domains must take one keyed cell per entry (i32, i64) and
  w-byte entries of a byte data memory with stride w, not only one-byte
  entries (Q17);
- a cross-cell precondition (use 8) is used, labelled incomplete, as the
  application already treats its own instantiation;
- the cells rule (a per-cell invariant of a written memory): no current
  use; it stays later (Q13);
- the disjointness form of the effect (Q6): no current use; values are
  constants.

Things a reader might expect but that no use needs first: strided
single-loop effects (a pitched block is the masked effect of section
4.2), multi-byte written cells, values that read
memory, writes at offsets read from tables, bodies with branches around
writes, writes in the exiting iteration, a universal assumption about a
memory that has been written.

## 2. What exists

- `sea.loop` ([PureLoops.md](PureLoops.md), section 1): state (`iter`),
  read-only inputs (`ins`), exits; `IsolatedFromAbove`; no object creation
  in the body; memories in Mem-SSA, linear, `loop.next` / `loop.exit` pass
  the last version.
- Summaries (`inv`, `post j`) and `sea-summarize-loops`: the summarized
  program asserts Inv at the initial state, runs one iteration from a fresh
  state at context `[*]` with `assume Inv`, asserts Inv at `loop.next` and
  Post_j at an exit; the body's asserts stay (Body safety). Refusals:
  `summarize.nested`, `.inner-loop`, `.state-type`, `.mem-pointer-pieces`,
  `.mem-tracked`, `.shadow-state`. A memory state is havocked whole
  (`sea.mem.nondet`; a shadow memory by `sea.mem.nondet ... shadow`).
- Two stages: `strip-markers=true manifest=<file>` gives a plain obligation
  program (fresh sites are ordinary sites) and a JSON manifest of the
  roles of its asserts (`init`, `step`, `exit`, `body`) and of the
  iteration's sites. `generate=inv|inv-post` writes summary regions that
  call body-less `sea.func` declarations `@<program>.loop.<head>.inv` /
  `.post.<j>` over the integer and float components, defined by a `--link`
  side file ([PureFunctions.md](PureFunctions.md), section 4).
- Summary regions and `sea.func` macros take integers and floats only: no
  loads, no pointers ([PureFunctions.md](PureFunctions.md), section 5).
- `sea.box.set` ([BoxSet.md](BoxSet.md)): cell `p + stride * t := f(t)` for
  `t < n`, f a pure integer body; data memories of the exact layout take
  stride 1 only; the SeaM term `mgen` keeps a symbolic count for data
  memories with a 64-bit index and for shadow memories (a pointer-indexed
  one after `sea-lower-shadow`, over pair keys);
  without `--seam` a symbolic count needs `--mem=lambda`. The interpreter
  writes at most 2^20 cells per set.
- `sea.box.all` ([BoxAll.md](BoxAll.md)): a conjunction over a box of 1 or
  2 i64 indices; in assert polarity it is lowered to the body at one nondet
  index (exact); in assume polarity it is refused, `box-all.use-assume`.
- Shadow memories ([ShadowMemories.md](ShadowMemories.md)): a total map
  from keys (object, offset) or addresses to cells; no access is out of
  bounds and none is a program access (no A-INB condition).
- A plain obligation program takes `sea-vc --check-inb`, `--reach`,
  `--split-asserts`, `--seam` like any program.

## 3. Setting and definitions

### The loop, in sea-bed's terms

`SeaBed.Shallow.Loop` gives a `sea.loop` as `body : X → S → Sea (LoopStep
S E)`, inputs `x : X`, initial state `s0 : S`, iteration `n` run under the
context `[.iter n]`, and `Sea.loop fuel body x s0` the loop cut after
`fuel` iterations. A summary is `Sea.summaryPost inv ... havoc hasPost post
exitHavoc body x s0`; `Sea.summaryPost_refines` proves that it refines the
loop (`Sea.Refines`), given `Sea.KeepsTable` of the body and
`Sea.HavocsFromPost` of the havocs.

The rules of this note look at one written memory. Write the state as
`s = (ŝ, m)`: the integer components `ŝ` and one memory component `m :
Mem` (`SeaBed.Shallow.Memory`, the exact byte memory of abstract pointers:
`byte : ObjId → BitVec 64 → BitVec 8`, `piece`, `modified`). In Lean:
projections `ints : S → Ŝ` and `mem : S → Mem`, and for an exit, `emem : E
→ Mem` (the exit's value of that memory) and `eints : E → Ê`. Other
memory components are loop state, part of `S` that no rule looks at
(below, "The claimed memory"). The declared
functions take `ints s` and the integer inputs; below they are written
`lo x s` for `lo (xints x) (ints s)`. In the implementation the "integer"
components of the state, the inputs and the exits that a declaration takes
are its scalars, integers and floats in order (`isDeclArgType`;
[FloatingPoint.md](FloatingPoint.md), "As implemented (passes)"): a float
is a bit-vector of its width to the rules, as an integer is.

A **cell** of `m` is a pair `(o, k) : ObjId × BitVec 64`. A `Ptr` is
`⟨obj, off⟩`; `Ptr.add p k = ⟨p.obj, p.off + k⟩` (modulo 2^64).

### Definitions the theorems use

    Tile (b : Ptr) (lo len : BitVec 64) : ObjId → BitVec 64 → Prop :=
      fun o k => o = b.obj ∧ (k - (b.off + lo)).toNat < len.toNat

    Frame (F : ObjId → BitVec 64 → Prop) (m m' : Mem) : Prop :=
      m'.modified = m.modified ∧
      ∀ o k, ¬ F o k → m'.byte o k = m.byte o k ∧ m'.piece o k = m.piece o k

    Head body x o t s0 : Nat → S → Prop     -- the run of the loop on oracle o, table t
      | 0, s0
      | n + 1, s'  if Head n s and (body x s).run' (o.shift [.iter n]) t = .ok (.next s', t)

`Frame F m m'` says that `m'` differs from `m` only on the cells of `F`
(the changed cells). `Head` is the state at the head of iteration n of a
run; `KeepsTable` keeps `t` fixed. sea-bed has the ingredients
(`loopFrom`, `run'_loopFrom_succ`) but not this relation (section 8).

**Write set.** Interference freedom is about the cells an iteration
*writes*, including a write of the value a cell already holds. The changed
cells of `Frame` miss those. `WS body x s v t : Set (ObjId × BitVec 64)` is
the set of cells written by the memory updates that the run of `body x s`
on view `v` and table `t` executes before it ends, whatever its outcome.
For a sea program it is defined by the updates of the memory's chain
(below); sea-bed has no write-recording semantics, so it is an addition
(section 8). `Frame F` holds when `WS ⊆ F`.

### The writes of a body (sea-mlir)

`sea::loopWrites(loop)`, an analysis shared by the rules:

- the **written memory**: the one memory state component whose chain the
  body updates. A memory state component that every `loop.next` and
  `loop.exit` passes unchanged (the head's block argument) is not written.
  More than one written component: refused (`summarize.write-memories`),
  unless the rule names the claimed memory (below, "The claimed
  memory"), whose chain is then the written one.
- every **update** of that chain in the body: `sea.store` (length: the
  stored type's byte size), `sea.memset` (its length), `sea.memmove` (its
  destination range), `sea.memhavoc` (its length), `sea.mem.fill` (its
  cell count), `sea.box.set` (stride 1, its count). Refused
  (`summarize.write-op`): a `tracked` update, `sea.mem.reset_modified`, a
  nested `sea.loop` (already `summarize.inner-loop`), any other op whose
  result is a version of the chain.
- the **base** and **offset** of each update's pointer: the pointer is a
  chain of `sea.ptr.add` and `sea.ptr.index` from one `ins` pointer `b`,
  and the offset is the sum of the chain's offsets, an i64 term of the body
  (a `sea.ptr.index` with its arithmetic made explicit as
  `sea-lower-ptr-index` does, no-wrap flags dropped). Every update of the
  loop must have the same base `b` (footprint and effect; pair takes any
  pointer). Otherwise refused (`summarize.write-base`): a pointer from a
  `sea.select`, a block argument, a load, or two different `ins` pointers.

The analysis reports what it finds (the written component and its memory
type, the updates, `writes.base` or none); the rule options of
`sea-summarize-loops` (section 4) emit the refusals, including
`summarize.write-memory-kind` (4.1) for a written memory that is not a
pointer-indexed exact byte data memory, and `summarize.write-base` from
`writes.base` alone.

Pointers into one object through two `ins` operands, or an address-indexed
memory, are left for a use (section 10).

Implemented (stage 2): `include/sea/Transforms/LoopWrites.h`,
`lib/Transforms/LoopWrites.cpp`. What the code fixes beyond the list
above:

- a component is written when its chain holds an update. Every memory
  that leaves the body or meets another path must be a version of a
  state component's chain: each memory operand of a `loop.next` (at
  position k, of k's chain), of a `loop.exit`, and each edge into a
  memory block argument of the body (a nested loop's exit edge never
  is). Otherwise a memory not of the chain (a `sea.mem.nondet` of the
  body, an `ins` memory, a memmove into a body-made memory) replaces a
  chain or leaves the loop with no update accounting for it: refused,
  `summarize.write-op`, also for a loop with no memory state. Two chains
  that meet at a block argument are refused, `summarize.write-memories`;
- one written version per exit: a `loop.exit` that passes two versions
  of the written chain (two updates of one version, both passed out) is
  refused, `summarize.write-op`, since the rules model an exit's memory
  as one value. The analysis records, for each `loop.exit`, the operand
  that passes the written chain (`LoopWrites::exits`). A memory block
  argument of a block without predecessors is refused too
  (`summarize.write-op`);
- the postcondition is checked by a walk that does not use the chains:
  the origin of every memory value of the body (the state component it
  descends from through operand 0 of ops that return one memory and
  through every edge into a block argument), to a fixpoint; every
  `loop.next`, `loop.exit` and block argument gets a value with an
  origin (`loop.next` at k: origin k), every update of the written
  component is listed, an update of another component exists only for
  a component a claim made loop state (`otherWritten`), and no nested
  loop takes a version as state (`loop-writes.postcondition`);
- the analysis checks the memory kind itself
  (`summarize.write-memory-kind`, section 4.1): every rule needs it, and
  the offsets are i64 terms only over `!sea.ptr<64>`, so a narrower
  pointer width is refused too;
- refusals in this order: `rule-memory` (a claimed index that is not a
  memory component), `write-memories`, `write-memory-kind`, `write-op`,
  `write-base`; the analysis returns the refusal (kind,
  message, op) and its caller reports it;
- an offset is `c + Σ s_k · v_k`: `c` and the strides from the chain's
  `sea.ptr.index` ops (`s_k = 1` for a `sea.ptr.add`), `v_k` integer
  values of the body, sign-extended to 64 bits when narrower. Nothing
  restricts what `v_k` is computed from (a load included): the rules'
  asserts are in the body, where any term is usable, and their theorems
  hold for offsets of any source (below, "Offsets of any source"). Each
  write records the sources of its offset terms and of its length
  (`offsetSources`, `lengthSources`);
- a length is a value of the body (`len`, a box.set's count) or a
  constant (a store's byte size, a fill's cell count);
- `write-base` applies to every caller for now; pair, which could take
  any pointer (section 4.3), keeps it in stage 6: every use has one base.

The test pass `sea-test-loop-writes` prints the result as `loop-writes.*`
lines (`test/Transforms/loop-writes.mlir`, `loop-writes-refuse.mlir`,
`loop-writes-escape.mlir`); a source other than the head's arguments and
constants as `offset-from=` / `length-from=`.

### Offsets of any source

The first stages refused, for distinct, effect and pair, a write whose
offset or length was not a function of the head's arguments
(`summarize.write-not-state`): a load, a nondet site of the body, a
join. The refusal guarded no premise, and it is lifted. The argument,
rule by rule:

- No obligation, declaration or output is built from what an offset is
  computed from. within uses the update's offset and length as values of
  the body at the update; distinct and pair mark and check through the
  update's own pointer and length; effect's value, tile and count
  asserts and its box.set use the declared functions of the integer
  state and inputs (`fp.lo`, `fp.len`, `effect.value`,
  `effect.count.<j>`), never an offset term.
- The theorems quantify over every state, view and memory of an
  iteration. Lemma E (`tile_effect`, proved in sea-bed) takes `lo len : S
  → BitVec 64` and premises `∀ v t s s' t', inv s → ...`; no offset term
  occurs in it, and `hwithin` is a `Frame` of the tile, whatever cells the
  body writes and however it computes them. `two_loop_effect_count`
  likewise, per loop. Theorem D (`distinct_of_ghost`, proved) is about an
  arbitrary list of (pointer, length) updates. Theorem F's `hwithin`
  quantifies over `v`, `t` and `s` with `inv`. Theorem P's `hpair` (and
  P2's `hpair2`) quantifies over the states `sa`, `sb` (their memories
  included) and the views `va`, `vb` independently, for the one input
  `x`, and the proof of P from it uses `Head`, `inv` and `rank`, not the
  offsets.
- The obligation programs discharge the premises in that form. The
  iteration program starts from a fresh state (memories included) under
  `inv` and gives every nondet site of the body a fresh value at `[*]`
  (`HavocsFromPost`); its `ins` operands are the program's own values
  before the loop, under the program's assumes. The pair program's A and
  B start from fresh states and memories, their sites are renumbered
  apart (independent views), and both read the same `ins` operands (one
  `x`). So an offset read from an `ins` memory, from a nondet of the
  body, or from a memory state component is covered as an offset of the
  state is.

What changes with the source is completeness, so the manifest's `writes`
records, per update, `offset_sources` and `length_sources`
(`LoopWrite::offsetSources`, `include/sea/Transforms/LoopWrites.h`): what
the values reach through operands, edges into block arguments of the
body and values used inside an op's regions, as a list of

| source | the value reaches | in the iteration and pair programs |
|---|---|---|
| `state` | a state component (a head argument before the inputs) | arbitrary under `inv` |
| `invariant` | an `ins` operand | the loop's own input |
| `nondet` | a nondet site of the body | fresh; the body's assumes on it hold in each copy |
| `unwritten-memory` | a read of a memory that is no state component (an `ins` memory, with `invariant`, or one made in the body) | an `ins` memory is the loop's own: facts about it come from the program before the loop, e.g. a `sea.box.all` assume instantiated by `sea-instantiate-assumes` (5.6); a memory made in the body is fresh in each copy (its site renumbered) |
| `state-memory` | a read of a memory state component the loop does not write | arbitrary (a fresh state) |
| `written-memory` | a read of a version of the written memory | arbitrary at the head (a fresh state) |

(`[]`: a constant, or a value reaching no source, e.g. a cycle in a
block the head does not reach). An offset read from a memory state
component, the written one or another, is unconstrained in the
obligation programs: an obligation may fail on a correct loop.
The pass applies the rules, keeps the verdicts (an unsat is still a
proof) and warns once per loop, `summarize.write-from-state-memory`,
naming how many writes read the written memory and how many an unwritten
one. A counter kept in a private cell is the usual cause;
`sea-promote-allocas` makes it an integer state component
([PromoteAllocas.md](PromoteAllocas.md)).

For a table read by both copies of the pair program, the instances of
`sea-instantiate-assumes` need the loads' pointers chained from the
table's object; the pair program passes the `ins` operands to A's and
B's head blocks as block arguments, which `canonicalize` folds (one
predecessor each), so the recipe is `--canonicalize
--sea-instantiate-assumes` on the obligation program; without it the
pair program's instances are `pointer-not-chained` (incomplete, the
assume stays unpinned). Tested end to end in
`test/VC/loop-rules-offset-source.test` (a table offset, a nondet order
of the halves of a tile, an offset read from the written memory; a
mutant per source caught at its assert).

### The claimed memory

A rule makes claims about one memory. A loop that writes two memory state
components (a tile's marks and a private scratch buffer, say) was refused,
`summarize.write-memories`. Now a rule names the memory it is about by its
state component index, `<rule>=<head>@<k>` (for two loops each head
carries its own: `pair=<h1>@<k1>+<h2>@<k2>`); `sea::loopWrites(loop,
roles, why, claimed)` takes it. Component `k` is the written memory of
every rule on that loop, written or not; every other memory component is
loop state, whatever the body does to it (any update; the summary
refusals, `mem-tracked`, `mem-pointer-pieces`, `shadow-state`, still apply
to it as to any havocked memory). There is no automatic choice: a loop
that writes two memories and names none is refused, and the message says
how to name one. One claimed memory per loop: every option item naming
the loop gives the same index or none (`summarize.rule-memory`
otherwise, as for an index that is not a memory state component).

What changes in the analysis: only the claimed chain's updates are
listed, classified and instrumented; the other chains are still computed
(every memory that leaves the body or reaches a block argument must be a
version of some state chain, two chains must not meet), and their
written components are recorded (`LoopWrites::otherWritten`, the
manifest's `other_written`). A nested `sea.loop` that carries another
chain is refused (`summarize.write-op`; the postcondition's origins do not
follow a nested loop, and the summary refuses inner loops anyway). The
postcondition admits an update of a component only when it is the
claimed one (and listed) or one of `otherWritten`. The refusal
`summarize.effect-other-memory`, which refused any second memory
component for effect, is removed, also for a loop that names no claim
and writes one memory while carrying another unwritten.

Why the rules stay sound with other memories as state, rule by rule:

- **footprint (Theorem F)** and **distinct (Theorem D)** are about the
  write set `WS` of the claimed memory's chain: the cells its updates
  write. An update of another memory produces a version of another
  value; Mem-SSA keeps the claimed memory's value unchanged by it (two
  memory values never alias: a store returns the next version of its own
  operand only). Theorem F's `hwithin` quantifies over every state `s`
  with `inv`, the other memories included; the iteration program starts
  from a fresh state for every component. `distinct_of_ghost` (proved)
  is about an arbitrary list of (pointer, length) updates, here the
  claimed chain's. The adequacy statement (every update of the claimed
  chain is listed) is the postcondition above.
- **effect, one loop (Lemma E, `tile_effect`, proved)** takes an
  arbitrary state type `S` with projections `mem : S → Mem` and `emem :
  E → Mem`; every premise (`hwithin`, `hvalue`, `htile`, `hclean`,
  `hexit`) speaks of `mem s`, `mem s'` and `emem e` only, and the
  conclusion is about `emem e`. The other components are part of `S` and
  `E`: nothing is assumed about them. The summary replaces only the
  claimed memory's exit value by the box.set; the other exit values are
  the summary's own (fresh under `Post_j`, or the iteration's values),
  and `Sea.summaryPost_refines` with `HavocsFromPost` covers them as for
  any memory state. `hclean` stays the program-wide
  `summarize.mem-pointer-pieces`. The shadow form (`tile_effect_shadow`)
  has the same shape.
- **effect over two loops (Theorem E-k, `two_loop_effect_count`,
  proved)** composes L2 from `init₂ (emem₁ e₁)`, with `init₂ : Mem → S₂`:
  L2's initial state is a function of L1's exit claimed memory alone. The
  code checked this for the integer state (`summarize.pair-operands`: L2's
  integer initial values are defined before L1, so `init₂` closes over
  them). With other memories in L2's state the same check is extended to
  every initial state component of L2 but the claimed one: an other
  memory of L2 taken from L1's exit is refused (`pair-operands`), one
  defined before L1 is a constant of `init₂`. Without that check the
  theorem would not apply: `init₂` would depend on L1's other exit
  values. (Lean's `init₂` could take `E₁` instead; not done, no use.)
- **pair, one loop (Theorem P, stated)**: `hpair` quantifies over both
  states `sa`, `sb` (every component) and both views; the pair program's
  copies A and B start from fresh states, one fresh value per state
  component, memories included, and mark and check the claimed chain's
  updates only (`WS` of the claimed memory). The rank and Inv are over
  integers. The proof of P from `hpair` uses `Head`, `inv` and `rank`,
  never a memory.
- **pair, two loops (Theorem P2, stated)**: as P; `s02` enters only
  through `inv2` (B starts from any state), so L2's other memories may
  come from L1. `summarize.pair-chain` is about the claimed memories: L2's
  claimed memory descends from L1's exit claimed memory, through updates
  of that chain between the loops.
- **instrument-only** marks the claimed updates in the write-once claim
  `W`; `W` is one more state component.

What other memories cost is completeness only, as for any state: they are
arbitrary in the obligation programs and at the summarized loop's exits,
so an offset read from one is unconstrained (`state-memory`, the warning
`summarize.write-from-state-memory`), and a claim after the loop about an
other memory fails as a `summary-cex` unless a rule makes it.

The manifest's `writes` records the claim: `memory` (the index),
`memory_by` (`option` for a claimed memory, `writes` for the one written
component of a loop that names none) and `other_written`.

Later, on a use: several claimed memories in one loop (one rule instance
per memory, per-memory function names); the theorems apply per
projection, independently.

## 4. The rules

All rules are options of `sea-summarize-loops` (section 6) and need the
two-stage form (`strip-markers=true manifest=<file>`). Each names the
loops it applies to by name: the head id, or the loop's `sea.loop_name`
(PureLoops.md, "Loop names", which also gives `side-prefix`, the prefix
of the declarations' names). The user functions are generated as
body-less `sea.func` declarations, like `generate=inv`, and defined in a
`--link` side file. Every declared function takes integers and returns one
integer (PureFunctions.md, D4).

### 4.1 footprint

Input: a top-level `sea.loop` with a summary (given, or generated by
`generate=`), accepted by the summary refusals and by `loopWrites`, with
base `b`.

Declarations, over (state integers..., input integers...):

    @<p>.loop.<h>.fp.lo  : (...) -> i64
    @<p>.loop.<h>.fp.len : (...) -> i64

The declared footprint of an iteration from state s is `F x s := Tile b
(lo x s) (len x s)`.

Output (in the loop body, before summarization): after each update `u_k`
of the written memory, with offset `o_k` and length `L_k` (i64 terms of the
body),

    assert  L_k == 0  or  ((o_k - lo) ule len  and  L_k ule len - (o_k - lo))   // name sea.loop.within

where `lo` and `len` are calls of the two functions on the head's
arguments. The test says that the cells `o_k + j`, `j < L_k`, lie in
`lo + j'`, `j' < len`, modulo 2^64; its exact form is derived with z3
over every width before it is coded (CLAUDE.md, "Derive semantics questions
with z3"). The assert is at the update, so it is executed exactly on the
paths that execute the update: no flag through the body's CFG.

The asserts are claims about the original loop. The program with them
(`P'`) is the program the rest of this note works on; `sea-vc --unroll` on
`P'` checks them on bounded runs (a confirmed sat is a real write outside
the footprint), and `sea-summarize-loops` on `P'` checks them for one
arbitrary iteration.

**Theorem F (footprint).** Pending in sea-bed (it needs a write set,
section 8). Premises: none beyond those of the check of
`P'`. Statement, semantic form (the hypothesis is what a safe obligation
program of `P'` establishes, by the summary theorem):

    hinit   : inv x s0
    hind    : Inductive inv body x
    hwithin : ∀ v t s, inv x s → WS body x s v t ⊆ F x s
    ⊢ ∀ o t n s, Head body x o t s0 n s →
              WS body x s (o.shift [.iter n]) t ⊆ F x s

(every head state satisfies `inv` by `hinit` and `hind`; `WS` is the
write set of the run whatever its outcome, so a run that fails after a
write still wrote it, and the assert after that write checked it). The
adequacy of the instrumentation is a separate statement about the pass: the
asserts of `P'` are valid iff `hwithin` holds for every view. It rests on
`loopWrites` finding every update of the chain, which the pass's
postcondition checks against `sea::isMemConsumer` (every consumer of a
version of the chain is a listed update, a branch, or the terminator).

Refused: the summary refusals; `summarize.write-*` above; a written memory
that is not a pointer-indexed data or shadow memory of the exact byte
layout (`summarize.write-memory-kind`; word layouts, keyed memories and
address-indexed memories wait for a use). On a shadow written memory
the within test compares keys (section 4.5).

Implemented, with distinct: `include/sea/Transforms/LoopRules.h`,
`lib/Transforms/LoopRules.cpp`, called by `sea-summarize-loops` before it
summarizes. What the code fixes beyond the text above:

- the calls of `fp.lo` and `fp.len` are made once, at the top of the head
  block, over the head's integer and float arguments (state, then inputs); the
  manifest lists the left-out components per function (`omitted`), as
  for `generate=`;
- the offset `o_k` is built from the analysis' terms (`sea.sext` to i64,
  `sea.mul` by the stride, `sea.add`), the length `L_k` is the update's
  length value or a constant; the asserts are named `sea.loop.within`
  around the update's location;
- a head id (or loop name) applies to the loop of that name in every
  program of the module; one that names no loop of the module is
  `summarize.rule-head`;
- a loop that writes no memory gets the declarations and no assert;
- the summary refusals, for a loop a rule names, are errors of their kind
  (a loop refused by `generate=` keeps its warning too);
- refusals are errors; the pass reports every refused loop and rule,
  writes the manifest (the loop `status: refused` with the first kind, the
  rule entries `refused` or, when another rule of the loop was refused,
  `skipped`), then fails;
- the rule entry carries `rests_on`: `[{program, check: check-inb}]`
  when the program accesses a data memory (on a data written memory
  always), `[]` otherwise (section 4.5). Footprint has no premise of its
  own (Theorem F is about the writes, not their bounds); the entry
  lists the A-INB its `--seam` run assumes;
- `instrument-only=true` writes `P'`: the rules' asserts and declarations,
  no summarization; the loop must still have a summary (given or from
  `generate=`), and the manifest lists the ruled loops as `instrumented`
  with their rule asserts; it needs `manifest=`, not `strip-markers`.

### 4.2 effect

Input: as for footprint, plus:

- every `loop.exit` passes, as the written memory's exit value, the head's
  block argument: the exiting iteration writes nothing. Checked on the IR
  (Mem-SSA linearity makes it exact: no update consumed that version on
  the path). The operand may be a block argument of a body block every
  incoming edge of which forwards that argument (recursively; the
  `^e(%x): loop.exit j(%x)` blocks of `sea-lift-loops`): it equals the
  head's argument whenever the exit runs (`LoopWriteExit::source`).
  The forwarded form is accepted only when no consumer of the head's
  argument or of a forwarding block argument, other than the forwarding
  edges and the exit, reaches the exit's block (the verifier's test,
  `sea::memConsumerReach`). Refused otherwise,
  `summarize.effect-exit-writes`. With an `inplace` update the body does
  not verify (the sea.loop verifier's in-place rule: `sea.memset %m ...
  inplace; cond_br %c, ^e(%m), ^e(%m)`); a plain update verifies and is
  refused here.
- other memory state components are loop state (section 3, "The
  claimed memory"); the effect replaces the written memory's exit value
  only.

Declarations: `fp.lo`, `fp.len` as above, and

    @<p>.loop.<h>.effect.value     : (e: i64, input integers...) -> i8
    @<p>.loop.<h>.effect.count.<j> : (input integers..., exit integers of j...) -> i64

`value e` is the byte at offset `e` from `b`; `count_j` is the end offset
of the written range when the loop leaves by exit j.

Obligations, inserted in `P'` (names in parentheses):

1. within, as in footprint (`sea.loop.within`);
2. at each `loop.next s'` with memory `m'`:
   `assert box.all (t) = (0) to (len) { load m'[ptr.add(b, lo + t)] == value(lo + t) }`
   (`sea.loop.value`): every byte of the tile holds its value when the
   iteration continues; a `sea.box.all` in assert polarity, lowered exactly
   by `sea-lower-box-all`;
3. at each `loop.next s'`:
   `assert lo(s') == lo(s) + len(s) and lo(s) + len(s) uge lo(s)`
   (`sea.loop.tile`): the next tile starts where this one ends, without
   unsigned wrap;
4. at each `loop.exit j (v)`: `assert count_j(x, v) == lo(s)`
   (`sea.loop.count`).

Output: the summarized program of `P'`, with one change at each exit j:
the written memory's exit value is

    sea.box.set %m0[ptr.add(%b, lo0)] (%t) = 0 to (count_j(x, v') - lo0) { value(lo0 + t) } inplace

where `%m0` is the loop's initial memory operand, `lo0 = lo(s0)` computed
before the loop, and `v'` the exit integers (fresh under Post_j when the
exit has one, else the iteration's). A memory exit value is never havocked
for an effect loop.

**Lemma E (the memory at the exit).** Proved in sea-bed, `tile_effect`
(module `SeaBed.Shallow.LoopWriteMask`, the masked form
`masked_tile_effect` with a mask that selects every offset), with
exactly these premises. Premises (sea-bed form):

    hinit   : inv x s0
    hind    : ∀ v t s s' t', inv x s → (body x s).run' v t = .ok (.next s', t') → inv x s'
    hclean  : ∀ v t s s' t', inv x s → (body x s).run' v t = .ok (.next s', t') →
              ∀ k : Nat, k < (len x s).toNat →
                (mem s').piece b.obj (b.off + lo x s + BitVec.ofNat 64 k) = none
    hwithin : ∀ v t s s' t', inv x s → (body x s).run' v t = .ok (.next s', t') →
              Frame (Tile b (lo x s) (len x s)) (mem s) (mem s')
    hvalue  : ∀ v t s s' t', inv x s → (body x s).run' v t = .ok (.next s', t') →
              ∀ k : Nat, k < (len x s).toNat →
                (mem s').byte b.obj (b.off + lo x s + BitVec.ofNat 64 k) = value x (lo x s + BitVec.ofNat 64 k)
    htile   : ∀ v t s s' t', inv x s → (body x s).run' v t = .ok (.next s', t') →
              lo x s' = lo x s + len x s ∧ (lo x s).toNat + (len x s).toNat < 2 ^ 64
    hexit   : ∀ v t s e t', inv x s → (body x s).run' v t = .ok (.exit e, t') →
              emem e = mem s ∧ count x e = lo x s
    ⊢ ∀ fuel o t e t', (Sea.loop fuel body x s0).run' o t = .ok (e, t') →
        emem e = Total.boxSet (mem s0) ((b.add (lo x s0))) (count x e - lo x s0) false
                   (fun k => value x (lo x s0 + k))

`Total.boxSet m p n false f` is `m.setRun p (boxSetCells n 0) f`
(`SeaBed.Shallow.BoxSet`): cell `p + i` holds `f i` as plain bits for `i <
n.toNat`, every other cell, its piece and the marks unchanged. The proof is
an induction over `Head`: at the head of iteration n, `mem s = (mem
s0).setRun (b.add lo0) (lo x s - lo0) f'`. A step writes only its tile
(hwithin), the tile is disjoint from the prefix and adjacent to it
(htile, no wrap, so the tiles are ascending), and the tile holds `value`
(hvalue; and hclean: the tile written at next holds no pointer pieces, as
`setRun` makes none). The exit
writes nothing and `count = lo` (hexit). `hvalue` reads the memory at the
end of the iteration, whatever the body read before: no premise about
what the body reads is needed. A cell of an earlier tile keeps its value
because no later iteration writes it (hwithin), not because the body is
read-independent.

What the proof needs, premise by premise: `hinit`; only the "next keeps
inv" half of `Inductive` (no claim about violations); `hclean`: the
tile written at next holds no pointer pieces (the value check reads
bytes, a load reads a null-pointer piece as 0, and `setRun` writes plain
bits; no other cell, no condition on `m0`); `hwithin` as `Frame`, on
changed cells (no write set); `hvalue`; `htile` with the no-wrap conjunct at each step;
`hexit`. The marks need not be clear: `Frame` and `setRun` both keep
them. Not needed: a premise on what the body reads, `KeepsTable`, any
restriction of the oracle, disjointness of pairs, the fuel, the 2^20
limit, in-bounds accesses.

**Theorem E (effect).** Pending in sea-bed. With the premises of Lemma E and the summary's
(`KeepsTable`, `HavocsFromPost` for the integer state and exit havocs and
the memory havoc of the summarized iteration), the effect program refines
the loop: `Sea.Refines (K.under [.summary]) (Sea.loop fuel body x s0)
(effectPost ...)`, where `effectPost` is `Sea.summaryPost` with the exit's
memory replaced by the guard-free value `Total.boxSet (mem s0) (b.add lo0)
(count - lo0) false f'`: the set's meaning, without the range check and
the 2^20-cell limit of `Sea.boxSet`, which is what the VC encodes (Q10).
By Lemma E that value is the loop's exit memory, so the refinement needs no
guard. `Sea.Refines.safe` then transfers safety of the effect program, and
`Refines.bind` lets the code after the loop run on the box.set's memory.

How the obligation program establishes the premises: the obligations are
asserts of the summarized iteration (within, value, tile, count) or of
the summary (Init, Step); a safe obligation program makes each hold for
every state with `inv` and every view, by `HavocsFromPost` (the fresh
state, the fresh memory and the iteration's inputs reach every such state
and view). `hclean` (the tile written at next holds no pointer pieces)
follows from the D8 condition of summaries (PureLoops.md, "Summaries:
first slice"): the pass refuses a program that has a `sea.store` of a
non-integer value anywhere, box and loop bodies included. sea-bed proves
the program-wide fact in its deep embedding (`SeaBed.Deep.NoPtr`, links
in 5.3):

    theorem Prog.reaches_noPtr {p : Prog} (h : p.noPtrOps = true)
        {lf : Nat} {o : Oracle} {t : ObjTable} {env : Env}
        (hr : p.Reaches lf p.blocks.size .top 0 p.env0 o t env) :
        ∀ m, .mem m ∈ env → m.NoPtr

`Prog.noPtrOps` says that no block and no box body has a `sea.store` of a
pointer or a memory constant (`Instr.putsPtr`); every other op is
allowed, pointer loads, comparisons and conversions included.
`Prog.Reaches` is every environment a run reaches: after each prefix of
a block's ops, in each loop body at each iteration, in each box body at
each trip. `Val.mem` is the data byte memory; the other memories
(`Val.kmem`: shadow, keyed) take integer stores only. The per-op
obligations cover every op but the pointer store, so all ops of the
body keep a memory without pieces, not only the updates the effect rule
takes; the fresh memories are `sea.mem.nondet` (`noPtr_ofByte`).

D8 and `noPtrOps` are the same condition, not a stronger one: sea-bed's
checker decodes a `sea.store` into the data byte memory as `storePtr`
when its value is a `!sea.ptr<64>` and as an integer store when it is
an integer (any other value type is refused), and it makes integer
constants only. So a program that D8 accepts and the checker takes has
`noPtrOps = true`. D8 refuses more only where the checker refuses too.

The body of a loop of a deep program is `Prog.loopBody p lf fuel ss xs
es head`, a shallow body `Kinds.T xs → Kinds.T ss → Sea (LoopStep ..)`
(`SeaBed.Deep.Invariant`; `Prog.loopBody_eq_denote`: the denotation's
body), and the loop runs as `Sea.loop lf (p.loopBody ..) x s0`, the form
Lemma E is stated over. `Prog.loopBody_step` with the property
`MemNoPtr` says that an iteration from a state and inputs whose memories
have no piece ends, at `next`, in a state whose memories have none;
`Prog.loop_head_noPtr`, `Prog.loop_exit_noPtr` and
`Prog.loopBody_reaches_noPtr` state it per loop under `p.noPtrOpsOn bs`
(the body's blocks `bs` have no such op and continue only among
themselves), whatever the rest of the program stores.

The proof applies `tile_effect_noPtr` (sea-bed,
`SeaBed.Shallow.LoopWriteMask`: `tile_effect` with `hclean` replaced by
`NoPtr (mem s')`) with `body := p.loopBody ..` and the invariant `inv s
∧ Kinds.All MemNoPtr ss s`: its init by `Prog.reaches_noPtr` at the
block that enters the loop (`s0` and `x` are read from an environment
the run reaches), its step and `hnoptr` by `Prog.loopBody_step`.
Hypothesis (argued here, not proved in sea-bed), narrowed to the glue:
(a) no sea-bed theorem instantiates `tile_effect_noPtr` with a deep loop
body; the steps of this paragraph, reading `s0` and `x` from the reached
environment (`Kinds.ofVals_all`) and projecting the claimed memory out
of `Kinds.All MemNoPtr ss s` (it is one value of `Kinds.toVals ss s`),
are argued, each from a proved lemma; (b) D8 implies `p.noPtrOps = true`
is argued from the checker's decoding above, not checked on the
imported program. As for every sea-bed result, the deep embedding is
the program's meaning by the comparison with sea-run (docs/trust/formal.md).
The writes need not
cover the tile: a tile cell the iteration leaves alone keeps its bits,
which the value assert reads, and its piece, which is none. The
obligation program needs no assert for it.

The guard of `Sea.boxSet` (the range check and the 2^20-cell limit):

- the range check is a consequence, not a new obligation. The `value`
  assert loads every byte of every tile, so `sea-vc --check-inb` of the
  obligation program checks that each tile lies in `b`'s object, and the
  union of the tiles is the set's range. The set itself is a program access
  of the effect program under `--seam` and gets its own check there. That
  check can fail spuriously when the fresh exit values allow `count <
  lo0` (the count then wraps): Post_j should imply `count_j ≥ lo0`, which
  is an incompleteness, not an unsoundness;
- the 2^20 limit is not modeled by the VC: an unsat of the effect program
  says nothing about the limit, and a sat whose box.set exceeds it does not
  replay (`vc.replay-impossible`, as today). Hence the guard-free value
  above (open question Q10).

Encodings: a constant count expands into stores (at most 2^16, as today);
a symbolic count needs `--seam` (mgen) or `--mem=lambda`, else
`vc.box-set-symbolic`. This is `sea-vc`'s choice on the obligation
program, not the pass's.

Refused, besides footprint's: `summarize.effect-exit-writes`. A `tracked` update is refused
(`summarize.write-op`, and the summary's `summarize.mem-tracked`): a
tracked store also writes its object's mark cell, so two iterations
writing one object overlap there, and the effect would need a tracked
set. sea-bed's `storeLoop_eq_boxSet` (the loop `for i <u n: p[i] :=
g(i)` of untracked byte stores equals the untracked `Sea.boxSet`, for at
most 2^20 in-bound cells and an index-only `g`) shows the same boundary.

Implemented, one loop (stage 5): `effect=<h>,...` in
`lib/Transforms/LoopRules.cpp` (the obligations, `applyLoopRules`; the
box.set, `buildEffectLo0` / `buildEffectSet`, called by the summarizer at
each exit). The formulas are derived with z3 in
`utils/derive-loop-effect.py` (the tile test's no-wrap conjunct is Lemma
E's `(lo + len).toNat < 2^64`; the box.all of the value assert covers
exactly the tile; with `lo uge lo0` the prefix written before the
iteration at `lo` extended by the tile is the prefix before `lo + len`,
and neither the no-wrap conjunct nor `lo uge lo0` can be dropped; the
box.set over `(b + lo0, count - lo0)` writes the cells of the prefix
before `count`, cell `e` with `value(e)`). What the code fixes beyond the
text above:

- effect implies footprint (its within asserts are obligation 1); the
  manifest lists both rules, and a refusal of effect skips footprint;
- every update a `sea.store` of an integer (any width; its bytes are
  little-endian, and the value assert compares each byte of the tile
  with `value`, so a value function for a stored word gives the byte of
  the word at each offset) or a `sea.memset` of any length, constant or
  not (`summarize.effect-write-op` otherwise: a store of a pointer, a
  memmove, memhavoc, fill or box.set; a memmove copies its source's
  cells, and the source's `NoPtr` is not part of the invariant `inv ∧
  NoPtr (mem s)`; the others have no use yet), every exit passing the
  written memory (`summarize.effect-exit-memory`, also for a loop that
  writes none, which has no box.set to give). A write shorter than its
  tile leaves tile bytes the value assert reads from the arbitrary
  memory of the iteration program (`sea.loop.value` fails), a write past
  the tile fails `sea.loop.within`, a loop that stops one iteration
  early fails `sea.loop.count` (`test/VC/loop-rules-effect-store.test`).
  Offsets of any source (section 3);
- the checks of the IR: an exit must pass the head's block argument
  itself (`summarize.effect-exit-writes`; a join of versions is refused
  too); other memory state components are loop state, `ins` memories
  are read-only;
- the value assert, `value(lo + t, x)` against a load at `ptr.add(b, lo
  + t)`, and the tile assert are inserted before each `sea.loop.next`,
  the count assert before each `sea.loop.exit`, all named around the
  terminator's location; the summary's step assert follows them;
- `value` takes `(e: i64, integer inputs)`, `count_j` `(integer inputs,
  integer exit values of j)`; the manifest's `functions` list them with
  roles `effect.value` and `effect.count` (with `exit`), the offset
  argument as `{"from": "offset"}`;
- the summarizer computes `lo0` right before the loop, and at each exit,
  after Post_j's fresh values and assume, the box.set `inplace` on the
  loop's initial memory operand. The exit's memory gets no fresh site:
  the manifest's exit entry names the value the box.set replaces,
  `effect_value: <k>`, and its `fresh_sites` hold `null` at that
  position (one entry per value, as for other loops);
- the effect rule records `rests_on: [{program, check: check-inb}]`: the
  box.set's range check (the guard of `Sea.boxSet`) is checked by
  `sea-vc --check-inb` of the same program, which checks the box.set at
  the exit as an access of its own (a Post_j that does not fix `count_j`
  fails that part); the value asserts are program asserts, which that job
  drops, so their loads are not the reason;
- offsets are unsigned from `b`: tiles that cross offset 0 (a base inside
  the object with a negative `lo`) fail `sea.loop.tile`, whose no-wrap
  conjunct is a premise of `tile_effect`. Incomplete for such loops, not
  unsound;
- which premise of `tile_effect` (proved in sea-bed,
  `SeaBed.Shallow.LoopWriteMask`, links in 5.3) each part discharges: `hinit` and the
  "next keeps inv" half of `hind`, the summary's init and step asserts;
  `hwithin`, the within asserts, with `Frame`'s marks kept because a
  tracked update is refused (`summarize.write-op`,
  `summarize.mem-tracked`); `hvalue`, the value assert; `htile`, the tile
  assert (its second conjunct the no-wrap premise); `hexit`, the count
  assert and `summarize.effect-exit-writes`; `hclean`, through
  `tile_effect_noPtr`, the summary refusal `summarize.mem-pointer-pieces`
  (no pointer store in the program, so no memory holds pointer pieces:
  `Prog.reaches_noPtr`, `Prog.loopBody_step`; their instantiation with
  the loop's body argued, Lemma E above) with the updates restricted to integer stores and memsets
  (`summarize.effect-write-op`; `noPtr_run'_store`,
  `noPtr_run'_memset`); other memory components are part of Lemma E's `S` and `E`,
  unconstrained (section 3, "The claimed memory"). Theorem
  E's `KeepsTable` (no allocation in the body) is the `sea.loop`
  verifier's; `HavocsFromPost` is the summary's (D8). No fixed trip count
  is needed (that is a premise of the disjointness form, `loop_effect`,
  Q6): `count_j` is a function of the exit values;
- the oracle `test/Transforms/loop-effect-random.test`
  (`unittests/LoopEffect`) checks Lemma E on sampled runs: on random
  loops of the use-1 shape with random rule functions, for each run on
  which every obligation holds, the summarized program's memory after the
  loop (the box.set) is the loop's exit memory, byte by byte.

**Several loops, interleaved tiles** (`effect=<h1>+<h2>`, use 3 of
section 1.2). Loops L1, ..., Lk in sequence, each with its own summary,
where the tiles of iteration r of L1, then of L2, ..., then of Lk, then of
iteration r + 1 of L1, follow one another. No single loop is a
`sea.box.set`; together they are.

Input: as for one loop, for each Lj, plus: every Lj writes the same chain
and Lj+1's initial memory operand is Lj's exit memory, with no other use
(`summarize.effect-loops-chain`); the operands of every Lj are defined
before L1 (`summarize.pair-operands`; unlike a two-loop pair, the integer
initial state too); and the
base of every Lj (its `writes.base`, an `ins` operand) is one and the same
SSA value `b`, defined before L1 (`summarize.effect-loops-base`). The
tiles of all loops are offsets from that one `b`; with L2's base at `a +
65536` and its tiles declared from 0, L2's writes would land a tile
higher than the box.set says, and cells the set claims would keep their
old value.

Declarations per loop j, over the iteration number r and the input
integers (not the state: the tiles of different loops are compared at the
same r):

    @<p>.loop.<hj>.tile.lo  : (r: i64, input integers...) -> i64
    @<p>.loop.<hj>.tile.len : (r: i64, input integers...) -> i64
    @<p>.loop.<hj>.rank     : (state integers..., input integers...) -> i64
    @<p>.loop.<h1>.effect.value : (e: i64, input integers...) -> i8     -- one value for all loops
    @<p>.loop.<hj>.trips.<e>    : (input integers..., exit integers of e...) -> i64

Obligations, in each Lj's iteration program, with `r = rank(s)`:

1. exact numbering: `assert rank(s0) == 0` before the loop and `assert
   rank(s') == rank(s) + 1` at `loop.next` (`sea.loop.rank.init`,
   `sea.loop.rank.step`);
2. within, against `[tile.lo(r), tile.lo(r) + tile.len(r))`;
3. value at `loop.next`, over that tile, as for one loop;
4. adjacency, at `loop.next` of L1 only (r ranges over the iterations
   that continue): `tile.lo_{j+1}(r) == tile.lo_j(r) + tile.len_j(r)` for
   j < k and `tile.lo_1(r + 1) == tile.lo_k(r) + tile.len_k(r)`, each sum
   without unsigned wrap (`sea.loop.adjacent`);
5. the same trip count: at `loop.exit e` of Lj, `assert r ==
   trips_1(x, v1)` where `v1` are L1's exit integers (fresh under its
   post), and for L1 `assert r == trips_1(x, v)` (`sea.loop.trips`).

Output: Lk's exit memory becomes

    sea.box.set %m0[ptr.add(%b, lo0)] (%t) = 0 to (tile.lo_1(T) - lo0) { value(lo0 + t) } inplace

with `%m0` L1's initial memory, `lo0 = tile.lo_1(0)`, `T = trips_1(x,
v1)`. The exit memories of L1, ..., Lk-1 are fresh memories in the
obligation program (each is used only by the next loop, whose iteration
program starts from a fresh memory anyway).

**Theorem E-k (several loops).** Proved in sea-bed for two loops,
`two_loop_effect` (module `SeaBed.Shallow.LoopWriteMulti`), through the
invariant `Painted` (`painted_loop`: one loop keeps it) and the union
lemma `tiles2_union`. All tiles are `Tile b (tile.lo_j r) (tile.len_j r)`
over the one base pointer `b`, fixed before L1 and shared by both loops.
Premises, per loop:

- `hinit` for L1; for L2, `hinit₂`: L2 starts from L1's exit memory,
  whatever that memory is, so L2's invariant may not constrain the memory;
- the "next keeps inv" half;
- `hclean`: the tile written at next holds no pointer pieces (local to
  the tile, as in `tile_effect`); the memory at next holding none at all
  implies it, which is how the code discharges it for both loops, as for
  one (`tile_effect_noPtr`);
- `hwithin` and `hvalue` against the tile of iteration `rank s`;
- exact numbering (rank 0 at entry, +1 per iteration);
- `hexit`: the exit passes the memory unchanged and `rank s = T`, the same
  T for both loops;

and the adjacency of 4 for r < T. Conclusion: the memory after L2 is `m0`
with `value` on `[lo0, tile.lo_1(T))`, unchanged elsewhere, which is
`Total.boxSet m0 (b.add lo0) (tile.lo_1 T - lo0) false (fun k => value
(lo0 + k))`; equating it with the guarded `Sea.boxSet` needs the range
check and the 2^20 limit, as for `tile_effect` (Theorem E, Q10). Proof:
at the head of iteration r of Lj the memory is `m0` with `value` on the
union S of the tiles written so far and unchanged elsewhere (`Painted`);
an iteration changes only its tile and leaves it holding `value`, so the
memory after it is `m0` with `value` on `S ∪ tile`. This needs no
disjointness, because there is one value function of the offset: a cell
written twice holds the same value either way. With a value function per
loop it would need disjointness of the loops' tiles, or agreement of the
two functions on the overlap. Adjacency then shows that the union over
both loops and all r < T is the range `[lo0, tile.lo_1(T))`
(`tiles2_union`). For k = 1 this is Lemma E with `lo s := tile.lo (rank
s)`.

The common base is part of the statement: a second loop whose tiles start
at `a + 65536` while declared from 0 fails adjacency (`tile_rebase`; test
`twoLoopsAt`), and a base re-read from memory or changed by L1 is outside
the statement, which is why `summarize.effect-loops-base` refuses both.

Two loops only, in the first stage: k loops compose by one `painted_loop`
per loop, but no k-loop theorem is stated. `effect=` with more than two
heads is refused (`summarize.effect-loops-count`) until a use needs it
and sea-bed states the k-loop form.

Implemented, two loops (stage 8): `effect=<h1>+<h2>` in the same files as
one loop (`checkLoopEffects` and `applyLoopEffects` in
`lib/Transforms/LoopRules.cpp`; the box.set, `buildEffectSet`, at L2's
exit). Where the statement above and `two_loop_effect` differ, the code
follows the Lean statement:

- the rank step is `rank(s') == r + 1 and r + 1 >u r`. The Lean rank is
  a `Nat` (`hrank : rank s' = rank s + 1`); over 64-bit values the step
  alone admits `2^64 - 1` followed by 0. Obligation 1 above lacks the
  no-wrap conjunct;
- the trip counts: obligation 5 asks for `r == trips_1(x, v1)` at L2's
  exit, but L1's exit values are not in L2's body (a body sees its state
  and inputs only). Each loop declares its own `trips.0` (integer inputs,
  its exit integers), asserted `r == trips_j(x, v)` at its `loop.exit`,
  and the exit block of L2, which only L2 reaches, asserts `trips_2(x,
  v2) == trips_1(x, v1)`. Each loop has one exit (`effect-loops-chain`).
  `two_loop_effect`'s `hexit` asks for one fixed `T` at both exits; the
  asserts give `rank s = trips_j(x, v)`, a function of the exit values.
  sea-bed proves the per-exit form, `two_loop_effect_count` (same
  module): `hexit₁` and `hexit₂` take `rank s = count_j e` at each exit
  `e`, with `count_j e = (trips_j e).toNat`, and the conclusion holds for
  the exits `e₁`, `e₂` the run takes, given adjacency for `r < count₁ e₁`
  and `count₂ e₂ = count₁ e₁`, which is the assert after L2 (equal 64-bit
  counts give equal numbers). Its one-loop step is `painted_loop_count`;
  `loop_exit_post` turns a property asserted at every exit from an Inv
  state into one of the exit taken;
- one `value` and the tiles of both loops at the same arguments: L2's
  integer inputs are L1's, the same SSA values in the same order
  (`summarize.effect-loops-inputs`); the Lean statement has one value
  function of the offset;
- L2's inputs and initial state, every component but the written memory
  (other memories included), are computed before L1
  (`summarize.pair-operands`): Lean's L2 starts from `init₂ m`, a
  function of L1's exit memory only.

What the code fixes beyond that:

- both loops take the restrictions of one loop (`effect-write-op`,
  `effect-exit-memory`, `effect-exit-writes`), checked before the
  per-loop rules change the loops; a loop in two effects, or also in
  `effect=<h>`, is `summarize.rule-head`;
- the chain, precisely: L2's initial written memory is the argument of
  L1's exit block that L1's exit passes its memory in, used by L2 only,
  and that block is reached by L1 only; L2's exit block is reached by L2
  only (the trip counts are compared there);
- where the asserts go: `rank.init` before each loop (in the manifest
  entry of its loop, role `rank.init`), within after each update, value
  and `rank.step` at each `loop.next`, `adjacent` at L1's `loop.next`
  (L2's tile at `r` and L1's at `r + 1`, both called in L1's body), trips
  at each `loop.exit` and after L2 (role `trips`). The summarized form
  computes `lo0 = tile.lo_1(0)` before L1 and `tile.lo_1(T)`, `T =
  trips_1(x, v1)`, before L2; at L2's exit the box.set over L1's initial
  memory replaces the exit memory (`effect_value`, as for one loop); L1's
  exit memory is the summary's, which only L2 uses;
- `instrument-only` adds the same obligations; the loops stay and no
  box.set is built;
- a generated rank of the same loop (`pair=<h>` declares
  `@<p>.loop.<h>.rank` too) is shared: both rules' obligations hold of
  one function (pair's growth follows from the exact step);
- the manifest: both loops' `rules` get `{rule: effect, heads: [h1, h2],
  status, rests_on: [{program, check: check-inb}]}` (the box.set's range
  check, as for one loop); `functions` list `tile.lo`, `tile.len`,
  `rank`, `trips` (with `exit`) per loop and `effect.value` in L1's entry;
- the premises of `two_loop_effect_count` and what discharges them: `hinit₁`
  and the next half of `hind`, the summary's init and step asserts;
  `hrank₁0` and the rank part of `hinit₂`, `rank.init`; the rest of
  `hinit₂`, the chain and `pair-operands`; `hrank`, `rank.step`;
  `hwithin`, `hvalue`, `hclean`, as for one loop; `hexit`,
  `effect-exit-writes` and the trip asserts at each `loop.exit`, with
  the assert after L2 the count premise of `two_loop_effect_count`; `hadj`,
  `adjacent`; the one base `b`, `effect-loops-base`;
- the formulas are derived with z3 in `utils/derive-loop-effect2.py`
  (the rank step is the Nat step and its no-wrap conjunct cannot be
  dropped; the adjacency is `hadj`'s; a round adds exactly its two tiles
  to the prefix before `tile.lo_1(r)`; the box.set writes the prefix
  before `tile.lo_1(T)`);
- the oracle `test/Transforms/loop-effect2-random.test`
  (`unittests/LoopEffect2`) checks Theorem E-k on sampled runs: for each
  run on which every obligation holds, the box.set is the memory after
  both loops, byte by byte.

**Masked tiles** (`effect-mask=<h>`, one loop). A loop over a pitched
two-dimensional block writes, per iteration, R rows of width w at a pitch
P > w. Its tile, the hull `[lo, lo + len)` of those rows, has gaps that no
iteration writes, so the value assert of Lemma E fails there: the gap
bytes hold whatever the memory held. The masked effect declares which
offsets of the hull the loop writes and what the others hold before the
loop:

    @<p>.loop.<h>.effect.mask : (e: i64, input integers...) -> i1
    @<p>.loop.<h>.effect.gap  : (e: i64, input integers...) -> i8

`mask e` is true when the loop writes offset `e` from `b` (rows that
start at offset c: `(e - c) urem P ult w`, or `e and (P - 1) ult w` for
c = 0 and a power-of-two pitch); `gap e` is the byte at a gap offset in the loop's initial memory
(the constant 0 for a block cleared before the loop, or for a shadow
memory rooted at `sea.mem.const 0 shadow`). `fp.lo`, `fp.len` give the
hull, `value` and `count_j` are those of one loop.

Obligations, besides within, tile and count, which are unchanged:

1. after each update, with offset o and length L from `b`:
   `assert box.all (t) = (0) to (L) { mask(o + t) }` (`sea.loop.mask`):
   every byte the update writes is at a masked offset;
2. at each `loop.next`, the value assert on masked offsets only:
   `assert box.all (t) = (0) to (len) { not mask(lo + t) or load m'[ptr.add(b, lo + t)] == value(lo + t) }`
   (`sea.loop.value`);
3. at each exit j of the summarized loop, after Post_j and before the
   box.set: `assert box.all (t) = (0) to (count_j(x, v') - lo0) { mask(lo0 + t) or load m0[ptr.add(b, lo0 + t)] == gap(lo0 + t) }`
   (`sea.loop.gap`): the gaps of the written range hold `gap` in the
   loop's initial memory `m0`.

Output: the box.set of one loop with the body
`select(mask(lo0 + t), value(lo0 + t), gap(lo0 + t))`.

The gap obligation is about the initial memory only. It is checked once,
after the loop, over the range of the exit taken, not in each iteration:
the iteration program starts from a fresh memory, which says nothing of
`m0`, and an `ins` copy of `m0` would alias the state memory that the
body updates in place. `m0` is the loop's initial
memory operand; in the summarized program nothing between the loop's
place and the box.set consumes it, so the gap loads read it before the
box.set updates it in place. `instrument-only` adds obligations 1 and 2
(per iteration, for bounded runs) but no gap assert and no box.set, as
for the unmasked effect.

**Lemma E-m (masked tiles).** Proved in sea-bed,
`masked_tile_effect` (module `SeaBed.Shallow.LoopWriteMask`), with
`masked_tile_effect_noPtr` (no pointer piece in the memory each
continuing iteration ends with and in `m0`) and
`masked_tile_effect_shadow` (a shadow memory; the absolute no-wrap of
`tile_effect_shadow`). The premises of `tile_effect`, with:

- `hwithin`: `Frame (MaskTile b (lo s) (len s) mask)`, the cells of the
  tile whose offset from `b` the mask selects;
- `hvalue`: `(mem s').byte ... (b.off + lo s + k) = value (lo s + k)`
  for `k < len s` with `mask (lo s + k)` only;
- `hclean`: the masked cells of the tile hold no pointer piece;

and the conclusion for the exit `e` the run takes, under the gap
condition of that exit: `∀ k < (count e - lo s0).toNat, mask (lo s0 + k)
= false → (mem s0).byte b.obj (b.off + lo s0 + k) = gap (lo s0 + k)`
(and no piece there, which `NoPtr` of `m0` gives): the exit memory is
`Total.boxSet (mem s0) (b.add (lo s0)) (count e - lo s0) false (fun k =>
maskedValue mask value gap (lo s0 + k))`. The proof tracks the memory as
`Painted` on the masked cells of the prefix written so far: an iteration
adds the masked cells of its tile, the gaps keep `m0`, and at the exit
the gap condition turns `m0` on the gaps into `gap`. With the mask that
selects every offset it is `tile_effect` (sea-bed's test
`tile_effect_of_masked`).

Which premise each part discharges: `hwithin`, the within asserts and the
mask asserts together (an update changes only bytes it writes, which lie
in the tile and at masked offsets; the composition over the body's
updates is the one argued for `hwithin` of one loop); `hvalue`, the
masked value assert; `hclean`, as for one loop (`noPtr` form); `htile`,
`hexit`, as for one loop; the gap condition, the gap assert. The mask
of the asserts is evaluated at `o + t` and `lo + t`, offsets from `b`
modulo 2^64, which is the offset `k - b.off` of `MaskTile` (and
`ofNat y - b.off` of `MaskShadowTile`, the shadow cell `y = off(p) + t`
without wrap under within and `sea.loop.nowrap`). Hypothesis (argued
here, not proved in sea-bed): the gap condition is asserted in the
summarized program for every exit value `v'` that Post_j admits, while
the lemma takes it for the exit the run takes; that run's exit values
satisfy Post_j (the summary's exit assert), so they are among the `v'`
the assert covers. This is the same step as the box.set's own count over
`v'`, part of Theorem E's refinement, which is pending for every effect.

The formulas are derived with z3 in `utils/derive-loop-effect.py`
(`masked-union`: the masked prefix grows by the masked tile; `gap-set`:
with the gap assert, the memory over the written range is the masked
box.set body; `gap-needed`: without it, it is not; `mask-all`: the mask
that selects every offset gives the unmasked body).

Refused: `effect-mask=<h1>+<h2>`, `summarize.effect-mask-loops` (no
two-loop masked form is stated); a loop in `effect-mask=` and in an effect
over two loops, `summarize.rule-head`. The manifest's rule entry has
`masked: true`, the functions roles `effect.mask` and `effect.gap`, the
asserts roles `mask` and `gap` (the gap assert with its `exit`). Test:
`test/VC/loop-rules-effect-masked.test` (rows of width 3 at pitch 8, two
per iteration, proved on a data and a shadow memory; a row one byte into
the gap, a second row at pitch 9, a row one byte short, gaps that do not
hold the gap function, each a replayed counterexample of its obligation;
the unmasked effect of the same loop fails its value assert). The oracle
`sea-loop-effect-test` does not draw masked programs.

What the effect forms do not cover: a value that depends on more than the
offset and the integer inputs (a copy from another memory: needs loads in
a `sea.box.set` body, [BoxSet.md](BoxSet.md), "Open"); tiles whose union
is not one contiguous range (a single strided loop: the hull of a stride
is covered by a mask, its gaps by `gap`) or that do not ascend; a masked
effect over two loops; gaps whose initial contents are not a function of
the offset and the integer inputs; an exiting iteration that writes.

### 4.3 pair

Input: a top-level loop L (same-loop pair) or two top-level loops L1 before
L2 of one program (cross-loop pair), each with a summary, accepted by the
summary refusals and by `loopWrites` (any base: pair compares cells, not
offsets).

Declarations, same-loop pair only:

    @<p>.loop.<h>.rank : (state integers..., input integers...) -> i64

Obligation in `P'` (same-loop pair), at each `loop.next s'`:

    assert rank(s) ult rank(s')        // sea.loop.rank

`rank` grows strictly, unsigned, along the iterations of a run, so two
distinct iterations a < b have `rank(s_a) <u rank(s_b)`. No initial value
and no step of exactly 1 are needed; a state component (`i`) is the usual
rank. The strict increase also bounds the iterations of a run below 2^64.

**The pair program**, a new program `@<p>.pair.<h>` (or `@<p>.pair.<h1>.<h2>`)
in the output module:

    the prefix: the blocks of <p> up to the loop, its asserts turned into assumes;
    A:  ŝ_a := fresh; m_a := fresh memory; assume Inv(ŝ_a, x)
        G := sea.mem.const 0 shadow         (pointer-indexed, i8 cells)
        one copy of the body, sites renumbered, asserts turned into assumes;
        after each update u_k of the written memory, pointer p_k, length L_k:
          G := sea.memset G[p_k], 1, L_k
        loop.next  -> branch to B with G
        loop.exit  -> same loop:  sea.unreachable   (an exiting iteration has no later one)
                      two loops:  branch to B with G (L2 runs after L1 exits)
    B:  ŝ_b := fresh; m_b := fresh memory; assume Inv(ŝ_b, x)
        same loop:  assume rank(ŝ_a) ult rank(ŝ_b)
        one copy of the body, sites renumbered, asserts turned into assumes;
        before each update u_k, pointer q_k, length L_k:
          assert box.all (t) = (0) to (L_k) { load G[ptr.add(q_k, t)] == 0 }   // sea.pair.disjoint
        loop.next, loop.exit -> sea.halt

For a cross-loop pair, A is a copy of L1's body and B of L2's, with
their own invariants, no rank condition, and every input of L2 defined
before L1 (else `summarize.pair-operands`; B's state is fresh, so L2's
initial state may come from L1).
Both loops must write one memory chain (L2's written memory descends from
L1's exit memory, else `summarize.pair-chain`). A's exits branch to B as
its `loop.next` does: the iteration of L1 that exits may write, and L2
runs after it. Routing them to `sea.unreachable`, as for one loop, would
miss those writes (L1 writes `a[i]` in every iteration, the exiting one
included, and L2 writes `a[n - 1]`: the pair program would be safe and
`a[n - 1]` written twice).

The prefix, precisely: the program's region with the loop op replaced by
the branch to A; every block that only the loop's exits reach is dropped;
every other path that would continue past the loop (there is none for a
top-level loop in a block that ends with it) halts. A loop before L (or
L1) in the prefix that carries a summary is summarized as in the iteration
program, its obligations turned into assumes with the rest; a loop before
it without a summary is refused, `summarize.pair-prefix-loop` (open
question Q15).

Encoding of G. A `sea.memset` on G with a symbolic length is exact only
under `--seam` (the `mset` term). Without it, `sea-expand-memset` expands
it up to a bound K with `assume L <= K` (the `assume.memset-bound`
premise), which drops the runs with a longer write: a pair proof under
that premise says nothing about them. So the pair program is checked with
`--seam`, or all its write lengths are constants; `sea-vc` reports the
premise as today when neither holds. Whether SeaM's `mset` keeps a
memset on a pointer-indexed (pair-key) shadow memory as one term, or
expands it, is not checked yet (open question Q16).

The ghost `G` is a shadow memory: its keys are (object, offset), so marks
of different objects never meet and no access is a program access (no
A-INB condition, [ShadowMemories.md](ShadowMemories.md), section 1). It
records the write set of A exactly, including writes of an unchanged
value. G is a new Mem-SSA chain through A's blocks. In the first stages the pass
threads it only through a body whose updates all lie in one block that
dominates every `loop.next`, with no update on a path to `loop.exit`
(every current use has this form): G then runs through that block in
order, and an exit gets the unmarked G. Other bodies are refused
(`summarize.pair-cfg`) until a use needs them; then the on-demand SSA
reconstruction of `sea-lcssa` (joins of A's CFG get block arguments)
threads it, so the output stays in sea form (open question Q11).

Asserts become assumes in the pair program, exactly: a run that fails an
assert of the prefix or of A never reaches iteration b; a run that fails
an assert of B after a write has already passed that write's disjointness
assert. The program's own asserts and the body's are checked in the
iteration program, not here.

**Theorem P (pair, same loop).** Pending in sea-bed (it needs a write
set, section 8). Premises:

    hinit : inv x s0
    hind  : Inductive inv body x                        -- discharged by the iteration program
    hrank : ∀ v t s s' t', inv x s → (body x s).run' v t = .ok (.next s', t') →
            (rank x s).toNat < (rank x s').toNat         -- sea.loop.rank, iteration program
    hpair : ∀ sa sa' sb va vb t ta, inv x sa → inv x sb → (rank x sa).toNat < (rank x sb).toNat →
            (body x sa).run' va t = .ok (.next sa', ta) →
            WS body x sa va t ∩ WS body x sb vb t = ∅    -- the pair program
    ⊢ ∀ o t a b sa sb, a < b → Head body x o t s0 a sa → Head body x o t s0 b sb →
        WS body x sa (o.shift [.iter a]) t ∩ WS body x sb (o.shift [.iter b]) t = ∅

Proof: every head state has `inv` (hinit, hind); along a run `rank`
grows strictly (hrank), so `rank sa < rank sb`; iteration a continued
(b > a); `hpair` applies with `va = o.shift [.iter a]`, `vb = o.shift
[.iter b]`, and the memories `mem sa`, `mem sb` of the run. `hpair`
quantifies over both memories and both views independently, which is
what the pair program's fresh memories and renumbered sites give.

How the pair program establishes `hpair`: a safe pair program makes the
disjointness asserts valid on every run, and every (sa, sb, va, vb) with
the hypotheses is a run of it (fresh states and memories reach every state
with `inv`; A's and B's sites are disjoint keys, so their views are
independent; the prefix reaches the loop with `x` on some run of the
original, which is the only runs the conclusion speaks of). The adequacy of
the marks (G after A is `WS` of A) and of the checks (B's checks cover
every update) rests on `loopWrites`, as in footprint.

**Theorem P2 (pair, two loops).** Pending in sea-bed, like Theorem P.
As Theorem P with `body1, inv1, x1,
s01` and `body2, inv2, x2, s02`, without `hrank`, and a conclusion over
every iteration a of L1 and b of L2 of one run. `x2` is computed before
L1, which the pair program's prefix computes; `s02` enters only through
`inv2` (B starts from any state with `inv2`), so it may depend on L1. Its pair premise quantifies over every normal end of A, not only
`next`:

    hpair2 : ∀ sa sb va vb t r ta, inv1 x1 sa → inv2 x2 sb →
             (body1 x1 sa).run' va t = .ok (r, ta) →
             WS body1 x1 sa va t ∩ WS body2 x2 sb vb t = ∅

Premises from other programs: the pair program turns asserts into assumes
and assumes Inv, so it is a proof of the conclusion only together with
every assert it turned into an assume. That is the whole iteration program
of the loop (L, or L1 and L2): its `init`, `step`, `exit` and `rank`
obligations, the `within`, `value`, `tile` and `count` obligations of any
other rule on the loop, the body's asserts, and every assert before the
loop. Listing only `init`, `step` and `rank` would be wrong: with
footprint and pair on a body that writes `a[i + 1]` outside its tile, copy
A blocks at the assumed `within`, the pair program is unsat, and the
disjointness it seems to prove does not hold. (The write-once claim of
`instrument-only` is not in obligation programs.) The manifest records
this (`rests_on`, section 6).

A failed pair assert is a pair of states allowed by Inv, not a run. The
client classifies it, as for summaries. For that, `instrument-only=true`
with `pair=<h>` also inserts a write-once claim into `P'`: a shadow memory
`W` carried in the loop's state, `assert` before each update that its
cells are unmarked in `W`, then mark them (`sea.loop.once`). Summarized,
`P'` would start the iteration from an arbitrary `W` (a fresh shadow
memory), where `sea.loop.once` fails on marks no iteration made; it is for
`sea-vc --unroll`, where a sat is a replayed double write.

Refused: the summary refusals; `summarize.write-memories`,
`summarize.write-op`; `summarize.pair-operands`, `summarize.pair-chain`,
`summarize.pair-prefix-loop`;
a written memory that is not a data memory of the exact layout (G must
have the same keys).

Implemented, one loop (stage 6): `pair=<h>,...` in
`lib/Transforms/LoopRules.cpp` (the checks, the rank obligation, the
write-once claim, `applyLoopRules`; the pair program, `buildPairProgram`)
and `lib/Transforms/SummarizeLoops.cpp` (the prefix, the assumes, the
manifest). Theorem P is not proved in sea-bed yet (it needs `WS` and
`Head`, section 8); the oracle `test/Transforms/loop-pair-random.test`
(`unittests/LoopPair`) checks its program side on sampled runs: the pair
program, run with A and B at the head states of two iterations of a
run, fails `sea.pair.disjoint` exactly when the two write a common byte,
and blocks when the rank does not order them; the write-once claim fails
on a run exactly when the pair program fails for one of its pairs
(growing rank, no byte written twice by one iteration). What the code
fixes beyond the text above:

- same loop only: `pair=<h1>+<h2>` (stage 7) names no loop and is
  `summarize.rule-head`, with a message that says so;
- the rank is called once at the top of the head block (after
  footprint's calls), and again on `loop.next`'s integer values; the
  assert `rank ult rank(s', x)` stands before each `loop.next`, named
  `sea.loop.rank` around its location (role `rank`; the declaration's
  role is `rank`, over the integer state components and the integer
  inputs, as `fp.lo`);
- the first stage's restriction, beyond the text: one base
  (`summarize.write-base`, from `loopWrites`); the scatter of section 1.1
  waits for stage 10. Offsets of any source (section 3);
- `summarize.pair-cfg`: every update in one block, that block dominates
  every block that ends in `loop.next`, and no `loop.exit` block is
  reachable from it in the body (a rotated loop, which writes and then
  tests, is refused; for the same loop the exit condition is not needed,
  since A's exits are unreachable, but it is the condition stage 7
  routes on, and no use needs more);
- the pair program is a copy of the instrumented program `P'` (the rules'
  asserts included) named `@<p>.pair.<h>`, inserted after `@<p>`; a
  symbol of that name is `summarize.rule-name-clash`. In the copy the
  loop's block branches to A, the blocks only the loop's exits reach are
  erased, and the loop goes. A and B are copies of the body: the head gets
  the fresh state and the loop's `ins` operands as block arguments
  (`sea.br`). The fresh states are `sea.nondet` / `sea.mem.nondet` named
  `sea.pair.a.state` / `sea.pair.b.state`, one site per state component;
  the body's sites are renumbered in each copy, all numbered after the
  program's sites, without a context (the loop is top-level);
- G is `sea.mem.const 0 shadow` of the written memory's type at the top
  of A, marked by `sea.memset G[p], 1, L` after each update with the
  update's pointer and length. B's entry block takes G as its argument:
  each of A's `loop.next` passes the last mark (A's block of the updates
  dominates it). B's entry makes B's fresh state, assumes Inv and
  `rank(s_a, x) ult rank(s_b, x)`; A's `loop.exit` is `sea.unreachable`;
  B's `loop.next` and `loop.exit` are `sea.halt`;
- block ids, when the program has them: A's blocks keep the body's (the
  loop's body is gone), B's get derived ids `<id>.b`, B's entry one
  derived from the loop's block;
- the prefix (Q15): every other loop on a path from the entry that does
  not leave through the pair loop's exits must have a summary the summary
  refusals accept, else `summarize.pair-prefix-loop` (checked on `P'`
  before the copy); in the copy, `summarizeLoops` summarizes them as in
  the iteration program (no rules: an effect loop in the prefix gets a
  fresh exit memory, a weaker prefix), and the manifest lists them in
  `prefix_loops`;
- then every assert of the copy but the disjointness asserts becomes an
  assume at its location (Q8), with one exception: an assert whose
  condition is a `sea.box.all` (`sea.loop.value`, `sea.loop.distinct`) is
  dropped, since `sea-vc` refuses an assumed box.all
  (`box-all.use-assume`); dropping an assumption is sound and weaker;
- the manifest's pair program entry (section 6): `kind: pair`, `loops`,
  `asserts` (role `pair`), `iteration_sites` (`body`: the program's body
  sites; `a`, `b`: their copies, aligned), `fresh_sites` (`a`, `b`, one
  per state component), `prefix_loops`, and `rests_on`: `{program,
  asserts: all, assumed, dropped}` (each location once: A and B copy the
  body's asserts), `{program, check: check-inb}`, the no-wrap premise of
  the marks, as for distinct, and `{program: <p>.pair.<h>, check:
  check-inb}`, the pair program's own A-INB premise under `--seam`
  (its copies of the body access the fresh memories; each `check-inb`
  entry only for a program that accesses a data memory, section 4.5);
  the loop's rule entry names the program,
  `pair_program`;
- the pair program carries `sea.pair_iteration = {program = "<p>",
  asserts = <n>}`, n the length of `assumed` (the asserts of the
  iteration program it assumes: `sea.loop.rank` alone for pair alone,
  also `sea.loop.within` / `.tile` / `.count` and the summary's with
  other rules in the run, so its unsat flips with the rules asked).
  sea-vc reads it before any pass and prints
  `assume.pair-iteration: program=<p> asserts=<n>` on every run of the
  pair program (one query: the VC's ledger lines; `--split-asserts` and
  `--check-inb`: a job line, and `pair-iteration` in `under=`), none for
  n = 0. Discharged by the iteration program's own run (every assert
  unsat); a malformed attribute is error `vc.pair-iteration-attr`;
- `instrument-only` with pair adds the write-once claim: W =
  `sea.mem.const 0 shadow` before the loop, appended to the loop's state
  (the head's argument after the other state components; the `inv`
  region and each `post` region get the argument too), before each
  update `assert box.all (t) = (0) to (L) { load W[ptr.add(p, t)] == 0 }`
  (`sea.loop.once`, role `once`) and the mark `W := sea.memset W[p], 1,
  L`; each `loop.next` passes the last W; the exits do not pass it. It
  counts a byte written twice by one iteration as well (distinct's part);
- no derivation script: the rank test is one unsigned comparison, and the
  marks and checks are distinct's (Theorem D's no-wrap premise).

Implemented, two loops (stage 7): `pair=<h1>+<h2>` in the same files
(`checkLoopPair` and `addPairWriteOnce` in `LoopRules.cpp`;
`buildPairProgram` takes both loops). Theorem P2 is not proved in sea-bed
(as Theorem P). The oracle `test/Transforms/loop-pair2-random.test`
(`unittests/LoopPair2`) checks its program side on sampled runs: the pair
program, run with A at a head state of L1 (the exiting one included) and
B at one of L2, fails `sea.pair.disjoint` exactly when the two write a
common byte; the write-once claim over both loops fails exactly when the
run writes a byte twice. What the code fixes beyond the text above:

- `<h1>+<h2>` names exactly two different loops of one program, L1 first
  (else `summarize.rule-head`; three heads or `h+h` are malformed). The
  pass checks the pair before the per-loop rules change the loops; a
  loop may also carry per-loop rules, same-loop pair included, and be in
  several pairs;
- `summarize.pair-chain`, precisely: both loops write a memory, of one
  type, and L2's initial written memory is L1's exit memory through
  updates between the loops: walking back from it through ops with one
  memory operand and one result reaches a block argument of an exit block
  of L1 that only L1 reaches, and every `loop.exit` of L1 to that block
  passes its version of the written memory there. A loop in between that
  carries the written memory (L1, L2, L3 and `pair=1+3`) is refused: L3's
  memory comes from L2's exit; a loop in between that does not touch it
  is erased from the pair program with the blocks only L1's exits reach
  (sound: B starts from a fresh state);
- `summarize.pair-operands`: L2's inputs properly dominate L1 (Theorem
  P2's x2). L2's initial state is not checked: B's state is fresh, so
  L2's counter may continue from L1's exit value;
- `summarize.pair-cfg` for L1: its updates in one block U, and each
  `loop.next` and `loop.exit` of L1 either dominated by U or not reached
  from it (no join of marked and unmarked paths, Q11). A rotated L1 and
  an L1 that writes in its head before the test (the exiting iteration
  writes) are accepted. L2's body is only copied (B); any CFG;
- the pair program `@<p>.pair.<h1>.<h2>`, inserted after `@<p>`: A is
  L1's body, B's entry takes G as its argument, and every `loop.next`
  and `loop.exit` of A branches to it with the last mark (U dominates
  it) or the unmarked G (U does not reach it). B makes L2's fresh state,
  assumes L2's Inv over L2's inputs, no rank, and copies L2's body; L2
  goes with the blocks only L1's exits reach. B's block ids derive from
  L2's (`<id>.b`);
- the manifest's pair entry: `loops` lists both, `iteration_sites`:
  `body` (L1's sites, aligned with `a`), `body_b` (L2's, aligned with
  `b`); `rests_on` as for one loop (the iteration program holds both
  loops' obligations). Both loops' entries get the rule entry `{rule:
  pair, heads: [h1, h2], status, refusal | pair_program}`;
- `instrument-only`: the write-once claim over both loops. W =
  `sea.mem.const 0 shadow` before L1, in L1's state as for one loop;
  each of L1's `loop.next` and `loop.exit` passes the last mark or the
  head's W (as G above); each exit block of L1 and each post region gets
  W as its last argument, and the argument of the block that holds L2
  enters L2's state; in L2 as for one loop. The claim covers a byte
  written twice by L1, by L2, or by both. It needs, besides L2's
  `summarize.pair-cfg` of one loop (updates in one block dominating each
  `loop.next` it reaches), L2 in the block L1 exits to, exit blocks of L1
  that only L1 reaches, and no loop in two pairs of loops (each
  `summarize.pair-cfg`). A loop in a pair of loops gets no same-loop
  write-once claim of its own: the pair's covers it;
- same-loop pair: one change of stage 6's form, G at the top of A and
  B's entry taking it as an argument (above), so both forms share the
  code.

**distinct** (one iteration writes no cell twice; use 1 of section
1.2). An obligation of the iteration program, requested with
`distinct=<h>`: a local ghost `D := sea.mem.const 0 shadow` at the top of
the body, and before each update u_k, pointer p_k, length L_k,

    assert box.all (t) = (0) to (L_k) { load D[ptr.add(p_k, t)] == 0 }   // sea.loop.distinct
    D := sea.memset D[p_k], 1, L_k

threaded through the one block that holds the updates (`summarize.pair-cfg`
otherwise; unlike G, D needs no condition on where that block is).
D is not loop state: it starts unmarked in every iteration (a premise of
the theorem), so the summary's `summarize.shadow-state` does not apply.

**Theorem D.** Proved in sea-bed, `distinct_of_ghost`, for a
straight-line list of (pointer, length) updates of one iteration. If the
checks pass, the updates write pairwise disjoint cells; with Theorem P, no
cell is written twice by a loop. Premises besides the unmarked start:

- no wrap, `p.off + len ≤ 2^64` for each update: the memset marks
  unwrapped offsets while the check reads `ptr.add` offsets, which wrap.
  For a data memory it follows from the update's range check, so the
  distinct obligations rest on `--check-inb` of the same iteration
  program, which the manifest records in `rests_on`;
- the check of each update ran to the end: in sea-bed a box cut off by
  its fuel ends blocked, not as a violation. In sea-mlir nothing cuts a
  `sea.box.all` assert silently: `sea-lower-box-all` lowers it exactly to
  one fresh index with no bound, `--box-all-expand` expands only a
  constant box and then every index, and `sea-run` stops a box above 2^20
  cells with a `limit` error (an error, not a premise). The memset on D
  is one term under `--seam`; without it, a symbolic length is expanded
  under `assume.memset-bound`, which `sea-vc` reports, so a run cut there
  is visible too. No new refusal is needed.

Not covered: a write of one iteration against a read of another (needs a
read set, collected from loads as writes are; section 10).

Implemented (`lib/Transforms/LoopRules.cpp`): the ghost `D` has the
written memory's type and starts at the top of the block that holds every
update, with the constants 0 and 1 (i8); the box and the mark use the
update's pointer and length, so a symbolic length is marked exactly.
Offsets and lengths of any source (section 3): D is local to the
iteration, so the ghost reads whatever the write's pointer is.
`summarize.pair-cfg` refuses, for
distinct, only updates in more than one block: D is local to the block
that holds them, so the updates are a straight-line list of one iteration
(the setting of `distinct_of_ghost`) wherever the block sits in the
body's CFG. A rotated loop (the writes, then `cond_br` to `loop.next` or
`loop.exit`, the shape of -O1 and above) is accepted. Pair keeps the
dominance and exit conditions (section 4.3), since G leaves the
iteration. The manifest's rule entry carries `rests_on:
[{program, check: "check-inb"}]`: the no-wrap premise of Theorem D is
discharged by `sea-vc --check-inb` on that program. Q16 is checked: under
`--seam`, a memset of symbolic length on a pointer-indexed shadow memory
(pair keys after `sea-lower-shadow`) is one `mset` term (the read rule
`row.mset`), so no premise; without `--seam` such a length is expanded
under `assume.memset-bound`, which `sea-vc` reports
(`test/VC/loop-rules-footprint.test`).

### 4.4 Refusals

Errors, not warnings: a rule names its loops explicitly, so a refusal
leaves a requested obligation unmade (open question Q7). One error per
loop and rule, the kind naming the reason; the manifest lists the loop
with `status: refused`.

| kind | rule | what |
|---|---|---|
| `summarize.rules-two-stage` | all | a rule without `strip-markers=true manifest=` |
| `summarize.rule-head` | all | a head id that names no loop, or a loop without a summary and without `generate=` |
| `summarize.rule-name-clash` | all | a generated function or pair program name already in the module |
| `summarize.rules-no-module` | footprint, distinct, effect, pair | the program is in no module, so the declarations have no place |
| `summarize.rule-memory` | all | `<head>@<k>`: not a number, two indices for one loop, or `k` not the index of a memory state component (section 3, "The claimed memory") |
| `summarize.write-memories` | all | without a claimed memory, more than one memory state component is written; or two memory chains meet at a block argument |
| `summarize.write-op` | all | an update of the written chain that the rules do not handle (`tracked`, `reset_modified`, strided set, unknown op), a nested loop on another memory's chain, or a `loop.next` / `loop.exit` / body block argument memory that is not a version of a state chain |
| `summarize.write-base` | footprint, effect, pair (stage 6) | an update pointer that is not a `ptr.add` / `ptr.index` chain from the one `ins` pointer `b` |
| `summarize.write-memory-kind` | all | a written memory other than a pointer-indexed exact byte data or shadow memory over `!sea.ptr<64>` (also a memory whose chain mixes data and shadow roots, `MemoryRoles`) |
| `summarize.effect-exit-writes` | effect | an exit passes a written version, not the head's memory argument (directly or forwarded through body block arguments) |
| `summarize.effect-exit-memory` | effect | an exit passes no version of the written memory, or the loop writes none |
| `summarize.effect-write-op` | effect | an update other than a `sea.store` of an integer or a `sea.memset` (of any length) |
| `summarize.pair-operands` | pair (two loops), effect (several loops) | pair: an input of L2 defined after L1; effect: an input or an initial state value other than the written memory (other memories included) of a later loop defined after L1 |
| `summarize.pair-chain` | pair (two loops) | L1 and L2 write different chains: a loop writes no memory, the types differ, or L2's initial written memory is not L1's exit memory through updates between them (section 4.3) |
| `summarize.pair-prefix-loop` | pair | a loop before the pair's loop (on a path from the entry that does not leave through its exits) without a summary, or with one the summary refusals refuse |
| `summarize.pair-cfg` | pair, distinct | pair (one loop): an update outside the one block that dominates every `loop.next`, or an update on a path to `loop.exit`; pair (two loops): L1's updates in more than one block, or a `loop.next` / `loop.exit` of L1 reached from that block without it dominating; with `instrument-only` also L2's write-once threading (section 4.3) and a loop in two pairs; distinct: updates in more than one block (until general threading, Q11) |
| `summarize.effect-loops-chain` | effect (several loops) | Lj+1's initial memory is not Lj's exit memory (the argument of Lj's exit block, reached by Lj only), or that exit memory has another use; a loop with more than one exit; L2's exit block reached by another block |
| `summarize.effect-loops-base` | effect (several loops) | the loops' bases (`writes.base`) are not one SSA value defined before L1 |
| `summarize.effect-loops-inputs` | effect (several loops) | the loops' integer and float inputs are not the same SSA values in the same order |
| `summarize.effect-loops-count` | effect (several loops) | more than two loops (no k-loop theorem yet) |
| `summarize.effect-mask-loops` | effect-mask | `effect-mask=<h1>+<h2>`: the masked effect is proved for one loop |

One warning, not a refusal: `summarize.write-from-state-memory`, a
write whose offset or length reads a memory state component (section 3,
"Offsets of any source"; incomplete, not unsound).

Every summary refusal (`summarize.nested`, `.inner-loop`, `.state-type`,
`.mem-pointer-pieces`, `.mem-tracked`, `.shadow-state`) applies first;
`.shadow-state` is left for a state memory of mixed role only (a shadow
state is havocked with `sea.mem.nondet ... shadow`, section 4.5).

### 4.5 Shadow written memories (stage 9)

The rules take a written memory that is a pointer-indexed shadow memory of
the exact byte layout over `!sea.ptr<64>` (use 5 of section 1.2;
ShadowMemories.md). Such a memory has a cell at every key (object,
offset), offsets over the integers: an update of L cells through `p`
writes the keys (obj(p), off(p) + j), j <u L, without wrap, while a
single-cell load through `ptr.add(p, t)` reads (obj(p), off(p) + t mod
2^64). No access is a program access: there is no bounds check and no
A-INB premise for the shadow accesses. The data rules use A-INB for two
things, the no-wrap of an update's range (Theorem D, the marks of pair)
and the range check of the effect's box.set (the guard of
`Sea.boxSet`); on a shadow memory the first is not needed and the second
does not exist, but the tiles must not pass offset 2^64. Each rule
below states its shadow form and the theorem behind it.

The theorems of the shadow forms are proved in
[sea-bed](https://github.com/seahorn/sea-bed) (namespace
`SeaBed.LoopWrite`, files `SeaBed/Shallow/LoopWriteShadow.lean`,
`SeaBed/Shallow/LoopWriteMask.lean` (`tile_effect_shadow`) and
`SeaBed/Shallow/LoopWriteMulti.lean`):

- `tile_effect_shadow`: Lemma E over a shadow memory (`ShadowTile`, the
  tile the keys (obj(b), off(b + lo) + k), k <u len, over the integers),
  with the absolute no-wrap premise `(b.off + lo).toNat + len.toNat <
  2^64` for every tile in place of `htile`'s modular conjunct, and no
  `hclean` (a shadow memory holds no pointer pieces, ShadowMemories.md,
  `shadow.pointer-cell`) and no in-bounds premise;
- `two_loop_effect_count_shadow` / `two_loop_effect_shadow`: Theorem E-k
  for two loops, with that bound for both loops' tiles of every round
  below the trip count (in the adjacency premise);
- `distinct_of_ghost_shadow`: Theorem D over a shadow written memory
  (`ShadowDisjointUpd`), with no no-wrap premise. The check is sound and
  not complete: updates whose keys cross 2^64 can fail the check without
  meeting (the check reads wrapped offsets).

Footprint and pair use their data statements: Theorem F's `hwithin` is
a statement about keys and Theorem P / P2 about write sets; neither has an
in-bounds premise. Only stride-1 tiles are covered; a shadow form of
`storeLoop_eq_boxSet` does not exist (section 8).

The rules on a shadow written memory, against the data forms:

- **footprint**: `sea.loop.within` compares keys, not modular offsets.
  With k0 = off(p) and t0 = off(b + lo) (`sea.ptr.diff` from
  `sea.ptr.base`), the update's keys lie in the tile iff

      L = 0  or  (k0 >=u t0  and  k0 - t0 <=u len  and  L <=u len - (k0 - t0))

  exact over the integers (`utils/derive-loop-shadow.py`, `within-exact`).
  The data test on o and lo is not: it accepts an update past offset 2^64
  in a tile that ends below it (`within-modular`). Both pointers come
  from the same `ins` base through `ptr.add` / `ptr.index`
  (`summarize.write-base`), so their objects agree. No premise of its
  own; `rests_on` as below.
- **rests_on, every rule**: a rule obligation program (the iteration
  program, the pair program) lists its own `{program, check: check-inb}`
  exactly when it accesses a data memory (`hasDataAccess`: a load,
  store or range operation on a memory that is not a shadow memory),
  wherever the access is, in the loop or not; under `--seam` such an
  access assumes A-INB, and every assumed premise needs a listed
  discharge (`seam.premises` reports, it does not discharge). On a data
  written memory this is always the case, and the entry also discharges
  the rule's own premises (the no-wrap of Theorem D, the box.set's range
  check). A program that accesses shadow memories only has no entry:
  the rules on a shadow written memory have no A-INB premise.
- **distinct**: unchanged asserts (the ghost D is a shadow memory either
  way); no premise of its own (Theorem D's no-wrap premise is gone,
  `distinct_of_ghost_shadow`; `ghost-sound` / `ghost-complete` in the
  derivation), so `rests_on: []` for a program with shadow accesses
  only.
- **effect, one loop**: before the value assert at each `loop.next`,
  `sea.loop.nowrap` (role `nowrap`) asserts the tile's no-wrap premise of
  `tile_effect_shadow`, `t0 = 0 or len <u 0 - t0`, which is `t0 + len <
  2^64` over the integers (`nowrap-exact`). It is strict: a tile that ends
  at 2^64 passes the weaker `len <=u 0 - t0` (`nowrap-le`), and then the
  next tile starts at offset 0, which the stores write while the box.set's
  keys continue at 2^64 (the counterexample `@wrap` of
  `test/VC/loop-rules-shadow.test`; with the assert removed, the effect
  program proves its false claim). The box.set is over the loop's
  initial memory as for data; a shadow box.set has no range check, so
  the rule has no premise of its own (`rests_on` as above).
- **effect, two loops**: at L1's `loop.next`, before the value assert,
  `sea.loop.nowrap` asserts the bound for L1's tile and for L2's tile at
  the same rank r (`tile.lo` / `tile.len` of L2 called with L1's state),
  the adjacency premise of `two_loop_effect_count_shadow` for every round
  below the trip count; L2 gets no nowrap assert. `rests_on` as above.
- **pair**: the pair program's fresh states of a shadow component are
  `sea.mem.nondet ... shadow` (`sea.pair.a.state` / `.b.state`), as the
  summary's havoc; the refusal of a shadow state for rules is lifted. Its
  `rests_on` keeps `{program, asserts: all, assumed, dropped}`; the
  `check-inb` entries of the iteration program and of the pair program
  follow the rule above, each for its own accesses (the marks' no-wrap
  premise is gone, as for distinct). A body that loads an input data
  memory gives both; a data load after the loop gives the iteration
  program's only (the pair program does not copy the code after the
  loop).
- **instrument-only**: the write-once claim's W is a second shadow
  memory beside the written one; its marks and checks are those of the
  data form (`sea.loop.once`), and the within and nowrap asserts are
  added as above.
- **encodings**: the effect's box.set over a pointer-indexed shadow
  memory with a symbolic count is one `mgen` term under `--seam`
  (`sea-lower-shadow` keys its start and clamps its count) and under
  `--mem=lambda`; the array encoding expands constant counts only and
  refuses a symbolic one, `vc.box-set-symbolic`.

Refused (section 4.4): an address-indexed or keyed shadow memory, and a
shadow memory of a word layout, `summarize.write-memory-kind`; a state
memory whose chain mixes data and shadow roots, `summarize.shadow-state`
(summary refusal) or `summarize.write-memory-kind` (the written memory);
a pair of loops writing a shadow and a data memory, `summarize.pair-chain`
(different chains).

Implemented: `lib/Transforms/LoopWrites.cpp` (the memory kind),
`lib/Transforms/LoopRules.cpp` (`withinTest`, `tileNoWrap`, the plans'
`shadow` flag, the pair program's fresh shadow states),
`lib/Transforms/SummarizeLoops.cpp` (the pair program's `rests_on`).
Tests: `test/Transforms/loop-rules-shadow.mlir` (the shapes and the
manifest), `test/Transforms/loop-rules-shadow-state.mlir` (within on
keys, distinct's `rests_on`, the refusals, a mixed written memory),
`test/VC/loop-rules-shadow.test` (use 1 with a shadow flag memory:
footprint, distinct, effect and pair proved under `--seam` with no
premise, `--mem=lambda`, the array refusal, the instrument-only claim
unrolled, the mutants of use 1 failing their asserts, the `@wrap`
counterexample), `test/VC/loop-rules-shadow2.test` (use 3 with a shadow
flag memory: effect and pair over two loops, mutants, the nowrap of two
loops), `test/Transforms/loop-shadow-derive.test`. The oracles
`sea-loop-effect-test`, `-pair-test`, `-pair2-test`, `-effect2-test`
draw a third of their programs over a shadow flag memory; the effect
oracle also places some bases near offset 2^64: there a run may fail
nowrap or within, nowrap fails on no other run, and a run that passes
every obligation has the box.set equal to the loop's memory.

## 5. Universal assumptions at representatives

`sea.box.all` in assume position is refused (`box-all.use-assume`): one
arbitrary index is a weaker assumption than the claim, and a universal
quantifier in the query is not something we know how to support.
Footprint, effect and pair do not need it. This section adds it where the
reads of the program give a finite set of indices at which to assume it:
in the obligation programs of the rules, and for a precondition on an
input memory anywhere in a program (5.5). Uses 6 to 8 of section 1.2 need
the second; the instances come first in the plan (stage 3), the cells
rule later.

### 5.1 Where the universal comes from

- **A precondition on an input memory** (uses 6 to 8): `assume box.all
  (t) = (0) to (n) { φ(t, load T[key(t)]) }` on a memory `T` that nothing
  updates between its root `sea.mem.nondet` and the assumption: at the top
  level of a program, or before a loop of which `T` is an `ins` memory (an
  index table, a mask; every iteration then reads the same version).
  `key(t)` is `ptr.add(c, w * t)` on a data memory (entries of w bytes) or
  `addr.from_int(a + t)` on a keyed or address-indexed memory (one cell
  per entry). Use 6 is the equality form `φ = (v == f(t))`. Examples: `box.all (t) = (0) to (n) { idx[t]
  ult 64 }` (per entry, one dimension: complete instances), and the
  scatter of section 1 with `box.all (t, u) = (0, 0) to (n, n) { t == u or
  idx[t] != idx[u] }` (cross-cell: sound, always labelled
  incomplete).
- **A per-cell invariant of the written memory** (the `cells` rule): Inv
  extended by `∀ k < N(x). θ(ŝ, x, k, m[b + k])`, with `θ` an integer
  function that gets the cell's value as an argument. This is the
  interference invariant of section 7.
- **A footprint fact used after the loop**: "every cell of the domain
  outside the written range is unchanged" is a universal over cells.
  The effect form states it by a `sea.box.set` and needs no assumption;
  the `cells` rule states it with a havoc of the domain (5.4).

### 5.2 Construction

The pass never emits a `sea.box.all` assume. It emits an instantiated
form, deterministically from the syntax of the obligation program:

1. **Domain.** The universal is over a box D of i64 indices (1 or 2
   dimensions, `sea.box.all`'s form), each index `k` naming the cell
   `key(k)` of one memory version `M` (or, for `cells`, of the fresh
   memory of the summarized iteration). The first implementation, for uses
   6 to 8, supports one cell per entry on a keyed or address-indexed
   memory (`key(k) = addr.from_int(a + k)`; keyed cells of any integer
   width, exact `!sea.addr<64>` memories have i8 cells only; a load must
   read exactly one cell, else it counts as a range read) and
   w-byte entries with stride w on a byte data memory (`key(k) =
   ptr.add(c, w * k)`, the entry is the cells `key(k) + j`, `j < w`), so
   entries never overlap. The box must start at 0 with step 1 (`D = [0,
   N)`); another lower bound or step is refused
   (`instances.box-shape`) until a use. Use 6 keys its keyed memory by
   element index (`addr.from_int(e)`, one i64 cell per element), not by
   byte address. Strides larger than w and other layouts wait for
   a use (open question Q17).
2. **Representative terms.** Every load of `M`, or of a version that
   descends from `M` by updates, in the obligation program, whose pointer
   is a `ptr.add` / `ptr.index` chain from `c` with offset term `τ` (a
   load of w' bytes touches the entries `τ udiv w` to `(τ + w' - 1) udiv
   w`; each is a term), or whose key is `addr.from_int(a + τ)` (the index
   `τ`). The terms are listed in program order: the instance set is a
   function of the program text. These loads get no term and make the
   instances incomplete (5.3):
   - a load through a pointer that is not chained from `c` (it may alias
     a cell of D), and a range read;
   - a load in a `sea.box.all` body (an assert's, or an assumption's the
     pass does not take): it runs once per index, so it gets no term and
     counts as a range read (incomplete, `range-read`);
   - a load that may execute more than once in a run: inside a
     `sea.loop` that is not summarized, or in a cycle of the CFG. One
     prophecy index pins one value; a load that
     runs twice with two indices would make the pin block every run (a
     loop `i = 0, 1` reading `T[i]`, unrolled, gives `assume e == 0` and
     `assume e == 1` on one path: a false unsat). The pass refuses such a
     load (`instances.load-in-loop`) rather than give it a term. The
     summarized iteration's body runs once per obligation program, so its
     loads get terms;
   - a load that the assumption does not dominate.

   A load of `M` that dominates the assumption (it runs before it, on the
   same version) gets a term too, assumed at the assumption point like the
   others. A body operand computed from such a load (`x := load T[0]`,
   then `box.all { T[t] == x + 1 }`) makes the property read two entries
   per index: cross-cell, labelled incomplete.
3. **Prophecy indices.** At the assumption point (where `M` is current:
   the `assume` of the precondition, or the summarized iteration's head
   after the fresh memory), one fresh i64 site `e_i` per term, and
   `assume (e_i in D) implies φ(e_i, load M[key(e_i)])`. At the place of
   term `τ_i`: `assume e_i == τ_i`. For two dimensions, one pair
   `(e_i, e_j)` per ordered pair of terms.
4. **Conclusions.** A `sea.box.all` assert that the rule itself emits
   over the same cells (`cells.step`, `cells.exit`) cannot have its index
   pinned to a prophecy by an assume in its body: a box body admits no
   `sea.assume` ([BoxAll.md](BoxAll.md), "The body"). The pass lowers it
   itself, as `sea-lower-box-all` would: a fresh index `e_c`, made at the
   assumption point with its instance there like the `e_i`, and at the
   conclusion `assert (e_c in D) implies body(e_c)`. This is exact (assert
   polarity: the assert fails for some value of `e_c` iff the body fails
   at some index of D). A `sea.box.all` assert of the program's own, or one
   whose body reads `M` at its own index, keeps its form and counts as a
   range read.

   The instance is a branch, so
   that its load runs only for an index in the domain: `cond_br (e_i in
   D), ^inst, ^join`; `^inst: assume φ(e_i, load M[key(e_i)]); br ^join`
   (a `sea.select` would load at an index outside D too, and that load
   could be out of its object).

The prophecy form puts every instance's read of `M` at the point where `M`
is the current version, so the interpreter, which reads in place, replays
it exactly (an instance read after an update of `M` would read a later
version; [Memory.md](Memory.md), "In place"). The fresh sites `e_i` are
listed in the manifest (`instance_sites`).

The domain must lie in its object, or a cell of D outside it would be read
by an instance on a data memory: the pass asserts

    (N == 0) or (N ule (2^64 - 1) udiv w and sea.ptr.dereferenceable(c, w * N))

at the assumption point (`sea.instances.domain`), unless `M` is a shadow,
keyed or address-indexed memory (no bounds). The bound on N keeps `w * N`
from wrapping: with w = 4 and N = 2^62 + 1 the product wraps to 4, the
check passes, and entries k and k + 2^62 share cells, which breaks I-c's
condition 1.

For the equality form of use 6 (`φ = (v == f(t))`) on a root memory, a
second construction is exact and needs no instances: replace the root
and the assumption by `sea.box.set` of `f` on the root, which has the
same memories (inside the box `f`, outside it the root's nondet cells).
It applies only when the assumption dominates every use of the root, no
op reads the root before the assumption, and the set is placed at the
assumption (its result replaces the root in every later use). A sat with
N above 2^20 cells does not replay (`vc.replay-impossible`, the
interpreter's box.set limit).
It applies where `sea.box.set` is one term (byte data and shadow memories
under `--seam`); on a keyed data memory it is expanded or refused today,
so the instances serve there (open question Q22). Condition 3 of I-c
holds for the equality form with the witness `f` itself.

### 5.3 Theorems

Status in sea-bed: both theorems are proved at the level of memories,
`allCells_sound` and `allCells_complete` (`AllCells`, `Instances` over a
view `get : M → C → V` of the cells), with `boxAll1_pure` (a
one-dimension `sea.box.all` with a pure body is the conjunction over its
cells); `complete_needs_sat` and `complete_needs_cover` show that
conditions 2 and 3 below cannot be dropped. The free-memory premise
(`hfree`) is proved for every cell form the first implementation uses:

- keyed cells of any width, `kmem_cell_free`, and keyed entries of w
  cells at stride w, `kmem_entry_free`, with no premises;
- w-byte entries at stride w of the byte memory `Mem`, `mem_entry_free`,
  over the load view `loadView` (what a load of the entry returns,
  `run'_load`); it needs `w > 0` and `w * N ≤ 2^64`, which
  `entries_of_guard` derives from the domain assert of 5.2. It needs no
  premise about pointer pieces, because the load view includes them;
- one-byte cells over the plain byte view, `mem_byte_free`, with no
  premises: it keeps the pointer pieces and the marks. The plain byte
  view equals what a load returns only where there are no pointer pieces
  (`loadView_of_noPtr`); elsewhere the load view serves.

These proofs are in sea-bed:
[`SeaBed/Shallow/LoopWrite.lean`](https://github.com/seahorn/sea-bed/blob/main/SeaBed/Shallow/LoopWrite.lean),
[`SeaBed/Shallow/LoopWriteMask.lean`](https://github.com/seahorn/sea-bed/blob/main/SeaBed/Shallow/LoopWriteMask.lean)
(Lemma E, `tile_effect`, and its forms)
and
[`SeaBed/Shallow/LoopWriteMulti.lean`](https://github.com/seahorn/sea-bed/blob/main/SeaBed/Shallow/LoopWriteMulti.lean);
the program-wide fact behind `hclean` (no pointer store, so no memory a
run reaches holds a pointer piece) in
[`SeaBed/Deep/NoPtr.lean`](https://github.com/seahorn/sea-bed/blob/main/SeaBed/Deep/NoPtr.lean),
an instance of the invariant of
[`SeaBed/Deep/Invariant.lean`](https://github.com/seahorn/sea-bed/blob/main/SeaBed/Deep/Invariant.lean);
the first two are described in the manual section
["Loops that write memory"](https://seahorn.github.io/sea-bed/) of the
Shallow chapter.
Still pending: that a `sea.box.all` whose body loads is `AllCells` over
`loadView` (`boxAll1_pure` covers pure bodies only), and the
program-level forms stated here (prophecy sites, oracles, `Refines`).
Address-indexed memories (`!sea.addr` index), keyed or exact, are covered
by the same free-memory premise in the shallow model
(`SeaBed/Shallow/AMem.lean`, 5.3).

**Theorem I (soundness of instantiation).** Let `φ : BitVec 64 → Bool` be
total (the instance body cannot fail: integer ops on loaded values whose
cells are in the object), `D` a box, and

    pΦ := do assume (∀ k ∈ D, φ k); rest
    pT := do es ← fresh sites Ds; assume (∀ i, es i ∈ D → φ (es i)); restT es

where `restT es` is `rest` with `assume (es i = τ_i)` at the place of term
`τ_i`. Hypothesis (the prophecy is possible): for every run of `rest` on
oracle `o` that is not blocked there is an assignment of the sites `Ds`
on which `restT` has the same run, namely `es i :=` the value of `τ_i` (or
any value where `τ_i` is not evaluated). Conclusion:

    Sea.Refines Ds pΦ pT,  hence  Sea.Safe pT → Sea.Safe pΦ.

Proof: a run of `pΦ` passes `∀ k ∈ D, φ k`, so it passes every instance;
the prophecy values make every `assume (es i = τ_i)` true. What is lost
is only blocking: `pT` keeps runs that `pΦ` blocks.

So a proof under the instances is a proof under the universal. A
counterexample under the instances is a run of `pT`, replayed exactly; it
is a run of `pΦ` only when the instances suffice:

**Theorem I-c (when a counterexample is real).** Let `ρ` be a violating
run of `pT` on oracle `o`. If

1. *per entry*: `φ k = θ k (cells of entry k in M)` for an integer
   function θ, where the entry of index k reads only its own cells of `M`
   (and values fixed before the assumption) and the entries of distinct
   indices share no cell. Any cell type, one or two dimensions and entries
   of w bytes satisfy this when they do not overlap;
2. *reads covered*, in two parts (`hdep` and `hcov` of
   `allCells_complete`): the rest of the run depends on `M` only through a
   set `Rd` of cells (plus what the memory model keeps, pointer pieces and
   marks); and every cell of `Rd` in the domain belongs to an instance, an
   `es i` of a load or an `e_c` of a conclusion. The pass decides a
   sufficient form of this on the syntax: every load of the chain has a
   term (its pointer is chained from `c`, it executes at most once in a
   run, and the assumption dominates it or it dominates the assumption),
   and there is no range read (a `sea.memmove` source, a `sea.box.all`
   body indexed by its own index, a load through another pointer that may
   alias). A load that may execute more than once (in a loop that is not
   summarized, a CFG cycle) is refused, `instances.load-in-loop` (5.2); a
   load in a box body is a range read. For w-byte entries, the terms of
   a load cover every entry of the domain it touches by the straddle
   fact, checked at 64 bits for entries of at most 8 bytes and loads of
   at most 16 (5.6; outside that table, `straddle-unchecked`). Anything
   else is labelled incomplete;
3. *entries satisfiable where not instantiated*: `∀ k ∈ D, k ∉ {es i} →
   ∃ v, θ k v`;
4. *free memory*: `M` is chosen cell by cell by the oracle at keys no
   other op reads: the root `sea.mem.nondet` with no update before the
   assumption, the summarized iteration's fresh memory, or the cells of a
   `sea.memhavoc` of the domain;

then `pΦ` has a violating run: change, in `o`, the cells `key k` of `M`
with `k ∈ D` and `k ∉ {es i}` to witnesses of (3). The run does not read
them (2), the instances are unchanged (1), and now every entry holds.

Conditions (1), (2) and (4) are decided by the pass on the syntax, (2)
by the sufficient form above.

Out of the theorem: a cross-cell property, whose entries share cells,
such as injectivity of a table, `∀ t ≠ u, idx[t] ≠ idx[u]` (entry (t, u)
reads the cells of t and of u). Its instances are
sound (Theorem I holds for any φ), but a counterexample can be spurious
for a reason no instance shows: an i8 table of n = 300 entries has no
injective content at all (pigeonhole), yet two representatives can take
two different values and the pair program is sat. Such a precondition is
always labelled `incomplete`.

Condition (3) is a ∀∃ statement. It is discharged by a separate check only
when the side file defines a witness function (a witness at every index of
the domain is more than (3) asks, and is what a query can check): it
takes every value θ uses besides the entry (the index k and the integers
fixed before the assumption) and returns the entry's type, `(..., k: i64)
-> iW` for a cell of W bits, or one result per cell of a w-byte entry.
It is named `@<p>.cells.<name>.witness` for the cells rule and
`@<p>.pre.<name>.witness` for a precondition (`<name>` from the
assumption's location). The pass asserts `θ(k, witness(k))` at one
arbitrary k in D (an integer query, `sea.instances.witness`). Without a
witness the counterexample is labelled possibly spurious.

Several preconditions on one memory: each is instantiated, and
condition 3 must hold for their conjunction (`T[e] < 5` and `T[e] > 10`
are each satisfiable, together not). The program is labelled complete
only when one witness function satisfies all of them at one arbitrary k;
otherwise incomplete.

The manifest labels each obligation program `instances: complete` when (1),
(2), (4) hold, (3) is discharged by the witness obligation (its role in
the same program; for several preconditions on one memory, one witness
for all), and, for entries of a byte data memory, the domain assert of
5.2 holds (the guard `hfree` needs); `instances: incomplete` with the
reasons otherwise. One-byte and w-byte entries of a pointer-indexed byte
memory, and the cells and entries of the address-indexed memories the pass
takes (`!sea.addr<64>` index, keyed or exact), have their free-memory
premise proved (5.3).
The manifest records the basis of a taken entry: `sea-bed` for every form.
An unsat is a proof either way; a sat of an incomplete program is a run of
the obligation program and possibly not one of the program with the
universal. The pass does not refuse an incomplete program (open question
Q9).

### 5.4 The cells rule

Input: a loop as for footprint, base `b`, and declarations

    @<p>.loop.<h>.cells.dom    : (input integers...) -> i64             -- N: the domain is b + [0, N)
    @<p>.loop.<h>.cells.inv    : (state integers..., input integers..., k: i64, v: i8) -> i1
    @<p>.loop.<h>.cells.post.<j> : (input integers..., exit integers..., k: i64, v: i8) -> i1

The invariant of the loop becomes `Inv'(s) := Inv(ŝ) ∧ ∀ k < N,
θ(ŝ, k, m[b + k])`. Obligations, all in the summarized program of `P'`:

- footprint `within` with the declared footprint `Tile b 0 N` (the loop
  writes only in the domain);
- Init: `assert box.all (k) = (0) to (N) { θ(ŝ0, k, load m0[b + k]) }`
  before the loop (`sea.cells.init`), an ordinary assert, lowered by
  `sea-vc` (a precondition on `m0` is refused for now, Q14);
- Step: at the head of the summarized iteration, the instances of θ over
  the fresh memory (5.2); at `loop.next s'`: `assert box.all (k) = (0) to
  (N) { θ(ŝ', k, load m'[b + k]) }` (`sea.cells.step`), which the pass
  lowers itself at a prophecy index `e_c` with its instance at the head
  (5.2, item 4);
- Exit j: `assert box.all (k) { θ_post_j(x, v, k, load m[b + k]) }`
  (`sea.cells.exit`), lowered the same way, and the exit memory becomes
  `sea.memhavoc m0[b], N` followed by the instances of `θ_post_j` over the
  havocked memory at the representatives of the code after the loop.

**Theorem C (cells).** Pending in sea-bed. This is `Sea.summaryPost_refines` of sea-bed with
the invariant `inv' x s := inv x s ∧ (∀ k < N x, θ x (ints s) k ((mem
s).byte b.obj (b.off + k))) ∧ Clean (mem s)`, whose havoc
(`sea.mem.nondet`) reaches every state of `inv'`
(`HavocsFromPost`), plus Theorem I for each instantiated assume. No new
loop theorem: a quantified invariant is an invariant like any other in
sea-bed; what is new is checking its obligations with instances. The exit
havoc reaches the loop's exit memory because the loop writes only in the
domain (within) and `memhavoc` of the domain produces every byte content
there.

Example (section 1): `a[2 * i] = 1`, `θ(i, k, v) = (k ult 2 * i and k
urem 2 == 0) implies v == 1`, `N = 2 * n`. Step: the conclusion's index
`k*` is a representative; if the iteration writes `k*` (`k* = 2 * i`) the
value is 1, else the instance at `k*` gives `θ(i, k*, m[k*])` and the
cell is unchanged. This is the case split of PCMC's Consecution and
Non-Interference, done by the solver.

### 5.5 Scope

The instantiated form is made by a transformation, never by `sea-vc`, in
two places:

- in obligation programs that `sea-summarize-loops` writes for a rule, at
  assumption points the rule defines (the cells rule, and preconditions of
  a rule loop's `ins` memory);
- for a precondition on an input memory anywhere in a program (uses 6 to
  8), by a pass `sea-instantiate-assumes` with the two-stage contract:
  `manifest=<file>` is required, the output is a plain program and the
  manifest records, per assumption, the instance sites and `status:
  complete|incomplete` with the reasons (5.3). Theorem I is a statement
  about any program: nothing in it is specific to loops. Theorem I-c's
  condition 4 (free memory) holds for a root `sea.mem.nondet` with no
  update before the assumption, which is the precondition shape the pass
  accepts. Its refusals: `instances.load-in-loop`, `instances.box-shape`
(5.2), `instances.written-memory` (below).

The pass (and `sea-summarize-loops`, for `ins` memories) takes a
`sea.box.all` assume as a precondition only when its claim has one use,
that `sea.assume`, its body reads no memory but one memory `T` at the
cells of its own index (`key(t)` as in 5.1), and `T` is a root
`sea.mem.nondet` or an `ins` memory with no update between that root and
the assumption. It then removes the assumption and puts the instances in
its place. Any other `sea.box.all` assume stays and is refused by `sea-vc`
as today (`box-all.use-assume`): `sea-vc` alone still answers exactly, and
an instantiated program is a different program whose sat the client reads
with the manifest's label. A precondition on a memory that has been
written (Q14) is refused by the pass, `instances.written-memory`.

sea-run evaluates a `sea.box.all` assume of the input program fully (it
iterates the box), so the source program keeps its golden semantics; the
replay of a sat of the instantiated program runs that program, whose
instances are ordinary assumes.

### 5.6 sea-instantiate-assumes

Implemented: `lib/Transforms/InstantiateAssumes.cpp`,
`include/sea/Transforms/InstantiateAssumes.h`. A module pass:

    sea-opt --mlir-print-debuginfo \
      --sea-instantiate-assumes='manifest=<file>' in.mlir -o inst.mlir

- `manifest=<file>` is required (`instances.manifest-missing`); `-` is
  stdout, shared with the printed module (give `-o`). The manifest names
  asserts and loads by their locations, so the module must be printed
  with `--mlir-print-debuginfo` or as bytecode
  (`instances.manifest-no-debuginfo`), as for `sea-summarize-loops`. A
  file that cannot be written is `instances.manifest-out`.
- No other option. The output is a plain program: `sea-vc` treats it as
  any program; its sat is a run of the instantiated program, replayed
  exactly, and the manifest says whether it is a run of the source.

What it takes: a `sea.box.all` whose claim has one use, a `sea.assume`;
lower bounds 0 and steps 1; a body that reads one memory version `T`,
only at the cells of its own index; `T` a root `sea.mem.nondet` whose
chain has no update that runs before the assumption; the assumption in
the program's region, in no CFG cycle. The memory forms of 5.2: byte
entries of w bytes on `!sea.mem<!sea.ptr<64>, i8>` (the body loads an
`i<8w>` at `ptr.add(c, w * t)`, written `t`, `mul t, w`, `shl t, log2 w`
or `ptr.index c [t] strides [w] offset 0`), keyed cells on
`!sea.mem<!sea.addr<64>, iC, keyed>` and one-cell entries of an exact
address-indexed memory of 64-bit addresses (the body loads one cell at
`addr.from_int(a + t)` or `addr.from_int(t)`). Anything else stays in
the program with a warning, and `sea-vc` refuses it as before
(`box-all.use-assume`):

| kind | why |
|---|---|
| `instances.claim-uses` | the claim has other uses than one `sea.assume` |
| `instances.box-shape` | a lower bound other than 0 or a step other than 1 |
| `instances.assume-in-loop` | the assumption may run more than once (a CFG cycle) |
| `instances.body-form` | the body reads no memory, two memories, another index than its own, entries of two widths, or the marks of a memory |
| `instances.memory-root` | the memory is not a `sea.mem.nondet` (a constant memory, a block argument) |
| `instances.memory-form` | another layout or index (word layouts, pointer-indexed keyed and shadow memories, other widths) |
| `instances.written-memory` | an update of the chain runs before the assumption, or the body reads an updated version (Q14) |
| `instances.load-in-loop` | a load of the chain in a CFG cycle, or the memory passed to a `sea.loop` that is not summarized: one prophecy index pins one value |

Errors, not refusals (the pass fails):

| kind | why |
|---|---|
| `instances.witness-signature` | the witness function has another signature than the one above |
| `instances.manifest-missing` | no `manifest=` |
| `instances.manifest-no-debuginfo` | the program is printed without debug info, so the manifest cannot locate the boxes |
| `instances.manifest-out` | the manifest file cannot be written |

Terms. Every load of `T`'s chain (the versions that descend from `T` by
updates and branches), in program order. A load the assumption
dominates is pinned right before itself; a load that dominates the
assumption is pinned at the assumption point. Byte entries: the load's
pointer is a `ptr.add` / `ptr.index` chain from `c` (or from `c`'s
root, the offset of `c` subtracted), at offset τ; a load of w' bytes
gets one term per offset j in `{0, w, 2w, ... < w'} ∪ {w' - 1}`, the
entry `(τ + j) udiv w`. Every entry of the domain that the load
touches is one of them (the straddle fact: with `N ≤ (2^64 - 1) udiv w`,
`jj < w'` and `(τ + jj) udiv w < N`, `(τ + jj) udiv w` is `(τ + j) udiv
w` for some j in J). It is checked at 64 bits for the table w ≤ 8,
w' ≤ 16 by lemma modules (docs/design/Lemmas.md):
`utils/gen-straddle-lemmas.py` writes one per (w, w'), the guided proof
`@divmod_<w>`, `@shift_<w>_<w'>` (int-blasting), `@straddle_<w>_<w'>`,
and the gate `utils/check-straddle-lemmas.py` checks the table with
`sea-vc --split-asserts` (not in check-sea: with the pinned z3, a Debug
build and 4 jobs, the 128 pairs take about 8 minutes, all unsat; powers
of two under 2 s a pair, other w up to 45 s, most of it the shift
lemma). The lit test
`test/VC/straddle-lemmas.test` checks a few pairs at 16 bits and two
mutants of J. The table is `kStraddleMaxEntry` / `kStraddleMaxLoad` in
the pass and the gate's defaults; a load outside it keeps its terms
(sound) and labels the assumption incomplete, `straddle-unchecked`.
`utils/derive-instances.py` (straddle, indomain) is the cross-check at
small widths. Keyed and address
cells: a one-cell load at `addr.from_int(x)` has the term `x - a` (`y`
when x is `a + y`, `x` when the key is `from_int(t)`).

Labels. `complete` when every load of the chain has a term, nothing else
reads the chain's cells, the precondition has one dimension and no body
operand or bound computed from `T`, it is the only precondition on `T`,
and its witness is present (a sat at another assert is then a run of the
source once the `witness` and `domain` asserts are proved: manifest
`rests_on`); `incomplete` with the reasons otherwise:

| reason | |
|---|---|
| `cross-cell` | two dimensions (use 8): sound, out of Theorem I-c |
| `cross-cell-operand` | a body operand or bound computed from a load of `T`'s chain |
| `several-preconditions` | another precondition on `T` (no common witness is checked) |
| `range-read` | a `sea.memmove` source in the chain, a `sea.box.all` body that reads the chain (an assert's, or an assumption's that is not taken), a load of several cells of an address-indexed memory |
| `pointer-not-chained` | a load whose pointer is not chained from `c`'s root (it may alias an entry), or whose address is not an `addr.from_int` |
| `read-not-dominated` | a load that the assumption does not dominate and that does not dominate it |
| `other-read` | another op uses a version of the chain |
| `no-witness` | no witness function in the module |
| `witness-unsupported` | the body uses a value that is neither an integer nor a float (a pointer, an address), so no witness signature exists |
| `straddle-unchecked` | byte entries: a load of more than 16 bytes, or entries of more than 8 bytes, outside the table whose straddle fact is checked |

The free-memory premise of I-c (`hfree`), in sea-bed: one-byte cells of `Mem`
(`mem_byte_free`; the byte view equals the load view where the root has no
pointer pieces) and w-byte entries under `w * N <= 2^64`
(`mem_entry_free`; the domain assert's bound implies it) cover the byte
entries of a pointer-indexed memory: manifest `basis: sea-bed`.
`kmem_cell_free` and `kmem_entry_free` cover keyed cells of pointer- and
key-indexed memories. The address-indexed forms taken here (keyed
`!sea.mem<!sea.addr<64>, iC, keyed>` and exact `!sea.addr<64>`
memories, whose cells are i8) are covered by the module
[`SeaBed/Shallow/AMem.lean`](https://github.com/seahorn/sea-bed/blob/main/SeaBed/Shallow/AMem.lean)
(manual: <https://seahorn.github.io/sea-bed/>): `amem_cell_free` (no
premises; keyed cells of any width, bytes at width 8) and `amem_entry_free`
(entries of w cells at stride w; it needs `w * N ≤ 2^64`, and the entries
may wrap), over the load views `run'_akload`, `run'_aload` and
`run'_aload_one`. Manifest `basis: sea-bed` for these forms too.
Caveats: this is the shallow model only (the deep embedding does not read
`!sea.addr` yet); `sea.mem.nondet` on address memories, range ops,
pointers stored as cells and tracked updates are not modelled; and the
step that a nondet root ranges over every address memory holds by the
definition of nondet, not by a stated theorem.
A `sea.mem.nondet` root with no update before the assumption has no
pointer pieces.

Witness. The pass looks for `@<program>.pre.<tag>.witness` in the module
(`<tag>`: the box's `NameLoc` name, else `b<n>`, its position among the
program's box ops), a `sea.func` defined there or declared and defined
by a `--link` side file. Its signature: the values the body's claim uses
besides the entry and constants, in order of first use (integers and
floats; [FloatingPoint.md](FloatingPoint.md), "As implemented (passes)"), then
the index `k: i64`, returning the entry's type (`i<8w>` for byte
entries, the cell type otherwise). Another signature is error
`instances.witness-signature`. The pass asserts at a fresh index k (site
`instances.<tag>.witness`): `(k ult N) implies φ(k, witness(..., k))`,
named `sea.instances.witness`, so the witness obligation is an assert of
the same program (role `witness`). A sat at that assert says the
witness is wrong, nothing about the source. A sat at any other assert is a run of the source only once the `witness` and `domain` asserts are proved (e.g. their `--split-asserts` parts unsat); assumed in another part, the witness assert constrains nothing (k is fresh).

The rewrite, at the assumption point: the domain asserts (byte entries,
one per distinct upper bound N: `(N == 0) or (N ule (2^64 - 1) udiv w
and sea.ptr.dereferenceable(c, w * N))`, named `sea.instances.domain`),
the witness assert, one `sea.nondet "instances.<tag>.<i>"` per term
(fresh sites after every site of the program), the pins of the loads
that dominate the assumption, then one branch per term (one per ordered
pair of terms in two dimensions): `cond_br (e ult N), ^inst, ^join`,
`^inst: <body at e>; assume; br ^join`. The `sea.box.all` and its
assume are erased.

The manifest (JSON, keys sorted, readers must not depend on the order):

```json
{
  "format": "sea-instances-manifest",
  "programs": {
    "meta": {
      "assumptions": [
        {
          "asserts": [{"at_name": "sea.instances.witness", "role": "witness"}],
          "at": "in.mlir:6:10",
          "basis": "sea-bed",
          "dims": 1,
          "entry_type": "i64",
          "form": "keyed-cells",
          "index": 0,
          "instance_sites": [4],
          "memory": {"name": "T", "site": 0, "type": "!sea.mem<!sea.addr<64>, i64, keyed>"},
          "reasons": [],
          "rests_on": ["witness"],
          "status": "complete",
          "tag": "b0",
          "terms": [{"at": "in.mlir:18:8", "part": 0, "pinned": "load", "site": 4}],
          "witness": {"args": ["i64"], "name": "meta.pre.b0.witness", "present": true, "result": "i64"},
          "witness_site": 3
        }
      ]
    }
  },
  "version": 1
}
```

- `programs.<name>.assumptions`: every `sea.box.all` assumption of the
  program (a box whose claim reaches a `sea.assume`), in program order;
  `index` its position in that list, `tag` as above, `at` / `at_inlined`
  / `at_name` its location. The `domain` and `witness` asserts are
  located at the box, named by their role; a box located by a name
  without a position (`loc("tbl")` in bytecode input; text input gives
  it the box's position) gives them the position `tbl:0:0`, as the loop
  rules' asserts (section 6), so the manifest and sea-vc name them alike.
- `basis` (taken entries): `sea-bed`, as above; `rests_on`
  (complete entries): the roles of the asserts the label rests on
  (`domain`, `witness`): a sat elsewhere is a run of the source only once
  they are proved.
- `status`: `complete`, `incomplete` (with `reasons`, sorted) or
  `refused` (with `refusal`, the warning kind; a refused entry has only
  `index`, `tag`, the location, `status` and `refusal`).
- `memory`: the root's site, name and type; `form`: `byte-entries`,
  `keyed-cells` or `address-cells`; `entry_type`; `entry_bytes` (byte
  entries); `dims`.
- `instance_sites`: the prophecy sites, one per term; `terms`: per term,
  its `site`, the load's location, `part` (the byte offset j of a
  straddling load) and `pinned` (`load` or `assumption`).
- `asserts`: the asserts the pass adds, `role` `domain` or `witness`,
  named by location as `assert-op` prints them.
- `witness` (one dimension): the expected name and signature and whether
  the module has it; `witness_site`, the index of its assert, when it
  does.

The summarized loop (use 7). The pass reads the program as it is: on
the obligation program of `sea-summarize-loops{strip-markers}`, the
summarized iteration's body is in the program's region and runs once, and
its loads of an `ins` memory are loads of the root. So

    sea-opt --mlir-print-debuginfo \
      --sea-summarize-loops='strip-markers=true manifest=sum.json' in.mlir -o obl.mlir
    sea-opt --mlir-print-debuginfo \
      --sea-instantiate-assumes='manifest=inst.json' obl.mlir -o inst.mlir

gives the precondition on the `ins` memory its instances in the
iteration program (`test/VC/instantiate-assumes-loop.mlir`). Theorem I is
a statement about any program, so the composition is sound; the two
manifests are read together. `sea-summarize-loops` does not call the
code itself; `instantiateAssumes(ProgramOp, InstantiateOptions)` is the
entry point it would call.

## 6. Composition with the summaries stage

Options of `sea-summarize-loops` (all need `strip-markers=true
manifest=<file>` and block ids):

- `footprint=<h>,...`, `distinct=<h>,...`, `effect=<h>|<h1>+<h2>,...`,
  `pair=<h>|<h1>+<h2>,...`, later `cells=<h>,...`: the rules per loop
  (several heads joined by `+` name loops in program order);
- `instrument-only=true`: write `P'` (the input with the rules' asserts
  and declarations, and the write-once claims of `pair` loops), no
  summarization; for the client's bounded runs;
- `generate=inv|inv-post` as today, for the summaries the rules need.

Preconditions on input memories outside loops go through their own pass
(5.5, Q21), before or without `sea-summarize-loops`:

    sea-opt --sea-instantiate-assumes='manifest=i.json' in.mlir -o inst.mlir
    sea-vc --lower --seam inst.mlir            # a sat is read with i.json's label

Pipeline:

    sea-opt --mlir-print-debuginfo --sea-stamp-block-ids \
      --sea-summarize-loops='generate=inv-post effect=1 pair=1 strip-markers=true manifest=m.json' \
      in.mlir -o obl.mlir
    sea-vc --link=defs.mlir --lower --seam --program=fill obl.mlir             # summary, within, value, tile, count; the rest on the box.set
    sea-vc --link=defs.mlir --lower --seam --check-inb --program=fill obl.mlir # A-INB of that program, the box.set range included
    sea-vc --link=defs.mlir --lower --seam --program=fill.pair.1 obl.mlir      # pair
    sea-opt ... --sea-summarize-loops='effect=1 pair=1 instrument-only=true manifest=c.json' in.mlir -o claims.mlir
    sea-vc --link=defs.mlir --lower --unroll=4 --unroll-check-cuts claims.mlir # the client's classification

Order inside the pass: refusals; `loopWrites`; declarations; the
instrumentation of the loop (`P'`); then the summarization of `P'` (the
asserts become the summarized iteration's, role-tagged); the effect's exit
replacement; the pair programs (cloned from `P'` before summarization);
the instances of section 5; stripping; the manifest. Fresh sites are
numbered after every site of the program, in that order, as today.

Manifest additions (version 2; readers of version 1 fields unchanged):

- per loop: `rules: [{rule, status, refusal?, rests_on?}]` (every
  applied rule but the pair has `rests_on`, section 4.5); `writes: {memory: <state
  index>, memory_by: option|writes, other_written: [<state index>...],
  base: <ins index>, updates: [{at, op, offset_sources,
  length_sources}]}` (section 3, "Offsets of any source"; also for a
  loop in a rule over two loops only);
  `memory_by` says how the claimed memory was chosen (`option`: the
  `<head>@<k>` claim; `writes`: the one written memory), `other_written`
  lists the other written memory components (section 3, "The claimed
  memory");
- `functions`: the generated declarations, with signatures, as for
  `generate=` (roles `fp.lo`, `fp.len`, `effect.value`, `effect.count`,
  `rank`, `tile.lo`, `tile.len`, `trips`, `cells.*`);
- assert roles: `within`, `distinct`, `value`, `tile`, `count`, `rank`,
  `nowrap` (shadow written memories, section 4.5),
  `rank.init`, `rank.step`, `adjacent`, `trips`, `once`
  (instrument-only), `pair`, `cells.init`, `cells.step`, `cells.exit`,
  `instances.domain`, `instances.witness`, next to `init`, `step`, `exit`,
  `body`;
- assert locations: as for the summaries (PureLoops.md), each rule assert
  is located at its write or step, named by the rule (`at_name`
  `sea.loop.within`, ...). A write whose location is a name without a
  file position (`loc("store.h0.p0")`) gives its asserts the position
  `store.h0.p0:0:0` (`at`; sea-vc reports the same), so the asserts of
  writes with distinct names are distinct; writes that share a name and
  have no position stay ambiguous (`summarize.manifest-ambiguous`);
- per exit of an effect loop: `effect_value`, the index of the exit value
  the box.set replaces (it gets no fresh site);
- per pair program: `kind: pair`, `loops: [{program, head}]`,
  `asserts` (role `pair`), `iteration_sites: {body: [...], a: [...], b:
  [...]}`, `fresh_sites: {a: [...], b: [...]}`, `prefix_loops` (the
  entries of the loops the prefix summarizes), and `rests_on: [{program,
  asserts: all, assumed, dropped}, {program, check: check-inb}]` (each
  `check-inb` entry only for a program that accesses a data memory,
  section 4.5): the
  iteration program of each loop of the pair (the program `@<p>` of the
  module), every assert of it, since the pair program assumes each of
  them (section 4.3), with the locations of the asserts the pair program
  turned into assumes (`assumed`) or dropped (`dropped`: box.all
  conditions), so a client can check that each is proved there; the
  updates' range check (`--check-inb` of `@<p>`), the no-wrap premise of
  the marks; and the pair program's own A-INB premise under `--seam`
  (`{program: <p>.pair.<h>, check: check-inb}`: `sea-vc --seam
  --ackermannize=off --check-inb --program=<p>.pair.<h>`). A pair
  program's entry reuses the key `loops` with another shape (`{program,
  head}`, not summary records): a reader checks `kind` first. A pair of
  loops lists both in `loops` and adds `iteration_sites.body_b` (L2's
  sites, aligned with `b`; `body` are L1's); its loops' `rules` entries
  carry `heads: [h1, h2]`;
- per program with instances: `instances: {status: complete|incomplete,
  reasons: [...]}`, `instance_sites`.

The client's reading: an effect or footprint program's unsat proves its
obligations and the program's own asserts (Theorems F, E); a pair
program's unsat proves disjointness only together with an unsat of every
program in its `rests_on` (Theorems P, P2); every unsat rests on the premises `sea-vc` reports for
that program (A-INB under `--seam`, discharged by `--check-inb` of the same
program). A sat is a run of the obligation program; whether it is one of
the source is the client's question (rerun `P'` unrolled).

## 7. Relation to the PCMC rule

The rules are a loop-shaped instance of parameterized compositional model
checking (PCMC, Namjoshi and Trefler), in the form Wesley et al. give for
smart contracts: S. Wesley, M. Christakis, J. A. Navas, R. Trefler,
V. Wüstholz, A. Gurfinkel, "Compositional Verification of Smart Contracts
Through Communication Abstraction", SAS 2021 (extended version: CoRR
abs/2107.08583); and A. S. Wesley, "Smart Contract Analysis Through
Communication Abstractions", MMath thesis, University of Waterloo, 2021,
the source of the transactional view and the harness details used below
(its local bundle differs from the paper's). Their setting is a synchronized control-user network
(SCUN): one control process and N users, each user with its own state,
synchronizing only with control. The rule finds an inductive invariant
θ_C over control states and an interference invariant θ_U over pairs
(control state, user state):

- Initialization: `c0 ∈ θ_C` and `(c0, u0) ∈ θ_U`;
- Consecution: a step of user u from `c ∈ θ_C`, `(c, u) ∈ θ_U` lands in
  θ_C and θ_U (for the acting user), and a control step keeps `(c', u) ∈
  θ_U`;
- Non-Interference: if `(c, u), (c, v) ∈ θ_U`, `u ≠ v`, and u steps to
  `(c', u')`, then `(c', v) ∈ θ_U`.

Then a property of every k users that follows from θ_C and θ_U holds for
every N. The harness checks it with a few representative users: one
acting, one "arbitrary user under interference", the others abstracted by
θ_U (choose new values for every map entry, assume they satisfy θ_U).
The transactional view is the set of users a transaction touches, and a
locality theorem says a transaction changes no user outside its view.

| PCMC (smart contracts) | loop rules |
|---|---|
| control state c | the loop's integer state ŝ and the inputs x |
| users, one map entry each | cells of the written memory |
| a transaction | one iteration |
| θ_C, the inductive invariant | Inv |
| θ_U, the interference invariant | `θ(ŝ, k, m[k])` of the cells rule; assumed for all cells as a `sea.box.all`, instantiated (section 5) |
| the transactional view (participants) | the iteration's read and write cells |
| locality (no change outside the view) | footprint `within` (Theorem F): a premise checked per write, not a structural fact |
| acting user, representative users | the arbitrary iteration and the cells it reads and writes |
| the arbitrary user under interference | the conclusion's arbitrary cell k* of `cells.step` |
| Non-Interference over pairs u ≠ v | `cells.step` at a cell the iteration does not write: the arbitrary cell k* keeps θ when the control state moves from ŝ to ŝ' |
| (a sufficient condition for it) | `pair`: iterations a ≠ b write disjoint cells (Theorem P), so an iteration never writes a cell another iteration wrote |
| the harness's "apply interference" | the summarized iteration's fresh memory with θ assumed at the representatives |

Where the loop setting differs, and what that decides:

1. **Arithmetic indices, not nominal addresses.** Contract addresses are
   compared only for equality, and the paper's symmetry argument
   (permutations of addresses, data and name equivalence, balance
   relations) rests on that. Cells are offsets with order and arithmetic
   (`lo = 128 * i`, `k < 2 * i`). No symmetry, no renaming, no
   compositional cutoff carries over. The rules use universal
   instantiation instead (Theorems I, I-c): an arbitrary index is a Skolem
   constant, sound without any symmetry.
2. **One loop, ordered iterations.** A contract runs an unbounded
   sequence of arbitrary transactions; a loop runs iterations of one body
   in order, numbered. The order gives the rank of `pair` (a < b) and the
   tiling of `effect` (a prefix `[lo0, lo(ŝ))`), and lets θ depend on the
   iteration through ŝ (`k < 2 * i`). An unbounded number of iterations is
   handled by the summary's induction (sea-bed's `loopSafe_of_inductive`,
   `summaryPost_refines`).
3. **Footprints are ranges.** A transaction has a fixed, small number of
   participants; an iteration may write a range of symbolic length
   (`memset`). The conclusion over a range is a `sea.box.all` assert,
   which is exact at one arbitrary index; the instances cover single-cell
   reads only, and a range read loses completeness (I-c, condition 2).
4. **Locality is an obligation.** In the contract setting a transaction
   cannot touch a non-participant (participation is computed by a taint
   analysis). In a loop, any write may hit any cell; `within` and `pair`
   are the checks that make locality and non-interference hold.

What is reused as is: the shape of the rule (Initialization, Consecution,
Non-Interference) and the harness pattern (havoc every entry, assume θ_U
at the representatives, assert at an arbitrary entry). What is adapted and
proved here (and in sea-bed, section 8): the instantiation theorems I and
I-c, Lemma E and Theorems E, P, P2, F; Theorem C is sea-bed's existing
summary theorem with a quantified invariant. What is not used: symmetry
and balance relations, normalization, saturating network sizes,
compositional cutoffs, and aggregates (sums, counts over the map; the
count of an effect is `lo` at the exit, not an aggregate). The
Non-Interference premise is used in the form above, with its conclusion in
θ_U, the interference invariant.

## 8. Formalization in sea-bed

The theorems above are stated so that each is a Lean statement over
`SeaBed.Shallow`. The intent is to prove them in sea-bed before or
alongside the sea-mlir implementation (section 9, stage 1). What exists:

- `Sea.loop`, `LoopStep`, `Inductive`, `loopSafe_of_inductive`,
  `summaryPost`, `HavocsFromPost`, `summaryPost_refines`, `Refines`,
  `Refines.bind`, `Refines.safe`, `KeepsTable`, `Ignores`, `DependsOn`,
  contexts `[.iter n]` and `[.summary]` (`SeaBed.Shallow.Loop`,
  `SeaBed.Shallow.Monad`);
- `Mem`, `Ptr`, `NoPtr`, `writeBytes`, `memNondet` (`Memory`); `KMem`,
  keys (`KMem`); `Mem.setRun`, `Total.boxSet`, `Sea.boxSet` and their read
  lemmas (`BoxSet`); `boxAll1`, `boxAll2`, `boxTrips` (`Box`); the
  memset loop with `Clean` (`SeaBed.Examples.MemsetLoop`).

Proved, in sea-bed's modules `SeaBed.Shallow.LoopWrite` and
`SeaBed.Shallow.LoopWriteMulti` (standard axioms only, tests in
`SeaBed.Tests.LoopWrite` and `SeaBed.Tests.LoopWriteMulti`; links in 5.3):

- `Tile` and `Frame`; Lemma E (`tile_effect`, section 4.2), stated over
  `Sea.loop` directly, is in `SeaBed.Shallow.LoopWriteMask` (below);
- `loop_effect` (the disjointness form of the effect, Q6), with
  `summary_unique`, and `storeLoop_eq_boxSet` (an untracked byte-store
  loop is the untracked `Sea.boxSet`, at most 2^20 in-bound cells);
- `allCells_sound`, `allCells_complete`, `mem_byte_free`,
  `complete_needs_sat`, `complete_needs_cover`, `boxAll1_pure`
  (section 5.3, at the level of memories), and the free views
  `kmem_cell_free`, `kmem_entry_free`, `mem_entry_free` (over `loadView`,
  with `entries_of_guard` and `loadView_of_noPtr`);
- `two_loop_effect` (Theorem E-k for two loops, with `Painted`,
  `painted_loop`, `tiles2_union`, `tile_rebase`), its per-exit form
  `two_loop_effect_count` (with `painted_loop_count`, `loop_exit_post`),
  which the implementation follows, and `distinct_of_ghost`
  (Theorem D).
- in `SeaBed.Shallow.LoopWriteMask` (tests in
  `SeaBed.Tests.LoopWriteMask`): `MaskTile`, `MaskShadowTile`,
  `maskedValue` and `masked_tile_effect`, `masked_tile_effect_noPtr`,
  `masked_tile_effect_shadow` (Lemma E-m, section 4.2, "Masked tiles"),
  and as their instances with a mask that selects every offset
  `tile_effect` (Lemma E), `tile_effect_noPtr` and `tile_effect_shadow`.
- in `SeaBed.Deep.NoPtr`, over the deep embedding (tests in
  `SeaBed.Tests.DeepInvariant`): `Prog.reaches_noPtr` (a program
  without a pointer store, `Prog.noPtrOps`, has no pointer piece in any
  memory a run reaches), `Prog.loop_head_noPtr`, `Prog.loop_exit_noPtr`
  and `Prog.loopBody_reaches_noPtr` (the same per loop body,
  `Prog.noPtrOpsOn`), instances of `Prog.reaches_all`,
  `Prog.loopBody_step` and `Prog.loop_all` (`SeaBed.Deep.Invariant`).
  They discharge `hclean` with D8 (section 4.2); the instantiation of
  `tile_effect_noPtr` with a deep loop body is argued, not stated.

The iteration index. `Sea.loop` gives a body no iteration index:
iteration n runs under the context `[.iter n]`, which only the oracle
sees. A footprint as a function of the index therefore needs the index in
the state. `loop_effect` is stated for a counted form, state `(i, m)`,
iteration `i < N` running `step i m`, exit with `m` at `i = N`; and
`loopFrom_sim` transfers a real `sea.loop` to it when the non-memory part
of the state (counter, induction pointers, the exit test) is a function of
`i` and the loop exits at `i = N` and not before (`storeLoop_eq_counted`
does it for a loop with a 64-bit counter). Lemma E needs no counted form:
its tiles are functions of the state, through `lo` and `len`.

Write sets. Both effect forms need only changed-cell footprints (`Frame`),
not `WS`. `WS` is needed only by Theorems F, P and P2.

What the rules still need added:

1. `Head`: the state at the head of iteration n of a run, and the lemma
   that `inv` holds at every head under `hinit` and the "next keeps inv"
   half of `Inductive`.
2. A write set: `WS` of a run, the cells written by its memory updates,
   including same-value writes. Either a write-recording variant of the
   memory ops (each returns the written cells) or the ghost
   instrumentation of section 4.3 as the definition (a `KMem 1` of marks
   updated by each update). Theorems F, P, P2 need it. For P2, the premise
   over every normal end of A (`hpair2`) is the expected form; runs of A
   that end in an error need nothing, since no iteration of L2 follows.
3. Theorem E as a refinement of `summaryPost` with the guard-free exit
   memory, from `tile_effect` and `two_loop_effect`; a k-loop form of
   E-k (one `painted_loop` per loop), when a use has more than two loops.
4. Two disjoint summary contexts for the pair program (A and B read their
   sites at different keys): a second context entry, or `.summary` with an
   index.
5. Theorems I and I-c in the program form: prophecy sites, an assume per
   term, `Refines` over oracles; for I-c the cell-wise independence of
   `memNondet` (each cell is its own oracle key, so changing one cell's key
   changes only that cell), lifting the free views (`mem_byte_free`,
   `mem_entry_free`, `kmem_cell_free`, `kmem_entry_free`, already proved
   at the level of memories) to oracles; and that a `sea.box.all` whose
   body loads equals `AllCells` over `loadView` (`boxAll1_pure` covers
   pure bodies only).
6. `storeLoop_eq_boxSet` for out-of-bound cells (the set's range check
   against the stores' first failing access), and the keyed memories
   (`KMem`) with strides, for shadow and address-indexed written memories.
7. The read-only input memory of section 5.1 and the cells rule's exit
   havoc (`memhavoc` of the domain, `MemOps`) for Theorem C.

Open in the formal statements:

- a last-writer-wins form of the effect without `Pair` (overlapping
  footprints, the later iteration's value kept): not proved, no use yet;
- whether `WS` counts the cells of a run that ends in a violation (this
  note: yes, the writes before the violation);
- the 2^20 limit of `Sea.boxSet` (a `limit` violation in sea-bed, absent
  from the VC), Q10.

## 9. Staged plan

Each stage is a commit series with its tests; cheap gates per stage
(`check-sea`), the attestation at the top of the stack. Every new kind gets
a test that names it.

Stages 1 to 8 cover the uses of section 1.2 end to end: stage 3 the
universal preconditions (uses 6 to 8), independent of the loop stages and
of the stage-2 analysis; stages 2 and 4 to 8 the loops on byte data
memories (uses 1 to 3). Stage 9 and later are the rest of this note, each
started when a use needs it. Every VC test of stages 4 to 8 includes a public case shaped
like the use it serves: a flag memory cleared before the loop, i32
counters widened by `sext`, a straight-line body of constant-length
memsets of value 1 whose union is one tile per iteration, written out of
order, and a claim at an arbitrary byte after the loop (sizes reduced so
that the unrolled controls stay cheap).

1. **sea-bed: state and prove the rules**, before or alongside stages 2-8
   (sea-bed is its own repository); stage 3 can start on what is done
   (I and I-c at the level of memories). Done, published in sea-bed (links
   in 5.3): `Tile`, `Frame`, Lemma E (`tile_effect`), the disjointness form
   (`loop_effect`), `storeLoop_eq_boxSet`, Theorems I and I-c at the
   level of memories (`allCells_sound`, `allCells_complete`) with the free
   views of every first-stage cell form, Theorem E-k for two loops
   (`two_loop_effect`) and Theorem D (`distinct_of_ghost`). Next, in the
   order the uses need them: Theorems I and I-c in program form (prophecy
   sites, oracles) and a loading `sea.box.all` body as `AllCells` over
   `loadView`, for stage 3; `Head` and `WS`; Theorem E as a refinement
   of `summaryPost`; Theorems P and P2; Theorem F. Later: Theorem C as an
   instance of `summaryPost_refines`; `storeLoop_eq_boxSet` out of bounds;
   `KMem` strides. Each sea-mlir stage below links the sea-bed theorem it
   implements.
2. **`loopWrites`.** The analysis of section 3 (written memory, updates,
   base and offset terms), with its refusals, in
   `lib/Transforms/LoopWrites.cpp` and a header. Done: the analysis, the
   test pass `sea-test-loop-writes` (`loop-writes.*` lines on stderr in
   place of a log event), the tests below, and the derivation at widths
   1..8 (1..6 in lit; width 64 by the argument in the script). Tests:
   `test/Transforms/loop-writes.mlir` (a log event per loop: the written
   component, the updates and their offsets; a body of many memsets at
   offsets `step * sext(cell) + c_k`; one case per op kind; each refusal:
   two written memories, a tracked store, a pointer through a select, two
   `ins` bases, a strided set, a shadow memory, a second object written
   through a counter cell (use 4)). The within test derived with z3
   (`utils/derive-loop-within.py`, lit test at small widths).
3. **Instances of input-memory preconditions** (uses 6 to 8). The shared
   instantiation code (5.2, 5.3) and the pass `sea-instantiate-assumes`
   (5.5) with its manifest; `sea-summarize-loops` takes a precondition on
   an `ins` memory with the same code. Tests:
   `test/Transforms/instantiate-assumes.mlir` (the rewrite: prophecy
   sites, branch instances, the domain assert with its no-wrap bound;
   refusals: a body that reads a second memory, a written memory,
   `instances.written-memory`, a load of T in an unsummarized loop
   (`i = 0, 1` reading `T[i]`), `instances.load-in-loop`, a box from 1 or
   with step 2, `instances.box-shape`),
   `test/VC/instantiate-assumes.mlir`, one public case per use shape:
   a keyed i64 metadata memory keyed by element index with `T[e] == e
   udiv 4` over a symbolic `N`, a read at an arbitrary element (proved,
   labelled `complete`, basis sea-bed; with `f` off by one at the read, a
   replayed sat with the same label), and the same with a `sea.memmove`
   out of the memory (labelled incomplete, reason named); a keyed i32
   index table with `0 <= idx[j] < rows` read at two arbitrary rows
   (proved; a claim the contract does not give, a replayed sat, `complete`,
   basis sea-bed); two preconditions `T[e] < 5` and `T[e] > 10` on one
   memory and a claim that reads no cell of T (sat, but no run of the
   source exists: labelled incomplete, no common witness); `x := load T[0]` before `T[t] == x + 1` (labelled
   incomplete, cross-cell); a domain of i32 entries with `N = 2^62 + 1`
   fails `sea.instances.domain`; a byte data memory of i32 entries, stride 4, read in a
   summarized loop at `table[i]` (the claim in the body proved; an
   unaligned load counted as a read of two entries); the cross-cell
   distinct-rows contract at two rows (proved, labelled incomplete); a
   `sea.box.all` assume that the pass does not take, still refused by
   `sea-vc`, `box-all.use-assume`. The equality form as `sea.box.set` on a
   byte data root, if Q22 is decided that way.

   Status: implemented (section 5.6), with the tests above in
   `test/Transforms/instantiate-assumes*.mlir` and
   `test/VC/instantiate-assumes*.mlir`, a differential test against the
   cell-by-cell expansion (`instantiate-assumes-expand.mlir`) and the z3
   derivations (`utils/derive-instances.py`), and the straddle fact at 64
   bits as lemma modules with their gate (5.6). Not done: the equality form
   as `sea.box.set` (Q22 open), a common witness for several
   preconditions on one memory (they are labelled incomplete), and
   `sea-summarize-loops` calling the code itself: the summarized loop's
   case is the composition of the two passes (5.6).
4. **footprint and distinct.** The options, the declarations, the
   `within` and `distinct` asserts with the straight-line ghost D,
   `instrument-only`, the manifest version 2 (roles, functions, writes).
   Done: the options `footprint=`, `distinct=`, `instrument-only=`, the
   manifest version 2 (`rules`, `writes`, `functions` with roles `fp.lo` /
   `fp.len`, assert roles `within` / `distinct`), and the tests below.
   Tests: `test/Transforms/loop-rules-footprint.mlir` (the rewrite; each
   refusal, `summarize.pair-cfg` for writes in two blocks),
   `test/VC/loop-rules-footprint.test` (the use-1 shape proved for the
   trip counts its contract allows; a memset one tile too far fails
   `sea.loop.within` in the summarized program and, unrolled, in `P'` with
   a replayed run; one memset duplicated onto another's offset fails
   `sea.loop.distinct`; a memset of length 0 outside the footprint passes).
   The summarize oracle (`summarize-loops-random.test`) gains loops with
   memsets and stores, whose instrumented `P'` must keep the interpreter's
   runs of the original up to the new asserts.
5. **effect, one loop.** The obligations value, tile, count, the exit
   check, the box.set at the exit. Tests: `test/Transforms/loop-rules-effect.mlir`
   (the rewrite; `effect-exit-writes`; a second memory component, loop
   state since the claimed memory of section 3),
   `test/VC/loop-rules-effect.mlir`: the use-1 shape, coverage of an
   arbitrary byte after the loop proved under `--seam` with a symbolic
   count; with the contract weakened (the trip count may be below the
   claim's), the claim is a replayed sat of the effect program; mutants
   each failing its named obligation: a duplicated memset (value: the
   tile keeps a 0), a counter step short by one (tile, and the summary's
   step), an off-by-one count, a write outside the tile; `--check-inb` of
   the obligation program with a footprint past the object fails. Oracle:
   on sampled runs of the original whose obligations hold, the effect's
   box.set equals the loop's exit memory (a differential test next to
   `sea-summarize-loops-test`).

   Status: implemented (section 4.2, "Implemented, one loop"), with the
   tests above: `test/Transforms/loop-rules-effect.mlir`,
   `test/VC/loop-rules-effect.test` (the use-1 shape: proved under
   `--seam`, in bounds; the weakened contract a replayed sat at the
   claim; the mutants failing `sea.loop.value`, `sea.summary.step`,
   `sea.loop.tile`, `sea.loop.count` and `sea.loop.within`; a contract
   bound past the object failing `--check-inb`), the oracle
   `test/Transforms/loop-effect-random.test` (`sea-loop-effect-test`) and
   the derivations `utils/derive-loop-effect.py`
   (`test/Transforms/loop-effect-derive.test`). The first stage refused
   every update but a constant-length memset; integer stores and memsets
   of any length came after (`test/VC/loop-rules-effect-store.test`; the
   oracle draws both). Refused: other updates
   (`summarize.effect-write-op`) and an exit that passes no written memory
   (`summarize.effect-exit-memory`). Lemma E is `tile_effect`, proved in
   sea-bed (links in 5.3), and `tile_effect_noPtr` its form with no
   pointer piece in the memory.

   `P'` unrolled (`--unroll=9`) without `--seam` takes about 170 s of
   z3 solving, against 0.1 s under `--seam`. The cost is z3's array
   theory: the memory is an SMT array, each copy's memory a store chain
   at numeral addresses (the 256-byte clear, then 8 stores per memset),
   and the lowered box.all asserts of `sea.loop.value` read it at
   `a + nd` with `nd` symbolic. The `--smt2` query in the z3 binary
   (`-st`, 246 s): `array-ax2` 1.25 million, 89 thousand conflicts. The
   same query takes 3.7 s in Bitwuzla and 9.6 s in Yices. With
   `--mem=lambda`, where each read becomes an ite over the stores, sea-vc
   solves in 0.13 s.
   The VC tests run their unrolled checks under `--seam`.

   Under `--seam`, `P'` unrolled warns `vc.seam-out-of-object` for the
   four memsets of the last copy (`i = 8`, bytes 256 to 287 of the
   256-byte object). The check is path independent (SeaM.md, "The
   premises: assumed and reported"; docs/reference/limitations.md): that
   copy runs only if `n > 8`, which the contract excludes, and its only
   successor is the cut, which `--unroll-check-cuts` reports unreachable.
   `--check-inb --unroll-check-cuts` on the unrolled `P'` discharges
   A-INB for every run (`under=addr0-is-null`, without `unroll-bound`):
   `test/VC/loop-rules-effect.test`.
6. **rank and pair, same loop.** The rank obligation, the pair program with
   the straight-line ghost G, the write-once claim of `instrument-only`,
   `rests_on`, earlier summarized loops in the prefix (Q15). Tests:
   `test/Transforms/loop-rules-pair.mlir` (the program's shape),
   `test/VC/loop-rules-pair.mlir`: the use-1 shape proved; the second loop
   of the use-3 shape proved with the first loop in the prefix; an
   invariant that follows a short counter step makes tiles overlap: fails
   `sea.pair.disjoint`, and the write-once claim of `P'` unrolled gives a
   replayed double write; a store of an unchanged value still counts; a
   rank that does not grow fails `sea.loop.rank`; footprint and pair on a
   body that writes one byte past its tile: the pair program is unsat
   because copy A blocks at the assumed `within`, its manifest's `rests_on`
   names the iteration program, and that program fails `sea.loop.within`.

   Status: implemented (section 4.3, "Implemented, one loop"), with the
   tests above: `test/Transforms/loop-rules-pair.mlir` (P' with the rank
   and write-once claim, the pair program's shape, the manifest; the
   refusals `summarize.pair-cfg` for writes in two blocks, a rotated loop
   and a write that does not dominate a `loop.next`,
   `summarize.write-not-state` (lifted since: section 3, "Offsets of any
   source"), `summarize.pair-prefix-loop`,
   `summarize.rule-name-clash`, and a `+` list for another rule),
   `test/VC/loop-rules-pair.test` (use 1 with effect, distinct and pair:
   both programs proved, in bounds, the box.all asserts listed as
   dropped, P' unrolled with the write-once claim proved; use 3's second
   loop with the first summarized in the prefix; the mutants, each a
   replayed sat at its assert: a short step with an invariant that
   follows it at `sea.pair.disjoint` and, in P' unrolled, at
   `sea.loop.once`; a store of the byte's own value, likewise; a rank that
   does not grow at `sea.loop.rank`; footprint and pair on a write past
   the tile), and the oracle `test/Transforms/loop-pair-random.test`
   (`unittests/LoopPair`). Not proved in sea-bed: Theorem P (pending
   `WS` and `Head`, section 8). Open: Q8's exception (box.all asserts are
   dropped, not assumed) costs precision only; a pair program whose loop
   writes no memory has no assert.
7. **pair, two loops.** `pair=<h1>+<h2>`, `pair-operands`, `pair-chain`.
   Tests: the use-3 shape (halves, proved); the use-2 shape (the same loop
   twice: sat, confirmed by the write-once claim over both loops, a
   replayed double write); L1 writes `a[i]` in every iteration, the
   exiting one included, and L2 writes `a[n - 1]`: sat in the pair program
   (A's exit reaches B); an earlier loop without a summary in the prefix,
   `summarize.pair-prefix-loop`.

   Status: implemented (section 4.3, "Implemented, two loops"), with the
   tests above: `test/VC/loop-rules-pair2.test` (halves: the iteration
   program, the pair program and its `--check-inb` unsat, the write-once
   claim unrolled unsat; the same loop twice: a replayed sat at
   `sea.pair.disjoint` and, in P' unrolled, at `sea.loop.once`; L1 writing
   in its head, so its exiting iteration writes byte `8 n`, and L2
   writing it once: a replayed sat at each, which routing A's exit to
   `sea.unreachable` turns unsat; L2's invariant `n <= j <= 4` against
   L1's `i <= n`: sat at `sea.pair.disjoint`, which B assuming L1's
   invariant turns unsat; L2's counter continuing from L1's exit value:
   proved, and with L2 writing from index `n - 1`, a replayed sat in the
   pair program and in P'), `test/Transforms/loop-rules-pair2.mlir`
   (P' and the pair program's shapes, the manifest, three loops, and the
   refusals `pair-chain` (another memory, the order L2 before L1, a loop
   in between), `pair-operands`, `pair-cfg` (L1 writing in two blocks, or
   on a branch that joins before its `loop.next`;
   for the write-once claim: L2 not in L1's exit block, a loop in two
   pairs), `pair-prefix-loop`, `rule-head` (no summary, malformed and
   unmatched heads), `rule-name-clash`), and the oracle
   `test/Transforms/loop-pair2-random.test` (`unittests/LoopPair2`). Not
   proved in sea-bed: Theorem P2. Open: pair-chain refuses a pair across
   a loop in between; the write-once claim over a pair whose L2 is
   reached through a branch is refused.
8. **effect, several loops.** `effect=<h1>+<h2>`, exact rank, tile
   functions of r, adjacency, trip counts, `effect-loops-chain`. Tests: the
   use-3 shape, coverage of an arbitrary byte below `2 * half * n` and the
   count after both loops proved; the second loop's half shifted by one
   memset fails `sea.loop.adjacent`; different trip counts fail
   `sea.loop.trips`; a memory read between the loops,
   `summarize.effect-loops-chain`; the second loop's base at `a + 65536`,
   `summarize.effect-loops-base`.

   Status: implemented (section 4.2, "Implemented, two loops"), with
   `test/VC/loop-rules-effect2.test` (halves of 8-byte cells, n <= 7: the
   claim at an arbitrary byte, 1 below `8 n` and unchanged above, proved
   for every n, its `--check-inb` unsat, and unrolled past the bound;
   L2's halves one byte late, `sea.loop.adjacent`; a byte between L2's
   half and L1's next one, the second conjunct of `sea.loop.adjacent`; L2
   running one more iteration, `sea.loop.trips` after L2; L2 running one
   fewer than its trip count, `sea.loop.trips` at its exit; a wrong value,
   `sea.loop.value`; a memset past its tile, `sea.loop.within`; L2's rank
   starting at 1 while it skips the first round, `sea.loop.rank.init`; L1's rank
   stepping by 2, `sea.loop.rank.step`: each a
   replayed sat in the summarized program and in P' unrolled),
   `test/Transforms/loop-rules-effect2.mlir` (the shapes of both forms,
   the manifest, a rank shared with pair, and the refusals
   `effect-loops-chain` (a load between the loops), `effect-loops-base`
   (`a + 65536`), `effect-loops-inputs`, `pair-operands` (L2's counter from
   L1's exit), `effect-exit-writes`, `effect-loops-count`, `rule-head`
   (two effects on a loop, malformed and unmatched heads, no summary),
   `rule-name-clash`), `test/Transforms/loop-effect2-derive.test`, and the
   oracle `test/Transforms/loop-effect2-random.test`
   (`unittests/LoopEffect2`). Differences from the statement in 4.2,
   taken from the Lean statement: the rank step's no-wrap conjunct, the
   trip counts per loop with their equality after L2, the same inputs.
9. **Shadow written memories** (use 5). Status: implemented (section
   4.5): the fresh shadow memory, `sea.mem.nondet ... shadow`
   (ShadowMemories.md, section 11), for the summary's havoc and the pair
   program's fresh states; footprint, distinct, effect (one and two
   loops), pair (one and two loops) and instrument-only on a
   pointer-indexed shadow written memory, within over keys, the tiles'
   no-wrap asserted (`sea.loop.nowrap`), a program's `--check-inb` in
   `rests_on` only when it accesses a data memory. The box.set with a
   symbolic count is one term under `--seam` and `--mem=lambda`. Tests:
   the use-1 and use-3 shapes with the flag memory as a shadow memory
   (section 4.5).
10. **The cells rule** (5.4), and instances in rule obligation programs
   beyond `ins` preconditions. Tests: the stride-2 loop proved; a θ that
   is not preserved for a non-written cell fails `sea.cells.step` at the
   representative cell; the scatter of section 1.1 with the injectivity
   precondition in its pair program (proved, labelled incomplete).
11. **Widen with uses**, each its own stage: threading of G and D through a
   CFG (Q11); `covered` (the declared footprint is written whole; the
   effect's value obligation already implies it for a value other than the
   initial content); a read set and read/write interference across
   iterations; a counter in a memory cell (use 4: loads in Inv, or the
   cells rule over a footprint of two objects); several claimed memories
   in one loop (one written memory with the others as loop state:
   section 3, "The claimed memory");
   single-loop footprints of several ranges; a masked effect over two
   loops; the
   disjointness form of the effect (Q6); address-indexed written memories;
   an exiting iteration that writes.

## 10. Open decisions

Q1. Packaging: options of `sea-summarize-loops` (recommended: it owns the
summary, the declarations, fresh-site numbering, the manifest and the
two-stage contract, and effect changes its exit) or a separate pass (it
would have to trust that the summary pass ran with the same claims, or
re-derive them).

Q2. Two stages only. Recommendation: the rules exist only with
`strip-markers=true manifest=`; `sea-vc --summarize-loops` does not get
them, so `sea-vc` keeps no summary knowledge beyond today's.

Q3. Rank: a user function that grows strictly (recommended; one obligation,
no initial value, a state component in the usual case) or a ghost
iteration counter the pass adds to the state (no declaration, but Inv must
relate it to the state anyway, and the generated signatures change). The
uses declare a rank (`sext(i)`) and check it from 0 by steps of 1, so the
user function serves them. Strict growth is enough for pair; the effect
over several loops needs exact numbering (`rank.init`, `rank.step`, stage
8), which the same function gives.

Q4. Pair compares written cells (recommended; the ghost G, exact for
"no cell written twice") or changed cells (no ghost, but a write of an
unchanged value would not count).

Q5. Footprint declaration: one contiguous range on the inferred base
(recommended first; integer obligations, no ghost) or a membership
predicate over offsets (covers strides and pitches; needs the offset of a
cell in its object, which a pointer of another object does not have).

Q6. Effect premise. Both forms are proved in sea-bed.

- Tiling and value (this note, `tile_effect`; its only memory premise besides the
  frame is that the tile written at next holds no pointer pieces): no premise about what the body
  reads; the value is checked on the memory each continuing iteration ends
  with. A loop whose values depend on earlier writes (a prefix sum) fails
  the value obligation: incomplete, not unsound. The tiles are one
  ascending contiguous run and the value is a function of the offset.
- Disjointness (`loop_effect`, over the counted form of section 8): the
  memory after the loop is, on the footprint of each iteration j, what j
  writes when run on the initial memory `m0`, and `m0` elsewhere. Its
  premises: `Footprint` (iteration i writes only its footprint W i),
  `Pair` (footprints of distinct iterations are disjoint), `NoReadEarlier`
  (from any memory that agrees with `m0` off the footprints of the earlier
  iterations, iteration i has the same outcome and writes the same values
  on W i; the outcome includes asserts, assumes and access checks),
  `KeepsTable` (no allocation in the body), and a trip count fixed before
  the loop. Without `NoReadEarlier` it is false: the copy loop `A[i + 1]
  := A[i]` gives all zeros (or all `A[0]`), not a shift. In exchange it
  allows scattered and strided footprints and values that depend on `m0`
  or on the oracle, which have no `sea.box.set` form.

Recommendation: tiling first (all premises are obligations of one
iteration, already present), for one loop and for several loops with
interleaved tiles (Theorem E-k, the written-set form of `tile_effect`), which
covers the uses' non-contiguous per-loop tiles without the disjointness
form. No current use has a value from `m0` or the oracle; the
disjointness form stays a possible later rule. Its `NoReadEarlier` is a
relational obligation (two runs of one iteration on memories that differ
on earlier footprints), a pair program of a new shape.

Q7. Refusals: errors for explicitly requested rules (recommended) or
warnings with a manifest entry, as the summary refusals are.

Q8. Asserts of the prefix and of the two copies become assumes in the pair
program (recommended; exact, argued in 4.3) or stay asserts (the pair
program would re-check the body's obligations).

Q9. An instance set that is not complete: label the program `incomplete`
in the manifest and keep its sat as a run of the obligation program
(recommended; an unsat is sound either way) or refuse the rule. Uses 6
to 8 decide it now: the application already instantiates by hand and
reads a sat accordingly, and use 8 (distinct rows) is cross-cell, so
always incomplete; refusing would leave it with the hand-written
instances.

Q10. The 2^20-cell limit of the interpreter's box.set (a `limit`
violation in sea-bed, not modeled by the VC): state Theorem E with the
limit-free meaning `Total.boxSet` and keep `vc.replay-impossible` for a
sat above it (recommended), or add the count bound as an obligation.

Q11. Threading the ghost G through A's CFG: the SSA reconstruction of
`sea-lcssa` (recommended; the output stays in sea form) or a seaimp
variable lowered by Mem2Reg (less code, but the obligation program then
needs `--lower` for its seaimp ops). Every current use has its updates in
one block, so the first stages thread G and D only through that block
and refuse other bodies (`summarize.pair-cfg`); the general threading is
built with the first use that has branches around writes.

Q12. Base inference: one `ins` pointer, found from the writes
(recommended first) or an explicit selector in the option
(`effect=1:base=2`), needed when two `ins` pointers reach one object.

Q13. The cells rule: after effect and pair (recommended), or before them
as the general form. It covers per-cell facts that loads in Inv / Post
would otherwise be needed for (a counter in a memory cell is a domain of
one cell), so it may make loads in summary regions unnecessary for these
uses; loads in Inv / Post stay open ([PureFunctions.md](PureFunctions.md),
section 5). No current use needs it; the counter in a memory cell (use 4
of section 1.2) is its closest candidate, but that use also writes two
objects. The universal uses (6 to 8) are preconditions on input
memories, served by the instances alone (stage 3), not by the cells rule.
Recommendation: after the data-memory and shadow stages (stage 10).

Q14. A precondition on a memory that has been written (the written
memory of a loop before the loop, or any memory after an update): it
constrains `m0`, which the effect's box.set and the cells rule's Init
read. Recommendation: refuse until a use (`instances.written-memory`);
the instances would read versions that descend from an updated memory,
whose completeness (I-c, condition 4) fails because the memory is not
free there. Uses 6 to 8 state their preconditions on root input
memories, which the pass takes (5.5).

Q15. Earlier loops in the pair program's prefix: summarized as in the
iteration program, their obligations assumed and covered by `rests_on`
(recommended), refused, or unrolled (the pair verdict would then rest on
an unroll bound, `assume.unroll-bound`). A loop without a summary is
refused, `summarize.pair-prefix-loop`.

Q16. Encoding of the ghost G: a memset on a pointer-indexed shadow memory
under `--seam`. Not checked: whether SeaM keeps it as one `mset` term on
pair keys or expands it. Recommendation: check it in stage 4 (the ghost D
of distinct) before any obligation depends on it; if it expands, use an
address-indexed G over placed programs or constant lengths only. Without `--seam`, a symbolic
length makes the pair verdict rest on `assume.memset-bound`, which voids it
for longer writes.

Q17. Instance domains. The completeness theorem (`allCells_complete`)
allows entries of w bytes with stride at least w (an i64 table), two
dimensions with disjoint entries, and any cell type, as long as each entry
reads only its own cells. Recommendation, from uses 6 to 8: implement
first one cell per entry on keyed and address-indexed memories (i32 and
i64 cells: a metadata memory, an index table) and w-byte entries with
stride w on a byte data memory (i32 table entries, stride 4), one
dimension for per-entry facts and the two-index box of a cross-cell
contract; a load that straddles two entries counts as a read of both.
Strides larger than w, and two-dimensional per-entry domains, wait for a
use. The free-memory premise of completeness is proved for all of these
(keyed cells and entries without premises, w-byte entries of a byte
memory over the load view under the domain guard; 5.3), so they are
labelled `complete` when the other conditions hold.
The address-indexed memories rest on the shallow sea-bed model, with the
caveats of 5.3.

Q18. Two-loop exit routing: A's exits branch to B (this note, needed for
soundness of Theorem P2) or the cross-loop pair is limited to L1 whose
exits write nothing (simpler, narrower). Recommendation: route the exits.
Resolved (stage 7): the exits are routed (section 4.3, "Implemented, two
loops").

Q19. Shadow written memories (use 5 of section 1.2): the first widening
after the data-memory stages (recommended, stage 9), since the
application is moving its flag memories to shadow memories. It depends on
two changes outside this note: a fresh shadow memory for the summary's
havoc (done, stage 9a) and a one-term `sea.box.set` with a symbolic count
on pointer-indexed shadow memories. Resolved (stage 9): both exist under
`--seam` and `--mem=lambda`, and the rules take pointer-indexed shadow
written memories (section 4.5).

Q20. A counter in a memory cell (use 4): out of these rules for now
(recommended). The simplest route is the application's: keep the counter
in SSA state, which gives use 1's shape. The routes inside sea-mlir are
loads in Inv (section 11) or the cells rule over two objects; either is
larger than the change it would save.

Q21. Packaging of the top-level instances: a pass of its own,
`sea-instantiate-assumes`, with the two-stage contract (recommended; uses
6 to 8 have no loop, and `sea-vc` keeps no knowledge of instances), or an
option of `sea-lower-box-all` that `sea-vc` would run (one step less, but
`sea-vc` would then answer for a program that is not its input, with a
label it cannot report as a verdict). `sea-summarize-loops` calls the
same instantiation code for `ins` preconditions.

Q22. The equality form of use 6 (`T[e] == f(e)` on a root, under the
dominance conditions of 5.2; a sat with N above 2^20 cells does not
replay): instances
(complete for loads, incomplete when the memory is copied out by a range
read) or a rewrite to `sea.box.set` of `f` on the root (exact for every
read, one term under `--seam` on byte data and shadow memories; expanded
or refused on keyed data memories). Recommendation: the rewrite where
`sea.box.set` is one term, instances on keyed data memories, and a
one-term `sea.box.set` on keyed data memories (outside this note) as the
way to make the keyed case exact. The application's metadata memories
move to shadow memories (use 5), where the rewrite applies.

## 11. Relation to loads in Inv / Post and to box.all

What each rule needs from loads in `inv` / `post` (not supported):

- footprint: nothing. The `within` asserts are in the body, where loads
  are ordinary ops. The declared range is a function of the integer state;
  a footprint that depends on memory (an offset read from a table) cannot
  be declared, and such a loop gets `pair` instead.
- effect: nothing for the obligations (the `value` assert loads in the
  body). The value function is an integer function of the offset: a value
  copied from another memory needs loads in a `sea.box.set` body, a
  separate extension.
- pair: nothing. Marks compare the actual writes. Facts about the memory
  the offsets come from need section 5.
- cells: nothing. θ gets the cell's value as an argument; the pass does
  the loads at the representatives.

`sea.box.all` as an assumption: none of footprint, effect and pair
depends on it. Section 5 adds it, instantiated by a transformation,
inside the rules and for preconditions on input memories (5.5); in
`sea-vc` alone it stays refused.
