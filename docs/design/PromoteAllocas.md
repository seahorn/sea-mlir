# Promoting private stack cells: sea-promote-allocas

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

Otherwise O stays, with the first of these reasons that applies (the
warning `promote.kept-<reason>`, once per kind, repeats summarized):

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
- Objects with symbolic offsets, range ops, or arrays accessed at several
  overlapping widths: an object of its own memory (a region variable) is
  the next form, when a use needs it.
- Objects allocated in a `sea.loop` body (sea.loop bodies allocate nothing
  today) or used by one: run `sea-inline-loops` first.
