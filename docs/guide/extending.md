# Extending sea-mlir from outside

A project outside sea-mlir can add its own passes over sea programs:
abstractions, sea-to-sea rewrites, constructions such as the product
program of an equivalence check. It builds its own driver, an
`mlir-opt`-like tool that registers the sea dialects, the sea passes and
its own passes, against the sea-mlir libraries. The driver writes sea MLIR
text, and the stock `sea-vc` and `sea-run` read it. sea-mlir offers the
headers, the static libraries and a CMake package for this, the developer
package. It offers no plugin loading into its own tools and no C API.

## No API promise: pin a commit

The C++ interfaces of sea-mlir change without notice, as LLVM's do. An
external project pins a sea-mlir commit, as sea-mlir pins an LLVM commit
in `LLVM_REVISION`, and builds sea-mlir at that commit against the LLVM
of its `LLVM_REVISION`. Moving the pin is a change of the external
project, which may need source changes. The package version
(`SeaMLIRConfigVersion.cmake`, the release number) accepts only the same
release number, and many commits share one: the commit pin is what
identifies the code.

## The text boundary

The external driver hands its output to `sea-vc` and `sea-run` of the
pinned commit as text (or bytecode), never as a library call:

```bash
my-opt prog.mlir --my-abstraction --sea-merge-asserts -o abs.mlir
sea-vc abs.mlir --lower
sea-run abs.mlir
```

