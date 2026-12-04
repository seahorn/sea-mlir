# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
"""Hand-written arena logs of the rule class cmp (utils/arena-check.py,
check_cmp) and a differential test of the class against brute force.

usage: arena-check-cmp.py <scenario> <prefix>
       arena-check-cmp.py fuzz <arena-check.py> <dir> <n> <seed>
A scenario writes <prefix>.log, <prefix>.in.terms, <prefix>.out.terms (one
e step a = b of class cmp; the files as arena-check-gaps.py writes them).

Accepted scenarios (x: bv8 unless named):
  slice           x <u 16 = (x[7:4] = 0)
  narrow          x <u 44 = and(x[7:6] = 0, x[5:2] <u 11)
  lower           44 <=u x = not(and(x[7:6] = 0, x[5:2] <u 11))
  sign            x <s 0 = (x[7:7] = 1)
  ones            x <u 252 = not(x[7:2] = 63)
  range           (x + 4) <u 28 = or(x <u 24, x >=u 252)
  range-narrow    (x + 4) <u 28 = or(and(x[7:5] = 0, x[4:3] <u 3), x[7:2] = 63)
  range-signed    (x + 3) <s 5 = or(x <u 2, x >=u 125)
  shared-sum      ((x + 4) <u 16) = ((x + 4)[7:4] = 0), the sum kept
  wide            x64 + 2^63 <u 2^62 = and(x64[63:62] = 2, ...): 64 bits
  empty           (x + 4) <u 0 = false
Rejected:
  slice-off       x <u 16 = (x[7:5] = 0)
  sign-unsigned   x <s 16 = (x[7:4] = 0)
  range-and       (x + 4) <u 28 = and(x <u 24, x >=u 252)
  range-wrap      (x + 4) <u 28 = (x <u 24)
  two-bases       x <u 16 = (y[7:4] = 0)
  not-cmp         x <u 16 = (x[7:4] = y)
  nested-add      ((x + 1) + 2) <u 5 = (x <u 5): two base terms
  add3            bvadd(x, 1, 2) <u 5 = (x <u 5): two base terms

fuzz: n random steps over one base of width 1..6 (comparisons of slices
and offsets with numerals, combined by not / and / or); the class's
verdict against the truth table over every value of the base. Prints the
counts; any step the class accepts that is false is a failure (exit 1).
"""

import argparse
import importlib.util
import json
import os
import random
import sys


class Log:
    def __init__(self):
        self.lines = [{"t": "arena", "version": 1}]
        self.n = 0
        self.e = 0

    def d(self, op, sort, args=(), **kw):
        n = self.n
        self.n += 1
        o = {"t": "d", "id": n, "op": op, "sort": sort}
        o.update(kw)
        o["args"] = list(args)
        self.lines.append(o)
        return n

    def atom(self, text, sort):
        return self.d("atom", sort, text=text)

    def num(self, v, w):
        return self.d("num", "bv%d" % w, val=str(v % (1 << w)))

    def ext(self, x, hi, lo):
        return self.d("extract", "bv%d" % (hi - lo + 1), [x], hi=hi, lo=lo)

    def cmp(self, op, x, c, w):
        return self.d(op, "bool", [x, self.num(c, w)])

    def step(self, a, b):
        self.lines.append(
            {
                "t": "e",
                "id": self.e,
                "a": a,
                "b": b,
                "rule": "cmp.slice",
                "class": "cmp",
                "hints": [],
            }
        )
        self.e += 1

    def write(self, prefix, a, b):
        self.step(a, b)
        self.lines.append({"t": "q", "in": [a], "out": [b]})
        with open(prefix + ".log", "w") as f:
            for o in self.lines:
                f.write(json.dumps(o, separators=(",", ":")) + "\n")
        nodes = {o["id"]: o for o in self.lines if o["t"] == "d"}
        self.terms(prefix + ".in.terms", nodes, a)
        self.terms(prefix + ".out.terms", nodes, b)

    def terms(self, path, nodes, root):
        lines, done = ["sea-terms 1"], set()

        def visit(n):
            if n in done:
                return
            for x in nodes[n]["args"]:
                visit(x)
            done.add(n)
            o = nodes[n]
            w = [str(n), o["op"], o["sort"]]
            if o["op"] == "atom":
                w.append('"%s"' % o["text"])
            elif o["op"] == "num":
                w.append(o["val"])
            elif o["op"] == "extract":
                w += [str(o["hi"]), str(o["lo"])]
            w += [str(x) for x in o["args"]]
            lines.append(" ".join(w))

        visit(root)
        lines.append("assert %d" % root)
        with open(path, "w") as f:
            f.write("\n".join(lines) + "\n")


