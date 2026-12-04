# Shadow memories for application metadata

Status: design, not implemented. Measurements come from a prototype of
the VC rule only (section 9); the prototype is not part of the tree.

A `shadow` memory today is a tool's memory: `sea-lower-tracking` makes
one per tracked memory, keyed by `sea.ptr.base`, and SeaM reads it by
object identity (SeaM-null.md, "Shadow memories"). Applications already
use the attribute for their own metadata (tags, owners, written-counters,
one cell per data byte), and three things go wrong:

1. Cost. A shadow memory that holds per-byte metadata of K objects is
   resolved against every write to every object: the VC grows with K^2.
   One shadow memory per object, or a plain memory under A-SEP, grows
   with K (measurements in section 9).
2. Disagreement. The interpreter checks the bounds of shadow accesses like
   data accesses (an access outside its object stops the run); the VC
   does not (a shadow access is not a program access). `sea-vc` can report
   a confirmed `sat` whose input stops `sea-run` with a memory error.
3. Contract. The docs say "no value depends on it (the interpreter ignores
   it)"; the interpreter does not ignore it and applications assert on
   shadow values, which works. Range operations (memset, memmove,
   memhavoc) on a shadow memory are counted as program accesses under
   A-INB (OpSem.cpp `accessRange`), and a keyed shadow memset warns
   `vc.seam-companion-unmirrored`.

The decision: `shadow` becomes a supported memory for application metadata
with one contract, the same in the interpreter, the VC and every job, and
an encoding that costs what the internal metadata memories cost.

## 1. The contract

A shadow memory is a memory version whose Mem-SSA chain starts at
`sea.mem.const %v shadow`. Its index type decides what a key is.

**Pointer index (`!sea.mem<!sea.ptr<w>, iC[, layout]>`).** A total map
from keys (object, offset) to cells. The key of an access through pointer
`p` is p's object and p's offset; an access of k cells covers the keys
(obj(p), off(p) + j) for j < k, and a range operation of n units from p
covers (obj(p), off(p) + j) for j < n. Offsets of keys are non-negative
integers: off(p) is the pointer's offset (w bits, as `sea.ptr.add` makes
it), and `off(p) + j` does not wrap (a key past offset 2^w - 1 is a cell
of the same object that no pointer reaches directly). Two keys are the
same cell iff they have the same object and the same offset. No key is
out of bounds: null, an object of size 0, an offset past the end, a
freed object and a `sea.ptr.nondet` object are keys like any other.

**Address index (`!sea.mem<!sea.addr<w>, iC[, layout]>`).** A total map
from w-bit integers to cells, as any address-indexed memory: the cell of
key a + j is at a + j modulo 2^w. No object is involved. This is the form
for metadata keyed by integers (`sea.addr.from_int` of an index), and it
is what SeaHorn's exported shadow roots already are. Nothing changes for it
but the range-operation accounting (section 5).

**Values.** Shadow cells hold ordinary values. Asserts, assumes, branches
and data may depend on them; a value loaded from a shadow memory may be
stored into a data memory. What `shadow` changes is the key and the
absence of a memory-safety condition on the access, nothing about values.
"No value depends on it" goes from the docs.

**Accesses.** A shadow access is not a program access:

- the interpreter checks no bounds, null, liveness or alignment of it
  (alignment promises are still reported, `interp.align-promise`, as for
  any access; they are promises about the address, not about bounds);
- the VC states no A-INB condition for it, and `seam.premises` does not
  count it (loads, stores and range operations alike);
- `sea-check-inb` puts no check before it;
- SeaM applies no premise rule to it (no A-SEP, A-NULL, A-NOWRAP, ARM
  skip by objects, size-0 vacuity).

A program whose only "violations" are shadow accesses outside their
objects is memory-safe.

**Premise.** None about the program. The VC encoding (section 3) needs
two facts of placement, already postconditions of `sea-place-static`:
every object has its own base, and the bases of two objects differ by at
least 2 and none is 2^w - 1 (every object takes at least one unit of
address room, followed by a redzone of at least one unit inside the
address width). These are LAYOUT facts, as for `shadow.distinct-base`: the
rewrite rules check them on the placed numerals and record LAYOUT; they
are not assumptions.

