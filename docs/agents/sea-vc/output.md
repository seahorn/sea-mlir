# sea-vc: Output formats

The details behind the `sea-vc --help` category `output` and the workflow topics of `sea-vc --agent`, which point here. Sections: the reference text of the area, its commands with their notes, its output lines and jsonl records, and every option of the category with its full description (`--help` or the help page shows one line each). [sea-vc reference](index.md) lists the pages.

## Reference

<a id="diagnostics"></a>DIAGNOSTICS (stderr): "Warning: ... \[kind\]" (yellow) for incomplete or approximate handling, once per kind; repeats are counted and summarized at exit (--log=warn.\<kind\>:2 prints each). "Error: ... \[kind\]" (red) when the tool cannot continue. Under --format=jsonl: diag records on stdout instead (OUTPUT FORMATS).

<a id="logs"></a>LOGS (stderr, or --log-file / SEA\_LOG\_FILE; off by default): SEA\_LOG, then --log=\<pattern\>\[:\<level\>\],... (pattern: a tag, \<prefix\>.\* or \*; level 1 flow, 2 object, 3 detail; 0 off); --log=help lists the tags. One line per event: `log: <tag> [<msg>] k=v ... [at <loc>]`; under --format=jsonl {"log":"\<tag\>","level":L,...,"text":"\<the text line\>"}. Level-1 (flow) tags, `--log=*:1` for all:

```text
  vc.phase    start phase=<p> / end phase=<p> time=<s> rss-mb vm-mb
              peak-rss-mb + sizes (progress: slow.md, PROGRESS): lower
              ops-before ops-after; encode nodes-made sides guarantees
              (its start: run=<n>, 2+ after a fallback or retry);
              simplify, solver-term nodes-made; ackermann on arrays pairs
              nodes-made; solve (time only); replay status checked
              mismatches validated. nodes-made = Expr nodes made so far in
              this run (freed ones included; not the DAG size).
  lower.pass  pass=<arg> on=<op> program=@<name> ops-before ops-after
              time, per pass run
              (failed: msg `failed`)
  vc.solve    backend result time nodes-made, per solver call of the
              verdict
```

MLIR's pass-manager options apply to the lowering: --mlir-print-ir-after-all, --mlir-print-ir-after-change, --mlir-timing, --mlir-pass-statistics; --mlir-print-ir-module-scope needs --mlir-disable-threading. --mlir-timing (stderr, at exit) also times sea-vc's phases (those of vc.phase), the lowering's passes nested under `lower`.

