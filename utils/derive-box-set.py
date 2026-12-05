#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""Derivations of the sea.box.set semantics with z3 (docs/design/BoxSet.md).

For every index width w in a range (default 1..8) and every stride
s = 2^a with a <= w, z3 decides, over symbolic p, j, n, the memory M and an
uninterpreted body f (i64 -> i8):

  def(n)[j] = (aligned(k) and zext64(k >>u a) <u n) ? f(zext64(k >>u a)) : M[j]
  with k = j - p (w bits), aligned(k) = (k[a-1:0] = 0) for a >= 1, true for a = 0

  loop    def(n) = the store loop  M[p + s*t := f(t)] for t = 0 .. n-1,
          for every n <= 2^(w-a)                                  (unsat)
  clamp   def(n) = def(min(n, 2^(w-a))) for every 64-bit n        (unsat)
  wraps   the store loop of 2^(w-a) + 1 iterations differs from
          def (the loop overwrites cell p): the clamp is a choice, a < w (sat)
  index   k = s*t, t < 2^(w-a)  =>  aligned(k) and idx(k) = t      (unsat)
  onto    aligned(k)  =>  k = s * idx(k)                          (unsat)
  expand  the store chain of sea-expand-box-set at constant n
          (min(n, 2^(w-a)) stores at p + (s*t mod 2^w)) = def(n), for
          every n <= 2^(w-a) + 2                                   (unsat)

The expected answers are in parentheses; any other answer is printed as a
FAIL and the exit status is 1. One z3 process per width (push / pop).

Usage: derive-box-set.py --z3 <z3> [--widths 1-8]
"""

import argparse
import subprocess
import sys


def bv(v, w):
    return f"(_ bv{v % (1 << w)} {w})"


def zext64(e, w):
    return e if w == 64 else f"((_ zero_extend {64 - w}) {e})"


def idx(w, a):
    """k >>u a, as a w-bit term (0 for a = w: a shift by the width)."""
    return f"(bvlshr k {bv(a, w)})"


def aligned(w, a):
    return "true" if a == 0 else f"(= ((_ extract {a - 1} 0) k) {bv(0, a)})"


def definition(w, a, n):
    i = zext64(idx(w, a), w)
    return (
        f"(let ((k (bvsub j p))) (ite (and {aligned(w, a)} (bvult {i} {n})) "
        f"(f {i}) (select M j)))"
    )


def store_loop(w, a, count):
    """The store chain M[p + s*t := f(t)] for t < count (offsets mod 2^w)."""
    t = "M"
    for k in range(count):
        t = f"(store {t} (bvadd p {bv((k << a), w)}) (f {bv(k, 64)}))"
    return t


def queries(w):
    """(name, expected, smt) per check at width w."""
    decl = (
        f"(declare-const p (_ BitVec {w}))(declare-const j (_ BitVec {w}))"
        f"(declare-const n (_ BitVec 64))"
        f"(declare-const M (Array (_ BitVec {w}) (_ BitVec 8)))"
        f"(declare-fun f ((_ BitVec 64)) (_ BitVec 8))"
        f"(declare-const t (_ BitVec 64))"
    )
    out = []
    for a in range(0, w + 1):
        cap = 1 << (w - a)
        for n0 in range(0, cap + 1):
            out.append(
                (
                    f"loop w={w} a={a} n={n0}",
                    "unsat",
                    decl + f"(assert (not (= (select {store_loop(w, a, n0)} j) "
                    f"{definition(w, a, bv(n0, 64))})))",
                )
            )
        clamp = f"(ite (bvult n {bv(cap, 64)}) n {bv(cap, 64)})"
        out.append(
            (
                f"clamp w={w} a={a}",
                "unsat",
                decl + f"(assert (not (= {definition(w, a, 'n')} "
                f"{definition(w, a, clamp)})))",
            )
        )
        if a < w:
            out.append(
                (
                    f"wraps w={w} a={a}",
                    "sat",
                    decl + f"(assert (not (= (select {store_loop(w, a, cap + 1)} j) "
                    f"{definition(w, a, bv(cap + 1, 64))})))",
                )
            )
        kt = f"(bvmul {bv(1 << a, w)} ((_ extract {w - 1} 0) t))"
        out.append(
            (
                f"index w={w} a={a}",
                "unsat",
                decl
                + f"(assert (bvult t {bv(cap, 64)}))"
                + f"(assert (let ((k {kt})) (not (and {aligned(w, a)} "
                f"(= {zext64(idx(w, a), w)} t)))))",
            )
        )
        out.append(
            (
                f"onto w={w} a={a}",
                "unsat",
                decl
                + f"(declare-const k (_ BitVec {w}))"
                + f"(assert {aligned(w, a)})"
                + f"(assert (not (= k (bvmul {bv(1 << a, w)} {idx(w, a)}))))",
            )
        )
        for n0 in range(0, cap + 3):
            out.append(
                (
                    f"expand w={w} a={a} n={n0}",
                    "unsat",
                    decl
                    + f"(assert (not (= (select {store_loop(w, a, min(n0, cap))} j) "
                    f"{definition(w, a, bv(n0, 64))})))",
                )
            )
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--z3", default="z3")
    ap.add_argument("--widths", default="1-8")
    args = ap.parse_args()
    lo, _, hi = args.widths.partition("-")
    widths = range(int(lo), int(hi or lo) + 1)
    bad = total = 0
    for w in widths:
        qs = queries(w)
        text = "".join(f"(push){q}(check-sat)(pop)\n" for _, _, q in qs)
        run = subprocess.run(
            [args.z3, "-in"], input=text, capture_output=True, text=True
        )
        got = run.stdout.split()
        if len(got) != len(qs):
            sys.exit(
                f"z3 at w={w}: {len(got)} answers for {len(qs)} queries\n"
                f"{run.stderr}{run.stdout[:2000]}"
            )
        for (name, want, _), g in zip(qs, got):
            total += 1
            if g != want:
                bad += 1
                print(f"FAIL {name}: expected {want}, z3 says {g}")
    print(f"box-set derivations: {total} checks, {bad} failed")
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
