#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""A log and rule file whose one step needs a binary mk in swapped argument
order (test/Expr/arena-check.test): x, y : bv8, a = bvadd(x, y), and b =
<op>(y, x) the only <op> node; the rule program binds a's arguments to n1,
n2 and builds mk(<op>, n1, n2), so its mk finds b only if <op> matches in
either argument order (the checker's lookup does that for a binary
associative-commutative operator only).

Usage: arena-mk-order.py <op> <out>  (writes <out>.log, <out>.rules.json)
"""

import json
import sys


def main():
    op, out = sys.argv[1], sys.argv[2]
    rules = {
        "machine": 1,
        "rules": [
            {
                "id": 0,
                "name": "t.mk-order",
                "root": "bvadd",
                "class": "lin",
                "kind": "program",
                "code": [
                    {"i": "op", "x": [0], "op": "bvadd"},
                    {"i": "arity", "x": [0], "imm": 2},
                    {"i": "arg", "x": [0, 1], "imm": 0},
                    {"i": "arg", "x": [0, 2], "imm": 1},
                    {
                        "i": "mk",
                        "x": [3],
                        "op": op,
                        "refs": [["n", 1], ["n", 2]],
                        "params": [],
                    },
                    {"i": "result", "x": [3]},
                ],
            }
        ],
    }
    data = (json.dumps(rules, separators=(",", ":")) + "\n").encode()
    h = 0xCBF29CE484222325
    for c in data:
        h = ((h ^ c) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    with open(out + ".rules.json", "wb") as f:
        f.write(data)
    recs = [
        {"t": "arena", "version": 1, "rules": "fnv1a64:%016x" % h},
        {"t": "d", "id": 0, "op": "atom", "sort": "bv8", "text": "x", "args": []},
        {"t": "d", "id": 1, "op": "atom", "sort": "bv8", "text": "y", "args": []},
        {"t": "d", "id": 2, "op": "bvadd", "sort": "bv8", "args": [0, 1]},
        {"t": "d", "id": 3, "op": op, "sort": "bv8", "args": [1, 0]},
        {
            "t": "e",
            "id": 0,
            "a": 2,
            "b": 3,
            "rule": "t.mk-order",
            "rid": 0,
            "class": "lin",
            "bind": [2, 0, 1],
            "adv": [],
            "hints": [],
        },
        {"t": "q", "in": [2], "out": [3]},
    ]
    with open(out + ".log", "w") as f:
        for r in recs:
            f.write(json.dumps(r, separators=(",", ":")) + "\n")


if __name__ == "__main__":
    main()
