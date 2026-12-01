# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
"""Prints a sea.program @p of N nested loops (2N + 2 blocks): head h_k
branches into loop k + 1 (the innermost into its body) or to l_k, which
continues loop k - 1 (l_1: the exit)."""

import sys

n = int(sys.argv[1])
out = ["sea.program @p {", "  sea.br ^h1"]
for k in range(1, n + 1):
    inner = f"^h{k + 1}" if k < n else "^body"
    out += [
        f"^h{k}:",
        f'  %c{k} = sea.nondet "c" [{k}] : i1',
        f"  sea.cond_br %c{k}, {inner}, ^l{k}",
    ]
out += ["^body:", f"  sea.br ^h{n}"]
for k in range(n, 1, -1):
    out += [f"^l{k}:", f"  sea.br ^h{k - 1}"]
out += ["^l1:", "  sea.halt", "}"]
print("\n".join(out))
