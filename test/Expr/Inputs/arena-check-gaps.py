# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
"""Hand-written arena logs and their term files for utils/arena-check.py:
constant arrays (opaque to the rule classes) and cmp.ite-push steps under
a shared path condition too wide for the bool class's truth table.

usage: arena-check-gaps.py <scenario> <prefix>
writes <prefix>.log, <prefix>.in.terms, <prefix>.out.terms (the input: the
d structure of q's input roots; the output: the structure of its output
roots after the e steps' patches, in order)

Scenarios:
  carray          select(K(1 + 1), i) = x, the fold 1 + 1 = 2 inside the
                  constant array: accepted
  carray-select   the wrong step select(K(2), i) = 3: rejected
  carray-domain   the log's const-array has the domain bv(32), the files
                  bv(64): rejected by the binding
  push N          (ite(P, 0, ite(C, x, 0)) = 0) pushed into its ites, P an
                  `or` of N conjunctions sharing one atom: accepted
  push-wrong N    the same with the leaf (0 = 0) made false: rejected
  push-swap N     the push with the arms of its inner ite swapped: rejected
  push-cond N     the push with its inner ite on a fresh atom c2 instead of
                  c: rejected
  push-split N    (ite(P, 5, ite(C, 6, 5)) = 7) = false, every compare
                  decided false, so the split path decides it: accepted
  push-split-bad N  the same with the arm 6 replaced by 7 (that compare is
                  decided true) and b = false: rejected

Decision-tree steps of the class bool around a node P on both sides, P an
`or` of N conjunctions (p_j and q):
  shared N        ite(P, x, ite(d, y, x)) = ite(or(P, not d), x, y):
                  accepted with P an atom
  shared-wrong N  the same with b's condition or(P, d): rejected
  shared-absorb N  or(P, and(P, r)) = P: accepted with P an atom
  shared-open N   and(P, q) = P, true by P's structure only (every
                  conjunct of P has q): accepted when P can be opened
  shared-open-wrong N  and(P, r) = P, r fresh: rejected

False steps of the class bool whose two sides share a node, all rejected:
  ite-false       I = ite(c, x, y) of sort bv32, shared: (= I x) against
                  and(c, (= I I)), false when c is false and y = x
  polar-false     and(not P, z) against and(P, z), P = (= I y) shared
  sub-false       or(a, r) against a: one side is a child of the other
"""

import json
import sys


class Log:
    def __init__(self):
        self.lines = [{"t": "arena", "version": 1}]
        self.n = 0
        self.e = 0
        self.fsort = {}

    def d(self, op, sort, args=(), fsort=None, **kw):
        """A d step; fsort: the term files' sort of a node whose log sort is
        ?."""
        n = self.n
        self.n += 1
        o = {"t": "d", "id": n, "op": op, "sort": sort}
        o.update(kw)
        o["args"] = list(args)
        self.lines.append(o)
        self.fsort[n] = fsort or sort
        return n

    def atom(self, text, sort):
        return self.d("atom", sort, text=text)

    def num(self, v, w):
        return self.d("num", "bv%d" % w, val=str(v))

    def step(self, a, b, rule, cls):
        self.lines.append(
            {
                "t": "e",
                "id": self.e,
                "a": a,
                "b": b,
                "rule": rule,
                "class": cls,
                "hints": [],
            }
        )
        self.e += 1

    def write(self, prefix, ins, outs, rename=None):
        """The log and its term files; rename: atom text -> the files'
        text."""
        self.lines.append({"t": "q", "in": ins, "out": outs})
        with open(prefix + ".log", "w") as f:
            for o in self.lines:
                f.write(json.dumps(o, separators=(",", ":")) + "\n")
        nodes = {o["id"]: o for o in self.lines if o["t"] == "d"}
        cur = {n: list(o["args"]) for n, o in nodes.items()}
        for o in self.lines:
            if o["t"] == "e":
                for args in cur.values():
                    args[:] = [o["b"] if a == o["a"] else a for a in args]
        dargs = {n: o["args"] for n, o in nodes.items()}
        self.terms(prefix + ".in.terms", nodes, dargs, ins, rename or {})
        self.terms(prefix + ".out.terms", nodes, cur, outs, rename or {})

    def terms(self, path, nodes, args_of, roots, rename):
        lines, done = ["sea-terms 1"], set()

        def visit(n):
            if n in done:
                return
            for a in args_of[n]:
                visit(a)
            done.add(n)
            o = nodes[n]
            w = [str(n)]
            if o.get("opaque"):
                w += ["app", self.fsort[n], '"%s"' % o["op"]]
            else:
                w += [o["op"], self.fsort[n]]
            if o["op"] == "atom":
                w.append('"%s"' % rename.get(o["text"], o["text"]))
            elif o["op"] == "num":
                w.append(o["val"])
            w += [str(a) for a in args_of[n]]
            lines.append(" ".join(w))

        for r in roots:
            visit(r)
        lines += ["assert %d" % r for r in roots]
        with open(path, "w") as f:
            f.write("\n".join(lines) + "\n")


