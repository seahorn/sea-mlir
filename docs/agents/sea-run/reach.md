# sea-run: Reach targets

The details behind the `sea-run --help` category `reach` and the workflow topic `sea-run --agent=reach`, which points here. The reference is [Reach coverage](../../reference/fuzzing.md#reach-coverage) (the lines, witnesses, what reached means) with the targets and ids of [Reach](../../reference/output-formats.md#reach); sea-vc's side is [sea-vc: reachability](../sea-vc/reach.md). [sea-run reference](index.md) lists the pages.

## Reference

A target is reached when a run is about to execute its op (a block: its first op), every earlier assume having held; the rest of the run does not matter. `not-reached` is no claim: `sea-vc --reach` decides it. Run on the lowered program (`sea-opt --sea-vc-lower='reach=true'` with sea-vc's options) to get the targets of `sea-vc --lower --reach`. `--reach-targets` reports exact runs: not with `--fuzz-serve`, `--fuzz-sites` or `--defer-memory-errors`. With `--fuzz`, use `--keep-going`: the fuzzer stops at the first failing assertion otherwise.

## Commands

```text
  sea-run p.mlir --input=0=5 --reach-targets       # one run
  sea-run p.mlir --fuzz=10000 --keep-going --corpus=w --reach-targets \
      --reach-witness=w2                    # reach coverage, witnesses in w2
  sea-vc p.mlir --reach --reach-corpus=w2   # the solver queries the rest
```

## Output lines

`reach:`, `reach.summary:`, and the deciding runs' `assume.*` lines: [Reach coverage](../../reference/fuzzing.md#reach-coverage). jsonl: `reach` records, `reach.summary` a `stat` record ([Output formats](../../reference/output-formats.md#jsonl)).

## Options

The full descriptions; `sea-run --help` shows one line each.

- `--reach-targets[=<value>]`: Report which reach targets (sea-vc --reach's targets and ids) the run, or the --fuzz trials, reached: the top of the op, every earlier assume holding
    - `=off`: none (default)
    - `=checks`: every sea.assume, sea.assert and sea.unreachable (--reach-targets alone)
    - `=blocks`: every block
- `--reach-witness=<dir>`: With --fuzz --reach-targets: write the inputs of the trial that first reached each target to \<dir\>/reach-\<k\>.txt (not for a target a --corpus file reached: that file is its witness)
