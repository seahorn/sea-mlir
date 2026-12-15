#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""The effect rule's formulas, derived with z3 (docs/design/
LoopWriteRules.md, section 4.2, Lemma E).

Offsets are from the base b, modulo 2^w. A tile is the cells lo + t,
t <u len; the effect's box.set over (b + lo0, n = count - lo0), stride 1,
writes the cells b + lo0 + t, t <u n, with value(lo0 + t). The prefix
written before the iteration whose tile starts at lo is

  P(lo, e)  :=  (e - lo0) <u (lo - lo0)

The rule asserts at sea.loop.next (sea.loop.tile)

  tile    lo' = lo + len  and  lo + len >=u lo

and at sea.loop.exit (sea.loop.count) `count = lo`. For every width w in a
range (default 1..8), z3 decides over symbolic lo0, lo, len, e:

  no-wrap      `lo + len >=u lo` is Lemma E's premise
               lo.toNat + len.toNat < 2^w                         (unsat)
  tile-cells   the box.all of the value assert, t <u len at lo + t,
               covers exactly the cells with (e - lo) <u len       (unsat)
  ascend       lo >=u lo0 and the tile test give lo' >=u lo0
               (the induction keeps lo >=u lo0)                   (unsat)
  union        lo >=u lo0 and the tile test give
               P(lo', e) = P(lo, e) or (e - lo) <u len             (unsat)
  union-wrap   without the no-wrap conjunct, the union differs     (sat)
  union-below  without lo >=u lo0, the union differs               (sat)
  empty        P(lo0, e) is false: no cell before the loop         (unsat)
  set-cells    the box.set writes cell e iff P(count, e)           (unsat)
  set-value    at t = e - lo0 its body yields value(e):
               lo0 + (e - lo0) = e                                 (unsat)

A masked effect (effect-mask=, section 4.2, "Masked tiles") writes only
the offsets of its tiles that `mask` selects: an update's cells pass
sea.loop.mask, the value assert reads the masked cells only, and after the
loop sea.loop.gap checks that every unmasked cell of [lo0, count) holds
gap(e) in the initial memory m0. With mask, value, gap and m0 uninterpreted:

  masked-union the masked prefix Pm(lo, e) = P(lo, e) and mask(e) grows by
               the masked tile: Pm(lo', e) = Pm(lo, e) or
               ((e - lo) <u len and mask(e))                       (unsat)
  gap-set      at the exit, a cell of the range holds value(e) when
               Pm(count, e) and m0(e) otherwise; with the gap assert it
               is the masked box.set body
               ite(mask(e), value(e), gap(e))                      (unsat)
  gap-needed   without the gap assert it is not                    (sat)
  mask-all     with mask = true the body is value(e), the unmasked
               effect's                                            (unsat)

The expected answers are in parentheses; any other answer is printed as a
FAIL and the exit status is 1. Together (by induction over the iterations,
as in sea-bed's tile_effect): at the head of every iteration the cells
written so far are P(lo, .), each holding value; at the exit count = lo,
so the box.set writes exactly those cells with those values. The box.set
count is an i64 and the index width 64, so its clamp (t <u 2^64) never
bites. Width 64 follows by the same bit-vector identities, which hold at
every width (no constant of the formulas depends on w).

Usage: derive-loop-effect.py --z3 <z3> [--widths 1-8]
"""

import argparse
import subprocess
import sys


def bv(v, w):
    return f"(_ bv{v % (1 << w)} {w})"


def prefix(x):
    return f"(bvult (bvsub e lo0) (bvsub {x} lo0))"


def in_tile():
    return "(bvult (bvsub e lo) len)"


def tile(nowrap=True):
    t = "(= lo2 (bvadd lo len))"
    if nowrap:
        return f"(and {t} (bvuge (bvadd lo len) lo))"
    return t


def nowrap_nat(w):
    ext = lambda x: f"((_ zero_extend 1) {x})"
    return f"(bvult (bvadd {ext('lo')} {ext('len')}) (_ bv{1 << w} {w + 1}))"


def check_no_wrap(w):
    return f"(not (= (bvuge (bvadd lo len) lo) {nowrap_nat(w)}))"


def check_tile_cells(w):
    exists = f"(exists ((t (_ BitVec {w}))) (and (bvult t len) (= e (bvadd lo t))))"
    return f"(not (= {exists} {in_tile()}))"


def check_ascend(w):
    return f"(and (bvuge lo lo0) {tile()} (not (bvuge lo2 lo0)))"


def union(nowrap=True, ascend=True):
    pre = [tile(nowrap)]
    if ascend:
        pre.append("(bvuge lo lo0)")
    rhs = f"(or {prefix('lo')} {in_tile()})"
    return f"(and {' '.join(pre)} (not (= {prefix('lo2')} {rhs})))"


def check_empty(w):
    return prefix("lo0")


def check_set_cells(w):
    # the box.set at b + lo0 with n = count - lo0: cell b + e is written
    # iff k = (b + e) - (b + lo0) <u n
    k = "(bvsub (bvadd b e) (bvadd b lo0))"
    return f"(not (= (bvult {k} (bvsub count lo0)) {prefix('count')}))"


def check_set_value(w):
    return "(not (= (bvadd lo0 (bvsub e lo0)) e))"


def masked_prefix(x):
    return f"(and {prefix(x)} (mask e))"


def check_masked_union(w):
    rhs = f"(or {masked_prefix('lo')} (and {in_tile()} (mask e)))"
    return f"(and {tile()} (bvuge lo lo0) (not (= {masked_prefix('lo2')} {rhs})))"


def masked_cell():
    # the memory after the loop at cell e of the range [lo0, count)
    return f"(ite {masked_prefix('count')} (value e) (m0 e))"


def masked_body():
    return "(ite (mask e) (value e) (gap e))"


def check_gap_set(w, gap_assert=True):
    pre = [prefix("count")]
    if gap_assert:
        pre.append("(or (mask e) (= (m0 e) (gap e)))")
    return f"(and {' '.join(pre)} (not (= {masked_cell()} {masked_body()})))"


def check_mask_all(w):
    return "(and (forall ((x (_ BitVec %d))) (mask x)) (not (= %s (value e))))" % (
        w,
        masked_body(),
    )


CHECKS = [
    ("no-wrap", check_no_wrap, "unsat"),
    ("tile-cells", check_tile_cells, "unsat"),
    ("ascend", check_ascend, "unsat"),
    ("union", lambda w: union(), "unsat"),
    ("union-wrap", lambda w: union(nowrap=False), "sat"),
    ("union-below", lambda w: union(ascend=False), "sat"),
    ("empty", check_empty, "unsat"),
    ("set-cells", check_set_cells, "unsat"),
    ("set-value", check_set_value, "unsat"),
    ("masked-union", check_masked_union, "unsat"),
    ("gap-set", check_gap_set, "unsat"),
    ("gap-needed", lambda w: check_gap_set(w, gap_assert=False), "sat"),
    ("mask-all", check_mask_all, "unsat"),
]


def query(w, formula):
    decls = "".join(
        f"(declare-const {x} (_ BitVec {w}))\n"
        for x in ("lo0", "lo", "lo2", "len", "e", "b", "count")
    )
    bv = f"(_ BitVec {w})"
    decls += f"(declare-fun mask ({bv}) Bool)\n"
    decls += "".join(
        f"(declare-fun {f} ({bv}) (_ BitVec 8))\n" for f in ("value", "gap", "m0")
    )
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
                input=query(w, formula(w)),
                capture_output=True,
                text=True,
                check=False,
            ).stdout.strip()
            checks += 1
            if out != want:
                failed += 1
                print(f"FAIL: width {w} {name}: z3 says {out!r}, want {want}")
    print(f"loop-effect derivations: {checks} checks, {failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
