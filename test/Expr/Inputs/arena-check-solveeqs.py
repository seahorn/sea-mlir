# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
"""Hand-written arena logs of the solve-eqs checker extensions
(docs/design/SolveEqs.md, "Checker extensions"): batch subst and
drop-def. Also the fixtures of the Lean checker's implementation.

usage: arena-check-solveeqs.py <scenario> <prefix>
writes <prefix>.log, <prefix>.in.terms, <prefix>.out.terms (the input: the
d structure of q's input roots; the output: the structure of its output
roots after the e steps' patches)

Batch subst (one e step of class subst, adv = the witness order):
  batch-ok        and(x1 = 5, x2 = x1 + y, x2 <u z, x1 <u y) ->
                  and(x1 = 5, x2 = 5 + y, 5 + y <u z, 5 <u y), adv [0, 1]:
                  accepted
  batch-order     the same with adv [1, 0]: the definition of x2 needs
                  H_1, which comes after it: rejected (e.subst)
  batch-own       and(y = y, w = 5, x <u z, w <u z) ->
                  and(x = y, w = 5, y <u z, 5 <u z), adv [1, 0]: a_0 = b_0
                  only under b_0's own pair (x, y): rejected (e.subst);
                  accepting it would be unsound (a holds with x != y)
  batch-dup       batch-ok with adv [0, 0]: rejected (e.subst)

drop-def (w steps, final phase; E replaced by true at positive positions):
  drop-ok         and(x = y + 1, y <u z) -> and(true, y <u z), var x:
                  accepted, hidden x
  drop-chain      batch-ok, then drop x2's and x1's definitions: accepted,
                  hidden x1 x2
  drop-nested     and(or(x = y + 1, p), q) -> and(or(true, p), q):
                  accepted
  drop-implies    and(p => x = y + 1, q) (the consequent): accepted
  drop-branch     ite(p, x = y + 1, q) (an ite branch): accepted
  drop-shape      b is not a with E replaced by true: rejected (w.shape)
  drop-def        E = (y <u z) is no definition of x: rejected (w.def)
  drop-occurs     x also in another conjunct (x <u z): rejected (w.occurs)
  drop-in-t       x = x + 1: x in its own term: rejected (w.occurs)
  drop-symbol     x in another conjunct through a second atom node of the
                  same symbol: rejected (w.occurs)
  drop-not        and(not (x = 1), q): rejected (w.polarity)
  drop-ite-cond   and(ite(x = 1, p, q), r): rejected (w.polarity)
  drop-iff        and(iff(x = 1, p), q): rejected (w.polarity)
  drop-xor        and(xor(x = 1, p), q): rejected (w.polarity)
  drop-antecedent and((x = 1) => p, q): rejected (w.polarity)
  drop-used       a is an argument of another node: rejected (w.used)
  drop-fork       and(x = y + 1, u = z + 1, y <u z): x dropped, then u
                  dropped from the same a: rejected (w.shape)
  drop-phase      an e step after the w step: rejected (w.phase)
  drop-roots      in_1 = and(x = 0, p), in_2 = and(x = 1, p), x dropped in
                  both (outputs and(true, p) twice are sat, the input is
                  not): rejected (q.hidden: the hidden sets overlap)
  drop-other      in_1 = and(x = 0, p), in_2 = (x <u z), x dropped in root
                  1 only: rejected (q.hidden: x in another root's input)
  drop-output     root 2's y + 1 becomes (y + x) + (1 - x) by a lin step
                  before the drop of x in root 1: rejected (q.hidden: x in
                  the output)
  drop-premise    q lists a premise over x: rejected (q.hidden)
  drop-shared-neg and(E, not E): E reached positive and negative:
                  rejected (w.polarity)
  drop-ite-both   ite(E, E, q): E as a condition and a branch: rejected
                  (w.polarity)
  drop-double-not and(not (not E), q): accepted
  drop-overlap    two roots and(p, r1), and(q, r2) without x; bool steps
                  make them and(p, r1, or(x = 0, true)) and and(q, r2,
                  or(x = 1, true)); x dropped in both: rejected (q.hidden:
                  the hidden sets overlap, x in neither input)

drop-def over several definitions in one w step ("defs"):
  mdrop-ok        and(x = y + 1, u = z + 1, y <u z) -> and(true, true,
                  y <u z): accepted, hidden u x
  mdrop-dupvar    and(x = y + 1, x = z + 1, y <u z), x twice: rejected
                  (w.def)
  mdrop-cross     and(x = y + 1, u = x + 1, y <u z): x in u's definition:
                  rejected (w.occurs)
  mdrop-nested    and(p iff (x = 1), q), E_2 = (x = 1) inside E_1:
                  rejected (w.occurs)
  mdrop-polarity  and(x = y + 1, not (u = z + 1), y <u z): rejected
                  (w.polarity)
  mdrop-overlap   root 1 drops x = 0 and u = 1, root 2 drops u = 2:
                  rejected (q.hidden)
  mdrop-absent    root 1's defs also name (u = 1, u), which a does not
                  hold; u is in root 2's input: rejected (q.hidden)
  drop-nohidden   and(x = 0, p) -> and(true, p), but q names p alone: no
                  root crosses the w step, no hidden atom, the plain claim
"""

