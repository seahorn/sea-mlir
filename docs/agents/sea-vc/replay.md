# sea-vc: Counterexamples: replay, prints, locations

The details behind the `sea-vc --help` category `replay` and the workflow topics of `sea-vc --agent`, which point here. Sections: the reference text of the area, its commands with their notes, its output lines and jsonl records, and every option of the category with its full description (`--help` shows one line each). [sea-vc reference](index.md) lists the pages.

## Reference

PRINTS (docs/design/Print.md): sea.print / sea.print.mem / sea.print.scope / sea.print.end show values in the counterexample; the VC ignores them (the query is byte-identical without them). Weak prints name what they show (`"x"`: the value with loc("x"), or `nd.<site>`): they keep nothing alive, and a value the lowering removed prints `<dangling: x>` (never a guess). Strong prints have SSA operands: kept alive through the lowering. --print-refs=weak\|strong converts the program's prints first (sea-print-weaken / sea-print-strengthen; default asis). Op syntax (weak: names in strings; strong: SSA operands):

```text
  sea.print "t"                             a tag line
  sea.print "t" = "x" : i64 {fmt = "s"}     the value named x (loc("x"),
                                            or nd.<site>: a nondet's result)
  sea.print "t" %x : i64                    strong
  sea.print "t" %s : !sea.struct<i32, i64> {names = ["a", "b"]}
  sea.print.mem "t" = "nd.<site>"["<ptr>"] : i32 {count = 4, offset = 8}
                                            memory: nd.<site> of a
                                            sea.mem.nondet / sea.memhavoc
                                            (the region) or a named memory
                                            value; <ptr>: a named pointer or
                                            address
  sea.print.mem "t" %m[%p], %n : !sea.mem<!sea.ptr<64>, i8>, i64 -> i8
                                            strong (%n: the count)
  sea.print.scope "t" ... sea.print.end "t" nests tags as t.<tag>
```

print.mem attributes: count (elements, default 1; count\_ref = "\<name\>": the value of a named integer, capped at 65536), offset (bytes past the address, signed), fmt. Element types: whole-byte integers (little-endian), pointers, addresses. Formats (fmt): auto (default: unsigned decimal below 2^32, else hex; an i1 as a bool), u, s, x, b (bool), c (char), bits; hexdump (print.mem of i8 only). Lines (--print=lines, default; tree: indented by scope; off):

```text
  print: <scope>.<tag> = 5 : ui32 | -1 : si32 | 0xff : i8 | true
  print: <tag> = &heap.3[8]       (object + byte offset; `end` one past,
                                  `oob` outside, `freed`; null, &null[8],
                                  &func.f; an address without provenance:
                                  0x1000 or 0x1000 ~heap.3[8], a hint)
  print: <tag> = heap.3[0..20]    (a hex dump: then `<tag> +00: xx .. |ascii|`
                                  rows, `*` for repeated rows; `..` a byte
                                  the model leaves unconstrained, `??` one
                                  no source gives)
  print: <tag>[i] = ...           (print.mem count > 1); `(default)` after
                                  a value read from unconstrained bytes
  print.object: heap.3 kind=heap size=24 [label=<l>] [at=<file:line:col>]
                [inlined-at=..] [at_name=<name>] [base=0x..]   (once, before the first
                                  line using it; at: the allocation)
```

--print-limit=N (default 1000, 0 none) then print.truncated: \<dropped\>; --print-locs appends at=\<file:line:col\> \[inlined-at=..\] \[at\_name=\<name\>\] of each print op. Names live in locations: keep them (sea-opt --mlir-print-debuginfo) between tools.

LOCATIONS (assert-at, assert-op, assert-path entries; print at=): \<where\> is

```text
  <file>:<line>:<col> [inlined-at=<file:line:col>[,<file:line:col>...]]
  [name=<name>]
```

