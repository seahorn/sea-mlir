# A run of cells written with a function of the index: sea.box.set

`sea.box.set` (ODS: `include/sea/Dialect/Sea/SeaOps.td`; parser, printer,
verifier: `lib/Dialect/Sea/SeaOps.cpp`), its cell count
(`boxSetCells`, `include/sea/Dialect/Sea/Semantics.h`), its
interpreter execution (`lib/Interp/Interpreter.cpp`, `execBoxSet`), the
expansion `sea-expand-box-set` (`lib/Transforms/ExpandBoxSet.cpp`) and
the `--mem=lambda` encoding (`lib/VC/OpSem.cpp`, `SeaOpSem::execBoxSet`),
the SeaM term `mgen` (`include/sea/Expr/ExprOpArray.hh`, its read
equation and boundary in `include/sea/Expr/MemOps.hh`, its rules in
`include/sea/Expr/SeaMRules.hh` `rowGen` / `genOp`, its encoding
`SeaOpSem::execGenTerm`).
Derivations: `utils/derive-box-set.py`.
Tests: `test/Dialect/Sea/box-set.mlir`, `test/Dialect/Sea/box-set-invalid.mlir`,
`test/Dialect/Sea/box-set-derive.test`, `test/Interp/mem/box-set.mlir`,
`test/Transforms/box-set-passes.mlir`, `test/Transforms/box-set-loops.mlir`,
`test/VC/box-set/*.mlir` (SeaM: `seam-rules.mlir`, `seam-agree.mlir`,
`seam-agree-const.mlir`; pair keys: `pair-agree.mlir`,
`pair-symbolic.mlir`, `pair-shadow.mlir`), `test/Interp/mem/box-set-key.mlir`,
`test/VC/shadow/key-step.test`, `test/SeamExport/box-set.mlir`, and the
box.set reads of the semantics oracle (`utils/check-semantics.py`,
`test/Interp/semantics-z3.test`).

Status: stages 1 (the op, the interpreter, the expansion, the lambda
encoding, the A-INB check), 2 (the SeaM term mgen, section "SeaM") and 3
(pair-key shadow memories, section "Pair keys"). The exported term is
stage 4 (section "Stages").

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
  0 .. n - 1 (not the address). It holds pure integer or float ops over `%t` and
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

At w = 64 sea-run never runs a clamped set. A clamped count writes
2^(64-a) cells, at least 2 (a stride is at most 2^63), whose last offset
is 2^64 - 2^a, so the interpreter's limit "offsets beyond 2^63" applies
whenever the clamp would. Earlier checks may stop the run first: the
range check of a data memory (its object must hold an extent of nearly
2^64 bytes) and the 2^20-cell limit (2^(64-a) > 2^20 for a < 44). The
limit stays. The clamp shows in sea-run at index widths below 64
(test/Interp/mem/box-set.mlir, program `clamp`: stride 4 at a 4-bit
index).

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
| pair | w the pointer width: the set over pair keys (2w + 1 bits) from concat(B, zext(o)) with the count min(n, 2^(w-a)) = the pointer set over (object, offset) cells, at every key (section "Pair keys") | unsat |
| noclamp | the same with the count n | sat |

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
   rule of the sea.loop summary regions: integer ops only (and float ops:
   floats are bits, docs/design/FloatingPoint.md; the `sea.fp` ops are
   total), no loads, no pointers, no effects, no nsw / nuw. The dead ite branch of an encoding
   evaluates the body at an index outside the run; that is harmless only
   because every body op is total.
4. The clamp as above, with k wrapping modulo 2^w.
5. Shadow memories (docs/design/ShadowMemories.md): no bounds, no
   premise, not counted.

## Refusals

