# Command line

All tools take `--help`, `--version` and `--agent`. `--agent` prints a
plain-text guide to the tool's options, output lines and exit codes; for
sea-vc and sea-run it is a map of the workflows, whose details are in the
[sea-vc reference](../agents/sea-vc/index.md) and
[sea-run reference](../agents/sea-run/index.md) pages. Its `DOCS:` line names the directory that
the `docs/...` paths it cites are relative to (an install's
`share/doc/sea-mlir`; [Running the tools](../agents/running.md)). This page
lists the main options; sea-vc's and sea-run's are on the
[sea-vc reference](../agents/sea-vc/index.md) and
[sea-run reference](../agents/sea-run/index.md) pages.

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
`--lower` brings into that form. `sea-vc --help` lists the main options in
one line each, grouped in categories, and names the help pages;
`sea-vc --help-page=<category>` prints the category's other options (each
option is on one of the two; `--help-hidden` lists all); `sea-vc --agent`
prints the workflows. Each category has a page with the full description of its
options, the lines they print and the commands that use them:

| category | page | options |
|---|---|---|
| `solve` | [Solvers and limits](../agents/sea-vc/solve.md) | `--program`, `--link`, `--solver`, `--timeout`, `--mem-limit`, `--z3-*`, `--yices-*`, `--arena-*` |
| `smt2` | [The query as SMT-LIB](../agents/sea-vc/smt2.md) | `--smt2`, `--smt2-dialect`, `--terms`, `--vcgen-only` |
| `encode` | [Shape of the VC](../agents/sea-vc/encode.md) | `--simplify`, `--vc-defs`, `--vc-canonical-sums*`, `--vc-fold-top-eqs`, `--vc-join-cases`, ... |
| `lower` | [The lowering and the input form](../agents/sea-vc/lower.md) | `--lower`, `--lower-disable`, placement (`--place-*`, `--symbolic-size`), `--widen-memory`, `--range-fold`, `--expand-memmove`, ... |
| `unroll` | [Loops](../agents/sea-vc/unroll.md) | `--unroll`, `--unroll-at`, `--unroll-bounds`, `--unroll-check-cuts`, `--summarize-loops` |
| `memory` | [Memory and pointer encodings](../agents/sea-vc/memory.md) | `--mem`, `--ptr-mode`, `--ptr-companion`, `--ptr-meta-*` |
| `seam` | [SeaM](../agents/sea-vc/seam.md) | `--seam`, `--seam-*`, `--narrow-offsets`, `--eq-audit`, `--words-check` |
| `ackermann` | [The Ackermann lowering](../agents/sea-vc/ackermann.md) | `--ackermannize`, `--ack-*` |
| `checks` | [Discharge jobs and named assumptions](../agents/sea-vc/checks.md) | `--check-inb`, `--check-align`, `--check-ptr-index`, `--recover-asserts`, `--split-asserts`, ... |
| `split` | [Case splitting](../agents/sea-vc/split.md) | `--split`, `--split-leaves`, `--split-auto`, `--split-candidates`, ... |
| `reach` | [Reachability of check sites](../agents/sea-vc/reach.md) | `--reach`, `--reach-*` |
| `replay` | [Counterexamples: replay, prints, locations](../agents/sea-vc/replay.md) | `--print*`, `--replay-original`, ... |
| `output` | [Output formats](../agents/sea-vc/output.md) | `--format`, `--brunch-stats`, `--log`, `--log-file` |
| `slow` | [Slow runs and blowups](../agents/sea-vc/slow.md) | `--dag-stats`, `--arith-stats`, `--ite-stats`, `--max-nodes`, `--max-rss`, `--mem-trace`, `--progress`, `--mlir-timing` |
| `config` | [Config files](../agents/sea-vc/config.md) | `--config`, `--show-config`, `--config-out` |
| `uf` | [Uninterpreted functions, axioms, FP math ops](../agents/sea-vc/uf.md) | `--fp-math`, `--uf-*`, `--link-override-uf` |

