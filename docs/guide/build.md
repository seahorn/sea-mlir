# Build and install

sea-mlir 0.13.0 is a research prototype. The text format of the dialect and
the command-line options can change between releases. Linux on x86-64 is
the platform the release gates run on. From 0.6.1 on, sea-mlir also builds
on macOS (arm64) and passes `check-sea` there.

## Install a release

Prebuilt binaries need no build. With Homebrew, on Linux x86-64 (Ubuntu
24.04 or newer) and macOS arm64 (macOS 26 or newer):

```bash
brew tap seahorn/seahorn
brew trust seahorn/seahorn               # Homebrew 7: load the tap's formulae
brew install seahorn/seahorn/sea-mlir    # the sea-mlir tools
brew install seahorn/seahorn/seahorn     # optional: the SeaHorn C front end
```

On Linux x86-64 without Homebrew, download
`sea-mlir-<version>-linux-x86_64.tar.gz` (or the bundle with SeaHorn,
`sea-mlir-bundle-<version>-linux-x86_64.tar.gz`) and its `.sha256` from the
[latest release](https://github.com/seahorn/sea-mlir/releases/latest),
check it with `sha256sum -c`, install the runtime libraries
(`apt-get install libgmpxx4ldbl libmpfr6`; the bundle also needs
`clang-18` and `python3`), unpack it and add its `bin` directory to
`PATH`. There is no macOS tarball.

The rest of this page builds from source.

## Dependencies

| Dependency | Version | Notes |
|---|---|---|
| LLVM and MLIR | the commit in `LLVM_REVISION` (`3ef8b8cd3ba3`) | built with `-DLLVM_ENABLE_PROJECTS=mlir -DLLVM_ENABLE_ASSERTIONS=ON -DLLVM_INSTALL_UTILS=ON`, then installed; other revisions are not supported |
| z3 | pinned to release 5.5.0 (tag `z3-5.5.0`, commit `a73b5d7`); 0.5.0 to 0.8.0 pinned master commits (5.4.2), and 5.3.3 and 4.12.0 were tested up to 0.4.0 | the supported solver |
| Yices 2 | pinned to 2.8.0; 2.6.4 and 2.7.0 were tested up to 0.4.0 | optional secondary solver (`-DSEA_ENABLE_YICES=AUTO\|ON\|OFF`); in release binaries (BSD-3-Clause from 2.8.0) |
| Bitwuzla | pinned to 0.11.1 (at least 0.5); 0.9.1 up to 0.8.0 | optional secondary solver |
| Boost | 1.71 or later, headers only | tested with 1.83 |
| GMP | with `gmpxx` | tested with 6.3 |
| CMake | 3.31 or later | LLVM's minimum (sea-mlir alone needs 3.20) |
| Ninja, a C++17 compiler | | tested with clang 18 and lld |
| lit, FileCheck | from the LLVM install or `pip install lit` | tests only |
| Python 3, PyYAML | | tests, the installed scripts (standard library only), benchmarks (PyYAML) |
| mpmath | `pip install mpmath` | only for the FP exhaustive gate (`just fp-exhaustive`) |

## Configure, build, test, install

Replace the `/path/to/...` paths with your LLVM installation, z3 installation
and chosen install prefix, then run:

```bash
cmake -S . -B build-release -GNinja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_COMPILER=clang-18 -DCMAKE_CXX_COMPILER=clang++-18 -DLLVM_ENABLE_LLD=ON \
  -DMLIR_DIR=/path/to/llvm-install/lib/cmake/mlir \
  -DZ3_ROOT=/path/to/z3-install -DSEA_Z3=/path/to/z3-install/bin/z3 \
  -DCMAKE_INSTALL_PREFIX=/path/to/sea-mlir-install
ninja -C build-release            # build
ninja -C build-release check-sea  # the regression tests; every test must pass
ninja -C build-release install
```

To add optional solvers, append `-DYICES2_ROOT=/path/to/yices-install`
and/or `-DBITWUZLA_ROOT=/path/to/bitwuzla-install` to the CMake command.

`-DSEA_Z3` names the z3 binary that the tests use. Without
`-DBITWUZLA_ROOT`, `--solver=bitwuzla` is an error. Yices is used when
found (`-DSEA_ENABLE_YICES=AUTO`, the default); `ON` requires it and `OFF`
leaves it out. Without it, `--solver=yices` and the `--yices-*` options
are errors and the tests that need it are reported as unsupported.

`-DSEA_EXPENSIVE_CHECKS=ON` (the default for Debug builds, off otherwise)
adds checks of IR handle lifetimes that walk the IR, such as a
fingerprint of the program sea-vc encodes, compared before each VC run
(`include/sea/Support/ExpensiveChecks.h`).

`-DSEA_INSTALL_DEV=ON` (off by default) also installs the headers, the
static libraries and a CMake package, for projects that build their own
drivers over the sea passes
([Extending sea-mlir from outside](extending.md)).

`just docker-build` builds the same in Docker from scratch: LLVM at the
pin, z3, Bitwuzla and Yices at their pins, sea-mlir with `check-sea`
(`docker/README.md`).

## Check the build

```console
$ sea-vc --version
sea-vc (sea-mlir 0.13.0 (...))
  LLVM/MLIR 24.0.0git at 3ef8b8cd3ba3
  build: Release, assertions on
  z3 5.5.0.0
  yices 2.8.0
  bitwuzla 0.11.1
```

The version line names the sea-mlir commit, the LLVM revision and the
solver libraries that were loaded. A Release build against an LLVM built
with assertions keeps assertions on, and `--version` says so; a build with
expensive checks adds `expensive checks on`.

## What is installed

| Path | What |
|---|---|
| `bin/sea-vc` | the verifier: VC generation, solving, counterexample replay |
| `bin/sea-run` | the interpreter, the reference semantics of the dialect |
| `bin/sea-opt` | `mlir-opt` with the sea dialect and its passes |
| `bin/sea-reduce`, `bin/sea-reduce-test` | test-case reduction ([The reducer](../reference/reducer.md)) |
| `bin/sea-gen-straddle-lemmas` | lemma modules for a fact that depends on constants ([Lemmas](lemmas.md#facts-that-depend-on-constants-generated-lemmas)) |
| `bin/sea-fuzz-par`, `bin/sea-fuzz-driver` | several `sea-run --fuzz` processes, and the reference driver of `sea-run --fuzz-serve` ([Fuzzing](../reference/fuzzing.md)) |
| `bin/sea-seam-trail` | queries the SeaM rule trail of `sea-vc --seam-trail` (`--agent`) |
| `bin/sea-seam-export` | SeaM terms as JSON, for the Lean conformance checks ([SeaM export](../reference/seam-export.md)) |
| `share/sea-mlir/profiles/` | example profiles ([Profiles](../reference/profiles.md)) |
| `share/doc/sea-mlir/` | `README.md`, `CHANGELOG.md`, `docs/` |

The C++ libraries and headers are not installed; there is no released
API. The installed scripts above are `utils/` scripts of the source
tree; the other scripts in `utils/` (benchmarks, comparisons of builds,
fuzzers of sea-mlir itself, oracles) are development tools that run from
a source checkout.

## Runtime requirements

`sea-run`, `sea-opt` and `sea-reduce` need only the C and C++ runtime,
zlib and zstd. LLVM and MLIR are linked statically. The installed
scripts (`sea-reduce-test`, `sea-gen-straddle-lemmas`, `sea-fuzz-par`,
`sea-fuzz-driver`, `sea-seam-trail`) need Python 3, standard library only.

`sea-vc` and `sea-seam-export` link the solvers as shared libraries:
`libz3.so` with `libgmp` and `libgmpxx`; with Bitwuzla,
`libbitwuzla*.so` and `libmpfr`; with Yices, `libyices.so.2.*`. The installed binaries
keep the RUNPATH of the solver directories they were linked against, so an
install runs in place without `LD_LIBRARY_PATH` while those directories
exist. To move an install to another machine, install the same solver
libraries there and set `LD_LIBRARY_PATH`, or configure with
`-DCMAKE_INSTALL_RPATH_USE_LINK_PATH=OFF` and install the solvers
system-wide. `ldd <prefix>/bin/sea-vc` must not print `not found`.

## Where programs come from

sea-mlir reads programs in the `sea` dialect. Programs from C come from
SeaHorn: its exporter (`--horn-sea-mlir-export`) compiles a harness to
LLVM bitcode, unrolls loops to a bound, and writes a `sea.program`. The
exporter is part of SeaHorn, not of sea-mlir. Other front ends write the
dialect directly; the [NKI harness](../tutorials/nki.md) traces Python
kernels into it. Small programs are also written by hand, as in the
[next page](getting-started.md).
