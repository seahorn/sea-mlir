# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
"""A straight-line program with N bounds checks that stay after the
optimize stages: N byte stores into one 64-byte object, each at an offset
read from memory and assumed below 64 (no fold proves the check)."""

import sys

n = int(sys.argv[1]) if len(sys.argv) > 1 else 300
lines = [
    "!m = !sea.mem<!sea.ptr<64>, i8>",
    "sea.program @many {",
    '  %m0 = sea.mem.nondet "m" [0] : !m',
    "  %c64 = sea.const 64 : i64",
    "  %a = sea.malloc %c64 align 8 [1] : i64 -> !sea.ptr<64>",
    "  %v = sea.const 1 : i8",
]
for i in range(n):
    lines += [
        f'  %i{i} = sea.nondet "i{i}" [{i + 2}] : i64',
        f"  %lt{i} = sea.icmp ult, %i{i}, %c64 : i64",
        f"  sea.assume %lt{i}",
        f"  %p{i} = sea.ptr.add %a, %i{i} : !sea.ptr<64>, i64",
        f"  %m{i + 1} = sea.store %m{i}[%p{i}], %v inplace : !m, i8",
    ]
lines += ["  sea.halt", "}"]
print("\n".join(lines))
