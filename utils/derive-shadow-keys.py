#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""Derivations of the cancellations of pair-key arithmetic with z3
(docs/design/ShadowMemories.md, 3.6; include/sea/Expr/SeaMRules.hh).

For every pointer width w in a range (default 1..8), z3 decides:

  cancel-sum  add.cancel-neg-sum: with x = x_1 + ... + x_k + cx (k = 1..3)
          and other summands r, the sum x_1 + ... + x_k + c + r + (0 - x)
          is r + (c - cx) at w bits                                (unsat)
  cancel-stride  ptrindex.cancel-neg-sum: the indices (x_i, s) and
          (0 - x, s) of a node, x = x_1 + ... + x_k + cx, add
          -cx * s to the node's numeral, any stride s (w bits); the
          rule's split of the other indices of stride s into summands
          and numerals is distributivity, not modelled here        (unsat)
  copy-diff  shadow.key-copy-diff: keys concat(B, X), concat(B, Y) of one
          base B with X = zext(x), Y = zext(y) (x, y: w bits; keys of
          2w + 1 bits), in the copy's hit (concat(B, X) - concat(B, Y))
          <u n with n <= 2^(w+1) (shadow.key-copy's bound): X - Y =
          zext(x - y) at w + 1 bits: X < Y borrows from B, so the key
          difference is at least 2^(2w+1) - 2^w, not below n      (unsat)
  copy-diff-wide  the same with any n: X < Y is in the hit, w >= 2 (at
          w = 1 no 3-bit n exceeds the difference 7)                (sat)
  copy-diff-nohit  the same without the hit: zext(a + t) - zext(a) is
          not zext(t) where a + t wraps (x = a + t, y = a)          (sat)
  copy-shared  the shared summands: x = a + t + cx, y = a + cy gives
          x - y = t + (cx - cy) at w bits                           (unsat)

The expected answers are in parentheses; any other answer is printed as a
FAIL and the exit status is 1.

Usage: derive-shadow-keys.py --z3 <z3> [--widths 1-8]
"""

import argparse
import subprocess
import sys


def bv(v, w):
    return f"(_ bv{v % (1 << w)} {w})"


def zext(e, k):
    return f"((_ zero_extend {k}) {e})"


def queries(w):
    """(name, smt2 body, expected) for pointer width w."""
    out = []
    # cancel-sum
    for k in range(1, 4):
        decl = "".join(f"(declare-const x{i} (_ BitVec {w}))" for i in range(k))
        decl += (
            f"(declare-const r (_ BitVec {w}))(declare-const c (_ BitVec {w}))"
            f"(declare-const cx (_ BitVec {w}))"
        )
        xs = " ".join(f"x{i}" for i in range(k))
        x = f"(bvadd {xs} cx)"
        lhs = f"(bvadd {xs} c r (bvsub {bv(0, w)} {x}))"
        rhs = "(bvadd r (bvsub c cx))"
        out.append(
            (f"cancel-sum k={k}", decl + f"(assert (not (= {lhs} {rhs})))", "unsat")
        )
        # the node form: sum of x_i * s and (0 - x) * s, numeral c
        decl2 = decl + f"(declare-const s (_ BitVec {w}))"
        terms = " ".join(f"(bvmul x{i} s)" for i in range(k))
        lhs2 = f"(bvadd {terms} c r (bvmul (bvsub {bv(0, w)} {x}) s))"
        rhs2 = "(bvadd r (bvsub c (bvmul cx s)))"
        out.append(
            (
                f"cancel-stride k={k}",
                decl2 + f"(assert (not (= {lhs2} {rhs2})))",
                "unsat",
            )
        )
    W = 2 * w + 1
    decl = (
        f"(declare-const B (_ BitVec {w}))(declare-const x (_ BitVec {w}))"
        f"(declare-const y (_ BitVec {w}))(declare-const n (_ BitVec {W}))"
    )
    X, Y = zext("x", 1), zext("y", 1)
    hit = f"(bvult (bvsub (concat B {X}) (concat B {Y})) n)"
    claim = f"(= (bvsub {X} {Y}) {zext('(bvsub x y)', 1)})"
    for name, bound, exp in (
        ("copy-diff", f"(assert (bvule n {bv(1 << (w + 1), W)}))", "unsat"),
        ("copy-diff-wide", "", "sat" if w >= 2 else "unsat"),
    ):
        body = decl + bound + f"(assert {hit})(assert (not {claim}))"
        out.append((name, body, exp))
    decl3 = f"(declare-const a (_ BitVec {w}))(declare-const t (_ BitVec {w}))"
    nohit = f"(= (bvsub {zext('(bvadd a t)', 1)} {zext('a', 1)}) {zext('t', 1)})"
    out.append(("copy-diff-nohit", decl3 + f"(assert (not {nohit}))", "sat"))
    decl4 = decl3 + (
        f"(declare-const cx (_ BitVec {w}))(declare-const cy (_ BitVec {w}))"
    )
    shared = "(= (bvsub (bvadd a t cx) (bvadd a cy)) (bvadd t (bvsub cx cy)))"
    out.append(("copy-shared", decl4 + f"(assert (not {shared}))", "unsat"))
    return out


def run(z3, w):
    qs = queries(w)
    text = "".join(f"{body}(check-sat)(reset)\n" for _, body, _ in qs)
    r = subprocess.run([z3, "-in"], input=text, capture_output=True, text=True)
    answers = [s for s in r.stdout.split() if s in ("sat", "unsat", "unknown")]
    ok = True
    for i, (name, _, exp) in enumerate(qs):
        got = answers[i] if i < len(answers) else "missing"
        if got == exp:
            print(f"w={w} {name}: {got}")
        else:
            ok = False
            print(f"FAIL w={w} {name}: {got}, expected {exp}")
    return ok


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--z3", default="z3")
    ap.add_argument("--widths", default="1-8")
    a = ap.parse_args()
    lo, _, hi = a.widths.partition("-")
    ok = True
    for w in range(int(lo), int(hi or lo) + 1):
        ok = run(a.z3, w) and ok
    print("derive-shadow-keys: " + ("ok" if ok else "FAIL"))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