import json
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

    def atom(self, text, sort="bv8"):
        return self.d("atom", sort, text=text)

    def num(self, v, w=8):
        return self.d("num", "bv%d" % w, val=str(v))

    def app(self, op, *args, sort=None):
        if sort is None:
            sort = "bool" if op in BOOL_OPS else "bv8"
        return self.d(op, sort, args)

    def step(self, a, b, rule, cls, adv=None):
        o = {"t": "e", "id": self.e, "a": a, "b": b, "rule": rule, "class": cls}
        if adv is not None:
            o["adv"] = list(adv)
        o["hints"] = []
        self.lines.append(o)
        self.e += 1

    def drop(self, a, b, e, var):
        self.lines.append(
            {"t": "w", "a": a, "b": b, "e": e, "var": var, "rule": "drop-def"}
        )

    def mdrop(self, a, b, defs):
        self.lines.append(
            {
                "t": "w",
                "a": a,
                "b": b,
                "defs": [list(d) for d in defs],
                "rule": "drop-def",
            }
        )

    def write(self, prefix, ins, outs, premises=None):
        q = {"t": "q", "in": ins, "out": outs}
        if premises:
            q["assume"] = premises
        self.lines.append(q)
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
        self.terms(prefix + ".in.terms", nodes, dargs, ins)
        self.terms(prefix + ".out.terms", nodes, cur, outs)

    def terms(self, path, nodes, args_of, roots):
        lines, done = ["sea-terms 1"], set()

        def visit(n):
            if n in done:
                return
            for a in args_of[n]:
                visit(a)
            done.add(n)
            o = nodes[n]
            w = [str(n), o["op"], o["sort"]]
            if o["op"] == "atom":
                w.append('"%s"' % o["text"])
            elif o["op"] == "num":
                w.append(o["val"])
            w += [str(a) for a in args_of[n]]
            lines.append(" ".join(w))

        for r in roots:
            visit(r)
        lines += ["assert %d" % r for r in roots]
        with open(path, "w") as f:
            f.write("\n".join(lines) + "\n")


BOOL_OPS = {"=", "iff", "and", "or", "not", "bvult", "xor", "=>", "true"}


def batch(g, adv):
    """batch-ok's structure; returns (a, b, nodes)."""
    x1, x2, y, z = g.atom("x1"), g.atom("x2"), g.atom("y"), g.atom("z")
    five = g.num(5)
    d1 = g.app("=", x1, five)
    s = g.app("bvadd", x1, y)
    d2 = g.app("=", x2, s)
    c1 = g.app("bvult", x2, z)
    c2 = g.app("bvult", x1, y)
    a = g.app("and", d1, d2, c1, c2)
    s2 = g.app("bvadd", five, y)
    e2 = g.app("=", x2, s2)
    f1 = g.app("bvult", s2, z)
    f2 = g.app("bvult", five, y)
    b = g.app("and", d1, e2, f1, f2)
    g.step(a, b, "solve-eqs.batch", "subst", adv)
    return a, b, dict(x1=x1, x2=x2, d1=d1, e2=e2, f1=f1, f2=f2)


