# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Prints `<key> equal <value>` for each stat key given after `--`, when the
# two sea-vc outputs have the same value, else `<key> differs <a> <b>`.
# Usage: stat-equal.py a.out b.out -- vc.dag-size vc.ackermann-constraints
import re
import sys


def stats(path):
    out = {}
    with open(path) as f:
        for line in f:
            m = re.match(r"([\w.-]+): (\S+)", line)
            if m and m.group(1) not in out:
                out[m.group(1)] = m.group(2)
    return out


a, b = stats(sys.argv[1]), stats(sys.argv[2])
for key in sys.argv[sys.argv.index("--") + 1 :]:
    va, vb = a.get(key), b.get(key)
    print(
        f"{key} equal {va}"
        if va == vb and va is not None
        else f"{key} differs {va} {vb}"
    )