The position comes first: a source location if the op has one, else its position in the input .mlir file; `-` if it has none. An op inlined from a callee (loc(callsite(\<callee\> at \<caller\>)), nested for deeper chains) shows its innermost position (in the callee), then ` inlined-at=` the call sites, innermost first, outermost (the entry function's) last: callsite("f.c":3:5 at callsite("g.c":9:2 at "main.c":20:7)) gives `f.c:3:5 inlined-at=g.c:9:2,main.c:20:7`. ` name=<name>` follows when the location has a name: loc("claim.x") gives `p.mlir:154:3 name=claim.x` (the op's line in the input), and loc("claim.x"("a.py":61:4)) gives `a.py:61:4 name=claim.x`. The name is the last field and runs to the end of the line. In print and print.object lines the same is at=\<pos\> \[inlined-at=..\] \[at\_name=\<name\>\]. A fused location's metadata (the SeaHorn exporter's link fused\<"llvm @f %bb #i"\>\[...\]) is neither a position nor a name: only `at:` (the whole MLIR location) shows it; a fused location without a file position gets its .mlir position. jsonl: the position in the field (at, op), the call sites in \<field\>\_inlined (at\_inlined, op\_inlined: an array of file:line:col strings, outermost last), the name in \<field\>\_name (at\_name, op\_name), each only when present; assert-path: path (positions) and, when an entry was inlined, path\_inlined (an array parallel to path of call-site arrays, \[\] for an entry not inlined).

## Commands

```text
  sea-vc p.mlir --print-refs=strong  # keep every printed value alive
                                 #   through the lowering (PRINTS)
```

## Output lines

