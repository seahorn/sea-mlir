# Private stack objects: sea-promote-allocas and sea-isolate-allocas

`sea-promote-allocas` (`lib/Transforms/PromoteAllocas.cpp`,
`include/sea/Transforms/PromoteAllocas.h`) is LLVM's mem2reg and the scalar
split of SROA for sea programs in CFG form. A `sea.alloca` whose pointer is
used only to load and store whole integer slots at constant offsets becomes
one `seaimp.var` per slot; `sea-lower-seaimp` then turns the variables into
SSA values and block arguments (MLIR's Mem2Reg, docs/design/SeaImp.md).
There is no alias analysis: one syntactic escape check decides, and an
object that fails it stays in memory with a counted reason.

The pass is standalone and opt-in (`sea-opt` only; not in the sea-vc
lowering). Its use: a CFG loop that keeps its counter in a stack cell. After
the promotion the counter is an integer state component of the lifted
loop, so the loop write rules (footprint, distinct, effect, pair;
docs/design/LoopWriteRules.md) see the loop's writes in one object and can
compute its offsets from the state (the recipe is in
docs/guide/loop-rules.md, "Loops of a CFG program").

## 1. The check

`sea::PrivateObjects` computes the program-wide facts once (the memory
classes, int-to-ptr); `check(alloca)` judges one object, and
`sea::privateObject(alloca)` is the same for a single call. An object O,
the result of a `sea.alloca` in the program's region, is private when:

- its size is a constant (below 2^63);
- every use of its pointer, through `sea.ptr.add` / `sea.ptr.index` with
  constant offsets only (each pointer on the way has an offset in
  [0, size]; a flagged `ptr.index` keeps its promise on the constants), is
  the address operand of a top-level `sea.load` or `sea.store` of an
  integer whose bytes lie in [0, size); a strong `sea.print` of the
  pointer is admitted (it shows the pointer, which does not change);
- the accesses are slots (offset, width) that are pairwise equal or
  disjoint;
- they all access one data memory (one class of Mem-SSA values: an update
  and the version it consumes, a branch operand and its block argument) of
  byte cells, or of aligned words over bytes with every access at a word
  offset of an object aligned to the word;
- that memory's chain is linear (the check of `sea-erase-mem-ssa`, shared
  in `include/sea/Transforms/MemChain.h`) and starts at one root in the
  entry block, a `sea.mem.nondet` or a `sea.mem.const` of a constant, no
  shadow memory;
- the program has no `sea.ptr.from_int` (nor does a `sea.func` of its
  module, which a call could inline);
- the program is reducible, or O is allocated in the entry block (below).

Otherwise O stays, with the first of these reasons that applies,
counted on the `promote.kept:` line. A reason that only says O is used
as an array, not as scalar cells (`size`, `range-op`, `box-body`,
`symbolic-offset`), is an ordinary outcome (the tiles a loop rule claims
are such arrays). Every other reason (an escape, the memory chain, the
program's shape, an access out of bounds, overlapping slots of different
widths) says the object or the pipeline is likely not what was meant.
The check looks for every reason, also after an array reason (a size
that is not a constant no longer ends it). A kept object with any reason
of the second kind gets the warning `promote.kept-<reason>` of the first
such reason (once per kind, repeats summarized), with `(counted as
<reason>)` when the counted reason is an array one: a memset buffer that
is also read out of bounds warns `out-of-bounds`. An object with array
reasons only is the log event `promote.kept-array` (level 2:
`--log=promote.kept-array:2` lists each object with its reason and
detail):

