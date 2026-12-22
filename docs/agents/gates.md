# Sea-MLIR contributor gates

These gates protect changes to **Sea-MLIR itself**: its semantics,
encodings, performance, release artifacts and repository contents. Run
them from a Sea-MLIR source tree. Each answers a different question, so
passing one does not replace the others.

For a gate that protects application code, follow the
[application verification workflow](index.md). That workflow includes the
property, harness and regeneration from changed source; the contributor
checks below test the verifier and its distribution.

| gate | question | command |
|---|---|---|
| lint | is the change formatted, spelled, licensed and free of private paths? | `just lint` |
| lit | do the regression tests and the oracles pass? | `ninja -C <build> check-sea` |
| release check | does an installed build work? | `just release-check` |
| fuzz | do the query, SeaM and placement agree with the interpreter on random programs? | `utils/fuzz-vc.py`, `utils/fuzz-seam.py`, `utils/fuzz-place.py` |
| lemma split | is the split by lemma exact on every lemma module of the tests? | `just lemma-split-gate` |
| floating point | do sea-run and the VC's encoding agree with z3 on every 16-bit input of the unary FP ops, and are the compare and class encodings proved? | `just fp-exhaustive` |
| benchmarks | do the applications keep their expected verdicts and counter bounds? | `just bench-smoke`, `just bench-canary`, `just bench-gate quick` |
| query diff | does a change that must not change queries keep them? | `utils/query-diff.py` |
| pass validation | does a lowering change keep which check sites can be reached? | `utils/cover-diff.py` |
| output diff | does a refactoring keep what the tools print, stat keys included? | `utils/output-diff.py` |
| arena obligations | does every arena rule program discharge its obligation (z3, fixed widths), and is the status table current? | `sea-arena-test rules-json R dag && utils/arena-obligations.py R --z3 <z3>` |

## Lint

`.pre-commit-config.yaml` defines the checks every change passes; `just
lint` runs them on every file with `prek` or `pre-commit` (`pip install
pre-commit`), and `pre-commit install` runs them on the staged files of
each commit.

- C and C++: clang-format 18.1.8, LLVM style with MLIR's settings
  (`.clang-format`), for the whole tree, the code ported from SeaHorn
  included. The major stays at 18, the toolchain of the build; a newer
  major reformats the tree and is its own `style:` commit.
- Python: `ruff check` and `ruff format` (`ruff.toml`: Python 3.11,
  88 columns).
- Shell scripts: shellcheck. Workflows: actionlint.
- Spelling: typos. A correct word it flags goes into `_typos.toml` with
  the reason.
- Licensing: the SPDX headers (`just spdx`) and `reuse lint`.
- Privacy: `utils/privacy-check.py`, the generic patterns plus the project
  terms that must not be published. The terms live outside the repository,
  in an untracked `.privacy-terms` file (one regex per line). The check
  takes the first of `--terms FILE`, `$SEA_PRIVACY_TERMS`,
  `.privacy-terms` in the repository root, or `.privacy-terms` in the main
  checkout's root (found with `git rev-parse --git-common-dir`, so a fresh
  linked worktree needs no copy). If none exists the check fails with exit
  code 2 and names the file: copy it from the main checkout or from the
  maintainers' private terms list. Under GitHub Actions (`GITHUB_ACTIONS`
  set) a missing list is a warning only, because forks have no secret.
  `--no-terms` runs the generic patterns alone on purpose (the lit test
  does).
- Whitespace, final newlines, YAML / TOML syntax and merge markers.
  The vendored KaTeX files and the license texts are excluded; the
  generated dialect reference skips the whitespace fixes.

Hooks are pinned by commit. `pre-commit autoupdate --freeze` moves them
to their newest tags; keep clang-format on major 18 and review the
diff.

