#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""Derivations of sea-instantiate-assumes with z3 (docs/design/LoopWriteRules.md,
section 5.2; lib/Transforms/InstantiateAssumes.cpp).

For an index width n (default 4..12; the pass uses 64), entries of w = 2^a
bytes (w <= 8, w <= 2^(n-1)) and loads of w' bytes (w' in 1, 2, 4, 8), z3
decides, over symbolic values:

  domain    the domain assert, with dereferenceable(c, L) = nonnull and
            off <=u size and L <=u size - off (SeaOps.td),
              N == 0 or (N <=u (2^n - 1) /u w and dereferenceable(c, w*N))
            is equivalent to: N == 0, or c is not null and every cell of
            every entry, off + w*k + j for k < N, j < w, is below size
            without wrap (as an integer: off + w*N <= size)        (unsat)
  wrap      the same without the bound on N is not equivalent: some N
            wraps w*N (w > 1)                                       (sat)
  entry     no entry of D = [0, N) wraps when the domain assert holds:
            k < N, j < w => (w*k + j) /u w = k (as n-bit values)    (unsat)
  disjoint  entries k != k' in D share no cell                      (unsat)
  straddle  the entries a load of w' bytes at offset tau touches,
            {(tau + j) /u w : j < w'} (modular), are the entries at the
            offsets J = {0, w, 2w, ... < w'} u {w' - 1}; w and w' powers
            of two only (for w = 3 the modular claim is false: a wrapped
            cell offset restarts at entry 0)                       (unsat)
  indomain  every entry of D the load touches is one of the J entries:
            with the domain bound N <=u (2^n - 1) /u w, j < w' and
            (tau + j) /u w <u N, (tau + j) /u w is (tau + j') /u w for
            some j' in J; for every w in 1..8 and w' in 1..16 (the pass
            takes any whole-byte width)                             (unsat)
  domain1   with lo = 0 and step = 1 the box's trip count (BoxAll.md:
            0 if ub <=u lo, else (ub - lo - 1) /u step + 1) is ub, and
            k = lo + step*t with t < trip  iff  k <u ub            (unsat)
  keyed     on a keyed or address-indexed memory, key(k) = a + k: the
            term of a load at address x is tau = x - a, and
            key(tau) = x; distinct k give distinct cells           (unsat)

straddle and indomain are the cross-check at small widths of the fact the
pass relies on at 64 bits, which the lemma modules of
utils/gen-straddle-lemmas.py prove (gate utils/check-straddle-lemmas.py,
entries w <= 8 and loads w' <= 16).

The expected answers are in parentheses; any other answer is printed as a
FAIL and the exit status is 1.

Usage: derive-instances.py --z3 <z3> [--widths 4-12]
"""

import argparse
import subprocess
import sys


def bv(v, n):
    return f"(_ bv{v % (1 << n)} {n})"


def offsets(w, wl):
    """The offsets J whose entries cover a load of wl bytes (entries of w)."""
    js = sorted(set(range(0, wl, w)) | {wl - 1})
    return js


def queries(n):
    """(name, expected, smt-lib text) per query at width n."""
    out = []
    big = 2 * n + 4

    def z(e):
        return f"((_ zero_extend {big - n}) {e})"

    for a in range(0, 4):
        w = 1 << a
        if w > (1 << (n - 1)):
            continue
        decl = (
            f"(declare-const N (_ BitVec {n}))(declare-const off (_ BitVec {n}))"
            f"(declare-const size (_ BitVec {n}))(declare-const nonnull Bool)"
        )
        L = f"(bvmul {bv(w, n)} N)"
        deref = f"(and nonnull (bvule off size) (bvule {L} (bvsub size off)))"
        bound = f"(bvule N (bvudiv {bv((1 << n) - 1, n)} {bv(w, n)}))"
        lhs = f"(or (= N {bv(0, n)}) (and {bound} {deref}))"
        rhs = (
            f"(or (= N {bv(0, n)}) (and nonnull "
            f"(bvule (bvadd {z('off')} (bvmul {bv(w, big)} {z('N')})) {z('size')})))"
        )
        out.append((f"domain w={w}", "unsat", f"{decl}(assert (not (= {lhs} {rhs})))"))
        naive = f"(or (= N {bv(0, n)}) {deref})"
        out.append(
            (
                f"wrap w={w}",
                "sat" if w > 1 else "unsat",
                f"{decl}(assert (not (= {naive} {rhs})))",
            )
        )
        ek = (
            f"(declare-const N (_ BitVec {n}))(declare-const k (_ BitVec {n}))"
            f"(declare-const j (_ BitVec {n}))"
            f"(assert {bound})(assert (bvult k N))(assert (bvult j {bv(w, n)}))"
            f"(assert (not (= (bvudiv (bvadd (bvmul {bv(w, n)} k) j) {bv(w, n)}) k)))"
        )
        out.append((f"entry w={w}", "unsat", ek))
        dj = (
            f"(declare-const N (_ BitVec {n}))(declare-const k (_ BitVec {n}))"
            f"(declare-const k2 (_ BitVec {n}))(declare-const j (_ BitVec {n}))"
            f"(declare-const j2 (_ BitVec {n}))"
            f"(assert {bound})(assert (bvult k N))(assert (bvult k2 N))"
            f"(assert (not (= k k2)))"
            f"(assert (bvult j {bv(w, n)}))(assert (bvult j2 {bv(w, n)}))"
            f"(assert (= (bvadd (bvmul {bv(w, n)} k) j) "
            f"(bvadd (bvmul {bv(w, n)} k2) j2)))"
        )
        out.append((f"disjoint w={w}", "unsat", dj))
        for wl in (1, 2, 4, 8):
            if wl > (1 << (n - 1)):
                continue

            def ent(j, w=w):
                return f"(bvudiv (bvadd tau {bv(j, n)}) {bv(w, n)})"

            js = offsets(w, wl)
            covered = " ".join(
                f"(= (bvudiv (bvadd tau jj) {bv(w, n)}) {ent(j)})" for j in js
            )
            q = (
                f"(declare-const tau (_ BitVec {n}))(declare-const jj (_ BitVec {n}))"
                f"(assert (bvult jj {bv(wl, n)}))"
                f"(assert (not (or {covered})))"
            )
            out.append((f"straddle w={w} load={wl}", "unsat", q))
    for w in range(1, 9):
        if w > (1 << (n - 1)):
            continue
        bound = f"(bvule N (bvudiv {bv((1 << n) - 1, n)} {bv(w, n)}))"
        for wl in range(1, 17):
            if wl > (1 << (n - 1)):
                continue
            e = f"(bvudiv (bvadd tau jj) {bv(w, n)})"
            covered = " ".join(
                f"(= {e} (bvudiv (bvadd tau {bv(j, n)}) {bv(w, n)}))"
                for j in offsets(w, wl)
            )
            q = (
                f"(declare-const N (_ BitVec {n}))"
                f"(declare-const tau (_ BitVec {n}))(declare-const jj (_ BitVec {n}))"
                f"(assert {bound})(assert (bvult jj {bv(wl, n)}))"
                f"(assert (bvult {e} N))"
                f"(assert (not (or {covered})))"
            )
            out.append((f"indomain w={w} load={wl}", "unsat", q))
    # domain1: lo = 0, step = 1
    trip = f"(ite (bvule ub {bv(0, n)}) {bv(0, n)} (bvadd (bvudiv (bvsub (bvsub ub {bv(0, n)}) {bv(1, n)}) {bv(1, n)}) {bv(1, n)}))"
    q = (
        f"(declare-const ub (_ BitVec {n}))(declare-const k (_ BitVec {n}))"
        f"(assert (not (and (= {trip} ub) "
        f"(= (exists ((t (_ BitVec {n}))) (and (bvult t {trip}) "
        f"(= k (bvadd {bv(0, n)} (bvmul {bv(1, n)} t))))) (bvult k ub)))))"
    )
    out.append(("domain1", "unsat", q))
    q = (
        f"(declare-const a (_ BitVec {n}))(declare-const x (_ BitVec {n}))"
        f"(declare-const k (_ BitVec {n}))(declare-const k2 (_ BitVec {n}))"
        f"(assert (or (not (= (bvadd a (bvsub x a)) x)) "
        f"(and (not (= k k2)) (= (bvadd a k) (bvadd a k2)))))"
    )
    out.append(("keyed", "unsat", q))
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--z3", required=True)
    ap.add_argument("--widths", default="4-12")
    args = ap.parse_args()
    lo, _, hi = args.widths.partition("-")
    widths = range(int(lo), int(hi or lo) + 1)
    fails = 0
    for n in widths:
        qs = queries(n)
        text = "".join(f"(push 1){q}(check-sat)(pop 1)\n" for _, _, q in qs)
        r = subprocess.run(
            [args.z3, "-in", "-smt2"],
            input=text,
            capture_output=True,
            text=True,
            check=False,
        )
        answers = r.stdout.split()
        if len(answers) != len(qs):
            print(f"FAIL width={n}: z3 said {r.stdout!r} {r.stderr!r}")
            fails += 1
            continue
        for (name, want, _), got in zip(qs, answers):
            ok = got == want
            fails += not ok
            print(f"{'ok' if ok else 'FAIL'} width={n} {name}: {got}")
    print(f"derive-instances: {'FAIL' if fails else 'ok'} failures={fails}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
