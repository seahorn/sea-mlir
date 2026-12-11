# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""Writes the logs and term files of arena-check-ptr.test into a directory:
<name>.log, <name>.in.terms, <name>.out.terms. Each case is an input term
file, the nodes its steps define, its e steps and the output term file;
the log defines the input's nodes itself (no input by reference). The
header is version 2 with "layers":["bv","ptr-erasure"] unless the case
says otherwise."""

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


P = '0 atom bv64 "p"\n1 atom bv64 "q"\n'
X = '2 atom bv64 "x"\n3 atom other "4"\n4 atom other "0"\n5 atom other "8"\n'

# name -> (input lines, new lines, [(a, b, rule, class)], output root id,
#          output lines, ext)
CASES = {
    # ptr-eq(p, q) = ptr-eq(q, p): not valid for an uninterpreted ptr-eq
    "order": (
        P + '2 app bool "ptr-eq" 0 1\n',
        '3 app bool "ptr-eq" 1 0\n',
        [(2, 3, "ptr.eq.order", "ptr(bool)")],
        3,
        P + '2 app bool "ptr-eq" 1 0\n',
        ["ptr-erasure"],
    ),
    # (p + 4x) + 8 = p + 4x + 8 under r = ...
    "fold": (
        P
        + X
        + '6 app bv64 "ptr-index" 0 2 3 4 4\n7 app bv64 "ptr-index" 6 5 4\n'
        + "8 = bool 7 1\n",
        '9 app bv64 "ptr-index" 0 2 3 5 4\n',
        [(7, 9, "ptrindex.fold", "ptr(lin)")],
        8,
        P + X + '6 app bv64 "ptr-index" 0 2 3 5 4\n7 = bool 6 1\n',
        ["ptr-erasure"],
    ),
    # a node with no index and offset 0 is its base
    "trivial": (
        P + '2 atom other "0"\n3 app bv64 "ptr-index-nusw" 0 2 2\n4 = bool 3 1\n',
        "",
        [(3, 0, "ptrindex.trivial", "ptr(lin)")],
        4,
        P + "2 = bool 0 1\n",
        ["ptr-erasure"],
    ),
    # ite(c, 8, 16) = 16 ~> !c over pointers made from integers
    "ite-push": (
        '0 atom bool "c"\n1 num bv64 8\n2 app bv64 "ptr-from-int" 1\n'
        '3 num bv64 16\n4 app bv64 "ptr-from-int" 3\n5 ite bv64 0 2 4\n'
        '6 app bool "ptr-eq" 5 4\n',
        "7 false bool\n8 true bool\n9 ite bool 0 7 8\n",
        [(6, 9, "cmp.ite-push", "ptr(bool)")],
        9,
        '0 atom bool "c"\n1 false bool\n2 true bool\n3 ite bool 0 1 2\n',
        ["ptr-erasure"],
    ),
    # a BV step over observations of pointers: to-int(p + 4x) + 8 = to-int(p)
    # + 4x + 8 needs the definitions (lin alone sees two opaque atoms)
    "to-int": (
        P
        + X
        + '6 num bv64 4096\n7 app bv64 "ptr-from-int" 6\n'
        + '8 app bv64 "ptr-index-nusw" 7 2 3 4 4\n9 app bv64 "ptr-to-int" 8\n'
        + "10 num bv64 8\n11 bvadd bv64 9 10\n"
        + '12 app bv64 "ptr-to-int" 7\n13 num bv64 4\n14 bvmul bv64 2 13\n'
        + "15 bvadd bv64 12 14 10\n16 = bool 11 15\n",
        "17 true bool\n",
        [(16, 17, "cmp.cancel", "ptr(lin)")],
        17,
        "0 true bool\n",
        ["ptr-erasure"],
    ),
    # ptr-diff(p, p) = 0
    "diff-self": (
        P + '2 app bv64 "ptr-diff" 0 0\n3 = bool 2 1\n',
        "4 num bv64 0\n",
        [(2, 4, "diff.self", "ptr(lin)")],
        3,
        P + "2 num bv64 0\n3 = bool 2 1\n",
        ["ptr-erasure"],
    ),
    # the unit overlap is the address compare
    "overlap": (
        P + '2 atom other "1"\n3 app bool "overlap" 0 2 1 2\n',
        "4 = bool 0 1\n",
        [(3, 4, "ptr.overlap.ite-push", "ptr(bool)")],
        4,
        P + "2 = bool 0 1\n",
        ["ptr-erasure"],
    ),
    # provenance only: two pointers (of two objects) differ (A-SEP)
    "sep": (
        P + '2 app bool "ptr-eq" 0 1\n',
        "3 false bool\n",
        [(2, 3, "cmp.ite-push", "ptr(bool)")],
        3,
        "0 false bool\n",
        ["ptr-erasure"],
    ),
    # the promise only: a -nusw node one past p does not wrap
    "nowrap": (
        P
        + '2 atom other "1"\n3 atom other "0"\n'
        + '4 app bv64 "ptr-index-nusw" 0 2 3\n5 app bv64 "ptr-to-int" 0\n'
        + '6 app bv64 "ptr-to-int" 4\n7 bvult bool 5 6\n',
        "8 true bool\n",
        [(7, 8, "ptr.nowrap", "ptr(bool)")],
        8,
        "0 true bool\n",
        ["ptr-erasure"],
    ),
    # an object: no definition (its twin and layout fact are outside)
    "segment": (
        '0 atom other "k"\n1 num bv64 4096\n2 app bv64 "ptr-segment" 0 1\n'
        '3 app bv64 "ptr-from-int" 1\n4 app bool "ptr-eq" 2 3\n',
        "5 true bool\n",
        [(4, 5, "cmp.bvnum", "ptr(bool)")],
        5,
        "0 true bool\n",
        ["ptr-erasure"],
    ),
}
# a plain class over pointer terms: in a ptr-erasure log, the class on
# the erased sides when it fails on the sides as they are (to-int-lin);
# without the extension the pointer operators are opaque (-noext)
CASES["to-int-lin"] = (
    CASES["to-int"][:2] + ([(16, 17, "cmp.cancel", "lin")],) + CASES["to-int"][3:]
)
CASES["to-int-lin-noext"] = CASES["to-int-lin"][:5] + ([],)
CASES["order-bool-noext"] = (
    CASES["order"][:2] + ([(2, 3, "ptr.eq.order", "bool")],) + CASES["order"][3:5]
) + ([],)
# kills after an erasure: the checker's own nodes over a killed node are
# not users in the log
CASES["diff-self-x"] = CASES["diff-self"]
KILLS = {"diff-self-x": [2, 0]}
# order without the extension, and with one this checker does not know
CASES["order-noext"] = CASES["order"][:5] + ([],)
CASES["order-unknown"] = CASES["order"][:5] + (["ptr-erasure", "ptr-theory"],)
# ptr-erasure in the log, pointer operators in term files that do not list it
CASES["order-nolayer"] = CASES["order"]
# a log without ptr-erasure and term files that list it: the log lacks it
CASES["order-filelayer"] = CASES["order"][:5] + ([],)

# malformed pointer nodes under ptr-erasure (d.sort): the node line over
# the atoms of A (ids 3..7: other 1, other 0, other k, other 0x1A, bool z),
# once in a log's d step (<kind>-log, among the new lines, not in the
# files) and once in a term file (<kind>-terms)
A = (
    '3 atom other "1"\n4 atom other "0"\n5 atom other "k"\n'
    '6 atom other "0x1A"\n7 atom bool "z"\n'
)
MALFORMED = {
    "arity": '8 app bv64 "ptr-index" 0 3\n',
    "sort": '8 app bv64 "ptr-index" 7 4 3 4\n',
    "int": '8 app bv64 "ptr-index" 0 1 5 4 4\n',
    "hex": '8 app bv64 "ptr-index" 0 1 6 4 4\n',
    "overlap-n": '8 app bool "overlap" 0 4 1 3\n',
    "overlap-m": '8 app bool "overlap" 0 3 1 4\n',
}
for kind, node in MALFORMED.items():
    tail = "9 = bool 8 1\n" if node.split()[2] == "bv64" else ""
    out = P + "2 = bool 0 1\n"
    CASES["bad-%s-log" % kind] = (
        P + "2 = bool 0 1\n",
        A + node,
        [],
        2,
        out,
        ["ptr-erasure"],
    )
    CASES["bad-%s-terms" % kind] = (
        P + "2 = bool 0 1\n" + A + node + tail,
        "",
        [],
        2,
        out,
        ["ptr-erasure"],
    )
# without the layer the names are not reserved: the same node is foreign
CASES["bad-int-noext"] = CASES["bad-int-log"][:5] + ([],)


def main(out):
    for name, (inp, new, steps, root, outp, ext) in CASES.items():
        lines = [line for line in inp.splitlines() if line]
        hdr = {"t": "arena", "version": 1}
        if ext:
            hdr = {"t": "arena", "version": 2, "layers": ["bv"] + ext}
        log = [js(hdr)] + [d_of(line) for line in lines]
        log += [d_of(line) for line in new.splitlines() if line]
        for k, (a, b, rule, cls) in enumerate(steps):
            e = {"t": "e", "id": k, "a": a, "b": b, "rule": rule, "class": cls}
            log.append(js(dict(e, hints=[])))
        log += [js({"t": "x", "id": n}) for n in KILLS.get(name, [])]
        inroot = int(lines[-1].split()[0])
        log.append(js({"t": "q", "in": [inroot], "out": [root]}))
        outl = [line for line in outp.splitlines() if line]
        # the term files list the layers the log declares; "nolayer": the
        # pointer operators without ptr-erasure in the files (terms.layer)
        head = "sea-terms 1"
        if ("ptr-erasure" in ext and not name.endswith("-nolayer")) or name.endswith(
            "-filelayer"
        ):
            head = "sea-terms 2 bv ptr-erasure"
        with open(os.path.join(out, name + ".in.terms"), "w") as f:
            f.write("%s\n%s\nassert %d\n" % (head, "\n".join(lines), inroot))
        with open(os.path.join(out, name + ".out.terms"), "w") as f:
            f.write(
                "%s\n%s\nassert %s\n" % (head, "\n".join(outl), outl[-1].split()[0])
            )
        with open(os.path.join(out, name + ".log"), "w") as f:
            f.write("\n".join(log) + "\n")


if __name__ == "__main__":
    main(sys.argv[1])
