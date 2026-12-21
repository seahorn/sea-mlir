# sea-mlir 0.14.0

This release freezes the functionality of sea-mlir so that applications can
build on a fixed version instead of the development branch. It is a
research prototype. Expect bugs. There is no promise that the text format of
the dialect or the options stay compatible across releases. 0.14.0 is a
minor release with the pins of 0.13.1: LLVM/MLIR `3ef8b8cd3ba3`, z3 5.5.0,
Bitwuzla 0.11.1 and Yices 2.8.0; in the bundle, SeaHorn stays dev18
`4c54ad2` (sea-dsa `7ac3bc8`). It adds the fuzz guidance library, a
developer package of five headers in `include/sea/Interp` (`FuzzMap.h`,
`FuzzInputs.h`, `FuzzTrace.h`, `FuzzGuidance.h` and `FuzzExecutor.h`) with
which an external executor runs the trials of `sea-run --fuzz`
([guide/fuzz-executors.md](guide/fuzz-executors.md); the example executor is
`test/DevPackage/Inputs/fuzz-ext`). The interfaces have no stability
promise: pin a commit. An executor can hide a finding but cannot make one,
because the library replays every finding in the interpreter. The
`sea::FuzzServer` constructor is private and `FuzzServer::create` makes one.
A `--fuzz-sync` file skipped for a value that does not fit its site no
longer adds the coverage of its partial run, the block ids of a program
with `sea.loop` change, and the report of `sea::fuzzWith` has a
`fuzz.executor` line (`sea-run` does not print it). `sea-run --fuzz` no
longer crashes on an address load in a blocked condition, and a pointer
field of a struct shows as `?`. `utils/output-diff.py` now runs per
program.
Some output formats change; the changelog lists them under "Changes that
affect parsers of the output" ([CHANGELOG.md](../CHANGELOG.md)).
Linux (x86-64) is the platform the release gates run on. On macOS (arm64), sea-mlir builds from source
([BuildMacOS.md](BuildMacOS.md)) and as a Homebrew bottle, whose build runs
`check-sea`. The binary artifacts are in
[Getting the binaries](#getting-the-binaries); the plan, the decisions and
the license audit are in [design/BinaryRelease.md](design/BinaryRelease.md).

Every tool prints its version with `--version`. `sea-vc` also prints it as
the first line of every run (`tool.version:`), so every bug report should
include it (see [Reporting a bug](#reporting-a-bug)).

## What is in it

- **The `sea` dialect** (`include/sea/Dialect/Sea/*.td`): bit-vector
  scalars, pointers and abstract objects (`sea.malloc`, `sea.alloca`,
  globals), Mem-SSA memories (`!sea.mem<...>`, exact / aligned /
  unaligned / keyed layouts), memset / memmove / memhavoc, structs,
  intrinsics, `sea.ptr.index` (GEPs with their no-wrap flags), nondet
  sources, assume / assert, and print ops (`sea.print`, `sea.print.mem`,
  scopes; [design/Print.md](design/Print.md)).
- **Program structure**: `sea.func` macros and `sea.call` (side files
  with `--link`), pure integer lemmas (`sea.lemma` / `sea.apply`),
  structured loops (`sea.loop`) with summaries and the loop write rules
  (`sea-summarize-loops`), cover goals (`sea.cover`, targets of
  `sea-vc --reach`), and user-declared uninterpreted functions (`sea.uf`,
  with axioms over them as `sea.lemma ... axiom`), and leaf procedures in
  seaimp (`seaimp.proc` / `seaimp.call`, inlined before anything else)
  ([design/PureFunctions.md](design/PureFunctions.md),
  [design/Procedures.md](design/Procedures.md),
  [design/Lemmas.md](design/Lemmas.md),
  [design/UninterpretedFunctions.md](design/UninterpretedFunctions.md),
  [design/PureLoops.md](design/PureLoops.md),
  [design/LoopWriteRules.md](design/LoopWriteRules.md)).
- **The interpreter** (`sea-run`): the reference semantics of the dialect.
  It runs a program on given nondet values. `sea-vc` uses it to replay
  every sat model and to check each computed value against the model.
- **The VC generator** (`sea-vc`): SeaHorn-style BMC verification
  conditions, solved with z3 (default), Yices 2 or Bitwuzla
  (`--solver`). z3 is the supported solver of this release: the gates
  (lit, fuzz, vcc, benchmarks) run with it. Yices 2 and Bitwuzla are
  secondary: they work and are smoke-tested, the best solver differs per
  workload (Yices wins on some, times out on others), and both are
  optional at build time. Release binaries include Yices (see
  [Runtime requirements](#runtime-requirements)). In a build with Yices,
  the parts of `--check-inb` default to Yices (see
  [CheckInb.md](design/CheckInb.md)). It includes:
  - the VC lowering (`--lower`): placement, tracking, fat pointers,
    struct scalarization and the other passes of `lib/Transforms`;
  - SeaM (`--seam`), the object-aware rewriting of loads and stores
    ([design/SeaM.md](design/SeaM.md));
  - the pointer sort ([design/PtrSort.md](design/PtrSort.md));
  - Ackermann lowering of read-only arrays (`--ackermannize`);
  - counterexample replay and the program's print ops.
- **Profiles** (`sea-vc --config=<name|file>`): named option sets, in
  LLVM config-file syntax ([Profiles.md](Profiles.md)). The shipped
  `seam`, `seam-wide` and `canonical` profiles are examples of the format.
  They are not recommended defaults.
- **The reducer** (`sea-reduce`, `sea-reduce-test`): test-case reduction
  for sea programs ([Reducer.md](Reducer.md)).
- **Scripts of user workflows**: `sea-gen-straddle-lemmas` (lemma
  modules), `sea-fuzz-par` and `sea-fuzz-driver` (fuzzing with
  `sea-run`), `sea-seam-trail` (the SeaM rule trail). The other `utils/`
  scripts work in a source checkout only.
- **The arena term tools** (`sea-terms`, `sea-qfbv`, `sea-qfabv`,
  `sea-arena-check`, `sea-arena-certify`): the arena rewriter on SMT-LIB
  and term files with certificate logs, and their checkers
  ([Certified workflow](#certified-workflow)).
- **Machine-readable output**: `--format=jsonl` (`sea-vc`, `sea-run`) and
  `--agent` (a terse guide to each tool; `sea-vc --agent` and
  `sea-run --agent` are maps of workflows and exit codes,
  `--agent=<topic>` one workflow, and the option details are in `--help` and `sea-vc --help-page=<page>`,
  [docs/agents/sea-vc/](agents/sea-vc/index.md) and
  [docs/agents/sea-run/](agents/sea-run/index.md)).
- `sea-opt`: an `mlir-opt` driver with the sea dialect and its passes.

The exporter from LLVM bitcode to the sea dialect (`--horn-sea-mlir-export`)
is part of SeaHorn, not of this release.

## Getting the binaries

0.14.0 publishes the two Linux x86-64 tarballs below (the standalone
`sea-mlir` tarball and the bundle with SeaHorn), each with its `.sha256`
and `.json` manifest, as assets of the GitHub release `v0.14.0`
([github.com/seahorn/sea-mlir/releases](https://github.com/seahorn/sea-mlir/releases)).
The Homebrew tap `seahorn/homebrew-seahorn` carries the formulae with
Linux x86-64 bottles. There is no macOS tarball; macOS (arm64) bottles of
`sea-mlir` are built by hand and added to the tap after the Linux release
([macOS](#macos)).

Every artifact is built by the pipeline in `docker/` (`just binary-release`,
[design/BinaryRelease.md](design/BinaryRelease.md)) from a clean checkout of
the release tag, with the pins of this release. No GPL-family code is
shipped. GMP, GMPXX and MPFR (LGPL) are runtime dependencies, never
bundled.

### Linux tarball

Two tarballs for Ubuntu 24.04 on x86-64, each with a `.sha256` file and a
`RELEASE-MANIFEST.json` (pins, packages, license audit, ELF dependencies,
hashes):
- `sea-mlir-<version>-linux-x86_64.tar.gz`: the sea-mlir tools with z3,
  Yices and Bitwuzla.
- `sea-mlir-bundle-<version>-linux-x86_64.tar.gz`: the same, plus the
  SeaHorn dev18 front end (`sea`, `seahorn`, `seapp`, `seaopt`, sea-dsa;
  built without clam and crab), so that C programs can be exported and
  verified.

Unpack the tarball and add `<root>/bin` to `PATH`. The binaries find their
libraries relative to themselves (`$ORIGIN/../lib`), so `LD_LIBRARY_PATH`
is not needed. Layout: `bin/`, `lib/`, `share/sea-mlir/profiles`,
`share/doc/sea-mlir/docs` (the docs root named by the `DOCS:` line of
`--agent`), `share/seahorn` (bundle), `THIRD-PARTY-NOTICES` and
`RELEASE-MANIFEST.json`.

Requirements on a clean Ubuntu 24.04:
- tarball: `apt-get install libgmpxx4ldbl libmpfr6` (`libgmp10` is in the
  base image);
- bundle: the same, plus `clang-18` and `python3`. `sea` compiles C with
  `clang-18`. Its default is `-m32`, which needs `libc6-dev-i386`; `-m64`
  needs nothing more. Linking several input files uses `llvm-18`.

The bundle ships two z3 libraries side by side: z3 5.5 for `sea-vc` and
z3 4.12 for SeaHorn. No process loads both.

### Homebrew

The tap is `seahorn/homebrew-seahorn` (`brew tap seahorn/seahorn`), built
from `packaging/homebrew`. Three formulae, each with its own bottle:
- `sea-mlir-llvm`: LLVM and MLIR at the pin, keg-only, a build dependency
  of `sea-mlir` only. Its bottle is large (958 MB); users who pour
  `sea-mlir` never download it.
- `sea-mlir`: the tools, profiles and docs, with the pinned z3, Bitwuzla
  and Yices in `libexec` (34 MB bottle). Depends on `gmp` and `mpfr`.
- `seahorn`: SeaHorn dev18 without clam, z3 4.12 in `libexec`, Yices from
  `sea-mlir`; `sea` runs the `clang` of `llvm@18` (90 MB bottle).

```bash
brew tap seahorn/seahorn
brew trust seahorn/seahorn                 # Homebrew 7: load the tap's formulae
brew install seahorn/seahorn/sea-mlir      # the sea-mlir tools
brew install seahorn/seahorn/seahorn       # with SeaHorn (installs sea-mlir)
```

Homebrew 7 loads the formulae of another tap only once it is trusted
(`brew trust`).

The tap's Linux x86-64 bottles need glibc 2.38 and a libstdc++ of GCC 13
or newer (Ubuntu 24.04 or newer). They are built and smoke-tested in
Docker, installing from bottles only on a clean Homebrew, and the tap's CI
installs them from bottles on Ubuntu 24.04 and 26.04.
The `sha256` of `sea-mlir.rb` in this repository is a placeholder until
the tag exists; the tap's formula carries the tag's tarball and its
`sha256`. macOS bottles: see below.

### macOS

0.6.1 is the first version of sea-mlir that builds on macOS (arm64).
There is no macOS tarball: downloaded by a browser it is quarantined, and
its unsigned binaries are blocked by Gatekeeper. macOS ships as Homebrew
bottles. Nothing is notarized (that needs a paid Apple Developer ID); on
arm64 an ad-hoc signature is enough for bottles.

macOS (arm64) bottles of `sea-mlir` and `seahorn` are built by hand on a Mac
(`packaging/homebrew/README.md`, "Bottles: macOS") and added to the tap
after the Linux release. A bottle installs on the macOS release it was
built on and on newer ones; the tag is `arm64_tahoe` (macOS 26 and
newer, from 0.6.1). Its build runs `check-sea`, and the bottle is tested by
installing it from the bottle only, locally and on GitHub's `macos-26`
runner: `gh workflow run release-test.yml -f tag=v<version> -f
tap-ref=<tap branch or main>` (job `homebrew-macos`; the tap ref's
formula must carry the bottle line). `seahorn` has a macOS bottle from
SeaHorn dev18 `4c54ad2` on. `sea-mlir-llvm` has none: it is built from
source as a build dependency of `sea-mlir` and is not needed to install
the bottles.

A build from source without Homebrew is [BuildMacOS.md](BuildMacOS.md)
and `utils/build-macos.sh`, which builds LLVM, the solvers, sea-mlir and
SeaHorn at the pins, runs the tests and a smoke run, and writes logs that
say what works. Apple Silicon is the expected machine; Intel Macs and
macOS before 14 were not considered.

`sea-vc --mem-limit` is not enforced on macOS (the run warns
`vc.mem-limit-unenforced`).

## Building

### Dependencies

| Dependency | Version | Notes |
|---|---|---|
| LLVM + MLIR | the commit in `LLVM_REVISION` (`3ef8b8cd3ba3`, LLVM 24 `main`) | built with `-DLLVM_ENABLE_PROJECTS=mlir -DLLVM_ENABLE_ASSERTIONS=ON -DLLVM_INSTALL_UTILS=ON`, then installed. Other revisions are not supported. |
| z3 | the pin: release 5.5.0 (tag `z3-5.5.0`, commit `a73b5d7`). v0.5.0 to v0.8.0 pinned master commits (5.4.2: `2c835ec`, then `bbd46c9`); up to v0.4.0 the pin was 5.3.3, and 4.12.0 was also tested. | `-DZ3_ROOT=<install>`, and `-DSEA_Z3=<z3 binary>` for the tests |
| Yices 2 | the pin: 2.8.0. Up to v0.4.0 the pin was 2.7.0, and 2.6.4 (Ubuntu `libyices2-dev`) was also tested. | optional: `-DSEA_ENABLE_YICES=AUTO` (default: used when found), `ON` (required) or `OFF`; `-DYICES2_ROOT=<install>` if it is not installed system-wide |
| Bitwuzla | the pin: 0.11.1 (>= 0.5, the C++ `TermManager` API). Up to v0.8.0 the pin was 0.9.1. | optional: `-DBITWUZLA_ROOT=<install>` enables `--solver=bitwuzla` |
| Boost | >= 1.71 (headers only; tested with 1.83) | |
| GMP | with `gmpxx` (tested with 6.3) | |
| CMake | 3.31 or later (LLVM's minimum; sea-mlir alone needs 3.20) | |
| Ninja, a C++17 compiler | tested with clang 18 and lld | |
| lit, FileCheck | from the LLVM install (`LLVM_INSTALL_UTILS`) or `pip install lit` | tests only |
| Python 3 (+ PyYAML for `utils/bench.py`) | | tests, the installed scripts (`sea-reduce-test` and the others of [What is installed](#what-is-installed)), benchmarks |

### The LLVM pin and version numbers

sea-mlir builds against one LLVM commit, recorded in `LLVM_REVISION`
(first line: the short hash; then the full commit and its date). From
LLVM 24 on, the major version of sea-mlir is the LLVM major it builds on:
`v24.0.0` is pinned to `llvmorg-24.1.0`, minor versions add features
within one LLVM major, and patch versions fix bugs or move to a later
24.1.x. The text format of the dialect can change with each major. Until
then, the 0.x releases (this one is 0.14.0) are previews pinned to a commit
of LLVM `main`. Between releases the pin moves to a newer LLVM commit about
once a month.
`just llvm-drift` prints the pin's age (with an llvm-project checkout,
`--llvm <dir>`, also the commits it is behind `main`, in total and in the
MLIR parts sea-mlir uses). `just release-check` warns when the pin is
older than 45 days and fails when it is older than 90 days.

Version numbers of the 0.x preview, before LLVM 24:
- The minor version (0.x to 0.(x+1)) changes when what a verdict rests on
  changes (the default assumptions, the encoding semantics), or when the
  output or the command line change incompatibly.
- The patch version changes for fixes, performance, new opt-in flags, and
  the removal of hidden experiments. Verdicts are unchanged.
- A tag is made when a stack of changes that completes a theme merges, and
  always just before a minor change.

Within a minor version the same verdicts are expected; only performance may
move. Across minor versions verdict differences are expected, and they are
triaged against the tag of the earlier version.

### Configure, build, test, install

```bash
cmake -S . -B build-release -GNinja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_COMPILER=clang-18 -DCMAKE_CXX_COMPILER=clang++-18 -DLLVM_ENABLE_LLD=ON \
  -DMLIR_DIR=<llvm-install>/lib/cmake/mlir \
  -DZ3_ROOT=<z3-install> -DSEA_Z3=<z3-install>/bin/z3 \
  [-DYICES2_ROOT=<yices-install>] [-DBITWUZLA_ROOT=<bitwuzla-install>] \
  -DCMAKE_INSTALL_PREFIX=<prefix>
ninja -C build-release            # build
ninja -C build-release check-sea  # lit: every test must pass
ninja -C build-release install
```

`-DLLVM_ENABLE_LLD=ON` is for Linux. On macOS leave it off: `ld64.lld` is
untested there ([BuildMacOS.md](BuildMacOS.md)).

`just release-check` (`utils/release-check.sh`) runs the release gate:
- a Release build in `build-rc`, which takes its settings from
  `build-release/CMakeCache.txt` when no `-D` arguments are given;
- lit;
- the developer package (`utils/dev-package-check.sh`, about 30 s): the
  build turns on `SEA_INSTALL_DEV`, builds the external example project of
  `test/DevPackage` against it and turns the option off again, so the
  install below has no headers or libraries
  ([Extending sea-mlir from outside](guide/extending.md));
- an install to a temporary prefix, which must hold every tool and
  script of [What is installed](#what-is-installed);
- smoke runs of the installed tools: one sat program with replay and
  prints, one unsat program with `--seam` through the installed
  profile, `sea-reduce-test` on the sat program, the other installed
  scripts (`--help`; a straddle lemma module that `sea-vc` proves), and
  the [certified workflow](#certified-workflow) without the Lean tools
  (`sea-terms` certificate logs checked by `sea-arena-check`, sat and
  unsat; `sea-terms --certify=python`; `sea-qfbv --mode=z3`);
- `bench.py gate smoke` when a benchmark checkout is connected
  ([Benchmarks.md](Benchmarks.md)).

### Release gates

A release candidate passes every gate below. Each one runs from a
sea-mlir checkout. `just release-check` runs lit, the installed smoke test
and, when a benchmark checkout is connected, the benchmark smoke gate. The
other gates are run by hand.

| gate | what it tests | how to run |
|---|---|---|
| lit | the regression suite (includes small fuzz runs) | `ninja -C <build> check-sea`; in `release-check` |
| installed smoke | the install: tools, profiles, shared libraries, replay | `just release-check` |
| developer package | an external driver built against the build tree and an install of the developer package | `just dev-package-check`; in `release-check` |
| fuzz | low-level code: VC vs interpreter, SeaM vs plain, placement | longer runs than lit's: `python3 utils/fuzz-vc.py --sea-vc <bin>/sea-vc --sea-run <bin>/sea-run --sea-opt <bin>/sea-opt --seed <s> -n 500`; `python3 utils/fuzz-seam.py --sea-vc <bin>/sea-vc --seed <s> -n 200 --accesses=<bases\|any\|wide\|cells\|circular\|ptrmem\|addr-forms>` (addr-forms: completeness, the SeaM counters must not depend on the address form); `utils/fuzz-place.py` (each `--agent` / `--help`) |
| vcc gate | the aws-c-common (vcc) suite: expected verdicts, replay | `python3 utils/bench.py gate quick --suite public/vcc` (needs `just bench-connect`) |
| benchmark canary | a few jobs per family (tag `canary`): verdicts and completeness counter bounds (Ackermann constraints / reads) | `just bench-canary` ([Benchmarks.md](Benchmarks.md), counter expectations) |
| benchmark smoke / quick | every connected suite (vcc, firedancer, stellar, nki, crafted) | smoke: `just bench-smoke`, which also runs in `release-check` when `bench/work/` is connected (with `--no-record`); quick: `just bench-gate quick` ([Benchmarks.md](Benchmarks.md)) |

### Publishing a binary release

The Linux tarballs are built locally (`just binary-release OUT --bundle`,
`docker/README.md`), never on GitHub. They are published in three steps,
each on the maintainer's word:

1. Create the GitHub release of the tag `v<version>` as a prerelease with
   both tarballs and their `.sha256` and `.json` files attached at
   creation: `gh release create v<version> --prerelease <files>`. Not in
   the web UI with files attached afterwards: publishing starts the test,
   which would find no files. Keep immutable releases off for the
   repository while assets may still need replacing.
2. Publishing it starts `.github/workflows/release-test.yml`, if the
   tagged commit contains that workflow (GitHub runs the tagged commit's
   copy; otherwise nothing starts). By hand:
   `gh workflow run release-test.yml -f tag=v<version>` (`-f version=`
   for a trial tag whose name is not `v<version>`). On GitHub's
   Ubuntu 24.04 and 26.04 runners it downloads each tarball, checks its
   SHA-256 file, installs the runtime packages below (the bundle also
   `clang-18`; both get `python3`, for the scripts' smoke only, not as a
   standalone requirement), extracts it outside the checkout and runs `docker/smoke/test-tarball.sh`: every tool runs
   (for a tag `v<version>` each reports `(v<version>)` and its `--agent`
   DOCS-WEB link uses that tag; trial tags skip this),
   the `DOCS:` line of `--agent` names the extracted tree, sat with
   replay (z3, Yices, Bitwuzla), unsat through the installed `seam`
   profile, every library resolves inside the tree or the system's
   library directories, no
   source path of the build; for the bundle also C through SeaHorn's
   `sea` to `sea-vc` and SeaHorn's BMC with Yices. The hosted runners
   have many packages preinstalled, so the clean-container smoke of
   `just binary-release` remains the test of the package list.
3. When every job passes, promote the release:
   `gh release edit v<version> --prerelease=false`.

### What is installed

| Path | What |
|---|---|
| `bin/sea-vc`, `bin/sea-run`, `bin/sea-opt`, `bin/sea-reduce` | the tools |
| `bin/sea-seam-export` | exports SeaM terms and rule firings for the Lean conformance checks ([SeamExport.md](SeamExport.md)) |
| `bin/sea-reduce-test` | `utils/reduce-test.py`, the interestingness tests and reduction loop for `sea-reduce` ([Reducer.md](Reducer.md)). It finds the tools next to itself. |
| `bin/sea-gen-straddle-lemmas` | `utils/gen-straddle-lemmas.py`, writes the straddle lemma modules ([Lemmas guide](guide/lemmas.md)) |
| `bin/sea-fuzz-par` | `utils/fuzz-par.py`, runs several `sea-run --fuzz` processes ([Fuzzing](reference/fuzzing.md)) |
| `bin/sea-fuzz-driver` | `utils/fuzz-driver.py`, the reference driver of `sea-run --fuzz-serve` ([Fuzzing](reference/fuzzing.md)) |
| `bin/sea-seam-trail` | `utils/seam-trail.py`, queries the rule trail of `sea-vc --seam-trail` |
| `bin/sea-terms` | the driver of the arena term format: SMT-LIB or term file in, arena rewrite with a certificate log (`--arena-log`), term file / SMT-LIB out, or a solver run ([design/ArenaFormat.md](design/ArenaFormat.md), "Tools") |
| `bin/sea-qfbv` | `utils/sea-qfbv`, the QF_BV driver: `--mode=z3` (`sea-terms` and z3), `--mode=cert` (with the Lean checker and back end) ([design/QfbvDriver.md](design/QfbvDriver.md)) |
| `bin/sea-qfabv` | `utils/sea-qfabv`, the QF_ABV driver (bit-vector arrays): the arrays removed by a checked log, then the path of `sea-qfbv --mode=cert`; needs the Lean tools and `sea-qfbv` next to it ([design/QfbvDriver.md](design/QfbvDriver.md), "QF_ABV") |
| `bin/sea-arena-check` | `utils/arena-check.py`, the Python reference checker of certificate logs ([design/Arena.md](design/Arena.md), "Checkers") |
| `bin/sea-arena-certify` | `utils/arena-certify.py`, checks a certificate log with the Lean checker, `sea-arena-check`, or both |
| `share/sea-mlir/python/` | `arena_arrays.py`, the arrays layer of `sea-arena-check` (a module, not a program) |
| `share/sea-mlir/profiles/` | the example profiles (`sea-vc --config=seam`) |
| `share/doc/sea-mlir/` | `README.md`, `CHANGELOG.md`, `docs/` (this file, the design notes); the `DOCS:` line of every `--agent` guide names this directory |

The following are not installed:
- `sea-expr-eval`, `sea-rewrite-bench` and the `unittests/` drivers: they are test utilities.
- The C++ libraries and headers: there is no released API. A build with
  `-DSEA_INSTALL_DEV=ON` installs them for projects that pin a sea-mlir
  commit ([Extending sea-mlir from outside](guide/extending.md)); release
  builds leave it off.
- The other `utils/` scripts. They are development tools that work in a
  source checkout: `bench.py` (benchmarks), the comparisons of builds,
  lowerings and encodings (`query-diff.py`, `encoding-diff.py`,
  `output-diff.py`, `cover-diff.py`), the fuzzers of sea-mlir itself
  (`fuzz-vc.py`, `fuzz-seam.py`, `fuzz-place.py`), the oracles and gates
  (`check-semantics.py`, `check-straddle-lemmas.py`,
  `arena-obligations.py`, `derive-*.py`) and `run-seahorn-tests.py`.
- The Lean checker of certificate logs (`sea-arena-vcheck`,
  `sea-arena-elab`, `sea-arena-solve`): it is released by sea-arena-lean
  ([Certified workflow](#certified-workflow)).

### Runtime requirements

`sea-run`, `sea-opt` and `sea-reduce` need only the C/C++ runtime, zlib
and zstd. LLVM and MLIR are linked statically. `sea-reduce-test`,
`sea-gen-straddle-lemmas`, `sea-fuzz-par`, `sea-fuzz-driver`,
`sea-seam-trail`, `sea-qfbv`, `sea-qfabv`, `sea-arena-check` and
`sea-arena-certify` are Python 3 scripts that use the standard library only
(`apt-get install python3`; the standalone tarball's requirements leave
it out, so these scripts need it installed separately).

`sea-vc`, `sea-terms` and `sea-seam-export` (which links the VC library
but runs no solver) link the solvers as shared libraries:
- `libz3.so`, with `libgmp` and `libgmpxx`;
- with Bitwuzla, `libbitwuzla*.so` and `libmpfr`;
- with Yices, `libyices.so.2.*` (and `libpoly` if Yices was built with
  MCSAT).

Release binaries include z3, Bitwuzla and Yices. z3 and Bitwuzla are
MIT-licensed. Yices is BSD-3-Clause from 2.8.0 (earlier releases are
GPLv3). GMP and MPFR are LGPL: the binary release tarballs do not include
them (they ship no GPL-family code); Ubuntu supplies them (`libgmp10` is in
the base image; `apt-get install libgmpxx4ldbl libmpfr6`). The release's
Yices is built without MCSAT and links GMP only. A build from source without Yices
(`-DSEA_ENABLE_YICES=OFF`, or Yices not found) rejects `--solver=yices` and
the `--yices-*` options, and `sea-vc --version` prints `yices: not built`.

The installed binaries keep the RUNPATH of the solver directories they were
linked against (`Z3_ROOT`, `BITWUZLA_ROOT`, a non-system `YICES2_ROOT`). An
install therefore runs in place without `LD_LIBRARY_PATH` as long as those
directories exist. To move an install to another machine, either install
the same solver libraries there and set `LD_LIBRARY_PATH`, or configure
with `-DCMAKE_INSTALL_RPATH_USE_LINK_PATH=OFF` and install the solvers
system-wide. To check, run `ldd <prefix>/bin/sea-vc`: no line may say
`not found`. `sea-vc --version` prints the solver versions it loaded.

Release builds against an LLVM built with assertions have assertions on.
`--version` says so (`build: Release, assertions on`).

### Certified workflow

The arena rewriter writes a certificate log of every rewrite; a checker
confirms that the output query is equivalent to the input (or, with
dropped definitions, equisatisfiable) ([design/Arena.md](design/Arena.md),
[design/QfbvDriver.md](design/QfbvDriver.md)). The release installs the
sea-mlir side:
- `sea-terms q.smt2 --rewrite=dag --arena-log=p` writes `p.log`,
  `p.rules.json`, `p.in.terms` and `p.out.terms`; `--certify` checks them
  right away through `sea-arena-certify`. `sea-vc --rewrite-log=p` writes
  the same files for the rewrites of a VC.
- `sea-arena-check p.log --input p.in.terms --output p.out.terms --rules
  p.rules.json`: the Python reference checker (not verified).
- `sea-arena-certify` (same arguments, `--checker=auto|lean|python|both`):
  the Lean checker, the Python one, or both.
- `sea-qfbv q.smt2`: decides a QF_BV query through the rewriter, the Lean
  checker and the Lean SAT back end (`--mode=cert`, the default), or
  through z3 (`--mode=z3`, no Lean tools needed).
- `sea-qfabv q.smt2`: decides a QF_ABV query (one-dimensional arrays of
  bit-vectors): the array rules and the Ackermann reduction with a log the
  Lean checker checks, then the path of `sea-qfbv --mode=cert`. Every
  rewrite and the solve are checked; the SMT-LIB conversion and the
  driver are not verified.

The Lean checker (`sea-arena-vcheck`, `sea-arena-elab`, and
`sea-arena-solve` with CaDiCaL), whose soundness theorems are proved in
Lean, is a separate project with its own binary release; sea-mlir does not
ship it and does not need it: the dependency goes the other way
(sea-arena-lean checks what the arena writes). In sea-mlir, the Lean checker and
`sea-qfbv --mode=cert` are an experiment and validation path, not part of
the production flow. To use them, install the sea-arena-lean binary
release (Linux x86-64) anywhere and name its `bin/`:

```bash
# from github.com/seahorn/sea-arena-lean/releases
sha256sum -c sea-arena-lean-<version>-linux-x86_64.tar.gz.sha256
tar -xzf sea-arena-lean-<version>-linux-x86_64.tar.gz -C <dir>
export SEA_ARENA_LEAN=<dir>/sea-arena-lean-<version>-linux-x86_64/bin
```

The tools take the Lean directory only from `--lean-bin DIR` or, without
it, `SEA_ARENA_LEAN`; never from `PATH` or a directory next to the tools.
Lean has many versions, and the tools must not depend on the one that
happens to be found. The directory used is printed (`lean-bin:` of
`sea-arena-certify`, `certify.lean-bin:` of `sea-terms --certify`,
`lean-bin=` in `sea-qfbv`'s stats line). With no Lean directory,
`sea-terms --certify=auto` and `sea-arena-certify --checker=auto` use the
Python checker; `--checker=lean|both` and `sea-qfbv --mode=cert` are
usage errors that say where to get it.

The sea-mlir tools a tool starts (`sea-qfbv`: `sea-terms`; `sea-terms
--certify`: `sea-arena-certify`; `sea-arena-certify`: `sea-arena-check`)
come from `--bin DIR` (`sea-qfbv` also reads `SEA_BIN`), else next to
the tool's own real path, else the source tree (only for a tool that
runs from one). A tool passes the directories it found to
the tool it starts (`--bin`, `--lean-bin`, the resolved `--checker`), so
the two never choose differently.

## Running

```bash
# verify: sat (counterexample, replayed, with the program's prints) or unsat
sea-vc p.mlir --lower
sea-vc p.mlir --config=seam                 # = --lower --seam (profiles/seam.cfg)
sea-vc p.mlir --lower --format=jsonl | jq -c 'select(.kind=="result")'
sea-vc --agent                              # workflows, exit codes, topics
sea-vc --help                               # the main options and the help pages
sea-vc --help-page=seam                     # one page: the other options of a category

# run the interpreter on given nondet values (site=value)
sea-run p.mlir --input=0=5,1=-1
sea-run p.mlir --missing=zero --print=tree
sea-run p.mlir --fuzz=100000 --seed=1 --fuzz-out=o1   # fuzz: random runs
sea-run --agent                             # workflows, exit codes, topics

# run passes (what sea-vc --lower runs; the module on stdout)
sea-opt p.mlir --sea-vc-lower

# reduce a program while a symptom persists (docs/Reducer.md)
sea-reduce-test reduce --mode verdict-differs \
    --a="--lower" --b="--lower --seam" in.mlir -o small.mlir
```

`sea-vc` reads a program in BMC form: loop-free, one `sea.assert` before
one `sea.halt`, and no critical edges. `--lower` establishes the rest of the
form that the VC needs.

### Output and exit codes

`sea-vc` prints `key: value` lines on stdout. The first line is
`tool.version: sea-mlir <x.y.z> (<git describe>)`. It goes to stderr with
`--smt2`, and under `--format=jsonl` it is a `stat` record with key
`tool.version`. Diagnostics go to stderr. `sea-vc --agent=status` gives the exit codes;
[docs/agents/sea-vc/](agents/sea-vc/index.md) describes every output line and
[Output formats and exit codes](reference/output-formats.md) the jsonl records. In jsonl an object has
one id in every record (`stack.1`, as printed; the VC constant is the
`object` record's `symbol`, `obj.stack.1`), and addresses are numbers. In
short:

| exit | sea-vc |
|---|---|
| 0 | unsat, or sat confirmed by replay: the replayed run fails an assertion, or with `--ptr-companion=check` a split pointer load fails its A-PTRINT guard (`seam.ptrint-violated` / `seam.ptrint-unstored`) |
| 1 | error (bad input, not in BMC form, unsupported op, replay impossible) |
| 2 | sat, but the replay disagrees with the model (a value differs, or the run does not fail the property: `vc.replay-no-failure`): a bug (please report) |
| 3 | unknown (including `--timeout`) |
| 4 | `--seam`: sat that does not replay because the program leaves an object with the model's inputs. A-INB does not hold (A-SEP or A-NULL may not), the answer is inconclusive, and the program has a memory-safety error. |
| 5 | `--seam-check`: an invalid rewrite. A bug, so do not trust the verdict. |
| 6 | `--replay-original`: sat on the lowered program, but the original program does not fail the same assertion on the same inputs: the lowering changed the program (a bug, or a program that depends on placement). |
| 8 | `--max-nodes` / `--max-rss` exceeded (`result: unknown`, `budget: hit`). |

Where a counterexample fails (`sea-vc` after `replay: assert-failed`,
`sea-run` after `status: assert-failed`):

- `assert-op`: the failing `sea.assert`'s own location. When
  `sea-merge-asserts` (part of `--lower`) merged several asserts into one,
  this is the original assert that failed. `at:` shows the same op with
  its whole MLIR location.
- `assert-ctx`: the loop context of the failing assert (`[3,0]`: iteration
  3 of the outer loop, iteration 0 of the inner one), only in a loop. For
  an unrolled program it is on the `replay.original:` line instead.
- `assert-at`: where the failing condition is computed. If the condition
  is computed by an op, this is that op's location. If the condition is a
  chain of `sea.and`, it is the first false conjunct's location. If the
  condition is a constant or a block argument (SeaHorn merges all its
  checks into one `assert false` reached by branches), it is the last
  executed op before the assert with a file location: usually the branch
  of the check that failed. Source locations win over named locations,
  which win over bare positions in the .mlir file, and print ops never
  count. Only the program can name where an `assert false` is reached
  (a reach target, a vacuity point). In a SeaHorn export, the branch into
  the error block carries the failing check's location, and with a single
  failure site the error block takes that location too, so assert-at
  names the check or the reach. The location can still be lost when the
  program has several failure sites and optimization removes all but one
  and folds its branch: assert-at is then the last located op before the
  assert, possibly inside an inlined callee (`verify.c:12:3
  inlined-at=main.c:31:7` for a reach on main.c:33). Harnesses that route
  every failure through one check macro keep a single failure site.
- `assert-path`: up to five recent branches, most recent first. In a
  program with source locations, the path lists only source locations:
  a `sea.cond_br` without one (the exporter left it unlocated, so its
  location is a position in the .mlir file) is shown at its condition's
  definition, else at the last op executed before it in its block, if
  either has a source location; otherwise it is left out, as is an
  unlocated `sea.br` (which decides nothing). A program without source
  locations (a handwritten .mlir) keeps its .mlir positions.

A location shows as
`<file>:<line>:<col> [inlined-at=<file:line:col>[,...]] [name=<name>]`.
The position is first: the source location if the op has one, else the
op's position in the input .mlir file. For an op inlined from a callee
(`loc(callsite(<callee> at <caller>))`, nested for deeper chains), the
position is the innermost one, in the callee, and ` inlined-at=` lists
the call sites, innermost first and the entry function's call last:
`callsite("f.c":3:5 at callsite("g.c":9:2 at "main.c":20:7))` shows as
`f.c:3:5 inlined-at=g.c:9:2,main.c:20:7`. ` name=<name>` follows when the
location has a name, and it is the last field.
For example, an assert with `loc("claim.no-oob")` on line 154 shows as
`p.mlir:154:3 name=claim.no-oob`, and one with
`loc("claim.no-oob"("gather.py":61:4))` shows as
`gather.py:61:4 name=claim.no-oob`. In jsonl, the position, the call
sites and the name are separate fields (`at` / `at_inlined` / `at_name`,
`op` / `op_inlined` / `op_name`; `*_inlined` is an array of
`file:line:col` strings, and the assert path's call sites are in
`path_inlined`, parallel to `path`). Print lines use
`at=<pos> [inlined-at=..] at_name=<name>`. The link that SeaHorn's
exporter can add to every location (`fused<"llvm @f %bb #i">[...]`, its
debugging mode) is never shown as a position or a name; `at:` shows it,
as part of the whole MLIR location.

`sea-run`: 0 when the run ends (with any status but error or
memory-error), 4 on a memory-safety finding (`--defer-memory-errors`), and
1 on an error ([Exit status codes](agents/sea-run/status.md)). `sea-opt`: 0 ok, 1 on a parse, verify or pass failure.
`sea-seam-export`: 0 exported, 1 error (including a construct the format
cannot express), 3 exported with unexpressible rule firings.

## What a verdict rests on

A verdict is conditional. `unsat` means that the assertion holds for every
execution of the program that satisfies the assumptions below. `sea-vc`
reports the assumptions it used. It discharges none of them unless one of
the check jobs below is run.

- **Pointer premises** (`--seam`, on by default under `--seam` as
  `--seam-premises=true`; since 0.2.0, before which the one premise was
  A-INB):
  - A-SEP: in one execution no memory cell is accessed through two
    different objects (pairwise, every pair of accesses).
  - A-NULL: no access of positive width goes through an object of size 0,
    such as null.
  - A-NOWRAP: an access address, base plus offset, does not wrap.

  Each run reports them as `assume.a-sep: seam=<n>`, `assume.a-null:
  seam=<n>` and `assume.a-nowrap: seam=<n>`, the rewrites that rest on each
  (0: the answer does not use it), and `seam.premises: assumed
  accesses=<n> conditions=<m>`. A-INB, "every access stays inside the
  object its pointer came from", implies all three; it is a property, no
  longer an encoding mode. **The premises are not discharged in this
  release.** That needs a separate memory-safety (bounds) check of the
  program, which sea-mlir does not provide yet; a null-dereference check
  alone discharges A-NULL when null is the only object of size 0
  (zero-sized allocations need their own check). A sat that needs an out-of-object access does
  not replay, and `sea-vc` exits 4. `--seam-premises=0` assumes nothing (it
  is slower). `--seam-check-inb-premise` (off) is a partial check that
  SeaM's cross-object decisions used only recorded in-bounds conditions.
- **Static out-of-object accesses** (since 0.2.0): an access whose every
  address alternative lies outside its object is reported (warning
  `vc.seam-out-of-object`, `seam.out-of-object: accesses=<n> object=<a>
  shared=<s> unknown=<u> null=<z> gap=<g>`, by where each lands in the
  placement, pairwise: `shared` is a gap cell that out-of-object accesses
  through two provenances reach) and the premises stay. The check is
  path-insensitive, so the access may sit on a path that never executes.
  An `unsat` with `object`, `shared`, `unknown` or `null` above 0 holds
  only for the executions that reach none of those accesses; if one is
  reached, A-SEP or A-NULL fails and the answer says nothing. `gap`
  accesses keep A-SEP and A-NULL (only A-INB fails). Before 0.2.0 such a run started again without the assumption;
  `--seam-out-of-object=fallback` does that now.
- **Front-end annotations are trusted.** They are named premises of the
  rewrites, not assumptions about the program:
  - ALIGN (`PremAlign`): the `align` of loads, stores, memset and memmove.
    The optional check is `--check-align`, which asserts every promise.
  - GEP promises (`PremPtrIndex`): the inbounds / nusw / nuw flags of
    `sea.ptr.index`, counted as `premise.ptr-index`. The optional check is
    `--check-ptr-index`, a paranoid job that asserts every promise used.
  - LAYOUT (`PremLayout`): the placement of objects (`obj.<k> = <address>`),
    which is a fact of the VC. Placement refuses objects that wrap the
    address space.
- **Bounded memset**: a symbolic-length memset is expanded up to a bound,
  with an explicit assume. It is reported as `assume.memset-bound`.
- **Bounded symbolic allocations**: an allocation of non-constant size is
  placed in `--max-symbolic-size` units (default 4096) with an explicit
  assume that its size fits. It is reported as
  `assume.symbolic-size-bound`; `--symbolic-size=assert` checks it instead
  (`premise.failed`, exit status 4).
- **Dropped memhavocs**: `--lower` of an abstract program removes a
  memhavoc of a fresh object (a no-op). That rests on A-SEP when an access
  of another object, or the memhavoc itself, could reach the object after
  placement; it is reported as `assume.a-sep: drop-fresh-memhavoc=<n>`,
  also without `--seam`; a separate memory-safety check of the program
  would discharge it (sea-mlir has none yet).
- **Null at address 0** (`addr0-is-null`): placement puts null at address
  0, reported as `assume.addr0-is-null: vc`; a fact about the target, not
  discharged.
- **`--ptr-companion=assume`** (off by default) adds the A-PTRINT
  assumption, which is reported.
- `--seam-check` checks each SeaM rewrite against its stated premises with
  the solver (a cross-object firing under the in-bounds conditions of its
  accesses, A-INB, which implies the premises). It finds rewriting bugs. It
  does not discharge a premise.

### Programs exported by SeaHorn: known issues

The following concern only programs that reach sea-mlir through SeaHorn's
front end and exporter. Programs built directly in the sea dialect are not
affected.
- **sea-dsa**: sea-dsa can miss pointer equalities that are only assumed
  at a havoc cut. The memory regions of the exported program can then be
  wrong. This is a soundness hazard of the export path, outside sea-mlir.
- **Unified assumes**: export with `--horn-unify-assumes=false`. Unified
  assumes merge assumptions into the assert, and the check jobs
  (`--check-ptr-index`, `--check-align`) then report spurious failures.
- **Exporter gaps**: some exporters drop or mishandle constructs: large
  initializers, small constant tables, `llvm.cttz` / `llvm.ctlz` and
  `llvm.expect`. Fixes are in SeaHorn. Check the export's warnings.
- **TBAA is trusted**: SeaHorn's shadow-memory analysis uses the C/C++
  type-based alias annotations, so code that writes an object through one
  type and reads it through an unrelated one (a strict-aliasing violation,
  e.g. a mock that mirrors a library type with its own struct) can read a
  stale memory value and make a property vacuously true. The export warns
  `TBAA moved N shadow-memory use(s) past stores`; re-export with
  `--horn-shadow-mem-use-tbaa=false` to check whether a result depends on
  it. Write mocks against the real types.
- **One failure site per harness**: with several `__VERIFIER_error` calls,
  optimization can drop the location of the one that fails, and
  `assert-at` then names the last located operation before it. Route
  every failure through the harness's own check macro.

### Other known issues

- `--timeout` bounds the solver only. VC generation (the lowering,
  encoding and SeaM rewriting) is not bounded by it. Use an external
  `timeout`, and set `--mem-limit=<GB>`: there is no memory cap by default,
  and large exports have reached tens of GB.
- A static out-of-object access (`vc.seam-out-of-object`) can lie on an
  infeasible (unrolled, speculative) path; the report cannot tell. A
  counterexample that leaves its object only into a gap between objects
  keeps A-NULL, and keeps A-SEP unless another provenance reaches the same
  cell (classified `shared`), but is still reported as a memory-safety
  error (exit 4): the replay check is of bounds, not of separation.
- `--ptr-mode=address` can be much slower on code that aligns pointers by
  integer arithmetic.
- With `--solver=yices`, evaluating a model over a long store chain whose
  leaf is a constant memory (`sea.mem.const`) is quadratic inside Yices:
  the replay of a chain of 2000 stores took about 540 s. A constant array
  outside a select (memory equality, `--seam-check` with Yices) is a fatal
  error, not a refusal with a diagnostic.

## Defaults are not tuned

The defaults of `sea-vc` are the conservative ones. They are not a tuned
configuration:
- `--lower` and `--seam` are off. Every application so far passes both.
- These decisions are open:
  - **`--seam-wide`** (off): whether a wide load or store stays one term.
  - **`--widen-memory`** (0): the C applications use 4.
  - **Fat pointers, shadow memory and tracking**: placed today as MLIR
    passes in `--lower`, with the alternative of the memory model.

Each of these needs measurements before it becomes a default. Pass the
options you rely on explicitly, or in a profile of your own, and record
them with your results.

### Experimental options

These options are off (or 0) by default. They are modes kept for
measurement and are not part of the supported configuration:

| option | what |
|---|---|
| `--seam-wide` | wide accesses as one width term (open decision above) |
| `--seam-words=auto\|all`, `--words-check` | initial byte memories re-encoded as 8-byte words |
| `--seam-pull-index` | pull a PTR_INDEX node through its first ite |
| `--seam-resolve-ite-nodes=<N>` | resolve a loaded pointer through an ite of loaded values |
| `--seam-pull-concat=<N>` | resolve a split pointer load through a shared ite |
| `--seam-wide-ite-open` | W-ITE also for undecided ite leaf pairs (open, untuned) |
| `--seam-leaf-split=0` | keep a read at an ite address whole (R-LEAVES off) |
| `--seam-offset-leaves=0` | boundary byte expansion of a width term (--seam-wide) keeps a + k over an ite address (default 8 leaves, untuned) |
| `--seam-leaf-split-partial` | R-LEAVES with undecided leaves: they stay one read at the ite of them (untuned) |
| `--ptr-companion=exact\|check\|assume` | the pointer companion memory (PtrSort S6) |
| `--seam-stride` | R-STRIDE in Store-Map |
| `--seam-check-inb-premise` | the partial in-bounds premise check (above) |
| `--seam-out-of-object=fallback` | a static out-of-object access reruns without the premises (the behaviour before 0.2.0) |
| `--mem=lambda` (+ `--lambda-*`) | SeaHorn's lambda memory encoding (a baseline) |
| `--sink-assumes` | one assume of the path conjunction before the assert (SeaHorn's unified assumes, done exactly in sea-vc); a solver tradeoff: faster or slower depending on solver and seed |
| `--yices-param=k=v`, `--yices-config=k=v`, `--yices-logic=L` | Yices search parameters and context; e.g. `--yices-param=random-seed=N`. Yices times vary widely with the seed: compare medians over several seeds |
| `--eq-audit`, `--ack-dump-pairs`, `--seam-trail`, `--seam-trace`, `--dag-stats`, `--arith-stats` | diagnostics of the encoding (`--arith-stats`: products, divisions and remainders of the query by operand shape and source location; `--ack-dump-pairs` read lines end with the loads' `loc=`) |

The paranoid and check jobs (`--check-align`, `--check-ptr-index`,
`--seam-check`) are off by default because they verify a different
property. Run them as separate jobs.

## Formal foundations

The SeaM pointer semantics and its erasure to bit-vectors are formalized
in Lean in the seam-lean repository
([github.com/agurfinkel/seam-lean](https://github.com/agurfinkel/seam-lean)).
The formalization is not part of this release. The `sea-seam-export` tool
exports SeaM terms for its conformance checks, which are run from seam-lean
(see its documentation): the terms of each register before any rewrite and
in each `sea-vc` configuration (lanes), the same terms after the solver
boundary, and every rule firing with its premise as a witness for the
proved rules. Format and lanes: [SeamExport.md](SeamExport.md).

The SeaM expression layer of `sea-vc` has a Lean model: terms, rewriting
rules, the Ackermann lowering and the solver boundary. MLIR passes are
classified, not proved. The last parity check against that model was at
`067e18ac`, the commit of 0.8.0 before the version change. It classified
each of the 288 rule labels: 57 are excluded from the mapping (mostly
counters and refusals); of the 216 mapped, 137 correspond to a proved
theorem, 51 have a theorem but no conformance replay yet, and 28 are gaps (the theorem differs from the
C++, or rests on a reading that is not proved). 15 rules are not yet in
the model: the 7 `shadow.key-*` rules of pair-keyed shadow memories and
the 8 rules of the `mgen` term of `sea.box.set`. The reachability test of
the load folds, the unrolling and the loop summaries are outside the
model. A rule with a gap, or not in the model, can still be checked per
run with `--seam-check`.

For 0.6.0, only the fold of top-level equalities was checked,
because it was new and on by default:
- a code review of `lib/VC/FoldTopEqs.cpp` and its use in `sea-vc`
  against its obligation: the folded query is equisatisfiable with the
  original, and every model extended by the trail replays on the
  original;
- a re-check of the fix it led to (#163), with unit probes and the fold's
  lit tests;
- `utils/fuzz-seam.py --seam-check` runs in four access modes, with no
  invalid firing.

Not checked against the model for this release:
- the rules added or changed in the 0.4.0 stack (slot placement, the
  Ackermann cells plan and arm separation);
- object segments beyond the export importer;
- the theorem mapping of native `mfill`;
- the classification of the settled result line, `--smt2` and
  `--z3-logic`;
- the opt-in canonical-sum modes.

No known soundness defect is open.

## Reporting a bug

1. Include the version: the `tool.version:` line of the run, or
   `sea-vc --version` (it also gives the LLVM revision and the solver
   versions).
2. Include the exact command line, including every `--config` (the run
   prints `vc.config: <path>` for each), and the exit code.
3. Minimize the input with `sea-reduce-test reduce`
   ([Reducer.md](Reducer.md)). Tie the interestingness test to the
   symptom, for example two configurations that disagree, a diagnostic
   tag, or a result with its exit status. Attach the reduced program.
4. Exit 2 (replay disagrees with the model) and exit 5 (an invalid
   rewrite) are always bugs. So is a crash, or `<pass>.postcondition`.
   Exit 6 (`--replay-original`) is one unless the program depends on
   where placement puts its objects.
