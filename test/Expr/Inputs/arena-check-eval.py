#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""The eval rule class of utils/arena-check.py against z3.

Usage: arena-check-eval.py <arena-check.py> <z3>

For every bit-vector and Boolean operator the checker evaluates, random
arguments at widths 1-9 plus the edge values (0, 1, 2^w - 1, the sign bit;
division by zero, shifts by >= w): one query per case asserts that the
operator applied to the arguments differs from the checker's value. z3 must
answer unsat for every case (one z3 run, push / pop). Prints
`eval-z3: ok cases=<n>` or the first disagreeing case.
"""

import importlib.util
import random
import subprocess
import sys

spec = importlib.util.spec_from_file_location("arena_check", sys.argv[1])
ac = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ac)
z3 = sys.argv[2]
rng = random.Random(7)


def lit(v, w):
    return "(_ bv%d %d)" % (v, w)


BIN = [
    "bvsub",
    "bvudiv",
    "bvsdiv",
    "bvurem",
    "bvsrem",
    "bvsmod",
    "bvshl",
    "bvlshr",
    "bvashr",
]
NARY = ["bvadd", "bvmul", "bvand", "bvor", "bvxor"]
CMP = ["bvult", "bvule", "bvugt", "bvuge", "bvslt", "bvsle", "bvsgt", "bvsge"]
cases = []  # (smt term, expected smt value)
for w in range(1, 10):
    m = (1 << w) - 1
    edge = sorted({0, 1, m, 1 << (w - 1), m >> 1})

    def val(edge=edge, m=m):
        return rng.choice(edge) if rng.random() < 0.4 else rng.randint(0, m)

    for _ in range(12):
        for op in BIN + CMP:
            a, b = val(), val()
            if op in ("bvshl", "bvlshr", "bvashr") and rng.random() < 0.2:
                b = min(m, w + rng.randint(0, 2))
            v = ac.eval_op(op, w, [a, b], [w, w])
            exp = ("true" if v else "false") if op in CMP else lit(v, w)
            cases.append(("(%s %s %s)" % (op, lit(a, w), lit(b, w)), exp))
        for op in NARY:
            xs = [val() for _ in range(rng.randint(2, 4))]
            v = ac.eval_op(op, w, xs, [w] * len(xs))
            cases.append(("(%s %s)" % (op, " ".join(lit(x, w) for x in xs)), lit(v, w)))
        for op in ("bvnot", "bvneg"):
            a = val()
            cases.append(
                ("(%s %s)" % (op, lit(a, w)), lit(ac.eval_op(op, w, [a], [w]), w))
            )
        a, w2 = val(), rng.randint(1, 5)
        b = rng.randint(0, (1 << w2) - 1)
        v = ac.eval_op("concat", w + w2, [a, b], [w, w2])
        cases.append(("(concat %s %s)" % (lit(a, w), lit(b, w2)), lit(v, w + w2)))
        for op in ("zero_extend", "sign_extend"):
            k = rng.randint(0, 4)
            v = ac.eval_op(op, w + k, [a], [w])
            cases.append(("((_ %s %d) %s)" % (op, k, lit(a, w)), lit(v, w + k)))
        lo = rng.randint(0, w - 1)
        hi = rng.randint(lo, w - 1)
        v = ac.eval_op("extract", hi - lo + 1, [a], [w], (hi, lo))
        cases.append(
            ("((_ extract %d %d) %s)" % (hi, lo, lit(a, w)), lit(v, hi - lo + 1))
        )
for _ in range(40):
    xs = [rng.random() < 0.5 for _ in range(rng.randint(1, 4))]
    names = ["true" if x else "false" for x in xs]
    for op in ("and", "or", "xor"):
        if op == "xor" and len(xs) < 2:
            continue
        v = ac.eval_op(op, 0, xs, [None] * len(xs))
        cases.append(("(%s %s)" % (op, " ".join(names)), "true" if v else "false"))
    a, b = xs[0], xs[-1]
    for op in ("=>", "=", "distinct"):
        v = ac.eval_op(op, 0, [a, b], [None, None])
        cases.append(
            ("(%s %s %s)" % (op, names[0], names[-1]), "true" if v else "false")
        )

script = []
for t, exp in cases:
    script.append("(push)(assert (not (= %s %s)))(check-sat)(pop)" % (t, exp))
out = subprocess.run(
    [z3, "-in", "-smt2"],
    input="\n".join(script) + "\n",
    capture_output=True,
    text=True,
    check=False,
).stdout.split()
if len(out) != len(cases):
    sys.exit("eval-z3: z3 answered %d of %d cases" % (len(out), len(cases)))
for (t, exp), ans in zip(cases, out):
    if ans != "unsat":
        sys.exit("eval-z3: DIFF %s: checker %s, z3 %s" % (t, exp, ans))
print("eval-z3: ok cases=%d" % len(cases))
