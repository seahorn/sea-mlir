# Shadow memories for application metadata

Status: rev 3. Stage 1 (the contract without new keys, section 8) is
implemented, with the interim premise A-SHADOW-ROOM (section 4); stage 2
(pair keys) is a design. Measurements come from a prototype of the VC rule
only (section 9); the prototype is not part of the tree. Rev 2 changes,
after review: the pair key gets a spare bit (2w + 1 bits) and needs no
placement gap (rev 1's claim "bases differ by at least 2" is false:
section 3.2); the range clause of the rule states its side condition; the
key is a dedicated value, not an address made by `sea.addr.from_int` (rev
1's form breaks opaque pointer mode); the premises of loaded keys are
named; cost parity needs a per-base index of the write chain (section 9),
which rev 1 dismissed.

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
`sea.mem.const %v shadow`. Its index type decides what a key is.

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
- `sea-check-inb` puts no check before it;
- until stage 2, except the accesses that rest on A-SHADOW-ROOM (section
  4, "Stage 1 interim"): those get a condition, a count and a check.
- SeaM applies no premise rule to it (no A-SEP, A-NULL, A-NOWRAP, ARM
  skip by objects, size-0 vacuity).

A program whose only "violations" are shadow accesses outside their
objects is memory-safe.

**Premises.** With pair keys (stage 2) none about bounds; until then
A-SHADOW-ROOM (section 4). The pair encoding (section 3) uses one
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

A dedicated op and index type, `%k = sea.shadow.key %p : !sea.ptr<w> ->
!sea.key<w>`, a value of 2w + 1 bits: concat(base address, 0:i1, offset)
after placement, (object, offset) before. A shadow memory of the pair form
is `!sea.mem<!sea.key<w>, iC, layout>`. Why not `sea.addr.from_int` of a
concat (rev 1): `sea-vc --ptr-mode=auto` classifies the input before the
lowering (sea-vc.cpp, the mode choice), so an opaque-mode program would see
an int-to-ptr made by the lowering and stop (`vc.int-to-ptr`); and
`AddrType` is capped at 64 bits. A key is no address and no pointer: it
is never dereferenced, never converted back, so it is no provenance escape
in opaque mode. The VC encodes `sea.shadow.key` from the fat-pointer
companions (base = p - off(p), offset = off(p)) as a bv(2w + 1) term; the
interpreter as `(obj << (w + 1)) | off`. Rev 1's measurements built the key
with `sea.addr.from_int` and ran in address pointer mode.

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
  memories is kept. Strong `sea.print.mem` of the class gets the key like
  a load.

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
| `summarize.shadow-state` | sea-summarize-loops on a loop whose state (or a post exit's values) holds a shadow memory: the loop is not summarized | its fresh value would be a `sea.mem.nondet`, a data memory | 1 |
| `shadow.tracked` | a `tracked` update of a shadow memory, `is_modified` / `reset_modified` of one | tracking of metadata is not defined; harmless today (the interpreter and sea-lower-tracking treat it as data tracking), refused when a use is not seen | 2 |
| `shadow.key-from-int` | a key of a pointer-indexed shadow memory that may come from `sea.ptr.from_int` of a non-zero value | a diagnostic, not a soundness guard: the abstract interpreter already stops on such a pointer. The message points to address-indexed shadow memories for integer keys | 2 |
| `shadow.layout` | a shadow memory of `aligned` or `unaligned` layout | not needed yet; the VC refuses word layouts anyway | 2 |

Passes that change for the contract (stage 1, done): `sea-check-inb` puts
no check before a shadow access (a memmove per side);
`sea-guard-null-memhavoc` leaves a shadow memhavoc alone, and the
interpreter does not run a shadow memhavoc of null as the
`--memhavoc-null` no-op (null is a key like any other);
`sea-drop-fresh-memhavoc` leaves every shadow memhavoc alone (a memhavoc
of null alone has no allocation, and its freshness test held vacuously:
rev 1 wrongly said a constant start kept it); `sea.mem.fill` of a shadow
memory is a range operation like memset.

Stage 1 interim: the VC keys a pointer-indexed shadow memory by address
until stage 2, while `sea-run` keys it by (object, offset). Where a key
leaves its object, the VC may meet another object's cell that `sea-run`
keeps apart: a wrong unsat without a premise (example,
test/VC/shadow/room-premise.mlir: two 4-byte allocas a, b with b placed 8
below a; shadow[a] = 1, shadow[b + 8] = 2; assert shadow[a] == 2 fails in
`sea-run`, `sea-vc` answered unsat). So VC
verdicts rest on a named premise until pair keys exist:

- A-SHADOW-ROOM (`assume.a-shadow-room: accesses=<n>`): every access of a
  pointer-indexed shadow memory not of the per-object form lies in its
  object (`shadowRoomAccesses`, sea/Dialect/Sea/ShadowMemory.h: all
  accesses of a class, once one is not a single-cell load or store at a
  `sea.ptr.base`). The per-object form needs none: its keys are the
  objects' own bases.
- sea-verify-shadow marks the roots of those classes and counts their
  accesses on the program; sea-vc reports the count in every encoding,
  and under `--seam` states each access's in-object condition and counts
  it in `seam.premises` (SeaM still applies no premise rule to it).
- `sea-check-inb` checks each of those accesses like a data access (a
  memhavoc without the null pass), so `sea-vc --check-inb` discharges the
  premise (`check-inb.discharges: ... a-shadow-room`, from the job's own
  count of the checks) or reports the access that breaks it (the example:
  a part `result=sat`, `check-inb.discharges: none`). An out-of-object shadow
  access is not a run error (`sea-run` counts it), but the VC's answer then
  rests on a violated premise.
- The VC does not promise (object, offset) semantics before stage 2.

This replaces rev 2's interim warning `vc.shadow-address-keyed`, which
made the gap visible but let an unsat stand with no premise counted.

## 5. What changes for internal memories

| memory | made by | keys | SeaM | Ackermann |
|---|---|---|---|---|
| tracking shadow | sea-lower-tracking | `sea.ptr.base`, one cell per object | shadow: no premise rule, `shadow.distinct-base` (LAYOUT) | reads resolve to the constant start (row.const-array): no array is lowered |
| fat-pointer companions | sea-lower-fat-pointers | the data access's address | keyed, exempt from their own A-INB when a data access of the same kind and address mirrors them (A-INB shared with the data access) | like data |
| application shadow | the program | (object, offset) | shadow: no premise rule; per-object form `shadow.distinct-base`, pair form `shadow.key-apart` (LAYOUT) | const start: as tracking. A memhavoc'd range: its array is read only at keys of its own base, so its pairs are same-base pairs as in the split form (hypothesis; test planned in stage 2: a memhavoc'd pair memory against split-shadow, `vc.ackermann-constraints`) |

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

## 7. Open questions (recommendation each)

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
   Recommendation: not until a use.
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
2. **Pair keys** (~700 + tests): `sea.shadow.key` and `!sea.key<w>`;
   sea-lower-shadow (per-object and pair forms); interpreter keys with the
   spare bit; `shadow.key-apart` with its memo, side condition and the
   same-base compare; the per-base chain index; the remaining refusals;
   replay prints. Tests:
   - two objects 1 unit apart (size-0 objects with `--place-slots=none`,
     null at 0 and an object at 1): a store at offset 2^w - 1 + 1 of one
     must not meet the other's offset 0 (rev 1's key gives a wrong unsat
     there; both layouts must answer as `sea-run`);
   - the alias case (a store at q + 16 where placement puts p): unsat in
     `--seam`, plain and `--mem=lambda`, and `sea-run` agrees;
   - `shadow-oob`, `shadow-assert`: sat, `--replay-original` `match=yes`;
   - opaque pointer mode with a pair memory;
   - the per-object form gives the tracking query (`utils/encoding-diff.py`:
     identical);
   - a linear-size test of the shared form against split-shadow, and the
     memhavoc Ackermann comparison of section 5;
   - `--seam-check` checks the firings of `shadow.key-apart`.
