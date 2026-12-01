# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
"""Hand-written arena logs and their dumps for utils/arena-check.py:
constant arrays (bound by domain, opaque to the rule classes) and
cmp.ite-push steps under a shared path condition too wide for the bool
class's truth table.

usage: arena-check-gaps.py <scenario> <prefix>
writes <prefix>.log, <prefix>.in.smt2, <prefix>.out.smt2

Scenarios:
  carray          select(K(1 + 1), i) = x, the fold 1 + 1 = 2 inside the
                  constant array: accepted
  carray-select   the wrong step select(K(2), i) = 3: rejected
  carray-domain   the log's const-array has the domain bv(32), the dumps
                  bv64: rejected by the binding
  carray-sort     a const-array whose first argument is not a domain sort
                  atom: rejected at its d step
  push N          (ite(P, 0, ite(C, x, 0)) = 0) pushed into its ites, P an
                  `or` of N conjunctions sharing one atom: accepted
  push-wrong N    the same with the leaf (0 = 0) made false: rejected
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

    def write(self, path, ins, outs):
        self.lines.append({"t": "q", "in": ins, "out": outs})
        with open(path, "w") as f:
            for o in self.lines:
                f.write(json.dumps(o, separators=(",", ":")) + "\n")


def dump(path, decls, asserts):
    with open(path, "w") as f:
        for name, sort in decls:
            f.write("(declare-fun %s () %s)\n" % (name, sort))
        for a in asserts:
            f.write("(assert %s)\n" % a)
        f.write("(check-sat)\n")


ARR = "(Array (_ BitVec 64) (_ BitVec 8))"
K = "((as const %s) %%s)" % ARR


def carray(prefix, kind):
    g = Log()
    i = g.atom("i", "bv64")
    x = g.atom("x", "bv8")
    dom = g.atom("bv(32)" if kind == "carray-domain" else "bv(64)", "other")
    one = g.num(1, 8)
    two = g.num(2, 8)
    three = g.num(3, 8)
    s = g.d("bvadd", "bv8", [one, one])
    first = x if kind == "carray-sort" else dom
    k = g.d("const-array", "?", [first, s], opaque=True)
    sel = g.d("select", "?", [k, i], opaque=True)
    eq = g.d("=", "bool", [sel, x])
    g.step(s, two, "eval.fold", "eval")
    out = eq
    if kind == "carray-select":
        # a read of K(2) is 2, not 3; the classes do not read arrays, so the
        # step is rejected whatever its label
        g.step(sel, three, "eval.fold", "eval")
    g.write(prefix + ".log", [eq], [out])
    decls = [("i", "(_ BitVec 64)"), ("x", "(_ BitVec 8)")]
    dump(
        prefix + ".in.smt2",
        decls,
        ["(= (select %s i) x)" % (K % "(bvadd #x01 #x01)")],
    )
    dump(prefix + ".out.smt2", decls, ["(= (select %s i) x)" % (K % "#x02")])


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
    inner = g.d("ite", "bv32", [c, x, zero])
    outer = g.d("ite", "bv32", [big, zero, inner])
    a = g.d("=", "bool", [outer, zero])
    t = g.d("true", "bool")
    leaf = g.d("=", "bool", [x, zero])
    last = g.d("false", "bool") if kind == "push-wrong" else t
    binner = g.d("ite", "bool", [c, leaf, last])
    b = g.d("ite", "bool", [big, t, binner])
    g.step(a, b, "cmp.ite-push", "bool")
    g.write(prefix + ".log", [a], [b])
    decls = [("q", "Bool"), ("c0", "Bool"), ("x", "(_ BitVec 32)")]
    decls += [("p%d" % j, "Bool") for j in range(width)]
    P = "(or %s)" % " ".join("(and p%d q)" % j for j in range(width))
    C = "(and c0 q)"
    z = "#x00000000"
    dump(
        prefix + ".in.smt2",
        decls,
        ["(= (ite %s %s (ite %s x %s)) %s)" % (P, z, C, z, z)],
    )
    dump(
        prefix + ".out.smt2",
        decls,
        [
            "(ite %s true (ite %s (= x %s) %s))"
            % (P, C, z, "false" if kind == "push-wrong" else "true")
        ],
    )


def main():
    kind, prefix = sys.argv[1], sys.argv[2]
    if kind.startswith("carray"):
        carray(prefix, kind)
    elif kind in ("push", "push-wrong"):
        push(prefix, kind, int(sys.argv[3]))
    else:
        sys.exit("unknown scenario %s" % kind)


if __name__ == "__main__":
    main()