Keys through pointers loaded from memory rest on the fat-pointer contract
(sea-lower-fat-pointers: the offset companion of a loaded pointer is the
offset of the pointer stored there; `ptr-meta-intact` where the program
can break it). The same holds today for `is_modified` of a loaded pointer
in sea-lower-tracking; nothing new is assumed.

## 2. Alternatives for the key

| key | interpreter | VC | cost of per-byte metadata of K objects | premise |
|---|---|---|---|---|
| address (today's VC) | needs addresses: the abstract interpreter has none, so it bounds-checks (today) | the array over addresses | K^2 (no cross-object rule) or K under A-SEP | A-SEP for linear cost; disagreement with the interpreter outside objects |
| address, accesses restricted to the object's room | stop outside the room | address array; cross-object pairs decided by the room | K | a new premise ("shadow keys in room") and a job to discharge it |
| (object, offset), offsets mod 2^w | natural | 2w-bit key concat(base, offset) plus a split of every range that may wrap the offset space (two range terms when the offset or length is symbolic) | K, but a second range term per symbolic range | none |
| **(object, offset), offsets not wrapping (chosen)** | natural (the interpreter keys abstract cells by (object, offset) already) | 2w-bit key concat(base, offset): a range or a multi-cell access carries into the base half only where the contract says the offset grows past 2^w - 1, which no other object's keys reach (bases 2 apart) | K | none (LAYOUT facts) |
| one memory per object, made by a pass | natural | split-shadow | K | none, but only when each key's object is known syntactically (a select of two objects or a loaded pointer has no single memory) |

The chosen key is the one in which the interpreter and the VC are the
same function without a premise, and in which a cross-object pair is
decided by the two bases alone, as `shadow.distinct-base` decides it for
tracking today.

Why not addresses with a premise: the requirement is a metadata memory
whose answers rest on no pointer premise. An address-keyed map can only be
made linear by a premise about the keys (A-SEP, or a room premise), and
then the metadata check rests on the program's bounds again, which is
often what the metadata is meant to check.

## 3. Encoding

### 3.1 `sea-lower-shadow` (new pass)

Abstract programs only, in `addVCLowerMemory` before `sea-lower-tracking`
and `sea-lower-fat-pointers` (it emits `sea.ptr.base`, which fat pointers
lower). For each pointer-indexed shadow memory class (the def-use classes
of `sea-widen-memory`: one chain from one `sea.mem.const ... shadow` root,
through updates, block arguments and selects):

- **Per-object form**, kept as it is: every access of the class is a
  single-cell load or store whose key is a `sea.ptr.base` result (no range
  operation). The key (obj, 0) is the object's base; the memory stays
  pointer-indexed, placement makes it the address-indexed memory of
  tracking, and SeaM decides it by `shadow.distinct-base`. This is
  sea-lower-tracking's encoding: user per-object metadata costs exactly
  what tracking costs.
- **Pair form**, otherwise: the class becomes
  `!sea.mem<!sea.addr<2w>, iC, layout>` (the same cell type and layout,
  root still `sea.mem.const %v shadow`), and every key p becomes

      %b = sea.ptr.base %p
      %o = sea.ptr.diff %p, %b
      %k = sea.addr.from_int (sea.concat (sea.ptr.to_int %b), %o) : !sea.addr<2w>

  Range lengths are zero-extended to 2w bits. Multi-cell accesses and
  range operations stay as they are: their cells are k + j in 2w-bit
  arithmetic, which is exactly the contract's (obj, off + j) without wrap.
  A memmove between two shadow memories of the pair form is kept (both
  sides are pair keys). Strong `sea.print.mem` of the class gets the pair
  key like a load.

After placement and fat pointers, `concat(to_int(base), offset)` of a
pointer `obj.k + i` is `concat(obj.k + (i - i), i)`: the base half is the
object's base (the rule below sees through `x + (0 - x)`, which the
fat-pointer base `p - off(p)` leaves).