3. **Parity polish** (~150, with measurements): the PTR_DIFF identity
   concat(B, 0, x) - concat(B, 0, y) = zext(x) - zext(y) for the range test
   of a same-base pair (hypothesis: brings the size to split-shadow's;
   test: the dag-size comparison of section 9); concat in Ackermann's
   linear forms if the memhavoc test shows constraints the split form does
   not.
4. **Companion marking** (~100 + tests), open question 4.

## 9. Measurements

`shadow_asep`-style programs: K objects of M * R bytes in one memory, M
memsets of R bytes per object, then one load per object at a symbolic
offset below the object's size, all asserted non-zero (unsat). M = 16,
R = 8. Forms: **shared-shadow** (one `sea.mem.const 0 shadow`
pointer-indexed memory), **split-shadow** (one shadow memory per object),
**shared-plain** (one data memory: A-SEP), **pair** (rev 1's 2w-bit key
written by hand: one `!sea.addr<128>` shadow memory, keys
`addr.from_int(concat(to_int(base(p)), diff(p, base(p))))`, address pointer
mode), **pair + rule** (the same with a prototype of `shadow.key-apart`).
`sea-vc --lower --seam --dag-stats`, Debug build, one run each; times in
seconds.

| K | shared-shadow | split-shadow | shared-plain | pair | pair + rule |
|---|---|---|---|---|---|
| vc.dag-size, 8 | 3,382 | 523 | 523 | 3,403 | 715 |
| vc.dag-size, 16 | 12,805 | 971 | 971 | 12,874 | 1,354 |
| vc.dag-size, 32 | 50,083 | 1,867 | 1,867 | 50,248 | 2,632 |
| vc-time, 8 | 0.34 | 0.08 | 0.10 | 0.34 | 0.16 |
| vc-time, 16 | 1.36 | 0.15 | 0.24 | 1.26 | 0.36 |
| vc-time, 32 | 4.92 | 0.28 | 0.64 | 4.47 | 0.93 |
| solve-time, 8 | 0.107 | 0.016 | 0.017 | 0.097 | 0.027 |
| solve-time, 16 | 0.54 | 0.026 | 0.025 | 0.38 | 0.047 |
| solve-time, 32 | 2.26 | 0.043 | 0.043 | 1.51 | 0.100 |