def carray(prefix, kind):
    g = Log()
    i = g.atom("i", "bv64")
    x = g.atom("x", "bv8")
    dom = g.atom("bv(32)" if kind == "carray-domain" else "bv(64)", "other")
    one = g.num(1, 8)
    two = g.num(2, 8)
    three = g.num(3, 8)
    s = g.d("bvadd", "bv8", [one, one])
    k = g.d("const-array", "?", [dom, s], fsort="other", opaque=True)
    sel = g.d("select", "?", [k, i], fsort="bv8", opaque=True)
    eq = g.d("=", "bool", [sel, x])
    g.step(s, two, "eval.fold", "eval")
    if kind == "carray-select":
        # a read of K(2) is 2, not 3; the classes do not read arrays, so the
        # step is rejected whatever its label
        g.step(sel, three, "eval.fold", "eval")
    rename = {"bv(32)": "bv(64)"} if kind == "carray-domain" else None
    g.write(prefix, [eq], [eq], rename)


def push(prefix, kind, width):
    g = Log()
    q = g.atom("q", "bool")
    ps = [g.atom("p%d" % j, "bool") for j in range(width)]
    ands = [g.d("and", "bool", [p, q]) for p in ps]
    big = g.d("or", "bool", ands)
    c0 = g.atom("c0", "bool")
    c = g.d("and", "bool", [c0, q])
    x = g.atom("x", "bv32")
    zero = g.num(0, 32)
    if kind.startswith("push-split"):
        push_split(g, prefix, kind, big, c)
        return
    inner = g.d("ite", "bv32", [c, x, zero])
    outer = g.d("ite", "bv32", [big, zero, inner])
    a = g.d("=", "bool", [outer, zero])
    t = g.d("true", "bool")
    leaf = g.d("=", "bool", [x, zero])
    last = g.d("false", "bool") if kind == "push-wrong" else t
    bc = g.atom("c2", "bool") if kind == "push-cond" else c
    if kind == "push-swap":
        binner = g.d("ite", "bool", [bc, t, leaf])
    else:
        binner = g.d("ite", "bool", [bc, leaf, last])
    b = g.d("ite", "bool", [big, t, binner])
    g.step(a, b, "cmp.ite-push", "bool")
    g.write(prefix, [a], [b])


def push_split(g, prefix, kind, big, c):
    """(ite(big, 5, ite(c, m, 5)) = 7) against false, m = 6 or 7."""
    m = 7 if kind == "push-split-bad" else 6
    five = g.num(5, 32)
    mid = g.num(m, 32)
    seven = g.num(7, 32)
    inner = g.d("ite", "bv32", [c, mid, five])
    outer = g.d("ite", "bv32", [big, five, inner])
    a = g.d("=", "bool", [outer, seven])
    b = g.d("false", "bool")
    g.step(a, b, "cmp.ite-push", "bool")
    g.write(prefix, [a], [b])


def shared(prefix, kind, width):
    g = Log()
    q = g.atom("q", "bool")
    ps = [g.atom("p%d" % j, "bool") for j in range(width)]
    big = g.d("or", "bool", [g.d("and", "bool", [p, q]) for p in ps])
    if kind in ("shared", "shared-wrong"):
        d = g.atom("d", "bool")
        x = g.atom("x", "bv32")
        y = g.atom("y", "bv32")
        a = g.d("ite", "bv32", [big, x, g.d("ite", "bv32", [d, y, x])])
        nd = d if kind == "shared-wrong" else g.d("not", "bool", [d])
        b = g.d("ite", "bv32", [g.d("or", "bool", [big, nd]), x, y])
        top = g.d("=", "bool", [a, x])
    elif kind == "shared-absorb":
        r = g.atom("r", "bool")
        a = g.d("or", "bool", [big, g.d("and", "bool", [big, r])])
        b = big
        top = a
    else:
        r = q if kind == "shared-open" else g.atom("r", "bool")
        a = g.d("and", "bool", [big, r])
        b = big
        top = a
    g.step(a, b, "bool.shared", "bool")
    g.write(prefix, [top], [b if top == a else top])


def shared_false(prefix, kind):
    g = Log()
    c = g.atom("c", "bool")
    x = g.atom("x", "bv32")
    y = g.atom("y", "bv32")
    i = g.d("ite", "bv32", [c, x, y])
    if kind == "ite-false":
        a = g.d("=", "bool", [i, x])
        b = g.d("and", "bool", [c, g.d("=", "bool", [i, i])])
    elif kind == "polar-false":
        p = g.d("=", "bool", [i, y])
        z = g.atom("z", "bool")
        a = g.d("and", "bool", [g.d("not", "bool", [p]), z])
        b = g.d("and", "bool", [p, z])
    else:
        r = g.atom("r", "bool")
        b = g.d("=", "bool", [i, x])
        a = g.d("or", "bool", [b, r])
    g.step(a, b, "bool.shared", "bool")
    g.write(prefix, [a], [b])


def main():
    kind, prefix = sys.argv[1], sys.argv[2]
    if kind.startswith("carray"):
        carray(prefix, kind)
    elif kind in (
        "push",
        "push-wrong",
        "push-swap",
        "push-cond",
        "push-split",
        "push-split-bad",
    ):
        push(prefix, kind, int(sys.argv[3]))
    elif kind.startswith("shared"):
        shared(prefix, kind, int(sys.argv[3]))
    elif kind in ("ite-false", "polar-false", "sub-false"):
        shared_false(prefix, kind)
    else:
        sys.exit("unknown scenario %s" % kind)


if __name__ == "__main__":
    main()