| reason | cause |
|---|---|
| `loop-op` | O's pointer is an operand of a `sea.loop`, or its memory is passed to one or comes out of one (run `sea-inline-loops` first) |
| `irreducible` | O is allocated outside the entry block of an irreducible program |
| `size` | the size is not a constant |
| `stored` | the pointer (or one derived from it) is a stored value |
| `passed` | `sea.select`, a branch operand (block argument), `sea.call`, `sea.apply`, `struct.create` / `struct.insert`, `sea.free` |
| `compared` | `sea.ptr.cmp`, `sea.ptr.diff` |
| `converted` | `sea.ptr.to_int`, `sea.ptr.base`, `sea.ptr.dereferenceable`, `sea.shadow.key` |
| `range-op` | `sea.memset`, `sea.memmove` (either side), `sea.memhavoc`, `sea.mem.fill`, `sea.box.set` through O |
| `tracked` | a `tracked` store, `sea.mem.is_modified` / `reset_modified` of O |
| `printed` | a strong `sea.print.mem` through O |
| `box-body` | a load of O in a `sea.box.all` body |
| `symbolic-offset` | `ptr.add` / `ptr.index` with an offset that is not a constant |
| `out-of-bounds` | a constant access or pointer outside O, or a flagged `ptr.index` whose constant products or sum break its promise |
| `pointer` | a load or store of a pointer or an address through O |
| `width` | two slots that overlap and are not equal |
| `layout` | the memory's cells are not bytes, or an access of aligned words at a non-word offset, or an object aligned below the word size |
| `memories` | O is accessed in two memories |
| `shadow` | O's memory is a shadow memory |
| `other` | any other use of the pointer (named in the warning) |
| `int-to-ptr` | the program has a `sea.ptr.from_int` |
| `non-linear` | O's memory chain is not linear, or a version of it is made by an op that is no root or update |
| `root` | O's memory has not exactly one root in the entry block of the kinds above |

`sea.addr.from_int` and `sea.addr.from_bits` are not int-to-ptr here: they
make addresses (`!sea.addr`), which index only address-indexed memories and
never become pointers (the only integer-to-pointer op is
`sea.ptr.from_int`), so they cannot address O.

A weak `sea.print.mem` (by name) of O's memory is not seen by the check:
after the promotion it shows O's cells as the memory holds them, which no
longer includes the promoted stores. Prints change nothing in the program;
the pass warns `promote.weak-print-mem` when a program with a promoted
object has a weak `sea.print.mem`.

## 2. The rewrite

All objects are judged on the input; then each private object is
rewritten:

- each slot (offset, W) becomes `seaimp.var "<object>.<offset>" [site] :
  !seaimp.var<iW>` at the start of the entry block (the seaimp verifier
  wants it there; Mem2Reg then promotes it), `<object>` the alloca's label
  or `alloca.<site>`, the site fresh;
- a load becomes `seaimp.get`, a store `seaimp.set` with its memory result
  replaced by its memory operand;
