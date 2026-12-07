# sea-vc: Memory and pointer encodings

The details behind the `sea-vc --help` category `memory` and the workflow topics of `sea-vc --agent`, which point here. Sections: the reference text of the area, its commands with their notes, its output lines and jsonl records, and every option of the category with its full description (`--help` shows one line each). [sea-vc reference](index.md) lists the pages.

## Reference

<a id="memory"></a>MEMORY: array encoding (single-cell load and store, address ops; memset, memmove and memhavoc with a constant length become store chains; a symbolic length is an error: --lower bounds memset / memmove lengths by sea-expand-memset, assume(n \<= 16), warning memset.symbolic-bound, line assume.memset-bound). With --seam, byte memories get memory-operation terms instead (exact, any length; docs/design/SeaM-memops.md); word memories (--widen-memory) keep the constant-length store chains. Error vc.memop-term-at-boundary: a term in a position that is not read (by design; not produced by sea-vc's VCs). Addresses are pointers, ptr(w), in every VC but --mem=lambda (docs/design/PtrSort.md): sea.ptr.index and addr.add are PTR\_INDEX nodes, casts, loads and stores of addresses are explicit markers, eq / ne is PTR\_EQ; all of it is erased to bit-vectors at the solver boundary (error vc.ptr-sort-at-boundary: a pointer-sorted term reached the solver, a bug). Accesses spanning several cells and abstract pointers need lowering first (--lower). Replay runs memory in place, so updates must be `inplace` (else status 1 after `solver-answer: sat`, `result: unknown`).

## Commands

```text
  sea-vc p.mlir --lower --seam --ptr-companion=exact  # split pointer
                                 #   loads read a companion memory of the
                                 #   stored pointers, guarded (opaque mode;
                                 #   counters vc.ptr-companion*); =assume:
                                 #   unguarded under A-PTRINT
                                 #   (seam.ptrint), a sat answer rerun exact
  sea-vc p.mlir --lower --mem=lambda   # SeaHorn's lambda memory encoding
                                 #   (docs/design/Lambda.md): memories are
                                 #   unary functions, loads fapp, stores /
                                 #   memset / memmove / memhavoc lambdas
                                 #   with (i - d) <u n (exact symbolic
                                 #   lengths, no sea-expand-memset); z3's
                                 #   simplifier on every value written to a
                                 #   register (--lambda-simplify=z3|none,
                                 #   --lambda-simplify-every=k,
                                 #   --lambda-final-simplify: also the whole
                                 #   query). z3 only (byte and widened memories), ite
                                 #   joins; no assumption. Lines:
                                 #   lambda.writes / lambda.simplify.memory /
                                 #   .scalar / .skipped: <n>,
                                 #   lambda.simplify-time,
                                 #   lambda.final-simplify-time: <s>
  sea-vc p.mlir --ptr-mode=opaque     # the pointer model (default auto:
                                 #   address mode iff the program has an
                                 #   int-to-ptr; opaque refuses one,
                                 #   vc.int-to-ptr). Reported as
                                 #   vc.ptr-mode / vc.int-to-ptr (program
                                 #   ops) / vc.ptr-from-int-opaque (with
                                 #   --seam: addr.from_int encoded as a
                                 #   pointer with no provenance, address
                                 #   mode only) (docs/design/PtrSort.md)
```

## Output lines

```text
  vc.ptr-companion: loads=<n> stores=<n> copies=<n> fresh=<n>
                                  (--ptr-companion: split pointer loads read
                                  through the companion, pointer stores /
                                  memmoves it records, fresh companion
                                  arrays)
  vc.ptr-companion-arrays: <n>    (companion arrays the query still reads)
  seam.ptrint: assumed loads=<n>  (--ptr-companion=assume: loads resting on
                                  A-PTRINT; checked loads=<n> with =check,
                                  then `seam.ptrint: holds` (unsat) or
                                  `not discharged` (sat: some split load may
                                  read bytes that are not the companion's
                                  pointer, e.g. a cell no pointer was stored
                                  to) after the result)
```

## Options

The full descriptions; `sea-vc --help` shows one line each.

- `--mem=<value>`: Memory encoding of the VC
    - `=array`: SMT arrays (default; --seam rewrites them)
    - `=lambda`: unary functions, SeaHorn's lambda encoding (docs/design/Lambda.md): z3 only, no assumption
- `--lambda-simplify=<value>`: --mem=lambda: the simplifier applied to every value written to a register
    - `=z3`: z3's simplifier, one cache per VC (SeaHorn's --horn-bv2-simplify; default)
    - `=none`: none
