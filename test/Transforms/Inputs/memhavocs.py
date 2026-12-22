# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
"""Prints a sea.program @p of N objects. Each is allocated, havocked, written
and havocked again, then written in one branch of a diamond: the first
memhavoc is a no-op, the second is not."""

import sys

n = int(sys.argv[1])
out = [
    "!m = !sea.mem<!sea.ptr<64>, i8>",
    "sea.program @p {",
    '  %j0 = sea.mem.nondet "m" [0] : !m',
    "  %n = sea.const 8 : i64",
    "  %v = sea.const 1 : i8",
]
for k in range(1, n + 1):
    s = 4 * k
    out += [
        f"  %a{k} = sea.alloca %n align 8 [{s}] : i64 -> !sea.ptr<64>",
        f"  %h{k} = sea.memhavoc %j{k - 1}[%a{k}], %n [{s + 1}] inplace : !m",
        f"  %w{k} = sea.store %h{k}[%a{k}], %v inplace : !m, i8",
        f"  %g{k} = sea.memhavoc %w{k}[%a{k}], %n [{s + 2}] inplace : !m",
        f'  %c{k} = sea.nondet "c" [{s + 3}] : i1',
        f"  sea.cond_br %c{k}, ^t{k}, ^j{k}(%g{k} : !m)",
        f"^t{k}:",
        f"  %u{k} = sea.store %g{k}[%a{k}], %v inplace : !m, i8",
        f"  sea.br ^j{k}(%u{k} : !m)",
        f"^j{k}(%j{k}: !m):",
    ]
out += ["  sea.halt", "}"]
print("\n".join(out))