So the tools that give verdicts and replay counterexamples never link
experimental code: a bug in an external pass changes the program that
`sea-vc` checks, not how it checks it. A verdict of `sea-vc` is about the
program the driver wrote, and a counterexample is a run of that program.
What the verdict says about the original program (an abstraction's
soundness, a product program's relation to its two halves) is the claim
of the external project, which it states and argues for itself.

## Stating assumptions in the program

`sea-vc` reports the assumptions a verdict rests on (`assume.*` lines,
[Reading the output](output.md)); it cannot report what an external pass
assumed in its own code. Put each such fact in the program in a form that
`sea-vc` checks or reports:

- a fact that the program must satisfy: a `sea.assert`. `sea-vc` checks it
  with the other asserts (`--split-asserts` gives each its own answer).
- a fact over integers that the program uses at several places: a
  `sea.lemma` with `sea.apply` at each use ([Lemmas](lemmas.md)). `sea-vc
  --lower` checks the lemma's obligation, and `lemmas:` counts it in the
  output; a job that does not check it reports `assume.lemma-obligations`.
- never a `sea.assume` for a fact the pass relies on but did not check:
  an assume is part of the program, and `sea-vc` reports nothing about
  it. A verdict that rests on it would rest on a hidden assumption
  ([conditional soundness](../agents/rules.md#conditional-soundness)). If a
  fact cannot be stated as an assert or a lemma, the external tool reports
  it next to the verdict itself.

## Build sea-mlir with the developer package

Configure sea-mlir with `-DSEA_INSTALL_DEV=ON` (off by default) in
addition to its usual options ([Build and install](build.md)). The option
adds install rules and a CMake package; the tools built are the same as
without it. The package can be used in two ways:

- from the build tree, without an install:
  `-DSeaMLIR_DIR=<sea-mlir build>/lib/cmake/sea-mlir`;
- installed: `ninja -C <build> install` installs it with the tools, and
  `cmake --install <build> --component sea-dev --prefix <prefix>` installs
  it alone. Then `-DSeaMLIR_DIR=<prefix>/lib/cmake/sea-mlir`.

The package has:

| Path | What |
|---|---|
| `include/sea/` | the headers, the `.td` files and the TableGen output (`*.inc`) |
| `lib/libSea*.a`, `lib/libMLIRSea*.a` | the static libraries (below) |
| `lib/cmake/sea-mlir/` | `SeaMLIRConfig.cmake`, its version file and the exported targets |

The targets are imported as `SeaMLIR::<library>`:

| Library | Contents |
|---|---|
| `SeaSupport` | diagnostics, logs, output records, the assumption ledger |
| `MLIRSea`, `MLIRSeaImp` | the dialects (`sea`, `seaimp`), op semantics (`evalPureOp`) |
| `SeaAnalysis` | the weak topological order |
| `SeaInterp` | the interpreter, input parsing |
| `SeaTransforms` | every sea pass, `sea::registerPasses()` |
| `SeaExpr`, `SeaVC` | the SMT terms, the solver back ends, the VC generator |
| `SeaReduce`, `SeaReduceInterface` | the patterns and passes of `sea-reduce` |

Their dependencies come with them: the MLIR libraries by target name, and
z3, GMP, Yices, Bitwuzla and the Boost headers by the paths the sea-mlir build found (an
install is not relocatable). The drivers themselves (the code in `tools/`)
are not libraries.

## An external project

```cmake
cmake_minimum_required(VERSION 3.20.0)
project(my-ext LANGUAGES CXX C)
set(CMAKE_CXX_STANDARD 17)

find_package(SeaMLIR REQUIRED CONFIG)   # also finds its MLIR
list(APPEND CMAKE_MODULE_PATH "${MLIR_CMAKE_DIR}" "${LLVM_CMAKE_DIR}")
include(TableGen)
include(AddLLVM)
include(AddMLIR)
include(HandleLLVMOptions)              # the compile flags of sea-mlir's libraries
separate_arguments(LLVM_DEFINITIONS_LIST NATIVE_COMMAND ${LLVM_DEFINITIONS})
add_definitions(${LLVM_DEFINITIONS_LIST})
include_directories(${LLVM_INCLUDE_DIRS} ${MLIR_INCLUDE_DIRS})

add_llvm_executable(my-opt my-opt.cpp)
llvm_update_compile_flags(my-opt)
target_link_libraries(my-opt PRIVATE
  SeaMLIR::SeaTransforms SeaMLIR::MLIRSea SeaMLIR::MLIRSeaImp
  MLIROptLib MLIRTransforms)
```

The driver's `main` registers the upstream passes
(`mlir::registerTransformsPasses()`), the sea passes
(`sea::registerPasses()`) and its own, inserts `sea::SeaDialect` and
`sea::imp::SeaImpDialect` into the registry and calls `MlirOptMain`.
Unlike `sea-opt`, a plain `MlirOptMain` driver does not fill in the
input positions of the parsed module (`sea::copyInputPositions`, public in
`SeaInterp`, does it for a driver that wants them).
`test/DevPackage/Inputs/ext` is a complete example: a driver with one pass
of its own, `sea-ext-count-asserts`. `just dev-package-check` turns the
option on in a build directory, builds, builds that example against the
build tree and against an install, with `sea-vc` on its output, and turns
the option off again, also after a failure (about 30 seconds;
`utils/dev-package-check.sh`). `check-sea` runs these tests only in a build
with the option on; `just release-check` runs them on its Release build.

## Fuzzing with your own executor

The developer package also has the fuzz guidance library: a driver can
run the trials of `sea-run --fuzz` with an executor of its own (compiled
code for a fragment of sea) and keep the fuzzer's strategies and report;
the interpreter replays the trials that matter. [Fuzzing with your own
executor](fuzz-executors.md) describes the interface, and
`test/DevPackage/Inputs/fuzz-ext` is a complete example.

## ABI: what must match

The libraries and the external project must be compiled alike. What can
be checked, `find_package(SeaMLIR)` checks; it refuses a mismatch with the
reason (the package is not found):

| Setting | How |
|---|---|
| the MLIR (`MLIR_DIR`) | the same directory as for the sea-mlir build; found there when the project has not found one before |
| LLVM version, `LLVM_ENABLE_ASSERTIONS` | the same as for the sea-mlir build |
| the LLVM commit | the same as for the sea-mlir build, from the LLVM's `llvm/Support/VCSRevision.h`; not checked if the LLVM was built without it (`LLVM_APPEND_VC_REV=OFF`). This catches an LLVM rebuilt at another commit in the same directory. |
| `SEA_EXPENSIVE_CHECKS` | set on the targets: headers have inline code under it (`include/sea/Support/ExpensiveChecks.h`), compiled as in the libraries |
| `WITH_YICES2`, `WITH_BITWUZLA` | set on `SeaMLIR::SeaExpr`, as for its own build |

Recorded in the config, not checked: `SeaMLIR_BUILD_TYPE`,
`SeaMLIR_CXX_COMPILER_ID` and `SeaMLIR_CXX_COMPILER_VERSION`,
`SeaMLIR_LLVM_USE_SANITIZER`, and `SeaMLIR_LLVM_PIN` (the first line of
`LLVM_REVISION`). The build type changes no class layout: `NDEBUG`
follows the LLVM's assertion setting through `HandleLLVMOptions`, which
the project must include, and LLVM's own ABI-relevant checks are fixed by
the LLVM build (`llvm/Config/abi-breaking.h`). Use the compiler and the C++
standard library of the sea-mlir build; a sanitized sea-mlir needs a
driver built with the same `LLVM_USE_SANITIZER`.
