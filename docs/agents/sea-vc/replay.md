# sea-vc: Counterexamples: replay, prints, locations

The details behind the `sea-vc --help` category `replay` and the workflow topics of `sea-vc --agent`, which point here. Sections: the reference text of the area, its commands with their notes, its output lines and jsonl records, and every option of the category with its full description (`--help` or the help page shows one line each). [sea-vc reference](index.md) lists the pages.

## Reference

<a id="prints"></a>PRINTS (docs/design/Print.md): sea.print / sea.print.mem / sea.print.scope / sea.print.end show values in the counterexample; the VC ignores them (the query is byte-identical without them). Weak prints name what they show (`"x"`: the value with loc("x"), or `nd.<site>`): they keep nothing alive, and a value the lowering removed prints `<dangling: x>` (never a guess). Strong prints have SSA operands: kept alive through the lowering. --print-refs=weak\|strong converts the program's prints first (sea-print-weaken / sea-print-strengthen; default asis). Op syntax (weak: names in strings; strong: SSA operands):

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

--print-limit=N (default 1000, 0 none) then print.truncated: \<dropped\>; --print-locs appends at=\<file:line:col\> \[inlined-at=..\] \[at\_name=\<name\>\] of each print op. Names live in locations: keep them (sea-opt --mlir-print-debuginfo) between tools. A summarized loop prints the values its obligations read: sea-summarize-loops adds strong prints (they stay with strip-markers), `print: loop.<head>.<w>.<name> = ...` (\<head\> the loop's sea.loop\_name, else its head id, else `#<index>`), w = init (s0), in (the ins), state (the fresh state), next (the values loop.next passes), exit.\<j\> (the values of loop.exit j); name = the block argument's NameLoc name, else its position; only integer, address, pointer and struct values are printed (not memories), and a sea.box.all claim prints `<name> = <unprinted: box.all claim>` (docs/design/PureLoops.md, "Replay prints").

A failing assert that --unroll copied out of a loop: `replay: assert-ctx: [i,...]` (jsonl `assert_ctx` of `replay`) after `replay: assert-op:`, the context of the copy (outermost loop first, as `ctx=` of `nondet:`); the copies share assert-op's location and name. None outside loops; `replay.original: assert-ctx:` is the original program's (--replay-original).

<a id="locations"></a>LOCATIONS (assert-at, assert-op, assert-path entries; print at=): \<where\> is

```text
  <file>:<line>:<col> [inlined-at=<file:line:col>[,<file:line:col>...]]
  [name=<name>]
```

The position comes first: a source location if the op has one, else its position in the input .mlir file (a file sea-opt wrote keeps the position in sea-opt's input); `-` if it has none. An op inlined from a callee (loc(callsite(\<callee\> at \<caller\>)), nested for deeper chains) shows its innermost position (in the callee), then ` inlined-at=` the call sites, innermost first, outermost (the entry function's) last: callsite("f.c":3:5 at callsite("g.c":9:2 at "main.c":20:7)) gives `f.c:3:5 inlined-at=g.c:9:2,main.c:20:7`. ` name=<name>` follows when the location has a name: loc("claim.x") gives `p.mlir:154:3 name=claim.x` (the op's line in the input), and loc("claim.x"("a.py":61:4)) gives `a.py:61:4 name=claim.x`. The name is the last field and runs to the end of the line. In print and print.object lines the same is at=\<pos\> \[inlined-at=..\] \[at\_name=\<name\>\]. A fused location's metadata (the SeaHorn exporter's link fused\<"llvm @f %bb #i"\>\[...\]) is neither a position nor a name: only `at:` (the whole MLIR location) shows it; a fused location without a file position gets its .mlir position. jsonl: the position in the field (at, op), the call sites in \<field\>\_inlined (at\_inlined, op\_inlined: an array of file:line:col strings, outermost last), the name in \<field\>\_name (at\_name, op\_name), each only when present; assert-path: path (positions) and, when an entry was inlined, path\_inlined (an array parallel to path of call-site arrays, \[\] for an entry not inlined).

## Commands

```text
  sea-vc p.mlir --print-refs=strong  # keep every printed value alive
                                 #   through the lowering (PRINTS, this page)
```

## Output lines

The lines of this area; what each means is in [Output formats and exit codes](../../reference/output-formats.md):

- [`nondet`](../../reference/output-formats.md#text)
- [`memread`](../../reference/output-formats.md#text)
- [`replay`](../../reference/output-formats.md#text)
- [`at`](../../reference/output-formats.md#text)
- [`print`](../../reference/output-formats.md#text)
- [`validate`](../../reference/output-formats.md#text)
- [`interp.earlier-version-loads`](../../reference/output-formats.md#text)
- [`interp.earlier-version-memmoves`](../../reference/output-formats.md#text)
- [`mismatch`](../../reference/output-formats.md#text)
- [`premise.failed`](../../reference/output-formats.md#text)
- [`seam.ptrint-violated`](../../reference/output-formats.md#text)
- [`seam.ptrint-unstored`](../../reference/output-formats.md#text)
- [`seam.ptrint-replay`](../../reference/output-formats.md#text)
- [`replay.original`](../../reference/output-formats.md#text)

## jsonl records

The records of this area (`--format=jsonl`): `nondet`, `memread`, `replay`, `validate`, `mismatch`, `no-clobber-violated`, `replay-original`, `print`, `print.mem`, `print.mem.row`, `print.scope`, `print.object`, `print.note`, `print.truncated`. Their fields: [Output formats and exit codes](../../reference/output-formats.md#jsonl).

## Options

The full descriptions; `sea-vc --help` (the main ones) or `sea-vc --help-page=<category>` shows one line each.

- `--replay-original`: With `--lower` (or `--sink-assumes`), on `sat`: also run the input program as it was before any pass except sea-inline-calls (which sea-vc runs right after parsing) on the model's inputs (with `--ptr-int-idiom`: the program after `sea-ptr-int-idiom`, since the input before it cannot run abstractly) (nondet sites; cells \<object\>+\<offset\> at the placed bases) and check that it fails the same assertion (`replay.original:`; exit 6 if not: a lowering bug) ([Replay on the original program](../../reference/output-formats.md#replay-on-the-original-program))
- `--print=<value>`: How the program's print ops (`sea.print*`) are shown in a sat replay
    - `=lines`: one `print:` line each, scopes as dotted paths (default)
    - `=tree`: indented by scope
    - `=off`: none
- `--print-limit=<ulong>`: At most this many print lines (0: no limit)
- `--print-locs`: Append at=\<file:line:col\> \[at\_name=\<name\>\] to print lines
- `--print-refs=<value>`: Convert the program's prints before the lowering (docs/design/Print.md)
    - `=asis`: as written (default)
    - `=weak`: by name (sea-print-weaken): nothing kept alive; a value optimized away prints \<dangling: name\>
    - `=strong`: SSA operands (sea-print-strengthen): the values are kept through the lowering
- `--x-replay-perturb=<op>`: Test only: the validation of a sat replay flips the low bit of the model's value of every result of ops of this name (e.g. `sea.fp.exp`, `sea.call`) before comparing it with the interpreter's, so a test shows that a disagreement is caught (`vc.replay-mismatch`, status 2). The model itself is not changed: a changed model would be read by the run and by the comparison alike