| kind | where | what |
|---|---|---|
| `box-set.layout` | op verifier | a word layout (aligned / unaligned) |
| `box-set.stride` | op verifier | a stride that is not a power of two, or above 2^w |
| `box-set.value-type` | op verifier | a yield of another type than the cell type |
| `box-set.body` | op verifier | a body op that is not a pure integer or float op: loads, pointer / address / key / struct ops, nondets and other effects, nested regions, nsw / nuw |
| `box-set.stride-layout` | sea-verify-shadow (and the interpreter) | a stride above 1 on a data memory of the exact layout |
| `vc.box-set-symbolic` | sea-expand-box-set | a count that is not a constant, outside `--mem=lambda`; under `--seam` a set mgen does not take (the message names why: a keyed memory that is not a shadow memory, a data memory with an index of fewer than 64 bits; and what is accepted: `--mem=lambda` for any set; under `--seam` a shadow memory, rooted at `sea.mem.const ... shadow` or `sea.mem.nondet ... shadow`, or a data memory of the exact layout (not keyed) with an index of at least 64 bits) |
| `vc.box-set-large` | sea-expand-box-set | more than 2^16 cells to expand (memset's VC bound; above 1024 the warning `vc.box-set-expanded-large`) |
| `vc.box-set` | VC | a set that reaches the array encoding (not lowered), or the SeaM encoding outside mgen's memories |
| `box-set.shadow-pointer-expand` | sea-expand-box-set | a set of a pointer-indexed shadow memory to expand when the pass runs without `defer-pointer-shadow` (alone, not in the VC lowering): its offsets do not wrap, the stores would; expand after sea-lower-shadow |
| `shadow.key-step` | sea-expand-box-set | a set on a pair key (`!sea.key<v>`, written by hand) whose cells may carry into the key's base: offset + stride * (count - 1) not provably below 2^(v+1); also any expansion step of such a key (offsetIndex) |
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
| `--seam` | the mgen term (`--seam-box-set=symbolic`: sea-expand-box-set, as arrays) | the mgen term (section "SeaM"); a set it does not take: error vc.box-set-symbolic |
| `--mem=lambda` | the definition, a lambda | the definition, a lambda |
| `--check-inb` | one range check (`n == 0 or deref(p, n)`), then as `--seam` | the same |

**Expansion.** `sea-expand-box-set` runs in the VC lowering right after
sea-lower-box-all and the first sccp / cse (a count computed from
constants is a constant there), before every pass that walks memory
updates. The body is cloned once per cell with `%t` a constant; the store
goes to `offsetIndex(p, stride*t)`. With `keep` (`sea-vc --mem=lambda`)
every set stays. No bounded expansion of a symbolic count with an assume
(sea-expand-memset's form) is made. A set of a pointer-indexed shadow
memory is not expanded there: its cells (obj, off + stride*t) keep the
offset in w + 1 bits, and a `ptr.add` step would wrap it mod 2^w (from
off = 2^w - 4, cells of the object's start). The lowering leaves it
(`defer-pointer-shadow`) and runs the pass again right after
sea-lower-shadow, which expands it over its pair keys: `offsetIndex`
steps the key's offset in w + 1 bits (section "Pair keys";
test/VC/box-set/pair-wrap.mlir). Run alone, the pass refuses such a set
(`box-set.shadow-pointer-expand`).

**Lambda.** `SeaOpSem::execBoxSet` writes

    lambda i. ite(aligned(i - p) and zext(idx) <u n, body[t := idx], M(i))

The body's ops are encoded by `SeaOpSem::intOpTerm`, the pure integer
cases of the op loop. A body intrinsic is expanded by
sea-expand-intrinsics (which walks the body) like any other.

**A-INB.** `sea-check-inb` checks a data memory's set as memset's range
(n cells of one unit from p; v1: stride 1, one-unit cells, 64-bit
pointers, else `check-inb.unsupported`). The `--check-inb` job
instruments first and runs sea-expand-box-set after its first sccp /
assume-fold / canonicalize (a count computed from constants is a constant
there), so the job sees one check per set. The job runs `--seam`: a set
is then lowered as `--seam` lowers it (the mgen term where it takes the
set, constant counts too unless `--seam-box-set=symbolic`).
Shadow sets get none.

**Wide cells and memset.** `sea.memset` writes i8 units: on a keyed cell
wider than i8 (an i16 shadow plane) the byte is repeated across the cell,
and a value of the cell's width is a type error. A cell of that width is
written by a `sea.box.set` with a constant body (a pointer-indexed memory
has byte cells only).

**Replay.** A sat model with a large n replays through the interpreter,
which runs the body once per cell up to the step limit; a model with
n above 2^20 cells cannot be replayed (unconfirmed, as `--replay-original`
with box.all). A run that reaches the step limit earlier (a few hundred
thousand cells, by the body's size) is the same outcome: error
`vc.replay-impossible`, `result: unknown`, exit 1, not a VC bug.

## SeaM: the mgen term

With `--seam` a sea.box.set is one memory-valued term,

    mgen(M, d, n, a, tv, body)
      cell j: (k[a-1:0] = 0 and zext(k >>u a) <u zext(n)) ? body[tv := k >>u a] : M[j]
      with k = j - d (w bits), the compare in max(w, 64) bits

the definition of section "Semantics" (the clamp included: the cell
number k >>u a is below 2^(w-a)). `tv` is a 64-bit constant of the op's
own (`mgen.t.<result>`), free in the body only; the body is the term of
the region's ops with `%t = tv`, encoded once (`SeaOpSem::intOpTerm`).
No binder: the body reads no memory, so a hit is `body[tv := idx]`, a
substitution (`GenSubst`, which copies only the nodes above tv). `a` is
log2 of the stride, n the i64 count. The term is not one of the range
terms of SeaM-memops.md (`isMemOpTerm`): its count is in cells and its
run is strided, so every user of those terms handles it on its own
(`isGenTerm`).

**Which sets.** `sea-expand-box-set{keep-seam=symbolic|all}` keeps the
sets mgen takes; the others are expanded (a constant count) or refused
(vc.box-set-symbolic, naming why):

| memory | mgen | why |
|---|---|---|
| shadow, address index (exact or keyed) | yes | no A-INB range |
| shadow, pointer index | yes, over pair keys (section "Pair keys") | no A-INB range; sea-lower-shadow keys the set and clamps its count |
| shadow, key index (`!sea.key<v>`) | yes, when its run provably stays in the key's block (else `shadow.key-step`) | as the pointer index |
| data, key index (`!sea.key<v>`, exact layout, not rooted at a shadow constant) | yes | no in-bounds condition, as a shadow run: the run stays in its key's block (other bases are apart by LAYOUT, `shadow.key-apart`; a run that may carry into the next base is refused, `shadow.key-step`), so `execGenTerm` states no A-INB range and the rules use no premise decision (`genExtentUnits` is null for an index above 64 bits); a read of the memory is still a data access. An index of 2v + 1 >= 64 bits (v >= 32; a narrower key gets the rule of an index below 64 bits); a stride above 1 is `box-set.stride-layout`. Use: an input precondition T[k + t] == f(t) on a nondet root (test/VC/box-set/key-data.mlir) |
| data, exact layout, index of at least 64 bits | yes | its run (stride 1) is one A-INB range of n units, n itself at w >= 64 |
| data, exact layout, index below 64 bits | no | a w-bit length cannot hold a count of 2^w or more cells; the range premise would have to say so |
| keyed, not shadow (companion form) | no | its ranges need a mirror (memset's companion treatment) |

Stage 2 narrows the "keyed address memories" of the plan to keyed shadow
memories: a keyed data memory (the companion form) is expanded (a
constant count) or refused (a symbolic count).

`sea-vc --seam-box-set=all` (default) keeps constant counts too;
`--seam-box-set=symbolic` keeps a set of a symbolic count only and
expands a constant count into stores, as without `--seam` (section
"Measurement").

**Encoding.** `SeaOpSem::execGenTerm`: on a data memory the run is a
range access of n units from d, A-INB as a memset's (`accessRange`: the
condition `n = 0 or deref(d, n)`, counted); a shadow memory's is no
program access, and neither is the run of a key-indexed data memory (no
in-bounds condition: it stays in its key's block). Then the term's own
rules (mem.gen-const).

**Rules** (`SeaMRules.hh`, `rowGen`, `genOp`). With E = 2^a * n the
extent in units, used only when n's range [nlo, nhi] (a numeral, or an
ARM interval) gives 2^a * nhi < 2^w (`genExtent`; never a shift of a
symbolic n): then no cell number reaches the clamp and the run is the
aligned offsets of [d, d + E). Alignment is decided only by shape
(`genAlignedByShape`: the summands of j and d with the common ones
cancelled, each left with at least a low zero bits, then the numerals'
difference), never from an interval, an `align` promise or A-INB.

| rule | when | result | premise |
|---|---|---|---|
| `row.mgen-hit` | k in [0, 2^a * nlo) (mem.in-exact, arm.range, mem.in-layout) and k aligned (exact, or `mem.gen-aligned-shape`) | body[tv := k >>u a] | the decision's (LAYOUT for mem.in-layout) |
| `row.mgen-skip` | n = 0 (`mem.empty`); k outside [0, E) under the bound; another object (cmp.diff-base / arm.skip) or an object of size 0 (cmp.size0-vacuous), only where the run is a stated A-INB range (a data memory, stride 1, index of at least 64 bits; never a shadow memory) | select(M, j) | A-SEP / A-NULL for the object decisions; none otherwise |
| `row.mgen-skip-unaligned` | k's low a bits a nonzero numeral (exact or by shape; `mem.gen-unaligned`) | select(M, j) | none |
| `row.mgen` | anything else | ite(in, body[tv := k >>u a], select(M, j)), in the undecided part of the membership: the alignment test, the count test, or both | none (what was decided: its reasons) |
| `shadow.key-in` (in `row.mgen`) | a pair-keyed shadow memory, j and d keys of one object without a numeral outside the concat, 2^a * ub(n) <= 2^(w+1) (ub(n): n's range, the clamp ite(x <u C, x, C) <= C, another ite the larger bound of its branches, or 2^64 - 1) | the count test as shadow.key-in's in-test of a range of length E = 2^a * n (section "Pair keys") | none |
| `shadow.key-aligned` (in `row.mgen`) | a pair-keyed shadow memory, j and d keys without a numeral outside the concat, 0 < a <= w + 1 | the alignment test k[a-1:0] = 0 as (X - Y)[a-1:0] = 0 on the offsets | none |
| `row.mgen-split` | j or d an ite, a leaf pair decided | the membership as a tree over the leaf pairs (true / false / the leaf's open test), then the hit, below, or one ite; each leaf's rule counted | the leaves' |
| `mem.gen-const` | body without tv, stride 1, an 8-bit cell | mset(M, d, n', body), n' = n at w = 64, zext(n) above, its low w bits below 64 when n's range is below 2^w | none |
| boundary (`MemOpTranslator`) | a read left over | the read equation above | none |

A wide read (`--seam-wide`) over an mgen is split into byte reads, each
read by the rules (no wide rule). A store over an mgen starts a new
store-map run (an mgen ends a run, as the other terms). The pair-key
write index (`shadow.key-index`, ShadowMemories.md 3.4) treats an mgen as
a barrier.
`mem.gen-const` is for byte cells only: the mset's value is one cell, and
seam-lean's model of mset is a byte memory's.

**`--seam-check`.** Every firing above is checked by the solver through
the boundary read equation (no firing is covered by a theorem):
`test/VC/box-set/seam-rules.mlir` checks each rule firing and not firing,
`seam-agree*.mlir` compare the verdicts with `--mem=lambda` and with the
expansion at an 8-bit index past the clamp (stride 4, n = 70 > 2^6; n >=
300 > 2^8 at stride 1; n = 0).

**Pointer companion.** `--ptr-companion` steps through a kept box.set
as through a memset: the set writes integers only, so the companion is
kept, and a cell the set overwrote fails the guard (any stride, any
count; `test/VC/box-set/ptr-companion.mlir`). sea-lower-fat-pointers
likewise leaves its companions as for an integer write.

**Export.** `sea-seam-export` refuses a program with a sea.box.set: mgen
has no schema node yet, and seam-lean no counterpart (stage 4; the rules
count as modelled only then).

### Measurement

A ramp written over L cells of a byte memory and read at one symbolic
cell below L (unsat), in three forms: the box.set as mgen (`all`), the
same box.set expanded into stores (`symbolic`) and a `sea.mem.fill` of
the same bytes (mfill, which expands it). Release build, z3 master;
proof: the size of z3's `(get-proof)` output.

| L | form | vc.dag-size | solve (s) | z3 rlimit | proof (bytes) |
|---|---|---|---|---|---|
| 64 | mgen | 25 | 0.001 | 138 | 1.6 K |
| 64 | stores / fill | 378 | 0.014 | 31,742 | 842 K |
| 256 | mgen | 25 | 0.001 | 138 | 1.6 K |
| 256 | stores / fill | 1,300 | 0.038 | 173,528 | 12 M |
| 1024 | mgen | 25 | 0.001 | 138 | 1.6 K |
| 1024 | stores / fill | 4,372 | 0.35 | 3,088,990 | 138 M |
| 4096 | mgen | 25 | 0.001 | 138 | 1.6 K |
| 4096 | stores / fill | 16,660 | 2.1 | 8,458,576 | none in 600 s, 16 GB |

The read is one `row.mgen` ite whose hit is the body at the cell number;
the expansion is a chain of L stores that the solver walks. A symbolic
count (n <= L) gives the same 30-node query. On synthetic jobs that
write 16-bit per-cell tags (two byte planes; values constant, ramp,
symbolic ramp, row coordinate; L = 64 .. 4096; R = 1 or 16 reads; a sat
twin of each), mgen answered all 48 jobs in at most 0.11 s (vc.dag-size
30 .. 330); the expansion answered 40 in up to 39 s (up to 87,538 nodes)
and timed out at 120 s on 8. The verdicts agree where both answer.
Hence `all` is the default; `symbolic` stays selectable. A keyed memory
that is not a shadow memory is expanded in both.

## Pair keys

A pointer-indexed shadow memory not of the per-object form gets pair keys
(docs/design/ShadowMemories.md, section 3): sea-lower-shadow retypes it to
`!sea.mem<!sea.key<w>, iC>` and keys every access. A set on it stays one
term: under `--seam` mgen over the keys, under `--mem=lambda` the
definition over the keys. sea-expand-box-set keeps it as it keeps an
address-indexed shadow set; under arrays and `--seam-box-set=symbolic` it
leaves a set it would expand for its second run, after sea-lower-shadow,
which expands it into stores over the keys (section "Encodings").
sea-lower-shadow rewrites it:

    %b = sea.ptr.base %p
    %d = sea.ptr.diff %p, %b
    %o = sea.zext %d : iw to i(w+1)
    %k = sea.shadow.key %b, %o                  (2w + 1 bits)
    %m = sea.select (n <u 2^(w-a)), n, 2^(w-a)  (the count)
    sea.box.set %S[%k] (%t) = 0 to %m stride 2^a { ... }

The count is left as it is when w - a >= 64 (no i64 count reaches the
clamp) or when it is a constant of at most 2^(w-a); a larger constant
becomes 2^(w-a), a constant still.

**Why it is the same set.** At the pointer level (the interpreter) the
set writes the cells (obj(p), off(p) + 2^a t) for t < min(n, 2^(w-a)),
the offset in w + 1 bits (no wrap). The key set follows the definition
of section "Semantics" at the index width W = 2w + 1: with k = j - d mod
2^W it writes the keys d + 2^a t for t < min(m, 2^(W-a)) = m, since m <=
2^(w-a) < 2^(W-a). Then:

1. Same count: m = min(n, 2^(w-a)), the pointer set's clamp.
2. No carry: off(p) <= 2^w - 1 and 2^a t <= 2^w - 2^a, so off(p) + 2^a t
   < 2^(w+1). The key d + 2^a t is concat(base, off(p) + 2^a t), the key
   of the cell (obj(p), off(p) + 2^a t), as for every other access
   (ShadowMemories.md 3.5: the key map is injective when bases differ).
3. Nothing else: a key j = concat(B', o') of another base is no cell of
   the run. k = (B' - B) 2^(w+1) + (o' - o) mod 2^W with o < 2^w and
   o' < 2^(w+1). For B' > B the sum does not wrap and is at least
   2^(w+1) - 2^w + 1; for B' < B it is negative and wraps to at least
   2^W - (2^w - 1) 2^(w+1) - (2^w - 1) = 2^w + 1. Either way k > 2^w,
   past the run's extent 2^a m <= 2^w.

So the key set writes exactly the image of the pointer set's cells, with
the same values (the body at the same t). `utils/derive-box-set.py`
checks it with z3 (`pair`: the key set read at any key equals the
pointer set, unsat at w = 1..6; `noclamp`: the count n instead, sat). It needs no premise beyond the
pair keys' own (LAYOUT: distinct bases). Without the clamp the key set of
a large count would pass 2^(w+1) and carry into the next base, the block
of an object placed right after (test/VC/box-set/pair-symbolic.mlir,
`@clamp`: a size-0 object and `--place-slots=none`; without the clamp the
VC answers sat there, and the replay cannot run the count: above the
interpreter's 2^20-cell limit, `vc.replay-impossible`, result unknown).

**Checks.** sea-lower-shadow's postcondition asks, for every set it keys,
that the run provably stays in its key's block (`keyRunBounded`, the
bound of `offsetIndex`: the key's offset bound plus 2^a (ub(count) - 1)
below 2^(w+1); a `select (x <u y), x, y` is bounded by both). A set on a
key written by hand (`!sea.key<w>` in the input) is kept by
sea-expand-box-set only when the same bound holds, else error
`shadow.key-step`; its expansion steps through `offsetIndex`, which
refuses the same way. `sea-run` refuses a step that carries when it runs
(`test/Interp/mem/box-set-key.mlir`).

**Rules.** The mgen rules read a set on pair keys like any other: a key
of another object is skipped by `shadow.key-apart` with the extent as the
range's length (uses: LAYOUT, as the other pair-key decisions); a set
whose body has no `t` (stride 1, byte cells) becomes an mset over the
keys (`mem.gen-const`), whose reads `shadow.key-in` decides. A read of the
same object keeps the membership open (`row.mgen`), with both parts on
the keys' offsets instead of the 2w + 1-bit difference k (test/VC/box-set/pair-key-in.mlir):

- Count (`shadow.key-in`). zext(k >>u a) <u zext(n) is floor(k / 2^a) <
  n, that is k < E = 2^a * n as integers. When E's bound 2^a * ub(n) is
  at most 2^(w+1) (so E < 2^(2w+1): E is the 2w + 1-bit term n << a),
  the test is k <u E, the in-test of a range of length E, which
  `shadow.key-in` rewrites under its own conditions (one object, no
  numeral outside the concat; ShadowMemories.md 3.6): the w-bit form when
  E <= 2^k with k < w, else the w + 2-bit form. ub(n) is n's range, else
  by shape: sea-lower-shadow's clamp ite(x <u C, x, C) is at most C,
  another ite the larger bound of its branches, any other count 2^64 - 1.
  So a symbolic count of a run of stride 2^a at w = 64 qualifies for a
  <= 1 unclamped and for every a clamped (2^a * 2^(64-a) = 2^64).
  Derived with z3 at w = 1..8, a = 0..w + 1 (`utils/derive-box-set.py`
  `keyin`; the step needs only 2^a * n < 2^(2w+1); the 2^(w+1) bound is
  shadow.key-in's; `keyin-nobound` is sat when n << a wraps).
- Alignment (`shadow.key-aligned`). concat(B, X) = B 2^(w+1) + X, so k =
  X - Y mod 2^(w+1) and k[a-1:0] = (X - Y)[a-1:0] for a <= w + 1, of any
  two keys (no base condition); the a-bit difference of the offsets' low
  bits (LowBits), which the simplifier often decides (a read at 4i).
  Derived likewise (`keyaligned`).

Both apply per leaf in `row.mgen-split` too, and only where `row.mgen`
builds its ite (`--seam-shadow-key-in=0` turns off the count rewrite,
`--seam-shadow-key-aligned=0` the alignment one). The hit keeps
the cell number k >>u a at 2w + 1 bits.

Measured (Debug build, z3 pin): 16 reads at symbolic offsets of a
4096-cell ramp of stride 2, with a second object's run: 330 nodes, solve
0.035 s, against 313 nodes and 0.020 s for the same program on an
address-indexed shadow memory, and 14,121 nodes for the stores of a
1024-cell set before (one read); that was before the two rewrites above.
With them, on a program of K claims, each x(o + 1) = x(o) + 1 for the
reads x(o), x(o + 1) of two adjacent cells at a symbolic o (K = 64 below),
over a run of 4096 cells with a symbolic count n <= 4096 (z3 pin,
rlimit, mean of 3 seeds; SMT-LIB bytes):

| stride | K | bytes before | bytes after | rlimit before | rlimit after |
|---|---|---|---|---|---|
| 1 | 64 | 81,187 | 74,706 | 55.8 M | 47.3 M |
| 2 | 64 | 171,568 | 109,042 | 58.6 M | 58.7 M |

With the count rewrite alone, stride 2 took 68.9 M: the alignment test
kept the 2w + 1-bit difference alive next to the new w + 2-bit compare.

Not done: the hit's cell number on the offsets (exact under the
membership: k = X - Y there), alignment by shape through the key's
concat (`genAlignedByShape`), and the per-base chain index jumping over
an mgen of another base (it is a barrier).

## Pass audit

sea.box.set is the first region op that survives the lowering (under
`--mem=lambda`, and under `--seam` for the sets mgen takes). Its body holds integer (and float) ops only, so the pointer and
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
| sea-expand-box-set (second run) | after sea-lower-shadow | the sets of pointer-indexed shadow memories left by the first run, expanded over their keys |
| sea-lower-shadow | no | pair-key memory: the key of its address, the count min(n, 2^(w-a)) (section "Pair keys"); postcondition: every set's run provably in its key's block |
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
| `--split` | | refused with `--mem=lambda` already; under `--seam` each part encodes the mgen term (checked: a split on an i1 after a symbolic-count set, both parts exact and unsat) |
| replay (pointer monitor, chain roots) | | an update like memset |

## Stages

| stage | content |
|---|---|
| 1 (done) | op, verifier, interpreter, expansion, lambda encoding, A-INB check, pass audit |
| 2 (done) | SeaM term `mgen(M, d, n, a, tv, body)` for data memories (exact, 64-bit index) and address-indexed shadow memories: read rules (hit, skip, unaligned skip, undecided ite, split over ites), the boundary read equation, `--seam-check`, `mem.gen-const` (a body without t, stride 1, byte cells -> mset); measured against fills and stores on ramp reads |
| 3 (done) | pair-key shadow memories: sea-lower-shadow keys the set's start and clamps its count; mgen and the lambda encoding over the keys; key-apart with the extent; the membership on the keys' offsets, shadow.key-in and shadow.key-aligned (section "Pair keys"). Not done: the hit's cell number on the offsets, alignment by shape through the key's concat, the per-base chain index over an mgen |
| 4 | the exported term and its model |

Until stage 4, sea-seam-export refuses a set.

## Open

- Non-power-of-two strides, 2-D runs, loads in the body, multi-cell
  elements on byte memories: each waits for a use.
- A data memory with an index below 64 bits under `--seam`: its run's
  A-INB range would need a length of 2^w units when n >= 2^w; refused
  (symbolic count) until a use shows how the premise should state it.
- ARM has no interval for a zero extension or a bounded nondet, so the
  extent of a symbolic count is rarely known: a hit or a count-decided
  skip of a symbolic count needs a numeral count today (a read decided by
  another object, or unaligned, needs none).