```text
  nondet: site=<n> [ctx=[i,j]] callee=<f> width=<w> value=<unsigned>
                                  (sat: from the model; ctx: the copy's
                                  context, a site of an unrolled loop)
  memread: site=<n> [ctx=[i,j]] addr=<a> width=<w> value=<v> [obj=&<o>[<off>]]
                                  (sat: cells from the model; obj: the
                                  placed object the cell lies in)
  replay: <interpreter status, expected assert-failed>   (with
                                  --ptr-companion=check any status: the
                                  property is A-PTRINT, below)
  replay: assert-at: <where>   (after `replay: assert-failed`; see
                                  LOCATIONS: where the failing condition
                                  is computed. A computed condition: its
                                  defining op, or through a chain of
                                  sea.and the first false conjunct's (the
                                  original assert's condition under
                                  sea-merge-asserts). A constant or
                                  block-argument condition (SeaHorn's one
                                  `assert false`): the last executed op
                                  before the assert with a file location
                                  (a branch, or the condition; source
                                  locations over named ones over .mlir
                                  positions; print ops never), which
                                  names the C check that failed. Only the
                                  program can name the reach site of an
                                  `assert false`: an exporter that leaves
                                  the error branch and the assert
                                  unlocated leaves the last op before
                                  them, maybe inside an inlined callee)
  at: <loc of the op that ended the replay>   (a failing assert: the
                                  original assert under sea-merge-asserts,
                                  its whole MLIR location)
  replay: assert-op: <where>   (see LOCATIONS; the failing sea.assert's
                                  own; the original one under
                                  sea-merge-asserts)
  replay: assert-path: <loc> <- <loc> ...    (up to 5 distinct locations of
                                  executed branches, most recent first;
                                  each <file:line:col>[ inlined-at=..],
                                  see LOCATIONS. In a program with source
                                  locations only those: a sea.cond_br
                                  without one shows its condition's, else
                                  that of the last op before it in its
                                  block; else, like an unlocated sea.br,
                                  it is left out)
  print: ... / print.object: ... / print.note: ... / print.truncated: <n>
                                  (sat: the program's print ops, run on the
                                  model's inputs after the replay status;
                                  see PRINTS)
  validate: checked=<values> mismatches=<n> dontcare=<n>   (dontcare: values
                                  the model leaves unconstrained, its
                                  evaluation a term: not compared; a nondet
                                  or memory cell so left replays as 0,
                                  origin default)
  interp.earlier-version-loads: <n>   (loads of an earlier memory version,
                                  Mem-SSA no-clobber claims: checked by
                                  validate, so counted here instead of
                                  the interp.load-earlier-version warning)
  interp.earlier-version-memmoves: <n>   (memmoves whose source is an
                                  earlier version; instead of the
                                  interp.memmove-earlier-version warning)
  mismatch: <value> <loc> interp=<v> model=<v|none> [obj=&<o>[<off>]]
                                  (one per mismatch; obj: the placed object
                                  an address value lies in)
  replay: no-clobber-violated: <file:line:col> (...)   (after the
                                  mismatches: a load of an earlier memory
                                  version whose value mismatches, or that
                                  a mismatch depends on (an is_modified
                                  appears as a load of its shadow memory,
                                  at the is_modified's location): the in-place
                                  interpreter read a cell overwritten since
                                  the version; the program's Mem-SSA
                                  no-clobber claim (Memory.md) fails there,
                                  not the VC; exit 2, vc.replay-mismatch
                                  names the claim. Also a memmove from an
                                  earlier version that a mismatch depends
                                  on: it may have copied such cells (not
                                  checked per cell); with only memmoves
                                  named, vc.replay-mismatch leaves a VC
                                  bug open)
  premise.failed: <name> [size=<n> room=<r>] at=<where>   (sat, after
                                  validate: the replayed run fails a
                                  premise assert, not a property assert:
                                  --symbolic-size=assert, name
                                  symbolic-size-bound, at the allocation
                                  whose size n (the counterexample's;
                                  `?`: not found) exceeds its room r; a
                                  bound in the harness passes it, and so
                                  may a rerun with --max-symbolic-size >= n
                                  if placement can give that room (else
                                  place.out-of-space: an unbounded nondet
                                  size can be huge). Error
                                  vc.premise-failed, exit 4;
                                  replay: assert-op names the allocation)
  seam.ptrint-violated: <loc> addr=<q> [obj=&<o>[<off>]] bits=<b> stored=<p>
  seam.ptrint-unstored: <loc> addr=<q> [obj=&<o>[<off>]] bits=<b>
                                  (--ptr-companion=check, sat: a split
                                  pointer load of the replayed run whose
                                  A-PTRINT guard fails: the pointer last
                                  stored at q (its bits p) is not the
                                  loaded bits b (violated), or no pointer
                                  was stored at q (unstored: A-PTRINT names
                                  none); loc the sea.addr.from_bits.
                                  The replay keeps the stored pointers as
                                  the VC's companion does)
  seam.ptrint-replay: loads=<n> holds=<n> violated=<n> unstored=<n>
                                  (--ptr-companion=check, sat: the split
                                  pointer loads the run executed; the sat
                                  is confirmed (exit 0) iff one fails, else
                                  vc.replay-no-failure, exit 2)
  replay.original: status=<s> at=<file:line:col|-> match=yes|no|undetermined
      nondets=<n> cells=<n> defaulted=<n> unmapped=<n> [box-all-false=(<k>..)]
      [earlier-version-loads=<n>] [earlier-version-memmoves=<n>]
      [earlier-version-is-modified=<n>]   (box-all-false: the first false index
                                  of the input's first false sea.box.all;
                                  the lowered program's nondet
                                  box.all.<tag>.<d> is the trip number t
                                  of dimension d, index = lo + step*t)
                                  (--replay-original, sat confirmed by the
                                  replay above: the input program as it
                                  was before any pass (with
                                  --ptr-int-idiom: after sea-ptr-int-idiom,
                                  the input before it cannot run
                                  abstractly), run on the model's
                                  inputs (nondets by site; a cell
                                  <object>+<offset> at the object's placed
                                  base; widened words split little-endian),
                                  deferring memory-safety violations.
                                  match=yes: it fails the same assertion
                                  (status assert-failed, or memory-error
                                  that reached it): the same id, which
                                  each sea.assert gets before the clone
                                  (attribute sea.assert_id, kept by
                                  sea-merge-asserts on its branches); an
                                  assert without one by its location, if
                                  no other
                                  assert has it. defaulted: inputs the
                                  model leaves unconstrained, unmapped:
                                  sites (kind, number, callee / name) or
                                  objects the lowered program has not;
                                  both read as 0. undetermined: the
                                  interpreter cannot run it (ptr.to_int
                                  before placement, ...) or hits the step
                                  limit (a large sea.box.all), it loads an
                                  earlier memory version or a memmove or
                                  is_modified reads one, it read an
                                  unmapped input, or the assert cannot be
                                  told apart: warning
                                  vc.replay-original-undetermined, exit
                                  unchanged. no: exit 6, or 4 after a
                                  memory-safety violation. Not a match:
                                  `replay.original: expected: <loc>
                                  [assert=<id>]`, `got:`, `message:` lines
                                  follow)
  replay.original: assert-ctx: [i,j]   (the original's failing assert ran in
                                  a loop: its iteration context, outermost
                                  loop first; no line outside loops)
  replay.original: skipped (<reason>)   (no lowering ran, a check job, or
                                  --ptr-companion=check)
```

