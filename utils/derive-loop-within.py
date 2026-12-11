#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""The footprint rule's within test, derived with z3 (docs/design/
LoopWriteRules.md, section 4.1).

An update writes the L cells o + j (j <u L) of its base's object, offsets
modulo 2^w; the declared footprint is the len cells lo + j' (j' <u len).
The update lies in the footprint iff

  spec    forall j. j <u L  =>  (o + j - lo) <u len

(a cell o + j is lo + j' for j' = o + j - lo, the only candidate modulo
2^w). The rule asserts the quantifier-free test

  within  L = 0  or  ((o - lo) <=u len  and  L <=u len - (o - lo))

For every width w in a range (default 1..8), z3 decides over symbolic
o, lo, L, len:

  exact       within = spec                                     (unsat)
  zero        without the `L = 0` disjunct, the test differs
              from spec (a write of length 0 anywhere is within)  (sat)
  start       without `(o - lo) <=u len`, it differs
              (len - (o - lo) wraps)                            (sat)
  no-wrap     the unsigned test `o >=u lo and o + L <=u lo + len`
              differs from spec (sums wrap)                     (sat)

The expected answers are in parentheses; any other answer is printed as a
FAIL and the exit status is 1. Why the test is exact at every width: for
L > 0, the cells d + j (d = o - lo, j < L) stay below len < 2^w only if
they do not wrap, so spec says d + L <= len over the integers, which is
`d <=u len and L <=u len - d`. z3 decides the quantified query quickly at
small widths only (width 64 did not finish in minutes); the argument above
covers the others.

Usage: derive-loop-within.py --z3 <z3> [--widths 1-8]
"""

import argparse
import subprocess
import sys


def bv(v, w):
    return f"(_ bv{v % (1 << w)} {w})"


def spec(w):
    return (
        f"(forall ((j (_ BitVec {w}))) (=> (bvult j L) "
        f"(bvult (bvsub (bvadd o j) lo) len)))"
    )


def within(w, zero=True, start=True):
    d = "(bvsub o lo)"
    conj = [f"(bvule L (bvsub len {d}))"]
    if start:
        conj.insert(0, f"(bvule {d} len)")
    body = conj[0] if len(conj) == 1 else f"(and {' '.join(conj)})"
    if zero:
        return f"(or (= L {bv(0, w)}) {body})"
    return body


def no_wrap(w):
    return "(and (bvuge o lo) (bvule (bvadd o L) (bvadd lo len)))"


CHECKS = [
    ("exact", lambda w: within(w), "unsat"),
    ("zero", lambda w: within(w, zero=False), "sat"),
    ("start", lambda w: within(w, start=False), "sat"),
    ("no-wrap", no_wrap, "sat"),
]


def query(w, test):
    decls = "".join(
        f"(declare-const {x} (_ BitVec {w}))\n" for x in ("o", "lo", "L", "len")
    )
    return f"{decls}(assert (not (= {test} {spec(w)})))\n(check-sat)\n"


def widths(text):
    lo, _, hi = text.partition("-")
    return range(int(lo), int(hi or lo) + 1)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--z3", required=True)
    ap.add_argument("--widths", default="1-8")
    args = ap.parse_args()
    checks = failed = 0
    for w in widths(args.widths):
        for name, test, want in CHECKS:
            out = subprocess.run(
                [args.z3, "-in", "-smt2"],
                input=query(w, test(w)),
                capture_output=True,
                text=True,
                check=False,
            ).stdout.strip()
            checks += 1
            if out != want:
                failed += 1
                print(f"FAIL: width {w} {name}: z3 says {out!r}, want {want}")
    print(f"loop-within derivations: {checks} checks, {failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
