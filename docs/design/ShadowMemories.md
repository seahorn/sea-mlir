# Shadow memories for application metadata

Status: rev 7. Arbitrary shadow memories (`sea.mem.nondet ... shadow`,
section 11, for the summary's havoc of a shadow memory in a loop's state)
are implemented. Stage 3 (parity with address keys, section 3.6) is
implemented, with w-bit in-tests and copy source keys (rev 6, section
9.4). Stage 1 (the contract) and stage 2 (pair keys, the rule
`shadow.key-apart`, the per-base chain index) are implemented; the
decisions of section 7 are taken. Release measurements of the
implementation are in section 9; the interim premise A-SHADOW-ROOM of
stage 1 is gone (section 4). Rev 2 changed, after review: the pair key
gets a spare bit (2w + 1 bits) and needs no placement gap (rev 1's claim
"bases differ by at least 2" is false); the range clause of the rule
states its side condition; the key is a dedicated value, not an address
made by `sea.addr.from_int`; the premises of loaded keys are named; cost
parity needs a per-base index of the write chain.

A `shadow` memory was a tool's memory: `sea-lower-tracking` makes one per
tracked memory, keyed by `sea.ptr.base`, and SeaM reads it by object
identity (SeaM-null.md, "Shadow memories"). Applications already use the
attribute for their own metadata (tags, owners, written-counters, one cell
per data byte), and three things went wrong:

1. Cost. A shadow memory that holds per-byte metadata of K objects is
   resolved against every write to every object: the VC grows with K^2.
   One shadow memory per object, or a plain memory under A-SEP, grows
   with K (measurements in section 9).
2. Disagreement. The interpreter checked the bounds of shadow accesses like
   data accesses (an access outside its object stopped the run); the VC
   did not (a shadow access is not a program access). `sea-vc` could report
   a confirmed `sat` whose input stops `sea-run` with a memory error.
3. Contract. The docs said "no value depends on it (the interpreter ignores
   it)"; the interpreter did not ignore it and applications assert on
   shadow values, which works. Range operations (memset, memmove,
   memhavoc, fill) on a shadow memory were counted as program accesses
   under A-INB (OpSem.cpp `accessRange`), and a keyed shadow memset warned
   `vc.seam-companion-unmirrored`.

The decision: `shadow` is a supported memory for application metadata
with one contract, the same in the interpreter, the VC and every job, and
an encoding that costs what the internal metadata memories cost.

## 1. The contract

A shadow memory is a memory version whose Mem-SSA chain starts at
`sea.mem.const %v shadow` (every cell %v) or `sea.mem.nondet ... shadow`
(every cell arbitrary, section 11). Its index type decides what a key is.

**Pointer index (`!sea.mem<!sea.ptr<w>, iC[, layout]>`).** A total map
from keys (object, offset) to cells. The key of an access through pointer
`p` is p's object and p's offset; an access of k cells covers the keys
(obj(p), off(p) + j) for j < k, and a range operation of n units from p
covers (obj(p), off(p) + j) for j < n. Two keys are the same cell iff they
have the same object and the same offset. No key is out of bounds: null,
an object of size 0, an offset past the end, a freed object and a
`sea.ptr.nondet` object are keys like any other.

Offsets past 2^w - 1. `off(p)` is the pointer's offset (w bits, as
`sea.ptr.add` makes it); `off(p) + j` can pass 2^w - 1 in a multi-cell
access or a range. Stage 1 stops `sea-run` there (not defined). Stage 2
defines it (open question 2): no wrap (a cell of the same object that no
pointer reaches directly; the recommendation) or wrap modulo 2^w.
A range from before its object (`buf - 1`) therefore misses the
object's first cells: section 3, "Ranges that start before their object".

**Address index (`!sea.mem<!sea.addr<w>, iC[, layout]>`).** A total map
from w-bit integers to cells, as any address-indexed memory: the cell of
key a + j is at a + j modulo 2^w. No object is involved. This is the form
for metadata keyed by integers (`sea.addr.from_int` of an index), and it
is what SeaHorn's exported shadow roots already are.

**Values.** Shadow cells hold ordinary values. Asserts, assumes, branches
and data may depend on them; a value loaded from a shadow memory may be
stored into a data memory. What `shadow` changes is the key and the
absence of a memory-safety condition on the access, nothing about values.

**Accesses.** A shadow access is not a program access:

- the interpreter checks no bounds, null or liveness of it, and counts
  the accesses with a cell outside its object (`interp.shadow-outside`);
  alignment promises are still reported (`interp.align-promise`);
- the VC states no A-INB condition for it, and `seam.premises` does not
  count it (loads, stores and range operations alike); only an access
  whose memory operand is statically a shadow chain is exempt (a data
  memory whose start term equals a shadow one keeps its accounting);
- `sea-check-inb` puts no check before it (stage 1's interim premise
  A-SHADOW-ROOM, which counted and checked some of them, went with pair
  keys: section 4);
- SeaM applies no premise rule to it (no A-SEP, A-NULL, A-NOWRAP, ARM
  skip by objects, size-0 vacuity).

A program whose only "violations" are shadow accesses outside their
objects is memory-safe.

**Premises.** None about bounds (stage 1's interim A-SHADOW-ROOM went
with pair keys, section 4). The pair encoding (section 3) uses one
LAYOUT fact, already a postcondition of `sea-place-static`: two objects
have different bases. What keys of some pointers rest on, all already
named and reported elsewhere, none new:

- A key through a pointer loaded from memory takes its object from the
  fat-pointer offset companion (sea-lower-fat-pointers): right under
  `ptr-meta-intact`, which the lowering states (an integer store or a
  partial pointer store over a pointer leaves the old companions;
  LowerFatPointers.cpp, contract) and reports when the program can break
  it. Not discharged by any job today. `is_modified` of a loaded pointer
  in sea-lower-tracking rests on the same.