Commit messages follow [Conventional Commits](https://www.conventionalcommits.org/):
`type(scope): subject`, header at most 72 characters, types `build`,
`chore`, `ci`, `docs`, `feat`, `fix`, `perf`, `refactor`, `revert`,
`style`, `test` (`.commitlintrc.yml`).

## lit

Every test must pass. The oracles among them are protected: they are not
weakened to make a change pass ([Sea-MLIR contributor rules](rules.md#tests-and-oracles)).
lit also runs small fuzz campaigns.

### Sanitizers

A build with AddressSanitizer and UndefinedBehaviorSanitizer finds
memory errors (use after free, out-of-bounds access) and undefined
behaviour that the normal tests miss, or only hit sometimes. It is a
separate build dir with one more CMake argument:

```bash
cmake -S . -B build-asan -DCMAKE_BUILD_TYPE=Debug '-DLLVM_USE_SANITIZER=Address;Undefined' <the usual arguments>
ninja -C build-asan check-sea
```

- Only sea-mlir's code is instrumented. LLVM, MLIR and the solvers
  are the usual uninstrumented installs, so errors inside them are
  not seen.
- Debug compiles at `-O1` (`LLVM_OPTIMIZE_SANITIZED_BUILDS`). UBSan
  stops at the first report (`LLVM_UBSAN_FLAGS`: `-fno-sanitize-recover=all`,
  no `vptr` / `function` checks, as in LLVM).
- lit appends `allow_user_poisoning=0` to `ASAN_OPTIONS`.
  `BumpPtrAllocator` is inline code: sea-mlir's instrumented copy
  poisons a new slab, and MLIR's uninstrumented copy hands out memory
  from it without unpoisoning it. Every run would otherwise stop on a
  false use-after-poison. Heap, stack and global errors are still
  reported; an overflow inside memory handed out by a `BumpPtrAllocator`
  is not (MLIR's storage uniquers, and sea-mlir's own: `configAlloc` in
  `tools/sea-vc/sea-vc.cpp`, the `ReductionNode` allocator in
  `lib/Reduce/SeaReductionTree.cpp`).
- LeakSanitizer is on (the ASan default) and `check-sea` reports no leaks.
  Paths that leave through `_exit` (`sea-vc`'s limit handlers) are not
  checked. The report files (`log_path`, below) hold small leaks of
  `sea-nary-marshal-test refuse z3` and `refuse yices`: the marshaller
  refuses an argument count with `exit(1)` while its callers hold
  expressions.
- The features `asan` and `ubsan` are set. A test that sets `RLIMIT_AS`
  (`sea-vc --mem-limit`, and the memory caps of `bench.py` and
  `reduce-test.py`) is `UNSUPPORTED: asan`, because ASan reserves
  terabytes of address space at startup; when only some of its RUN lines
  do, those are under `%if !asan`.
- A test that expects a tool to fail (`not sea-vc ...`) also passes when
  the sanitizer stops the tool. Write the reports to files and read
  them: `UBSAN_OPTIONS=log_path=<dir>/san` (in a combined build it
  sets the log of both sanitizers).
- ASan needs a lot of memory. On a shared machine, run under a memory
  cap: `systemd-run --user --scope -p MemoryMax=40G ninja -C build-asan check-sea`.

Wall times at `-j8`: a cold build takes about 7 minutes. `check-sea`
takes 180-250 s, close to the normal Debug build: most of the time is
spent in the uninstrumented solvers and Python.

## The release check

`just release-check` builds Release in `build-rc`, runs lit, installs to a
temporary prefix, and runs the installed tools: a `sat` program with
replay and prints, and an `unsat` program with `--seam` through the
installed profile. If a benchmark checkout is connected, it also runs the
benchmark smoke gate.

## Fuzzing

A release candidate runs longer campaigns than lit:

```bash
python3 utils/fuzz-vc.py --sea-vc <bin>/sea-vc --sea-run <bin>/sea-run \
    --sea-opt <bin>/sea-opt --seed <s> -n 500
python3 utils/fuzz-seam.py --sea-vc <bin>/sea-vc --seed <s> -n 200 \
    --accesses=<bases|any|wide|cells|circular|ptrmem|addr-forms>
```

`fuzz-vc` generates programs in BMC form and checks that z3 and Yices
agree, that every `sat` replays with every value equal to the model's, and
that every `unsat` survives random interpreter runs. `fuzz-seam` compares
SeaM with the plain encoding. Its `addr-forms` mode checks completeness:
the SeaM counters must not depend on how an address is written. A failure
is a bug; reduce it ([Minimizing a problem](minimizing.md)). In `fuzz-vc`
a run of `sea-vc` or `sea-run` that ends in an exit status the tool does
not document is a failure too (`undocumented exit status <n> of <tool>`).

## Floating point

`just fp-exhaustive [build] [args]` (`utils/check-semantics.py
--exhaustive-fp`) is the exhaustive gate of the floating-point ops
([FloatingPoint.md](../design/FloatingPoint.md), 9). It is not part of
`check-sea`, whose semantics oracle checks edge and random values only
(and a sample of the FP cases, `--fp-sample 16`, 32 for Bitwuzla), and
not of `just attest`: run it on a change of the FP semantics
(`lib/Dialect/Sea/Semantics.cpp`), of the encodings (`ExprOpFp.hh`, the
FP marshalling of z3 or Bitwuzla) and before a release.

- Every 16-bit input of f16 and bf16 through `convert` to the two other
  formats and `to_si` / `to_ui` at 8, 16 and 32 bits under the five
  rounding modes, and through `class` with each single class; every `i16`
  through `from_si` / `from_ui` to f32, f16 and bf16 under the five modes:
  8,519,680 cases in 130 batches of 2^16. f64: four batches of the f64
  cases of the default run with every pair of edge values (each a sample:
  f64 has no exhaustive check), against the same references and the
  host's double. exp: every f16 and bf16 input and 2^16 inputs of f32 and
  of f64 through `sea.fp.exp`, against Python's `decimal` at 60 digits and
  mpmath at 256 bits (the exp batches need mpmath; without it they fail).
  The math ops of [FpMath.md](../design/FpMath.md): every f16 and bf16
  input through `sqrt` and `reciprocal` under the five modes (z3's
  `fp.sqrt` / `fp.div` of 1.0, and the VC's encoding), and through `log`
  and `rsqrt`, with 2^16 positive f32 and f64 inputs of any exponent
  (Python's `decimal` at 60 digits): 1,835,008 cases in 28 batches.
- References: z3's simplification of the IEEE term with the canonical NaN,
  and the design's to-int formulas, written in the script (independent of
  the C++). Checked against them: sea-run (APFloat), the VC's encoding
  through `sea-expr-eval` with z3 (Yices and Bitwuzla on the class lines,
  Bitwuzla on a sample of the f32 and f16 lines, below), and the host's
  f32 / f16 conversions where they are exact.
- Proofs: per format (f64, f32, f16, bf16), one z3 query that the compare
  encoding of every predicate equals its IEEE definition, one that the
  class test of every mask equals the class predicates, and one that the
  max / min encodings equal their IEEE 754-2019 definitions, for all
  operands.
  Each must be `unsat`, and `sat` without the negated claim.

The recipe takes z3, Yices and Bitwuzla from the build (`build-release` by
default) and runs 4 processes (`--jobs`). Bitwuzla checks every 8th line
with FP nodes (`--bitwuzla-fp-stride 8`): all of them take about three
times as long as the rest of the job together.
`just fp-exhaustive build-release --bitwuzla-fp-stride 1` checks every
line (for a release). On a loaded shared machine (load 8 to 13) the
default took about 9.5 minutes and 5.2 GB in all, every line 25 minutes
and 5.3 GB. A pass prints
`proof: <format> cmp|class|minmax unsat` twelve times and `... 0 failures`, and exits
0; a failure prints up to 20 `MISMATCH` lines and exits 1.
`--exhaustive-stride N` checks every Nth input, for a quick look.

After the exhaustive batches the recipe runs `utils/check-semantics.py`
with the arguments of the semantics lit tests (`--fold --seed 1 --random
8`, then `--arena --seed 2 --random 3`, with Bitwuzla when built) and
without `--fp-sample`: every FP case of the default run, which `check-sea`
checks only in a sample. Bitwuzla gets every 8th FP line there (the
stride of the recipe); `check-sea` gives it every sampled line. It adds
about two minutes.

The loop oracle with float state, `sea-inline-loops-test --float=f32|f64`
(test/README.md), runs 10 seeds in `check-sea` (three runs picked to reach
the coverage checks with `--coverage`, under 2 s of Debug CPU) and one
for the dump replay. Its sweep, on a change
of float values in `sea.loop`, sea-inline-loops, sea-lcssa, sea-unroll or
the interpreter's loop handling, and before a release: every level and
outer loop with both formats, 200 programs each, 4 processes:

```bash
for f in f32 f64; do for l in placed abstract; do for o in cfg loop none; do
  echo "--float=$f --level=$l --outer=$o"; done; done; done |
  xargs -P 4 -I{} sh -c 'build-release/test-bin/sea-inline-loops-test {} --programs=200 | tail -1 | sed "s|^|{}: |"'
```

Each of the 12 lines must end in `failures: 0`.

The loop summary oracle with float state,
`sea-summarize-loops-test --float=f32|f64` (test/README.md), runs the
first 40 seeds of each of its two oracles in `check-sea` (about 1 s of
Debug CPU each). Its sweep, on a change of float values in
sea-summarize-loops or the loop write rules, and before a release: both
formats, the default 300 programs:

```bash
for f in f32 f64; do
  build-release/test-bin/sea-summarize-loops-test --float=$f | tail -1; done
```

Each line must be `failures: 0`. Likewise the lift oracle with a float
variable, `sea-lift-loops-test --float=f32|f64` (40 seeds each in
`check-sea`, about 3.5 s of Debug CPU each), on a change of
sea-lift-loops or of the loop forms it takes: both formats, the default
300 programs (about 30 s of Debug CPU each):

```bash
for f in f32 f64; do
  build-release/test-bin/sea-lift-loops-test --float=$f | tail -1; done
```

And the memory passes with floats in cells, `sea-promote-allocas-test
--float` (60 seeds each with and without `--isolate` in `check-sea`), on
a change of sea-promote-allocas or sea-isolate-allocas: the default 300
programs, `build-release/test-bin/sea-promote-allocas-test --float` and
`... --isolate --float`, each `failures: 0`.

## Lemma split oracle

`just lemma-split-gate [build] [args]` runs the lemma split oracle
(`utils/check-lemma-split.py`, test/README.md) over every lemma module of
the tests (`git grep -l 'sea.lemma @' -- test`), with the solvers of
`build` (default `build`) and 4 sea-vc processes at once. It is not part
of `check-sea`, whose lit tests run a corpus of a few seconds, nor of
`just attest`: run it on a change of the lemma lowering or split
(`lib/Transforms/LowerLemmas.cpp`), of `--split-asserts`, of the lemma
verifier, and of the oracle. It took about 2 minutes (wall) on a Debug
build at load 2.

A pass ends `disagree=0 open=0 bad=0 ... stale=0 unlisted=0`
and exits 0. Every OPEN and REFUSED outcome must be
listed in `test/VC/lemma-split-gate.expected` (`--expect`), each with a
reason. An
OPEN entry names a program, the runs that have no answer and their exact
verdicts; eleven are listed: the one query of lemma-straddle-64 (no answer
within `--timeout=60`), the bf16 lemma of lemma-engine.test (its engine,
Bitwuzla, refuses bf16), the factoring assert of
lemma-split-order.mlir's program `hard` under `--split-asserts`, and eight
axiom programs whose every run, the module's and the parts', has the
same non-answer (an unconfirmed UF counterexample, status 10; a false
axiom, status 4; a loop without `--unroll`). A
REFUSED entry names a module (file and member), its refused programs
(`-` for a module without one) and their refusal kinds: the `[kind]` of
sea-vc's error, else the `(kind)` of a sea verifier message, else
`no-kind` (any exit-1 refusal that names none: an MLIR verifier or parse
error, the lowering's BMC-form error); 52 are listed: the lemma and
axiom verifiers' negative tests, a module calling an undefined
declaration, a loop program that needs `--unroll`, theorems over an
uninterpreted function (`lemma.uf`), an axiom over none
(`lemma.axiom-no-uf`), and a trigger function applied in a `sea.loop`
body (`uf-instantiate.region`). An entry that no longer occurs exactly
as listed fails as `STALE`, a REFUSED module without one as `UNLISTED`:
update the file in the change that caused it, with the reason. DISAGREE
and BAD cannot be listed, and entries hold no patterns. Skipped files (no `sea.lemma`
op, no program) are counted, not listed.

## Benchmarks

The benchmark suites live in their own repository and are connected to a
checkout on demand ([Verifier benchmarks and gates](../reference/benchmarks.md)):

```bash
just bench-connect        # clone or link the suites into bench/work/
just bench-list           # families, jobs per tier and expected verdict
just bench-smoke          # every smoke job (under 5 s each)
just bench-canary         # a few jobs per family, with counter bounds
just bench-gate quick     # smoke and quick jobs (under 60 s each)
```

A gate fails on a verdict other than the expected one, on a replay
mismatch, when two configurations disagree on `sat` and `unsat`, and when
a counter leaves its bound. A small gate over six NKI jobs:

```console
$ python3 utils/bench.py gate smoke --suite public/nki --jobs 'gather-hw-N4D3K2' --no-record
gate: smoke configs=default jobs=6 runs=6 par=4
...
verdicts: sat=2 unsat=4
premises: declared-runs=0 left-object=0 unconfirmed=0 inb-violation=0 unsat-c=0 hints=0
failures: 0
counter-bounds: 12
counter-failures: 0
slow: 0
wall: 6
gate: pass
```

Without `--no-record`, each gate run appends a record to
`$SEA_BENCH_HOME/gates/<date>-<commit>.yaml` (default
`~/.cache/sea-mlir-bench`); logs and results go to `$SEA_BENCH_HOME/results`.
The gates run at most 4 jobs in parallel by default, with a 16 GB memory
cap per job.

## Query diff

A change that must not change the queries (a refactoring, a new
representation) runs `utils/query-diff.py`: two `sea-vc` binaries over a
corpus, with the same arguments.

```bash
python3 utils/query-diff.py --old <base>/sea-vc --new <head>/sea-vc \
    bench/work/public/vcc --args="--lower --widen-memory=8 --seam" --par 4
```

Each job gets one class. Symbols of the two queries are matched by name.
A symbol that only one query declares is a free input, unless it is named
`obj.<name>` (the address of a placed object) and a top-level conjunct of
that query (through `and` and the bodies of `let`) defines it as a numeral
(`(= x #x..)`): then it is replaced by the numeral before any check
(`subst=<n>` on the job's line). The replacement is exact, since
$\exists x.\, x = c \wedge \varphi \equiv \varphi[c/x]$. The other
lowering may have erased the object. A program input defined on one side
only (`nd.<site>`) stays free.

| class | what it proves |
|---|---|
| `identical` | the queries are byte-identical |
| `order` | they are equal up to the order of commutative arguments and of the top-level forms |
| `equiv-sat` | both are sat, and z3 proves that the same assignments satisfy both. With `reason=derived`, one sat check was unknown and its result follows from the other's and the equivalence |
| `both-unsat` | z3 proves each query unsat by its own check, or (`reason=derived`) one by its own check and the other, whose check was unknown, through a proof that the two are equivalent: the verdict is kept, nothing more (any two unsat queries are `both-unsat`) |
| `DIFF` | one is sat and the other unsat, or z3 finds an assignment on which they differ |
| `unknown` | a z3 check ran out of its resource limit or time, or z3 gave up: no proof either way |
| `error` | `sea-vc` or z3 failed, or the queries cannot be compared (a symbol with two sorts) |

On unsat queries only `identical` and `order` show that the change kept
the query. `both-unsat` is a pass of the gate, but no evidence about the
change beyond the verdict. The line after the totals counts the jobs by
what they prove:

```text
evidence: equiv-sat=0 identical+order=2 both-unsat=225 (verdict only)
```

`--strict` makes `both-unsat` a failure: when some job is `both-unsat`,
the run prints `strict: fail both-unsat=<n> ...` and exits with 3.

`--project-blocks` compares the queries up to their block guards
(`^bbN_k`): `(exists g. OLD) <=> (exists g'. NEW)`. A change that only
renumbers blocks is then `equiv-sat by=exists`. The check by names runs
first; the quantified check runs only when it finds a difference.

Skolem hints replace the quantified check when both queries carry block
ids (`; sea.block-ids` comments: `sea-vc --smt2` on a program lowered
under `--reach`, such as R_T; [Block ids](../reference/output-formats.md#block-ids)).
Each guard of one query gets a term over the guards of the other: the
conjunction of the guards whose blocks hold one of its ids; `false` when
no block holds one and all are input ids (the other lowering erased the
block); for an edge block whose edge the other side did not split, the
conjunction of the guards of its two ends (not exact); otherwise no term,
and the guard is expanded into its cases (at most 6 per check; more: no
hints). Two quantifier-free checks follow, `OLD(x, g) and not NEW(x, t(g))`
and `NEW(x, g') and not OLD(x, s(g'))`; both unsat is `equiv-sat
by=hints`. Why the terms fit: in a model of a BMC-form query the true
guards are the blocks of one path from the entry to the halt (an edge is
`pred && succ`, a `cond_br` block has at most one successor whose
condition holds, the halt block's guard is asserted), and the blocks that
share an id are on a path together. The hints are checked, not trusted:
a wrong one makes its check sat or unknown, and the quantified check runs
(`by=exists hints=<old-new|new-old>:<answer>`); it never makes a pass.
`hints=incomplete:<n>` and `hints=none:<why>` (`cases:<n>`: a guard
without a hint has more than 6 cases, an untuned bound;
`guard-without-ids`) say why no hint check ran.
`--no-hints` turns them off.

Every z3 check has a resource limit (`--rlimit`, deterministic) and a
time limit (`--timeout`, a backstop). The sat checks solve the job's own
query, so the default limit (200 million, about two minutes of z3) is
sized for the quick tier of the vcc suite; it is not tuned. An `unknown`
names the limit it hit (`old=unknown:rlimit`). z3 runs single-threaded
by default, so `--par N` uses at most N cores for z3. The exit status is
0 when every job is `identical`, `order`, `equiv-sat` or `both-unsat`,
1 on a `DIFF` or `error`, 2 on an `unknown`, and 3 with `--strict` on a
`both-unsat`, checked in this order.

### Encoding diff

`utils/query-diff.py` compares two binaries on one corpus: use it when the
tool changes and the programs do not. `utils/encoding-diff.py` is the
complement: one `sea-vc` on two programs, when the program changes and the
claim must not (a hand-skolemized claim against `sea.box.all` with
`--box-all-expand=0`, a rewritten loop, reordered conjuncts).

```bash
python3 utils/encoding-diff.py --sea-vc build/bin/sea-vc \
    --left-flags=--box-all-expand=0 --right-flags=--box-all-expand=0 \
    --alias k=box.all.eq.0 left.mlir right.mlir
```

Both sides run with `--lower --seam --smt2 --ackermannize=off` (no symbol
is named after a read's position), and `--vc-fold-top-eqs=false` when the
binary has it (query-diff and cover-diff level 1 too: the comparisons read
the unfolded query). Nondets and objects are renamed from
their sites to the names the programs give them, so two programs that
number their sites differently compare by name. A symbol declared on one
side only is projected (`exists`). The classes are `identical`, `same-dag`
(the same terms up to let names and conjunct order), `equiv-parts` (z3
proves the differing top-level conjuncts equivalent on their own), `equiv`
(both sat, z3 proves the whole queries equivalent), `both-unsat` (verdict
only, not equivalence), `DIFF`, `unknown`, `error`. Each pair prints
`result: <class>`; the exit status is 0, 1 on `DIFF` or `error`, 2 on
`unknown`, 3 with `--strict` on `both-unsat`. Every z3 check has an
`--rlimit` (deterministic) and a `--timeout` backstop. `--agent` prints
the guide.

## Output diff

A refactoring that must not change what `sea-vc` and `sea-run` print (the
timers, the statistics report, the solver construction) runs
`utils/output-diff.py`: two builds over a corpus and an argument matrix,
each entry in text and in jsonl output.

```bash
export SEA_BENCH_SUITES=bench/work/public      # or: just bench-connect
python3 utils/output-diff.py --old <base>/bin --new <head>/bin --quick --par 2
```

`--old` and `--new` are bin directories holding `sea-vc` and `sea-run`.
Without inputs the corpus is `$SEA_BENCH_SUITES/vcc` and the standalone
programs of `test/VC` and `test/Interp` (a file with `// -----` or `//---`
split markers is not standalone), except those `--exclude` matches (default
`^VC/limits/`: the `--timeout` tests, which run for minutes without the
flag); every input runs every entry. The
built-in matrix (`--print-matrix`) holds the default encoding, `--seam`
with `--seam-stats --brunch-stats`, `--mem=lambda`, `--seam-words=auto --words-check`,
`--eq-audit`, `--split-auto`, `--reach`, `--smt2`, and two `sea-run`
entries (`--missing=zero`, `--fuzz=200 --seed=1`); each `sea-vc` run adds
`--log=vc.phase,lower.pass,vc.solve --mlir-disable-threading`
(`--vc-common`). The lowering runs on the programs of a module in parallel,
so without the second flag the order of log lines and error diagnostics and
the location of a warning printed once change from run to run, and a build
differs from itself. The flag hides order differences of the parallel
lowering: this gate does not check them. The entries that run
extra solver checks, the encodings without SeaM (`default`,
`--mem=lambda`), which take minutes
on some vcc jobs, are `heavy`;
`--quick` skips them for the inputs of `$SEA_BENCH_SUITES` (the bench
corpus) only: the small programs of `test/VC` and `test/Interp` run every
entry, heavy ones included. `--matrix FILE`
or `--entry` replaces the matrix: one entry per line, `NAME TOOL [FLAGS]:
ARGS`, with the flags `heavy`, `text` and `jsonl` (only that format).

Before any job, every flag of the matrix must be an option of both builds
(`--help-hidden`): a flag that one build does not know would make both
sides fail alike, which compares identical.

`--quick` also leaves out, for six named slow programs (`QUICK_SLOW` in
`utils/output-diff.py`: `VC/split/int-leaves`, `VC/intrinsics-unsat` and four
`VC/seam/Inputs` programs, 40 to 215 s each over the matrix), every entry but
`seam-stats`, `smt2`, `run` and `fuzz`, and defaults `--timeout` to 30
seconds (300 otherwise); a timeout still makes the status `incomplete`. Each
excluded program is a `quick-excluded:` line, and the `skipped:` line counts
the jobs left out. The full mode runs everything except four known
non-terminating jobs (`NONTERMINATING`: `lambda` on
`nki-dyn-add-M4H4-good`, `nki-dyn-add-M4H4-nopre` and `nki-scatter-K4-int8`,
`reach` on `array_list_swap`; each runs past 1200 s and takes up to 96 GB).
They show as `nonterminating-skipped:` lines and a
`skipped-nonterminating: <n>` line; `--include-nonterminating` runs them. The
list was measured once
(one side, text, `--timeout 30`); re-measure when the quick run
over `test/VC` and `test/Interp` grows well past ten minutes.

An input of several programs runs every entry once per program, with
`--program=<name>`, as the job `<input>@<name>` (an entry whose arguments
name `--program` runs once). The programs are the top-level `sea.program`
ops of the module as each build's `sea-opt` prints it, so `sea-opt` must be
in both bin directories; it runs only on inputs whose text holds
`sea.program` twice or more. Builds that list different programs give
`programs: <input> error why=...` and no job. A job that both sides refuse
with "several programs; pick one with --program" is an error, never
identical. The `programs:` line counts the inputs with several programs.
When either build's listing fails with a reason (a program name that is not
a bare identifier, such as `@"a b"`), the input gives
`programs: <input> error why=...` with that reason and does not run.

A gate with the fuzz matrix (docs/design/FuzzGuidance.md, section 12)
over `test/Interp` and `test/VC` runs a Release build (`build-release`)
with a `--timeout` long enough for the slow programs. Programs that run
long under `sea-run`, such as a loop up to an i32 nondet or a box over a
huge count, are slow rather than non-terminating. They stay in, and a
timeout makes the status `incomplete`. On a Release build at
`--timeout 120` (13139 of 14289 jobs run), 130 jobs timed out,
all on these programs: `Interp/mem/fill-limit@at_limit`,
`Interp/sea-loop@forever` (stops at sea-run's --max-steps limit, 1e6 steps
per trial), `VC/box-set/replay-step-limit`, `VC/Inputs/z3-memout@sort`,
`VC/instantiate-assumes@*` and `VC/instantiate-assumes-refused`,
`VC/loop-summary-mixed@{cfg_ok,loop_ok}`,
`VC/loop-summary-shadow@{flags,flags_bad}`. A Debug build at 20 s timed
out on 501 jobs: these programs and more, among them
`Interp/box-all@*`, `VC/unroll-check-cuts*`, `VC/loop-summary@*` and
`VC/form@loop`, which runs to the step limit on some seeds. A timeout on a
listed program is expected and is not a hang. A timeout anywhere else is
new and needs a look.

Three more programs are slow: `Interp/loop@forever`,
`VC/unroll-bound@irreducible` and `VC/unroll-check-cuts@vacuous` run to
sea-run's `--max-steps` limit of 1e6 steps on every trial, so their fuzz
entries take a long time. They terminate at that limit and stay in.

Crash backtraces compare across checkouts: in ` #N` frame lines the
source paths are masked to `<src>/` (each side's build and source
directories, and any directory before a `/../`: with ccache an object may
come from another checkout's build). File, line and column stay, so a
moved line in a frame is a difference.

An input that is neither a directory nor a file is an error
(`error: no input <path>`, status 2).

A job is `identical` when stdout, stderr and the exit status agree after
masking, and the stat keys (`key: ...` lines, counted) and the BRUNCH_STAT
keys agree. The masks are those of `utils/jsonl-check.py` (`<name>time
<d.ddd>`, `time=`, `execs/s=`, `steps/s=`, `rss-mb=`, `vm-mb=`,
`peak-rss-mb=`, `slowest-op=`), plus `<key>-mb <n>`, the `tool.version`
line, the bin directory and the load address of each frame of a crash
backtrace (it changes from run to run). A masked number keeps its shape:
the sign and the number of fraction digits (`0.061` becomes `T.3`, `-0.1`
`-T.1`, an integer `T`), so `time=2` and `time=0.002` differ, and so do
`0.061` and `0.061000`. In a JSON-object line (jsonl stdout, and the
jsonl log events on stderr) every string field is masked as text, a
decimal field whose name contains `time`, a string field whose name ends in
`time` and that holds only a decimal (the part records of `--check-inb` and
`--split-asserts`), and an integer field whose name ends in `-mb` or `_mb`
are masked, and so is the value of a stat record
with such a key. JSON types are kept (`3` and `"3"` differ); a line with a
duplicate key is compared as text; the spacing between the tokens of a
record is masked. The stdout of a `--smt2` job (the query) is compared
unmasked; its stat lines are on stderr, which is compared as for any job,
and its stat and BRUNCH_STAT key lists are taken from stderr. A `DIFF` line
names what differs and the keys that moved (`keys=+added,-removed`,
`brunch=...`), followed by the first differing lines; `--keep DIR` writes
both sides' output.

Each `entry:` line counts `rc-nonzero`, the jobs that failed alike on both
sides. Partial failures are allowed and reported; an entry whose every job
failed alike checks nothing, so an `entry: <name> all-failed` line follows
and the status is `incomplete`.

An exit status that the tool does not document
([sea-vc](sea-vc/status.md), [sea-run](sea-run/status.md); the sets are in
`utils/exit_status.py`) is a failure even when both sides agree: the job is
`UNDOCUMENTED undocumented-status=old:<n>,new:<n>` instead of `identical`.
Likewise a job that a signal ends on both sides, a crash, is
`SIGNAL signal=old:SIGSEGV,new:SIGSEGV`. A `DIFF` or `timeout` line has the
same fields when a side ended so, and the `total:` line counts these jobs
(`undocumented=`, `signal=`).

The exit status is 1 when a job is a `DIFF` or has an undocumented exit
status or a side ended by a signal, 2 on an all-failed entry, a timeout
(`--timeout`, per run; NEW is not run after an OLD timeout), a run that
could not start or a matrix flag a build refuses, and 0 when every job is
identical. `--self-test` checks the masks and key lists without a build.

## Pass validation

A change of the lowering (a fold, a pass, an optimization switched on)
runs `utils/cover-diff.py`: one `sea-vc`, two configurations A and B of
the lowering of the same input, compared by reach coverage
(`sea-vc --reach`, [Reach](../reference/output-formats.md#reach)).

```bash
python3 utils/cover-diff.py --sea-vc <build>/bin/sea-vc \
    --args="--lower --widen-memory=8 --seam" --a=--lower-opt=false --b= \
    bench/work/public/vcc --par 4
```

`--a` and `--b` are the arguments of each side (`--lower-opt=false`,
`--lower-disable=sccp|cse|canonicalize|assume-fold|prune-edges|normalize-bool`;
sea-assume-fold and sea-prune-edges do not run under `--reach` unless
`--reach-fold-facts`, which changes the targets (an assert assume-fold
makes 1 is dropped, so its failure site is not listed with it on): compare
it with `--b=--reach-fold-facts`; without that flag a cover-diff A/B of
either under `--reach` compares identical lowerings),
`--args` those of both.

What is compared, per input:

- Keys. `sea-vc --reach` tags every assume, assert and cover of the input with its
  position (`sea.reach_site`) before any pass. A key is a site and a role:
  `assume` (the top of input assume k, or of the `sea.unreachable` its
  folding to false left), `assert` (the top of input assert k), `assume`
  of an assert (the assume `sea-merge-asserts` makes of assert k: reached
  and holds), and `fail` (assert k reached with its condition false;
  `sea-vc --reach-failures`), and `cover` (cover k reached with its
  condition 1). Checks the lowering made have no site and
  are not compared (`untagged=`).
- Both sides run with `sea-vc --reach-keep-sites`: canonicalize replaces a
  tagged check of the constant true by a reach-site marker (an inert
  `sea.print`) instead of erasing it, so the check stays a key on both
  sides.
- Level 0 (the default): the reach answer of every key on each side,
  concrete runs first (`--fuzz`, 1000 trials per side by default; each
  side draws its own inputs), the solver for the rest; and the two safety
  verdicts (`sea-vc` without `--reach`; `--no-verdict` leaves them out).
- Level 1 (`--level=1`): for every key reachable on both sides, the
  query-diff classifier with `--project-blocks` on its two R_T programs:
  `equiv-sat` means the same inputs reach the key (for a `fail` key: the
  same inputs make the assert fail). The block guards are matched through
  the block ids of the two R_T (Skolem hints, above); each `level1:` line
  says how its pair was proved, `by=identical` (the same query up to
  order), `by=names`, `by=hints` or `by=exists` (the quantified check),
  and the totals count each (`--no-hints`: no hints).

| class | meaning |
|---|---|
| `equal` | both sides reachable, or both unreachable |
| `DIFF` | reachable on one side, unreachable on the other |
| `removed-ok` | on one side only, and unreachable there: dead code the other lowering erased |
| `removed-true` | (`--no-keep-sites` only) on one side only, a check of the constant true there, and the next target of its block, which is reached iff it is, is equal |
| `removed-but-reachable` | on one side only, and reachable there: a `DIFF` |
| `unknown` | an unknown answer decides the class; also a removed check of true with no next target that can stand for it (`--unresolved-true=pass` counts it `removed-true`) |

Both sides run on one placement of the objects. The writer side lowers
with `sea-vc --place-out=<file>`, the other with `--place-in=<file>`
([External placement](../reference/output-formats.md#placement-files)), so
the objects of both sides are at the same addresses. The writer should be
the side with more objects: A writes first. If B has an object that A's
file does not name (or one of another kind, size or alignment: `place.in-unplaced` or
`place.in-mismatch`; other `place.in-*` errors are errors), B writes and A
reads, once. The `layout:` line names the writer.
If both fail, there is no shared placement, and the job is `unknown`
(`reason=layout`), not a pass. The gate does not check all placements: both
lowerings are compared on one placement, the writer's; the reader takes it
as an allocator would (checked for alignment, size, kind, overlap,
redzone, null and width). A reader whose `--place-redzone` is larger than
the writer's, or a `--place-slots=none` file written before the redzone
existed (objects end to end), fails with `place.in-redzone`: such old
files are refused now, write them again. The reach
runs, the safety verdicts, the R_T programs and the witness replays all
use it. Each side's own placement need not agree with the other's on the
common objects: sccp and cse can run before placement on one side only.

A job is `DIFF` if some key is, or the verdicts are sat and unsat, or
level 1 finds a `DIFF`. It is `unknown`, never a pass, when no key is
tagged on either side (`reason=no-targets`: an input without checks, a
`sea-vc` without `site=`), and at level 1 when a key has copies on a side
(`reason=copies`: R_T of one copy is not the target). A `DIFF` with a
reachable side replays that side's witness on the other side's lowering
(`replay:` line). The exit status is 1 on a `DIFF`, 3 on an error, 2 on an
`unknown`, checked in this order, and 0 on a pass.

### QA corpus

`test/QA` holds the gate's corpus: small programs in
`test/QA/Inputs/<corpus>/`, and lit tests (part of `check-sea`) named by
what they validate: `lower-opt-<corpus>.test` runs `cover-diff.py
--level=1` with `--a=--lower-opt=false --b=` on one corpus and expects
`status: pass`, which validates the canonicalize and cse folds of the
lowering on those programs. The corpora are `fold` (the fold tests and
probes), `drop-fresh-memhavoc`, `replay-original` and
`guard-null-memhavoc` (programs of those passes' tests and probes).
`sea-drop-fresh-memhavoc` and `sea-guard-null-memhavoc` run on both sides
and are not validated by these tests: they decide semantics, and there is
no A/B switch for them. `test-*` programs come from the lit tests
(positive and edge cases), `probe-*` from reviewers' adversarial probes. A
new fold adds its positive, edge and probe programs to a corpus; a program
goes in only if it passes (a program without checks is `unknown`, one the
interpreter cannot run is an error).

### QA coverage

`just qa-coverage` (`utils/qa-coverage.py`) measures how much of each
validated pass the corpus drives: a clang source-coverage build
(`-fprofile-instr-generate -fcoverage-mapping`, `build-cov`; configured
from the arguments after `--` when it has no `CMakeCache.txt`, e.g. the
CMake line of the project's local notes) runs `test/QA` and then all of
`check-sea`, and the script prints, per pass source, line and branch
coverage under both, the branches the corpus never takes one way (and
whether `check-sea` takes them), and per canonicalization pattern how
often it ran and fired (`canon.fold` events). The numbers are a guide to
where the corpus is thin, not a target.

## Continuous integration and attestation

GitHub Actions (`.github/workflows/ci.yml`) runs on every pull request
and every push to `main`:

| job | checks |
|---|---|
| `lint` | `.pre-commit-config.yaml` on every file |
| `commits` | the commit messages (commitlint, `.commitlintrc.yml`) |
| `docs` | `mkdocs build --strict` |
| `utils-tests` | the Python tests that need no build (with Ubuntu's z3 for `query-diff`) |

The build, lit and the benchmark gates need LLVM, the solvers and the
benchmark suites, which the hosted runners do not have. They run on a
developer machine, and `utils/attest.py` (`just attest`) posts each
result as a commit status on the SHA it tested:

| context | gate | description |
|---|---|---|
| `sea-mlir/check-sea` | build, then `ninja check-sea` | `398/398 passed, 1 unsupported (1m30s)` |
| `sea-mlir/bench-vcc` | `bench.py gate quick --par 4 --stagger 0.25 --no-record`: tiers smoke and quick of every connected suite (the name is historical: the gate covers every connected suite) | jobs, families per suite kind, failures, counter failures, wall time |
| `sea-mlir/bench-perf` | CPU time per job of the bench gate against the base commit | total change, jobs slower, jobs over the per-job factor, base, runs |

```bash
just bench-connect                       # once: the benchmark suites
just attest --dry-run                    # run the gates, print the statuses
just attest --build build-release        # run them and post the statuses
just attest --only check-sea --build build-release
```

- HEAD must be clean (untracked files count): the statuses name a
  commit, so they must describe exactly that commit. The tree is checked
  again before posting.
- A status belongs to one SHA. A new push (or a rebase) needs a new
  attest.
- `--build DIR` reuses a build of this source tree; without
  `CMakeCache.txt` it configures one (Release) with the CMake arguments
  after `--`. The build is brought up to date first.
- The bench gate runs every family of every connected suite
  (`bench.py suites`) at tiers smoke and quick: the public families and
  those of any other suite the machine connects (a local, private one).
  Full and hard jobs are left to the refresh of the suites. With public
  and a private suite of 9 families connected (1,120 jobs) the gate
  takes about 12 minutes at `--par 4`; a bench-perf without a recorded
  base run adds as much again, and check-sea about 4 minutes.
- A posted description carries counts only: the families of `public`
  and the families of the other suites (`private N fam`). The name of a
  suite other than `public`, and its families and jobs, appear only in
  attest's own output and records, which stay on the machine. With
  `public` alone the description says `private: not connected`, and the
  gate runs; without a `public` family attest refuses with exit code 2
  before running any bench gate and posts nothing (`--only check-sea`
  needs no suites).
- bench-perf compares the CPU time per job of one run per side
  (`--perf-runs N`: N runs, medians) of the default configuration, which
  uses z3, over the jobs both sides solve. It fails when the total grows
  by more than 10 % (`--perf-threshold`), or when one job grows by more
  than a factor of 2 (`--perf-job-factor`) and by more than 2 s, so that
  one job's blowup does not hide in the total of the whole set (both
  limits are untuned guards). z3 times vary little; after a
  failure, rerun with `--perf-runs 3` before looking for a cause.
  Yices times vary with its random seed and need
  several seeds per job; they are not compared. The base is `--base`
  (default: the merge base with `public/main` if the checkout has a
  `public` remote, refused if that ref is missing, else with
  `origin/main`). Each bench gate run is
  recorded per SHA in `$SEA_BENCH_HOME/attest/` with the families it
  ran; a base run counts only if it ran every family of HEAD's run.
  Without one, pass `--base-sea-vc` (a sea-vc built at the base): the
  base and HEAD gates alternate (base first), which doubles the bench time.
  With `--base-sea-vc` and no `--base`, the base is the commit in the
  binary's `--version` (a hash, or a tag, resolved in this repository), and
  the status names it. A dirty, unknown or unversioned build (the status
  says `unversioned build`) is not recorded and reruns on every attest. With
  both options, a binary whose `--version` is not the commit of `--base` is
  refused (exit 2, naming both revisions). A
  record entry whose results directory is gone is dropped
  (`stale-record:` line) and counts as never recorded.
- Without `--dry-run`, posting needs `gh` logged in with write access to
  the repository.
- The local output of attest and of bench.py names private suites,
  families and jobs. Do not paste it into PRs, issues or comments; only
  the posted descriptions, which carry counts, are public.

The ruleset of `main`, the default branch (`.github/rulesets/main.json`,
applied with `gh api repos/seahorn/sea-mlir/rulesets --input .github/rulesets/main.json`)
requires a pull request approved by one reviewer other than its author
(an approval counts only if it comes after the last push), the `lint`,
`commits` and `docs` jobs, and the
`sea-mlir/check-sea` and `sea-mlir/bench-vcc` statuses on the branch's
latest commit, up to date with `main`. It blocks force pushes and
deleting the branch, and allows only merge commits: they keep the
pull request's commits, with the SHAs attest posted statuses on, and the
merge's tree is the attested head (the branch must be up to date). A
rebase merge rewrites every commit, so nothing on `main` would carry a
status; a squash merge also takes the pull request's title as the commit
message, which the `commits` job does not check. `git log --first-parent
main` shows one line per pull request. Organization admins may bypass the
rules only through a pull request (GitHub shows them a "merge without
waiting for requirements" option): the maintainer uses it, case by case,
for pull requests that have no second reviewer. Agents never merge.

## Which gates for which change

- Operation semantics, the interpreter or a folder: lit (the semantics
  oracle) and fuzz; for a floating-point op or its encoding, also
  `just fp-exhaustive`.
- The query or SeaM: lit, `fuzz-vc` and `fuzz-seam`, the benchmark canary
  and smoke gates.
- A refactoring that must not change output: `utils/output-diff.py`
  against the base build, and `utils/query-diff.py` for the queries.
- Performance: the benchmark gate at the tier where the effect shows, with
  counters, and an explanation for any slowdown.
- The CMake build, the library layout (a library added, renamed or given
  new link dependencies) or the installed headers: lit and
  `just dev-package-check` (docs/guide/extending.md).
- Lemmas (`sea.lemma` / `sea.apply`, their lowering, the split by
  lemma, `--split-asserts`): lit and `just lemma-split-gate`.
- An arena rule program, lemma or instruction (`include/sea/Expr/Arena/`,
  `lib/Expr/ArenaBvRules.cpp`): lit and the arena obligations, with the
  status table regenerated (`--emit-table lib/Expr/ArenaObligations.def`);
  docs/design/Arena.md, "The matching machine". Every program must
  be `smt-bounded`.
- Every pull request: lint, and `just attest` on its last commit.
- A release: all of them.

## Publishing

Development happens in the private `sea-mlir-dev` repository. Start a
publication branch from public `main`, then copy the changes intended for
release onto it. Publish that branch only after reviewing its **whole
history**: deleting a private reference in a later commit does not remove
it from the commits a push exposes.

Configure a remote named `public` for `seahorn/sea-mlir` and keep the
private regex file outside the checkout. Install
[gitleaks](https://github.com/gitleaks/gitleaks) (the CI version is 8.30.0),
then run:

```bash
export SEA_PRIVACY_TERMS=<external-regex-file>
just install-hooks
just publish <branch> --strict --dry-run
just publish <branch> --strict
```

`publish.py` fetches `main` from the remote's actual push URL and checks every commit reachable from
the selected branch but not from that main. A different fetch URL cannot
change the baseline; multiple push URLs are refused. Shallow repositories
are refused until their history is fetched in full. For each commit it scans the
complete added or changed files, filenames, and commit message with the
privacy matcher. The published branch name is checked too. Merge commits
include changes against each parent.
Symlink targets are scanned as text; links are not followed. The normal
public-credit exceptions in `privacy-check.py` still apply to file
contents, but never to commit messages. Gitleaks scans patches across the
same history with its built-in rules; repository ignore files, scanner
configuration, and inline suppressions cannot disable that scan.

A finding refuses publication. A missing gitleaks installation emits a
warning unless `--strict` (or `SEA_PUBLISH_STRICT=1`) makes it an error.
An unreadable terms file, invalid regex, or scanner failure is always an
error. Terms are optional: `--terms`, else `SEA_PRIVACY_TERMS`, else an
untracked `.privacy-terms` in the worktree or the main worktree (shared by
linked worktrees); without any of them, only the generic privacy patterns
run. The tool prints locations and pattern
categories, never matching content. It also redacts terms from filenames
and suppresses raw scanner diagnostics.

On success, the tool pushes the exact SHA it checked, without force or
following tags, and prints a `gh pr create` command. It does not create
the pull request. Review, attest, and merge through the public repository's
normal gates; bring public `main` back into the private development
repository afterward.

The installed pre-push hook applies the same checks to branch updates
sent to the canonical HTTPS or SSH URLs of `seahorn/sea-mlir`. Existing
branches are checked from their advertised old tip; new branches are
checked from freshly fetched public `main`. Deletions need no scan.
Other remotes pass through even in older worktrees without the checker;
a public push from such a worktree is refused. Tags require a separate release review and
are refused by this hook. Installation refuses to replace a different
hook; integrate existing hooks manually. Hooks are local guards against
accidents, not enforcement against a developer who bypasses them.

The `privacy` job in `.github/workflows/privacy.yml` scans pull-request
commits with the `PRIVACY_TERMS` Actions secret when present and requires
the pinned gitleaks binary. It uses `pull_request_target` so the workflow
and checker come from the trusted base. **PR files are never checked out
or executed in that job**: it fetches objects and reads blobs as data.
This also permits private-term checks on fork PRs. No token is persisted,
permissions are read-only, and raw scanner reports are discarded. Keep
that boundary when editing the workflow. The ordinary CI jobs still run
without these private terms on `pull_request`.

CI runs after a public push, so it cannot prevent the first disclosure.
The local scan is required before publishing. The workflow becomes active
only once it is on the default branch; bootstrap its installation with a
reviewed local strict scan. Initial repository creation and release tags
remain separate maintainer operations. Repository settings, including the
secret and any required-check configuration, are not changed by these
scripts.