- the slot's initial value, for slots some load reads: right after the
  alloca, `seaimp.set` of a fresh `sea.nondet "<object>.<offset>" [site]`
  (a `sea.mem.nondet` root, the alloca's context kept) or of the cell
  constant repeated over W bits (a `sea.mem.const` root). An alloca in the
  entry block runs once; with a nondet root its slots take the variable's
  own initial value instead (no set; sea-lower-seaimp makes the nondet,
  with the variable's name and site, only if a load reads it);
- the alloca stays, so placement does not change; pointer arithmetic left
  without uses is dead (canonicalize removes it).

Every execution of an alloca makes a new object, whose cells hold the
root's contents (a fresh nondet value or the constant: no store reaches a
new object before its pointer exists). The set at the alloca makes each
execution of a promoted slot start the same way; one set at the entry
would let an object of a later iteration of a CFG loop start with the
previous one's value. In an irreducible program the interpreter runs
without loop contexts (`docs/design/Unroll.md`), so a `sea.nondet`
executed again returns its first value while each new object reads fresh
cells: an alloca outside the entry block of such a program stays
(`irreducible`).

Output on stderr, per program, one write each:

```
promote: program=<p> objects=<n> promoted=<p> kept=<k> slots=<s>
promote.kept: program=<p> reason=<r> count=<c>
```

Postcondition (`sea-promote-allocas.postcondition`): no load or store
through a promoted object is left, and the program verifies.

## 3. Why it is sound

The claim: the promoted program, after sea-lower-seaimp, has the same
executions as the original, up to the names of the inputs that give a
promoted slot its initial value (a fresh nondet site in place of the cells
of the memory root), with the same asserts, assumes and values everywhere
but O's dropped accesses.

1. O's bytes are only ever read and written as the slots. Every access to
   O is one of the checked loads and stores (any other use of the pointer
   is a reason to keep O), at a constant offset, of one of the slots, and
   the slots are disjoint unless equal. So the bytes of a slot always hold
   either the root's initial bytes or the bytes of the last whole store to
   that slot, and a load of the slot returns that iW value (little-endian
   bytes in, the same bytes out).
2. No other access touches O. An access through a pointer of another
   object addresses that object's cells: abstract pointers keep their
   object under `ptr.add` / `ptr.index` (docs/design/Memory-Step2.md), and
   a pointer obtains O's object only from O's alloca. With no int-to-ptr in
   the program, every pointer has provenance. O's pointer is never stored,
   so no pointer loaded from memory is O's: a stored pointer is another
   object's. A pointer loaded from a cell that holds no whole pointer is
   not O's either (checked against the semantics, below).
3. Chain linearity makes the version an access reads the last one made on
   its path (sea-erase-mem-ssa's check, shared). With 1 and 2, the value a
   load of a slot reads is the value of the last store to that slot on the
   path since the alloca, or the slot's initial value: that is the
   reaching definition Mem2Reg computes for the variable, with the set at
   the alloca (or the variable's own initial value for an alloca in the
   entry block, which runs once).
4. Removing a store from the chain (its result replaced by its operand)
   keeps the chain linear and leaves every other cell's value unchanged:
   the store wrote only O's cells.
5. The dropped accesses were statically in bounds, of an object that is
   never freed (only heap objects are), and on a memory of aligned words
   the object's alignment is at least the word size and every access is at
   a word offset (checked, `layout`), so the interpreter's layout check
   cannot fail at a dropped access: it reports no error at them and no
   failing in-bounds check is lost. Their `align`
   promises are dropped, as passes may (CLAUDE.md, "Memory").
6. Under the placed encoding (sea-place-static, the VC), objects are
   address ranges and an out-of-bounds access through another object's
   pointer could reach O's addresses. The premise that excludes it is
   A-INB (every access stays in its object), discharged by the program's
   own `--check-inb` job as before: the accesses that remain are the
   original ones, with the same pointers; the promoted ones were in
   bounds by construction.

### Pointers loaded from never-written cells

Point 2 needs that a pointer loaded from a cell of a nondet root that no
store wrote is never O's. Checked against the semantics:

- Interpreter (`lib/Interp/Interpreter.cpp`, the `sea.load` of a pointer
  type): the cells must hold one whole pointer stored earlier (a cell
  carries the stored pointer), else the run stops with an error ("load of
  a pointer from cells that do not hold one whole pointer"); with
  `addr0IsNull`, all-zero bytes with no stored pointer are the null
  pointer. A cell of the root holds no pointer, so such a load either
  stops the run, in both programs alike, or gives null. It never gives O's
  pointer.
- VC (placed; `docs/design/CheckInb.md`, `--ptr-meta-root`): a pointer
  loaded from a never-written cell is an arbitrary address, which may
  coincide with O's. Its fat-pointer metadata is 0 under the default
  `ptr-meta-root=zero`: size 0, so every non-empty access through it fails
  the `--check-inb` bounds check. An execution in which such a pointer
  reaches O is therefore one that breaks A-INB, which the discharge job
  reports on the original program and on the promoted one alike (the
  access through the loaded pointer is kept). With `ptr-meta-root=free`
  the metadata of such a pointer is unconstrained and the bounds check
  of an access through it rests on `ptr-meta-intact`, which that mode
  reports. Under either root, a pointer loaded from a cell where an
  integer or partial pointer store overwrote an earlier pointer carries
  that pointer's metadata; its bounds check rests on `ptr-meta-intact`
  (reported when the program has such writes), or checks the metadata's
  address with `--ptr-meta-addr=check` (which rests on `ptr-int-copy-inb`
  when pointer bytes reach another pointer's cell other than whole;
  docs/design/CheckInb.md).

## 4. Checks

- Oracle `sea-promote-allocas-test` (`unittests/PromoteAllocas`,
  `test/Transforms/promote-allocas-random.test`): random seaimp programs
  over random CFGs, with private scalars, three-slot structs, objects
  allocated in loops, a decoy for each per-object reason that a CFG
  program can show, non-linear second memories and int-to-ptr programs;
  the interpreter on the program and on its promoted form, with the same
  inputs (a promoted slot's initial nondet is given the bytes the original
  reads from the root at that object), reaches the same status with the
  same prints, and every object gets the verdict its kind expects.
- `test/Transforms/promote-allocas.mlir` (slots, the constant root's
  splat, a counter in a CFG loop, an object allocated in a loop),
  `test/Transforms/promote-allocas-keep.mlir` (every reason).
- `test/VC/promote-allocas-loop-rules.test`: a CFG loop whose counter cell
  is the offset of a memset tile, promoted, lowered, lifted and proved by
  footprint, distinct and pair under `--seam`, in bounds, with mutants.

## 5. Not covered

- Pointer slots (reason `pointer`): a promoted pointer variable would start
  as null (`seaimp.var` of a pointer type), not as the root's bytes.
- Slots that overlap (`width`): LLVM splits or widens; no use yet.
- Objects with symbolic offsets, or arrays accessed at several
  overlapping widths: `sea-isolate-allocas` (section 6) moves them into a
  memory of their own. Objects with range ops: neither pass yet.
- Objects allocated in a `sea.loop` body (sea.loop bodies allocate nothing
  today) or used by one: run `sea-inline-loops` first.

## 6. A private object in a memory of its own: sea-isolate-allocas

`sea-isolate-allocas` (`lib/Transforms/IsolateAllocas.cpp`,
`include/sea/Transforms/IsolateAllocas.h`) is SROA at the level of
memories: a private object O moves out of the memory M it lives in into a
memory M_O of its own, of M's type. It is standalone and opt-in, like
`sea-promote-allocas`. Its use: a loop that writes a private scratch
array beside the memory its claims are about. In one memory the two
writes have two `ins` bases and the loop write rules refuse the loop
(`summarize.write-base`); after the isolation the loop writes two
memories, and a rule that names the claimed one, `<rule>=<head>@<k>`,
treats the other as loop state (docs/design/LoopWriteRules.md, section
3, "The claimed memory"). O's pointer is an `ins` operand of the lifted
loop when O is allocated before the loop, as a write base must be.

### 6.1 The check

The check of section 1 (`sea::PrivateObjects::check` with
`PrivateCheckOptions::slots` off) without the conditions that protect the
accesses promotion drops: the accesses are any integer loads and stores
of O, at any constant offsets in bounds, overlapping at any widths, on a
memory of any layout, and O may be allocated in any block of an
irreducible program. So `width`, `layout` and `irreducible` are no
reasons here; isolation keeps every access. Every other reason of
section 1 applies, reported as in promotion: the first reason of the
second kind as the warning `isolate.kept-<reason>`, else the log event
`isolate.kept-array`; `symbolic-offset` stays a warning while
`symbolic-offsets` is off, since the option isolates the object. Range ops through
O, pointer cells in O, tracked updates, prints through O and loads in a
`sea.box.all` body keep O as in promotion: no use needs them yet.

An offset that is not a constant keeps O (`symbolic-offset`) unless the
pass runs with `symbolic-offsets=true` (section 6.3 says why the option
exists). With it, every pointer derived from O by `ptr.add` /
`ptr.index` with any offset is followed; an access through it has no
static bounds check, and a constant access outside O still keeps O
(`out-of-bounds`).

### 6.2 The rewrite

All objects are judged on the input; then for each private object with
accesses:

- a region variable `seaimp.var "<object>.mem" [site] :
  !seaimp.var<M>` at the start of the entry block, the site fresh (M's
  root a `sea.mem.nondet`), or `seaimp.var "<object>.mem" init %c` with
  `%c` the root's cell constant (a `sea.mem.const`);
- each load becomes `seaimp.load` of the variable, each store
  `seaimp.store` with its memory result replaced by its memory operand:
  the update leaves M's chain; `align` is kept;
- the alloca stays, so placement does not change.

`sea-lower-seaimp` then builds M_O's chain: its root (`sea.mem.nondet
"<object>.mem"` or `sea.mem.const`) at the entry, block arguments at the
joins, the accesses on it.

Output on stderr, per program, one write each:

```
isolate: program=<p> objects=<n> isolated=<i> kept=<k> memories=<m> symbolic=<s>
isolate.kept: program=<p> reason=<r> count=<c>
```

`memories`: the new memories (isolated objects with accesses);
`symbolic`: isolated objects accessed at a symbolic offset. A weak
`sea.print.mem` in a program with an isolated object warns
`isolate.weak-print-mem` (it shows M, which no longer holds O's stores).
Postcondition (`sea-isolate-allocas.postcondition`): no `sea.load` or
`sea.store` through an isolated object is left, and the program
verifies.

### 6.3 Why it is exact

The claim: in the interpreter's semantics of abstract programs (the
golden semantics), the isolated program, after sea-lower-seaimp, has the
same executions as the original, with the same statuses (a memory-safety
error included, with the same message), prints, asserts and assumes, up
to the names of the inputs that give O's cells their initial contents
(M_O's root site in place of M's).

The invariant at every point of a run: every object other than O's has
the same cells in M in both programs, and every object made by O's
alloca has the same cells in M_O (isolated) as in M (original).

1. Every access through a pointer of O's is one of the checked loads and
   stores; any other use keeps O (section 1). An abstract pointer
   carries its object, and `ptr.add` / `ptr.index` keep it
   (docs/design/Memory-Step2.md), so such an access reads or writes
   cells of an object of O's, or stops the run: the interpreter's bounds
   check (`Interpreter::key`) compares the pointer's offset with its
   object's size and does not read the memory, so it fails at the same
   access, with the same message, in both programs. No in-bounds premise
   is needed for this, and none for symbolic offsets.
2. No access through another pointer reaches O's cells: section 3,
   point 2 (no int-to-ptr in the program; O's pointer is never stored;
   a pointer loaded from a cell no store wrote is never O's). A range op
   or havoc through another object's pointer covers that object only; a
   version made by anything but a root or an update is refused
   (`non-linear`).
3. M's chain is linear, so each moved access read the last version on
   its path, and its value at O's cells is that of the last store to
   them on the path (point 2), or the root's. Mem2Reg gives M_O's
   accesses the same reaching versions. Dropping a store from M's chain
   changes no other object's cell: it wrote O's cells only, or stopped
   the run in both programs.
4. Initial contents. A new object's cells are the root's at that object:
   for a `sea.mem.nondet`, inputs named by (root site, context, object,
   offset), for a `sea.mem.const`, the constant. M_O's root gives the
   same, with its own site for the nondet case. Cells are keyed by
   object in both memories, so every execution of the alloca (in a loop,
   in an irreducible program) starts a new object on root contents in
   both programs; unlike promotion, no set at the alloca is needed.
   O's cells in M's root and the other objects' cells in M_O's root are
   never read: the renaming of the inputs is one to one on what is read.

Under the placed encoding of the VC, objects are address ranges and M_O
is indexed by the same addresses. On an execution in which every access
stays in its object (A-INB), the argument above holds as is. An
execution that breaks A-INB may differ: an access through O's pointer
past O's end writes a neighbour's cells of M in the original and cells of
M_O in the isolated program; an access through another object's
pointer into O's range reads O's stores in the original and M's
untouched cells in the isolated program. Such an execution is an error
in the golden semantics, and the two programs agree up to its first
access that leaves its object. The program's own A-INB check,
`--check-inb` (docs/design/CheckInb.md), instruments every access of the
program it runs on; the isolated program keeps every access with its
pointer, so its job checks O's accesses too, and since the two programs
agree on the error status, the job on either one answers for both.
`test/VC/isolate-allocas-loop-rules.test` has a scratch store past the
array's end: the claim is proved, and the bounds check of that store
fails.

What an answer about the isolated program means, without and with that
job:

- An unsat on the isolated program is sound for the original's
  assertion failures in the golden semantics, without `--check-inb`. A
  golden run of the original that fails an assert fails it before any
  access leaves its object (a run stops at the first such access), so
  the isolated program has the same run prefix, which is a placed
  execution of it too; the VC would have found it.
- Under `--seam`, the answers of both programs rest on A-SEP only, as
  before. The programs differ only on a cell that an access through O
  and an access through another object's pointer both reach, which
  A-SEP excludes. What the isolation removes is such a link: two reads
  of a root cell, one through O and one through another pointer, become
  independent in the isolated program. That admits more runs, not
  fewer, and a sat that uses one replays as an out-of-bounds error.
- `--check-inb` is needed for memory safety (that no access leaves its
  object) and for the flat placed reading of an answer (the claim for
  every placed execution, out-of-bounds ones included); there, on the
  executions that break A-INB, the isolated program is not the
  original.

With constant offsets (the default), O's own accesses are in bounds by
the check, and the executions that differ are the ones that promotion
has too (section 3, point 6: another object's access into O's range).
`symbolic-offsets=true` adds O's own accesses that may leave it: answers
about the isolated program then rest on A-INB for them as well, which is
why it is an option of its own, off by default. A trusted front-end
promise does not settle it: `ptr.index ... inbounds` keeps the pointer
in [0, size], one past the end included, so the access [p, p + w) may
still leave O; and the integer ranges of sea-range-fold bound no loop
counter (they take the bounds of dominating assumes, not of branch
conditions). The option counts the isolated objects
that need it (`symbolic=`).

### 6.4 Checks

- Oracle `sea-promote-allocas-test --isolate`
  (`test/Transforms/isolate-allocas-random.test`): the random programs
  of section 4 plus arrays of 32 bytes accessed at symbolic offsets
  (some past the end) and at constant offsets of overlapping widths,
  half of them with `symbolic-offsets`; the interpreter on the program
  and on its isolated form, with the same inputs (a cell of M_O's root =
  the cell of M's root at the same object and offset; the cell source
  depends on the root's site, so a wrong mapping shows), reaches the same
  status with the same prints and the same error message, and every
  object gets the verdict its kind expects. The decoy whose pointer is
  stored writes through the pointer loaded back.
- `test/Transforms/isolate-allocas.mlir` (an array in a CFG loop at
  symbolic offsets, overlapping widths, a constant root, an object
  allocated in a loop), `test/Transforms/isolate-allocas-keep.test`
  (every reason, on the programs of `promote-allocas-keep.mlir`).
- `test/VC/isolate-allocas-loop-rules.test`: the loop above, refused in
  one memory, proved by effect with the claimed memory named after the
  isolation, a short tile caught.

### 6.5 Not covered

- Range ops through O (a memset that clears a scratch array, a memmove
  between O and another object: `seaimp.memmove` of two regions exists),
  pointer cells, tracked updates, prints and `sea.box.all` loads of O:
  each on a use.
- O in a shadow memory, or accessed in two memories.
- `sea-promote-allocas` first, then `sea-isolate-allocas`, promotes the
  scalar cells and isolates the rest; the isolation is not in the
  sea-vc lowering.
