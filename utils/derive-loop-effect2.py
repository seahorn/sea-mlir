#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""The formulas of the effect over two loops, derived with z3
(docs/design/LoopWriteRules.md, section 4.2, "Several loops"; sea-bed's
two_loop_effect, SeaBed/Shallow/LoopWriteMulti.lean).

Offsets are from the base b, modulo 2^w; ranks are w-bit too. Round r
of the two loops has L1's tile [lo, lo + len) and L2's [lo2, lo2 + len2);
the next round's L1 tile starts at lo1n. The cells before a tile that
starts at x, from lo0 = tile.lo_1(0):

  P(x, e)  :=  (e - lo0) <u (x - lo0)

The rule asserts at each loop.next (sea.loop.rank.step)

  step    r1 = r + 1  and  r + 1 >u r

and at L1's loop.next (sea.loop.adjacent)

  adj     lo2 = lo + len  and  lo + len >=u lo  and
          lo1n = lo2 + len2  and  lo2 + len2 >=u lo2

For every width w in a range (default 1..8), z3 decides over symbolic
values:

  rank-step        `step` is the Nat step of the Lean statement (hrank:
                   rank s' = rank s + 1, rank : Nat): r1.toNat =
                   r.toNat + 1                                    (unsat)
  rank-step-wrap   without `r + 1 >u r` it is not (r = 2^w - 1)   (sat)
  adjacent         each conjunct pair of `adj` is hadj's: lo2.toNat =
                   lo.toNat + len.toNat (and so for lo1n)          (unsat)
  adjacent-wrap    without the no-wrap conjunct it is not          (sat)
  ascend           lo >=u lo0 and `adj` give lo1n >=u lo0          (unsat)
  union            lo >=u lo0 and `adj` give
                   P(lo1n, e) = P(lo, e) or e in L1's tile or e in
                   L2's tile: a round adds exactly its two tiles   (unsat)
  union-wrap       without the no-wrap conjuncts, it differs       (sat)
  empty            P(lo0, e) is false                              (unsat)
  set-cells        the box.set at b + lo0 with n = end - lo0, end =
                   tile.lo_1(T), writes cell b + e iff P(end, e)   (unsat)

The expected answers are in parentheses; any other answer is printed as a
FAIL and the exit status is 1. Together, by induction over the rounds
(sea-bed's tiles2_union and painted_loop): after L1 and L2 ran T rounds
each, the cells written are P(tile.lo_1(T), .), each with value (the
value obligation of each loop), so the box.set writes exactly those
cells with those values. The trip counts: L1 runs T = trips_1 rounds
(rank = T at its exit, rank 0 at its start, one step per round), L2
trips_2 = T (asserted after L2). Width 64 follows by the same identities,
which hold at every width.

Usage: derive-loop-effect2.py --z3 <z3> [--widths 1-8]
"""

import argparse
import subprocess
import sys


def ext(x):
    return f"((_ zero_extend 1) {x})"


def prefix(x):
    return f"(bvult (bvsub e lo0) (bvsub {x} lo0))"


def in_tile(lo, len_):
    return f"(bvult (bvsub e {lo}) {len_})"


def adj(nowrap=True):
    c = ["(= lo2 (bvadd lo len))", "(= lo1n (bvadd lo2 len2))"]
    if nowrap:
        c += ["(bvuge (bvadd lo len) lo)", "(bvuge (bvadd lo2 len2) lo2)"]
    return f"(and {' '.join(c)})"


def check_rank_step(nowrap):
    step = "(= r1 (bvadd r (_ bv1 W)))"
    if nowrap:
        step = f"(and {step} (bvugt (bvadd r (_ bv1 W)) r))"
    nat = f"(= {ext('r1')} (bvadd {ext('r')} (_ bv1 W1)))"
    return f"(not (= {step} {nat}))"


def check_adjacent(nowrap):
    bvside = "(= lo2 (bvadd lo len))"
    if nowrap:
        bvside = f"(and {bvside} (bvuge (bvadd lo len) lo))"
    nat = f"(= {ext('lo2')} (bvadd {ext('lo')} {ext('len')}))"
    return f"(not (= {bvside} {nat}))"


def check_ascend():
    return f"(and (bvuge lo lo0) {adj()} (not (bvuge lo1n lo0)))"


def union(nowrap=True):
    rhs = f"(or {prefix('lo')} {in_tile('lo', 'len')} {in_tile('lo2', 'len2')})"
    return f"(and (bvuge lo lo0) {adj(nowrap)} (not (= {prefix('lo1n')} {rhs})))"


def check_set_cells():
    k = "(bvsub (bvadd b e) (bvadd b lo0))"
    return f"(not (= (bvult {k} (bvsub end lo0)) {prefix('end')}))"


CHECKS = [
    ("rank-step", lambda: check_rank_step(True), "unsat"),
    ("rank-step-wrap", lambda: check_rank_step(False), "sat"),
    ("adjacent", lambda: check_adjacent(True), "unsat"),
    ("adjacent-wrap", lambda: check_adjacent(False), "sat"),
    ("ascend", check_ascend, "unsat"),
    ("union", lambda: union(), "unsat"),
    ("union-wrap", lambda: union(nowrap=False), "sat"),
    ("empty", lambda: prefix("lo0"), "unsat"),
    ("set-cells", check_set_cells, "unsat"),
]


def query(w, formula):
    decls = "".join(
        f"(declare-const {x} (_ BitVec {w}))\n"
        for x in ("r", "r1", "lo0", "lo", "len", "lo2", "len2", "lo1n", "e", "b", "end")
    )
    formula = formula.replace("W1)", f"{w + 1})").replace("W)", f"{w})")
    return f"{decls}(assert {formula})\n(check-sat)\n"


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
        for name, formula, want in CHECKS:
            out = subprocess.run(
                [args.z3, "-in", "-smt2"],
                input=query(w, formula()),
                capture_output=True,
                text=True,
                check=False,
            ).stdout.strip()
            checks += 1
            if out != want:
                failed += 1
                print(f"FAIL: width {w} {name}: z3 says {out!r}, want {want}")
    print(f"loop-effect2 derivations: {checks} checks, {failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
