# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# -*- Python -*-

import os
import shutil

import lit.formats
from lit.llvm import llvm_config
from lit.llvm.subst import ToolSubst

config.name = "SEA"
config.test_format = lit.formats.ShTest(execute_external=False)
config.suffixes = [".mlir", ".test"]
config.test_source_root = os.path.dirname(__file__)
config.test_exec_root = os.path.join(config.sea_obj_root, "test")
config.excludes = ["Inputs", "CMakeLists.txt", "lit.cfg.py"]

# LLVM_PROFILE_FILE: a coverage build's profiles (utils/qa-coverage.py)
llvm_config.with_system_environment(["HOME", "TMP", "TEMP", "LLVM_PROFILE_FILE"])
# utils/qa-coverage.py's canon.fold events, on its run of test/QA only
# (--param sea_log=... --param sea_log_file=...); never the ambient SEA_LOG
for param, var in (("sea_log", "SEA_LOG"), ("sea_log_file", "SEA_LOG_FILE")):
    if lit_config.params.get(param):
        config.environment[var] = lit_config.params[param]
llvm_config.use_default_substitutions()

sea_tools_dir = os.path.join(config.sea_obj_root, "bin")
# the unittests/ drivers, kept out of bin/
sea_test_bin_dir = os.path.join(config.sea_obj_root, "test-bin")
llvm_config.with_environment("PATH", config.llvm_tools_dir, append_path=True)
llvm_config.add_tool_substitutions(
    [
        "sea-opt",
        "sea-reduce",
        "sea-run",
        "sea-vc",
        "sea-seam-export",
        "sea-expr-eval",
        "sea-rewrite-bench",
        "sea-terms",
    ],
    [sea_tools_dir],
)
# the installed utils/ scripts (bin/sea-<name>, CMakeLists.txt): their
# installed names run the source copies, so tests show the commands the
# docs give (Tools/install-scripts.test checks the installed copies)
llvm_config.add_tool_substitutions(
    [
        ToolSubst(
            "sea-" + name,
            command="python3",
            extra_args=[os.path.join(config.sea_src_root, "utils", name + ".py")],
        )
        for name in (
            "reduce-test",
            "gen-straddle-lemmas",
            "fuzz-par",
            "fuzz-driver",
            "seam-trail",
        )
    ]
)
llvm_config.add_tool_substitutions(
    [
        "sea-expr-rewriter-test",
        "sea-seam-rules-test",
        "sea-bv-rules-test",
        "sea-addr-range-test",
        "sea-log-test",
        "sea-diag-test",
        "sea-timer-test",
        "sea-stats-test",
        "sea-run-mode-test",
        "sea-ack-options-test",
        "sea-option-rules-test",
        "sea-narrow-step-test",
        "sea-check-results-test",
        "sea-solver-factory-test",
        "sea-nary-marshal-test",
        "sea-z3-divrem-test",
        "sea-store-map-test",
        "sea-memops-test",
        "sea-ackermann-test",
        "sea-expr-core-test",
        "sea-expr-api-test",
        "sea-small-arith-test",
        "sea-join-cases-test",
        "sea-int-ranges-test",
        "sea-fp-math-test",
        "sea-diff-decider-test",
        "sea-uf-ackermann-test",
        "sea-fold-top-eqs-test",
        "sea-canonical-sums-test",
        "sea-arena-test",
        "sea-ptr-erase-test",
        "sea-arena-dag-test",
        "sea-arena-solveeqs-test",
        "sea-expensive-checks-test",
        "sea-wto-test",
        "sea-lcssa-test",
        "sea-unroll-ctx-test",
        "sea-inline-loops-test",
        "sea-inline-calls-test",
        "sea-inline-procs-test",
        "sea-summarize-loops-test",
        "sea-loop-effect-test",
        "sea-loop-pair-test",
        "sea-loop-pair2-test",
        "sea-loop-effect2-test",
        "sea-lift-loops-test",
        "sea-promote-allocas-test",
        "sea-block-order-test",
        "sea-fuzz-map-test",
        "sea-fuzz-trace-test",
        "sea-fuzz-executor-test",
    ],
    [sea_test_bin_dir],
)

# Every feature that depends on the build or the host is added through
# build_feature(): it records the name in BUILD_FEATURES, and a test that
# needs a feature this build lacks is not collected (below), so a good run
# reports passes only. Do not call config.available_features.add() for such
# a feature directly (Tools/lit-build-features.test checks this file).
BUILD_FEATURES = set()