def narrow44(g, x):
    return g.d(
        "and",
        "bool",
        [g.cmp("=", g.ext(x, 7, 6), 0, 2), g.cmp("bvult", g.ext(x, 5, 2), 11, 4)],
    )


def scenario(kind, prefix):
    g = Log()
    x = g.atom("x", "bv8")
    if kind in ("slice", "slice-off", "two-bases", "not-cmp"):
        a = g.cmp("bvult", x, 16, 8)
        if kind == "two-bases":
            x = g.atom("y", "bv8")
        lo = 5 if kind == "slice-off" else 4
        e = g.ext(x, 7, lo)
        if kind == "not-cmp":
            b = g.d("=", "bool", [e, g.atom("y", "bv4")])
        else:
            b = g.cmp("=", e, 0, 8 - lo)
    elif kind == "narrow":
        a, b = g.cmp("bvult", x, 44, 8), narrow44(g, x)
    elif kind == "lower":
        a = g.d("bvule", "bool", [g.num(44, 8), x])
        b = g.d("not", "bool", [narrow44(g, x)])
    elif kind == "sign":
        a, b = g.cmp("bvslt", x, 0, 8), g.cmp("=", g.ext(x, 7, 7), 1, 1)
    elif kind == "sign-unsigned":
        a, b = g.cmp("bvslt", x, 16, 8), g.cmp("=", g.ext(x, 7, 4), 0, 4)
    elif kind == "ones":
        a = g.cmp("bvult", x, 252, 8)
        b = g.d("not", "bool", [g.cmp("=", g.ext(x, 7, 2), 63, 6)])
    elif kind.startswith("range") or kind in ("empty", "shared-sum"):
        s = g.d("bvadd", "bv8", [x, g.num(3 if kind == "range-signed" else 4, 8)])
        if kind == "range-signed":
            a = g.cmp("bvslt", s, 5, 8)
            b = g.d("or", "bool", [g.cmp("bvult", x, 2, 8), g.cmp("bvuge", x, 125, 8)])
        elif kind == "empty":
            a, b = g.cmp("bvult", s, 0, 8), g.d("false", "bool")
        elif kind == "shared-sum":
            a, b = g.cmp("bvult", s, 16, 8), g.cmp("=", g.ext(s, 7, 4), 0, 4)
        else:
            a = g.cmp("bvult", s, 28, 8)
            lo, hi = g.cmp("bvult", x, 24, 8), g.cmp("bvuge", x, 252, 8)
            if kind == "range-narrow":
                lo = g.d(
                    "and",
                    "bool",
                    [
                        g.cmp("=", g.ext(x, 7, 5), 0, 3),
                        g.cmp("bvult", g.ext(x, 4, 3), 3, 2),
                    ],
                )
                hi = g.cmp("=", g.ext(x, 7, 2), 63, 6)
            if kind == "range-wrap":
                b = lo
            else:
                b = g.d("and" if kind == "range-and" else "or", "bool", [lo, hi])
    elif kind in ("nested-add", "add3"):
        if kind == "add3":
            s = g.d("bvadd", "bv8", [x, g.num(1, 8), g.num(2, 8)])
        else:
            s1 = g.d("bvadd", "bv8", [x, g.num(1, 8)])
            s = g.d("bvadd", "bv8", [s1, g.num(2, 8)])
        a, b = g.cmp("bvult", s, 5, 8), g.cmp("bvult", x, 5, 8)
    elif kind == "wide":
        y = g.atom("y", "bv64")
        s = g.d("bvadd", "bv64", [y, g.num(1 << 63, 64)])
        a = g.cmp("bvult", s, 1 << 62, 64)
        b = g.cmp("=", g.ext(y, 63, 62), 2, 2)
    else:
        sys.exit("unknown scenario %s" % kind)
    g.write(prefix, a, b)


OPS = [
    "bvult",
    "bvule",
    "bvugt",
    "bvuge",
    "bvslt",
    "bvsle",
    "bvsgt",
    "bvsge",
    "=",
    "distinct",
]


def holds(op, a, b, m):
    if op in ("bvslt", "bvsle", "bvsgt", "bvsge"):
        a = a - (1 << m) if a >> (m - 1) else a
        b = b - (1 << m) if b >> (m - 1) else b
    return {
        "lt": a < b,
        "le": a <= b,
        "gt": a > b,
        "ge": a >= b,
        "=": a == b,
        "distinct": a != b,
    }[op[3:] if op.startswith("bv") else op]


