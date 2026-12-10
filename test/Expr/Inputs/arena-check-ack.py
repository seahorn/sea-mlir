# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""Writes the logs and term files of arena-check-ack.test into a directory:
<name>.log, <name>.in.terms, <name>.out.terms. Each case is an input term
file, the nodes the log defines after it, its ack step (and optional e
steps after it) and the output root; the output file is the cone of the
output root. Layers: bv arrays."""

import json
import os
import shlex
import sys

A = "array<bv8,bv8>"


def js(o):
    return json.dumps(o, separators=(",", ":"))


def parse(text):
    """node id -> (op, sort, rest words) of term lines, in order"""
    out = {}
    for line in text.splitlines():
        if line:
            w = shlex.split(line)
            out[int(w[0])] = (w[1], w[2], w[3:])
    return out


def d_of(i, op, sort, rest):
    o = {"t": "d", "id": i, "op": op, "sort": sort}
    if op == "atom":
        o["text"], rest = rest[0], []
    elif op == "num":
        o["val"], rest = rest[0], []
    o["args"] = [int(a) for a in rest]
    return js(o)


def line_of(i, op, sort, rest):
    if op == "atom":
        return '%d atom %s "%s"' % (i, sort, rest[0])
    return " ".join([str(i), op, sort] + rest)


def cone(nodes, root):
    seen, order = set(), []

    def go(n):
        if n in seen:
            return
        seen.add(n)
        op, _, rest = nodes[n]
        if op not in ("atom", "num"):
            for a in rest:
                go(int(a))
        order.append(n)

    go(root)
    return order


# m[i], m[j], m[m[i]]: not(m[i] = m[j]) and m[m[i]] = i
BASE = (
    '0 atom %s "m"\n1 atom bv8 "i"\n2 atom bv8 "j"\n3 select bv8 0 1\n'
    "4 select bv8 0 2\n5 = bool 3 4\n6 not bool 5\n7 select bv8 0 3\n"
    "8 = bool 7 1\n9 and bool 6 8\n" % A
)
# cells v0 (m[i]), v1 (m[j]), v2 (m[v0]); the body; one lemma per pair
CELLS = (
    '10 atom bv8 "v0"\n11 atom bv8 "v1"\n12 atom bv8 "v2"\n13 = bool 10 11\n'
    "14 not bool 13\n15 = bool 12 1\n16 and bool 14 15\n"
)
LEMMAS = (
    "17 = bool 1 2\n18 not bool 17\n20 or bool 18 13\n"
    "21 = bool 1 10\n22 not bool 21\n23 = bool 10 12\n24 or bool 22 23\n"
    "25 = bool 2 10\n26 not bool 25\n27 = bool 11 12\n28 or bool 26 27\n"
)
READS = [[3, 10, 1], [4, 11, 2], [7, 12, 10]]


def ack(a, b, body, reads, lemmas, arrays=(0,)):
    return {
        "t": "ack",
        "a": a,
        "b": b,
        "body": body,
        "arrays": list(arrays),
        "reads": reads,
        "lemmas": lemmas,
        "rule": "ackermann",
    }


# i + 1 and i + 2 (decided distinct), 1 + i (decided equal to i + 1)
LIN = (
    '0 atom %s "m"\n1 atom bv8 "i"\n2 num bv8 1\n3 num bv8 2\n'
    "4 bvadd bv8 1 2\n5 bvadd bv8 1 3\n6 bvadd bv8 2 1\n7 select bv8 0 4\n"
    "8 select bv8 0 5\n9 select bv8 0 6\n10 bvult bool 7 8\n11 bvult bool 8 9\n"
    "12 and bool 10 11\n" % A
)
LINCELLS = (
    '13 atom bv8 "v0"\n14 atom bv8 "v1"\n15 bvult bool 13 14\n'
    "16 bvult bool 14 13\n17 and bool 15 16\n"
)

CASES = {
    # three reads, one nested: three lemmas
    "ok": (
        BASE,
        CELLS + LEMMAS + "29 and bool 16 20 24 28\n",
        [ack(9, 29, 16, READS, [20, 24, 28])],
        29,
    ),
    # the pair (i, j) is not decided: its lemma is needed
    "missing-lemma": (
        BASE,
        CELLS + LEMMAS + "29 and bool 16 24 28\n",
        [ack(9, 29, 16, READS, [24, 28])],
        29,
    ),
    # i + 1, i + 2 distinct: no lemma; 1 + i shares the cell of i + 1
    "lin": (
        LIN,
        LINCELLS,
        [ack(12, 17, 17, [[7, 13, 4], [8, 14, 5], [9, 13, 6]], [])],
        17,
    ),
    # m[i] and m[j] share a cell: i = j is not decided
    "bad-share": (
        BASE,
        '10 atom bv8 "v0"\n12 atom bv8 "v2"\n13 = bool 10 10\n'
        "14 not bool 13\n15 = bool 12 1\n16 and bool 14 15\n"
        "21 = bool 1 10\n22 not bool 21\n23 = bool 10 12\n"
        "24 or bool 22 23\n29 and bool 16 24\n",
        [ack(9, 29, 16, [[3, 10, 1], [4, 10, 2], [7, 12, 10]], [24])],
        29,
    ),
    # the cell value j occurs in the input: not fresh
    "not-fresh": (
        BASE,
        '10 atom bv8 "v0"\n12 atom bv8 "v2"\n13 = bool 10 2\n'
        "14 not bool 13\n15 = bool 12 1\n16 and bool 14 15\n"
        "17 = bool 1 2\n18 not bool 17\n20 or bool 18 13\n"
        "21 = bool 1 10\n22 not bool 21\n23 = bool 10 12\n"
        "24 or bool 22 23\n25 = bool 2 10\n26 not bool 25\n"
        "27 = bool 2 12\n28 or bool 26 27\n"
        "29 and bool 16 20 24 28\n",
        [ack(9, 29, 16, [[3, 10, 1], [4, 2, 2], [7, 12, 10]], [20, 24, 28])],
        29,
    ),
    # the nested read keeps its select: m stays in the output
    "unreplaced": (
        BASE,
        '10 atom bv8 "v0"\n11 atom bv8 "v1"\n13 = bool 10 11\n'
        "14 not bool 13\n30 select bv8 0 10\n15 = bool 30 1\n"
        "16 and bool 14 15\n17 = bool 1 2\n18 not bool 17\n"
        "20 or bool 18 13\n29 and bool 16 20\n",
        [ack(9, 29, 16, [[3, 10, 1], [4, 11, 2]], [20])],
        29,
    ),
    # a lemma over the wrong indices (i = i)
    "bad-lemma": (
        BASE,
        CELLS + LEMMAS + "30 = bool 1 1\n31 not bool 30\n"
        "32 or bool 31 13\n29 and bool 16 32 24 28\n",
        [ack(9, 29, 16, READS, [32, 24, 28])],
        29,
    ),
    # an equivalence step after the reduction: refused
    "e-after": (
        BASE,
        CELLS + LEMMAS + "29 and bool 16 20 24 28\n30 and bool 16 20 28 24\n",
        [
            ack(9, 29, 16, READS, [20, 24, 28]),
            {
                "t": "e",
                "id": 0,
                "a": 29,
                "b": 30,
                "rule": "bool.and",
                "class": "ac(and)",
                "hints": [],
            },
        ],
        30,
    ),
}

# m used outside a read: m = n
EQ_IN = (
    '0 atom %s "m"\n1 atom bv8 "i"\n2 atom %s "n"\n3 select bv8 0 1\n'
    "4 = bool 0 2\n5 = bool 3 1\n6 and bool 4 5\n" % (A, A)
)
CASES["array-eq"] = (
    EQ_IN,
    '7 atom bv8 "v0"\n8 = bool 7 1\n9 and bool 4 8\n',
    [ack(6, 9, 9, [[3, 7, 1]], [])],
    9,
)


# more than one root: (input, new nodes, steps, input roots, output roots)
TWO = '0 atom %s "m"\n1 atom bv8 "i"\n2 select bv8 0 1\n3 = bool 2 1\n' % A
MULTI = {
    # the second root is not reduced: accepted
    "two-roots": (
        TWO + "4 bvult bool 1 1\n",
        '10 atom bv8 "v0"\n11 = bool 10 1\n',
        [ack(3, 11, 11, [[2, 10, 1]], [])],
        [3, 4],
        [11, 4],
    ),
    # the cell v0 of root 0 occurs in the input of root 1
    "cell-in-other-input": (
        TWO + '4 atom bv8 "v0"\n5 = bool 4 1\n',
        "",
        [ack(3, 5, 5, [[2, 4, 1]], [])],
        [3, 5],
        [5, 5],
    ),
    # two roots reduce two arrays to one cell symbol
    "cell-in-two-roots": (
        TWO + '20 atom %s "n"\n21 select bv8 20 1\n22 bvult bool 21 1\n' % A,
        '10 atom bv8 "v0"\n11 = bool 10 1\n13 bvult bool 10 1\n',
        [
            ack(3, 11, 11, [[2, 10, 1]], []),
            ack(22, 13, 13, [[21, 10, 1]], [], arrays=(20,)),
        ],
        [3, 22],
        [11, 13],
    ),
}
# a has a user in the log: not a root alone
CASES["used"] = (
    BASE,
    "30 not bool 9\n" + CELLS + LEMMAS + "29 and bool 16 20 24 28\n",
    [ack(9, 29, 16, READS, [20, 24, 28])],
    29,
)
# a cell value of another sort than the cells
CASES["value-sort"] = (
    BASE,
    '10 atom bv16 "v0"\n11 atom bv8 "v1"\n12 atom bv8 "v2"\n'
    "15 = bool 12 1\n16 and bool 15 15\n",
    [ack(9, 16, 16, READS, [])],
    16,
)


def write(out, name, inp, new, steps, ins, outs):
    nin = parse(inp)
    nodes = dict(nin)
    nodes.update(parse(new))
    hdr = js({"t": "arena", "version": 2, "layers": ["bv", "arrays"]})
    log = [hdr] + [d_of(i, *nodes[i]) for i in nodes]
    log += [js(s) for s in steps]
    log.append(js({"t": "q", "in": ins, "out": outs}))
    head = "sea-terms 2 bv arrays\n"
    with open(os.path.join(out, name + ".in.terms"), "w") as f:
        f.write(head)
        for i in nin:
            f.write(line_of(i, *nin[i]) + "\n")
        for r in ins:
            f.write("assert %d\n" % r)
    with open(os.path.join(out, name + ".out.terms"), "w") as f:
        f.write(head)
        seen = set()
        for r in outs:
            for i in cone(nodes, r):
                if i not in seen:
                    seen.add(i)
                    f.write(line_of(i, *nodes[i]) + "\n")
        for r in outs:
            f.write("assert %d\n" % r)
    with open(os.path.join(out, name + ".log"), "w") as f:
        f.write("\n".join(log) + "\n")


def main(out):
    for name, (inp, new, steps, root) in CASES.items():
        write(out, name, inp, new, steps, [list(parse(inp))[-1]], [root])
    for name, (inp, new, steps, ins, outs) in MULTI.items():
        write(out, name, inp, new, steps, ins, outs)


if __name__ == "__main__":
    main(sys.argv[1])