def build_feature(name, present=True):
    BUILD_FEATURES.add(name)
    if present:
        config.available_features.add(name)


# A sanitized build (-DLLVM_USE_SANITIZER=..., docs/agents/gates.md): the
# features asan / ubsan. Tests that set RLIMIT_AS cannot run under ASan
# (UNSUPPORTED: asan). The build runs against an uninstrumented LLVM / MLIR:
# BumpPtrAllocator is inline, the instrumented copies poison a fresh slab and
# the library's copies hand out memory from it without unpoisoning it, so
# every run would stop on a false use-after-poison. allow_user_poisoning=0
# ignores manual poisoning (heap, stack and global errors are still
# reported, overflows inside BumpPtrAllocator memory are not); appended to
# the caller's ASAN_OPTIONS, which lit passes through.
_sanitizers = {
    s.strip().lower() for s in getattr(config, "llvm_use_sanitizer", "").split(";")
}
build_feature("asan", "address" in _sanitizers)
build_feature("ubsan", "undefined" in _sanitizers)
if "address" in _sanitizers:
    llvm_config.with_environment(
        "ASAN_OPTIONS", "allow_user_poisoning=0", append_path=True
    )


config.substitutions.append(("%sea_src_root", config.sea_src_root))
config.substitutions.append(("%python", "python3"))
# %bare_path: a PATH with the system directories and python3's own (a
# Homebrew build environment has no /usr/bin/python3), and no sea tools
_python3 = shutil.which("python3")
_bare = ["/usr/bin", "/bin"]
if _python3 and os.path.dirname(_python3) not in _bare:
    _bare.insert(0, os.path.dirname(_python3))
config.substitutions.append(("%bare_path", ":".join(_bare)))
# %timeout <s> <cmd>: a wall-clock bound, coreutils timeout (gtimeout from
# Homebrew coreutils on macOS); tests that use it REQUIRES: timeout
_timeout = shutil.which("timeout") or shutil.which("gtimeout")
build_feature("timeout", bool(_timeout))
if _timeout:
    config.substitutions.append(("%timeout", _timeout))
config.substitutions.append(("%sea_vc", os.path.join(sea_tools_dir, "sea-vc")))
config.substitutions.append(("%sea_bin", sea_tools_dir))
config.substitutions.append(("%sea_obj_root", config.sea_obj_root))
# %cmake: the cmake that configured this build (Tools/install-scripts.test)
config.substitutions.append(("%cmake", config.cmake))

# Optimized builds without debug info or coverage: their binaries hold no
# source path (Tools/no-source-paths.test). Debug and RelWithDebInfo keep
# __FILE__ / debug info; so does a Release build with -g (the profiling
# build), and coverage mapping records file names (utils/qa-coverage.py).
_flags = getattr(config, "sea_cxx_flags", "").split()
build_feature(
    "release-build",
    getattr(config, "sea_build_type", "").lower() in ("release", "minsizerel")
    and not any(f.startswith("-g") or f == "-fcoverage-mapping" for f in _flags),
)

build_feature("z3", bool(config.z3) and not config.z3.endswith("NOTFOUND"))
if "z3" in config.available_features:
    config.substitutions.append(("%z3", config.z3))

# The Bitwuzla backend is optional (BITWUZLA_ROOT at configure time).
build_feature("bitwuzla", config.bitwuzla == "ON")

build_feature("yices", config.yices == "ON")

# sea-vc --max-rss reads the resident size from /proc (Linux); elsewhere it
# is an error (vc.rss-budget-unsupported)
build_feature("proc-rss", os.path.exists("/proc/self/statm"))

# sea-vc --mem-limit sets RLIMIT_AS, which Linux enforces (macOS refuses a
# finite one: vc.mem-limit-unenforced)
build_feature("rlimit-as", os.uname().sysname == "Linux")

# The command-line solvers of those installs (reading a --smt2 query):
# yices-smt2 in YICES2_ROOT/bin, bitwuzla in BITWUZLA_ROOT/bin.
for feature, subst, path in (
    ("yices-bin", "%yices_smt2", config.yices_smt2),
    ("bitwuzla-bin", "%bitwuzla", config.bitwuzla_bin),
):
    found = bool(path) and not path.endswith("NOTFOUND") and not path.startswith("@")
    build_feature(feature, found)
    if found:
        config.substitutions.append((subst, path))

