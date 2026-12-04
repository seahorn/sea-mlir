# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Prints dag-near when the vc.dag-size of the first sea-vc output is within
# the given fraction of the second's, else `dag-far <a> <b>`.
# Usage: dag-near.py a.out b.out 0.05
import re
import sys


def size(path):
    with open(path) as f:
        for line in f:
            m = re.match(r"vc\.dag-size: (\d+)", line)
            if m:
                return int(m.group(1))
    sys.exit(f"no vc.dag-size in {path}")


a, b, tol = size(sys.argv[1]), size(sys.argv[2]), float(sys.argv[3])
print("dag-near" if abs(a - b) <= tol * b else f"dag-far {a} {b}")
