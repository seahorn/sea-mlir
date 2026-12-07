# Command line

All tools take `--help`, `--version` and `--agent`. `--agent` prints a
plain-text guide to the tool's options, output lines and exit codes; for
sea-vc it is a map of the workflows, whose details are in the
[sea-vc reference](../agents/sea-vc/index.md) pages. Its `DOCS:` line names the directory that
the `docs/...` paths it cites are relative to (an install's
`share/doc/sea-mlir`; [Running the tools](../agents/running.md)). This page
lists the main options; sea-vc's are on the sea-vc reference pages.

| tool | what it does |
|---|---|
| [`sea-vc`](#sea-vc) | verifies a program: builds the query, solves it, replays a counterexample |
| [`sea-run`](#sea-run) | runs a program on given inputs; the reference semantics |
| [`sea-opt`](#sea-opt) | `mlir-opt` with the sea dialect and its passes |
| [`sea-reduce`](#sea-reduce-and-sea-reduce-test) | `mlir-reduce` with the sea dialect and reduction patterns |
| [`sea-reduce-test`](#sea-reduce-and-sea-reduce-test) | interestingness tests and the reduction loop |
| [`sea-seam-export`](#sea-seam-export) | SeaM terms and rule firings as JSON |

## sea-vc

```text
sea-vc <file.mlir> [options]
```

The input is a module with a `sea.program` in BMC form, or a program that
`--lower` brings into that form. `sea-vc --help` lists every option in one
line, grouped in categories; `sea-vc --agent` prints the workflows. Each
category has a page with the full description of its options, the lines
they print and the commands that use them:

| category | page | options |
|---|---|---|
| `solve` | [Solvers and limits](../agents/sea-vc/solve.md) | `--solver`, `--timeout`, `--mem-limit`, `--z3-*`, `--yices-*`, `--arena-*` |
| `smt2` | [The query as SMT-LIB](../agents/sea-vc/smt2.md) | `--smt2`, `--smt2-dialect`, `--terms`, `--vcgen-only` |
| `encode` | [Shape of the VC](../agents/sea-vc/encode.md) | `--simplify`, `--vc-defs`, `--vc-canonical-sums*`, `--vc-fold-top-eqs`, `--vc-join-cases`, ... |
| `lower` | [The lowering and the input form](../agents/sea-vc/lower.md) | `--lower`, `--lower-disable`, placement (`--place-*`, `--symbolic-size`), `--widen-memory`, `--range-fold`, `--expand-memmove`, ... |
| `unroll` | [Loops](../agents/sea-vc/unroll.md) | `--unroll`, `--unroll-at`, `--unroll-bounds`, `--unroll-check-cuts`, `--summarize-loops` |
| `memory` | [Memory and pointer encodings](../agents/sea-vc/memory.md) | `--mem`, `--ptr-mode`, `--ptr-companion`, `--ptr-meta-*` |
| `seam` | [SeaM](../agents/sea-vc/seam.md) | `--seam`, `--seam-*`, `--narrow-offsets`, `--eq-audit`, `--words-check` |
| `ackermann` | [The Ackermann lowering](../agents/sea-vc/ackermann.md) | `--ackermannize`, `--ack-*` |
| `checks` | [Discharge jobs and named assumptions](../agents/sea-vc/checks.md) | `--check-inb`, `--check-align`, `--check-ptr-index`, ... |
| `split` | [Case splitting](../agents/sea-vc/split.md) | `--split`, `--split-leaves`, `--split-auto`, `--split-candidates`, ... |
| `reach` | [Reachability of check sites](../agents/sea-vc/reach.md) | `--reach`, `--reach-*` |
| `replay` | [Counterexamples: replay, prints, locations](../agents/sea-vc/replay.md) | `--print*`, `--replay-original`, ... |
| `output` | [Output formats](../agents/sea-vc/output.md) | `--format`, `--brunch-stats`, `--log`, `--log-file` |
| `slow` | [Slow runs and blowups](../agents/sea-vc/slow.md) | `--dag-stats`, `--arith-stats`, `--ite-stats`, `--max-nodes`, `--max-rss`, `--mem-trace`, `--progress`, `--mlir-timing` |
| `config` | [Config files](../agents/sea-vc/config.md) | `--config` |

The exit status codes are on [Exit status codes](../agents/sea-vc/status.md);
the output lines and jsonl records on
[Output formats and exit codes](output-formats.md). Output files are
written whole ([Output formats](../agents/sea-vc/output.md#output-files)).

## sea-run

```text
sea-run <file.mlir> [options]
```

| option | effect |
|---|---|
| `--input=<site>=<value>,...` | the value of a nondet site; decimal, negative decimal, or `0x` hex |
| `--input=<site>@<addr>=<value>` | the value of a memory cell of the memory at that site |
| `--input=<callee>=<value>`, `--input=<name>@<addr>=<value>` | the same, the site given by a callee (a memory: a `sea.mem.nondet` name) that names exactly one site; an unknown or ambiguous name is an error listing the names or sites; a key of decimal digits is always a site number |
| `--missing=error|zero|random` | what a site without `--input` gets (default `error`) |
| `--seed=<n>` | seed for `--missing=random` and `--fuzz` |
| `--trace` | print every computed value |
| `--max-steps=<n>` | step limit |
| `--program=<name>` | the program to run, if the module has several |
| `--format=text|jsonl` | output format |
| `--print`, `--print-refs`, `--print-limit`, `--print-locs` | as for `sea-vc` |
| `--input-file=<file>` | inputs from a corpus file ([Fuzzing](fuzzing.md)); a site given twice in it or again in `--input` is an error; a `nondet:` line whose `callee=` is not its site's callee is warned (`interp.input-callee-mismatch`) |
| `--input-match=site\|callee` | how `--input-file`'s `nondet:` lines name their site: by `site=` (default), or by `callee=`, which must name one value site (a saved run of another program; `memread:` lines are an error then) |
| `--fuzz=<n>`, `--fuzz-time=<s>` | fuzz: run trials on generated inputs ([Fuzzing](fuzzing.md)) |
| `--fuzz-ranges=false`, `--fuzz-range-share=<p>` | with `--fuzz`: no range draws, or the probability `p` that a trial uses them (default on, `p` = 0.5: in a range trial a value site that an assume bounds gets values from its range, biased to the ends; the other trials use the generator without ranges) ([Ranges](fuzzing.md#ranges)) |
| `--fuzz-dict=false`, `--fuzz-dict-share=<p>` | with `--fuzz`: no dictionary values, or the probability `p` that a fresh value and that a mutation is one (default: 1/2 of fresh values, 1/5 of mutations) ([Trials](fuzzing.md#trials)) |
| `--fuzz-progress=<s>`, `--fuzz-coverage-out=<file>` | with `--fuzz`: a `fuzz.progress` line (cost and coverage so far) every `s` seconds; the covered block, edge, assume ids and path hashes written to `file` at the end ([Progress](fuzzing.md#progress)) |
| `--fuzz-cmp`, `--fuzz-gates`, `--fuzz-reachable=<file>` | with `--fuzz`: model coverage, measures only (`--fuzz-cmp` is on by default, `--fuzz-cmp=false` turns it off): comparison buckets and branch distances; one `fuzz.gate` line per assume; block coverage of the reachable blocks of a `sea-vc --reach=blocks` output on the same file ([Model coverage](fuzzing.md#model-coverage)) |
| `--fuzz-keep=<reason>,...`, `--fuzz-corpus-max=<n>` | with `--fuzz`: why a trial joins the corpus, `blocks` (default), `cmp`, `frontier`, `all`; at most `n` entries, kept trials past it dropped and counted ([Corpus feedback](fuzzing.md#corpus-feedback)) |
| `--fuzz-sync=<dir>,...`, `--fuzz-sync-period=<s>` | with `--fuzz`: every `s` seconds (default 5) run the new-coverage files of other processes' `--fuzz-out` directories as trials; not reproducible ([Corpus sync](fuzzing.md#corpus-sync)) |
| `--fuzz-strategy=corpus\|mcmc`, `--fuzz-mcmc-beta=<b>`, `--fuzz-mcmc-restart=<n>`, `--fuzz-mcmc-share=<p>` | with `--fuzz`: how a trial gets its input: a mutated corpus entry (default) or a Metropolis-style chain led by a cost (approach level and branch distance); the chain's acceptance (default `b` = 1, not tuned), its restart after `n` moves without a new best (default 1000), the share `p` of trials that are chain moves (default 1) ([MCMC strategy](fuzzing.md#mcmc-strategy)) |
| `--fuzz-sites` | list the input sites, the assumes with their conditions and the ranges, and exit ([For agents](fuzzing.md#for-agents)) |
| `--fuzz-serve` | run on inputs sent as JSON lines on stdin, one response per line ([Driving the fuzzer from Python](fuzzing.md#driving-the-fuzzer-from-python)) |
| `--memhavoc-null=noop\|error` | `sea.memhavoc` of the null pointer: a no-op (default; an open semantics decision, counted as `assume.memhavoc-null-noop: uses=<n>` and warned) or a memory-safety error |
| `--addr0-is-null=false` | turn off the named assumption that address 0 is the null pointer (default on): zero bytes loaded as a pointer, a null pointer's bytes loaded as an integer, and `ptr.to_int` of null then stop the run; on, each such step counts (`assume.addr0-is-null: uses=<n>`) ([Memory-Step2](../design/Memory-Step2.md)) |
| `--reach-targets[=checks|blocks]` | report which reach targets (those of `sea-vc --reach`, with its ids) the run, or the `--fuzz` trials, reached: one `reach:` line per target ([Reach coverage](fuzzing.md#reach-coverage)) |
| `--reach-witness=<dir>` | with `--fuzz --reach-targets`: the inputs of the first trial that reached each target, as `<dir>/reach-<k>.txt` |
| `--defer-memory-errors` | go on past a memory-safety violation; a finding only if the run then reaches the end or a failing assertion (not if an assume blocks it, nor at the step limit or an interpreter limit) ([Deferred memory errors](fuzzing.md#deferred-memory-errors)) |

Abstract programs, with pointers into unplaced objects, run directly:
pointers are an object and an offset, and a null, freed or out-of-bounds
access stops the run with an error, unless `--defer-memory-errors`.

```console
$ sea-run double-bad.mlir --input=0=10
program: @main
nondet: site=0 callee=nondet_u32 width=32 value=10 origin=input
status: assert-failed
at: loc("double-bad.mlir":9:3)
assert-at: double-bad.mlir:8:9
assert-op: double-bad.mlir:9:3
steps: 8
```

An `assert-failed` run in a loop also prints `assert-ctx: [<i>,<j>]`, the
iteration context of the failing assert, outermost loop first.

The status is `halted`, `assert-failed`, `assume-blocked` (the run is
infeasible), `step-limit`, or `error`.

## sea-opt

```text
sea-opt <file.mlir> [passes] [options]
```

`sea-opt` parses, verifies and prints a program, and runs passes on it.
The verifier checks what reading misses: types of block arguments, unique
nondet sites, cast widths, terminators.

| command | effect |
|---|---|
| `sea-opt p.mlir` | parse, verify, print |
| `sea-opt p.mlir --sea-vc-lower` | the lowering that `sea-vc --lower` runs |
| `sea-opt p.mlir --sea-vc-lower='reach=true'` | the lowering that `sea-vc --lower --reach` runs (no `sea-assume-fold`, no `sea-prune-edges`; `reach-fold-facts=true`: with both, as `--reach-fold-facts`); `prune-edges=false`: the safety lowering without it |
| `sea-opt p.mlir --sccp` | fold constants |
| `sea-opt p.mlir --sea-place-static` | place abstract objects at addresses (`--sea-place-static="place-out=<file>"` writes the placement, `place-in=<file>` takes it from a file) |
| `sea-opt p.mlir --sea-reach-target="id=<id>"` | R_T of a reach target (an id of `sea-vc --reach`; `kind=blocks` for a block target): every assert dropped, an `assert(false)` at the top of the target, every other `sea.halt` a `sea.unreachable` |
| `sea-opt p.mlir --mlir-print-debuginfo` | keep locations, and with them print names, between tools |
| `sea-opt --help` | every pass and option |

Each pass states its contract and checks its postcondition. A
`<pass>.postcondition` error is a bug in the pass.

## sea-reduce and sea-reduce-test

`sea-reduce` is upstream `mlir-reduce` with the sea dialect, its passes,
and reduction patterns for sea programs. `sea-reduce-test` writes the
interestingness test for a symptom and runs the reduction loop:

```text
sea-reduce-test reduce --mode <mode> <mode options> <in.mlir> -o <out.mlir> [--log <file>]
```

Modes, outcomes and patterns: [The reducer](reducer.md).

## sea-seam-export

```text
sea-seam-export <file.mlir> [--lane=<lane>] [--firings] [--address-bits=<N>]
```

Prints the SeaM terms of one straight-line, placed `sea.program` as one
JSON document, for the Lean conformance checks. Lanes and format:
[SeaM export](seam-export.md).