def random_atom(g, rnd, x, w, sums):
    """A random comparison over x: a view (x, x + k, extract of either) and
    a numeral, maybe on the left; with its truth as a function of x."""
    k = rnd.choice([0, 0, rnd.randrange(1, 1 << w)])
    t = x
    if k:
        t = sums.get(k)
        if t is None:
            kn = g.num(k, w)
            t = sums[k] = g.d(
                "bvadd", "bv%d" % w, [kn, x] if rnd.random() < 0.3 else [x, kn]
            )
    lo, hi = 0, w - 1
    if rnd.random() < 0.5:
        lo = rnd.randrange(w)
        hi = rnd.randrange(lo, w)
        t = g.ext(t, hi, lo)
    m = hi - lo + 1
    op, c = rnd.choice(OPS), rnd.randrange(1 << m)
    if rnd.random() < 0.3:
        n = g.d(op, "bool", [g.num(c, m), t])
        f = lambda v: holds(op, c, (((v + k) % (1 << w)) >> lo) % (1 << m), m)  # noqa: E731
    else:
        n = g.d(op, "bool", [t, g.num(c, m)])
        f = lambda v: holds(op, (((v + k) % (1 << w)) >> lo) % (1 << m), c, m)  # noqa: E731
    return n, f


def random_formula(g, rnd, x, w, sums, depth):
    if depth == 0 or rnd.random() < 0.35:
        return random_atom(g, rnd, x, w, sums)
    op = rnd.choice(["not", "and", "or"])
    kids = [
        random_formula(g, rnd, x, w, sums, depth - 1)
        for _ in range(1 if op == "not" else rnd.choice([2, 2, 3]))
    ]
    n = g.d(op, "bool", [k[0] for k in kids])
    fs = [k[1] for k in kids]
    if op == "not":
        return n, lambda v: not fs[0](v)
    if op == "and":
        return n, lambda v: all(f(v) for f in fs)
    return n, lambda v: any(f(v) for f in fs)


def fuzz(checker, d, n, seed):
    spec = importlib.util.spec_from_file_location("arena_check", checker)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    rnd = random.Random(seed)
    os.makedirs(d, exist_ok=True)
    stats = {"true": 0, "false": 0, "accepted": 0, "rejected-true": 0, "unsound": 0}
    for i in range(n):
        w = rnd.randrange(1, 7)
        g = Log()
        x = g.atom("x", "bv%d" % w)
        sums = {}
        a, fa = random_formula(g, rnd, x, w, sums, 2)
        if rnd.random() < 0.5:
            b, fb = random_formula(g, rnd, x, w, sums, 2)
        else:
            # b: a's truth table as or of x = v (one more spelling, often equal)
            vs = [v for v in range(1 << w) if fa(v)]
            if rnd.random() < 0.5 and vs:
                vs.pop(rnd.randrange(len(vs)))
            if vs:
                b = g.d("or", "bool", [g.cmp("=", x, v, w) for v in vs])
            else:
                b = g.d("false", "bool")
            fb = lambda v, vs=set(vs): v in vs  # noqa: E731
        truth = all(fa(v) == fb(v) for v in range(1 << w))
        stats["true" if truth else "false"] += 1
        p = os.path.join(d, "f%d" % i)
        g.step(a, b)
        g.lines.append({"t": "q", "in": [a], "out": [b]})
        with open(p + ".log", "w") as f:
            for o in g.lines:
                f.write(json.dumps(o, separators=(",", ":")) + "\n")
        args = argparse.Namespace(
            unbound=True,
            log=p + ".log",
            rules=None,
            allow_unchecked=[],
            no_programs=False,
        )
        try:
            mod.check(args)
            ok = True
        except mod.Reject:
            ok = False
        stats["accepted"] += ok
        if ok and not truth:
            stats["unsound"] += 1
            print("UNSOUND: %s.log" % p)
        if truth and not ok:
            stats["rejected-true"] += 1
            print("REJECTED-TRUE: %s.log" % p)
    for k, v in stats.items():
        print("%s: %d" % (k, v))
    return 1 if stats["unsound"] else 0


def main():
    if sys.argv[1] == "fuzz":
        sys.exit(fuzz(sys.argv[2], sys.argv[3], int(sys.argv[4]), int(sys.argv[5])))
    scenario(sys.argv[1], sys.argv[2])


if __name__ == "__main__":
    main()
