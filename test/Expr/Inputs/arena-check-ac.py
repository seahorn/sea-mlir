# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
"""The complement law of the class ac (utils/arena-check.py, check_ac)
against truth tables.

usage: arena-check-ac.py log <case> <and|or|xor> <file.log>
       arena-check-ac.py fuzz <arena-check.py> <dir> <n> <seed>
log writes one step a = b, x = op(p, q), zero = false (and, xor) or true
(or):
  post   op(x, not x) = zero
  pre    op(not x, x) = zero
  deep   op(op(x, r), not x) = zero
  open   op(x, not x) = op(p, q, not x)
  other  op(x, not(op(p, r))) = zero: not valid (p, q true, r false for and)
  xor    op(x, not x) = zero for op = xor: not valid (it is true)
  swap   y = op(p, r): op(x, not y) = op(y, not x): not valid
  class  x2 = op(q, p), a step x2 = x, then op(x2, not x) = zero
fuzz: n random steps a = b over three Boolean atoms: a an and / or tree with
negations of its own subterms and of others, b true, false or another tree.
Truth is over every value of the atoms. Prints the counts; a step
the class accepts that is false is a failure (exit 1).
"""

import argparse
import importlib.util
import itertools
import json
import os
import random
import sys


def write_log(case, op, path):
    lines = [{"t": "arena", "version": 1}]

    def node(o, args=(), **kw):
        lines.append({"t": "d", "id": len(lines) - 1, "op": o, "sort": "bool", **kw})
        lines[-1]["args"] = list(args)
        return len(lines) - 2

    p, q, r = (node("atom", text=t) for t in "pqr")

    def step(a, b):
        i = sum(o["t"] == "e" for o in lines)
        e = {"t": "e", "id": i, "a": a, "b": b, "rule": "bool.and-or"}
        lines.append({**e, "class": "ac(%s)" % op, "hints": []})

    x = node(op, [p, q])
    y = x
    if case == "class":
        y = node(op, [q, p])
        step(y, x)
    n = node("not", [node(op, [p, r]) if case == "other" else x])
    if case == "deep":
        y = node(op, [x, r])
    if case == "swap":
        z = node(op, [p, r])
        a = node(op, [x, node("not", [z])])
    else:
        a = node(op, [n, y] if case == "pre" else [y, n])
    if case == "open":
        b = node(op, [p, q, n])
    elif case == "swap":
        b = node(op, [z, n])
    else:
        b = node("true" if op == "or" else "false")
    step(a, b)
    lines.append({"t": "q", "in": [a], "out": [b]})
    with open(path, "w") as f:
        f.writelines(json.dumps(o, separators=(",", ":")) + "\n" for o in lines)


class Nodes:
    """The d lines of a log over the atoms p, q, r, with their truth tables."""

    def __init__(self, lines, tab, vals):
        self.lines, self.tab, self.vals = lines, tab, vals

    def add(self, op, args=(), **kw):
        n = len(self.tab)
        self.lines.append({"t": "d", "id": n, "op": op, "sort": "bool", **kw})
        self.lines[-1]["args"] = list(args)
        ts = [self.tab[x] for x in args]
        if op == "atom":
            t = tuple(v[n] for v in self.vals)
        elif op in ("true", "false"):
            t = (op == "true",) * len(self.vals)
        elif op == "not":
            t = tuple(not v for v in ts[0])
        else:
            t = tuple((all if op == "and" else any)(vs) for vs in zip(*ts))
        self.tab.append(t)
        return n


def fuzz(checker, d, n, seed):
    spec = importlib.util.spec_from_file_location("arena_check", checker)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    rnd = random.Random(seed)
    os.makedirs(d, exist_ok=True)
    stats = {"true": 0, "false": 0, "accepted": 0, "complement": 0, "unsound": 0}
    vals = list(itertools.product((False, True), repeat=3))
    for i in range(n):
        lines, tab = [{"t": "arena", "version": 1}], []
        node = Nodes(lines, tab, vals).add
        for name in "pqr":
            node("atom", text=name)
        op = rnd.choice(["and", "or"])
        top = []
        for _ in range(rnd.randrange(3, 9)):
            k = rnd.choice([op, op, op, "not", "not", "and", "or"])
            args = [rnd.randrange(len(tab)) for _ in range(1 if k == "not" else 2)]
            x = node(k, args)
            if k == op:
                top.append(x)
        if not top:
            continue
        a = top[-1]
        b = rnd.choice([node("false"), node("true"), rnd.randrange(3), rnd.choice(top)])
        if a == b:
            continue
        truth = tab[a] == tab[b]
        stats["true" if truth else "false"] += 1
        e = {"t": "e", "id": 0, "a": a, "b": b, "rule": "bool.and-or"}
        e.update({"class": "ac(%s)" % op, "hints": []})
        lines += [e, {"t": "q", "in": [a], "out": [b]}]
        p = os.path.join(d, "f%d.log" % i)
        with open(p, "w") as f:
            f.writelines(json.dumps(o, separators=(",", ":")) + "\n" for o in lines)
        args = argparse.Namespace(
            unbound=True, log=p, rules=None, allow_unchecked=[], no_programs=False
        )
        try:
            mod.check(args)
        except mod.Reject as why:
            if why.kind != "e.ac":  # e.g. e.cycle: the class accepted it
                stats["accepted"] += 1
                if not truth:
                    stats["unsound"] += 1
            continue
        stats["accepted"] += 1
        const = lines[1 + b]["op"] == ("false" if op == "and" else "true")
        stats["complement"] += const
        if not truth:
            stats["unsound"] += 1
            print("UNSOUND: %s" % p)
    for k, v in stats.items():
        print("%s: %d" % (k, v))
    return 1 if stats["unsound"] else 0


if __name__ == "__main__":
    if sys.argv[1] == "log":
        sys.exit(write_log(*sys.argv[2:5]))
    sys.exit(fuzz(sys.argv[2], sys.argv[3], int(sys.argv[4]), int(sys.argv[5])))
