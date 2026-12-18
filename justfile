# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# sea-mlir recipes. Benchmarks live outside this repo (docs/Benchmarks.md):
# `just bench-connect` links / clones them into bench/work/<name>.

set positional-arguments

bench := "python3 utils/bench.py"

# list the recipes
default:
    @just --list

# connect the benchmark repos of bench/sources.yaml (+ bench/sources.local.yaml, $SEA_BENCH_SOURCE_<NAME>) into bench/work/
bench-connect:
    {{bench}} connect

# list the connected suites and families (jobs per tier and expected verdict)
bench-list *sel:
    {{bench}} suites {{sel}}

# gate a tier (smoke | quick | full | hard) with a configuration list (default, default+CFG, CFG; comma-separated); records $SEA_BENCH_HOME/gates/<date>-<commit>.yaml
bench-gate tier="smoke" config="default" *args="":
    {{bench}} gate {{tier}} --config {{config}} {{args}}

# the smoke gate (CI candidate)
bench-smoke *args="":
    {{bench}} gate smoke {{args}}

# the canary gate: a few jobs per family (tag canary), verdicts and counter bounds (docs/Benchmarks.md)
bench-canary *args="":
    {{bench}} gate quick --tag canary {{args}}

# the release gate (docs/Release.md): Release build in BUILD, lit, install to a temp prefix, smoke-run the installed tools, bench smoke gate if connected
release-check build="build-rc" *cmake_args="":
    #!/usr/bin/env bash
    set -euo pipefail
    build="$1"
    shift  # an unset *cmake_args arrives as one empty argument
    if [[ -n "$*" ]]; then
      utils/release-check.sh "$build" -- "$@"
    else
      utils/release-check.sh "$build"
    fi

# the developer package (docs/guide/extending.md): in BUILD, SEA_INSTALL_DEV on, build, lit test/DevPackage (an external project built against the build tree and an install), then the option off again and the build-tree package removed, also after a failure (utils/dev-package-check.sh); about 30 s
dev-package-check build="build":
    utils/dev-package-check.sh {{build}} 8

# the exhaustive floating-point gate (docs/agents/gates.md, "Floating point"): every 16-bit input of the unary f16 / bf16 ops and i16 conversions against z3 and the host, and the z3 proofs of the compare and class encodings; not in check-sea; solvers from BUILD
fp-exhaustive build="build-release" *args="":
    #!/usr/bin/env bash
    set -euo pipefail
    z3=$(sed -n 's/^SEA_Z3:FILEPATH=//p' {{build}}/CMakeCache.txt)
    [ -n "$z3" ] || { echo "SEA_Z3 not set in {{build}}/CMakeCache.txt" >&2; exit 1; }
    opts=()
    # Bitwuzla on every 8th FP line: all of them take 3 times the rest of the job
    if grep -q '^config.bitwuzla = "ON"' {{build}}/test/lit.site.cfg.py; then opts+=(--bitwuzla --bitwuzla-fp-stride 8); fi
    if ! grep -q '^config.yices = "ON"' {{build}}/test/lit.site.cfg.py; then opts+=(--no-yices); fi
    python3 utils/check-semantics.py --exhaustive-fp --sea-run {{build}}/bin/sea-run \
      --sea-expr-eval {{build}}/bin/sea-expr-eval --z3 "$z3" "${opts[@]}" {{args}}
    # the default cases of the semantics tests of check-sea, with every FP case
    # (check-sea runs them with --fp-sample 16)
    sem=(python3 utils/check-semantics.py --sea-run {{build}}/bin/sea-run
      --sea-expr-eval {{build}}/bin/sea-expr-eval --sea-opt {{build}}/bin/sea-opt
      --sea-vc {{build}}/bin/sea-vc --z3 "$z3")
    "${sem[@]}" "${opts[@]}" --fold --seed 1 --random 8
    "${sem[@]}" "${opts[@]}" --arena --seed 2 --random 3

# the lemma split oracle over every lemma module of the tests (utils/check-lemma-split.py; docs/agents/gates.md, "Lemma split oracle"): exit 0 when nothing disagrees and every OPEN and REFUSED outcome is listed, exactly, in test/VC/lemma-split-gate.expected; about 2 minutes, 4 solver jobs; not in check-sea
lemma-split-gate build="build" *args="":
    python3 utils/check-lemma-split.py --sea-bin {{build}}/bin -j 4 --expect test/VC/lemma-split-gate.expected {{args}} $(git grep -l 'sea.lemma @' -- test)

