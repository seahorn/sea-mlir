# A run of cells written with a function of the index: sea.box.set

`sea.box.set` (ODS: `include/sea/Dialect/Sea/SeaOps.td`; parser, printer,
verifier: `lib/Dialect/Sea/SeaOps.cpp`), its cell count
(`boxSetCells`, `include/sea/Dialect/Sea/Semantics.h`), its
interpreter execution (`lib/Interp/Interpreter.cpp`, `execBoxSet`), the
expansion `sea-expand-box-set` (`lib/Transforms/ExpandBoxSet.cpp`) and
the `--mem=lambda` encoding (`lib/VC/OpSem.cpp`, `SeaOpSem::execBoxSet`).
Derivations: `utils/derive-box-set.py`.
Tests: `test/Dialect/Sea/box-set.mlir`, `test/Dialect/Sea/box-set-invalid.mlir`,
`test/Dialect/Sea/box-set-derive.test`, `test/Interp/mem/box-set.mlir`,
`test/Transforms/box-set-passes.mlir`, `test/Transforms/box-set-loops.mlir`,
`test/VC/box-set/*.mlir`, and the
box.set reads of the semantics oracle (`utils/check-semantics.py`,
`test/Interp/semantics-z3.test`).

Status: stage 1 (the op, the interpreter, the expansion, the lambda
encoding, the A-INB check). The SeaM term and pair-key shadow memories are
stages 2 and 3 (section "Stages").

## Why

A front end often initializes a run of cells with a value that depends on
the index: a ramp `a + k*t`, a tag per element, a row or column number of
a flattened tensor. Written as stores, a read of the run at a symbolic
index goes through one store per cell. As an assumption over the initial
memory (`assume box.all: T[e] == f(e)`) it is refused: one arbitrary index
is a weaker assumption than the claim (docs/design/BoxAll.md). The op
states the run once: the interpreter executes it, the lambda encoding
reads it in one ite, and a set on a fresh root is the initial-memory
assumption without a quantifier.

## The op

```mlir
%m1 = sea.box.set %m0[%p] (%t) = 0 to %n stride 4 {
  %k = sea.mul %t, %step : i64
  %v0 = sea.add %a, %k : i64
  %v = sea.trunc %v0 : i64 to i16
  sea.yield %v : i16
} inplace : !sea.mem<!sea.addr<64>, i16, keyed>
```

- `%n` is an i64 count of cells, not of index units.
- `stride` is a constant power of two in index units, default 1, printed
  only when not 1. Keys between strided cells are not written.
- The body is one block with one i64 argument `%t`, the cell number
  0 .. n - 1 (not the address). It holds pure integer ops over `%t` and
  values defined outside, and yields one value of the memory's cell type.
  `sea.yield` prints its type unless it is i1.
- `inplace` and `tracked` are those of the other memory updates.

On a keyed memory, stride 1 writes n adjacent keys. A front end that keys
metadata by the address of 4-byte elements writes `stride 4`; with
stride 1 it would write the three keys between two elements as well. The
verifier cannot see this; it is the front end's contract. Keying the
metadata by element index (stride 1) is the alternative, cheaper to read.

## Semantics

With w the index width, k = j - p (mod 2^w) and a = log2(stride):

    aligned(k) := k[a-1:0] = 0            (true for a = 0)
    idx(k)     := k >>u a                 (< 2^(w-a))
    M'[j]      := (aligned(k) and idx(k) <u n) ? f(idx(k)) : M[j]

This is the definition; every encoding and the interpreter follow it.
It equals the store loop `for t < n: M[p + stride*t] := f(t)` exactly
when n <= 2^(w-a), where the cells are distinct. For a larger n the
definition clamps: the cells written are those with t < min(n, 2^(w-a)),
that is stride*t < 2^w. The loop would wrap around and overwrite cell p;
the op does not. At w = 64 the clamp is reached only by a huge n; it
matters at small widths and for a symbolic n in the VC. Idx is compared
with n in max(w, 64) bits and is the body's i64 index (zero-extended).

`utils/derive-box-set.py` derives with z3, over symbolic p, j, n, the
memory and an uninterpreted body, for every width w and every a <= w:

| check | claim | answer |
|---|---|---|
| loop | the definition = the store loop, every n <= 2^(w-a) | unsat |
| clamp | definition(n) = definition(min(n, 2^(w-a))), every 64-bit n | unsat |
| wraps | the loop of 2^(w-a) + 1 iterations differs (a < w): the clamp is a choice | sat |
| index | k = stride*t, t < 2^(w-a) implies aligned(k) and idx(k) = t | unsat |
| onto | aligned(k) implies k = stride*idx(k) | unsat |
| expand | the expansion's min(n, 2^(w-a)) stores = the definition, every 64-bit n (2^(w-a) stores guarded by t < n), and each constant n <= 2^(w-a) + 2 when 2^(w-a) <= 16 | unsat |

