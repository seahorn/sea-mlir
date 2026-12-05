# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
"""A program with one Mem-SSA chain of n stores (long-mem-chain.test)."""

import sys

n = int(sys.argv[1])
out = [
    "!m = !sea.mem<!sea.ptr<64>, i8>",
    "sea.program @chain {",
    '  %m0 = sea.mem.nondet "m" [0] : !m',
    "  %c8 = sea.const 8 : i64",
    "  %p = sea.alloca %c8 align 8 [1] : i64 -> !sea.ptr<64>",
    "  %v = sea.const 1 : i8",
]
for k in range(n):
    out.append(f"  %m{k + 1} = sea.store %m{k}[%p], %v inplace : !m, i8")
out += [f"  %x = sea.load %m{n}[%p] : !m -> i8", "  sea.halt", "}"]
print("\n".join(out))