## jsonl records

Kind, then fields (`--format=jsonl`).

```text
  nondet        site, [ctx] (a string, `[3,0]`), callee, width, value
  memread       site, [ctx], addr, width, value, [obj + off] (the object id and
                the cell's offset in it; text obj=&<obj>[<off>])
  replay        status, [at] [at_inlined] [at_name] (assert-at), [loc]
                (at:), [op] [op_inlined] [op_name] (assert-op), [path]
                (array, most recent first) [path_inlined], [message];
                one record
                for the `replay:` / `at:` / `message:` lines (text has
                several lines)
  validate      checked, mismatches, dontcare
  mismatch      def (`<op> <loc>`), type, interp, model (null: none),
                [obj + off] (an address: the object it points into)
  no-clobber-violated  loc (the load's or memmove's file:line:col)
  replay-original  (--replay-original) status, at, match, nondets, cells,
                defaulted, unmapped, [box_all_false],
                [earlier_version_loads], [earlier_version_memmoves],
                [earlier_version_is_modified], [assert_ctx], [expected,
                got, message] (not a match); skipped: status `skipped`,
                reason; one record for the `replay.original:` lines
  print         path (scope.tag[.leaf|[i]]), [scope], [at], [at_inlined],
                [at_name], [depth] (tree),
                and the value: type (iN|ptr|addr), integers fmt + value
                (signed for fmt s), pointers obj + off [+ state
                end|oob|freed], addresses addr [+ obj/off with provenance,
                else near/near_off for a `~obj[off]` hint], repr (the
                value's text: `100 : si64`, `&heap.3[0]`); error
                (dangling|stale|pointer-bytes|not-a-pointer) + ref,
                unknown (`?`), default (model default) when they apply
  print.mem     (hexdump header) path, obj + lo + hi (or addr_lo/addr_hi
                without provenance), bytes (hex, 00 where unknown),
                unknown / default: [[lo,hi),...] byte ranges, repr
  print.mem.row path, row (one hexdump row as text)
  print.scope   (--print=tree) path, tag, depth
  print.object  id, objkind, size, [label], [at], [at_inlined],
                [at_name], [base], [freed]
  print.note    message
  print.truncated count
```

## Options

The full descriptions; `sea-vc --help` shows one line each.

- `--replay-original`: With --lower (or --sink-assumes), on sat: also run the input program as it was before any pass on the model's inputs (with --ptr-int-idiom: the program after sea-ptr-int-idiom, the input before it cannot run abstractly) (nondet sites; cells \<object\>+\<offset\> at the placed bases) and check that it fails the same assertion (replay.original:; exit 6 if not: a lowering bug)
- `--print=<value>`: Output of the program's print ops (sea.print\*) in a sat replay
    - `=lines`: one `print:` line each, scopes as dotted paths (default)
    - `=tree`: indented by scope
    - `=off`: none
- `--print-limit=<ulong>`: At most this many print lines (0: no limit)
- `--print-locs`: Append at=\<file:line:col\> \[at\_name=\<name\>\] to print lines
- `--print-refs=<value>`: Convert the program's prints before the lowering (docs/design/Print.md)
    - `=asis`: as written (default)
    - `=weak`: by name (sea-print-weaken): nothing kept alive; a value optimized away prints \<dangling: name\>
    - `=strong`: SSA operands (sea-print-strengthen): the values are kept through the lowering