Width: the key has 2w bits, 128 for 64-bit pointers. `AddrType` allows
widths up to 64 today; the cap goes to 128 (section 7, open question 1).
The prototype ran 128-bit address memories through `sea-vc --lower`, plain
and `--seam`, and the replay of a sat (validated, 0 mismatches).

### 3.2 SeaM rule `shadow.key-apart`

In a shadow memory, a key normalizes to `concat(B, x) + c` (possibly
through `PTR_FROM_INT` and observations), B's summands one registered base
plus terms that cancel, x a w-bit term, c a numeral below 2^w. Two keys
with bases whose placed numerals n_a, n_b satisfy |n_a - n_b| >= 2 and
n_a, n_b < 2^w - 1 are different cells, and a key is outside a range
[d, d + n) of the other object when n <= 2^w (a zero-extended length, or a
numeral). Both are bit-vector facts once the layout equations hold: the
keys of base n lie in [n 2^w, (n + 2) 2^w). Uses: LAYOUT (`--seam-check`
states it as the layout equations, `SeaOpSem::firingPremise`). It decides
ROW skips, R-ABORT entries, WOW-COMMUTE and the memory-operation skips
(`decideIn` / `decideInPair` with `inb = false`).

Same base: `concat(B, x) + c` against `concat(B, y) + d` is decided on
`zext(x) + c` against `zext(y) + d` by the premise-free rules (numerals,
cancellation); an undecided pair stays an equality the solver gets.

No other rule changes; the existing shadow rules (no premise rule,
`shadow.distinct-base`) apply to both forms.

### 3.3 Interpreter

`Buffer` records whether its root is a shadow `sea.mem.const`
(`baseOp`). For a pointer-indexed shadow buffer, `Interpreter::key` makes
no check and returns `(obj << (w + 1)) | (off + j)` in w + 1 + 32 bits
(offsets without wrap); `checkRange` makes none. The map stays sparse
(`cells` over keys, `fill` for the rest), so a key outside every object
costs nothing. Inputs of a memhavoc'd shadow cell are keyed
`<object>+<offset>` as other abstract cells (the offset in decimal, past
2^w - 1 for a tail cell). `sea-run` prints shadow cells like abstract
cells; in the replay of the lowered program a pair key prints as
`<object>+<offset>`, decoded through the placement (open question 6).

`sea-run` on the input program and `sea-vc` (replay of the lowered program,
`--replay-original`) then agree on every shadow access: the map from
(object, offset) to `concat(base(object), offset)` is injective under the
two placement facts of section 1. `shadow-oob.mlir` (a shadow load past
its object, x = 10): `sat`, replay `assert-failed`, `--replay-original`
`match=yes`, and `sea-run --input=1=10` fails the same assert.

## 4. Refusals

A verifier pass, `sea-verify-shadow`, first in the lowering after
sea-lower-seaimp and also run by `sea-run` before execution, so that the
interpreter and the VC refuse the same programs. Each refusal is an error
with its own kind; the program is not run or encoded.

| kind | refused | why |
|---|---|---|
| `shadow.mixed-chain` | a block argument, select or memmove destination whose memory may be a shadow version on one path and a data version on another | one value with two semantics (keys, bounds) |
| `shadow.memmove-mixed` | a memmove between a shadow memory and a data memory, either direction | the keys are of two kinds (pair vs address); copy through loads and stores |
| `shadow.pointer-cell` | a pointer- or address-valued load, store or print of a shadow memory | metadata cells are integers; a pointer in one would need fat-pointer companions keyed by pair keys |
| `shadow.tracked` | a `tracked` update of a shadow memory, `is_modified` / `reset_modified` of one, a shadow memory inside a `tracking_on` scope | tracking of metadata is not defined |
| `shadow.key-from-int` | a key of a pointer-indexed shadow memory that may come from `sea.ptr.from_int` of a value other than the constant 0 (through ptr.add, ptr.index, select, block arguments) | such a pointer has no object; the abstract interpreter stops on it. The message says: use an address-indexed shadow memory for integer keys |
| `shadow.layout` | a shadow memory of `aligned` or `unaligned` layout | not needed yet (exact and keyed are); minimal until a use |
| `shadow.width` | a pointer-indexed shadow memory whose pointers are wider than 64 bits | the pair key would pass 128 bits |

