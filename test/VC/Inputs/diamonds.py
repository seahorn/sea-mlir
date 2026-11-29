# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
"""Prints a sea.program @p of N diamonds in a row (a path of 3N + 1 blocks):
y = c_k ? y + 1 : y, N times, then assert y != 0 (sat for N >= 1)."""

import sys

n = int(sys.argv[1])
out = ["sea.program @p {", "  %y0 = sea.const 0 : i8", "  %one = sea.const 1 : i8"]
out.append("  sea.br ^j0(%y0 : i8)")
for k in range(1, n + 1):
    out += [
        f"^j{k - 1}(%y{k - 1}_ : i8):",
        f'  %c{k} = sea.nondet "c" [{k}] : i1',
        f"  sea.cond_br %c{k}, ^t{k}, ^e{k}",
        f"^t{k}:",
        f"  %s{k} = sea.add %y{k - 1}_, %one : i8",
        f"  sea.br ^j{k}(%s{k} : i8)",
        f"^e{k}:",
        f"  sea.br ^j{k}(%y{k - 1}_ : i8)",
    ]
out += [
    f"^j{n}(%y{n}_ : i8):",
    f"  %ok = sea.icmp ne, %y{n}_, %y0 : i8",
    "  sea.assert %ok",
    "  sea.halt",
    "}",
]
print("\n".join(out))
