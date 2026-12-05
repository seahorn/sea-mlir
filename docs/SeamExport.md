# sea-seam-export: SeaM terms for the Lean conformance checks

`sea-seam-export` prints the SeaM terms of one straight-line `sea.program`
as one JSON document. It is the exporter of the conformance checks of
[seam-lean](https://github.com/seahorn/seam-lean), where the SeaM pointer
semantics, its erasure to bit-vectors and the rewrite rules are formalized
in Lean. That formalization is not part of a sea-mlir release; the checks
run from seam-lean, against a pinned sea-mlir revision.

The tool builds nothing itself. Production code builds every term:
`SeaOpSem` (the VC encoding), the `SeaMRewriter` inside it, and
`SeaOpSem::solverTerm` (the solver boundary). The tool prints the terms as
built and re-implements no rule. No solver runs.

## What seam-lean does with it

- **Semantics and erasure.** For a concrete input, the value of every
  register in `sea-run` must equal Lean's evaluation of its raw term, of
  the Lean erasure of that term, and of production's erased term
  (`erased_roots`). The raw lanes give the terms before any rewrite.
- **Rule witnesses.** With `--firings`, every rule application of a run is
  a record `premise -> lhs = rhs`. A Lean checker validates each one as an
  instance of a proved rule.

## Usage

```
sea-seam-export p.mlir [--lane=<lane>] [--firings] [--address-bits=8]
sea-seam-export --agent | --version | --help
```

Input: a module with exactly one `sea.program`. The program has one block
without arguments, ends in `sea.halt`, is placed (`sea.segment`,
`!sea.addr<N>`, N = `--address-bits`), and uses byte memories indexed by
N-bit addresses. The program is taken as given, with no lowering.
`sea.umulo` and `sea.smulo` are encoded with the native predicates
(`umul_no_overflow`, `smul_no_overflow`, `smul_no_underflow`), as `sea-vc`
encodes them for its default solver z3 (and Bitwuzla); for Yices
`sea-vc --lower` expands them first (`sea-expand-intrinsics`); without
`--lower` it refuses them (`vc.intrinsic`). The pointer
mode is `address` if the program has `sea.addr.from_int`, else `opaque`
(as `sea-vc --ptr-mode=auto` decides).

Status: 0 exported; 1 error, with nothing on stdout (see "Fail closed");
3 exported, but some firings are unexpressible.

## Lanes

A lane is one configuration of `SeaOpSem`. `sea_vc` in the output names
the `sea-vc` command whose VC terms the lane builds. It is empty when no
`sea-vc` run builds them.

| lane | `sea_vc` | what |
|---|---|---|
| `memory-rules0` (default) | | the `--seam --seam-wide` encoding with the memory rules, simplification, the layout decision and the premises off; the pointer rules run at accesses |
| `seam-wide-inb0-simplify0-layout0` (`--rewrite`) | `sea-vc --seam --seam-wide --seam-premises=0 --seam-simplify=0 --seam-layout=0` | memory rules on |
| `raw-wide` | | the `--seam --seam-wide` encoding before any rule |
| `raw` | | the `--seam` encoding (byte accesses) before any rule |
| `seam-wide-inb0` | `sea-vc --seam --seam-wide --seam-premises=0` | |
| `seam-inb0` | `sea-vc --seam --seam-premises=0` | |
| `seam-inb0-pull-concat` | `sea-vc --seam --seam-premises=0 --seam-pull-concat=4` | split (byte) pointer loads resolved; the only lane where `ptr.load-resolve-concat` can fire |
| `seam-wide` | `sea-vc --seam --seam-wide` | under the premises (`"ainb": true`) |
| `seam` | `sea-vc --seam` | under the premises (`"ainb": true`) |
| `seam-stride` | `sea-vc --seam --seam-stride` | under the premises (`"ainb": true`); R-STRIDE can fire |
| `seam-inb0-stride` | `sea-vc --seam --seam-premises=0 --seam-stride` | byte accesses, no premises; R-STRIDE can fire |
| `seam-wide-stride` | `sea-vc --seam --seam-wide --seam-stride` | wide accesses, under the premises (`"ainb": true`); R-STRIDE can fire |
| `plain` | `sea-vc` | no SeaM and no rewriter. The boundary is `PtrIndexExpander` (the lowering's arithmetic) |
| `simplify` | `sea-vc --simplify` | no SeaM: the bit-vector and Boolean rules only |

Notes:
- Each `sea_vc` command sets the same `SeaMOptions` fields as the lane.
  The other fields keep their defaults in both.
- `raw-wide` and `raw` switch the rewriter off (`SeaMOptions::rules =
  false`, set only by this tool). Their terms are the encoding's own.
- Lanes with simplification also normalize the side conditions and the
  registers with `SeaOpSem::simplify`, as `sea-vc` normalizes its side
  conditions and query.
- Lanes without wide accesses (`raw`, `seam-inb0`, `seam-inb0-pull-concat`, `seam`, `seam-stride`, `seam-inb0-stride`, `plain`,
  `simplify`) refuse a multi-byte access (`vc.wide-access`). `sea-vc
  --lower` would split it.
- A premise lane (`seam-wide`, `seam`, `seam-stride`, `seam-wide-stride`) is an error when the program has a static out-of-object
  access (its firings would rest on a premise the program may break;
  `sea-vc` reports it and keeps the premises).
- In `plain` and `simplify`, an object is its placed address
  (`fromInt(n)`), not a `segment` node.

## Format (schema 5)

One JSON object with sorted keys:

| key | value |
|---|---|
| `schema` | `5`: an object is a `segment` node with its address, and `side` has no layout equations (docs/design/PtrSegment.md). 3 before; 4 is taken by an older envelope of the formal model's importers; 2 before the premises were renamed (`premises` values, `sea_vc` flags). Additions (new keys, new term ops) keep the number; an incompatible change bumps it |
| `lane`, `sea_vc` | the lane and its `sea-vc` command (see above) |
| `ptr_mode` | `address` or `opaque` |
| `address_bits` | N |
| `ainb` | whether the premises A-SEP, A-NULL, A-NOWRAP were used (the premise lanes; the key keeps its name) |
| `rewrite` | whether the memory rules ran |
| `roots` | `[{name, location, operation, term}]`: every `iN`, address and memory result, in program order |
| `side` | `[term]`: the side conditions. No layout equation: each `segment` node carries its address, and a reader states `addr(obj.<name>) = addr` itself |
| `sources` | `[{site, ctx?, term}]` for `sea.nondet`, `sea.mem.nondet` and `sea.memhavoc` (the havoc array; `ctx`, optional: the context of an unrolled copy, a list of integers, absent if empty; (site, ctx) is unique, site alone is not), and `[{fixed, term}]` for `sea.segment` with its placed base (in a SeaM lane `fixed` equals the segment node's `addr`) |
| `probes` | `[{location, bytes, memory, address}]`: the operands of each load |
| `erased_roots` | `[{name, location, term}]`: the non-memory roots after `solverTerm` (no pointer sort is left) |
| `erased_side` | `[term]`: the conditions of the erased query: first the layout `eq(obj.<name>, base)` that `sea-vc`'s boundary adds (`SeaOpSem::withLayoutFacts`; an erased object is the variable `obj.<name>`), then the side conditions after `solverTerm` |
| `firings` | (`--firings`) see below |
| `firings_unexpressible` | (`--firings`) how many firings carry `unexpressible` |

Names are the VC's: `nd.<site>_0` for a nondet, `obj.<name>` for an
object (the `name` of its `segment` node; the variable of the erased
object), and the printed MLIR name for a root. A name is used at one sort
only, and the tool refuses a second sort.

### Terms

A term is `{sort, [bits], op, args, ...}`. `sort` is `bv` (with `bits`),
`bool`, `ptr` (with `bits` = N) or `memory` (N-bit addresses, byte cells).
Numerals (the `bv` value, `smap` offsets, `fixed`, a segment's `addr`) are strings in the form
of the Expr printer: decimal below 65535, lowercase hex with a `0x` prefix
from 65535 up (`0x3ffff80`). A `bv` value is unsigned; a negative one,
which should not occur, would print as `-5` or `0x-ffff`. The `stride`,
`constant` and `byte_offset` fields of `index` and `offset` are signed
decimal.

| op | args and fields |
|---|---|
| `bv` | `value` (unsigned, below 2^bits) |
| `bool` | `value` (true / false) |
| `var` | `name` |
| `segment` | no args; `sort` `ptr`, `bits` = N, `name` (`obj.<name>`), `addr` (the placed base, a numeral): the object `PTR_SEGMENT(<name>, addr)`, printed `segment(obj.<name>, 0x<addr>)` by Expr |
| `ite`, `eq`, `ult`, `ule`, `not`, `and`, `or` | `args`; `and` and `or` are n-ary |
| `add`, `sub`, `mul`, `concat` | `args`; `add` and `mul` may be n-ary (left to right); `concat` may be n-ary, first arg most significant |
| `extract` | one arg; `start`, `length` (bits) |
| `slt`, `sle` | two bit-vector args of one width; a `bool` term: signed (two's complement) less-than, less-or-equal |
| `ne` | the arguments of `eq`; a `bool` term: the negation of `eq` |
| `ugt`, `uge`, `sgt`, `sge` | two bit-vector args of one width; a `bool` term: unsigned / signed (two's complement) greater-than, greater-or-equal |
| `udiv`, `sdiv`, `urem`, `srem` | two bit-vector args of one width; a bit-vector of that width. SMT-LIB total: x `udiv` 0 is all ones, x `urem` 0 is x; `sdiv` and `srem` are the signed forms by the sign cases of SMT-LIB `bvsdiv` / `bvsrem` (x `sdiv` 0 is -1 for x >= 0 and 1 for x < 0, x `srem` 0 is x; the `srem` result has the sign of x (when nonzero); INT_MIN `sdiv` -1 is INT_MIN and INT_MIN `srem` -1 is 0, the wrapped results) |
| `bvand`, `bvor`, `bvxor` | bit-vector args of one width, at least two, in order (n-ary is allowed, as `add`); a bit-vector of that width |
| `shl`, `lshr`, `ashr` | two bit-vector args of one width: the value and the shift amount (unsigned, same width); a bit-vector of that width. A shift amount of at least the width gives 0 (`shl`, `lshr`) or the sign fill, all ones for a negative value and 0 otherwise (`ashr`; below the width it fills with the sign bit) |
| `sext`, `zext` | one bit-vector arg; the result's `bits` (at least the arg's `bits`): the arg sign- or zero-extended |
| `umul_no_overflow`, `smul_no_overflow`, `smul_no_underflow` | two bit-vector args of one width n; a `bool` term over the product of the args as unbounded integers: `umul_no_overflow` is true iff the unsigned product is below 2^n; `smul_no_overflow` iff the signed (two's complement) product is at most 2^(n-1) - 1; `smul_no_underflow` iff it is at least -2^(n-1). z3's `Z3_mk_bvmul_no_overflow` (unsigned / signed) and `Z3_mk_bvmul_no_underflow`. `sea.umulo` is `not(umul_no_overflow(a, b))` and `sea.smulo` is `not(and(smul_no_overflow(a, b), smul_no_underflow(a, b)))` (`bv::mulOverflows`), the overflow bits sea-run computes (`APInt::umul_ov` / `smul_ov`: the product does not fit in n bits) |
| `select`, `store` | memory, address[, value] |
| `constMem` | one arg: the value of every cell |
| `wselect`, `wstore` | memory, address[, value]; `bytes`, `alignment` (the promised alignment) |
| `mset`, `mcopy`, `mhavoc` | the memory-operation terms of `docs/design/SeaM-memops.md`, args as in Expr |
| `mfill` | memory, destination; `data` `[byte, ...]` (integers 0..255, byte i at destination + i, at least one, fewer than 2^N): the fill of `docs/design/MemFill.md` (seam-lean `RangeExpr.mfill`; Expr's length argument is the data's length and is not exported); SeaM lanes only |
| `smap` | base memory, object; `entries` `[{offset, value}]`, newest first, numeral offsets |
| `addr`, `toInt`, `toBits`, `fromInt`, `fromBits` | one arg (`docs/design/PtrSort.md`) |
| `diff`, `ptrEq` | two pointers |
| `unitOverlap` | two pointers: the unit alias marker `IS_OVERLAP(p, 1, q, 1)` |
| `index` | one arg (the base); `indices` `[{stride, value}]`, `constant`, `byte_offset`, `flag` (`plain`, `nusw`, `nuw`) |
| `offset` | no arg; `indices`, `constant`, `byte_offset` |

A program with `sea.box.set` is refused (`sea.box.set (the SeaM term mgen)
has no export schema node yet`): mgen, its SeaM term
(docs/design/BoxSet.md, "SeaM"), carries a body over a bound index and
waits for its schema node and seam-lean counterpart (stage 4).

### Firings

With `--firings` (a lane with rules), the tool records the rewriter's trail
(`include/sea/Expr/RewriteTrail.hh`, as `sea-vc --seam-trail` does). Each
rule call that changed its term gives one record, in order:

| key | value |
|---|---|
| `id` | the firing's number in the run |
| `rules` | the rule, then the decisions it rests on (`["row.store-skip", "cmp.diff-base"]`) |
| `premises` | the premise kinds used: `A-SEP`, `A-NULL`, `A-NOWRAP`, `LAYOUT`, `ALIGN`, `PTR-INDEX` |
| `op` | the VC operation: `load`, `store`, `addr` (an access address), or `side` / `query` (the final normalization) |
| `loc`, `units` | the operation's location and access size (when it has them) |
| `lhs`, `rhs` | raw terms. `lhs` is the term the rule was given, with its kids already rewritten |
| `premise` | a term: `SeaOpSem::firingPremise`, which is true, or the layout and the in-bounds conditions the rule relies on; a raw term like `lhs` and `rhs` (with `PTR-INDEX`: the `sea.ptr.index` promise, `sle` over `sext` / `zext` at a wider width; with `ALIGN`: `eq(bvand(addr(p), al - 1), 0)` per promised alignment `al`) |

The statement is `premise -> lhs = rhs`, with pointers compared by address
and memories cell by cell. `sea-vc --seam-check` checks the same statement
with a solver after the boundary. A firing whose premise cannot be stated,
or whose terms the format cannot express, gets `unexpressible: <why>`
instead of `lhs`, `rhs` and `premise`, and a warning
`export.firing-unexpressible`. The status is then 3, and a witness check
must not count that firing. An unsatisfiable premise makes its firing
trivially valid. A checker should reject one, as `--seam-check` does
(`premise-false`). The export itself runs no solver and does not classify
firings.

## Fail closed

An operator, a sort or a width that the format has no node for, a program
that is not straight-line, an unknown lane, and a static out-of-object access in a
premise lane are each an error (`[validation.export]`, status 1, nothing on
stdout). Nothing is skipped or approximated. Tests: `test/SeamExport/`.
A program the VC cannot encode is an error of the VC's kind, with the
location, status 1 and nothing on stdout, for example: an abstract (unplaced) program
(`[vc.abstract-program]`, as `sea-vc` refuses it), an op `SeaOpSem` does
not encode (`[vc.unsupported-op]`), an intrinsic it leaves to
`sea-expand-intrinsics` (`[vc.intrinsic]`), a multi-byte access in a lane
without wide accesses (`[vc.wide-access]`).