`sea.ptr.from_int 0` is null in both the interpreter and the lowered VC
(fat-pointer offset 0, base 0: the null key), so it is allowed.

Changes in passes that touch memories, so that no pass undoes the contract:

- `sea-check-inb`: no check for an access of a shadow memory (it runs
  before sea-lower-tracking, so only application shadow memories are
  affected).
- `sea-guard-null-memhavoc`: no guard on a shadow memhavoc (null is a key
  like any other; the open decision `--memhavoc-null` is about data).
- `sea-drop-fresh-memhavoc`: unchanged (a shadow chain starts at a
  constant, so its memhavocs are never dropped).
- `sea-widen-memory`: may widen a pair-form memory (aligned constant
  offsets prove word fits); the shadow root stays a shadow root
  (postcondition of the pass).

## 5. The VC today: what changes for internal memories

| memory | made by | keys | SeaM | Ackermann |
|---|---|---|---|---|
| tracking shadow | sea-lower-tracking | `sea.ptr.base`, one cell per object | shadow: no premise rule, `shadow.distinct-base` (LAYOUT) | reads resolve to the constant start (row.const-array): no array is lowered |
| fat-pointer companions | sea-lower-fat-pointers | the data access's address | keyed, exempt from their own A-INB when a data access of the same kind and address mirrors them (A-INB shared with the data access) | like data (a free root is lowered; layout leaf pairs apply) |
| application shadow (this design) | the program | (object, offset) | shadow: no premise rule; per-object form `shadow.distinct-base`, pair form `shadow.key-apart` (LAYOUT) | const start: as tracking. A memhavoc'd range: its array is read only at keys of its own object, so its pairs are same-object pairs as in split form |

The companions are cheap because they share the data access's A-INB.
That is a premise, which application metadata must not rest on; the cost
parity target for application metadata is tracking's (per-object) and the
split-per-object form's (per-byte), both premise-free.

What changes for internal memories:

- Tracking shadows: nothing. sea-lower-shadow runs before
  sea-lower-tracking and only sees the program's own shadow memories; the
  new rule fires only on pair keys, which tracking never makes.
- Companions: nothing.
- A program without shadow memories: nothing (query-diff gate, section 8).
- Range operations of shadow memories: today counted as program accesses
  (`seam.premises: assumed accesses`, A-INB conditions). With this design
  they are shadow accesses (counter `shadow.access`, no condition). No
  internal memory has shadow range operations, so only application
  programs see a change, and it is in the premise accounting, not in the
  query of a memory without them. The same for the keyed mirror check
  (`vc.seam-companion-unmirrored` on a keyed shadow memset today).

## 6. `keyed` versus `shadow`

`keyed` is a layout (a cell of any width at every index unit, independent
cells); `shadow` is a role (metadata keys, no memory-safety condition).
They combine:

- per-byte metadata of one unit: `!sea.mem<!sea.ptr<64>, i8>`, shadow;
- per-byte metadata wider than a unit (a 16-bit tag per byte):
  `!sea.mem<!sea.ptr<64>, i16, keyed>`, shadow;
