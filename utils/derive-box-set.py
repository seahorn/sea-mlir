#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""Derivations of the sea.box.set semantics with z3 (docs/design/BoxSet.md).

For every index width w in a range (default 1..7) and every stride
s = 2^a with a <= w, z3 decides, over symbolic p, j, n, the memory M and an
uninterpreted body f (i64 -> i8):

  def(n)[j] = (aligned(k) and zext64(k >>u a) <u n) ? f(zext64(k >>u a)) : M[j]
  with k = j - p (w bits), aligned(k) = (k[a-1:0] = 0) for a >= 1, true for a = 0

  loop    def(n) = the store loop  M[p + s*t := f(t)] for t = 0 .. n-1,
          for every n <= 2^(w-a) (symbolic n: the loop's 2^(w-a)
          stores, each guarded by t < n)                          (unsat)
  clamp   def(n) = def(min(n, 2^(w-a))) for every 64-bit n        (unsat)
  wraps   the store loop of 2^(w-a) + 1 iterations differs from
          def (the loop overwrites cell p): the clamp is a choice, a < w (sat)
  index   k = s*t, t < 2^(w-a)  =>  aligned(k) and idx(k) = t      (unsat)
  onto    aligned(k)  =>  k = s * idx(k)                          (unsat)
  expand  the store chain of sea-expand-box-set at constant n
          (min(n, 2^(w-a)) stores at p + (s*t mod 2^w)) = def(n), for
          every 64-bit n (symbolic: 2^(w-a) stores guarded by t < n),
          and for every concrete n <= 2^(w-a) + 2 when 2^(w-a) <= 16 (unsat)
  pair    pair keys (BoxSet.md, "Pair keys"): w is the pointer width, a
          key concat(B, o) has W = 2w + 1 bits (o: w + 1 bits). The set
          sea-lower-shadow makes, def at width W from d = concat(B, zext(o))
          (o: w bits) with the count min(n, 2^(w-a)), read at any key
          j = concat(B', o'), equals the pointer set: (B', o') is written
          iff B' = B, o' >= o, (o' - o)'s low a bits are 0 and
          (o' - o) >>u a <u min(n, 2^(w-a)) (offsets in w + 1 bits, no
          wrap), its value f((o' - o) >>u a)                       (unsat)
  noclamp the same with the count n: differs (a run past 2^(w+1) carries
          into the next base)                                       (sat)
  keyin   the count test of a read of the key set at a key of the run's
          object, k = concat(B, X) - concat(B, Y), a <= w + 1:
          zext(k >>u a) <u zext(n) (max(W, 64) bits) = k <u (n << a) at W
          bits (n's low W bits) when 2^a * n <= 2^(w+1) (shadow.key-in's
          length bound; SeaMRules.hh genKeyIn)                      (unsat)
  keyin-nobound  the same without a bound: n's W-bit value or n << a
          wraps (the step itself needs only 2^a * n < 2^W; 2^(w+1) is
          shadow.key-in's own bound)                                (sat)
  keyaligned  the alignment test of any two keys concat(B, X), concat(B2,
          Y): k[a-1:0] = 0 iff (X - Y)[a-1:0] = 0, 1 <= a <= w + 1
          (shadow.key-aligned)                                      (unsat)

The expected answers are in parentheses; any other answer is printed as a
FAIL and the exit status is 1. One z3 process per width, (reset) between
queries (incremental mode was much slower).

Usage: derive-box-set.py --z3 <z3> [--widths 1-7]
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


def guarded_loop(w, a, count):
    """The store chain for symbolic n: store t is made iff t < n.

    Each step names the previous memory with a let: the step mentions it
    twice, so the term without the lets doubles per step."""
    t = "M"
    opens = []
    for k in range(count):
        st = f"(store m{k} (bvadd p {bv((k << a), w)}) (f {bv(k, 64)}))"
        opens.append(f"(let ((m{k} {t})) ")
        t = f"(ite (bvult {bv(k, 64)} n) {st} m{k})"
    return "".join(opens) + t + ")" * count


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
        out.append(
            (
                f"loop w={w} a={a}",
                "unsat",
                decl
                + f"(assert (bvule n {bv(cap, 64)}))"
                + f"(assert (not (= (select {guarded_loop(w, a, cap)} j) "
                f"{definition(w, a, 'n')})))",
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
        out.append(
            (
                f"expand w={w} a={a}",
                "unsat",
                decl + f"(assert (not (= (select {guarded_loop(w, a, cap)} j) "
                f"{definition(w, a, 'n')})))",
            )
        )
        for n0 in range(0, cap + 3) if cap <= 16 else []:
            out.append(
                (
                    f"expand w={w} a={a} n={n0}",
                    "unsat",
                    decl
                    + f"(assert (not (= (select {store_loop(w, a, min(n0, cap))} j) "
                    f"{definition(w, a, bv(n0, 64))})))",
                )
            )
    out += pair_queries(w)
    out += key_membership_queries(w)
    return out


def pair_queries(w):
    """The checks pair / noclamp at pointer width w (key width 2w + 1)."""
    W = 2 * w + 1
    decl = (
        f"(declare-const B (_ BitVec {w}))(declare-const B2 (_ BitVec {w}))"
        f"(declare-const o (_ BitVec {w}))(declare-const o2 (_ BitVec {w + 1}))"
        f"(declare-const n (_ BitVec 64))"
        f"(declare-const M (Array (_ BitVec {W}) (_ BitVec 8)))"
        f"(declare-fun f ((_ BitVec 64)) (_ BitVec 8))"
    )
    out = []
    for a in range(0, w + 1):
        cap = bv(1 << (w - a), 64)
        clamp = f"(ite (bvult n {cap}) n {cap})"
        d = "(concat B (_ bv0 1) o)"
        j = "(concat B2 o2)"
        # the key set's definition at W bits, read at j
        key = f"(let ((j {j}) (p {d})) {definition(W, a, clamp)})"
        nokey = f"(let ((j {j}) (p {d})) {definition(W, a, 'n')})"
        # the pointer set: offsets in w + 1 bits, no wrap
        q = "(bvsub o2 ((_ zero_extend 1) o))"
        qa = "true" if a == 0 else f"(= ((_ extract {a - 1} 0) {q}) {bv(0, a)})"
        t = zext64(f"(bvlshr {q} {bv(a, w + 1)})", w + 1)
        ptr = (
            f"(ite (and (= B2 B) (bvuge o2 ((_ zero_extend 1) o)) {qa} "
            f"(bvult {t} {clamp})) (f {t}) (select M {j}))"
        )
        out.append(
            (f"pair w={w} a={a}", "unsat", decl + f"(assert (not (= {key} {ptr})))")
        )
        out.append(
            (
                f"noclamp w={w} a={a}",
                "sat",
                decl + f"(assert (not (= {nokey} {ptr})))",
            )
        )
    return out


def key_membership_queries(w):
    """The checks keyin / keyin-nobound / keyaligned at pointer width w."""
    W = 2 * w + 1
    M = max(W, 64)
    decl = (
        f"(declare-const B (_ BitVec {w}))(declare-const B2 (_ BitVec {w}))"
        f"(declare-const X (_ BitVec {w + 1}))(declare-const Y (_ BitVec {w + 1}))"
        f"(declare-const n (_ BitVec 64))"
    )

    def zext(e, k):
        return e if k == 0 else f"((_ zero_extend {k}) {e})"

    out = []
    for a in range(0, w + 2):
        k = "(bvsub (concat B X) (concat B Y))"
        sh = bv(a, W)
        orig = f"(bvult {zext(f'(bvlshr {k} {sh})', M - W)} {zext('n', M - 64)})"
        nw = f"((_ extract {W - 1} 0) n)" if W < 64 else zext("n", W - 64)
        new = f"(bvult {k} (bvshl {nw} {sh}))"
        bound = (
            f"(bvule (bvmul {zext('n', a + 2)} {bv(1 << a, 66 + a)}) "
            f"{bv(1 << (w + 1), 66 + a)})"
        )
        diff = f"(assert (not (= {orig} {new})))"
        out.append((f"keyin w={w} a={a}", "unsat", decl + f"(assert {bound})" + diff))
        out.append((f"keyin-nobound w={w} a={a}", "sat", decl + diff))
        if a:
            k2 = "(bvsub (concat B X) (concat B2 Y))"
            out.append(
                (
                    f"keyaligned w={w} a={a}",
                    "unsat",
                    decl + f"(assert (not (= (= ((_ extract {a - 1} 0) {k2}) "
                    f"{bv(0, a)}) (= ((_ extract {a - 1} 0) (bvsub X Y)) "
                    f"{bv(0, a)}))))",
                )
            )
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--z3", default="z3")
    ap.add_argument("--widths", default="1-7")
    args = ap.parse_args()
    lo, _, hi = args.widths.partition("-")
    widths = range(int(lo), int(hi or lo) + 1)
    bad = total = 0
    for w in widths:
        qs = queries(w)
        text = "".join(f"{q}(check-sat)(reset)\n" for _, _, q in qs)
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