<a id="output-formats"></a>OUTPUT FORMATS (--format=text\|jsonl; default text, the `key: value` lines of the pages' Output lines sections): jsonl: every stdout line is one JSON object

```text
  {"kind":"<kind>", <fields>..., "text":"<the text line(s)>"}
```

`text` is the text format's rendering, so `jq -r .text` gives the text output (timings aside). Integers are JSON numbers when below 2^53, else decimal strings; field order is stable. Diagnostics are records too: kind diag, level (error, warning, remark), tag (the \[kind\]), message (the first line), notes (the other lines), loc, text (the stderr rendering), on stdout in order with the others; `jq -c 'select(.kind=="diag" and .level=="error")'` finds the errors ([Diagnostics](../../reference/output-formats.md#diagnostics)). --agent prints this guide as text whatever --format. Objects: one id in every record, the print notation (stack.1, heap.3, global.g): object.id, print.object.id, and obj in print / print.mem / memread / mismatch; join on it. Addresses (base, addr) are numbers.

jq one-liners:

```text
  sea-vc p.mlir --format=jsonl | jq -r 'select(.kind=="result").value'
  ... | jq -c 'select(.kind=="replay") | {status, at, path}'
  ... | jq -r 'select(.kind=="print") | [.path, .repr] | @tsv'
  ... | jq -r 'select(.kind=="print" and (.scope//""|startswith("loop."))) | .text'   # a summarized loop's values
  ... | jq 'select(.kind=="stat" and (.key|startswith("seam.rule."))) | {(.key): .value}'
  ... | jq -s 'map(select(.kind=="stat" and (.brunch|not))) | map({(.key): .value}) | add'
```

<a id="brunch-stats"></a>BRUNCH STATS (--brunch-stats): also prints `BRUNCH_STAT <key> <value>` lines (one token values; brunch collects them into a CSV, a source checkout's utils/bench.py too): result, vc-time, solve-time, status (the exit status; not for status 1 before the verdict), seam.premises (assumed\|off) with seam.premises-accesses / seam.premises-conditions, the assume.\* lines split the same way (assume.a-sep-seam, assume.a-sep-drop-fresh-memhavoc, assume.memset-bound-count / -bound, assume.symbolic-size-bound-allocs / -room, assume.unroll-bound-cuts / -bound, assume.addr0-is-null vc with assume.addr0-is-null-null-uses), vc.goal-constant true with vc.goal-constant-cause folded\|no-assert (decided before the solver), with --ack-relax vc.ack-relax-stop / -rounds / -kept / -conflicts, and with --seam-stats every seam.\* counter and time (also vc.\*-time). With --smt2 they go to stderr with the other statistics. Existing output unchanged.

### Output files

Output files (`--print-lowered`, `--place-out`, `--reach-programs`,
`--ack-dump-pairs`, `--reach-witness`, `--split-smt2`) are written whole:
to a temporary in the file's directory, then renamed. The path `-` is
stdout, and an existing target that is not a regular file (`/dev/stdout`,
a FIFO) is written directly. A write that fails (no such directory, a full
disk) is an error of the flag's kind, and the run stops: `vc.print-lowered`,
`place.out-file`, `vc.reach-programs`, `vc.ack-dump-pairs`,
`vc.reach-witness`, `vc.split-smt2`.

## Commands

```text
  sea-vc p.mlir --format=jsonl   # every stdout line one JSON object (jq;
                                 #   OUTPUT FORMATS, this page)
  sea-vc p.mlir '--log=*:1'      # the whole flow: phases, passes, solver
                                 #   calls (LOGS, this page)
```

## Output lines

The lines of this area; what each means is in [Output formats and exit codes](../../reference/output-formats.md):

- [`tool.version`](../../reference/output-formats.md#text)
- [`vc.config`](../../reference/output-formats.md#text)
- [`lemmas`](../../reference/output-formats.md#text)
- [`program`](../../reference/output-formats.md#text)
- [`object`](../../reference/output-formats.md#text)
- [`vc-time`](../../reference/output-formats.md#text)
- [`solve-time`](../../reference/output-formats.md#text)
- [`solver-answer`](../../reference/output-formats.md#text)
- [`result`](../../reference/output-formats.md#text)
- [`covers`](../../reference/output-formats.md#text) (`covers: ignored=<n>`: a program with sea.cover ops, run without --reach kind covers)

## jsonl records

The records of this area (`--format=jsonl`): `stat`, `line`, `lemmas`, `program`, `object`, `result`. Their fields: [Output formats and exit codes](../../reference/output-formats.md#jsonl).

## Options

The full descriptions; `sea-vc --help` (the main ones) or `sea-vc --help-page=<category>` shows one line each.

- `--format=<value>`: Output format of stdout
    - `=text`: `key: value` lines (default)
    - `=jsonl`: one JSON object per line (see --agent)
- `--brunch-stats`: Also print BRUNCH\_STAT \<key\> \<value\> lines (brunch's format)
- `--agent`: Print a terse guide for agents and exit
- `--help-page[=<page>]`: Print the list of help pages and exit; `=<page>`: print that page (a category's name), the category's options that `--help` leaves out, one entry each with description, values and default, then exit. `--help` is the short main page (the options of the common workflows, and the page list); every other visible option is on its category's page; `--help-hidden` lists every option, internal and test ones too. An unknown page is an error that lists the pages (status 1)
- `--log=<pattern[:level],...>`: Select logs: comma-separated \<pattern\>\[:\<level\>\], pattern = a tag, \<prefix\>.\* or \*; level 1-3 (default 1), 0 = off; after SEA\_LOG, later entries win. `--log=help` lists the tags. `--log=warn.<kind>:2` prints every occurrence of a warning kind ([Logging](../../reference/logging.md))
- `--log-file=<path>`: Append log events to this file instead of stderr (also SEA\_LOG\_FILE)