- per-object metadata: either, keyed at `sea.ptr.base` (tracking's form);
- metadata over integer indices: `!sea.mem<!sea.addr<64>, iC[, keyed]>`,
  shadow;
- data that happens to want wide cells per address: `keyed` without
  `shadow`, a data memory under A-INB like any other.

Today SeaM reads every keyed access as a fat-pointer companion and warns
`vc.seam-companion-unmirrored` when no data access mirrors it, then counts
it as a program access. For an application keyed memory the warning is
noise (every access warns, the answer is right) and it hides the one case
it exists for (a companion that lost its mirror: a lowering bug). Proposal
(open question 4): sea-lower-fat-pointers marks its companion roots; the
mirror logic and the warning apply to marked chains only; any other keyed
memory is a data memory (A-INB, counted) or a shadow memory (section 1).
Until then the warning text says what to do: "a keyed access no data
access mirrors: counted as a program access under A-INB; for metadata
start the memory at `sea.mem.const ... shadow`".

## 7. Open questions (recommendation each)

1. **Key width.** Pair keys need 2w bits: lift `AddrType`'s cap from 64 to
   128, or add a key type used only by shadow memories. Recommendation:
   lift the cap, with an audit of `getZExtValue` on addresses (interpreter
   inputs and prints, placement files, `--place-in`) and tests for
   `!sea.addr<128>` in the interpreter, both VC modes and the replay;
   pointers stay at most 64 bits.
2. **Offsets past 2^w - 1.** The chosen contract lets a range or a
   multi-cell access grow a key's offset past 2^w - 1 (no wrap). The other
   choice, wrap modulo 2^w, costs a second range term per symbolic range.
   Recommendation: no wrap (section 2); a range that crosses 2^w - 1 has
   no use either way.
3. **Out-of-object shadow accesses in `sea-run`.** Recommendation: count
   them (`interp.shadow-outside: <n>` on the run's stat lines), no warning:
   per-object metadata of an object of size 0 is outside its object by
   definition and legitimate.
4. **Companion marking** (section 6). Recommendation: mark companion roots
   in sea-lower-fat-pointers; drop the warning for unmarked keyed memories.
   Separate change, after this one.
5. **Unknown initial metadata.** Shadow memories start constant; unknown
   metadata comes from a memhavoc of a range. A `sea.mem.nondet ... shadow`
   root is not proposed. Recommendation: not until a use needs it
   (Ackermann treatment of a nondet pair-keyed root would then need concat
   in the linear forms).
6. **Prints of pair keys.** The replay prints a lowered pair key as
   `<object>+<offset>` through the placement. Recommendation: do it in
   stage 2 with the interpreter change; weak `sea.print.mem` of a shadow
   region resolves by name as today.
7. **Cancellation of `x + (0 - x)` in the normalizer.** The rule sees
   through the fat-pointer base inside its key recognizer. A global
   normalization would also let `shadow.distinct-base` decide tracking keys
   of pointers with symbolic offsets (today undecided), but changes
   tracking's queries. Recommendation: keep it inside the rule in stage 2;
   a global normalization is its own change behind the query-diff gate.

## 8. Plan

Sizes are lines of code without tests.

1. **Contract fixes, no new keys** (~200 + tests). OpSem: shadow range
   operations are shadow accesses (`accessRange`, the keyed mirror check
   of `execRangeOp`); sea-check-inb and sea-guard-null-memhavoc skip shadow
   memories; `sea-verify-shadow` with the refusals of section 4 (except
   `shadow.width`, stage 2); the reworded companion warning. Docs:
   SeaOps.td (`sea.mem.const`, MemType) regenerated into dialect.md,
   SeaM-null.md "Shadow memories" pointing here. Tests: shadow memset is not
   counted (`seam.premises`), keyed shadow memset does not warn, check-inb
   inserts no check for a shadow access, each refusal.
2. **Pair keys** (~600 + tests). `AddrType` cap 128 and its audit;
   sea-lower-shadow (per-object and pair forms); interpreter shadow keys
   and no checks; SeaM `shadow.key-apart` with its memo and the same-base
   lo compare; placement postcondition made explicit (bases 2 apart, none
   at 2^w - 1; `place.shadow-gap`, which `--place-in` files can violate);
   replay prints. Tests below.
3. **Parity polish** (~150, only with measurements). The PTR_DIFF identity
   concat(B, x) - concat(B, y) = zext(x) - zext(y) (the range test of a
   same-object pair at w + 1 bits instead of 2w); concat in Ackermann's
   linear forms if a memhavoc'd shadow shows constraints the split form
   does not.
4. **Companion marking** (~100 + tests), open question 4.

Tests of stage 2:

- `test/Interp/mem/shadow-keys.mlir`: out-of-object, null, size-0, freed
  keys; a range past 2^w - 1 on `!sea.ptr<8>`; two objects whose address
  ranges would alias in an address-keyed map stay apart.
- `test/VC/shadow/`: the alias case (a store at q + 16 where placement
  puts p; load of p) is unsat in `--seam`, plain, `--mem=lambda`, and the
  interpreter agrees; `shadow-oob` and `shadow-assert` (sat, replay
  `match=yes`); a sat with a pair key validated by the replay; the
  per-object form gives the same query as the tracking form
  (`utils/encoding-diff.py`: identical); `shadow.key-apart` counted, and
  `--seam-check` checks its firings.
- A linear-size test: `vc.dag-size` of the shared form at K = 8 and K = 16
  stays within 2x of the split form (the number, not the ratio, pinned
  loosely: `vc.dag-size` below a bound).
- `utils/check-semantics.py`: no new op; the interpreter oracle tests of
  memory cover the shadow key.
- Internal uses: `test/VC/tracking/*` and `test/VC/check-inb*` unchanged;
  the query-diff and check-inb gates (gate plan).

## 9. Measurements

`shadow_asep`-style programs: K objects of M * R bytes in one memory, M
memsets of R bytes per object, then one load per object at a symbolic
offset below the object's size, all asserted non-zero (unsat). M = 16,
R = 8. Forms: **shared-shadow** (today: one `sea.mem.const 0 shadow`
pointer-indexed memory), **split-shadow** (one shadow memory per object),
**shared-plain** (one data memory: A-SEP), **pair** (the pair form of
section 3.1 written by hand: one `!sea.addr<128>` shadow memory, keys
`concat(to_int(base(p)), diff(p, base(p)))`), **pair + rule** (the same
with the prototype of `shadow.key-apart`). `sea-vc --lower --seam
--dag-stats`, Debug build, one run each; times in seconds.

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
constant start (row.const-array), no array is left to lower. All answers
are unsat. `seam.premises` counts K * M assumed accesses for every shadow
form (the memsets, section 5) and K * M + K accesses with K conditions
for shared-plain (`assume.a-sep`).

Reading:

- The pair key alone changes nothing (the compare of two concat keys has
  no rule). With the rule the size is linear: 1.9x per doubling of K,
  as split-shadow and shared-plain, at 1.4x their size.
- The extra size is the key arithmetic: per memset key one `concat`, and
  the range test of a same-object pair at 128 bits (`bvsub` of two
  concats) where split has a 64-bit `bvadd`. The ite and compare counts
  are those of split-shadow (136 each at K = 8). Stage 3's PTR_DIFF
  identity removes the concats from the range tests; with it the size
  should be close to split-shadow's (hypothesis, to measure).
- vc-time grows faster than the size in pair + rule and in shared-plain
  alike: a load's read-over-write walk visits every memset of the shared
  chain and skips the other objects' in O(1) each (K^2 M cheap
  decisions); split-shadow walks only its own chain. pair + rule is 1.45x
  shared-plain at K = 32. A per-base index of the chain would remove the
  walk for both; not proposed (no measured need).

Reproduction: the generator is a `shadow_asep.py` with a fourth form
(pair keys as above); the prototype rule is a 100-line change in
`SeaMRules.hh` (`decidePairUncached` and `decideInPair` with `inb =
false`), behind an environment switch, not committed.

## 10. Docs that change

- `include/sea/Dialect/Sea/SeaOps.td` / `SeaTypes.td` -> `dialect.md`
  (`just docs-dialect`): `sea.mem.const`'s `shadow` (the contract of
  section 1, short, with a pointer to a reference section), the memory
  type's layouts (`keyed` as layout, not role).
- `docs/reference/semantics.md`: a "Shadow memories" section (keys,
  values, no memory-safety condition, refusals), the user-facing form of
  section 1 and the `keyed` versus `shadow` table of section 6.
- `docs/design/SeaM-null.md`, "Shadow memories": point 2 generalized (the
  pair form and `shadow.key-apart`), point 4's warning.
- `docs/design/CheckInb.md`: shadow accesses get no check.
- `docs/agents/rules.md` if the rules list SeaM rules by name.