def scenario(kind, prefix):
    g = Log()
    if kind in ("batch-ok", "batch-order", "batch-dup"):
        adv = {"batch-ok": [0, 1], "batch-order": [1, 0], "batch-dup": [0, 0]}
        a, b, _ = batch(g, adv[kind])
        g.write(prefix, [a], [b])
        return
    if kind == "batch-own":
        x, y, z, w = g.atom("x"), g.atom("y"), g.atom("z"), g.atom("w")
        five = g.num(5)
        a0 = g.app("=", y, y)
        dw = g.app("=", w, five)
        a2 = g.app("bvult", x, z)
        a3 = g.app("bvult", w, z)
        a = g.app("and", a0, dw, a2, a3)
        b0 = g.app("=", x, y)
        b2 = g.app("bvult", y, z)
        b3 = g.app("bvult", five, z)
        b = g.app("and", b0, dw, b2, b3)
        g.step(a, b, "solve-eqs.batch", "subst", [1, 0])
        g.write(prefix, [a], [b])
        return
    if kind == "drop-chain":
        a, b, n = batch(g, [0, 1])
        t = g.app("true")
        b2 = g.app("and", n["d1"], t, n["f1"], n["f2"])
        g.drop(b, b2, n["e2"], n["x2"])
        b3 = g.app("and", t, t, n["f1"], n["f2"])
        g.drop(b2, b3, n["d1"], n["x1"])
        g.write(prefix, [a], [b3])
        return
    x, y, z = g.atom("x"), g.atom("y"), g.atom("z")
    p, q = g.atom("p", "bool"), g.atom("q", "bool")
    one = g.num(1)
    t = g.app("true")
    if kind in ("drop-shared-neg", "drop-ite-both", "drop-double-not"):
        e = g.app("=", x, g.app("bvadd", y, one))
        if kind == "drop-shared-neg":
            a = g.app("and", e, g.app("not", e))
            b = g.app("and", t, g.app("not", t))
        elif kind == "drop-ite-both":
            a = g.app("ite", e, e, q, sort="bool")
            b = g.app("ite", t, t, q, sort="bool")
        else:
            a = g.app("and", g.app("not", g.app("not", e)), q)
            b = g.app("and", g.app("not", g.app("not", t)), q)
        g.drop(a, b, e, x)
        g.write(prefix, [a], [b])
        return
    if kind == "drop-overlap":
        r1, r2 = g.atom("r1", "bool"), g.atom("r2", "bool")
        a1, a2 = g.app("and", p, r1), g.app("and", q, r2)
        e1, e2 = g.app("=", x, g.num(0)), g.app("=", x, one)
        c1 = g.app("and", p, r1, g.app("or", e1, t))
        c2 = g.app("and", q, r2, g.app("or", e2, t))
        g.step(a1, c1, "bool.or-true", "bool")
        g.step(a2, c2, "bool.or-true", "bool")
        tt = g.app("or", t, t)
        b1, b2 = g.app("and", p, r1, tt), g.app("and", q, r2, tt)
        g.drop(c1, b1, e1, x)
        g.drop(c2, b2, e2, x)
        g.write(prefix, [a1, a2], [b1, b2])
        return
    if kind == "drop-nohidden":
        d0 = g.app("=", x, g.num(0))
        g.drop(g.app("and", d0, p), g.app("and", t, p), d0, x)
        g.write(prefix, [p], [p])
        return
    if kind in ("mdrop-overlap", "mdrop-absent"):
        u = g.atom("u")
        d0, du1 = g.app("=", x, g.num(0)), g.app("=", u, one)
        du2 = g.app("=", u, g.num(2))
        if kind == "mdrop-overlap":
            a1 = g.app("and", d0, du1, p)
            b1 = g.app("and", t, t, p)
        else:
            a1 = g.app("and", d0, p)
            b1 = g.app("and", t, p)
        g.mdrop(a1, b1, [(d0, x), (du1, u)])
        a2 = g.app("and", du2, q)
        if kind == "mdrop-overlap":
            b2 = g.app("and", t, q)
            g.drop(a2, b2, du2, u)
        else:
            b2 = a2
        g.write(prefix, [a1, a2], [b1, b2])
        return
    if kind.startswith("mdrop-"):
        u = g.atom("u")
        c = g.app("bvult", y, z)
        d1 = g.app("=", x, g.app("bvadd", y, one))
        if kind == "mdrop-nested":
            e2 = g.app("=", x, one)
            e1 = g.app("iff", p, e2)
            a = g.app("and", e1, q)
            b = g.app("and", t, q)
            g.mdrop(a, b, [(e1, p), (e2, x)])
            g.write(prefix, [a], [b])
            return
        rhs = {"mdrop-dupvar": x, "mdrop-cross": None}.get(kind, u)
        if kind == "mdrop-cross":
            d2 = g.app("=", u, g.app("bvadd", x, one))
            var2 = u
        else:
            d2 = g.app("=", rhs, g.app("bvadd", z, one))
            var2 = rhs
        e2 = g.app("not", d2) if kind == "mdrop-polarity" else d2
        a = g.app("and", d1, e2, c)
        b = g.app("and", t, g.app("not", t) if kind == "mdrop-polarity" else t, c)
        g.mdrop(a, b, [(d1, x), (d2, var2)])
        g.write(prefix, [a], [b])
        return
    if kind in ("drop-roots", "drop-other", "drop-output", "drop-premise"):
        d0 = g.app("=", x, g.num(0))
        a1 = g.app("and", d0, p)
        b1 = g.app("and", t, p)
        if kind == "drop-roots":
            d1 = g.app("=", x, one)
            a2 = g.app("and", d1, p)
            g.drop(a1, b1, d0, x)
            g.drop(a2, g.app("and", t, p), d1, x)
            g.write(prefix, [a1, a2], [b1, b1])
            return
        if kind == "drop-other":
            r2 = g.app("bvult", x, z)
            g.drop(a1, b1, d0, x)
            g.write(prefix, [a1, r2], [b1, r2])
            return
        if kind == "drop-output":
            t2 = g.app("bvadd", y, one)
            r2 = g.app("bvult", t2, z)
            # y + 1 = (y + x) + (1 - x): a lin step that brings x into root 2
            t3 = g.app("bvadd", g.app("bvadd", y, x), g.app("bvsub", one, x))
            g.step(t2, t3, "lin.sum", "lin")
            g.drop(a1, b1, d0, x)
            g.write(prefix, [a1, r2], [b1, r2])
            return
        g.drop(a1, b1, d0, x)  # drop-premise
        g.write(prefix, [a1], [b1], premises=[["nonzero", x]])
        return
    if kind in ("drop-not", "drop-ite-cond", "drop-iff", "drop-xor", "drop-antecedent"):
        e = g.app("=", x, one)
        wrap = {
            "drop-not": lambda u: g.app("not", u),
            "drop-ite-cond": lambda u: g.app("ite", u, p, q, sort="bool"),
            "drop-iff": lambda u: g.app("iff", u, p),
            "drop-xor": lambda u: g.app("xor", u, p),
            "drop-antecedent": lambda u: g.app("=>", u, p),
        }[kind]
        a = g.app("and", wrap(e), q)
        g.drop(a, g.app("and", wrap(t), q), e, x)
        g.write(prefix, [a], [g.lines[-1]["b"]])
        return
    c = g.app("bvult", y, z)
    d = g.app("=", x, g.app("bvadd", y, one))
    if kind == "drop-in-t":
        d = g.app("=", x, g.app("bvadd", x, one))
    if kind in ("drop-occurs", "drop-symbol"):
        xx = x if kind == "drop-occurs" else g.atom("x")
        c = g.app("bvult", xx, z)
    if kind in ("drop-nested", "drop-implies", "drop-branch"):
        wrap = {
            "drop-nested": lambda u: g.app("and", g.app("or", u, p), q),
            "drop-implies": lambda u: g.app("and", g.app("=>", p, u), q),
            "drop-branch": lambda u: g.app("ite", p, u, q, sort="bool"),
        }[kind]
        a = wrap(d)
        b = wrap(t)
        g.drop(a, b, d, x)
        g.write(prefix, [a], [b])
        return
    a = g.app("and", d, c)
    b = g.app("and", t, c)
    if kind == "drop-shape":
        g.drop(a, g.app("and", c, c), d, x)
        g.write(prefix, [a], [g.lines[-1]["b"]])
        return
    if kind == "drop-def":
        b = g.app("and", d, t)
        g.drop(a, b, c, x)
        g.write(prefix, [a], [b])
        return
    if kind == "drop-used":
        n = g.app("not", a)
        g.drop(a, b, d, x)
        g.write(prefix, [a, n], [b, n])
        return
    if kind == "drop-fork":
        # and(x = y + 1, u = z + 1, y <u z): each drop alone is fine, both
        # out of a are a fork
        u = g.atom("u")
        du = g.app("=", u, g.app("bvadd", z, one))
        a = g.app("and", d, du, c)
        b = g.app("and", t, du, c)
        g.drop(a, b, d, x)
        g.drop(a, g.app("and", d, t, c), du, u)
        g.write(prefix, [a], [b])
        return
    g.drop(a, b, d, x)
    if kind == "drop-phase":
        # any e step after the first w step
        two = g.app("bvadd", one, one)
        g.step(two, g.num(2), "eval.fold", "eval")
    g.write(prefix, [a], [b])


SCENARIOS = [
    "batch-ok",
    "batch-order",
    "batch-own",
    "batch-dup",
    "drop-ok",
    "drop-chain",
    "drop-nested",
    "drop-implies",
    "drop-branch",
    "drop-shape",
    "drop-def",
    "drop-occurs",
    "drop-in-t",
    "drop-symbol",
    "drop-not",
    "drop-ite-cond",
    "drop-iff",
    "drop-xor",
    "drop-antecedent",
    "drop-used",
    "drop-fork",
    "drop-phase",
    "drop-roots",
    "drop-other",
    "drop-output",
    "drop-premise",
    "drop-shared-neg",
    "drop-ite-both",
    "drop-double-not",
    "drop-overlap",
    "mdrop-ok",
    "mdrop-dupvar",
    "mdrop-cross",
    "mdrop-nested",
    "mdrop-polarity",
    "mdrop-overlap",
    "mdrop-absent",
    "drop-nohidden",
]

if __name__ == "__main__":
    if len(sys.argv) != 3 or sys.argv[1] not in SCENARIOS:
        sys.exit("usage: arena-check-solveeqs.py <%s> <prefix>" % "|".join(SCENARIOS))
    scenario(sys.argv[1], sys.argv[2])
