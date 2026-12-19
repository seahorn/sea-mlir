# Running the tools

## Read the guide first

Every tool has `--agent`: a plain-text guide to what the tool does, why to
use it instead of reasoning by hand, typical commands, output lines and
exit codes. `sea-vc --agent` is a short map: what the tool is for, which
workflow answers which goal, the exit codes and a list of workflow topics,
each printed by `sea-vc --agent=<topic>` (`--agent=all`: all of them). Its
main options are in `sea-vc --help`, one line each, grouped by category,
with the list of help pages; `sea-vc --help-page=<page>` prints the other
options of a category. Each category names its page under [sea-vc reference](sea-vc/index.md), which
holds the details. `sea-run --agent` is a map of the same kind (running a
program, fuzzing it, replaying inputs), with its pages under
[sea-run reference](sea-run/index.md).

```bash
sea-vc --agent
sea-run --agent
sea-opt --agent
sea-reduce --agent
sea-seam-export --agent
sea-reduce-test --agent
```

Each guide's title line is followed by two lines that say where these
docs are. A guide cites pages as repository paths (`docs/agents/slow-vc.md`);
they are relative to the `DOCS:` directory:

```text
DOCS: <prefix>/share/doc/sea-mlir (installed with this binary: the docs of this release; ...)
DOCS-WEB: https://seahorn.github.io/sea-mlir/ (follows main, not this release; docs/<page>.md is at https://seahorn.github.io/sea-mlir/<page>/ except docs/design/ and docs/<Capitalized>.md, which are only in the repository: https://github.com/seahorn/sea-mlir/tree/v0.5.0/docs)
```

`DOCS:` is found from the tool's real path (symlinks resolved, so a
Homebrew `bin/` link works): an install's `share/doc/sea-mlir`, else, for a
binary in a build directory, the source tree that `CMakeCache.txt` names
(possibly newer than the binary), else `none`. The web site follows `main`,
so it may describe options that a release does not have, and it leaves out
`docs/design/` and the capitalized pages (`docs/Release.md`). For those,
`DOCS-WEB` names the repository's `docs/` at the release tag when the tool
is a build of exactly that tag (`--version` shows `(v<x.y.z>)`), else at
`main`.

In a source tree, `python3 utils/bench.py --agent` describes the
benchmark harness.

## Which tool for which question

| question | tool |
|---|---|
| Does the assertion hold for all inputs? | `sea-vc` |
| What does the program do on these inputs? | `sea-run --input=<site>=<value>,...` |
| Is there a failing input, found cheaply, before or beside a proof? | `sea-run --fuzz` (`sea-run --agent=fuzz`) |
| Which inputs get past an assume, and how far do random runs get? | `sea-run --fuzz` ([Steering the fuzzer](fuzzing.md)) |
| Is the program well formed? What does a pass do to it? | `sea-opt` (`--sea-vc-lower` is what `sea-vc --lower` runs) |
| What does the solver see? | `sea-vc --smt2` |
| The query for Yices or Bitwuzla (or another z3)? | `sea-vc --smt2 --smt2-dialect=portable` (the default is z3's names; the header names what another solver cannot read) |
| How large is the query, without solving it? | `sea-vc --vcgen-only` |
| Which rewrites did the work? | `sea-vc --seam-stats` |
| How do I make a large failing case small? | `sea-reduce-test reduce` ([Minimizing a problem](minimizing.md)) |

Evaluating bit-vector arithmetic or tracing block arguments by hand gets
the corner cases wrong: division by zero, signed remainder, shifts by the
width or more, wrap-around. Run `sea-run`.

## Limits

`--timeout` bounds the solver only. Query generation (lowering, encoding,
SeaM rewriting) is not bounded by it, and large exports have needed tens
of GB. Set an external timeout and a memory limit as well:

```bash
timeout 900 sea-vc job.mlir --lower --seam --widen-memory=4 \
    --timeout=900 --mem-limit=16 --progress
```

- `--mem-limit` is in GB of address space (`RLIMIT_AS`), not resident
  memory. Leave headroom above the expected resident size.
- `--progress` (the same as `--log=vc.phase`) logs the start and end of each
  phase on stderr, or the log file, the end with its time and sizes, so a run that does not
  finish shows where it is. `'--log=*:1'` adds the passes of the lowering
  and the solver calls ([Logging](../reference/logging.md)).
- A limit that is hit gives `result: unknown` and exit status 3, with
  `solve-timeout: true` or `mem-limit: hit`; a solve stopped at its time or resource limit also gives warning `vc.solve-timeout` (the limit, the query's shape, what to try). After `mem-limit: hit`,
  `mem-limit-phase:` names the phase, and a hit while encoding adds
  `mem-limit-progress:` (the counters of the last progress tick, with the
  slowest operation and the one that made the most terms so far) and
  `mem-limit-op:` (the operation being encoded, with its source position).
  `mem-limit-fault: SIGSEGV` says the limit was met by a fault at the
  limit (an allocation that is not checked), not a crash; the rules are
  in [Output formats](../reference/output-formats.md).
- The end of each phase has the memory (`rss-mb`, `vm-mb`, `peak-rss-mb`);
  inside `encode`, `--progress` adds a `vc.phase progress` line every
  `--progress-interval` seconds (default 10, not tuned).

On a shared machine, run a few jobs in parallel at most.

## Machine-readable output

`--format=jsonl` (`sea-vc`, `sea-run`) prints every stdout line as one JSON
object with a `kind`, typed fields, and `text`, the text line it replaces.
Diagnostics are `diag` records on stdout too (`level`, `tag`, `message`,
`notes`); the text format prints them on stderr.

```bash
sea-vc p.mlir --format=jsonl | jq -r 'select(.kind=="result").value'
sea-vc p.mlir --format=jsonl | jq -c 'select(.kind=="diag" and .level=="error")'
sea-vc p.mlir --format=jsonl | jq -c 'select(.kind=="replay") | {status, at, path}'
sea-vc p.mlir --format=jsonl | jq -r 'select(.kind=="print") | [.path, .repr] | @tsv'
sea-vc p.mlir --seam-stats --format=jsonl \
  | jq 'select(.kind=="stat" and (.key|startswith("seam.rule."))) | {(.key): .value}'
```

The record kinds are listed in
[Output formats](../reference/output-formats.md#jsonl).

## Diagnostics

Diagnostics go to stderr (jsonl: diag records on stdout).
`Warning: <message> [kind]` names incomplete or approximate handling;
each kind is printed once and repeats are summarized at exit
(`--log=warn.<kind>:2` prints each; see
[Logging](../reference/logging.md)). `Error: <message> [kind]` stops the
tool. The kind is a short stable tag, such as `vc.seam-out-of-object`;
match on it, not on the message. Nothing unsupported is skipped
silently: an operation, layout or form that `sea-vc` cannot encode
exactly is an error with exit status 1.

## Exit status

Every exit status of sea-vc, which ones are bugs and what to do with
each: [Exit status codes](sea-vc/status.md) (`sea-vc --agent=status`
prints the table); sea-run's: [Exit status codes](sea-run/status.md)
(`sea-run --agent=status`); the other tools' codes are in
[Output formats](../reference/output-formats.md#exit-codes).
