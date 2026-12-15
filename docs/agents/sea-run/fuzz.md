# sea-run: Fuzzing campaigns

The details behind the `sea-run --help` category `fuzz` and the workflow topic `sea-run --agent=fuzz`, which points here. The fuzzer's reference is [Fuzzing](../../reference/fuzzing.md) and the loop of a campaign is [Steering the fuzzer](../fuzzing.md); this page maps the area to their sections, lists the commands, and holds every option of the category with its full description (`--help` shows one line each). [sea-run reference](index.md) lists the pages.

## Reference

| topic | where |
|---|---|
| a campaign: trials, seeds, the corpus, `--fuzz-out` files | [Running it](../../reference/fuzzing.md#running-it), [Trials](../../reference/fuzzing.md#trials) |
| the dictionary and the range draws (`--fuzz-dict*`, `--fuzz-range*`) | [Trials](../../reference/fuzzing.md#trials), [Ranges](../../reference/fuzzing.md#ranges) |
| blocks, edges, assumes, paths; the cost in steps | [Coverage](../../reference/fuzzing.md#coverage), [Progress](../../reference/fuzzing.md#progress) |
| failures, memory-safety checks, limits | [Failures, memory-safety checks and limits](../../reference/fuzzing.md#failures-memory-safety-checks-and-limits), [Deferred memory errors](../../reference/fuzzing.md#deferred-memory-errors) |
| SeaHorn's export form (`assume` of a check's failure, `assert false`) | [SeaHorn's export form](../../reference/fuzzing.md#seahorns-export-form) |
| `--fuzz-sites`: sites, assumes with `cond=`, ranges | [For agents](../../reference/fuzzing.md#for-agents) |
| corpus files, reproducibility, logs | [Corpus files](../../reference/fuzzing.md#corpus-files), [Reproducibility](../../reference/fuzzing.md#reproducibility), [Logs](../../reference/fuzzing.md#logs) |
| programs that need addresses or seaimp lowering | [Programs that do not run](../../reference/fuzzing.md#programs-that-do-not-run) |
| steering a campaign that stalls | [Corpus, strategy, model coverage](steer.md) |
| several processes | [Several processes](../../reference/fuzzing.md#several-processes) (`sea-fuzz-par --agent`) |

<a id="with-sea-vc"></a>WITH SEA-VC. A trial is a run of the interpreter, the semantics sea-vc encodes, so a fuzz failure is a concrete run that replays (`--input-file=<its file>`), with no solver involved; a campaign without failures says nothing about the inputs it did not try. The two tools meet at these points:

- sea-vc `sat` is replayed by sea-vc in the interpreter; `sea-run --input-file` runs its `nondet:` / `memread:` lines again ([Inputs and the run](run.md#replay-sources), with its limits).
- A fuzz failure on a program that sea-vc answered `unsat` contradicts the answer unless the answer rests on something the run goes past: any `assume.*` or `seam.*` premise line sea-vc printed (`--unroll`: `assume.unroll-bound`, the interpreter runs loops without a bound; the canonical list: [Contributor rules](../rules.md)), and the trusted front-end promises (align, inbounds, nusw, nuw: no assume line; this run warns `interp.ptr-index-promise` / `interp.align-promise` where one breaks). Otherwise one of the tools has a bug: reduce it ([Minimizing a problem](../minimizing.md)).
- `sea-vc --reach=blocks` decides which blocks are reachable; `--fuzz-reachable` reads its output ([Corpus, strategy, model coverage](steer.md)). `sea-vc --reach --reach-corpus=<dir>` runs a fuzz corpus first and queries only the targets it did not reach; `sea-vc --reach-fuzz=<n>` runs fuzz trials itself ([sea-vc: reachability](../sea-vc/reach.md)).
- A closed gate that no trial passes is a question for sea-vc ([Switching to the solver](../fuzzing.md#switching-to-the-solver)).
- `utils/fuzz-vc.py`, `utils/fuzz-seam.py` and `utils/fuzz-place.py` are different: they generate programs and fuzz sea-mlir itself (VC against interpreter, SeaM against the plain VC, placement), so their findings are tool bugs ([Contributor gates](../gates.md)). They run in a source checkout and are not installed.

## Commands

```text
  sea-run p.mlir --fuzz-sites               # list the input sites and exit
  sea-run p.mlir --fuzz=10000 --seed=1 --fuzz-out=out   # fuzz
  sea-run p.mlir --fuzz=200000 --fuzz-time=60 --seed=1 --fuzz-progress=5 \
      --fuzz-out=out1                       # a bounded campaign with progress
  sea-run p.mlir --fuzz=200000 --corpus=out1 --fuzz-out=out2
                                            # start from the earlier corpus
  sea-run p.mlir --input-file=out/failure-<trial>.txt   # replay a failure
```

## Output lines

The first failure as a plain run ([Output and prints](output.md#output)), then the `fuzz.*` lines: [Output](../../reference/fuzzing.md#output). Reading them: [Reading the output](../fuzzing.md#reading-the-output). In jsonl each is a `stat` record.

## Options

The full descriptions; `sea-run --help` shows one line each. `--corpus`, `--fuzz-out`, `--fuzz-coverage-out`, `--fuzz-progress`, `--fuzz-dict`, `--fuzz-dict-share`, `--fuzz-ranges`, `--fuzz-range-share` and `--keep-going` need `--fuzz` or `--fuzz-time`.

- `--fuzz=<N>`: Fuzz: run this many trials on generated inputs (docs/reference/fuzzing.md); default 0: no fuzzing unless `--fuzz-time`
- `--fuzz-time=<S>`: Fuzz for at most this many seconds (with `--fuzz`: whichever ends first; alone: a campaign of that length); default 0; not negative
- `--corpus=<dir|file>`: Seed entries for --fuzz: corpus files or directories of them (a directory: its files in name order), run first, in order; comma-separated
- `--fuzz-out=<dir>`: Write failing and new-coverage inputs of --fuzz here: a new or empty directory; `failure-<trial>.txt`, `memory-check-<trial>.txt`, `limit-<trial>.txt` (the first trial of each failing or erring op) and `cov-<trial>.txt` (new coverage; other keep reasons: `cov-cmp-`, `cov-frontier-<trial>.txt`), each a corpus file written whole (temp + rename)
- `--keep-going`: Fuzz past the first failure, counting failures
- `--fuzz-progress=<S>`: Fuzz: print a fuzz.progress line (cost and coverage so far) every S seconds (default 0: none); not negative
- `--fuzz-coverage-out=<file>`: Fuzz: write the covered block, edge, assume ids and path hashes to this file at the end, then the model coverage lines (`frontier:`, `gate:`, `cmp:`) ([Progress](../../reference/fuzzing.md#progress))
- `--fuzz-sites`: List the input sites (nondet values, memory sources), the assumes with their conditions and the ranges, and exit; not with `--fuzz`, `--fuzz-time`, `--input`, `--input-file`, `--trace`, `--seed`, `--max-steps` or `--defer-memory-errors`
- `--fuzz-dict`: Fuzz with the dictionary of the program's constants (default on)
- `--fuzz-dict-share=<P>`: Fuzz: the probability that a fresh value and that a mutation is a dictionary value (default: unset, the original mix: 1/2 of fresh values, 1/5 of mutations); in [0, 1]; not with `--fuzz-dict=false` (give `--fuzz-dict-share=0` for no dictionary values)
- `--fuzz-ranges`: Fuzz: draw the values of a site that an assume bounds from its range, biased to the ends (default on; false: the generator without ranges)
- `--fuzz-range-share=<P>`: Fuzz: the probability that a trial uses range draws; the others use the generator without ranges (default 0.5; 1: every trial); in [0, 1]; not with `--fuzz-ranges=false` (give `--fuzz-range-share=0` for no range trials)