The exit status codes are on [Exit status codes](../agents/sea-vc/status.md);
the output lines and jsonl records on
[Output formats and exit codes](output-formats.md). Output files are
written whole ([Output formats](../agents/sea-vc/output.md#output-files)).

## sea-run

```text
sea-run <file.mlir> [options]
```

`sea-run --help` lists every option in one line, grouped in categories;
`sea-run --agent` prints the workflows (run, fuzz, steer, replay, memory,
reach, output, serve, status). Each category has a page with the full
description of its options, the lines they print and the commands that use
them:

| category | page | options |
|---|---|---|
| `run` | [Inputs and the run](../agents/sea-run/run.md) | `--input`, `--input-file`, `--input-match`, `--missing`, `--seed`, `--max-steps`, `--program`, `--link`, `--trace` |
| `memory` | [Abstract programs and memory safety](../agents/sea-run/memory.md) | `--defer-memory-errors`, `--addr0-is-null`, `--memhavoc-null` |
| `output` | [Output, prints, logs](../agents/sea-run/output.md) | `--format`, `--print*`, `--log`, `--log-file` |
| `fuzz` | [Fuzzing campaigns](../agents/sea-run/fuzz.md) | `--fuzz`, `--fuzz-time`, `--corpus`, `--fuzz-out`, `--keep-going`, `--fuzz-sites`, `--fuzz-dict*`, `--fuzz-range*`, ... |
| `steer` | [Corpus, strategy, model coverage](../agents/sea-run/steer.md) | `--fuzz-keep`, `--fuzz-strategy`, `--fuzz-mcmc-*`, `--fuzz-cmp`, `--fuzz-gates`, `--fuzz-reachable`, `--fuzz-sync`, ... |
| `reach` | [Reach targets](../agents/sea-run/reach.md) | `--reach-targets`, `--reach-witness` |
| `serve` | [Runs driven over stdin](../agents/sea-run/serve.md) | `--fuzz-serve` |

The exit status codes are on [Exit status codes](../agents/sea-run/status.md).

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
| `sea-opt p.mlir --sea-split-covers`, `--sea-erase-covers` | each `sea.cover` a branch to its reach-site marker (the targets of `sea-vc --reach`, kind covers), or erased (what sea-vc does without that kind) |
| `sea-opt p.mlir --sea-vc-lower='reach=true'` | the lowering that `sea-vc --lower --reach` runs (no `sea-assume-fold`, no `sea-prune-edges`; `reach-fold-facts=true`: with both, as `--reach-fold-facts`); `prune-edges=false`: the safety lowering without it |
| `sea-opt p.mlir --sccp` | fold constants |
| `sea-opt p.mlir --sea-place-static` | place abstract objects at addresses (`--sea-place-static="place-out=<file>"` writes the placement, `place-in=<file>` takes it from a file) |
| `sea-opt p.mlir --sea-reach-target="id=<id>"` | R_T of a reach target (an id of `sea-vc --reach`; `kind=` the run's kinds, e.g. `blocks` for a block target, `covers` for a `sea.cover`, whose R_T fails where the cover is reached with its condition 1): every assert dropped, an `assert(false)` at the top of the target, every other `sea.halt` a `sea.unreachable` |
| `sea-opt p.mlir --sea-split-lemmas='which=list manifest=<file>'`, `--mlir-print-debuginfo --sea-split-lemmas=which=main\|lemma.<L>` | a module with lemmas as separate programs: `main` (each application of a theorem `assert requires; assume ensures`, no obligation; the axioms and their applications kept for its run to instantiate) and one `lemma.<L>` per lemma (its obligation); `which=list` writes the JSON manifest of the parts (role, lemma, engine, `z3_params`, `rests_on`). A part printed as text needs `--mlir-print-debuginfo` (or `--emit-bytecode`): its assert names are locations ([LemmaJobs.md](../design/LemmaJobs.md#4-the-pass-sea-split-lemmas); a walk-through in [Lemmas](../guide/lemmas.md#lemmas-as-separate-jobs-sea-split-lemmas)) |
| `sea-opt p.mlir --sea-instantiate-axioms[='max-instances=<n> max-size=<n>']` | a `sea.apply @A(args)` of every axiom marked `trigger` after each application of its function in a program, one round; `uf.instances: lemma=<A> n=<n>` on stderr; inline macros first (`--sea-inline-calls`). sea-vc runs it by default (`--uf-instantiate=unary`) ([UninterpretedFunctions.md](../design/UninterpretedFunctions.md#as-implemented-triggers)) |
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
