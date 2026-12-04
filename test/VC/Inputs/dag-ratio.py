# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Reads `vc.dag-size:` from three sea-vc outputs: shared K, shared 2K,
# split 2K. Prints growth-linear when shared 2K < 2.5 x shared K, and
# shared-equals-split when shared 2K is within 10% of split 2K.
import re
import sys


def size(path):
    with open(path) as f:
        for line in f:
            m = re.match(r"vc\.dag-size: (\d+)", line)
            if m:
                return int(m.group(1))
    sys.exit(f"no vc.dag-size in {path}")


a, b, s = (size(p) for p in sys.argv[1:4])
print("growth-linear" if b < 2.5 * a else f"growth-superlinear {a} -> {b}")
print("shared-equals-split" if abs(b - s) <= 0.1 * s else f"shared {b} vs split {s}")