# the documentation site (mkdocs.yml; needs `pip install -r docs/requirements.txt`): build site/ with warnings as errors
docs:
    mkdocs build --strict

# QA corpus coverage: line / branch coverage of each validated pass under test/QA and under check-sea, uncovered branches, per-pattern fire counts (utils/qa-coverage.py; a clang coverage build in build-cov, configured from cmake_args when new)
qa-coverage build="build-cov" lit="" *args="":
    python3 utils/qa-coverage.py --build {{build}} {{ if lit == "" { "" } else { "--lit " + lit } }} {{args}}

# serve the documentation site with live reload on http://127.0.0.1:8000
docs-serve addr="127.0.0.1:8000":
    mkdocs serve --dev-addr {{addr}}

# check the SPDX header of every code and test file (utils/spdx.py; REUSE.toml lists the files without one)
spdx:
    python3 utils/spdx.py --check

# add or repair missing / wrong SPDX headers
spdx-fix:
    python3 utils/spdx.py --fix

# run the checks of .pre-commit-config.yaml (formatting, lint, typos, SPDX, REUSE, privacy) with prek or pre-commit; default: every file
lint *args="--all-files":
    if command -v prek >/dev/null; then prek run {{args}}; else pre-commit run {{args}}; fi

# run the local gates (check-sea, bench-vcc: the bench gate of every connected suite, bench-perf) on the clean HEAD and post them as GitHub commit statuses (utils/attest.py --agent; --dry-run prints them)
attest *args="":
    python3 utils/attest.py {{args}}

# regenerate the committed dialect references docs/reference/dialect.md and seaimp.md from the ODS (needs mlir-tblgen: argument, $MLIR_TBLGEN, the build's LLVM, or PATH)
docs-dialect *tblgen="":
    utils/gen-dialect-doc.sh {{tblgen}}

# how far the LLVM pin (LLVM_REVISION) is behind main: age, and commits behind with --llvm DIR / $LLVM_PROJECT (--fetch, --list) or --network
llvm-drift *args="":
    python3 utils/llvm-drift.py {{args}}

# build the Docker image sea-mlir:dev (docker/README.md): LLVM at the pin, z3 + Bitwuzla + Yices, sea-mlir built and tested (check-sea); -j$SEA_DOCKER_JOBS (8)
docker-build *args="":
    docker build -f docker/Dockerfile --build-arg JOBS=${SEA_DOCKER_JOBS:-8} \
      --build-arg SEA_GIT_DESCRIBE="$(git describe --tags --always --dirty --abbrev=12)" \
      -t sea-mlir:dev {{args}} .

# the Docker build test (sea-mlir-test:yices, the build stage with its build tree): check-sea inside it, then a sat and an unsat smoke run of sea-mlir:dev
docker-check:
    docker build -f docker/Dockerfile --build-arg JOBS=${SEA_DOCKER_JOBS:-8} \
      --build-arg SEA_GIT_DESCRIBE="$(git describe --tags --always --dirty --abbrev=12)" \
      --target sea-mlir -t sea-mlir-test:yices .
    docker run --rm sea-mlir-test:yices sh -c 'ninja -C /sea-mlir-build check-sea && /sea-mlir-build/bin/sea-vc --version'
    docker run --rm -v "$PWD/test:/test:ro" sea-mlir:dev sea-vc /test/VC/print/replay.mlir --lower | grep -E '^(tool.version|result|replay):'
    docker run --rm -v "$PWD/test:/test:ro" sea-mlir:dev sea-vc /test/VC/seam/inb-ok.mlir --config=seam | grep -E '^(result|vc.config):'

# Check all unpublished commits, then push the checked branch (docs/agents/gates.md).
publish branch *args:
    python3 utils/publish.py {{quote(branch)}} {{args}}

# Install the public-remote pre-push guard; refuses to overwrite a different hook.
install-hooks:
    python3 utils/publish.py --install-hook

# Build local release artifacts (docker/README.md).
binary-release output *args:
    python3 docker/release.py {{quote(output)}} {{args}}