- A pointer read from a never-written cell has companions 0 (default
  `ptr-meta-root=zero`), so its base is its own address: its key may meet
  any other key. That can give a sat the replay does not confirm, not a
  wrong unsat (hypothesis: the key is unconstrained in the VC, a
  superset of the interpreter's behaviors; to check with a test).
- A key through `sea.ptr.index` with no-wrap flags: the offset companion
  is computed with the front-end's trusted promises (PtrIndex.md), as for
  data accesses; `sea-vc --check-ptr-index` asserts them.

## 2. Alternatives for the key

| key | interpreter | VC | cost of per-byte metadata of K objects | premise |
|---|---|---|---|---|
| address (stage 1's VC) | needs addresses: the abstract interpreter has none | the array over addresses | K^2 (no cross-object rule) or K under A-SEP | A-SEP for linear cost; disagrees with the interpreter outside an object's room (`vc.shadow-address-keyed`) |
| address, accesses restricted to the object's room | stop outside the room | address array; cross-object pairs decided by the room | K | a new premise ("shadow keys in room") and a job to discharge it |
| (object, offset), 2w-bit key concat(base, offset) (rev 1) | natural | a carry out of the offset half lands in base + 1, which can be another object's base (size-0 objects, compact layout, `--place-in`) | K | unsound without a placement gap that does not hold |
| **(object, offset), (2w + 1)-bit key concat(base, 0:i1, offset) (chosen)** | natural: `(obj << (w + 1)) \| off` | the keys of base n lie in [n 2^(w+1), (n + 1) 2^(w+1)): distinct bases suffice | K | none (LAYOUT: distinct bases) |
| one memory per object, made by a pass | natural | split-shadow | K | none, but only when each key's object is known syntactically (a select of two objects or a loaded pointer has no single memory) |

Why not addresses with a premise: the requirement is a metadata memory
whose answers rest on no pointer premise. An address-keyed map can only be
made linear by a premise about the keys (A-SEP, or a room premise), and
then the metadata check rests on the program's bounds again, which is
often what the metadata is meant to check.

## 3. Encoding (stage 2)

### 3.1 The key value

A dedicated op and index type, `%k = sea.shadow.key %b, %o : !sea.ptr<w>,
i(w+1) -> !sea.key<w>`, a value of 2w + 1 bits: concat(address of the base
b, the (w + 1)-bit offset o) after placement, (object of b, o) before (the
interpreter). sea-lower-shadow makes b = `sea.ptr.base p` and o =
zext(`sea.ptr.diff p, b`); `offsetIndex` steps a key by stepping its
offset operand (the passes that walk the cells of an access or a range
need no key add op). That step equals the key's own meaning (the whole
2w + 1 bits plus the step) only while offset + step stays below
2^(w+1), so `offsetIndex` proves it from the offset's bound (zero
extensions, constants, sums, selects) and refuses otherwise
(`shadow.key-step`, the pass fails): every sea-lower-shadow key passes, for accesses of at most 2^w + 1 cells; a
hand-written key with an unbounded offset does not (test/VC/shadow/
key-step.mlir). A shadow memory of the pair form is
`!sea.mem<!sea.key<w>, iC, layout>`. Why not `sea.addr.from_int` of a
concat (rev 1): `sea-vc --ptr-mode=auto` classifies the input before the
lowering, so an opaque-mode program would see an int-to-ptr made by the
lowering and stop (`vc.int-to-ptr`); and `AddrType` is capped at 64 bits.
A key is no address and no pointer: it is never dereferenced, never
converted back, so it is no provenance escape in opaque mode (the VC
reads the base through ADDR, an observation; test: pair-keys.mlir,
`vc.ptr-mode: opaque`). No folder: a key is no integer constant.
check-semantics.py checks the placed form at widths 1..64.

Preconditions of a key. sea-lower-shadow's keys meet both; a hand-written
program may break them.

- The base is the start of its object (`sea.ptr.base`). The abstract key
  (object, offset) has no room for the base's own offset, and the placed
  key concat(address of base, offset) differs from it: with base p + 4,
  the abstract key would equal the key of (p, offset), the placed one
  would not. `sea-run` refuses an abstract (`!sea.ptr`) base with a
  nonzero offset (status error); an `!sea.addr` base (a placed program)
  is not checked: an address carries no object start. There is no static
  check: after sea-lower-fat-pointers and canonicalize a valid base can
  be `sea.ptr.add` of a nonzero constant (p + 4 - 4). The VC checks
  nothing: it computes concat(address of base, offset) for any
  base, and SeaM reads that term like any other key (a program with
  `assume n = 4` and keys at p + n and p: unsat, where the abstract
  interpreter without the refusal failed the assert).
- A step through the cells of a key, key + j for a multi-cell access or
  a range (memset, memmove, memhavoc, mem.fill, box ops), stays below
  2^(w+1) in the offset. `offsetIndex` refuses a step it cannot bound
  (`shadow.key-step`, above). `sea-run` refuses one that carries at run
  time, on abstract and placed keys and on pointer indexes alike (status
  error, `shadow key step: ... carries out of the key's w + 1 offset
  bits`, or `... of the pointer's w + 1 offset bits`). The VC steps
  keys in 2w + 1 bits and does not check: a carry gives
  concat(base + 1, ...), which is in no object under the default
  placement and is the key of an object of base + 1 under a compact one
  (`--place-slots=none` after a size-0 object). That is a precondition
  of the program, not a VC check: a sat that rests on it does not replay
  (`vc.replay-impossible`), an unsat may rest on it.

### 3.2 `sea-lower-shadow` (new pass)

Abstract programs only, in `addVCLowerMemory` before `sea-lower-tracking`
and `sea-lower-fat-pointers` (which lowers what the key reads). For each
pointer-indexed shadow memory class (`MemoryRoles`):

- **Per-object form**, kept as it is: every access of the class is a
  single-cell load or store whose key is a `sea.ptr.base` result (no range
  operation, no multi-cell access). The key (obj, 0) is the object's base;
  the memory stays pointer-indexed, placement makes it the address-indexed
  memory of tracking, and SeaM decides it by `shadow.distinct-base`. This
  is sea-lower-tracking's encoding: user per-object metadata costs exactly
  what tracking costs.
- **Pair form**, otherwise: the class becomes `!sea.mem<!sea.key<w>, iC,
  layout>` (the same cell type and layout, root still `sea.mem.const %v
  shadow`), every key p becomes `sea.shadow.key %p`, and range lengths
  are zero-extended to 2w + 1 bits. Multi-cell accesses and range
  operations stay as they are: their cells are k + j in (2w + 1)-bit
  arithmetic, so offsets do not wrap (the spare bit holds the carry),
  which is open question 2's recommendation. A memmove between two pair
  memories is kept. A `sea.box.set` gets the key of its start and the
  count min(n, 2^(w-a)), the pointer set's clamp, so its run stays in the
  key's block (BoxSet.md, "Pair keys"). Strong `sea.print.mem` of the
  class gets the key like a load.

### 3.3 SeaM rule `shadow.key-apart`

A key normalizes to `concat(B, 0:i1, x) + c`, B's summands one registered
base plus terms that cancel (the fat-pointer base `p - off(p)` leaves `x +
(0 - x)`), x a w-bit term, c a numeral. Over the layout equations, the
keys of base n lie in the block [n 2^(w+1), (n + 1) 2^(w+1)) when x + c <
2^(w+1), which holds when c < 2^w (x < 2^w). So:

- two keys with different placed base numerals and c < 2^w each are
  different cells;
