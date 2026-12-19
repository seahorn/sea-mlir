# sea-run: Output, prints, logs

The details behind the `sea-run --help` category `output` and the workflow topic `sea-run --agent=output`, which points here. Sections: the reference text of the area (every line of a run, the prints, the locations, the diagnostics), its commands, the jsonl records, and every option of the category with its full description (`--help` shows one line each). [sea-run reference](index.md) lists the pages. The lines of `--fuzz` are in [Fuzzing campaigns](fuzz.md#output-lines).

## Reference

<a id="output"></a>OUTPUT:

```text
OUTPUT (stdout, one `key: value` per line, stable order):
  program: @<name>
  nondet: site=<n> [ctx=[i,j]] callee=<f> width=<w> value=<unsigned> origin=input|zero|random
  memread: site=<n> [ctx=[i,j]] addr=<a> width=<w> value=<unsigned> origin=...
    (ctx: the context of a site in a loop, or of an unrolled copy)
          [obj=&<o>[<off>]]                (each cell read from a source;
                                           obj: the placed object holding a
                                           concrete address)
  fnval: fn=<name> arg=<a>[,<b>...] value=<unsigned> origin=input|zero|random|fuzz
          [floats=<name>(<x>,...)=<y>]     (each value of a sea.uf function
                                           the run took, once per argument
                                           tuple; bits unsigned; floats: the
                                           float components as values; a
                                           row fn.<name>@<args>=<v> of
                                           --input-file; also each value of
                                           a bounded math op other than the
                                           reference, fn=sea.fp.<op>.<type>.
                                           <mode>.ulp<n>, docs/design/
                                           FpMath.md 6.2)
  fp.table: fn=<f> rows=<n> input=<k> random=<r>
                                           (per bounded math function the
                                           run executed: n distinct
                                           arguments, k values from rows, r
                                           drawn by --missing=random; the
                                           rest the reference)
  fnrows: overridden=<f,..> agree=<n> differ=<n> unused=<m>
                                           (--link-override-uf, rows
                                           fn.<f>@<args>=<v> of a function
                                           whose definition replaced a
                                           sea.uf declaration: the body
                                           computes <f>, each row is
                                           compared with its value when the
                                           run reaches that argument;
                                           agree/differ count the rows
                                           reached, unused those not; a
                                           differing row also warns
                                           interp.fn-row-overridden-
                                           differs; none without such rows)
  fp.env: nan=<v> denormal=<v> fp_to_int=<v>  (a run that executed an op
                                           whose value depends on the
                                           module's sea.fp_env;
                                           docs/design/FloatingPoint.md)
  value: <op> <loc> : <type> = <unsigned>  (only with --trace; block
                                           arguments print as block-arg;
                                           an abstract pointer prints its
                                           token, &heap.3[8]; an address
                                           its number and ptr=<token>)
  print: <scope>.<tag> = <value>          (the program's print ops, in
                                           execution order; see PRINTS)
  print.object: <obj> kind=<k> size=<n> [label=..] [at=..]
                [inlined-at=..] [at_name=..] [base=..]
  print.note: <unmatched sea.print.end>
  print.truncated: <records dropped by --print-limit>
  cover: <where> hits=<n>           (each sea.cover the run reached with
                                    its condition 1, n times; in the order
                                    of the first such hit)
  status: halted|assert-failed|assume-blocked|step-limit|lemma-violated|
          memory-error|error
  at: <loc of the op that ended the run>   (a failing assert: the
                                    original assert of a sea-merge-asserts
                                    program, its whole MLIR location)
  assert-at: <where>                (assert-failed; see LOCATIONS: where
                                    the failing condition is computed. A
                                    computed condition: its defining op,
                                    or through a chain of sea.and the first
                                    false conjunct's. A constant or
                                    block-argument condition (SeaHorn's one
                                    `assert false`): the last executed op
                                    before the assert with a file location
                                    (a branch, or the condition; source
                                    locations over named ones over .mlir
                                    positions; print ops never), which
                                    names the C check that failed. Only
                                    the program can name the reach site
                                    of an `assert false`: an exporter
                                    that leaves the error branch and the
                                    assert unlocated leaves the last op
                                    before them, maybe inside an inlined
                                    callee)
  assert-op: <where>                (assert-failed; see LOCATIONS: the
                                    sea.assert's own; the original one
                                    under sea-merge-asserts)
  assert-ctx: [i,j]                 (assert-failed in a loop: the iteration
                                    context of the failing assert, outermost
                                    loop first, like ctx= of a site read;
                                    no line outside loops)
  assert-path: <loc> <- <loc> ...   (assert-failed: up to 5 distinct
                                    locations of executed branches, most
                                    recent first; each <loc> is
                                    <file:line:col>[ inlined-at=..], see
                                    LOCATIONS. In a program with source
                                    locations only those: a sea.cond_br
                                    without one shows its condition's,
                                    else that of the last op before it
                                    in its block; else, like an
                                    unlocated sea.br, it is left out)
  box-all-false: index=(<k>[, <k>]) [op=<where>]   (assert-failed, a
                                    sea.box.all of the run was 0: the first
                                    such op and its first false index, row
                                    major; docs/design/BoxAll.md)
  reached: halted|assert-failed at=<where>
                                    (memory-error: the op that made the
                                    violation reachable; at: is the
                                    violation)
  message: <why, for error, memory-error and lemma-violated>
  deferred: <n> kind=null|out-of-bounds|use-after-free|double-free|bad-free
            at=<where>              (--defer-memory-errors, a run that went
                                    past n violations: the first one)
  steps: <ops executed>             (print ops are not counted)
  interp.shadow-outside: <n>        (n > 0: accesses of pointer-indexed
                                    shadow memories with a cell outside its
                                    object; no error: a shadow access is no
                                    program access)
  assume.addr0-is-null: uses=<n>    (n > 0: steps that rested on the
                                    assumption that address 0 is null: zero
                                    bytes loaded as a pointer, null's bytes
                                    loaded as an integer, ptr.to_int of null;
                                    --addr0-is-null=false: they stop the run)
  assume.memhavoc-null-noop: uses=<n>   (n > 0: memhavocs of the null
                                    pointer the run executed as no-ops, an
                                    open semantics decision;
                                    --memhavoc-null=error: a memory-safety
                                    error)
  assume.fp-nan-bits: uses=<n>      (n > 0: sea.fp ops with a NaN result,
                                    whose bits are the environment's
                                    canonical NaN; LLVM leaves them open)
  assume.fp-to-int-in-range: uses=<n>   (n > 0: sea.fp.to_si / to_ui
                                    without `saturating` given a NaN or a
                                    value out of range (poison in LLVM),
                                    which saturated; warning
                                    interp.fp-to-int-saturated)
Values print as unsigned decimal. assume-blocked means the run is
infeasible (not a bug); assert-failed means the run reached a failing
sea.assert (a bug if the inputs are feasible).

```

<a id="prints"></a>PRINTS:

```text
PRINTS (docs/design/Print.md): sea.print "t" = "x" : i64 shows the value
named x (loc("x"), or nd.<site>) most recently defined on the run; none
prints `<dangling: x>`. sea.print "t" %x : i64 (strong) reads its operand.
sea.print.mem reads memory without affecting the run (an unread cell is
peeked: `??` when no --input gives it).
Op syntax (weak: names in strings; strong: SSA operands):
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
print.mem attributes: count (elements, default 1; count_ref = "<name>":
the value of a named integer, capped at 65536), offset (bytes past the
address, signed), fmt. Element types: whole-byte integers
(little-endian), pointers, addresses. Formats (fmt): auto (default:
unsigned decimal below 2^32, else hex; an i1 as a bool), u, s, x, b
(bool), c (char), bits; hexdump (print.mem of i8 only).
Pointers print as object + offset (&heap.3[8], `end`, `oob`, `freed`,
null), also after placement (provenance through address ops and memory);
an address without provenance is a number with a `~obj[off]` hint.
--print=lines|tree|off, --print-limit=N (default 1000), --print-locs
(at=<file:line:col> [inlined-at=..] [at_name=<name>] of each print op).

```

<a id="locations"></a>LOCATIONS:

```text
LOCATIONS (assert-at, assert-op, assert-path entries; print at=): <where> is
  <file>:<line>:<col> [inlined-at=<file:line:col>[,<file:line:col>...]]
  [name=<name>]
The position comes first: a source location if the op has one, else its
position in the input .mlir file (a file sea-opt wrote keeps the position
in sea-opt's input); `-` if it has none. An op inlined from
a callee (loc(callsite(<callee> at <caller>)), nested for deeper chains)
shows its innermost position (in the callee), then ` inlined-at=` the
call sites, innermost first, outermost (the entry function's) last:
callsite("f.c":3:5 at callsite("g.c":9:2 at "main.c":20:7)) gives
`f.c:3:5 inlined-at=g.c:9:2,main.c:20:7`. ` name=<name>` follows when
the location has a name: loc("claim.x") gives `p.mlir:154:3
name=claim.x` (the op's line in the input), and
loc("claim.x"("a.py":61:4)) gives `a.py:61:4 name=claim.x`. The name is
the last field and runs to the end of the line. In print and print.object
lines the same is at=<pos> [inlined-at=..] [at_name=<name>]. A fused
location's metadata (the SeaHorn exporter's link
fused<"llvm @f %bb #i">[...]) is neither a position nor a name: only
`at:` (the whole MLIR location) shows it; a fused location without a
file position gets its .mlir position. jsonl: the position in the field
(at, op), the call sites in <field>_inlined (at_inlined, op_inlined: an
array of file:line:col strings, outermost last), the name in
<field>_name (at_name, op_name), each only when present; assert-path:
path (positions) and, when an entry was inlined, path_inlined (an array
parallel to path of call-site arrays, [] for an entry not inlined).

```

<a id="formats"></a>OUTPUT FORMATS (`--format=text|jsonl`; default text, the lines above): every stdout line one JSON object, `{"kind":"<kind>", <fields>..., "text":"<the text line(s)>"}`; `text` is the text rendering, so `jq -r .text` gives the text output (timings aside). Integers are JSON numbers below 2^53, else decimal strings; field order is stable; addresses (`base`, `addr`) are numbers. An object has one id in every record (`stack.1`, `heap.3`, `global.g`): `print.object.id`, and `obj` in `print`, `print.mem` and `memread`; join on it. Diagnostics are records too: kind `diag`, `level` (error, warning), `tag` (the `[kind]`), `message` (the first line), `notes` (the other lines), `loc`, `text` (the stderr rendering), on stdout in order with the others ([Diagnostics](../../reference/output-formats.md#diagnostics)). `--agent` prints its guide as text whatever `--format`. The record kinds and their fields: [Output formats](../../reference/output-formats.md#jsonl).

<a id="diagnostics"></a>DIAGNOSTICS (stderr): `Warning: ... [kind]` (yellow), once per kind, with a summary of repeats at exit (`--log=warn.<kind>:2` prints each); `Error: ... [kind]` (red) when the run stops with status: error. Under `--format=jsonl`: `diag` records on stdout instead. Logs: `--log`, `SEA_LOG` ([Logging](../../reference/logging.md)).

## Commands

```text
  sea-run p.mlir --format=jsonl             # one JSON object per line (jq)
  sea-run p.mlir --format=jsonl | jq -r 'select(.kind=="status").status'
  sea-run p.mlir --format=jsonl | jq -c 'select(.kind=="print") | {path, obj, off, value}'
  sea-run p.mlir --print=tree --print-locs  # the program's prints, indented
  sea-run p.mlir --print-refs=strong        # resolve weak prints to operands
```

## jsonl records

`program`, `nondet`, `memread`, `value`, `cover`, `status`, `reach`, `stat`, and the print kinds (`print`, `print.mem`, `print.mem.row`, `print.scope`, `print.object`, `print.note`, `print.truncated`): [Output formats](../../reference/output-formats.md#jsonl).

## Options

The full descriptions; `sea-run --help` shows one line each.

- `--format=<value>`: Output format of stdout
    - `=text`: `key: value` lines (default)
    - `=jsonl`: one JSON object per line ([Reference](#formats))
- `--print=<value>`: Output of the program's print ops (sea.print*)
    - `=lines`: one `print:` line each, scopes as dotted paths (default)
    - `=tree`: indented by scope
    - `=off`: none
- `--print-limit=<ulong>`: At most this many print lines (0: no limit); default 1000
- `--print-locs`: Append at=\<file:line:col\> \[at\_name=\<name\>\] to print lines
- `--print-refs=<value>`: Convert the program's prints first ([Print.md](../../design/Print.md))
    - `=asis`: as written (default)
    - `=weak`: by name (sea-print-weaken)
    - `=strong`: SSA operands (sea-print-strengthen)
- `--agent[=<topic>]`: Print the agent guide and exit: the router, or with `=<topic>` one workflow topic, `=all` everything; an unknown topic is an error that lists the topics (status 1)
- `--log=<pattern[:level],...>`: Select logs: comma-separated \<pattern\>\[:\<level\>\], pattern = a tag, \<prefix\>.\* or \*; level 1-3 (default 1), 0 = off; after SEA\_LOG, later entries win. --log=help lists the tags. warn.\<kind\>:2 prints every occurrence of a warning ([Logging](../../reference/logging.md)); `--log=fuzz.run` shows the start and end of a `--fuzz` run, `--log=fuzz.run:2` also each trial that reached new coverage
- `--log-file=<path>`: Append log events to this file instead of stderr (also SEA\_LOG\_FILE)
