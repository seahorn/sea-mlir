#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""The loop write rules' tests on a shadow written memory, derived with z3
(docs/design/LoopWriteRules.md, stage 9).

On a pointer-indexed shadow memory the cells of an update of L cells
through pointer p are the keys (obj(p), off(p) + j), j <u L, offsets
over the integers: they do not wrap (docs/design/ShadowMemories.md,
section 1). A single-cell load through ptr.add(p, t) reads the key
(obj(p), off(p) + t mod 2^w). The tile of an iteration, in sea-bed's
shadow forms (ShadowTile), is the keys (obj(b), off(b + lo) + k), k <u
len, over the integers as well, with off(b + lo) = off(b) + lo mod 2^w.
The rules' tests on such a memory, with k0 = off(p) and t0 = off(b + lo):

  within  L = 0  or  (k0 >=u t0  and  k0 - t0 <=u len
                      and  L <=u len - (k0 - t0))
  nowrap  t0 = 0  or  len <u 0 - t0              (effect, at each
                                                  sea.loop.next)

nowrap is the absolute no-wrap premise of tile_effect_shadow and
two_loop_effect_count_shadow, (b.off + lo).toNat + len.toNat < 2^w.

For every width w in a range (default 2..6), z3 decides (expected answer
in parentheses; any other is a FAIL, exit 1):

  within-exact    within = (forall j <u L: t0 <= k0 + j < t0 + len over
                  the integers)                                  (unsat)
  within-modular  footprint's modular test of the data memory, on o and
                  lo with k0 = ob + o and t0 = ob + lo mod 2^w, differs
                  (a tile that passes offset 2^w)                (sat)
  nowrap-exact    nowrap = (t0 + len < 2^w over the integers)     (unsat)
  nowrap-le       `t0 = 0 or len <=u 0 - t0` (at most 2^w) differs
                  (a tile ending at 2^w, the next one at offset 0) (sat)
  ghost-sound     two updates whose keys meet: the check of the second
                  (loads at ptr.add(p2, t), t <u L2, offsets mod 2^w)
                  reads a key the first one marked               (unsat)
  ghost-complete  the check may read a marked key of updates whose keys
                  do not meet (the second passes offset 2^w): the ghost
                  checks are not complete there                 (sat)

Usage: derive-loop-shadow.py --z3 <z3> [--widths 2-6]
"""

import argparse
import subprocess
import sys


def bv(v, w):
    return f"(_ bv{v % (1 << w)} {w})"


def z(x):
    """x zero-extended by two bits: integer sums of w-bit values fit"""
    return f"((_ zero_extend 2) {x})"


def two_w(w):
    return bv(1 << w, w + 2)


def within(w):
    d = "(bvsub k0 t0)"
    return (
        f"(or (= L {bv(0, w)}) (and (bvuge k0 t0) (bvule {d} len) "
        f"(bvule L (bvsub len {d}))))"
    )


def within_spec(w):
    k = f"(bvadd {z('k0')} {z('j')})"
    return (
        f"(forall ((j (_ BitVec {w}))) (=> (bvult j L) "
        f"(and (bvuge {k} {z('t0')}) "
        f"(bvult {k} (bvadd {z('t0')} {z('len')})))))"
    )


def within_modular(w):
    d = "(bvsub o lo)"
    return f"(or (= L {bv(0, w)}) (and (bvule {d} len) (bvule L (bvsub len {d}))))"


def nowrap(w, strict=True):
    op = "bvult" if strict else "bvule"
    return f"(or (= t0 {bv(0, w)}) ({op} len (bvsub {bv(0, w)} t0)))"


def nowrap_spec(w):
    return f"(bvult (bvadd {z('t0')} {z('len')}) {two_w(w)})"


def marked(w, key):
    """a key (w + 2 bits) is in the first update's keys [k1, k1 + L1)"""
    return f"(and (bvuge {key} {z('k1')}) (bvult {key} (bvadd {z('k1')} {z('L1')})))"


def meet(w):
    """the keys of the two updates meet (over the integers)"""
    return (
        f"(and (bvugt L1 {bv(0, w)}) (bvugt L2 {bv(0, w)}) "
        f"(bvult {z('k1')} (bvadd {z('k2')} {z('L2')})) "
        f"(bvult {z('k2')} (bvadd {z('k1')} {z('L1')})))"
    )


def check_hits(w):
    """the second update's check reads a marked key"""
    key = z("(bvadd k2 t)")
    return f"(exists ((t (_ BitVec {w}))) (and (bvult t L2) {marked(w, key)}))"


def checks(w):
    modular_hyps = "(and (= k0 (bvadd ob o)) (= t0 (bvadd ob lo)))"
    return [
        (
            "within-exact",
            f"(assert (not (= {within(w)} {within_spec(w)})))",
            "unsat",
        ),
        (
            "within-modular",
            f"(assert (and {modular_hyps} "
            f"(not (= {within_modular(w)} {within_spec(w)}))))",
            "sat",
        ),
        (
            "nowrap-exact",
            f"(assert (not (= {nowrap(w)} {nowrap_spec(w)})))",
            "unsat",
        ),
        (
            "nowrap-le",
            f"(assert (not (= {nowrap(w, strict=False)} {nowrap_spec(w)})))",
            "sat",
        ),
        (
            "ghost-sound",
            f"(assert (and {meet(w)} (not {check_hits(w)})))",
            "unsat",
        ),
        (
            "ghost-complete",
            f"(assert (and (not {meet(w)}) {check_hits(w)}))",
            "sat",
        ),
    ]


def query(w, assertion):
    names = ("o", "lo", "ob", "L", "len", "k0", "t0", "k1", "L1", "k2", "L2")
    decls = "".join(f"(declare-const {x} (_ BitVec {w}))\n" for x in names)
    return f"{decls}{assertion}\n(check-sat)\n"


def widths(text):
    lo, _, hi = text.partition("-")
    return range(int(lo), int(hi or lo) + 1)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--z3", required=True)
    ap.add_argument("--widths", default="2-6")
    args = ap.parse_args()
    n = failed = 0
    for w in widths(args.widths):
        for name, assertion, want in checks(w):
            out = subprocess.run(
                [args.z3, "-in", "-smt2"],
                input=query(w, assertion),
                capture_output=True,
                text=True,
                check=False,
            ).stdout.strip()
            n += 1
            if out != want:
                failed += 1
                print(f"FAIL: width {w} {name}: z3 says {out!r}, want {want}")
    print(f"loop-shadow derivations: {n} checks, {failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