# The Lean checker of arena certificates: SEA_ARENA_LEAN (test time, else
# configure time) names its bin directory. utils/arena-certify.py checks
# a certificate: %arena_certify runs the Python checker, or both checkers
# (differential: their verdicts must agree) when the feature arena-lean is
# present. The variable reaches the tests only then.
_lean = os.environ.get("SEA_ARENA_LEAN") or getattr(config, "arena_lean", "")
_lean_ok = bool(_lean) and all(
    os.access(os.path.join(_lean, exe), os.X_OK)
    for exe in ("sea-arena-elab", "sea-arena-vcheck")
)
build_feature("arena-lean", _lean_ok)
if _lean_ok:
    config.environment["SEA_ARENA_LEAN"] = _lean
    # the directory itself (Tools/install-arena.test passes it as
    # --lean-bin, its %{env} unsets the variable)
    config.substitutions.append(("%arena_lean_bin", _lean))
config.substitutions.append(
    (
        "%arena_certify",
        "python3 %s --checker=%s"
        % (
            os.path.join(config.sea_src_root, "utils", "arena-certify.py"),
            "both" if _lean_ok else "python",
        ),
    )
)

# Disabled tests carry `REQUIRES: disabled-test` and show up as UNSUPPORTED.
# `lit --param run_disabled=1` runs them anyway (to see if they pass again).
if lit_config.params.get("run_disabled"):
    config.available_features.add("disabled-test")

# The source tree is a git checkout (utils/spdx.py lists its files with git).
build_feature(
    "sea-git-tree",
    os.path.exists(os.path.join(config.sea_src_root, ".git"))
    and bool(shutil.which("git")),
)

# The developer package (-DSEA_INSTALL_DEV=ON, docs/guide/extending.md):
# test/DevPackage configures and builds an external project against it
# (about 30 s), only in builds that enable it. %dev_ext_cmake: cmake with
# this build's generator, compilers and build type.
build_feature("dev-package", config.sea_install_dev.upper() in ("ON", "1", "TRUE"))
_ext = [
    config.cmake,
    "-G",
    '"%s"' % config.cmake_generator,
    "-DCMAKE_MAKE_PROGRAM=" + config.cmake_make_program,
    "-DCMAKE_BUILD_TYPE=" + config.sea_build_type,
    "-DCMAKE_C_COMPILER=" + config.cmake_c_compiler,
    "-DCMAKE_CXX_COMPILER=" + config.cmake_cxx_compiler,
    "-DLLVM_ENABLE_LLD=" + (config.llvm_enable_lld or "OFF"),
]
if config.cmake_cxx_compiler_launcher:
    _ext.append("-DCMAKE_CXX_COMPILER_LAUNCHER=" + config.cmake_cxx_compiler_launcher)
config.substitutions.append(("%dev_ext_cmake", " ".join(_ext)))

# jq is on PATH (tests of the jq one-liners the --agent guides show).
build_feature("jq", bool(shutil.which("jq")))

# A test that this build cannot run (a solver it was built without, or the
# build without one: `UNSUPPORTED: yices`) is not collected at all, so a good
# run reports passes only. Only the features of build_feature() count here;
# `REQUIRES: disabled-test` still shows as UNSUPPORTED, on purpose. lit
# excludes by file name, so a name used twice is left to lit.


def _not_for_this_build(path):
    with open(path, errors="replace") as f:
        for line in f:
            for key, wanted in (("REQUIRES:", True), ("UNSUPPORTED:", False)):
                _, sep, rest = line.partition(key)
                if not sep:
                    continue
                names = {n.strip() for n in rest.split(",")}
                if not names <= BUILD_FEATURES:
                    continue  # an expression, or not a build feature
                have = names <= config.available_features
                hit = names & config.available_features
                if (wanted and not have) or (not wanted and hit):
                    return True
    return False


def _excluded_for_this_build(root):
    seen, skip = {}, set()
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames[:] = [d for d in dirnames if d not in config.excludes]
        for name in filenames:
            if os.path.splitext(name)[1] not in config.suffixes:
                continue
            seen[name] = seen.get(name, 0) + 1
            if _not_for_this_build(os.path.join(dirpath, name)):
                skip.add(name)
    return sorted(n for n in skip if seen[n] == 1)


config.excludes += _excluded_for_this_build(config.test_source_root)
