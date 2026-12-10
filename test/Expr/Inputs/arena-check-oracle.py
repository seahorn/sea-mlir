# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""Writes the logs and term files of arena-check-oracle.test into a
directory: <name>.log, <name>.in.terms, <name>.out.terms for
  mul2        2x = x + x, class none (valid)
  mul3        3x = x + x, class none (false)
  mul2-eval   2x = x + x, class eval (the class rejects it)
  row         select(store(a, i, v), i) = v, class none (the array axiom)
"""

import json
import os
import sys


def js(o):
    return json.dumps(o, separators=(",", ":"))


def d(i, op, sort, args=(), **kw):
    o = {"t": "d", "id": i, "op": op, "sort": sort}
    o.update(kw)
    o["args"] = list(args)
    return js(o)


def e(i, a, b, rule, cls):
    return js(
        {"t": "e", "id": i, "a": a, "b": b, "rule": rule, "class": cls, "hints": []}
    )


def write(out, name, terms, log, inroot, outroot):
    with open(os.path.join(out, name + ".in.terms"), "w") as f:
        f.write("sea-terms 1\n" + terms + "assert %d\n" % inroot)
    with open(os.path.join(out, name + ".out.terms"), "w") as f:
        f.write("sea-terms 1\n0 true bool\nassert 0\n")
    q = js({"t": "q", "in": [inroot], "out": [outroot]})
    with open(os.path.join(out, name + ".log"), "w") as f:
        f.write("\n".join([js({"t": "arena", "version": 1})] + log + [q]) + "\n")


def main(out):
    for name, k, cls in (
        ("mul2", 2, "none"),
        ("mul3", 3, "none"),
        ("mul2-eval", 2, "eval"),
    ):
        terms = (
            '0 atom bv8 "x"\n1 num bv8 %d\n2 bvmul bv8 0 1\n3 bvadd bv8 0 0\n'
            "4 = bool 2 3\n" % k
        )
        log = [
            d(0, "atom", "bv8", text="x"),
            d(1, "num", "bv8", val=str(k)),
            d(2, "bvmul", "bv8", [0, 1]),
            d(3, "bvadd", "bv8", [0, 0]),
            d(4, "=", "bool", [2, 3]),
            d(5, "true", "bool"),
            e(0, 4, 5, "t.mul", cls),
        ]
        write(out, name, terms, log, 4, 5)
    terms = (
        '0 atom other "a"\n1 atom bv8 "i"\n2 atom bv8 "v"\n'
        '3 app other "store" 0 1 2\n4 app bv8 "select" 3 1\n5 = bool 4 2\n'
    )
    log = [
        d(0, "atom", "other", text="a"),
        d(1, "atom", "bv8", text="i"),
        d(2, "atom", "bv8", text="v"),
        d(3, "store", "other", [0, 1, 2], opaque=True),
        d(4, "select", "bv8", [3, 1], opaque=True),
        d(5, "=", "bool", [4, 2]),
        d(6, "true", "bool"),
        e(0, 5, 6, "row.store-hit", "none"),
    ]
    write(out, "row", terms, log, 5, 6)


if __name__ == "__main__":
    main(sys.argv[1])
