# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""Writes the logs and term files of arena-check-arrays.test into a
directory: <name>.log, <name>.in.terms, <name>.out.terms. Each case is an
input term file, the nodes its steps define, its e steps and the output
term file; the log defines the input's nodes itself. The header has
version 2 with "layers":["bv","arrays"] (and the term files `sea-terms 2
bv arrays`) unless the case says otherwise."""

import json
import os
import shlex
import sys


def js(o):
    return json.dumps(o, separators=(",", ":"))


def d_of(line):
    """The d step of a term line (atom, num, app, or an operator)."""
    w = shlex.split(line)
    i, op, sort, rest = int(w[0]), w[1], w[2], w[3:]
    o = {"t": "d", "id": i, "op": op, "sort": sort}
    if op == "atom":
        o["text"], rest = rest[0], []
    elif op == "num":
        o["val"], rest = rest[0], []
    elif op == "app":
        o["op"], o["opaque"], rest = rest[0], True, rest[1:]
    o["args"] = [int(a) for a in rest]
    return js(o)


A = "array<bv8,bv8>"
M = '0 atom %s "m"\n1 atom bv8 "i"\n2 atom bv8 "v"\n3 atom bv8 "j"\n' % A
ARR = ["arrays"]


def case(inp, new, steps, root, out, ext=ARR, fext=ARR):
    return (inp, new, steps, root, out, ext, fext)


# facts stated before the e steps: name -> [(fact id, atom, a, b, ints)];
# an e step (a, b, rule, class, hints) cites them
FACTS = {}


CASES = {
    # select(const-array(7), i) = 7
    "select-const": case(
        M + "4 num bv8 7\n5 const-array %s 4\n6 select bv8 5 1\n7 = bool 6 2\n" % A,
        "",
        [(6, 4, "row.const-array", "array")],
        7,
        '0 num bv8 7\n1 atom bv8 "v"\n2 = bool 0 1\n',
    ),
    # select(store(m, i, v), i) = v
    "hit": case(
        M + "4 store %s 0 1 2\n5 select bv8 4 1\n6 = bool 5 3\n" % A,
        "",
        [(5, 2, "arr.select-hit", "array")],
        6,
        '0 atom bv8 "v"\n1 atom bv8 "j"\n2 = bool 0 1\n',
    ),
    # i + 1 and 1 + i: one index by the linear difference
    "hit-lin": case(
        M
        + "4 num bv8 1\n5 bvadd bv8 1 4\n6 bvadd bv8 4 1\n"
        + "7 store %s 0 5 2\n8 select bv8 7 6\n9 = bool 8 3\n" % A,
        "",
        [(8, 2, "arr.select-hit", "array")],
        9,
        '0 atom bv8 "v"\n1 atom bv8 "j"\n2 = bool 0 1\n',
    ),
    # store at 1, read at 2: skip
    "skip": case(
        M
        + "4 num bv8 1\n5 num bv8 2\n6 store %s 0 4 2\n" % A
        + "7 select bv8 6 5\n8 = bool 7 3\n",
        "9 select bv8 0 5\n",
        [(7, 9, "arr.select-skip", "array")],
        8,
        '0 atom %s "m"\n1 num bv8 2\n2 select bv8 0 1\n3 atom bv8 "j"\n'
        "4 = bool 2 3\n" % A,
    ),
    # stores at i and i + 1, read at i + 2: two skips in one step
    "skip-chain": case(
        M
        + "4 num bv8 1\n5 bvadd bv8 1 4\n6 num bv8 2\n7 bvadd bv8 1 6\n"
        + "8 store %s 0 1 2\n9 store %s 8 5 2\n" % (A, A)
        + "10 select bv8 9 7\n11 = bool 10 3\n",
        "12 select bv8 0 7\n",
        [(10, 12, "arr.select-skip", "array")],
        11,
        '0 atom %s "m"\n1 atom bv8 "i"\n2 num bv8 2\n3 bvadd bv8 1 2\n'
        '4 select bv8 0 3\n5 atom bv8 "j"\n6 = bool 4 5\n' % A,
    ),
    # an undecided read: select(store(m, i, v), j) = ite(i = j, v, select(m, j))
    "store-ite": case(
        M + "4 store %s 0 1 2\n5 select bv8 4 3\n6 = bool 5 2\n" % A,
        "7 = bool 1 3\n8 select bv8 0 3\n9 ite bv8 7 2 8\n",
        [(5, 9, "arr.select-store-ite", "array")],
        6,
        '0 atom bv8 "i"\n1 atom bv8 "j"\n2 = bool 0 1\n3 atom bv8 "v"\n'
        '4 atom %s "m"\n5 select bv8 4 1\n6 ite bv8 2 3 5\n7 = bool 6 3\n' % A,
    ),
    # select(ite(c, m, n), j) = ite(c, select(m, j), select(n, j))
    "select-ite": case(
        M
        + '4 atom bool "c"\n5 atom %s "n"\n6 ite %s 4 0 5\n' % (A, A)
        + "7 select bv8 6 3\n8 = bool 7 2\n",
        "9 select bv8 0 3\n10 select bv8 5 3\n11 ite bv8 4 9 10\n",
        [(7, 11, "arr.select-ite", "array")],
        8,
        '0 atom bool "c"\n1 atom %s "m"\n2 atom bv8 "j"\n3 select bv8 1 2\n'
        '4 atom %s "n"\n5 select bv8 4 2\n6 ite bv8 0 3 5\n7 atom bv8 "v"\n'
        "8 = bool 6 7\n" % (A, A),
    ),
    # store(store(m, i, v), i, j) = store(m, i, j)
    "overwrite": case(
        M
        + "4 store %s 0 1 2\n5 store %s 4 1 3\n" % (A, A)
        + "6 select bv8 5 3\n7 = bool 6 2\n",
        "8 store %s 0 1 3\n" % A,
        [(5, 8, "arr.store-overwrite", "array")],
        7,
        '0 atom %s "m"\n1 atom bv8 "i"\n2 atom bv8 "j"\n3 store %s 0 1 2\n'
        '4 select bv8 3 2\n5 atom bv8 "v"\n6 = bool 4 5\n' % (A, A),
    ),
    # store(store(store(m, i, v), i + 1, j), i, j)
    #   = store(store(m, i + 1, j), i, j)
    "squash": case(
        M
        + "4 num bv8 1\n5 bvadd bv8 1 4\n"
        + "6 store %s 0 1 2\n7 store %s 6 5 3\n8 store %s 7 1 3\n" % (A, A, A)
        + "9 select bv8 8 3\n10 = bool 9 2\n",
        "11 store %s 0 5 3\n12 store %s 11 1 3\n" % (A, A),
        [(8, 12, "arr.store-squash", "array")],
        10,
        '0 atom %s "m"\n1 atom bv8 "i"\n2 num bv8 1\n3 bvadd bv8 1 2\n'
        '4 atom bv8 "j"\n5 store %s 0 3 4\n6 store %s 5 1 4\n'
        '7 select bv8 6 4\n8 atom bv8 "v"\n9 = bool 7 8\n' % (A, A, A),
    ),
    # store(const-array(v), i, v) = const-array(v)
    "store-const": case(
        M
        + "4 const-array %s 2\n5 store %s 4 1 2\n" % (A, A)
        + "6 select bv8 5 3\n7 = bool 6 2\n",
        "",
        [(5, 4, "arr.store-const-same", "array")],
        7,
        '0 atom bv8 "v"\n1 const-array %s 0\n2 atom bv8 "j"\n'
        "3 select bv8 1 2\n4 = bool 3 0\n" % A,
    ),
    # store(m, i, select(m, i)) = m
    "store-self": case(
        M
        + "4 select bv8 0 1\n5 store %s 0 1 4\n" % A
        + "6 select bv8 5 3\n7 = bool 6 2\n",
        "",
        [(5, 0, "arr.store-self", "array")],
        7,
        '0 atom %s "m"\n1 atom bv8 "j"\n2 select bv8 0 1\n3 atom bv8 "v"\n'
        "4 = bool 2 3\n" % A,
    ),
    # ite(c, m, m) = m
    "ite-same": case(
        M
        + '4 atom bool "c"\n5 ite %s 4 0 0\n' % A
        + "6 select bv8 5 3\n7 = bool 6 2\n",
        "",
        [(5, 0, "ite.same", "array")],
        7,
        '0 atom %s "m"\n1 atom bv8 "j"\n2 select bv8 0 1\n3 atom bv8 "v"\n'
        "4 = bool 2 3\n" % A,
    ),
    # const-array(v) = const-array(j) is v = j
    "const-eq": case(
        M + "4 const-array %s 2\n5 const-array %s 3\n6 = bool 4 5\n" % (A, A),
        "7 = bool 2 3\n",
        [(6, 7, "arr.const-eq", "array")],
        7,
        '0 atom bv8 "v"\n1 atom bv8 "j"\n2 = bool 0 1\n',
    ),
    # a pointer index: a store at p + 1, a read at p (ptr-erasure: p + 1 != p)
    "ptr-skip": case(
        M
        + '4 atom bv8 "p"\n5 atom other "1"\n6 atom other "0"\n'
        + '7 app bv8 "ptr-index" 4 5 6\n8 store %s 0 7 2\n' % A
        + "9 select bv8 8 4\n10 = bool 9 3\n",
        "11 select bv8 0 4\n",
        [(9, 11, "arr.select-skip", "array")],
        10,
        '0 atom %s "m"\n1 atom bv8 "p"\n2 select bv8 0 1\n3 atom bv8 "j"\n'
        "4 = bool 2 3\n" % A,
        ext=["ptr-erasure", "arrays"],
        fext=["ptr-erasure", "arrays"],
    ),
}
# attacks: a skip whose indices are not decided apart, a hit at distinct
# indices, a squash over an undecided store, wrong sorts and widths
CASES["bad-skip"] = case(
    M + "4 store %s 0 1 2\n5 select bv8 4 3\n6 = bool 5 2\n" % A,
    "7 select bv8 0 3\n",
    [(5, 7, "arr.select-skip", "array")],
    6,
    '0 atom %s "m"\n1 atom bv8 "j"\n2 select bv8 0 1\n3 atom bv8 "v"\n'
    "4 = bool 2 3\n" % A,
)
CASES["bad-hit"] = case(
    M
    + "4 num bv8 1\n5 num bv8 2\n6 store %s 0 4 2\n" % A
    + "7 select bv8 6 5\n8 = bool 7 3\n",
    "",
    [(7, 2, "arr.select-hit", "array")],
    8,
    '0 atom bv8 "v"\n1 atom bv8 "j"\n2 = bool 0 1\n',
)
CASES["bad-squash"] = case(
    M
    + "4 store %s 0 1 2\n5 store %s 4 3 2\n6 store %s 5 1 3\n" % (A, A, A)
    + "7 select bv8 6 3\n8 = bool 7 2\n",
    "9 store %s 0 3 2\n10 store %s 9 1 3\n" % (A, A),
    [(6, 10, "arr.store-squash", "array")],
    8,
    '0 atom %s "m"\n1 atom bv8 "j"\n2 atom bv8 "v"\n3 store %s 0 1 2\n'
    '4 atom bv8 "i"\n5 store %s 3 4 1\n6 select bv8 5 1\n7 = bool 6 2\n' % (A, A, A),
)
# store of another array's read: store(m, i, select(n, i)) is not m
CASES["self-other"] = case(
    M
    + '4 atom %s "n"\n5 select bv8 4 1\n6 store %s 0 1 5\n' % (A, A)
    + "7 select bv8 6 3\n8 = bool 7 2\n",
    "",
    [(6, 0, "arr.store-self", "array")],
    8,
    '0 atom %s "m"\n1 atom bv8 "j"\n2 select bv8 0 1\n3 atom bv8 "v"\n'
    "4 = bool 2 3\n" % A,
)
# a squash that reorders the stores in between
CASES["squash-reorder"] = case(
    M
    + "4 num bv8 1\n5 bvadd bv8 1 4\n6 num bv8 2\n7 bvadd bv8 1 6\n"
    + "8 store %s 0 1 2\n9 store %s 8 5 3\n10 store %s 9 7 2\n" % (A, A, A)
    + "11 store %s 10 1 3\n12 select bv8 11 3\n13 = bool 12 2\n" % A,
    "14 store %s 0 7 2\n15 store %s 14 5 3\n16 store %s 15 1 3\n" % (A, A, A),
    [(11, 16, "arr.store-squash", "array")],
    13,
    "0 true bool\n",
)
# ite(false, m, n) = m
CASES["ite-wrongarm"] = case(
    M
    + '4 false bool\n5 atom %s "n"\n6 ite %s 4 0 5\n' % (A, A)
    + "7 select bv8 6 3\n8 = bool 7 2\n",
    "",
    [(6, 0, "ite.false", "array")],
    8,
    "0 true bool\n",
)
# const-array(v) = const-array(j) is not true
CASES["consteq-true"] = case(
    M
    + "4 const-array %s 2\n5 const-array %s 3\n6 = bool 4 5\n" % (A, A)
    + "7 true bool\n",
    "",
    [(6, 7, "arr.const-eq", "array")],
    6,
    "0 true bool\n",
)
CASES["bad-index-sort"] = case(
    M + '4 atom bv16 "k"\n5 select bv8 0 4\n6 = bool 5 2\n',
    "",
    [],
    6,
    "0 true bool\n",
)
CASES["bad-value-width"] = case(
    M + '4 atom bv16 "w"\n5 store %s 0 1 4\n6 select bv8 5 3\n7 = bool 6 2\n' % A,
    "",
    [],
    7,
    "0 true bool\n",
)
# a cited fact: i != j by an f step (trusted with --allow-unchecked
# test.ne), the skip cites it; without the citation the indices are open
CASES["cited-skip"] = case(
    M + "4 store %s 0 1 2\n5 select bv8 4 3\n6 = bool 5 2\n" % A,
    "7 select bv8 0 3\n",
    [(5, 7, "arr.select-skip", "array", [100])],
    6,
    '0 atom %s "m"\n1 atom bv8 "j"\n2 select bv8 0 1\n3 atom bv8 "v"\n'
    "4 = bool 2 3\n" % A,
)
FACTS["cited-skip"] = [(100, "ne", 1, 3, [])]
# a cited diff fact: i - j = 3, so i != j
CASES["cited-diff"] = CASES["cited-skip"]
FACTS["cited-diff"] = [(100, "diff", 1, 3, [3])]
CASES["uncited-skip"] = (
    CASES["cited-skip"][:2]
    + ([(5, 7, "arr.select-skip", "array", [])],)
    + CASES["cited-skip"][3:]
)
FACTS["uncited-skip"] = FACTS["cited-skip"]
# headers: the v1 `ext` key of the earlier draft, an unknown version, a
# layer the checker does not support, a v2 header without bv
HEADERS = {
    "v1-ext": {"t": "arena", "version": 1, "ext": ["arrays"]},
    "v3": {"t": "arena", "version": 3, "layers": ["bv", "arrays"]},
    "layer-unknown": {"t": "arena", "version": 2, "layers": ["bv", "arrays", "lists"]},
    "layer-nobv": {"t": "arena", "version": 2, "layers": ["arrays"]},
}
for _n in HEADERS:
    CASES[_n] = CASES["hit"]
# a term file of an unknown version, and one with an unsupported layer
TERMS_HEAD = {
    "terms-v3": "sea-terms 3 bv arrays",
    "terms-lists": "sea-terms 2 bv arrays lists",
}
for _n in TERMS_HEAD:
    CASES[_n] = CASES["hit"]
# a pointer index without ptr-erasure: p + 1 is opaque, not decided
CASES["ptr-skip-noptr"] = CASES["ptr-skip"][:5] + (ARR, ARR)
# the extension: an array operator in a log without it, a file layer the
# log does not declare, the class without the extension
CASES["noext"] = CASES["hit"][:5] + ([], [])
CASES["file-layer"] = CASES["hit"][:5] + ([], ARR)
CASES["class-noext"] = case(
    '0 atom other "m"\n1 atom bv8 "i"\n2 atom bv8 "v"\n3 atom bv8 "j"\n'
    '4 app other "store" 0 1 2\n5 app bv8 "select" 4 1\n6 = bool 5 3\n',
    "",
    [(5, 2, "arr.select-hit", "array")],
    6,
    '0 atom bv8 "v"\n1 atom bv8 "j"\n2 = bool 0 1\n',
    ext=[],
    fext=[],
)


def main(out):
    for name, (inp, new, steps, root, outp, ext, fext) in CASES.items():
        lines = [line for line in inp.splitlines() if line]
        hdr = {"t": "arena", "version": 1}
        if ext:
            hdr = {"t": "arena", "version": 2, "layers": ["bv"] + ext}
        hdr = HEADERS.get(name, hdr)
        log = [js(hdr)] + [d_of(line) for line in lines]
        log += [d_of(line) for line in new.splitlines() if line]
        for fid, atom, a, b, ints in FACTS.get(name, []):
            log.append(
                js(
                    {
                        "t": "f",
                        "id": fid,
                        "atom": atom,
                        "args": [a, b],
                        "ints": ints,
                        "rule": "test." + atom,
                        "hints": [],
                    }
                )
            )
        for k, (a, b, rule, cls, *hints) in enumerate(steps):
            e = {"t": "e", "id": k, "a": a, "b": b, "rule": rule, "class": cls}
            log.append(js(dict(e, hints=hints[0] if hints else [])))
        inroot = int(lines[-1].split()[0])
        log.append(js({"t": "q", "in": [inroot], "out": [root]}))
        outl = [line for line in outp.splitlines() if line]
        head = (
            "sea-terms 2 bv" + "".join(" " + x for x in fext) if fext else "sea-terms 1"
        ) + "\n"
        head = TERMS_HEAD.get(name, head.rstrip("\n")) + "\n"
        with open(os.path.join(out, name + ".in.terms"), "w") as f:
            f.write(head + "%s\nassert %d\n" % ("\n".join(lines), inroot))
        with open(os.path.join(out, name + ".out.terms"), "w") as f:
            f.write(head + "%s\nassert %s\n" % ("\n".join(outl), outl[-1].split()[0]))
        with open(os.path.join(out, name + ".log"), "w") as f:
            f.write("\n".join(log) + "\n")


if __name__ == "__main__":
    main(sys.argv[1])