Run at w = 1..7 (w = 7 takes about 70 s); w = 8 did not finish in 30
minutes. The lit test runs w = 1..4.

### Decisions of this design

The points below are decided here.

1. Checks on a data memory (a chain not rooted at a shadow
   `sea.mem.const`) are memset's: null, bounds and liveness of the cells
   written, checked for the whole run before any cell is written; nothing
   (no access, no premise, no tracked mark) when n = 0. The
   interpreter's 2^20-cell limit (`RunOptions::maxMemOpCells`) applies to
   the cells written, min(n, 2^(w-a)), which is n at w = 64. Unlike
   memset without `--defer-memory-errors`, the range is checked before
   the limit: an out-of-bounds run is a memory error even when its count
   is above the limit.
2. Pointer pieces of the written cells are cleared, as memset and
   mem.fill clear them; a tracked set of at least one cell marks the
   object of `p`. The fat-pointer companions are left, as for an integer
   store or a fill (the assumption ptr-meta-intact covers a pointer loaded
   from such a cell).
3. f is evaluated once per written cell; the body must be total, by the
   rule of the sea.loop summary regions: integer ops only, no loads, no
   pointers, no effects, no nsw / nuw. The dead ite branch of an encoding
   evaluates the body at an index outside the run; that is harmless only
   because every body op is total.
4. The clamp as above, with k wrapping modulo 2^w.
5. Shadow memories (docs/design/ShadowMemories.md): no bounds, no
   premise, not counted.

## Refusals

