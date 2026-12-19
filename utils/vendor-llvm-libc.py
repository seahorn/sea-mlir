#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""Copy the header-only LLVM libc math functions sea-run needs into
third_party/llvm-libc (docs/design/FpMath.md, M8).

Usage: python3 utils/vendor-llvm-libc.py <llvm-project checkout>

The checkout must be at the commit of LLVM_REVISION (checked). The entry
headers (ENTRIES) and every header they include with a quoted path that
exists under <checkout>/libc, transitively (every #include, also the
conditional ones, so the copy builds on every target), are copied with
their paths; the old copy is removed first. LICENSE.TXT and a
REVISION file go with them. Run it again after a pin bump and commit the
result.
"""

import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DEST = ROOT / "third_party" / "llvm-libc"
# the functions sea-run calls (lib/Dialect/Sea/FpMath.cpp)
ENTRIES = ["shared/math/log.h", "shared/math/logf.h"]
INCLUDE = re.compile(r'^\s*#\s*include\s+"([^"]+)"', re.M)
# headers left out: 32-bit Arm system calls (no target of sea-mlir; their
# register names read as review labels to utils/privacy-check.py)
EXCLUDE = {"src/__support/OSUtil/linux/arm/syscall.h"}


def pinned_commit():
    text = (ROOT / "LLVM_REVISION").read_text()
    m = re.search(r"^commit:\s*([0-9a-f]+)", text, re.M)
    if not m:
        sys.exit("vendor-llvm-libc: no commit line in LLVM_REVISION")
    return m.group(1)


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    llvm = Path(sys.argv[1]).resolve()
    libc = llvm / "libc"
    head = subprocess.run(
        ["git", "-C", str(llvm), "rev-parse", "HEAD"],
        capture_output=True,
        text=True,
        check=True,
    ).stdout.strip()
    want = pinned_commit()
    if head != want:
        sys.exit(f"vendor-llvm-libc: {llvm} is at {head}, LLVM_REVISION wants {want}")
    seen, work = set(), list(ENTRIES)
    while work:
        rel = work.pop()
        if rel in seen or rel in EXCLUDE:
            continue
        seen.add(rel)
        here = (libc / rel).parent
        for inc in INCLUDE.findall((libc / rel).read_text()):
            # a path from the libc root, else relative to the includer
            for cand in (libc / inc, here / inc):
                if cand.is_file():
                    work.append(str(cand.resolve().relative_to(libc)))
                    break
            # neither: a system header written with quotes
    if DEST.exists():
        shutil.rmtree(DEST)
    for rel in sorted(seen):
        out = DEST / rel
        out.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(libc / rel, out)
    shutil.copyfile(llvm / "libc" / "LICENSE.TXT", DEST / "LICENSE.TXT")
    (DEST / "REVISION").write_text(
        f"LLVM libc headers from llvm-project {want} (LLVM_REVISION), copied by\n"
        f"utils/vendor-llvm-libc.py: {len(seen)} headers for "
        + ", ".join(ENTRIES)
        + ".\n"
    )
    print(f"vendor-llvm-libc: {len(seen)} headers -> {DEST.relative_to(ROOT)}")


if __name__ == "__main__":
    main()