- `--lambda-simplify-every=<uint>`: --mem=lambda: simplify every k-th write only (default 1: every write)
- `--lambda-check-scopes`: --mem=lambda: check that no value written to a register has a free bound variable (error vc.lambda-free-bvar; a debug check, a walk per write)
- `--lambda-final-simplify`: --mem=lambda: also simplify the whole query with z3 before solving (a separate step from z3's own preprocessing)
- `--ptr-mode=<value>`: The pointer model (docs/design/PtrSort.md rev 5): opaque pointers (provenance + offset + meta; no int-to-ptr) or addresses (pointers may be packed into integers). Classified on the input program and reported (vc.ptr-mode); the encoding of addr.from\_int reads it (PTR\_FROM\_INT in address mode)
    - `=auto`: address mode iff the program has an int-to-ptr (sea.ptr.from\_int / sea.addr.from\_int) (default)
    - `=opaque`: opaque pointers; an int-to-ptr is the error vc.int-to-ptr
    - `=address`: address mode

    Details: the pointer model; `auto` (default) chooses `address` if the program converts an integer to a pointer

- `--ptr-meta-addr=<value>`: With --lower, the fat-pointer lowering (the metadata of sea.ptr.base / dereferenceable, and --check-inb): whether a pointer's metadata records the address it belongs to
    - `=off`: no address companion (default): the queries of a pointer loaded from memory rest on the named assumption ptr-meta-intact (the cell holds the bytes of the pointer whose metadata it holds; an integer store or a partial pointer store over a pointer leaves the old metadata, with --ptr-meta-root=free a cell no pointer was stored to has free metadata), `assume.ptr-meta-intact: unchecked=<n> loads=<n>`, and --check-inb lists it in under=
    - `=check`: a third companion, the address the metadata belongs to, stored and copied with the others; every bounds check of --check-inb also requires that the pointer's address is that one (a stale metadata fails the check); the checks rest on ptr-int-copy-inb (pointer bytes that reach another pointer's cell other than whole come from pointers in their object or one past their end) when the program has an integer load and an integer write of a pointer-holding memory, or a pointer store / memmove into one that may cover part of a stored pointer (no align or align below the pointer's size, or a memmove length that is not a constant multiple of it), `assume.ptr-int-copy-inb: checked=<n> int-loads=<n> partial-ptr-writes=<n>`

    Details: with `--lower`: the fat-pointer lowering (the metadata of `sea.ptr.base` / `sea.ptr.dereferenceable`, and the `--check-inb` bounds checks). `off` (default): a pointer loaded from memory takes the offset and size stored with the cell, which an integer store over a stored pointer leaves stale; as do a pointer store over part of a stored pointer and, with `--ptr-meta-root=free`, a cell no pointer was stored to; every query of such metadata rests on the assumption `ptr-meta-intact` (`assume.ptr-meta-intact: unchecked=<n> loads=<n>`; `--check-inb` lists it in `under=`). `check`: the metadata also records the address it belongs to, and every `--check-inb` bounds check of a loaded pointer requires the pointer's address to be that one (`check-inb.ptr-meta:`); the program's own queries stay unchecked. The checks then rest on `ptr-int-copy-inb` (pointer bytes that reach another pointer's cell other than whole come from pointers in their object or one past their end) when the program has an integer load from a pointer-holding memory and an integer write into one, or a pointer store or memmove into one that may cover part of a stored pointer (no `align` or one below the pointer's size, or a memmove length that is not a constant multiple of it) (`assume.ptr-int-copy-inb: checked=<n> int-loads=<n> partial-ptr-writes=<n>`, `under=`) ([The A-INB discharge job](../../design/CheckInb.md#stale-pointer-metadata))

- `--ptr-meta-root=<value>`: With --lower, the fat-pointer lowering: the offset / size companions of a root memory (sea.mem.nondet, sea.mem.const), read by a pointer load from a cell no pointer was stored to
    - `=zero`: constant 0 (default), the metadata of a pointer made from an integer: a pointer loaded from a never-written cell has size 0 and is not dereferenceable (an assume that it is blocks; warning fat.ptr-load-unwritten); without integer writes and partial pointer writes into a pointer-holding memory, the queries of loaded pointers need no ptr-meta-intact
    - `=free`: unconstrained: the program's own assumes about such a pointer constrain them, and the queries of loaded pointers rest on ptr-meta-intact

    Details: with `--lower`: the offset and size the fat-pointer lowering gives a never-written cell (the companions of a root memory, `sea.mem.nondet` / `sea.mem.const`). `zero` (default): 0, the metadata of a pointer made from an integer: a pointer loaded from a never-written cell has size 0 and is not dereferenceable, so it fails every `--check-inb` bounds check of a non-empty access, and an assume that it is dereferenceable is false (the program blocks there). A pointer load from a memory no pointer store, memset or fill reaches (syntactic; roots and memhavoc do not count: a memset or a fill, e.g. of a zero-initialized global, gives the bytes a value) is warned `fat.ptr-load-unwritten` and counted, `vc.ptr-load-unwritten: <n>`: such a harness is likely vacuous. Without integer writes and partial pointer writes into a pointer-holding memory, the queries of loaded pointers need no `ptr-meta-intact` (`vc.ptr-meta-root: zero intact=syntax unchecked=<n> aligned-ptr-writes=<n>`: the rule relies on the trusted `align` of those pointer writes). `free`: unconstrained, the program's own assumes about such a pointer constrain them, and every query of a loaded pointer's metadata rests on `ptr-meta-intact` ([The A-INB discharge job](../../design/CheckInb.md#stale-pointer-metadata))

- `--ptr-companion=<value>`: With --seam, opaque pointer mode: the pointer companion (PtrSort S6): an Expr-only memory of the stored pointers beside each pointer-indexed memory, read at split pointer loads (counters vc.ptr-companion, vc.ptr-companion-arrays)
    - `=off`: no companion (default)
    - `=exact`: from\_bits(bits) at q is ite(to\_bits(c) = bits, c, from\_bits(bits)), c the companion's cell at q (value-exact)
    - `=check`: the discharge of A-PTRINT: exact, and the property is that every split pointer load reads the companion's pointer (the program's assertions are not checked): unsat = A-PTRINT holds (seam.ptrint: holds / not discharged); a sat replay names the failing loads (seam.ptrint-violated / -unstored)
    - `=assume`: A-PTRINT: the load is c (a pointer loaded from memory is the one last stored there; assumed, reported as seam.ptrint; a sat answer is rerun with exact)

    Details: with `--seam`, opaque pointers: check A-PTRINT (a split pointer load reads the pointer last stored at its address) instead of the program's assertions; `unsat` prints `seam.ptrint: holds`, a confirmed `sat` lists the failing loads (`seam.ptrint-violated`, `seam.ptrint-unstored`) and exits 0