`vc.ackermann-constraints` is 0 in every run: every read resolves to the
constant start (row.const-array). All answers are unsat. Before stage 1,
`seam.premises` counted K * M assumed accesses for every shadow form (the
memsets); stage 1 counts 0.

Reading:

- The pair key alone changes nothing (two concat keys have no rule). With
  the rule the size is linear (1.9x per doubling of K, as split-shadow and
  shared-plain) at 1.4x their size: per memset key one `concat`, and the
  range test of a same-base pair at 2w bits where split has a w-bit
  `bvadd`. The ite and compare counts equal split-shadow's (136 each at
  K = 8).
- Cost parity is not met. At K = 32, pair + rule is 3.3x split-shadow in
  vc-time and 2.3x in solve-time, and its vc-time grows 2.4x per doubling
  of K: the read-over-write walk visits the K M writes of the shared chain
  for each of K loads. shared-plain has the same walk (2.7x per doubling).
  Section 3.4's index removes the walk (hypothesis; stage 2 measures it in
  Release, several runs, against split-shadow); stage 3's identity removes
  the extra size (hypothesis).
- The prototype used rev 1's 2w-bit key; the 2w + 1 key adds one zero bit
  per key, not a node per access (hypothesis, to remeasure).

## 10. Docs

Stage 1 (done): `sea.mem.const` in SeaOps.td (the contract; regenerated
into dialect.md), `docs/reference/output-formats.md`
(`interp.shadow-outside`), SeaM-null.md "Shadow memories" point 2,
CheckInb.md "The check", PureLoops.md (`summarize.shadow-state`), the
CHANGELOG. Stage 2: the key op and type in the dialect reference,
SeaM-null.md for `shadow.key-apart`.
