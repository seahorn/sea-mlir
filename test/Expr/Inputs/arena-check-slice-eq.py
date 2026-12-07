# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
"""Hand-written arena logs of the class slice on Boolean sides, equations
against a constant (utils/arena-check.py, check_slice, seg_eq_lits;
docs/design/Arena.md, "Equations of extensions"), and a differential test
of that case against truth tables.

usage: arena-check-slice-eq.py <scenario> <prefix>
       arena-check-slice-eq.py fuzz <arena-check.py> <dir> <n> <seed>
A scenario writes <prefix>.log, <prefix>.in.terms, <prefix>.out.terms (one
e step a = b of class slice).

Accepted scenarios (v: bv8):
  zext-straddle   (zext8(v)[11:4] = #x0f) = (v[7:4] = #xf)
  zext-zero       (zext8(v)[15:9] = 0) = true
  zext-one        (zext8(v)[15:9] = 1) = false
  zext-plain      (zext8(v) = #x0012) = (v = #x12)
  sext-straddle   (sext8(v)[11:4] = #xf8) = (v[7:4] = #x8)
  sext-copies     (sext8(v)[15:10] = #b111111) = (v[7:7] = 1)
  sext-mixed      (sext8(v)[11:4] = #xf1) = false (the sign bit 0 and 1)
  sext-ones       (sext8(v) = #xffff) = (v = #xff)
  numeral-left    (#x0012 = zext8(v)) = (v = #x12)
Rejected:
  zext-wrong-k    (zext8(v)[11:4] = #x0f) = (v[7:4] = #xe)
  zext-not-false  (zext8(v)[15:9] = 1) = true
  sext-dropped    (sext8(v)[11:4] = #xf8) = (v[6:4] = 0)  (the sign bit lost)
  two-terms       (zext8(v) = #x0012) = (u = #x12)
  not-const       (zext8(v) = zext8(u)) = (v = u)

fuzz: n random steps over atoms v (width 1..4) and u: each side true,
false, or an equation of a view (v, u, extract, zero / sign extension,
concat, numerals) with a numeral, b often the narrowing of a (maybe
mutated); the class's verdict against the truth table over every value of
v and u. Any accepted step that is false is a failure (exit 1).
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
        self.w = {}
        self.f = {}  # node -> function of the environment (v, u)

    def d(self, op, sort, args=(), fn=None, **kw):
        n = self.n
        self.n += 1
        o = {"t": "d", "id": n, "op": op, "sort": sort}
        o.update(kw)
        o["args"] = list(args)
        self.lines.append(o)
        self.w[n] = int(sort[2:]) if sort.startswith("bv") else None
        self.f[n] = fn
        return n

    def atom(self, text, w):
        return self.d("atom", "bv%d" % w, text=text, fn=lambda env: env[text])

    def num(self, v, w):
        v %= 1 << w
        return self.d("num", "bv%d" % w, val=str(v), fn=lambda env: v)

    def true(self, t):
        return self.d("true" if t else "false", "bool", fn=lambda env: t)

    def ext(self, x, hi, lo):
        f = self.f[x]
        m = (1 << (hi - lo + 1)) - 1
        return self.d(
            "extract",
            "bv%d" % (hi - lo + 1),
            [x],
            hi=hi,
            lo=lo,
            fn=lambda env: (f(env) >> lo) & m,
        )

    def zext(self, x, k):
        f = self.f[x]
        return self.d("zero_extend", "bv%d" % (self.w[x] + k), [x], fn=f)

    def sext(self, x, k):
        f, w = self.f[x], self.w[x]

        def g(env):
            y = f(env)
            return y | (((1 << k) - 1) << w if y >> (w - 1) & 1 else 0)

        return self.d("sign_extend", "bv%d" % (w + k), [x], fn=g)

    def concat(self, xs):
        fs = [(self.f[x], self.w[x]) for x in xs]

        def g(env):
            r = 0
            for f, w in fs:
                r = (r << w) | f(env)
            return r

        return self.d("concat", "bv%d" % sum(self.w[x] for x in xs), xs, fn=g)

    def eq(self, x, y):
        fx, fy = self.f[x], self.f[y]
        return self.d("=", "bool", [x, y], fn=lambda env: fx(env) == fy(env))

    def eqk(self, x, k, left=False):
        kn = self.num(k, self.w[x])
        return self.eq(kn, x) if left else self.eq(x, kn)

    def step(self, a, b):
        self.lines.append(
            {
                "t": "e",
                "id": self.e,
                "a": a,
                "b": b,
                "rule": "bv.eq.ext",
                "class": "slice",
                "hints": [],
            }
        )
        self.e += 1

    def dump(self, path):
        with open(path, "w") as f:
            for o in self.lines:
                f.write(json.dumps(o, separators=(",", ":")) + "\n")

    def write(self, prefix, a, b):
        self.step(a, b)
        self.lines.append({"t": "q", "in": [a], "out": [b]})
        self.dump(prefix + ".log")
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


def scenario(kind, prefix):
    g = Log()
    v = g.atom("v", 8)
    if kind.startswith("zext") or kind in ("numeral-left", "two-terms", "not-const"):
        z = g.zext(v, 8)
    else:
        z = g.sext(v, 8)
    if kind in ("zext-straddle", "zext-wrong-k"):
        a = g.eqk(g.ext(z, 11, 4), 0x0F)
        b = g.eqk(g.ext(v, 7, 4), 0xE if kind == "zext-wrong-k" else 0xF)
    elif kind == "zext-zero":
        a, b = g.eqk(g.ext(z, 15, 9), 0), g.true(True)
    elif kind in ("zext-one", "zext-not-false"):
        a, b = g.eqk(g.ext(z, 15, 9), 1), g.true(kind == "zext-not-false")
    elif kind in ("zext-plain", "numeral-left"):
        a, b = g.eqk(z, 0x12, left=kind == "numeral-left"), g.eqk(v, 0x12)
    elif kind == "two-terms":
        a, b = g.eqk(z, 0x12), g.eqk(g.atom("u", 8), 0x12)
    elif kind == "not-const":
        u = g.atom("u", 8)
        a, b = g.eq(z, g.zext(u, 8)), g.eq(v, u)
    elif kind in ("sext-straddle", "sext-dropped"):
        a = g.eqk(g.ext(z, 11, 4), 0xF8)
        b = (
            g.eqk(g.ext(v, 6, 4), 0)
            if kind == "sext-dropped"
            else g.eqk(g.ext(v, 7, 4), 8)
        )
    elif kind == "sext-copies":
        a, b = g.eqk(g.ext(z, 15, 10), 0x3F), g.eqk(g.ext(v, 7, 7), 1)
    elif kind == "sext-mixed":
        a, b = g.eqk(g.ext(z, 11, 4), 0xF1), g.true(False)
    elif kind == "sext-ones":
        a, b = g.eqk(z, 0xFFFF), g.eqk(v, 0xFF)
    else:
        sys.exit("unknown scenario %s" % kind)
    g.write(prefix, a, b)


def random_view(g, rnd, v, u, n):
    """A random bit-vector term over v (width n) and u: extensions,
    extracts, concats with numerals."""
    t = v if rnd.random() < 0.8 else u
    r = rnd.random()
    if r < 0.35:
        t = g.zext(t, rnd.randrange(1, 4))
    elif r < 0.7:
        t = g.sext(t, rnd.randrange(1, 4))
    elif r < 0.85:
        parts = [t, g.num(rnd.randrange(4), 2)]
        if rnd.random() < 0.5:
            parts.reverse()
        if rnd.random() < 0.3:
            parts.append(t)
        t = g.concat(parts)
    w = g.w[t]
    if rnd.random() < 0.6:
        lo = rnd.randrange(w)
        hi = rnd.randrange(lo, w)
        t = g.ext(t, hi, lo)
    return t


def random_side(g, rnd, v, u, n):
    r = rnd.random()
    if r < 0.1:
        return g.true(rnd.random() < 0.5)
    x = random_view(g, rnd, v, u, n)
    return g.eqk(x, rnd.randrange(1 << g.w[x]), left=rnd.random() < 0.3)


def narrowing(g, rnd, a, v, n, fa):
    """b for a: a narrowing that holds (an equation of a slice of v whose
    truth table is a's), or a constant when a is one; maybe mutated."""
    envs = [{"v": x, "u": 0} for x in range(1 << n)]
    tt = [fa(e) for e in envs]
    if all(tt) or not any(tt):
        b = g.true(all(tt))
    else:
        cands = []
        for lo in range(n):
            for hi in range(lo, n):
                for k in range(1 << (hi - lo + 1)):
                    if all(
                        (((e["v"] >> lo) & ((1 << (hi - lo + 1)) - 1)) == k) == t
                        for e, t in zip(envs, tt)
                    ):
                        cands.append((hi, lo, k))
        if not cands:
            return None
        hi, lo, k = rnd.choice(cands)
        if rnd.random() < 0.2:
            k ^= 1 << rnd.randrange(hi - lo + 1)
        x = v if (lo == 0 and hi == n - 1) else g.ext(v, hi, lo)
        b = g.eqk(x, k)
    return b


def fuzz(checker, d, count, seed):
    spec = importlib.util.spec_from_file_location("arena_check", checker)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    rnd = random.Random(seed)
    os.makedirs(d, exist_ok=True)
    stats = {"true": 0, "false": 0, "accepted": 0, "rejected-true": 0, "unsound": 0}
    for i in range(count):
        n = rnd.randrange(1, 5)
        g = Log()
        v = g.atom("v", n)
        u = g.atom("u", rnd.randrange(1, 4))
        a = random_side(g, rnd, v, u, n)
        b = None
        if rnd.random() < 0.6:
            b = narrowing(g, rnd, a, v, n, g.f[a])
        if b is None:
            b = random_side(g, rnd, v, u, n)
        wu = g.w[u]
        envs = [{"v": x, "u": y} for x in range(1 << n) for y in range(1 << wu)]
        truth = all(g.f[a](e) == g.f[b](e) for e in envs)
        stats["true" if truth else "false"] += 1
        p = os.path.join(d, "f%d" % i)
        g.step(a, b)
        g.lines.append({"t": "q", "in": [a], "out": [b]})
        g.dump(p + ".log")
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
    for k, val in stats.items():
        print("%s: %d" % (k, val))
    return 1 if stats["unsound"] else 0


def main():
    if sys.argv[1] == "fuzz":
        sys.exit(fuzz(sys.argv[2], sys.argv[3], int(sys.argv[4]), int(sys.argv[5])))
    scenario(sys.argv[1], sys.argv[2])


if __name__ == "__main__":
    main()
