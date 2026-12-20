# sea-run: Corpus, strategy, model coverage

The details behind the `sea-run --help` category `steer` and the workflow topic `sea-run --agent=steer`, which points here. The loop of steering a campaign, its symptom table and examples are [Steering the fuzzer](../fuzzing.md); the reference is [Fuzzing](../../reference/fuzzing.md). This page maps the area to their sections, lists the commands, and holds every option of the category with its full description (`--help` shows one line each). [sea-run reference](index.md) lists the pages.

## Reference

| topic | where |
|---|---|
| the assume frontier, closed gates, comparison buckets, branch distances | [Model coverage](../../reference/fuzzing.md#model-coverage) |
| coverage of the blocks `sea-vc --reach=blocks` calls reachable | [Model coverage](../../reference/fuzzing.md#model-coverage) ("Reachable blocks") |
| why a trial joins the corpus; the corpus bound | [Corpus feedback](../../reference/fuzzing.md#corpus-feedback) |
| the MCMC chain: cost, acceptance, restarts, reading `fuzz.mcmc` | [MCMC strategy](../../reference/fuzzing.md#mcmc-strategy) |
| inputs shared between processes | [Corpus sync](../../reference/fuzzing.md#corpus-sync), [Several processes](../../reference/fuzzing.md#several-processes) |
| symptom -> change; when to stop; switching to the solver | [Steering the fuzzer](../fuzzing.md#symptoms-and-actions) |

None of the defaults of this category is tuned (the shares, the keep rule, the MCMC `beta`, restart bound and level weight 65, the sync period): report the values a result came from.

## Commands

```text
  sea-run p.mlir --fuzz=200000 --seed=1 --fuzz-gates            # one fuzz.gate line per assume
  sea-run p.mlir --fuzz=200000 --seed=1 --fuzz-strategy=mcmc    # a chain led by the branch distance
  sea-run p.mlir --fuzz=200000 --seed=1 --fuzz-keep=blocks,cmp  # keep trials that came closer
  sea-vc p.mlir --reach=blocks > reach.txt
  sea-run p.mlir --fuzz=100000 --fuzz-reachable=reach.txt       # coverage of the reachable blocks
  sea-fuzz-par -n 4 --out par --sync -- p.mlir --fuzz-time=600
```

## Output lines

`fuzz.frontier`, `fuzz.gate-closed`, `fuzz.gate`, `fuzz.cmp`, `fuzz.corpus`, `fuzz.sync`, `fuzz.mcmc`, `fuzz.reachable`, `fuzz.uncovered`: [Output](../../reference/fuzzing.md#output); how to read them: [Reading the output](../fuzzing.md#reading-the-output).

## Options

The full descriptions; `sea-run --help` shows one line each. All need `--fuzz` or `--fuzz-time`.

- `--fuzz-cmp`: Fuzz: comparison coverage: the operand distance buckets of each sea.icmp / sea.addr.cmp the trials evaluate, and the branch distance of the assumes that block trials (a measure; default on, --fuzz-cmp=false turns it off)
- `--fuzz-gates`: Fuzz: one fuzz.gate line per sea.assume / sea.unreachable: trials that passed it, that it blocked, the best branch distance (with --fuzz-cmp)
- `--fuzz-reachable=<file>`: Fuzz: the output of `sea-vc --reach=blocks` on this program; report block coverage of the reachable blocks and name the uncovered ones. The file's kinds must include blocks (`--reach=checks,blocks` too: the check lines are skipped) and not failures or covers (their splits add blocks the program does not have). Every block id must be a block of the program body (blocks inside a `sea.loop` are no targets: refused); a covered block the file calls unreachable is `fuzz.reach-inconsistent` (exit 1); not with `--defer-memory-errors`
- `--fuzz-keep=<reason,...>`: Fuzz: why a trial joins the corpus, a list of blocks (a new block, edge or passed assume), cmp (a new comparison bucket; needs --fuzz-cmp), frontier (more assumes passed than any kept trial), all (default blocks)
- `--fuzz-corpus-max=<N>`: Fuzz: at most this many corpus entries; a trial kept when the corpus is full is not added, and counted (default 0: no bound)
- `--fuzz-strategy=<value>`: Fuzz: how a trial after the seeds gets its input; `mcmc` needs the branch distances (not with `--fuzz-cmp=false`)
    - `=corpus`: a corpus entry with 1, 2, 4 or 8 values mutated (default)
    - `=mcmc`: a Metropolis-style chain: one value of the current input mutated, accepted by the cost (approach level and branch distance)
- `--fuzz-mcmc-beta=<B>`: Fuzz, mcmc: a move that raises the cost by d is accepted with probability exp(-B \* d) (default 1, not tuned); not negative; needs `--fuzz-strategy=mcmc`, as do the two below
- `--fuzz-mcmc-restart=<N>`: Fuzz, mcmc: restart the chain from a corpus entry after N moves without a new best cost (default 1000, not tuned; 0: never)
- `--fuzz-mcmc-share=<P>`: Fuzz, mcmc: the probability that a trial is a chain move; the others are corpus-strategy trials (default 1); in [0, 1]
- `--fuzz-sync=<dir,...>`: Fuzz: run the new-coverage files (cov-\*.txt) of these directories (other processes' --fuzz-out) as trials, every --fuzz-sync-period seconds; not reproducible
- `--fuzz-sync-period=<S>` (hidden): Fuzz: seconds between two reads of the --fuzz-sync directories (default 5, not tuned)
