# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
"""A straight-line program with N bounds checks: N byte stores into one
64-byte object, each at its own offset.

  many-checks.py N [relational|bounded]

relational (default): each offset is assumed below a nondet bound n, and n
at most 64: every check holds, and no fold proves it (a range fold has no
bound on the offset itself), so each is a part. bounded: each offset is
assumed below 64, a bound the job's range fold settles every check with."""

import sys

n = int(sys.argv[1]) if len(sys.argv) > 1 else 300
mode = sys.argv[2] if len(sys.argv) > 2 else "relational"
assert mode in ("relational", "bounded")
lines = [
    "!m = !sea.mem<!sea.ptr<64>, i8>",
    "sea.program @many {",
    '  %m0 = sea.mem.nondet "m" [0] : !m',
    "  %c64 = sea.const 64 : i64",
    "  %a = sea.malloc %c64 align 8 [1] : i64 -> !sea.ptr<64>",
    "  %v = sea.const 1 : i8",
    f'  %n = sea.nondet "n" [{n + 2}] : i64',
    "  %nle = sea.icmp ule, %n, %c64 : i64",
    "  sea.assume %nle",
]
bound = "%n" if mode == "relational" else "%c64"
for i in range(n):
    lines += [
        f'  %i{i} = sea.nondet "i{i}" [{i + 2}] : i64',
        f"  %lt{i} = sea.icmp ult, %i{i}, {bound} : i64",
        f"  sea.assume %lt{i}",
        f"  %p{i} = sea.ptr.add %a, %i{i} : !sea.ptr<64>, i64",
        f"  %m{i + 1} = sea.store %m{i}[%p{i}], %v inplace : !m, i8",
    ]
lines += ["  sea.halt", "}"]
print("\n".join(lines))
