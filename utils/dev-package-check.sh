#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# dev-package-check: the tests of the developer package (docs/guide/extending.md)
# in a build directory, which is left as it was found: SEA_INSTALL_DEV off.
#
#   utils/dev-package-check.sh [BUILD_DIR] [JOBS]
#   just dev-package-check [build=BUILD_DIR]
#
# 1. reconfigure BUILD_DIR (default build) with -DSEA_INSTALL_DEV=ON;
# 2. build it (the option changes no target: nothing to rebuild in a built
#    tree);
# 3. lit test/DevPackage: an external project built against the build tree
#    and against an install, and the refusals of another MLIR (about 30 s;
#    the install copies the static libraries, about 400 MB in a Debug build,
#    removed at the end);
# 4. always, also after a failure: reconfigure with -DSEA_INSTALL_DEV=OFF
#    and remove the package the build tree held (<build>/lib/cmake/sea-mlir).
# Exits with the status of the first failing step. utils/release-check.sh
# runs it on its Release tree before the install.
set -u -o pipefail

SRC="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD="${1:-build}"
JOBS="${2:-8}"
[[ "$BUILD" = /* ]] || BUILD="$PWD/$BUILD"
[[ -f "$BUILD/CMakeCache.txt" ]] || { echo "dev-package-check: no configured build in $BUILD" >&2; exit 1; }

restore() {
  cmake -S "$SRC" -B "$BUILD" -DSEA_INSTALL_DEV=OFF > "$BUILD/dev-package-check.restore.log" 2>&1 \
    || { echo "dev-package-check: reconfiguring $BUILD with SEA_INSTALL_DEV=OFF failed ($BUILD/dev-package-check.restore.log)" >&2; return 1; }
  rm -rf "$BUILD/lib/cmake/sea-mlir"
}
trap 'restore || exit 1' EXIT

cmake -S "$SRC" -B "$BUILD" -DSEA_INSTALL_DEV=ON > "$BUILD/dev-package-check.configure.log" 2>&1 \
  || { tail -20 "$BUILD/dev-package-check.configure.log"; echo "dev-package-check: FAIL configure"; exit 1; }
ninja -C "$BUILD" -j"$JOBS" > "$BUILD/dev-package-check.build.log" 2>&1 \
  || { tail -30 "$BUILD/dev-package-check.build.log"; echo "dev-package-check: FAIL build"; exit 1; }
LIT="$(sed -n 's/^LLVM_EXTERNAL_LIT:[A-Z]*=//p' "$BUILD/CMakeCache.txt")"
[[ -n "$LIT" ]] || LIT=lit
"$LIT" -sv "$BUILD/test/DevPackage" || { echo "dev-package-check: FAIL lit"; exit 1; }
echo "dev-package-check: pass"