- a key `concat(B_j, 0, x_j) + c_j` is outside a range [d, d + n) with
  `d = concat(B_d, 0, x_d) + c_d` of another base when the range stays in
  its block: `c_d + n <= 2^w + 1` (the rule checks it: c_d = 0 at range
  starts, n a zero-extended w-bit length or a numeral). Without the side
  condition the clause is false: with w = 8, d = concat(10, 0, 255) + 255
  and n = 256 (rev 1's 2w-bit key) reaches concat(12, 0).

Uses: LAYOUT (distinct bases; `--seam-check` states it as the layout
equations, `SeaOpSem::firingPremise`). It decides ROW skips, R-ABORT
entries, WOW-COMMUTE and the memory-operation skips (`decideIn` /
`decideInPair` with `inb = false`). Same base: the keys are decided on
`zext(x) + c` against `zext(y) + d` by the premise-free rules; an
undecided pair stays an equality the solver gets.

### 3.4 Per-base chain index (cost parity)

Section 9: with the rule, the size is linear, but the read-over-write walk
of a load still visits every write of the shared chain (K^2 M cheap skips);
split-shadow walks only its own. SeaM gets an index: for a write term over
a pair-keyed shadow memory whose key has a known base, the previous write
of the chain with the same base, or a write with an unknown base (which
stops the jump). A read with a known base walks the jump links: every
skipped write has another base, so `shadow.key-apart` would skip it one by
one; the index skips them at once (same decisions, same term). Built
incrementally as write terms are made (one map lookup per write). The same
index could serve data memories under A-SEP; not proposed here.

### 3.5 Interpreter

Stage 1 (done): `Buffer` records whether its root is a shadow
`sea.mem.const`; `Interpreter::shadowKey` makes no check and returns
today's key `(obj << w) | (off + j)`, stopping on a cell past 2^w - 1.
Stage 2: `(obj << (w + 1)) | (off + j)`, offsets without wrap, the VC's
key bit for bit up to the base. The map stays sparse.

Agreement. On every shadow access whose key is through an SSA pointer
(allocation, global, null, `sea.ptr.nondet`, through ptr.add, ptr.index,
select and block arguments), `sea-run` on the input program and `sea-vc`
(replay of the lowered program, `--replay-original`) agree: (object,
offset) to `concat(base(object), 0, offset)` is injective when bases
differ. Through a loaded pointer they agree under the premises of section
1. `--replay-original` runs the input program, whose keys are (object,
offset) already: no decoding. The replay of the lowered program prints a
key as `<object>+<offset>`, decoded through the placement.

### Ranges that start before their object

No wrap has a consequence for a range whose start pointer is before its
object (offset negative as a signed number, e.g. `buf - 1`): its offset
is 2^w - k, and its cells are (object, 2^w - k + j), past 2^w - 1. A
memset of n cells from `buf - 1` writes none of buf's cells 0..n-2 that
it seems to cover. That is the contract, and sea-run agrees (it counts
such an access in `interp.shadow-outside`), but a client's claim over the
marks then misses writes it meant. Two aids, neither changing the
semantics:

- Warning `shadow.range-before-object` (sea-lower-shadow): a range
  operation of a pair-form memory (memset, either shadow side of a
  memmove, memhavoc, mem.fill, box.set) whose start offset is a constant
  negative number: an allocation, a global, a `sea.ptr.base` or null
  through `sea.ptr.add` of constants and `sea.ptr.index` of constant
  indices. Constants only (no false alarms; a symbolic start is the
  job's), and not when the object has a constant size above the offset
  read unsigned (the start cell is in an object of more than 2^(w-1)
  units, as the job's dereferenceable disjunct below).
- `sea-vc --check-shadow-start` (`sea-check-shadow-start`, before
  sea-lower-shadow): a job of its own, like `--check-align` and
  `--check-ptr-index`: before each such operation, `sea.assert (len == 0)
  | (sea.ptr.diff p, (sea.ptr.base p)) >=s 0 | sea.ptr.dereferenceable p,
  1`, named `sea.shadow.start`
  (`replay: assert-op: ... name=sea.shadow.start`); the program's own
  asserts dropped. Unsat: no execution (within the bound) starts a shadow
  range before its object. A job rather than extra asserts in the
  program: it answers its own question whatever the property, and a sat
  is always a start violation; the same reasons as the other jobs that
  drop the program's asserts. Every execution it finds is one sea-run
  counts in `interp.shadow-outside`: sea-run's start cell is outside when
  the pointer is null, its object dead, or off >=u size
  (`Interpreter::shadowKey`); the assert fails only when the length is
  not 0 (a range of length 0 touches no cell, and sea-run counts none),
  the offset is negative, and `dereferenceable p, 1` is false, which is
  null or off >=u size. The last disjunct is what makes this hold for an
  object of more than 2^(w-1) units: a start offset in [2^(w-1), size)
  reads negative but is a cell of the object, which sea-run does not
  count; it is not flagged (a negative offset at or past the size is). A
  dead object's start cell is outside for sea-run and not flagged here:
  that is liveness, not a start before the object. The converse does not
  hold: a range that runs past the end is outside too, and intended. No pair-form range
  operation: warning `check-shadow-start.none` (the unsat says nothing).
  Abstract programs only (`vc.check-shadow-start-config`). Multi-cell
  loads and stores from before the object are not checked (not range
  operations).

### 3.6 Parity with address keys (stage 3)

Stage 2 left pair keys at 1.4x the VC size and 2.3x the solve time of the
same program on a plain memory under A-SEP (section 9.1). Two sources,
each removed by an exact rewrite (SeaM; `--seam-check` checks the
firings):

- The fat-pointer base. sea-lower-shadow's key reads `sea.ptr.base p` and
  `sea.ptr.diff p, base`, which sea-lower-fat-pointers makes p + (0 -
  off(p)) and off(p) - off(base): the summands x and 0 - x stayed in the
  key's base (a pointer node) and offset (a sum). `ptrindex.cancel-neg`
  drops a node's index pairs (x, s), (0 - x, s); `add.cancel-neg` drops x
  and 0 - x in a sum. Both are identities mod 2^w and general: any VC
  with the pattern changes (`--seam-cancel-neg=0` turns them off; the
  query-diff of section 9.3 shows what changes).
- 2w + 1-bit compares. A read of a range at a key of the range's own
  object tested (concat(B, x) - concat(B, y)) <u n at 2w + 1 bits;
  `shadow.key-in` tests (zext_{w+2}(x) - zext_{w+2}(y)) <u n[w+1:0]
  instead. Derived with z3 at w = 1..16: equivalent for n <= 2^(w+1) +
  1, not at 2^(w+1) + 2 (w >= 2); the rule asks n <= 2^(w+1) on n's
  range (on a box.set's run, also on the clamp bound; BoxSet.md, "Pair
  keys");
  both keys have the same base object (the same term up to cancelling
  summands) and no numeral outside the concat. A store's compare
  concat(B, x) = concat(B, y) becomes x = y (`shadow.key-eq`), on the
  unextended w-bit offsets when both sides are zero extensions of w bits
  or numerals below 2^w. `--seam-shadow-key-in=0` turns both off, and
  the count test of a box.set's run as this in-test; its alignment test
  on the offsets (`shadow.key-aligned`) has its own switch,
  `--seam-shadow-key-aligned=0` (docs/design/BoxSet.md, "Pair keys").
- w-bit in-tests. The w + 2-bit form is exact but costs the solver when
  the two offsets share a symbolic summand, the usual case of a run and a
  read at a row offset A + c: z3 cancels A in the w-bit difference
  (A + b) - (A + c), not in zext(A + b) - zext(A + c), so every (read,
  range) pair bit-blasts a w + 2-bit subtractor of uncancelled sums.
  `shadow.key-in` uses the w-bit form when n <= 2^k for some k < w (n's
  range): with x, y the low w bits of the offsets X, Y, hx, hy their bit
  w, D = x - y and borrow = (x[w-1:k] = 0 and x[k-1:0] <u y[k-1:0]),

  `D <u n  and  hx = hy xor borrow  and  not (hy and borrow)`

  (X - Y = (hx - hy - borrow) 2^w + D when D < n; derived with z3 at
  w = 1..10, every k < w). The borrow keeps the corner exact: a range that
  passes offset 2^w - 1 covers the cells past it, not the object's first
  cells (test/VC/shadow/key-in-low.mlir). It compares k bits of the two
  offsets, shared by all pairs of a read and a range, and is left out when
  the range ends by 2^w: by Y's bound (ub(Y) + n <= 2^w), or by its shape,
  y = R + c with R's low m bits 0 and c + n <= 2^m (a run in an aligned
  row: R <= 2^w - 2^m), or when y's low k bits are 0 by shape. Offsets of
  sea-lower-shadow keys are zero extensions (hx, hy = 0). Otherwise the
  w + 2-bit form stays.
- Residues (`shadow.key-in-residue`). When the low m bits of x and y are
  known by their shape (x = R + c, R's low m bits 0), D's low m bits are
  the residue (c_x - c_y) mod 2^m; if that residue is at least n's upper
  bound, D >= n and the in-test is false. A row-strided read
  (x = 32 i + 4096 r + c1) against runs at 4096 r + c2 is decided for
  every pair with (c1 - c2) mod 32 at least n, which the w + 2-bit form
  left to the bit-blaster's constant folding: with the w-bit difference
  z3 cancels 4096 r at the word level and no longer sees the constant low
  bits, so those pairs bit-blasted (section 9.4).
- Reads through a copy. A read at k through mcopy(d, s, n) reads the
  source at s + (k - d) (copySource), a sum of three keys at 2w + 1
  bits that no rule decides: the source chain's in-tests were 2w + 1-bit
  compares. `shadow.key-copy`: when k and d are keys of one object and s
  a key, none with a numeral outside the concat, and ub(S) + n <=
  2^(w+1), the source key is concat(B_s, S + (X - Y)) at w + 1 bits.
  Exact where it is read, in the copy's hit (X - Y is an integer in
  [0, n) there; derived with z3 at w = 1..8). The key keeps the pair
  form, so key-apart, the index and key-in apply in the source chain;
  its offset is no zero extension (hx is bit w of S + (X - Y)).
  `--seam-shadow-key-copy=0` turns it off.
- Offsets in the copy's source key. In concat(B_s, S + (X - Y)) the
  offsets X = zext(x), Y = zext(y) of sea-lower-shadow keys are zero
  extensions of w bits, and with a row r in both (x = r + t, y = r) the
  difference zext(r + t) - zext(r) is w + 1-bit arithmetic the solver
  does not cancel; the key's bit w then needs that subtractor and an
  adder. Two exact forms: when S = Y (a copy between equal offsets,
  the same term) the offset is X; otherwise `shadow.key-copy-diff`
  writes X - Y as zext(x - y), x - y at w bits with the summands x and y
  share dropped (as a multiset, numerals combined: (r + t + c) - (r + c')
  is t + (c - c')). Exact in the copy's hit, where the rule is read:
  the hit is (concat(B, X) - concat(B, Y)) <u n with n <= 2^(w+1), and
  X < Y would borrow from B, a difference of at least 2^(2w+1) - 2^w; so
  x >= y and x - y does not wrap (no premise; without the hit,
  zext(r + t) - zext(r) is not zext(t) where r + t wraps).
  `utils/derive-shadow-keys.py` derives it with z3 at w = 1..8
  (copy-diff, copy-diff-wide, copy-diff-nohit, copy-shared;
  test/Dialect/Sea/shadow-keys-derive.test runs w = 1..6). Under
  `--seam-shadow-key-copy`.
- Nested row pointers (`add.cancel-neg-sum`, `ptrindex.cancel-neg-sum`).
  A pointer (a + r) + i, an add over a row pointer, has p's summands
  flat (r, i) but off(p) = r + i one sum, so the key's base p + (0 -
  off(p)) kept r + i + (0 - (r + i)): no plain x, 0 - x pair, pairKey
  saw no registered base alone, and every in-test of the key was a
  2w + 1-bit compare. A summand 0 - x with x = x_1 + ... + x_k + cx now
  cancels against x_1, ..., x_k among the sum's other summands (a
  multiset) and takes cx from the numeral; in a node, against the
  summands of the indices of the same stride s (each index split one
  level), cx * s from the node's numeral. Identities mod 2^w (z3:
  cancel-sum, cancel-stride, k = 1..3). The two rewrites are under
  `--seam-cancel-neg`; the stride's indices are rebuilt only when a sum
  cancels, so a node without the shape is unchanged. pairKey's reading
  of a key base cancels both forms regardless of `--seam-cancel-neg`
  (as it did the plain form): it reads the base, it does not rewrite it.

The three labels `add.cancel-neg-sum`, `ptrindex.cancel-neg-sum` and
`shadow.key-copy-diff` are new to seam-lean's rule inventory: the first
two extend `add.cancel-neg` / `ptrindex.cancel-neg`, the third belongs
with `shadow.key-copy` (a known gap: no pair-keyed shadow model there).

Not changed: a havocked range's reads and their Ackermann constraints
compare 2w + 1-bit keys (section 9.3: 1.17x the size of the plain
program, the same constraints and times).

## 4. Refusals

`sea-verify-shadow` (stage 1, done) runs first in the VC lowering after
sea-lower-seaimp; the interpreter runs the same check before a run, so
both refuse the same programs. Each refusal is an error with its own
kind.

| kind | refused | why | stage |
|---|---|---|---|
| `shadow.mixed-chain` | a memory value that may be a shadow version on one path and a data version on another | one value with two semantics (checks, keys) | 1 |
| `shadow.memmove-mixed` | a memmove between a shadow memory and a data memory, either direction | the two sides have different contracts; copy through loads and stores | 1 |
| `shadow.pointer-cell` | a pointer- or address-valued load, store or strong print of a shadow memory | metadata cells are integers; a pointer in one would need fat-pointer companions with no data access to mirror | 1 |
| `summarize.shadow-state` | sea-summarize-loops on a loop whose state (or a post exit's values) holds a memory that is shadow on some runs and data on others: the loop is not summarized | no fresh value has both roles. A shadow memory alone gets an arbitrary shadow memory (section 11), for the loop write rules too (LoopWriteRules.md, section 4.5) | 1, narrowed in rev 7 |
| `shadow.tracked` | a `tracked` update of a shadow memory, `is_modified` / `reset_modified` of one | tracking of metadata is not defined; harmless today (the interpreter and sea-lower-tracking treat it as data tracking), refused when a use is not seen | 2 |
| `shadow.key-from-int` | a key of a pointer-indexed shadow memory that may come from `sea.ptr.from_int` of a non-zero value | a diagnostic, not a soundness guard: the abstract interpreter already stops on such a pointer. The message points to address-indexed shadow memories for integer keys | 2 |
| `shadow.layout` | a shadow memory of `aligned` or `unaligned` layout | not needed yet | 2 |

Passes that change for the contract (stage 1, done): `sea-check-inb` puts
no check before a shadow access (a memmove per side);
`sea-guard-null-memhavoc` leaves a shadow memhavoc alone, and the
interpreter does not run a shadow memhavoc of null as the
`--memhavoc-null` no-op (null is a key like any other);
`sea-drop-fresh-memhavoc` leaves every shadow memhavoc alone (a memhavoc
of null alone has no allocation, and its freshness test held vacuously:
rev 1 wrongly said a constant start kept it); `sea.mem.fill` of a shadow
memory is a range operation like memset.

Stage 1 interim (gone with stage 2): until pair keys, the VC keyed a
pointer-indexed shadow memory by address while `sea-run` keyed it by
(object, offset); an access outside its object could meet another
object's cell in the VC only (two 4-byte allocas a, b with b placed 8
below a; shadow[a] = 1, shadow[b + 8] = 2; assert shadow[a] == 2 fails in
`sea-run`; the address-keyed VC answered unsat). Stage 1 therefore named
the premise A-SHADOW-ROOM (every such access in its object), counted it
and checked it in `--check-inb`. With pair keys the same program is sat
in every layout and replays (test/VC/shadow/pair-keys.mlir), and the
premise, its counts and its checks are removed (the `check-inb` manifest
keeps `shadow_room`, always 0, since fields are only added).

Stage 2 refusals, in sea-lower-shadow: `shadow.key-from-int`,
`shadow.tracked`. Not implemented: `shadow.layout` (no use needs it
yet). sea-place-static refuses a
pointer-indexed shadow memory that sea-lower-shadow (or
sea-lower-tracking) did not mark of the per-object form
(`place.shadow-unlowered`): a hand pipeline that skips the pass cannot
place an address-keyed one.

## 5. What changes for internal memories

| memory | made by | keys | SeaM | Ackermann |
|---|---|---|---|---|
| tracking shadow | sea-lower-tracking | `sea.ptr.base`, one cell per object | shadow: no premise rule, `shadow.distinct-base` (LAYOUT) | reads resolve to the constant start (row.const-array): no array is lowered |
| fat-pointer companions | sea-lower-fat-pointers | the data access's address | keyed, exempt from their own A-INB when a data access of the same kind and address mirrors them (A-INB shared with the data access) | like data |
| application shadow | the program | (object, offset) | shadow: no premise rule; per-object form `shadow.distinct-base`, pair form `shadow.key-apart` (LAYOUT) | const start: as tracking. A memhavoc'd range: its array is read only at keys of its own base, so its pairs are same-base pairs as in the split form (pinned by test/VC/shadow/pair-havoc.test: the same constraints as split) |

The companions are cheap because they share the data access's A-INB.
That is a premise, which application metadata must not rest on; the cost
target for application metadata is tracking's (per-object) and the
split-per-object form's (per-byte), both premise-free.

For internal memories nothing changes: sea-verify-shadow and sea-check-inb
run before sea-lower-tracking (they see only the program's own shadow
memories), sea-lower-shadow will too, and the new rule fires only on pair
keys. A program without shadow memories gets the same queries (gate plan).
`sea-run` on a program lowered by sea-lower-tracking (a shadow load at
`sea.ptr.base` of null or of a freed object) no longer stops there
(CHANGELOG).

## 6. `keyed` versus `shadow`

`keyed` is a layout (a cell of any width at every index unit, independent
cells); `shadow` is a role (metadata keys, no memory-safety condition).
They combine:

- per-byte metadata of one unit: `!sea.mem<!sea.ptr<64>, i8>`, shadow;
- per-byte metadata wider than a unit (a 16-bit tag per byte):
  `!sea.mem<!sea.ptr<64>, i16, keyed>`, shadow;
- per-object metadata: either, single-cell loads and stores at
  `sea.ptr.base` (tracking's form);
- metadata over integer indices: `!sea.mem<!sea.addr<64>, iC[, keyed]>`,
  shadow;
- data that wants wide cells per address: `keyed` without `shadow`, a data
  memory under A-INB like any other.

SeaM reads every keyed access as a fat-pointer companion and warns
`vc.seam-companion-unmirrored` when no data access mirrors it, then counts
it as a program access. Stage 1 rewords the warning (it names the shadow
form for metadata). Open question 4 proposes marking companion roots so the
warning fires only for a companion that lost its mirror.

## 7. Decisions (the recommendations were taken)

1. **Key representation.** A dedicated `sea.shadow.key` op and
   `!sea.key<w>` index type (2w + 1 bits, admitted in opaque mode, no
   address cap change), or `sea.addr.from_int` of a concat with the
   `AddrType` cap raised to 129 and the pointer mode chosen after the
   lowering. Recommendation: the dedicated op and type (one new op:
   Semantics.cpp, check-semantics.py, roundtrip and interpreter tests).
2. **Offsets past 2^w - 1.** No wrap (the spare bit; a cell no pointer
   reaches directly), wrap modulo 2^w (a split range term per symbolic
   range), or an error in both tools (stage 1's interpreter behaviour; the
   VC would need an obligation). Recommendation: no wrap.
3. **Per-base chain index** (section 3.4) as part of stage 2, judged by
   Release measurements against split-shadow (several runs).
   Recommendation: yes; without it the shared form stays K^2 M in VC time.
4. **Companion marking.** Recommendation: mark companion roots in
   sea-lower-fat-pointers; drop the warning for unmarked keyed memories.
   Separate change.
5. **Unknown initial metadata** (`sea.mem.nondet ... shadow`).
   Recommendation: not until a use. The use came (the summary's havoc of
   a shadow memory in a loop's state); section 11.
6. **Cancellation of `x + (0 - x)` in the normalizer.** Recommendation:
   inside the rule in stage 2; a global normalization changes tracking's
   queries and is its own change.
7. **Stage-1 interim**: address keys with the counted premise
   A-SHADOW-ROOM, discharged by `--check-inb` (under the
   conditional-soundness rule). Alternatives: refuse
   pointer-indexed shadow memories not of the per-object form until stage
   2, or keep the interpreter's bounds checks for them. Recommendation:
   keep the premise; it costs one check per access in the discharge job
   and no change to a program without such memories.

## 8. Plan

1. **Contract, no new keys** (done): OpSem range accounting and the static
   shadow class, the keyed mirror check, the reworded warning, the rowMemOp
   comment; `MemoryRoles` and `sea-verify-shadow` (mixed-chain,
   memmove-mixed, pointer-cell) in the lowering and the interpreter;
   sea-check-inb, sea-guard-null-memhavoc, sea-drop-fresh-memhavoc,
   sea-summarize-loops; the interpreter without checks
   (`interp.shadow-outside`, per executed access); the interim premise
   A-SHADOW-ROOM with its checks; docs and CHANGELOG.
2. **Pair keys** (done): `sea.shadow.key` and `!sea.key<w>` (semantics,
   check-semantics.py, roundtrip, verifier and interpreter tests);
   sea-lower-shadow (per-object and pair forms, its refusals, the
   per-object mark and placement's guard); interpreter keys with the spare
   bit and its prints; `shadow.key-apart` with its side condition;
   `shadow.key-index` (the per-base chain index, `--seam-shadow-index`);
   the removal of A-SHADOW-ROOM. Tests (test/VC/shadow/): pair-keys.mlir
   (the alias case sat in every layout with `--replay-original
   match=yes`; carries past offset 2^w - 1 from an object and from null
   into an object placed one unit above, with `--place-slots=none`; the
   opaque default pointer mode; the rule and its `--seam-check`),
   pair-linear.test (shared linear in K and equal to split; the index and
   its `--seam-check`), pair-havoc.test (havocked metadata: the VC size and
   the Ackermann constraints of split), range-not-access.mlir,
   check-inb-shadow.mlir, test/Interp/mem/shadow*.mlir.
3. **Parity** (done; section 3.6): the fat-pointer base cancels, and
   same-object compares narrow to the offsets. Loose ends of stage 2: weak
   prints of pair-keyed memories in the replay, the loaded-pointer keys
   characterized by a test (loaded-keys.mlir).
4. **Companion marking** (~100 + tests), open question 4.

## 9. Measurements

### 9.1 Stage 2, Release

`shadow_asep`-style programs (test/VC/Inputs/shadow-asep.py): K objects of
M * R bytes, M memsets of R bytes per object, then one load per object at
a symbolic offset below its size, all asserted non-zero (unsat). M = 16,
R = 8. Forms: **shared** (one `sea.mem.const 0 shadow` memory: pair
keys), **shared, no index** (`--seam-shadow-index=0`), **split** (one
shadow memory per object: pair keys too, as its memsets leave the
per-object form), **plain** (one data memory: A-SEP, address keys).
`sea-vc --lower --seam --dag-stats`, Release build of the branch, 3 runs
each (median; the spread was within 0.002 s for vc-time and solve-time);
times in seconds, wall includes the process.

| K | form | vc.dag-size | ack constraints | vc-time | solve-time | wall |
|---|---|---|---|---|---|---|
| 8 | shared | 725 | 0 | 0.016 | 0.025 | 0.097 |
| 8 | shared, no index | 725 | 0 | 0.017 | 0.025 | 0.097 |
| 8 | split | 725 | 0 | 0.016 | 0.025 | 0.096 |
| 8 | plain | 523 | 0 | 0.012 | 0.015 | 0.071 |
| 16 | shared | 1,372 | 0 | 0.028 | 0.044 | 0.150 |
| 16 | shared, no index | 1,372 | 0 | 0.034 | 0.044 | 0.156 |
| 16 | split | 1,372 | 0 | 0.027 | 0.044 | 0.150 |
| 16 | plain | 971 | 0 | 0.023 | 0.024 | 0.102 |
| 32 | shared | 2,666 | 0 | 0.053 | 0.097 | 0.274 |
| 32 | shared, no index | 2,666 | 0 | 0.082 | 0.097 | 0.304 |
| 32 | split | 2,666 | 0 | 0.052 | 0.097 | 0.276 |
| 32 | plain | 1,867 | 0 | 0.054 | 0.042 | 0.175 |

Reading:

- Split pays the pair-key size too (its memsets leave the per-object
  form): 2,666 nodes at K = 32, where stage 1's address-keyed split had
  1,867.
- Shared and split are the same VC (same size, same times): per-byte
  metadata of K objects in one shadow memory costs what one memory per
  object costs, linear in K (1.9x per doubling). Before stage 2 (stage 1,
  address keys, Debug, section 9.2) the shared form was 50,083 nodes at
  K = 32.
- The index removes the K^2 M walk: without it vc-time grows 2.4x per
  doubling (0.082 s at K = 32), with it 1.9x, as split.
- Against address keys with a premise (plain, A-SEP), pair keys cost 1.4x
  in VC size and 2.3x in solve-time at K = 32 (0.097 vs 0.042 s): the
  2w + 1-bit keys and their range tests (section 8, stage 3). That is the
  price of no premise; per-object metadata (single-cell accesses at
  `sea.ptr.base`) keeps tracking's address keys and costs exactly what
  tracking costs.
- No array is lowered by Ackermann (every read resolves to the constant
  start). With havocked metadata (pair-havoc.test, 8 objects) shared and
  split have the same VC and 8 constraints, one per object.

### 9.2 Rev 1 prototype, Debug (history)

Forms as above; **pair** is rev 1's 2w-bit key written by hand
(`addr.from_int(concat(...))`, address pointer mode), **pair + rule** the
same with a prototype of the rule, without the index. One run each.

| K | shared (address keys) | split (address keys) | plain | pair | pair + rule |
|---|---|---|---|---|---|
| vc.dag-size, 8 | 3,382 | 523 | 523 | 3,403 | 715 |
| vc.dag-size, 16 | 12,805 | 971 | 971 | 12,874 | 1,354 |
| vc.dag-size, 32 | 50,083 | 1,867 | 1,867 | 50,248 | 2,632 |
| vc-time, 32 | 4.92 | 0.28 | 0.64 | 4.47 | 0.93 |
| solve-time, 32 | 2.26 | 0.043 | 0.043 | 1.51 | 0.100 |

### 9.3 Stage 3, Release

The forms of 9.1 plus: **shared, stage 2** (`--seam-cancel-neg=0
--seam-shadow-key-in=0`), **stores** (`shadow-asep.py --stores`: one-byte
stores instead of memsets; unconstrained cells, so sat), **havoc**
(test/VC/Inputs/shadow-havoc.py: one memhavoc per object, two reads each;
shadow vs the same program on a plain memory). Release build of the
branch, 3 runs each, medians (spread within 0.002 s); seconds.

| K | form | vc.dag-size | ack constraints | vc-time | solve-time |
|---|---|---|---|---|---|
| 8 | shared | 532 | 0 | 0.014 | 0.015 |
| 8 | shared, stage 2 | 725 | 0 | 0.016 | 0.025 |
| 8 | split | 532 | 0 | 0.014 | 0.016 |
| 8 | plain | 523 | 0 | 0.012 | 0.015 |
| 16 | shared | 988 | 0 | 0.024 | 0.025 |
| 16 | shared, stage 2 | 1,372 | 0 | 0.028 | 0.044 |
| 16 | plain | 971 | 0 | 0.023 | 0.024 |
| 32 | shared | 1,900 | 0 | 0.045 | 0.044 |
| 32 | shared, stage 2 | 2,666 | 0 | 0.053 | 0.098 |
| 32 | split | 1,900 | 0 | 0.044 | 0.044 |
| 32 | plain | 1,867 | 0 | 0.053 | 0.042 |
| 32 | stores, shared | 1,382 | 0 | 0.048 | 0.034 |
| 32 | stores, plain | 1,382 | 0 | 0.057 | 0.034 |
| 32 | havoc, shared | 1,330 | 32 | 0.021 | 0.003 |
| 32 | havoc, plain | 1,135 | 32 | 0.022 | 0.003 |

Reading: with no premise, shared metadata is within 2% of the plain
program's VC under A-SEP (1,900 vs 1,867 at K = 32: one zero extension
per read) and within 5% in solve time; stores are equal; vc-time at
K = 32 is lower than plain's (the per-base index; plain walks every write). The
havocked form keeps 2w + 1-bit keys in its reads (1.17x size, equal
constraints and times).

The general rewrites on the public vcc corpus (query-diff, stage 2 head
against this branch, Release): `--lower` 234/234 identical;
`--lower --widen-memory=8 --seam` 228 identical and 6 both-unsat with the
same premises (byte_buf_append2, _append_dynamic2, _append_with_lookup2,
_cat2, _write_from_whole_buffer2, _write_from_whole_cursor2: one or two
`add.cancel-neg` / `ptrindex.cancel-neg` firings each, 2 to 59 fewer
nodes). In-process solve-time of byte_buf_cat2 went 0.54 -> 0.61 s (5
runs); the z3 binary on the two written queries takes the same time at
seeds 0..5 (0.46 to 0.57 s each) with equal sat-conflicts and
sat-decisions per seed, so it is the solver's search path, not
the query's difficulty.

### 9.4 Shared summands, Release

Two application jobs with byte-plane tag memories (one shadow memory
per tag object, 4,704 memsets and 8 memmoves at row offsets
nd * 512 + c, 196 reads) were solved by stage 1 (address keys) in 5.3 s
and timed out at 300 s with the w + 2-bit form. z3 (`-v:10`): bit-blast
1.03M expressions before, 11.7M after, so the `aig` step after it was
skipped (z3 runs it only under 300 MB); 17,198 (read, run) pairs with
a w + 2-bit subtractor each, and 581 source keys of reads through the
copies in 2w + 1-bit arithmetic. Mapping the in-tests back to w bits
alone gave 1.5M expressions (still no `aig`, still a timeout); also
mapping the copy keys gave 1.03M and 9 s. With the
w-bit in-test and `shadow.key-copy`, 3 seeds each, in-process solve-time:

| job | form | vc.dag-size | bit-blast | solve-time |
|---|---|---|---|---|
| job A | stage 1 (address keys, A-SHADOW-ROOM) | 81,506 | 1,032,238 | 5.2-5.4 |
| job A | w + 2-bit key-in | 83,116 | 11,709,388 | timeout (300) |
| job A | w-bit key-in, key-copy | 82,958 | 1,078,066 | 5.4-5.6 |
| job B | stage 1 | 163,073 | 474,634 | 3.1-3.3 |
| job B | w + 2-bit key-in | | 2,086,321 | timeout (300) |
| job B | w-bit key-in, key-copy | 165,837 | 477,638 | 3.1-3.2 |

The 4% more bit-blast in the last job A row was the borrow of the 48-cell
runs; with the borrow dropped for runs inside aligned rows (below) job A
bit-blasts to 1,036,813 expressions against stage 1's 1,032,238 (0.4%
more; one run each). The
reduced family is test/VC/Inputs/shadow-sum.py (one object, M runs, L
reads, `--copy`): at M = 48, L = 16 the w + 2-bit form took 1.7 s (5.3 s
with the copy) where the plain memory takes 0.06 s; the w-bit form takes
0.06 s and the VC of the runs and reads equals the plain one in size
(test/VC/shadow/pair-sum.test).

Residues. The first w-bit form made the smaller jobs of the same family
cheaper to bit-blast but two larger ones slower (job C: 28 -> 74 s
in-process, job D: 23 -> 39 s): their reads
are row-strided, x = 32 i + 4096 r + c1 against runs at 4096 r + c2 with
n = 1. In the w + 2-bit form the low 5 bits of both offsets are constants
at the bit level, so z3's bit-blaster folded 31 of 32 pairs to false
(bit-blast 167k expressions); the w-bit difference 32 i + (c1 - c2) hides
them from it (1.14M on job D, the same with the w-bit test written into
the base query, so the in-test form alone). `shadow.key-in-residue`
decides those pairs in SeaM, and the borrow is dropped for runs in
aligned rows:

| job | vc.dag-size base | fix | bit-blast base | fix | solve-time base | fix |
|---|---|---|---|---|---|---|
| job C | 420,143 | 34,934 | 866k | 96k | 26.8-27.8 | 0.47-0.52 |
| job D | 515,524 | 31,408 | 167k | 21k | 20.0-21.1 | 0.35-0.37 |

Base is the w + 2-bit form, 3 seeds each, in-process. Jobs A and B keep
their times; measured in one later session (so not
comparable to the table above), job A took 5.6-6.3 s against stage 1's
5.7-5.8 s; the four
smallest jobs of the family solve 2.3-8.4x faster than the w + 2-bit form
with 1-2% fewer DAG nodes.

### 9.5 Nested row pointers and copy offsets, Debug

test/VC/Inputs/shadow-sum.py with `--nested` (every address (S + A) + c,
a pointer add over the row pointer) and, for the copy offsets, the
`--copy` program with the destination at another row r2 (a hand edit
of the generated program, S != Y); Debug build, one run each, seconds.
Base: the branch's parent.

| program | form | vc.dag-size base | fix | solve-time base | fix |
|---|---|---|---|---|---|
| M = 16, L = 4 | nested | 443 | 321 | 0.200 | 0.012 |
| M = 48, L = 16 | nested | 3,065 | 2,679 | 1.834 | 0.056 |
| M = 16, L = 4, copy | flat | 428 | 329 | 0.012 | 0.012 |
| M = 16, L = 4, copy | nested | 463 | 329 | 0.418 | 0.012 |
| M = 48, L = 16, copy | flat | 3,610 | 2,711 | 0.054 | 0.058 |
| M = 48, L = 16, copy | nested | 3,133 | 2,711 | 5.171 | 0.054 |
| M = 16, L = 4, copy to r2 | flat | 435 | 430 | 0.037 | 0.024 |
| M = 48, L = 16, copy to r2 | flat | 3,617 | 3,600 | 0.156 | 0.096 |

The nested form is now the flat one (the same DAG); the plain memory's
DAG is 321 / 2,679 (no copy) and 337 / 2,743 (copy). With the copy
between equal offsets the source key's offset is the read's own offset X,
so the shadow program is below the plain one (329 vs 337: no
w + 1-bit offset arithmetic left). A first form of `shadow.key-copy-diff`
without the S = Y case wrote S + zext(t) there, which the solver no
longer simplified to X: 0.012 -> 0.022 s at M = 16; the S = Y case keeps
the solver's cancellation.

## 10. Docs

Rev 7 (section 11): `sea.mem.nondet` in SeaOps.td (regenerated into
dialect.md), PureLoops.md (`summarize.shadow-state` narrowed),
docs/agents/sea-vc/unroll.md, docs/agents/sea-run/memory.md, the
CHANGELOG.

Done: `sea.mem.const` in SeaOps.td (the contract; regenerated into
dialect.md, with the key type and op), `docs/reference/output-formats.md`
(`interp.shadow-outside`), SeaM-null.md "Shadow memories" point 2 (pair
keys and the rules), CheckInb.md "The check" and the rebuild rule,
PureLoops.md (`summarize.shadow-state`), CLAUDE.md's pass list, the
CHANGELOG.

## 11. Arbitrary shadow memories

A shadow memory whose initial cells are unknown. The use is the loop
summary: the iteration program of `sea-summarize-loops` starts from a
fresh state, and a shadow memory in the state (flag memories of an
application, LoopWriteRules.md, use 5) needs a fresh value that is still a
shadow memory. A `sea.mem.nondet` is a data memory, and the workaround
`sea.mem.const 0 shadow` plus one `sea.memhavoc` of a region covers one
region only.

**Op.** `%s = sea.mem.nondet "<name>" [<site>] [ctx [...]] shadow :
!sea.mem<I, iC[, keyed]>`: the unit attribute `shadow` on the existing op,
as on `sea.mem.const`. `MemoryRoles` takes it as a shadow root
(`isShadowRoot`, ShadowMemory.h): its class is Shadow, or Mixed when a
data root reaches it (`shadow.mixed-chain`). Every rule of sections 1 and
4 applies to its chain unchanged; no new kind of access.

**Semantics.** An arbitrary total map from keys to cells, every key
included: on a pointer-indexed memory every (object, offset), offsets of
w + 1 bits, null, size-0, freed and `sea.ptr.nondet` objects alike; on an
address-indexed memory every address; on a keyed layout one independent
cell per key. Two keys are one cell iff they are equal (section 1).
Nothing relates its cells to a program object's bounds or contents.

**VC.** The same term as a data `sea.mem.nondet`: a fresh array over the
memory's index sort (after sea-lower-shadow: `!sea.key<w>`, 2w + 1 bits,
for the pair form; `!sea.ptr<w>` placed as addresses for the per-object
form, which sea-lower-shadow marks on this root as on a constant one;
`!sea.addr<w>` for the address-indexed form). Per encoding:

- arrays (`--lower`): the fresh array, Ackermann over its reads as for
  any nondet memory;
- `--seam`: the fresh array is registered as a shadow root
  (`BaseRegistry::addShadowRoot`, at the op), so every term over it is
  read by object identity without a premise (shadow.distinct-base,
  shadow.key-apart and the rest of section 3), and its accesses are not
  counted in `seam.premises`;
- `--mem=lambda`: the havocked array coerced to a function, kept for the
  replay (`initialArray`), as a data nondet memory.

**Interpreter and replay.** A shadow root's buffer (`Buffer::shadow`): no
bounds, null or liveness check, `interp.shadow-outside` counts. Its
never-written cells come lazily from the source like a data nondet
memory's: `--input=<site>@<object>+<offset>=v` (offset up to 2^(w+1) - 1,
`null+<offset>` for null), the model on replay (the cell key is the pair
key or the placed address; `--replay-original` maps (object, offset) to
concat(base, offset) through the placement). A shadow cell holds an
integer only (`shadow.pointer-cell`), so no pointer pieces are read from
it.

**What it does not add.** No premise: no A-INB condition, nothing in
`seam.premises`, no `--check-inb` check (sea-check-inb skips shadow
accesses by their class), no A-SEP / A-NULL / A-NOWRAP rule. In the
summary, a shadow memory in the havocked state does not trigger
`summarize.mem-pointer-pieces` (a shadow memory holds no pointer);
`summarize.mem-tracked` still counts it.

**Refused** (not until a use): `sea-erase-mem-ssa` (`erase-mem-ssa.
unsupported`: a variable without init is a data memory),
`sea-instantiate-assumes` (`instances.memory-form`), `sea-seam-export`
(no export schema node). The loop write rules take a pointer-indexed
shadow written memory (LoopWriteRules.md, section 4.5): the pair
program's fresh states of a shadow component are `sea.mem.nondet ...
shadow`; an address-indexed or keyed one stays refused
(`summarize.write-memory-kind`). A loop with a shadow state before a
`pair=<h>` loop is summarized in the pair program's prefix by the plain
path. seaimp has no form for
it (`seaimp.var` takes `shadow` with `init` only).

**Summary.** `sea-summarize-loops` gives a state component and a post
exit's value of a Shadow class `sea.mem.nondet "sea.summary.state" /
"sea.summary.exit" [n] ctx [*] shadow` (the manifest's fresh site entries
are unchanged). A class that is Mixed keeps `summarize.shadow-state`. Tests:
test/VC/shadow/nondet.mlir (keys out of their object and of null, per-object
and address forms; arrays, --seam, --mem=lambda; replay-original; no
check-inb check), test/Interp/mem/shadow-nondet.mlir,
test/VC/loop-summary-shadow.mlir (proved; a wrong invariant: unconfirmed in
one stage, a replayed sat on the obligation program in two),
test/Transforms/shadow-nondet-refusals.mlir, the oracle
`sea-summarize-loops-test` (a third of its programs carry a shadow state
memory).