| kind | where | what |
|---|---|---|
| `box-set.layout` | op verifier | a word layout (aligned / unaligned) |
| `box-set.key-index` | op verifier | a key-indexed memory (pair keys) |
| `box-set.stride` | op verifier | a stride that is not a power of two, or above 2^w |
| `box-set.value-type` | op verifier | a yield of another type than the cell type |
| `box-set.body` | op verifier | a body op that is not a pure integer op: loads, pointer / address / key / struct ops, nondets and other effects, nested regions, nsw / nuw |
| `box-set.stride-layout` | sea-verify-shadow (and the interpreter) | a stride above 1 on a data memory of the exact layout |
| `vc.box-set-symbolic` | sea-expand-box-set | a count that is not a constant, outside `--mem=lambda` |
| `vc.box-set-large` | sea-expand-box-set | more than 2^16 cells to expand (memset's VC bound; above 1024 the warning `vc.box-set-expanded-large`) |
| `vc.box-set` | VC | a set that reaches the array or SeaM encoding (not lowered) |
| `shadow.box-set-pair` | sea-lower-shadow | a kept set of a pair-key shadow memory |
| `check-inb.unsupported` | sea-check-inb | a strided set of a data memory, or pointers other than 64 bits |
| `erase-mem-ssa.unsupported` | sea-erase-mem-ssa | the set has no seaimp form |

A strided set of a data memory needs the extent stride*(n-1) + 1 in the
bounds check; that waits for a use. A seaimp memory variable cannot be the
memory of a set (the variable verifier admits seaimp ops only); a
`seaimp.box.set` waits for a use.

## Encodings

| mode | constant n | symbolic n |
|---|---|---|
| interpreter (sea-run) | the body at t = 0 .. min(n, 2^(w-a)) - 1 | same |
| arrays (default) | sea-expand-box-set: one store per cell | error vc.box-set-symbolic |
| `--seam` (stage 1) | sea-expand-box-set, as arrays | error vc.box-set-symbolic |
| `--mem=lambda` | the definition, a lambda | the definition, a lambda |
| `--check-inb` | one range check, then expanded | one range check (`n == 0 or deref(p, n)`); the job then errors with vc.box-set-symbolic until stage 2 |

**Expansion.** `sea-expand-box-set` runs in the VC lowering right after
sea-lower-box-all and the first sccp / cse (a count computed from
constants is a constant there), before every pass that walks memory
updates. The body is cloned once per cell with `%t` a constant; the store
goes to `offsetIndex(p, stride*t)`. With `keep` (`sea-vc --mem=lambda`)
every set stays. No bounded expansion of a symbolic count with an assume
(sea-expand-memset's form) is made.

**Lambda.** `SeaOpSem::execBoxSet` writes

    lambda i. ite(aligned(i - p) and zext(idx) <u n, body[t := idx], M(i))

The body's ops are encoded by `SeaOpSem::intOpTerm`, the pure integer
cases of the op loop. A body intrinsic is expanded by
sea-expand-intrinsics (which walks the body) like any other.

**A-INB.** `sea-check-inb` checks a data memory's set as memset's range
(n cells of one unit from p; v1: stride 1). The `--check-inb` job
instruments first and expands after its first sccp / assume-fold /
canonicalize (a count computed from constants is a constant there), so
the job sees one check per set. The job needs `--seam`, which expands
only constant counts: a set of a symbolic count is error
vc.box-set-symbolic in the job until stage 2 (the instrumentation alone,
`sea-opt --sea-check-inb`, handles it).
Shadow sets get none.

**Replay.** A sat model with a large n replays through the interpreter,
which runs the body once per cell up to the step limit; a model with
n above 2^20 cells cannot be replayed (unconfirmed, as `--replay-original`
with box.all).

## Pass audit

sea.box.set is the first region op that survives the lowering (under
`--mem=lambda`). Its body holds integer ops only, so the pointer and
memory passes need not look inside; what matters is every pass that lists
memory updates or walks ops. Status of each pass:

| pass | before the expansion | box.set |
|---|---|---|
| sea-refuse-loops, sea-lower-seaimp | yes | nothing to do |
| sea-verify-shadow (`MemoryRoles`) | yes | links the memory operand and result; stride refusal |
| sea-apply-tracking | yes | an update (tracked between markers) |
| sea-lower-box-all | yes | a set in a box.all body is refused by box.all's verifier |
| sccp, cse, canonicalize | first run yes | generic; the op has no folder and is not dead when unused (unknown effects, as a store); constants of the body may be hoisted |
| sea-scalarize-structs | no | no structs in a body |
| sea-lower-shadow | no | pair-key memory: refused (shadow.box-set-pair) |
| sea-drop-fresh-memhavoc | no | a write of its address's object |
| sea-guard-null-memhavoc | no | memhavoc only |
| sea-lower-tracking | no | marks the object iff n != 0 |
| sea-lower-fat-pointers | no | an integer write: companions left, classes linked |
| sea-place-static | no | generic retyping of every op's types |
| sea-check-align | no | no `align` |
| sea-check-ptr-index | no | an access of its address |
| sea-check-inb | job | one range check (data, stride 1, 64-bit) |
| sea-widen-memory | no | the memory keeps its cells (reported reason) |
| sea-expand-mem-fill / -small-memmove / -memset | no | their own ops only |
| sea-assume-fold, sea-range-fold | no | generic; facts replace outer values in the body under dominance |
| sea-merge-asserts, sea-split-asserts, sea-sink-assumes, sea-prune-edges, sea-split-critical-edges | no | CFG and assert level; a body has neither |
| sea-split-wide-access | no | loads and stores only |
| sea-expand-intrinsics | no | walks the body: intrinsics there are expanded |
| sea-wrap-flags | no | no flags in a body (refused) |
| print refs | yes | an update |
| sea-lcssa, sea-unroll, sea-inline-loops, sea-lift-loops | yes (before the lowering) | outer values used in a body are found by walks (test/Transforms/box-set-loops.mlir: a set in a loop body using the index and one after the loop using a loop value; sea-run before and after lcssa / lift / inline, unrolled VC under arrays and lambda) |
| sea-summarize-loops | yes | generic cloning |
| sea-erase-mem-ssa | standalone | refused |
| sea-reduce (memory bypass) | standalone | an update |
| VC form check (`verifyBmcForm`) | | walks for halts / asserts; a body has none |
| `--split` | | refused with `--mem=lambda` already |
| replay (pointer monitor, chain roots) | | an update like memset |

## Stages

| stage | content |
|---|---|
| 1 (this) | op, verifier, interpreter, expansion, lambda encoding, A-INB check, pass audit |
| 2 | SeaM term `mgen(M, d, n, s, tv, body)`: read rules (hit, skip, unaligned skip, undecided ite, split over ites), the boundary read equation, `--seam-check`, `mem.gen-const` (a body without t and stride 1 -> mset); measured against fills and stores on ramp reads |
| 3 | pair-key shadow memories: sea-lower-shadow keys (obj(p), off(p) + stride*t), the narrowed in-test, key-apart with the extent, the per-base chain index |
| 4 | the exported term and its model |

Until stage 2, `--seam` expands a constant count and refuses a symbolic
one. Until stage 3, a set of a pair-key shadow memory is expanded (constant
count) or refused.

## Open

- The clamp under pair keys: the interpreter keys a pointer-indexed shadow
  cell (obj, off + stride*t) without wrap (in w + 1 bits), while the
  expansion's `ptr.add` wraps the offset mod 2^w; they differ only when
  off(p) + stride*t >= 2^w. The mem.fill expansion steps through
  `offsetIndex` the same way.
- Non-power-of-two strides, 2-D runs, loads in the body, multi-cell
  elements on byte memories: each waits for a use.
