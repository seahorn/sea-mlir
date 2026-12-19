#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""Differential check of sea op semantics against z3.

For every pure bit-vector op, several widths, edge values and random values,
z3 computes the expected result with `(simplify ...)` on the SMT-LIB term
(the reference). Checked against it:
- sea-run, interpreting a generated program with --trace (the interpreter's
  op semantics);
- with --sea-expr-eval, the same term built as an Expr and solved with z3
  and with Yices (and with Bitwuzla under --bitwuzla, and with the arena
  backend, the arena rewrite then z3, under --arena) through sea's
  marshalling (what the VC generator relies on);
- with --sea-opt, sea-run on the program after sea-expand-intrinsics (the
  expansion of intrinsic ops into core ops);
- with --sea-opt and --fold, the op folders (sea-opt --sccp): every case
  has constant operands, so every result must fold to a sea.const, whose
  value is compared (a result that does not fold is a mismatch). Also
  (sea-opt --canonicalize): add / sub / mul / shl with nsw / nuw and
  constant operands fold, to the wrapped value, exactly when z3 says the
  promise holds of them; identities with a nondet operand x (`x & 0`,
  `icmp ult x, 0`, `(x ^ k) ^ k`, ...) fold to the constant or to x that
  z3 proves for every x; a load of a `sea.mem.const` folds to the z3
  value of its array reads (constant cells), or stays (a nondet cell, one
  or several, an address result, an
  abstract memory, a word layout, `align 4`, a nusw sea.ptr.index address,
  an in-place consumer of the memory before the load).
Intrinsic ops (min/max, abs, bswap, ctpop, funnel shifts, overflow bits) are
checked against reference terms that are their LLVM LangRef / SMT-LIB 2.7
definitions written in SMT-LIB 2.6 (wide arithmetic, shifts of the
concatenation), deliberately not the formulas the expansion uses (z3 4.12
has no bvuaddo & co). The VC encodes only mul overflow natively (z3, and
Bitwuzla): Expr checks that encoding with those; the rest reach the VC only
expanded.
`sea.addr.from_bits` / `to_bits` (docs/design/PtrSort.md D2) are checked as
the pair to_bits(from_bits x) = x at widths 1..64, also without a folder.
`sea.bitcast` (docs/design/FloatingPoint.md, 5.1) is checked as the pair
iN -> float -> iN for f32, f16 and bf16 (edge values, NaN payloads, random),
with the folders (a float sea.const in between).
The sea.fp ops (docs/design/FloatingPoint.md, 5.2, 9): `sea.fp.add` /
`sub` / `mul` / `fma` under the five rounding modes, `sea.fp.cmp` with the
16 predicates and `sea.fp.class` with single classes, unions and random
masks, for f32, f16 and bf16: the edge values of each format (zeros,
infinities, NaNs with payloads of both kinds and signs, the extreme
subnormals and normals, values around ties) and random values. The
reference of an arithmetic op is z3's `(simplify (ite (fp.isNaN r)
<canonical NaN> (fp.to_ieee_bv r)))` of the FP term r (`nan = canonical`),
of a compare its outcome set over fp.lt / fp.eq / fp.gt / fp.isNaN, of a
class the IEEE class predicates and the quiet bit. A float result is read
as its bits (a sea.bitcast to the integer on the op's line, as for
sea.bitcast). The generated module carries `sea.fp_env`. With --fold, an
arithmetic case whose result is a NaN must not fold (the op stays,
FloatingPoint.md 7.2); every other case folds to the reference. A third
oracle, independent of APFloat and z3: host f32 arithmetic (Python floats
rounded once to f32 through ctypes, exact for add / sub / mul since
53 >= 2 * 24 + 2; fmaf of the C library; Python's compares) for the f32
cases under to_nearest_even; a NaN result is compared by NaN-ness only
(the host's NaN bits follow the host, not the environment).
With --sea-expr-eval, every sea.fp case is also the VC's encoding of the op
over bits (ExprOpFp.hh, op::fp; stage S4) built as an Expr and solved: the
arithmetic ops and the conversions (FP nodes) with z3, and with Bitwuzla
(under --bitwuzla) when no format of the line is bf16 (Bitwuzla takes bf16
only when built with --fpexp), the compares and classes (bit-vector logic,
no FP node) with every solver; a compare's
line gives its predicate's outcome set from this file's own table.
The conversions (FloatingPoint.md, 5.2, 7.3; stage S2): `sea.fp.convert`
between every pair of distinct formats, `sea.fp.from_si` / `from_ui` from
integers of widths 1..128, `sea.fp.to_si` / `to_ui` to widths 1..65 (with
and without `saturating`), under the five rounding modes: edge values,
the values just below, at and above each integer bound, each target
format's largest finite value and the tie above it, its subnormal and
normal limits, ties around 1 and 2^p, half-way values (+-0.5, 1.5, 2.5),
integers that round differently once and through f32 to bf16, and random
values. References: `(_ to_fp e p)` / `(_ to_fp_unsigned e p)` with
canonical NaN results; for float to integer the design's formula (7.3,
NaN 0, `fp.geq t hi` the maximum, `fp.leq t lo` the minimum, else
fp.to_sbv / fp.to_ubv of t = fp.roundToIntegral), written independently
of the C++ code. With --fold a convert with a NaN result must not fold,
and a to_si / to_ui without `saturating` that saturates (z3: a NaN, an
infinity or t out of the range) must not fold either; with `saturating`
it folds to the saturated value. A host oracle, independent of APFloat
and z3, for the conversions it has exactly: f32 and f16 values are exact
in a double; double to f32 (ctypes) and to f16 (struct `e`) round once to
nearest even; integers |v| <= 2^53 convert to a double exactly; float to
integer by Python's exact trunc / floor / ceil / round-half-even, in the
range only (outside it C leaves the value undefined).
f64 (FloatingPoint.md, "As implemented (numerics)"): a sample of the cases
above for f64, last, from a generator of its own (so the cases of the other
formats do not change): the bitcast pair, the arithmetic under the five
modes on a sample of the edge pairs, fma, every compare and class, the
conversions to and from the other formats and the integers; references as
above, and the host's double (Python floats, the C library's fma) for the
arithmetic, compares and conversions under to nearest even.
`sea.fp.div` is one of the arithmetic ops above (FP_ARITH; the host's f32
quotient is the double quotient rounded once). `sea.fp.maximum` /
`minimum` / `maximumnum` / `minimumnum` (IEEE 754-2019, -0 below +0;
FloatingPoint.md, D23), on every format, last, from a generator of their
own: the reference is their definition over fp.lt / fp.isZero /
fp.isNegative / fp.isNaN selecting an operand's bits or the canonical NaN
(not z3's fp.max / fp.min, which leave +0 against -0 open); the VC's
encoding is bit-vector logic, checked with every solver; --exhaustive-fp
proves it equal to the definition for all operands, per format.
`sea.fp.exp` (to nearest even only; FloatingPoint.md, D24), on every
format, last, from a generator of its own: the reference is Python's
decimal exp at 60 digits rounded once to the format (independent of LLVM
libc and of the host's libm, which is not correctly rounded); edge values,
inputs around the overflow and underflow thresholds and 0, random values.
No sea-expr-eval line (the VC refuses exp). --exhaustive-fp checks every
f16 and bf16 input and 2^16 inputs of f32 and of f64, also against mpmath.
`sea.fp.log` and `sea.fp.rsqrt` (to nearest even only; FpMath.md), on every
format, last, from a generator of their own: the reference is Python's
decimal ln / sqrt at 60 digits rounded once to the format (as exp's); edge
values, inputs around 1, the subnormals and the largest values, random
positive values. No sea-expr-eval line (the VC encodes neither;
--fp-math=uf makes them UFs).
`sea.fp.sqrt` and `sea.fp.reciprocal` (docs/design/FpMath.md), on every
format under the five modes, last, from a generator of their own: the
reference is z3's fp.sqrt / fp.div of 1.0, the VC's encoding checked with
z3 and Bitwuzla; edge values, squares of random values (exact roots),
random values.
`sea.ptr.index` (docs/design/PtrIndex.md) is checked on address bases of
widths 1..64: its base is made by `sea.addr.from_int` and its result read
by `sea.addr.to_int`. It has no folder (address-valued ops never fold:
provenance; `sea.addr.cmp`, an i1, is in the identity check of --fold),
so it is excluded from the fold check (maintainer-approved exception); the
--sea-opt run also applies sea-lower-ptr-index, so its lowering is checked.
`sea.shadow.key` (docs/design/ShadowMemories.md) is checked on address
bases of widths 1..64, made by `sea.addr.from_int` (its abstract form keys
an object id, the interpreter's own); no folder (a key is no integer
constant), so it is excluded from the fold check, and the VC encodes it
over the base's ADDR (no Expr case).
`sea.box.set` (docs/design/BoxSet.md), a memory update with a body, is
checked by its reads: at index widths 1..8, every stride 2^a (a <= w), on
exact (stride 1) and keyed memories, counts around the clamp 2^(w-a) and
2^64 - 1, a body `trunc(t * K + C)`; each read of the result is compared
with z3's value of the definition (the read equation over the initial
cell) for sea-run, for sea-run after sea-expand-box-set (with --sea-opt),
and for sea-vc --mem=lambda (with --sea-vc: one program asserting every
read equals the reference, which must be unsat).
Control ops compute no value and are not checked here: sea.br,
sea.cond_br, sea.box.all, and sea.loop with sea.loop.next / sea.loop.exit
(docs/design/PureLoops.md), whose oracle is the differential test against
its CFG form, test/Transforms/inline-loops-random.test.
Any difference is a bug in the checked side.
--exhaustive-fp is the gate job of FloatingPoint.md, 9 (not run by
check-sea; `just fp-exhaustive`, docs/agents/gates.md): instead of the
cases above, every 16-bit input of f16 and bf16 through convert (to the two
other formats) and to_si / to_ui (8, 16, 32 bits) under the five modes and
through class (each single class), and every i16 through from_si / from_ui
to f32, f16 and bf16 under the five modes, in batches of 2^16 run on
--jobs processes; the references, sea-run, sea-expr-eval (z3; Yices on the
class lines; Bitwuzla under --bitwuzla, not bf16) and the host as above.
First it proves the encodings over bits with z3: per format, the compare
of every predicate (so U is isNaN a or isNaN b, E fp.eq, L fp.lt) and the
class test of every mask equal their definitions here (FP_CMPS,
FP_CLASSES) for all operands, on sea-expr-eval --smt2's terms over free
operands; each query must be unsat, and sat without the negated claim.

ORACLE (see test/README.md): changing what it accepts needs sign-off.
"""

import argparse
import ctypes
import ctypes.util
import decimal
import math
import os
import random
import re
import struct
import subprocess
import sys
import tempfile
import time
from fractions import Fraction

BINOPS = {
    "add": "bvadd",
    "sub": "bvsub",
    "mul": "bvmul",
    "udiv": "bvudiv",
    "sdiv": "bvsdiv",
    "urem": "bvurem",
    "srem": "bvsrem",
    "and": "bvand",
    "or": "bvor",
    "xor": "bvxor",
    "shl": "bvshl",
    "lshr": "bvlshr",
    "ashr": "bvashr",
}
ICMPS = {
    "eq": "=",
    "ne": "distinct",
    "slt": "bvslt",
    "sle": "bvsle",
    "sgt": "bvsgt",
    "sge": "bvsge",
    "ult": "bvult",
    "ule": "bvule",
    "ugt": "bvugt",
    "uge": "bvuge",
}
WIDTHS = [1, 2, 3, 7, 8, 16, 33, 64, 65, 128]
MINMAX = {"umin": "bvult", "umax": "bvugt", "smin": "bvslt", "smax": "bvsgt"}


def ovf_ref(op, a, b, w):
    """SMT-LIB 2.7 / LangRef: the result on unbounded integers is not
    representable in w bits. Computed in 2w+2 bits, where it is exact.
    Division by 0 is not an overflow (SMT-LIB 2.7 bvsdivo; it is its own
    check): excluded, as bvsdiv by 0 gives -1 or 1, and 1 does not fit in a
    signed i1. `b` is unused for neg."""
    W, ext = 2 * w + 2, "zero_extend" if op[0] == "u" else "sign_extend"
    x, y = f"((_ {ext} {W - w}) {bv(a, w)})", f"((_ {ext} {W - w}) {bv(b, w)})"
    if op == "neg":
        r = f"(bvneg ((_ sign_extend {W - w}) {bv(a, w)}))"
        ext = "sign_extend"
    else:
        smt = {"add": "bvadd", "sub": "bvsub", "mul": "bvmul", "div": "bvsdiv"}[op[1:4]]
        r = f"({smt} {x} {y})"
    back = f"((_ {ext} {W - w}) ((_ extract {w - 1} 0) {r}))"
    if op == "sdiv":
        return f"(and (distinct {bv(b, w)} {bv(0, w)}) (distinct {back} {r}))"
    return f"(distinct {back} {r})"


def funnel_ref(left, hi, lo, s, w):
    """LangRef: shift hi:lo by s mod w; fshl keeps the high half, fshr the
    low half."""
    sh = f"((_ zero_extend {w}) (bvurem {bv(s, w)} {bv(w % (1 << w), w)}))"
    cat = f"(concat {bv(hi, w)} {bv(lo, w)})"
    if left:
        return f"((_ extract {2 * w - 1} {w}) (bvshl {cat} {sh}))"
    return f"((_ extract {w - 1} 0) (bvlshr {cat} {sh}))"


def bswap_ref(a, w):
    """LangRef: byte i of the input is byte n-1-i of the result."""
    return (
        "(concat "
        + " ".join(
            f"((_ extract {8 * i + 7} {8 * i}) {bv(a, w)})" for i in range(w // 8)
        )
        + ")"
    )


def ctpop_ref(a, w):
    """LangRef: the number of 1 bits, as a w-bit sum of the extracted bits."""
    bits = [f"((_ extract {i} {i}) {bv(a, w)})" for i in range(w)]
    if w == 1:
        return bits[0]
    terms = [f"((_ zero_extend {w - 1}) {t})" for t in bits]
    return "(bvadd " + " ".join(terms) + ")"


def abs_ref(a, w):
    """LangRef (is_int_min_poison false): the absolute value of the signed
    reading, computed exactly in w+1 bits, then its low w bits (the
    minimal signed value is its own result)."""
    x = f"((_ sign_extend 1) {bv(a, w)})"
    return f"((_ extract {w - 1} 0) (ite (bvslt {x} {bv(0, w + 1)}) (bvneg {x}) {x}))"


def edge_values(w):
    m = (1 << w) - 1
    vals = {
        0,
        1,
        2,
        m,
        m - 1,
        1 << (w - 1),
        (1 << (w - 1)) - 1,
        (1 << (w - 1)) + 1,
        w,
        w - 1,
        w + 1,
    }
    return sorted(v & m for v in vals)


def bv(v, w):
    return f"(_ bv{v} {w})"


def parse_z3(tok):
    if tok == "true":
        return 1
    if tok == "false":
        return 0
    if tok.startswith("#x"):
        return int(tok[2:], 16)
    if tok.startswith("#b"):
        return int(tok[2:], 2)
    raise ValueError(f"unexpected z3 output {tok!r}")


def build_cases(rng, nrandom, seed=0):
    """Returns (op, width, [(value, width)], operand template, smt, expr_line)
    cases; expr_line is the sea-expr-eval input for the same term. The f64
    cases come last, drawn from a generator of their own (seeded by `seed`),
    so the cases before them do not depend on them."""
    cases = []
    for w in WIDTHS:
        vals = edge_values(w) + [rng.getrandbits(w) for _ in range(nrandom)]
        pairs = [(a, b) for a in edge_values(w) for b in edge_values(w)]
        pairs += [(rng.choice(vals), rng.choice(vals)) for _ in range(nrandom)]
        for a, b in pairs:
            for op, smt in BINOPS.items():
                cases.append(
                    (
                        f"sea.{op}",
                        w,
                        [(a, w), (b, w)],
                        f"{{0}}, {{1}} : i{w}",
                        f"({smt} {bv(a, w)} {bv(b, w)})",
                        f"bin {smt} {w} {a} {b}",
                    )
                )
            for op, smt in MINMAX.items():
                cases.append(
                    (
                        f"sea.{op}",
                        w,
                        [(a, w), (b, w)],
                        f"{{0}}, {{1}} : i{w}",
                        f"(ite ({smt} {bv(a, w)} {bv(b, w)}) {bv(a, w)} {bv(b, w)})",
                        None,
                    )
                )
            for op in ("uadd", "sadd", "usub", "ssub", "umul", "smul", "sdiv"):
                # the VC encodes mul overflow natively for z3 and Bitwuzla:
                # check that encoding too (Yices always gets the expansion)
                expr = (
                    (("z3", "bitwuzla"), f"mulo {op[0]} {w} {a} {b}")
                    if op.endswith("mul")
                    else None
                )
                cases.append(
                    (
                        f"sea.{op}o",
                        w,
                        [(a, w), (b, w)],
                        f"{{0}}, {{1}} : i{w}",
                        ovf_ref(op, a, b, w),
                        expr,
                    )
                )
            s = rng.choice(edge_values(w) + [rng.getrandbits(w)])
            for left, op in ((True, "fshl"), (False, "fshr")):
                cases.append(
                    (
                        f"sea.{op}",
                        w,
                        [(a, w), (b, w), (s, w)],
                        f"{{0}}, {{1}}, {{2}} : i{w}",
                        funnel_ref(left, a, b, s, w),
                        None,
                    )
                )
            for pred, smt in ICMPS.items():
                cases.append(
                    (
                        "sea.icmp",
                        w,
                        [(a, w), (b, w)],
                        f"{pred}, {{0}}, {{1}} : i{w}",
                        f"({smt} {bv(a, w)} {bv(b, w)})",
                        f"cmp {smt} {w} {a} {b}",
                    )
                )
        for a in vals:
            for w2 in (w + 1, w + 7, 2 * w):
                cases.append(
                    (
                        "sea.zext",
                        w,
                        [(a, w)],
                        f"{{0}} : i{w} to i{w2}",
                        f"((_ zero_extend {w2 - w}) {bv(a, w)})",
                        f"zext {w} {w2} {a}",
                    )
                )
                cases.append(
                    (
                        "sea.sext",
                        w,
                        [(a, w)],
                        f"{{0}} : i{w} to i{w2}",
                        f"((_ sign_extend {w2 - w}) {bv(a, w)})",
                        f"sext {w} {w2} {a}",
                    )
                )
            for w2 in sorted({1, w // 2, w - 1} - {0}):
                if w2 < w:
                    cases.append(
                        (
                            "sea.trunc",
                            w,
                            [(a, w)],
                            f"{{0}} : i{w} to i{w2}",
                            f"((_ extract {w2 - 1} 0) {bv(a, w)})",
                            f"trunc {w} {w2} {a}",
                        )
                    )
            # concat with a 1..8-bit low part; extract of every 1..w-bit slice
            # starting at a random bit
            w2 = rng.randint(1, 8)
            lo = rng.getrandbits(w2)
            cases.append(
                (
                    "sea.concat",
                    w,
                    [(a, w), (lo, w2)],
                    f"{{0}}, {{1}} : i{w}, i{w2} -> i{w + w2}",
                    f"(concat {bv(a, w)} {bv(lo, w2)})",
                    f"concat {w} {w2} {a} {lo}",
                )
            )
            low = rng.randint(0, w - 1)
            ew = rng.randint(1, w - low)
            cases.append(
                (
                    "sea.extract",
                    w,
                    [(a, w)],
                    f"{{0}}[{low}] : i{w} -> i{ew}",
                    f"((_ extract {low + ew - 1} {low}) {bv(a, w)})",
                    f"extract {w} {low} {ew} {a}",
                )
            )
            cases.append(
                (
                    "sea.nego",
                    w,
                    [(a, w)],
                    f"{{0}} : i{w}",
                    ovf_ref("neg", a, 0, w),
                    None,
                )
            )
            if w % 16 == 0:
                cases.append(
                    ("sea.bswap", w, [(a, w)], f"{{0}} : i{w}", bswap_ref(a, w), None)
                )
            cases.append(
                ("sea.ctpop", w, [(a, w)], f"{{0}} : i{w}", ctpop_ref(a, w), None)
            )
            cases.append(("sea.abs", w, [(a, w)], f"{{0}} : i{w}", abs_ref(a, w), None))
            c = rng.getrandbits(1)
            b = rng.getrandbits(w)
            cases.append(
                (
                    "sea.select",
                    w,
                    [(c, 1), (a, w), (b, w)],
                    f"{{0}}, {{1}}, {{2}} : i{w}",
                    f"(ite (= {bv(c, 1)} #b1) {bv(a, w)} {bv(b, w)})",
                    f"ite {w} {c} {a} {b}",
                )
            )
    # sea.ptr.index on an address base: base + sum sext(i_k)*s_k + c
    for w in [x for x in WIDTHS if x <= 64]:
        lo, hi = -(1 << (w - 1)), (1 << (w - 1)) - 1

        def sconst(lo=lo, hi=hi):
            return rng.randint(lo, hi)

        def stride():
            while True:
                v = sconst()
                if v:
                    return v

        for _ in range(4 + nrandom):
            base = rng.getrandbits(w)
            m = rng.randint(1, 3)
            idx = []
            for _ in range(m):
                iw = rng.randint(1, w)
                idx.append((rng.getrandbits(iw), iw, stride()))
            c = sconst()
            terms = []
            for v, iw, st in idx:
                x = bv(v, iw) if iw == w else f"((_ sign_extend {w - iw}) {bv(v, iw)})"
                terms.append(f"(bvmul {x} {bv(st % (1 << w), w)})")
            ref = bv(base, w)
            for t in terms + [bv(c % (1 << w), w)]:
                ref = f"(bvadd {ref} {t})"
            names = ", ".join("{%d}" % (k + 1) for k in range(m))
            strides = ", ".join(str(st) for _, _, st in idx)
            types = ", ".join(f"i{iw}" for _, iw, _ in idx)
            cases.append(
                (
                    "sea.ptr.index",
                    w,
                    [(base, w)] + [(v, iw) for v, iw, _ in idx],
                    f"{{0}} [{names}] strides [{strides}] offset {c} "
                    f": !sea.addr<{w}>, {types}",
                    ref,
                    None,
                )
            )
    # sea.shadow.key (docs/design/ShadowMemories.md): a placed base address
    # above a (w + 1)-bit offset; the base is made by sea.addr.from_int on
    # the op's line (see emit_case), the key traced as its 2w + 1 bits
    for w in range(1, 65):
        a = rng.choice(edge_values(w) + [rng.getrandbits(w)])
        o = rng.choice(edge_values(w + 1) + [rng.getrandbits(w + 1)])
        cases.append(
            (
                "sea.shadow.key",
                w,
                [(a, w), (o, w + 1)],
                f"{{0}}, {{1}} : !sea.addr<{w}>, i{w + 1} -> !sea.key<{w}>",
                f"(concat {bv(a, w)} {bv(o, w + 1)})",
                None,
            )
        )
    # sea.addr.from_bits / to_bits (docs/design/PtrSort.md D2): a pointer's
    # own bits reassembled / split; checked as the pair, to_bits(from_bits
    # x) = x (the case's line has both ops, see emit_case)
    for w in range(1, 65):
        a = rng.choice(edge_values(w) + [rng.getrandbits(w)])
        cases.append(
            (
                "sea.addr.from_bits",
                w,
                [(a, w)],
                f"{{0}} : i{w} to !sea.addr<{w}>",
                bv(a, w),
                None,
            )
        )
    # sea.bitcast (docs/design/FloatingPoint.md, 5.1): the identity on the
    # bits between iN and the float type of width N, NaN payloads and
    # signalling NaNs included; checked as the pair i -> float -> i (the
    # case's line has both ops, see emit_case), whose constant operand
    # folds to a float sea.const and back
    for ft, w, nans in (
        ("f32", 32, [0x7FC00000, 0x7FC00001, 0xFFC00000, 0x7F800001, 0xFFBFFFFF]),
        ("f16", 16, [0x7E00, 0x7E01, 0xFE00, 0x7C01, 0xFDFF]),
        ("bf16", 16, [0x7FC0, 0x7FC1, 0xFFC0, 0x7F81, 0xFFBF]),
    ):
        for a in edge_values(w) + nans + [rng.getrandbits(w) for _ in range(nrandom)]:
            cases.append(
                (
                    "sea.bitcast",
                    w,
                    [(a, w)],
                    f"{{0}} : i{w} to {ft}",
                    bv(a, w),
                    None,
                )
            )
    # the sea.fp ops (docs/design/FloatingPoint.md, 5.2)
    cases += build_fp_cases(rng, nrandom)
    cases += build_fp_conv_cases(rng, nrandom)
    # f64 (FloatingPoint.md, "As implemented (numerics)"): a sample of the
    # cases above, from a generator of its own
    cases += build_f64_cases(random.Random(f"f64-{seed}"), nrandom)
    # maximum / minimum / maximumnum / minimumnum (FloatingPoint.md, D23)
    cases += build_fp_minmax_cases(random.Random(f"minmax-{seed}"), nrandom)
    # exp (FloatingPoint.md, D24)
    cases += build_fp_exp_cases(random.Random(f"exp-{seed}"), nrandom)
    # sqrt / reciprocal (FpMath.md)
    cases += build_fp_sqrt_recip_cases(random.Random(f"sqrt-{seed}"), nrandom)
    # log / rsqrt (FpMath.md)
    cases += build_fp_log_rsqrt_cases(random.Random(f"log-{seed}"), nrandom)
    return cases


# The float formats: (type, exponent bits e, precision p incl. the
# implicit bit); width = e + p.
FP_FORMATS = (("f32", 8, 24), ("f16", 5, 11), ("bf16", 8, 8))
FP_MODES = {
    "to_nearest_even": "RNE",
    "downward": "RTN",
    "upward": "RTP",
    "toward_zero": "RTZ",
    "to_nearest_away": "RNA",
}
FP_ARITH = {
    "sea.fp.add": "fp.add",
    "sea.fp.sub": "fp.sub",
    "sea.fp.mul": "fp.mul",
    "sea.fp.div": "fp.div",
}
# IEEE 754-2019 maximum / minimum (a NaN operand gives a NaN) and
# maximumNumber / minimumNumber (a NaN operand loses), -0 below +0
# (FloatingPoint.md, D23): (is max, NaN loses), the sea-expr-eval line's words
FP_MINMAX = {
    "sea.fp.maximum": (True, False),
    "sea.fp.minimum": (False, False),
    "sea.fp.maximumnum": (True, True),
    "sea.fp.minimumnum": (False, True),
}
# compare predicates over the outcomes of IEEE 754 (5.2): the ordered ones
# are false on NaN, the unordered ones true
FP_CMPS = {
    "false": "false",
    "oeq": "(fp.eq A B)",
    "ogt": "(fp.gt A B)",
    "oge": "(fp.geq A B)",
    "olt": "(fp.lt A B)",
    "ole": "(fp.leq A B)",
    "one": "(or (fp.lt A B) (fp.gt A B))",
    "ord": "(not (or (fp.isNaN A) (fp.isNaN B)))",
    "ueq": "(or (fp.isNaN A) (fp.isNaN B) (fp.eq A B))",
    "ugt": "(or (fp.isNaN A) (fp.isNaN B) (fp.gt A B))",
    "uge": "(or (fp.isNaN A) (fp.isNaN B) (fp.geq A B))",
    "ult": "(or (fp.isNaN A) (fp.isNaN B) (fp.lt A B))",
    "ule": "(or (fp.isNaN A) (fp.isNaN B) (fp.leq A B))",
    "une": "(not (fp.eq A B))",
    "uno": "(or (fp.isNaN A) (fp.isNaN B))",
    "true": "true",
}
# the outcome set of each predicate, for sea-expr-eval's fpcmp line: bit 0
# less, 1 equal, 2 greater, 3 unordered (FloatingPoint.md, 5.2)
FP_CMP_OUTCOMES = {
    "false": 0,
    "oeq": 2,
    "ogt": 4,
    "oge": 6,
    "olt": 1,
    "ole": 3,
    "one": 5,
    "ord": 7,
    "ueq": 10,
    "ugt": 12,
    "uge": 14,
    "ult": 9,
    "ule": 11,
    "une": 13,
    "uno": 8,
    "true": 15,
}
# the solvers of an Expr line with FP nodes (z3 and Bitwuzla, FloatingPoint.md
# 7.3); compares and classes are bit-vector logic, every solver
FP_EXPR_SOLVERS = ("z3", "bitwuzla")
# lines per sea-expr-eval process (each solves its lines as one query)
EXPR_EVAL_CHUNK = 4000


def fp_expr_solvers(*formats):
    """The solvers of an Expr line with FP nodes over these formats: z3
    alone for bf16, which Bitwuzla 0.11.1 takes only when built with
    --fpexp (FloatingPoint.md, O18)."""
    return ("z3",) if "bf16" in formats else FP_EXPR_SOLVERS


# the classes of llvm.is.fpclass, bit i = FP_CLASSES[i]; Q is the quiet bit
FP_CLASSES = (
    ("snan", "(and (fp.isNaN A) (= Q #b0))"),
    ("qnan", "(and (fp.isNaN A) (= Q #b1))"),
    ("ninf", "(and (fp.isInfinite A) (fp.isNegative A))"),
    ("nnormal", "(and (fp.isNormal A) (fp.isNegative A))"),
    ("nsubnormal", "(and (fp.isSubnormal A) (fp.isNegative A))"),
    ("nzero", "(and (fp.isZero A) (fp.isNegative A))"),
    ("pzero", "(and (fp.isZero A) (fp.isPositive A))"),
    ("psubnormal", "(and (fp.isSubnormal A) (fp.isPositive A))"),
    ("pnormal", "(and (fp.isNormal A) (fp.isPositive A))"),
    ("pinf", "(and (fp.isInfinite A) (fp.isPositive A))"),
)
FP_UNIONS = {
    "nan": 0b11,
    "inf": (1 << 2) | (1 << 9),
    "normal": (1 << 3) | (1 << 8),
    "subnormal": (1 << 4) | (1 << 7),
    "zero": (1 << 5) | (1 << 6),
    "finite": 0b0111111000,
}


def fp_canonical_nan(e, p):
    """sign 0, exponent all ones, quiet bit 1, payload 0 (FloatingPoint.md 6)."""
    return (((1 << e) - 1) << (p - 1)) | (1 << (p - 2))


def fp_edge_values(e, p):
    """The edge values of a format (FloatingPoint.md, 9)."""
    w, bias = e + p, (1 << (e - 1)) - 1
    sign, frac = 1 << (w - 1), p - 1
    exp = ((1 << e) - 1) << frac
    quiet = 1 << (frac - 1)
    one = bias << frac
    vals = [
        0,  # +0
        sign,  # -0
        exp,  # +inf
        sign | exp,  # -inf
        exp | quiet,  # canonical qNaN
        sign | exp | quiet | 1,  # negative qNaN with a payload
        exp | 1,  # sNaN with a payload
        sign | exp | (quiet - 1),  # negative sNaN, the largest payload
        1,  # smallest subnormal
        sign | 1,
        (1 << frac) - 1,  # largest subnormal
        1 << frac,  # smallest normal
        exp - 1,  # largest finite
        sign | (exp - 1),
        one,  # 1
        sign | one,  # -1
        one | 1,  # 1 + ulp
        (bias + p) << frac,  # 2^p: 2^p + 1 is a tie
        (bias - p) << frac,  # 2^-p: 1 + 2^-p is a tie
        one | (1 << (frac - 1)),  # 1.5
    ]
    return vals


def fp_random(rng, e, p):
    """Random bits, or a value of exponent near 1 (where rounding shows)."""
    w = e + p
    if rng.random() < 0.5:
        return rng.getrandbits(w)
    bias = (1 << (e - 1)) - 1
    ex = rng.randint(bias - 3, bias + 3)
    return (rng.getrandbits(1) << (w - 1)) | (ex << (p - 1)) | rng.getrandbits(p - 1)


def fp_term(v, e, p):
    return f"((_ to_fp {e} {p}) {bv(v, e + p)})"


def fp_bits_ref(r, e, p):
    """The bits of FP term r under nan = canonical."""
    return (
        f"(let ((r {r})) (ite (fp.isNaN r) {bv(fp_canonical_nan(e, p), e + p)} "
        f"(fp.to_ieee_bv r)))"
    )


def fp_class_ref(a, mask, e, p):
    q = f"((_ extract {p - 2} {p - 2}) {bv(a, e + p)})"
    terms = [
        t.replace("A", fp_term(a, e, p)).replace("Q", q)
        for i, (_, t) in enumerate(FP_CLASSES)
        if mask >> i & 1
    ]
    cond = terms[0] if len(terms) == 1 else "(or " + " ".join(terms) + ")"
    return f"(ite {cond} #b1 #b0)"


def fp_mask_text(mask):
    """A class list naming the unions in it, then the single classes."""
    names, m = [], mask
    for n, u in FP_UNIONS.items():
        if m & u == u:
            names.append(n)
            m &= ~u
    names += [FP_CLASSES[i][0] for i in range(10) if m >> i & 1]
    return ", ".join(names)


def build_fp_cases(rng, nrandom):
    """The sea.fp cases: (op, width, [(bits, type)], template, smt, expr_line)."""
    cases = []
    for ft, e, p in FP_FORMATS:
        w = e + p
        edges = fp_edge_values(e, p)
        pairs_all = [(a, b) for a in edges for b in edges]

        def rnd(e=e, p=p):
            return fp_random(rng, e, p)

        for mode, rm in FP_MODES.items():
            # every edge pair under every mode
            pairs = list(pairs_all)
            pairs += [(rnd(), rnd()) for _ in range(2 * nrandom)]
            for name, smt in FP_ARITH.items():
                for a, b in pairs:
                    r = f"({smt} {rm} {fp_term(a, e, p)} {fp_term(b, e, p)})"
                    cases.append(
                        (
                            name,
                            w,
                            [(a, ft), (b, ft)],
                            f"{mode} {{0}}, {{1}} : {ft}",
                            fp_bits_ref(r, e, p),
                            (fp_expr_solvers(ft), f"fpbin {smt} {ft} {rm} {a} {b}"),
                        )
                    )
            triples = [tuple(rng.choice(edges) for _ in range(3)) for _ in range(40)]
            # x * 1 - x: pins the sign of an exact-zero fma under each mode
            one = ((1 << (e - 1)) - 1) << (p - 1)
            sign = 1 << (w - 1)
            exp_mask = ((1 << e) - 1) << (p - 1)
            triples += [(x, one, x ^ sign) for x in edges if x & exp_mask != exp_mask]
            triples += [(rnd(), rnd(), rnd()) for _ in range(2 * nrandom)]
            for a, b, c in triples:
                r = (
                    f"(fp.fma {rm} {fp_term(a, e, p)} {fp_term(b, e, p)} "
                    f"{fp_term(c, e, p)})"
                )
                cases.append(
                    (
                        "sea.fp.fma",
                        w,
                        [(a, ft), (b, ft), (c, ft)],
                        f"{mode} {{0}}, {{1}}, {{2}} : {ft}",
                        fp_bits_ref(r, e, p),
                        (fp_expr_solvers(ft), f"fpfma {ft} {rm} {a} {b} {c}"),
                    )
                )
        for pred, smt in FP_CMPS.items():
            pairs = rng.sample(pairs_all, 40)
            sign = 1 << (w - 1)
            pairs += [(a, a) for a in edges] + [(0, sign), (sign, 0)]
            pairs += [(rnd(), rnd()) for _ in range(nrandom)]
            for a, b in pairs:
                cond = smt.replace("A", fp_term(a, e, p)).replace("B", fp_term(b, e, p))
                cases.append(
                    (
                        "sea.fp.cmp",
                        w,
                        [(a, ft), (b, ft)],
                        f"{pred}, {{0}}, {{1}} : {ft}",
                        f"(ite {cond} #b1 #b0)",
                        f"fpcmp {FP_CMP_OUTCOMES[pred]} {ft} {a} {b}",
                    )
                )
        masks = [1 << i for i in range(10)] + list(FP_UNIONS.values())
        for a in edges + [rnd() for _ in range(nrandom)]:
            for mask in masks + [rng.randint(1, (1 << 10) - 1) for _ in range(2)]:
                cases.append(
                    (
                        "sea.fp.class",
                        w,
                        [(a, ft)],
                        f"{{0}} [{fp_mask_text(mask)}] : {ft}",
                        fp_class_ref(a, mask, e, p),
                        f"fpclass {mask} {ft} {a}",
                    )
                )
    return cases


# The conversions (FloatingPoint.md, 5.2, 7.3, 9; stage S2).
# ops with a float result (read as bits by a bitcast on the op's line)
FP_FLOAT_RESULT = (
    set(FP_ARITH)
    | set(FP_MINMAX)
    | {
        "sea.fp.exp",
        "sea.fp.sqrt",
        "sea.fp.reciprocal",
        "sea.fp.log",
        "sea.fp.rsqrt",
        "sea.fp.fma",
        "sea.fp.convert",
        "sea.fp.from_si",
        "sea.fp.from_ui",
    }
)
# ops whose result can be a NaN: a NaN result must not fold (7.2)
FP_NAN_RESULT = (
    set(FP_ARITH)
    | set(FP_MINMAX)
    | {
        "sea.fp.fma",
        "sea.fp.convert",
        "sea.fp.exp",
        "sea.fp.sqrt",
        "sea.fp.reciprocal",
        "sea.fp.log",
        "sea.fp.rsqrt",
    }
)
FP_TO_INT = ("sea.fp.to_si", "sea.fp.to_ui")
FP_TO_INT_WIDTHS = (1, 2, 8, 16, 17, 32, 33, 64, 65)
FP_FROM_INT_WIDTHS = (1, 2, 8, 11, 12, 16, 17, 24, 25, 32, 64, 65, 128)


def fp_floor_bits(x, e, p):
    """The bits of the largest value of the format (e, p) at most x, a
    rational >= 0 (the largest finite value when x is above it). Only
    picks inputs: the reference is z3's value of whatever bits it gives."""
    bias, frac = (1 << (e - 1)) - 1, p - 1
    if x == 0:
        return 0
    k = x.numerator.bit_length() - x.denominator.bit_length()
    while Fraction(2) ** k > x:
        k -= 1
    while Fraction(2) ** (k + 1) <= x:
        k += 1
    if k > bias:
        return (((1 << e) - 2) << frac) | ((1 << frac) - 1)
    if k < 1 - bias:  # subnormal
        return int(x * Fraction(2) ** (frac + bias - 1))
    m = int(x * Fraction(2) ** (frac - k))
    return ((k + bias) << frac) | (m - (1 << frac))


def fp_around(xs, e, p):
    """For each rational x: the format's values just below, at (when exact)
    and just above x, both signs of the value as given."""
    sign = 1 << (e + p - 1)
    out = set()
    for x in xs:
        b = fp_floor_bits(abs(x), e, p)
        for v in (b - 1, b, b + 1):
            if 0 <= v < sign:
                out.add(v | (sign if x < 0 else 0))
    return sorted(out)


def fp_to_int_ref(name, a, rm, e, p, w):
    """The value of to_si / to_ui (FloatingPoint.md, 7.3), written from the
    design's formulas: t = roundToIntegral(rm, x); NaN gives 0; to_si:
    t >= 2^(w-1) the maximum, t <= -2^(w-1) the minimum (fp.leq: -inf
    against a bound that rounded to -inf); to_ui: t >= 2^w the maximum,
    t <= +0 gives 0; else fp.to_sbv / fp.to_ubv of t. The bounds are
    powers of two: exact in the format or rounded to an infinity."""
    x = fp_term(a, e, p)
    if name == "sea.fp.to_si":
        hi, lo = 1 << (w - 1), -(1 << (w - 1))
        top, bot = (1 << (w - 1)) - 1, 1 << (w - 1)
        conv = f"((_ fp.to_sbv {w}) RTZ t)"
    else:
        hi, lo = 1 << w, 0
        top, bot = (1 << w) - 1, 0
        conv = f"((_ fp.to_ubv {w}) RTZ t)"
    hi_t = f"((_ to_fp {e} {p}) RNE {hi}.0)"
    lo_t = f"((_ to_fp {e} {p}) RNE (- {-lo}.0))" if lo else f"(_ +zero {e} {p})"
    return (
        f"(let ((x {x})) (let ((t (fp.roundToIntegral {rm} x))) "
        f"(ite (fp.isNaN x) {bv(0, w)} (ite (fp.geq t {hi_t}) {bv(top, w)} "
        f"(ite (fp.leq t {lo_t}) {bv(bot, w)} {conv})))))"
    )


def fp_saturated_ref(case):
    """For a to_si / to_ui case, 1 when the conversion saturates (APFloat's
    opInvalidOp: a NaN, an infinity, or t out of the range of the
    integer), else 0: a conversion without `saturating` that saturates
    must not fold (7.2). None for other ops."""
    name, w, operands, template = case[:4]
    if name not in FP_TO_INT:
        return None
    a, ft = operands[0]
    e, p = FP_E_P[ft]
    rm = FP_MODES[template.split(" ", 1)[0]]
    x = fp_term(a, e, p)
    if name == "sea.fp.to_si":
        hi, lo = 1 << (w - 1), f"((_ to_fp {e} {p}) RNE (- {1 << (w - 1)}.0))"
    else:
        hi, lo = 1 << w, f"(_ +zero {e} {p})"
    hi_t = f"((_ to_fp {e} {p}) RNE {hi}.0)"
    return (
        f"(let ((x {x})) (let ((t (fp.roundToIntegral {rm} x))) "
        f"(ite (or (fp.isNaN x) (fp.isInfinite x) (fp.geq t {hi_t}) "
        f"(fp.lt t {lo})) #b1 #b0)))"
    )


def build_fp_conv_cases(rng, nrandom, conv_pairs=None, int_formats=FP_FORMATS):
    """The conversion cases: (op, result width, [(bits, type or width)],
    template, smt, expr_line). Edge values of each format and integer width,
    the values just below, at and above each integer bound and each
    format's overflow and ties, half-way values, random values; every
    rounding mode on the bound, tie and half-way values. `conv_pairs`: the
    (source, target) formats of convert (default: every ordered pair of
    distinct formats of FP_FORMATS); `int_formats`: the formats of the
    integer conversions."""
    cases = []
    modes = list(FP_MODES.items())
    if conv_pairs is None:
        conv_pairs = [(s, d) for s in FP_FORMATS for d in FP_FORMATS if s != d]
    # convert: every ordered pair of distinct formats
    for (src, e, p), (dst, e2, p2) in conv_pairs:
        w2 = e2 + p2
        bias2 = (1 << (e2 - 1)) - 1
        # the target's largest finite value and the tie above it, its
        # smallest subnormal and normal, ties around 1 and 2^p2
        big = (2 - Fraction(1, 2 ** (p2 - 1))) * Fraction(2) ** bias2
        half_ulp = Fraction(2) ** (bias2 - p2)
        tiny = Fraction(2) ** (2 - bias2 - p2)
        norm = Fraction(2) ** (1 - bias2)
        xs = [
            big,
            big + half_ulp,
            big + 2 * half_ulp,
            tiny,
            tiny / 2,
            3 * tiny / 2,
            norm,
            norm - tiny / 2,
            1 + Fraction(1, 2**p2),
            1 + Fraction(3, 2**p2),
            Fraction(2) ** p2 + 1,
            Fraction(2) ** p2 + 3,
        ]
        xs += [-x for x in xs]
        special = fp_around(xs, e, p)
        for mode, rm in modes:
            vals = special + fp_edge_values(e, p)
            vals += [fp_random(rng, e, p) for _ in range(nrandom)]
            for a in vals:
                r = f"((_ to_fp {e2} {p2}) {rm} {fp_term(a, e, p)})"
                cases.append(
                    (
                        "sea.fp.convert",
                        w2,
                        [(a, src)],
                        f"{mode} {{0}} : {src} to {dst}",
                        fp_bits_ref(r, e2, p2),
                        (
                            fp_expr_solvers(src, dst),
                            f"fpconv {rm} {src} {dst} {a}",
                        ),
                    )
                )
    # from_si / from_ui: every width, each format's ties and overflow
    for ft, e, p in int_formats:
        wf = e + p
        bias = (1 << (e - 1)) - 1
        big = (2 - Fraction(1, 2 ** (p - 1))) * Fraction(2) ** bias
        half_ulp = Fraction(2) ** (bias - p)
        ints = {
            2**p + 1,  # a tie: to even 2^p, away 2^p + 2
            2**p + 3,  # a tie: to even 2^p + 4
            2 ** (p + 1) + 2,
            2 ** (p + 1) + 3,
            2**30 + 2**22 + 1,  # once to bf16 0x4e81, through f32 0x4e80
            2**31 - 1,
            2**63 - 1,
        }
        if big.denominator == 1:  # f16: 65504, the tie 65520 above it
            ints |= {int(big), int(big + half_ulp) - 1, int(big + half_ulp)}
            ints |= {int(big + half_ulp) + 1, int(big + 2 * half_ulp)}
        for w in FP_FROM_INT_WIDTHS:
            m = (1 << w) - 1
            vals = set(edge_values(w))
            for i in ints:
                vals |= {i & m, -i & m}
            vals = sorted(vals)
            for name in ("sea.fp.from_si", "sea.fp.from_ui"):
                signed = name == "sea.fp.from_si"
                conv = f"(_ to_fp {e} {p})" if signed else f"(_ to_fp_unsigned {e} {p})"
                for mode, rm in modes:
                    vs = vals + [
                        rng.getrandbits(rng.randint(1, w)) for _ in range(nrandom // 2)
                    ]
                    for a in vs:
                        cases.append(
                            (
                                name,
                                wf,
                                [(a, w)],
                                f"{mode} {{0}} : i{w} to {ft}",
                                fp_bits_ref(f"({conv} {rm} {bv(a, w)})", e, p),
                                (
                                    fp_expr_solvers(ft),
                                    f"fpfromint {'s' if signed else 'u'} {rm} "
                                    f"{w} {ft} {a}",
                                ),
                            )
                        )
    # to_si / to_ui: every width, the values around each bound, half-way
    # values, with and without saturating
    for ft, e, p in int_formats:
        edges = fp_edge_values(e, p)
        for w in FP_TO_INT_WIDTHS:
            for name in FP_TO_INT:
                if name == "sea.fp.to_si":
                    lo, hi = -(2 ** (w - 1)), 2 ** (w - 1) - 1
                else:
                    lo, hi = 0, 2**w - 1
                xs = [Fraction(b) + d for b in (lo, hi) for d in (-1, 0, 1)]
                xs += [Fraction(b) + Fraction(d, 2) for b in (lo, hi) for d in (-1, 1)]
                xs += [Fraction(k, 2) for k in (-5, -3, -1, 1, 3, 5)]
                xs += [Fraction(-2, 5), Fraction(-3, 5)]
                special = fp_around(xs, e, p)
                for mode, rm in modes:
                    vals = special + [fp_random(rng, e, p) for _ in range(nrandom // 2)]
                    # the edge values under one mode each
                    vals += [a for a in edges if rng.random() < 0.3]
                    for a in vals:
                        sat = " saturating" if rng.random() < 0.5 else ""
                        cases.append(
                            (
                                name,
                                w,
                                [(a, ft)],
                                f"{mode} {{0}}{sat} : {ft} to i{w}",
                                fp_to_int_ref(name, a, rm, e, p, w),
                                (
                                    fp_expr_solvers(ft),
                                    f"fptoint {'s' if name == 'sea.fp.to_si' else 'u'}"
                                    f" {rm} {ft} {w} {a}",
                                ),
                            )
                        )
    return cases


# f64 (11, 53), not in FP_FORMATS: its cases are a sample of the cases of
# the other formats, drawn by build_f64_cases from a generator of their own
# (FloatingPoint.md, "As implemented (numerics)"); --exhaustive-fp runs
# larger samples (full=True)
FP_F64 = ("f64", 11, 53)


def build_f64_cases(rng, nrandom, full=False):
    """The f64 cases, in the tuples of build_fp_cases: the bitcast pair, the
    arithmetic ops under the five modes (a sample of the edge pairs, all of
    them with `full`), fma, every compare predicate, the classes, the
    conversions to and from the other formats, from_si / from_ui and
    to_si / to_ui at every width."""
    ft, e, p = FP_F64
    w = e + p
    cases = []
    edges = fp_edge_values(e, p)
    pairs_all = [(a, b) for a in edges for b in edges]
    sign = 1 << (w - 1)
    nans = [
        0x7FF8000000000000,
        0x7FF8000000000001,
        0xFFF8000000000000,
        0x7FF0000000000001,
        0xFFF7FFFFFFFFFFFF,
    ]
    for a in edges + nans + [rng.getrandbits(w) for _ in range(nrandom)]:
        cases.append(
            ("sea.bitcast", w, [(a, w)], f"{{0}} : i{w} to {ft}", bv(a, w), None)
        )

    def rnd():
        return fp_random(rng, e, p)

    for mode, rm in FP_MODES.items():
        pairs = list(pairs_all) if full else rng.sample(pairs_all, 40)
        pairs += [(rnd(), rnd()) for _ in range(2 * nrandom)]
        for name, smt in FP_ARITH.items():
            for a, b in pairs:
                r = f"({smt} {rm} {fp_term(a, e, p)} {fp_term(b, e, p)})"
                cases.append(
                    (
                        name,
                        w,
                        [(a, ft), (b, ft)],
                        f"{mode} {{0}}, {{1}} : {ft}",
                        fp_bits_ref(r, e, p),
                        (fp_expr_solvers(ft), f"fpbin {smt} {ft} {rm} {a} {b}"),
                    )
                )
        one = ((1 << (e - 1)) - 1) << (p - 1)
        exp_mask = ((1 << e) - 1) << (p - 1)
        triples = [tuple(rng.choice(edges) for _ in range(3)) for _ in range(10)]
        triples += [(x, one, x ^ sign) for x in edges if x & exp_mask != exp_mask]
        triples += [(rnd(), rnd(), rnd()) for _ in range(nrandom)]
        for a, b, c in triples:
            r = f"(fp.fma {rm} {fp_term(a, e, p)} {fp_term(b, e, p)} {fp_term(c, e, p)})"
            cases.append(
                (
                    "sea.fp.fma",
                    w,
                    [(a, ft), (b, ft), (c, ft)],
                    f"{mode} {{0}}, {{1}}, {{2}} : {ft}",
                    fp_bits_ref(r, e, p),
                    (fp_expr_solvers(ft), f"fpfma {ft} {rm} {a} {b} {c}"),
                )
            )
    for pred, smt in FP_CMPS.items():
        pairs = rng.sample(pairs_all, 8) + [(a, a) for a in edges]
        pairs += [(0, sign), (sign, 0)] + [(rnd(), rnd()) for _ in range(nrandom // 2)]
        for a, b in pairs:
            cond = smt.replace("A", fp_term(a, e, p)).replace("B", fp_term(b, e, p))
            cases.append(
                (
                    "sea.fp.cmp",
                    w,
                    [(a, ft), (b, ft)],
                    f"{pred}, {{0}}, {{1}} : {ft}",
                    f"(ite {cond} #b1 #b0)",
                    f"fpcmp {FP_CMP_OUTCOMES[pred]} {ft} {a} {b}",
                )
            )
    masks = [1 << i for i in range(10)] + list(FP_UNIONS.values())
    for a in edges + [rnd() for _ in range(nrandom // 2)]:
        for mask in masks:
            cases.append(
                (
                    "sea.fp.class",
                    w,
                    [(a, ft)],
                    f"{{0}} [{fp_mask_text(mask)}] : {ft}",
                    fp_class_ref(a, mask, e, p),
                    f"fpclass {mask} {ft} {a}",
                )
            )
    cases += build_fp_conv_cases(
        rng,
        nrandom,
        conv_pairs=[(FP_F64, f) for f in FP_FORMATS]
        + [(f, FP_F64) for f in FP_FORMATS],
        int_formats=(FP_F64,),
    )
    return cases


def fp_minmax_ref(name, a, b, e, p):
    """The value of a max / min case (FloatingPoint.md, D23), from IEEE 754-
    2019's definitions over the FP predicates (not z3's fp.max / fp.min,
    which leave +0 against -0 open): NaN cases first, then two zeros of
    different signs ordered -0 < +0, else fp.lt; the result is an
    operand's bits or the canonical NaN."""
    return fp_minmax_term(
        name, fp_term(a, e, p), fp_term(b, e, p), bv(a, e + p), bv(b, e + p), e, p
    )


def fp_minmax_term(name, A, B, ba, bb, e, p):
    """fp_minmax_ref over the FP terms A, B of the operands and their bits
    ba, bb (constants, or the free bit-vectors of the proofs)."""
    is_max, number = FP_MINMAX[name]
    canon = bv(fp_canonical_nan(e, p), e + p)
    # the operand that wins when both are numbers
    if is_max:
        zeros = f"(ite (fp.isNegative {A}) {bb} {ba})"
        order = f"(ite (fp.lt {A} {B}) {bb} {ba})"
    else:
        zeros = f"(ite (fp.isNegative {A}) {ba} {bb})"
        order = f"(ite (fp.lt {B} {A}) {bb} {ba})"
    num = f"(ite (and (fp.isZero {A}) (fp.isZero {B})) {zeros} {order})"
    if number:
        return (
            f"(ite (fp.isNaN {A}) (ite (fp.isNaN {B}) {canon} {bb}) "
            f"(ite (fp.isNaN {B}) {ba} {num}))"
        )
    return f"(ite (or (fp.isNaN {A}) (fp.isNaN {B})) {canon} {num})"


def build_fp_minmax_cases(rng, nrandom):
    """The max / min cases of every format (f64 included), last, from a
    generator of their own: a sample of the edge pairs, every pair of
    zeros and NaNs of both kinds and signs against numbers, random pairs."""
    cases = []
    for ft, e, p in FP_FORMATS + (FP_F64,):
        w = e + p
        edges = fp_edge_values(e, p)
        sign = 1 << (w - 1)
        exp = ((1 << e) - 1) << (p - 1)
        quiet = 1 << (p - 2)
        specials = [0, sign, exp | quiet, sign | exp | quiet | 1, exp | 1]
        pairs = [(a, b) for a in specials for b in specials + edges[12:16]]
        pairs += [(b, a) for a, b in pairs]
        pairs += rng.sample([(a, b) for a in edges for b in edges], 40)
        pairs += [(fp_random(rng, e, p), fp_random(rng, e, p)) for _ in range(nrandom)]
        for name, (is_max, number) in FP_MINMAX.items():
            for a, b in pairs:
                cases.append(
                    (
                        name,
                        w,
                        [(a, ft), (b, ft)],
                        f"{{0}}, {{1}} : {ft}",
                        fp_minmax_ref(name, a, b, e, p),
                        f"fpminmax {'max' if is_max else 'min'} "
                        f"{'num' if number else 'nan'} {ft} {a} {b}",
                    )
                )
    return cases


# sea.fp.exp (FloatingPoint.md, D24): e^x correctly rounded to nearest even.
# The reference is Python's decimal module (exp correctly rounded to the
# context's precision, ROUND_HALF_EVEN), independent of LLVM libc, then one
# rounding to the format; --exhaustive-fp checks it against mpmath too.
EXP_DECIMAL_PREC = 60


def fp_value(a, e, p):
    """The value of finite float bits a of the format (e, p), as a
    Fraction."""
    bias, frac = (1 << (e - 1)) - 1, p - 1
    neg = a >> (e + p - 1) & 1
    ex = a >> frac & ((1 << e) - 1)
    m = a & ((1 << frac) - 1)
    if ex == 0:
        v = Fraction(m) * Fraction(2) ** (1 - bias - frac)
    else:
        v = Fraction(m + (1 << frac)) * Fraction(2) ** (ex - bias - frac)
    return -v if neg else v


def fp_round_nearest_even(y, e, p, tie_margin):
    """The bits of the positive rational y rounded to nearest even to the
    format (e, p), +inf above its range. y is the reference's value, whose
    error is far below tie_margin ulp: a value whose distance to a midpoint
    is below tie_margin ulp could round either way, an error (no such input
    is known for exp, whose values at nonzero rationals are
    transcendental)."""
    bias, frac = (1 << (e - 1)) - 1, p - 1
    emin, emax = 1 - bias, bias
    k = y.numerator.bit_length() - y.denominator.bit_length()
    while Fraction(2) ** k > y:
        k -= 1
    while Fraction(2) ** (k + 1) <= y:
        k += 1
    E = max(k, emin)
    ulp = Fraction(2) ** (E - frac)
    q = y / ulp
    r = q.numerator // q.denominator
    rest = q - r
    if abs(rest - Fraction(1, 2)) < tie_margin:
        raise ValueError(f"exp reference too close to a midpoint: {y}")
    if rest > Fraction(1, 2):
        r += 1
    if r == 1 << p:  # carried into the next binade
        r >>= 1
        E += 1
    if E > emax:
        return ((1 << e) - 1) << frac
    if r < 1 << frac:  # subnormal (E == emin)
        return r
    return ((E + bias) << frac) | (r - (1 << frac))


def fp_exp_bits(a, e, p, exact_exp=None):
    """The bits of sea.fp.exp of bits a in the format (e, p): NaN in,
    canonical NaN out; exp(+-inf) = +inf / +0; otherwise e^x rounded to
    nearest even. `exact_exp(x)` (x a Fraction) is a high-precision value
    of e^x as a Fraction; the default is the decimal module's."""
    w = e + p
    exp_mask = ((1 << e) - 1) << (p - 1)
    sign = 1 << (w - 1)
    if a & exp_mask == exp_mask:
        if a & ((1 << (p - 1)) - 1):
            return fp_canonical_nan(e, p)
        return 0 if a & sign else exp_mask
    x = fp_value(a, e, p)
    if x == 0:
        return ((1 << (e - 1)) - 1) << (p - 1)  # 1
    bias = (1 << (e - 1)) - 1
    # far outside the range: certainly an overflow or a zero (ln 2 > 0.69)
    if x > Fraction(7, 10) * (bias + 2):
        return exp_mask
    if x < -Fraction(7, 10) * (bias + p + 2) - 1:
        return 0
    y = (exact_exp or exp_decimal)(x)
    return fp_round_nearest_even(y, e, p, Fraction(1, 10**40))


def exp_decimal(x):
    """e^x for a rational x with a binary denominator, from the decimal
    module at EXP_DECIMAL_PREC digits (x converts to far more digits than the reference needs)."""
    with decimal.localcontext() as ctx:
        ctx.Emax = 10**6
        ctx.Emin = -(10**6)
        ctx.prec = (
            EXP_DECIMAL_PREC + 5 + len(str(x.denominator)) + len(str(x.numerator))
        )
        dx = decimal.Decimal(x.numerator) / decimal.Decimal(x.denominator)
        ctx.prec = EXP_DECIMAL_PREC
        return Fraction(dx.exp())


def exp_mpmath(x):
    """e^x from mpmath at 256 bits (the cross-check of --exhaustive-fp)."""
    import mpmath

    with mpmath.workprec(256):
        y = mpmath.exp(mpmath.mpf(x.numerator) / x.denominator)
        man, ex = y.man_exp
        return Fraction(man) * Fraction(2) ** ex


def fp_exp_specials(e, p):
    """Inputs where exp is hard to get right: around the overflow and
    underflow thresholds, around 0 (where e^x rounds to 1 or its
    neighbours), and +-1, +-ln 2 multiples."""
    bias = (1 << (e - 1)) - 1
    ln2 = Fraction(6931471805599453094, 10**19)
    xs = [
        (bias + 1) * ln2,  # overflow
        (1 - bias) * ln2,  # smallest normal
        (2 - bias - p) * ln2,  # smallest subnormal
        (1 - bias - p) * ln2,  # half of it
        Fraction(1, 2**p),
        Fraction(1, 2 ** (p + 1)),
        Fraction(1),
        ln2,
        10 * ln2,
        Fraction(1, 3),
    ]
    xs += [-x for x in xs]
    return fp_around(xs, e, p)


def build_fp_exp_cases(rng, nrandom):
    """The sea.fp.exp cases of every format (to nearest even only), last,
    from a generator of their own: edge values, the hard inputs of
    fp_exp_specials, random values in the format's range of exp and around
    0. The reference is a constant (fp_exp_bits), no sea-expr-eval line:
    the VC does not encode exp."""
    cases = []
    for ft, e, p in FP_FORMATS + (FP_F64,):
        w = e + p
        vals = fp_edge_values(e, p) + fp_exp_specials(e, p)
        if ft == "f16":
            # the f16 inputs whose correctly rounded f32 exp, rounded again
            # to f16, is not the correctly rounded f16 one (sea-run goes
            # through f64; FloatingPoint.md, D24)
            vals += [0x1F79, 0x25CF]
        bias = (1 << (e - 1)) - 1
        for _ in range(4 * nrandom):
            # an exponent field from 2^-(p+2) to the overflow threshold
            ex = rng.randint(max(1, bias - p - 2), bias + (e - 1).bit_length() + 2)
            vals.append(
                (rng.getrandbits(1) << (w - 1))
                | (ex << (p - 1))
                | rng.getrandbits(p - 1)
            )
        vals += [fp_random(rng, e, p) for _ in range(nrandom)]
        for a in vals:
            cases.append(
                (
                    "sea.fp.exp",
                    w,
                    [(a, ft)],
                    f"to_nearest_even {{0}} : {ft}",
                    bv(fp_exp_bits(a, e, p), w),
                    None,
                )
            )
    return cases


# sea.fp.sqrt / sea.fp.reciprocal (FpMath.md, 4): the SMT-LIB term of each
FP_SQRT_RECIP = {
    "sea.fp.sqrt": ("sqrt", lambda rm, A, e, p: f"(fp.sqrt {rm} {A})"),
    "sea.fp.reciprocal": (
        "recip",
        lambda rm, A, e, p: (
            f"(fp.div {rm} {fp_term(((1 << (e - 1)) - 1) << (p - 1), e, p)} {A})"
        ),
    ),
}


def fp_square_input(rng, e, p):
    """A float whose square root is exact: the square of a random value of
    at most p // 2 bits, scaled by an even power of two in range."""
    bias = (1 << (e - 1)) - 1
    k = rng.randint(1, (1 << (p // 2)) - 1)
    sq = k * k
    ex = 2 * rng.randint(-((bias - 1) // 2), (bias - p) // 2)
    x = Fraction(sq) * Fraction(2) ** ex
    return fp_round_nearest_even(x, e, p, Fraction(0))


def build_fp_sqrt_recip_cases(rng, nrandom):
    """The sea.fp.sqrt / reciprocal cases of every format under the five
    modes, last, from a generator of their own: edge values, exact squares,
    random values; the reference is z3's fp.sqrt / fp.div of 1.0, the
    sea-expr-eval line the VC's encoding."""
    cases = []
    for ft, e, p in FP_FORMATS + (FP_F64,):
        w = e + p
        vals = fp_edge_values(e, p)
        vals += [fp_square_input(rng, e, p) for _ in range(nrandom)]
        vals += [fp_random(rng, e, p) for _ in range(nrandom)]
        for mode, rm in FP_MODES.items():
            for name, (word, term) in FP_SQRT_RECIP.items():
                for a in vals:
                    cases.append(
                        (
                            name,
                            w,
                            [(a, ft)],
                            f"{mode} {{0}} : {ft}",
                            fp_bits_ref(term(rm, fp_term(a, e, p), e, p), e, p),
                            (fp_expr_solvers(ft), f"fpun {word} {ft} {rm} {a}"),
                        )
                    )
    return cases


def fp_signed_bits(y, e, p):
    """The bits of the nonzero rational y rounded to nearest even to the
    format (e, p) (fp_round_nearest_even of |y| with y's sign)."""
    bits = fp_round_nearest_even(abs(y), e, p, Fraction(1, 10**40))
    return bits | (1 << (e + p - 1)) if y < 0 else bits


def decimal_of(x, prec):
    """x (a Fraction with a binary denominator) as a Decimal, exactly at
    the context precision `prec` + its digits."""
    dn = decimal.Decimal(x.numerator)
    dd = decimal.Decimal(x.denominator)
    with decimal.localcontext() as ctx:
        ctx.prec = prec + 5 + len(str(x.denominator)) + len(str(x.numerator))
        return dn / dd


def fp_log_bits(a, e, p):
    """The bits of sea.fp.log of bits a in the format (e, p): NaN or a
    negative input gives the canonical NaN, +-0 gives -inf, +inf gives +inf,
    1 gives +0; else ln x from the decimal module at EXP_DECIMAL_PREC
    digits, rounded once to nearest even."""
    w = e + p
    exp_mask = ((1 << e) - 1) << (p - 1)
    sign = 1 << (w - 1)
    if a & exp_mask == exp_mask and a & ((1 << (p - 1)) - 1):
        return fp_canonical_nan(e, p)
    if a & ~sign == 0:
        return sign | exp_mask  # -inf
    if a & sign:
        return fp_canonical_nan(e, p)
    if a == exp_mask:
        return exp_mask
    x = fp_value(a, e, p)
    if x == 1:
        return 0
    dx = decimal_of(x, EXP_DECIMAL_PREC)
    with decimal.localcontext() as ctx:
        ctx.Emax, ctx.Emin = 10**6, -(10**6)
        ctx.prec = EXP_DECIMAL_PREC
        y = Fraction(dx.ln())
    return fp_signed_bits(y, e, p)


def fp_rsqrt_bits(a, e, p):
    """The bits of sea.fp.rsqrt of bits a in the format (e, p): NaN or a
    negative input gives the canonical NaN, +-0 gives +-inf, +inf gives +0;
    else 1 / sqrt x from the decimal module at EXP_DECIMAL_PREC digits,
    rounded once to nearest even (no input is a tie: FpMath.md, 2.2)."""
    w = e + p
    exp_mask = ((1 << e) - 1) << (p - 1)
    sign = 1 << (w - 1)
    if a & exp_mask == exp_mask and a & ((1 << (p - 1)) - 1):
        return fp_canonical_nan(e, p)
    if a & ~sign == 0:
        return (a & sign) | exp_mask  # +-inf
    if a & sign:
        return fp_canonical_nan(e, p)
    if a == exp_mask:
        return 0
    dx = decimal_of(fp_value(a, e, p), EXP_DECIMAL_PREC)
    with decimal.localcontext() as ctx:
        ctx.Emax, ctx.Emin = 10**6, -(10**6)
        ctx.prec = EXP_DECIMAL_PREC
        y = Fraction(1 / dx.sqrt())
    return fp_signed_bits(y, e, p)


FP_LOG_RSQRT = {"sea.fp.log": fp_log_bits, "sea.fp.rsqrt": fp_rsqrt_bits}


def build_fp_log_rsqrt_cases(rng, nrandom):
    """The sea.fp.log / rsqrt cases of every format (to nearest even only),
    last, from a generator of their own: edge values, values around 1 and
    powers of two, random positive values; the reference is a constant
    (fp_log_bits / fp_rsqrt_bits), no sea-expr-eval line: the VC does not
    encode them."""
    cases = []
    for ft, e, p in FP_FORMATS + (FP_F64,):
        w = e + p
        bias = (1 << (e - 1)) - 1
        one = bias << (p - 1)
        vals = fp_edge_values(e, p)
        vals += [one - 2, one - 1, one + 1, one + 2, 2 * one, (bias + 1) << (p - 1)]
        for _ in range(4 * nrandom):
            vals.append(rng.getrandbits(w - 1))  # positive, any exponent
        vals += [fp_random(rng, e, p) for _ in range(nrandom)]
        for name, ref in FP_LOG_RSQRT.items():
            for a in vals:
                cases.append(
                    (
                        name,
                        w,
                        [(a, ft)],
                        f"to_nearest_even {{0}} : {ft}",
                        bv(ref(a, e, p), w),
                        None,
                    )
                )
    return cases


def fp_width(ft):
    """The width of a float type."""
    return {"f64": 64, "f32": 32, "f16": 16, "bf16": 16}[ft]


def fp_const(v, ft):
    """A float sea.const of bits v (MLIR's hex form keeps the bits)."""
    w = fp_width(ft)
    return f"sea.const 0x{v:0{w // 4}X} : {ft}"


def operand_const(v, ow):
    """The constant of an operand: an integer of width ow, or a float of
    type ow (bits v)."""
    if isinstance(ow, str):
        return fp_const(v, ow)
    return f"sea.const {v} : i{ow}"


def fp_op_line(i, name, template, names):
    """The line of a sea.fp case, the result %r<i>: an arithmetic result is
    read as its bits by a bitcast on the same line."""
    op = f"{name} {template.format(*names)}"
    if name in FP_FLOAT_RESULT:
        ft = template.rsplit(" ", 1)[1]
        w = fp_width(ft)
        return f"%r{i}_f = {op} %r{i} = sea.bitcast %r{i}_f : {ft} to i{w}"
    return f"%r{i} = {op}"


FP_ENV = (
    'module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee", '
    'fp_to_int = "saturate"}} {\n'
)


def host_f32(case):
    """The host's f32 value of a case (FloatingPoint.md, 9), or None for a
    case outside the host oracle (not f32 under to_nearest_even, not
    add / sub / mul / fma / cmp). A NaN result is the canonical NaN: the
    comparison is by NaN-ness only."""
    name, _, operands, template = case[:4]
    if not template.endswith(": f32"):
        return None
    if name != "sea.fp.cmp" and not template.startswith("to_nearest_even "):
        return None
    if name not in FP_ARITH and name not in ("sea.fp.fma", "sea.fp.cmp"):
        return None
    x = [struct.unpack("<f", struct.pack("<I", v))[0] for v, _ in operands]

    def bits(d):
        if d != d:
            return fp_canonical_nan(8, 24)
        # one rounding of the double to f32 (C's conversion, RNE)
        return struct.unpack("<I", bytes(ctypes.c_float(d)))[0]

    if name == "sea.fp.add":
        return bits(x[0] + x[1])
    if name == "sea.fp.sub":
        return bits(x[0] - x[1])
    if name == "sea.fp.mul":
        return bits(x[0] * x[1])
    if name == "sea.fp.div":
        # one rounding of the double quotient to f32 (exact, 53 >= 2 * 24
        # + 2); Python raises on a zero divisor: IEEE's value instead
        if x[1] == 0:
            if x[0] != x[0] or x[0] == 0:
                return bits(math.nan)
            neg = (math.copysign(1, x[0]) < 0) != (math.copysign(1, x[1]) < 0)
            return bits(-math.inf if neg else math.inf)
        return bits(x[0] / x[1])
    if name == "sea.fp.fma":
        return bits(LIBM.fmaf(*x))
    a, b = x
    unordered = a != a or b != b
    pred = template.split(",", 1)[0]
    holds = {
        "false": False,
        "oeq": not unordered and a == b,
        "ogt": not unordered and a > b,
        "oge": not unordered and a >= b,
        "olt": not unordered and a < b,
        "ole": not unordered and a <= b,
        "one": not unordered and a != b,
        "ord": not unordered,
        "ueq": unordered or a == b,
        "ugt": unordered or a > b,
        "uge": unordered or a >= b,
        "ult": unordered or a < b,
        "ule": unordered or a <= b,
        "une": unordered or a != b,
        "uno": unordered,
        "true": True,
    }[pred]
    return int(holds)


def host_conv(case):
    """The host's value of a conversion case (FloatingPoint.md, 9), or None
    outside the host oracle. To nearest even only, except to_si / to_ui,
    whose rounding is Python's exact integer rounding of a double (trunc,
    floor, ceil, round half to even; not to nearest away). Formats the host
    has: f32 (ctypes, C's conversion from double, one rounding) and f16
    (struct's `e`, one rounding from double; an overflow raises and is
    skipped); a double holds every f32 and f16 value exactly. Integer to
    float only for |v| <= 2^53 (exact in a double, so one rounding); float
    to integer only in the range (C: undefined outside it)."""
    name, w, operands, template = case[:4]
    a, src = operands[0]
    mode = template.split(" ", 1)[0]
    host = ("f32", "f16")

    def to_double(v, ft):
        if ft == "f32":
            return struct.unpack("<f", struct.pack("<I", v))[0]
        return struct.unpack("<e", struct.pack("<H", v))[0]

    def to_bits(d, ft):
        if d != d:
            return fp_canonical_nan(*FP_E_P[ft])
        if ft == "f32":
            return struct.unpack("<I", bytes(ctypes.c_float(d)))[0]
        try:
            return struct.unpack("<H", struct.pack("<e", d))[0]
        except OverflowError:
            return None

    if name == "sea.fp.convert":
        dst = template.rsplit(" ", 1)[1]
        if mode != "to_nearest_even" or src not in host or dst not in host:
            return None
        return to_bits(to_double(a, src), dst)
    if name in ("sea.fp.from_si", "sea.fp.from_ui"):
        dst = template.rsplit(" ", 1)[1]
        if mode != "to_nearest_even" or dst not in host:
            return None
        v = a
        if name == "sea.fp.from_si" and v >> (src - 1):
            v -= 1 << src
        if abs(v) > 2**53:
            return None
        return to_bits(float(v), dst)
    if name in FP_TO_INT:
        rnd = {
            "toward_zero": math.trunc,
            "downward": math.floor,
            "upward": math.ceil,
            "to_nearest_even": round,
        }.get(mode)
        if rnd is None or src not in host:
            return None
        d = to_double(a, src)
        if d != d or d in (math.inf, -math.inf):
            return None
        t = rnd(d)
        lo, hi = (
            (-(2 ** (w - 1)), 2 ** (w - 1) - 1)
            if name == "sea.fp.to_si"
            else (0, 2**w - 1)
        )
        if not lo <= t <= hi:
            return None
        return t & ((1 << w) - 1)
    return None


def host_f64(case):
    """The host's value of a case with an f64 operand or result (the
    host's double, IEEE binary64; FloatingPoint.md, "As implemented
    (numerics)"), or None outside this oracle. Arithmetic, fma (the C
    library's fma) and compares under to_nearest_even (compares under
    every predicate); conversions as host_conv does, f64 being exact in
    Python: f64 to f32 / f16 and back, integers to f64 (Python's int to
    float rounds once, to nearest even), f64 to integers in the range. bf16
    is not a host format. A NaN result is the canonical NaN (compared by
    NaN-ness only, as host_f32)."""
    name, w, operands, template = case[:4]
    if "f64" not in template or "bf16" in template:
        return None
    mode = template.split(" ", 1)[0]

    def dbl(v):
        return struct.unpack("<d", struct.pack("<Q", v))[0]

    def bits64(d):
        if d != d:
            return fp_canonical_nan(11, 53)
        return struct.unpack("<Q", struct.pack("<d", d))[0]

    if name == "sea.fp.cmp" or (
        mode == "to_nearest_even" and (name in FP_ARITH or name == "sea.fp.fma")
    ):
        if template.endswith(": f64"):
            x = [dbl(v) for v, _ in operands]
            if name == "sea.fp.add":
                return bits64(x[0] + x[1])
            if name == "sea.fp.sub":
                return bits64(x[0] - x[1])
            if name == "sea.fp.mul":
                return bits64(x[0] * x[1])
            if name == "sea.fp.div":
                if x[1] == 0:
                    if x[0] != x[0] or x[0] == 0:
                        return bits64(math.nan)
                    neg = (math.copysign(1, x[0]) < 0) != (math.copysign(1, x[1]) < 0)
                    return bits64(-math.inf if neg else math.inf)
                return bits64(x[0] / x[1])
            if name == "sea.fp.fma":
                return bits64(LIBM.fma(*x))
            if name == "sea.fp.cmp":
                a, b = x
                pred = template.split(",", 1)[0]
                lt, eq, gt = a < b, a == b, a > b
                un = a != a or b != b
                return int(
                    {
                        "false": False,
                        "oeq": eq,
                        "ogt": gt,
                        "oge": gt or eq,
                        "olt": lt,
                        "ole": lt or eq,
                        "one": lt or gt,
                        "ord": not un,
                        "ueq": un or eq,
                        "ugt": un or gt,
                        "uge": un or gt or eq,
                        "ult": un or lt,
                        "ule": un or lt or eq,
                        "une": not eq,
                        "uno": un,
                        "true": True,
                    }[pred]
                )
        return None
    if name == "sea.fp.convert" and mode == "to_nearest_even":
        a, src = operands[0]
        dst = template.rsplit(" ", 1)[1]
        if src == "f64":
            d = dbl(a)
            if d != d:
                return fp_canonical_nan(*FP_E_P[dst])
            if dst == "f32":
                return struct.unpack("<I", bytes(ctypes.c_float(d)))[0]
            try:
                return struct.unpack("<H", struct.pack("<e", d))[0]
            except OverflowError:
                return None
        if src == "f32":
            d = struct.unpack("<f", struct.pack("<I", a))[0]
        else:
            d = struct.unpack("<e", struct.pack("<H", a))[0]
        return bits64(d)
    if name in ("sea.fp.from_si", "sea.fp.from_ui") and mode == "to_nearest_even":
        a, src = operands[0]
        v = a
        if name == "sea.fp.from_si" and v >> (src - 1):
            v -= 1 << src
        return bits64(float(v))
    if name in FP_TO_INT:
        rnd = {
            "toward_zero": math.trunc,
            "downward": math.floor,
            "upward": math.ceil,
            "to_nearest_even": round,
        }.get(mode)
        a, _ = operands[0]
        d = dbl(a)
        if rnd is None or d != d or d in (math.inf, -math.inf):
            return None
        t = rnd(d)
        lo, hi = (
            (-(2 ** (w - 1)), 2 ** (w - 1) - 1)
            if name == "sea.fp.to_si"
            else (0, 2**w - 1)
        )
        if not lo <= t <= hi:
            return None
        return t & ((1 << w) - 1)
    return None


def load_libm():
    path = ctypes.util.find_library("m")
    if not path:
        sys.exit("host f32 oracle: no C math library (fmaf) found")
    m = ctypes.CDLL(path)
    m.fmaf.restype = ctypes.c_float
    m.fmaf.argtypes = [ctypes.c_float] * 3
    m.fma.restype = ctypes.c_double
    m.fma.argtypes = [ctypes.c_double] * 3
    return m


LIBM = None
FP_E_P = {ft: (e, p) for ft, e, p in FP_FORMATS + (FP_F64,)}


# ops without a folder by design (address arithmetic keeps provenance)
NO_FOLD = {"sea.ptr.index", "sea.addr.from_bits", "sea.shadow.key"}


def emit_case(f, i, case):
    """Writes case i (operand constants, then the op on one line); returns
    the number of lines written. A sea.ptr.index case makes its base an
    address and reads its result as an integer, on the op's line, so the
    last value traced there is the result's bits."""
    name, w, operands, template = case[:4]
    names, lines = [], 0
    for j, (v, ow) in enumerate(operands):
        names.append(f"%v{i}_{j}")
        f.write(f"  {names[-1]} = {operand_const(v, ow)}\n")
        lines += 1
    if name.startswith("sea.fp."):
        f.write(f"  {fp_op_line(i, name, template, names)}\n")
        return lines + 1
    if name == "sea.bitcast":
        f.write(f"  {bitcast_pair(i, template, names)}\n")
        return lines + 1
    if name == "sea.addr.from_bits":
        f.write(
            f"  %r{i}_a = {name} {template.format(*names)} "
            f"%r{i} = sea.addr.to_bits %r{i}_a : !sea.addr<{w}> to i{w}\n"
        )
        return lines + 1
    if name == "sea.shadow.key":
        f.write(f"  %v{i}_a = sea.addr.from_int {names[0]} : i{w} to !sea.addr<{w}>\n")
        names[0] = f"%v{i}_a"
        f.write(f"  %r{i} = {name} {template.format(*names)}\n")
        return lines + 2
    if name == "sea.ptr.index":
        f.write(f"  %v{i}_a = sea.addr.from_int {names[0]} : i{w} to !sea.addr<{w}>\n")
        lines += 1
        names[0] = f"%v{i}_a"
        f.write(
            f"  %r{i}_a = {name} {template.format(*names)} "
            f"%r{i} = sea.addr.to_int %r{i}_a : !sea.addr<{w}> to i{w}\n"
        )
    else:
        f.write(f"  %r{i} = {name} {template.format(*names)}\n")
    return lines + 1


def bitcast_pair(i, template, names):
    """The line of a sea.bitcast case: iN -> float -> iN, the result %r<i>."""
    ft = template.rsplit(" ", 1)[1]
    w = re.search(r": i(\d+) to", template).group(1)
    return (
        f"%r{i}_f = sea.bitcast {template.format(*names)} "
        f"%r{i} = sea.bitcast %r{i}_f : {ft} to i{w}"
    )


def result_width(case):
    """Width of a case's result: i1 for predicates, the written result type
    for casts, concat and extract, else the operand width."""
    name, w, _, template = case[:4]
    if name == "sea.shadow.key":
        return 2 * w + 1
    if name in ("sea.fp.cmp", "sea.fp.class"):
        return 1
    if name.startswith("sea.fp."):
        return w
    if name in ("sea.icmp", "sea.nego") or re.fullmatch(r"sea\.\w+o", name):
        return 1
    m = re.search(r"(?:to|->) i(\d+)$", template)
    return int(m.group(1)) if m else w


def run_folded(args, tmp, cases):
    """The value of each case after sea-opt --sccp, or None if it did not
    fold. Each result is observed by `r ^ obs`, with `obs` a nondet (which
    does not fold), so sccp must replace r by a constant operand of the
    observer; that operand is read from the printed program."""
    path = os.path.join(tmp, "f.mlir")
    keep = [i for i, c in enumerate(cases) if c[0] not in NO_FOLD]
    cases = [cases[i] for i in keep]
    obs_lines = []
    with open(path, "w") as f:
        f.write(FP_ENV)
        f.write("sea.program @fold {\n")
        line = 3
        obs = {}
        for c in cases:
            w = result_width(c)
            if w not in obs:
                obs[w] = f"%obs{w}"
                f.write(f'  %obs{w} = sea.nondet "obs" [{len(obs)}] : i{w}\n')
                line += 1
        for i, (name, _, operands, template, _, _) in enumerate(cases):
            names = []
            for j, (v, w) in enumerate(operands):
                names.append(f"%v{i}_{j}")
                f.write(f"  {names[-1]} = {operand_const(v, w)}\n")
                line += 1
            if name.startswith("sea.fp."):
                f.write(f"  {fp_op_line(i, name, template, names)}\n")
            elif name == "sea.bitcast":
                f.write(f"  {bitcast_pair(i, template, names)}\n")
            else:
                f.write(f"  %r{i} = {name} {template.format(*names)}\n")
            w = result_width(cases[i])
            f.write(f"  %o{i} = sea.xor %r{i}, {obs[w]} : i{w}\n")
            line += 2
            obs_lines.append(line - 1)
        f.write("  sea.halt\n}\n}\n")
    opt = subprocess.run(
        [
            args.sea_opt,
            path,
            "--sccp",
            "--mlir-print-debuginfo",
            "--mlir-print-local-scope",
        ],
        capture_output=True,
        text=True,
    )
    if opt.returncode != 0:
        sys.exit(f"sea-opt --sccp failed:\n{opt.stderr}")
    consts, observed = {}, {}
    for t in opt.stdout.splitlines():
        m = re.match(
            r"\s*(%\w+) = sea\.const (true|false|-?\d+)"
            r"(?: : i(\d+))? loc",
            t,
        )
        if m:
            v = {"true": 1, "false": 0}.get(m.group(2))
            if v is None:
                v = int(m.group(2)) & ((1 << int(m.group(3))) - 1)
            consts[m.group(1)] = v
            continue
        m = re.match(
            r"\s*%\w+ = sea\.xor (%\w+), %\w+ : i\d+ "
            r'loc\("[^"]*":(\d+):\d+\)',
            t,
        )
        if m:
            observed[int(m.group(2))] = m.group(1)
    return {keep[k]: consts.get(observed.get(l)) for k, l in enumerate(obs_lines)}


# Folds beyond constant operands (--fold): flagged ops (nsw / nuw) with
# constant operands fold exactly when z3 says the promise holds of them
# (the value is the wrapped one), and identities with a free operand x fold
# to the value z3 proves for every x (a constant, or x itself).
WRAP_FLAGS = (["nsw"], ["nuw"], ["nsw", "nuw"])

# The other rules the folders handle (both operand orders, single flags,
# unflagged forms), and constant addresses: a segment at base K, segment + 1
# (addr.add), ptr.index of the segment at index 1 (no promise), and one whose
# nusw promise breaks (index 2^(w-2), stride 4: the product wraps, P1): that
# compare must stay (z3 proves the product wraps).
MORE_IDENTITIES = [
    ("or 0 x", "sea.or {c0}, {x} : i{w}", "(bvor Z x)", "x"),
    ("xor 0 x", "sea.xor {c0}, {x} : i{w}", "(bvxor Z x)", "x"),
    ("xor k (x^k)", "sea.xor {ck}, {xk} : i{w}", "(bvxor K (bvxor x K))", "x"),
    ("xor (k^x) k", "sea.xor {kx}, {ck} : i{w}", "(bvxor (bvxor K x) K)", "x"),
    ("mul 0 x", "sea.mul {c0}, {x} : i{w}", "(bvmul Z x)", None),
    ("mul x 1", "sea.mul {x}, {c1} : i{w}", "(bvmul x O)", "x"),
    # i1 only (the "i1 " names): the i1 normal forms (FactFolds.md K8)
    ("i1 select x 1 0", "sea.select {x}, {c1}, {c0} : i{w}", "(ite (= x O) O Z)", "x"),
    ("i1 icmp eq x 1", "sea.icmp eq, {x}, {c1} : i{w}", "(ite (= x O) #b1 #b0)", "x"),
    (
        "i1 icmp ne x 0",
        "sea.icmp ne, {x}, {c0} : i{w}",
        "(ite (distinct x Z) #b1 #b0)",
        "x",
    ),
    (
        "i1 icmp ule x 1",
        "sea.icmp ule, {x}, {c1} : i{w}",
        "(ite (bvule x O) #b1 #b0)",
        None,
    ),
    (
        "add x 0 nsw",
        "sea.add {x}, {c0} nsw : i{w}",
        "(bvadd x Z)",
        "x",
        ("add", "x", "Z"),
    ),
    (
        "sub x 0 nuw",
        "sea.sub {x}, {c0} nuw : i{w}",
        "(bvsub x Z)",
        "x",
        ("sub", "x", "Z"),
    ),
    (
        "sub x x nsw",
        "sea.sub {x}, {x} nsw : i{w}",
        "(bvsub x x)",
        None,
        ("sub", "x", "x"),
    ),
    (
        "shl x 0 nsw",
        "sea.shl {x}, {c0} nsw : i{w}",
        "(bvshl x Z)",
        "x",
        ("shl", "x", "Z"),
    ),
    (
        "shl x 0 nuw",
        "sea.shl {x}, {c0} nuw : i{w}",
        "(bvshl x Z)",
        "x",
        ("shl", "x", "Z"),
    ),
    (
        "addr.cmp eq seg k",
        "sea.addr.cmp eq, {seg}, {pk} : !sea.addr<{w}>",
        "(ite (= K K) #b1 #b0)",
        None,
    ),
    (
        "addr.cmp ult seg+1 k",
        "sea.addr.cmp ult, {sa}, {pk} : !sea.addr<{w}>",
        "(ite (bvult (bvadd K O) K) #b1 #b0)",
        None,
    ),
    (
        "addr.cmp eq index seg+1",
        "sea.addr.cmp eq, {pi}, {sa} : !sea.addr<{w}>",
        "(ite (= (bvadd K O) (bvadd K O)) #b1 #b0)",
        None,
    ),
    (
        "addr.cmp ne index-broken 0",
        "sea.addr.cmp ne, {pbad}, {p0} : !sea.addr<{w}>",
        "(ite (distinct (bvadd K (bvmul Q F)) Z) #b1 #b0)",
        None,
        ("mul", "Q", "F", "nsw"),
    ),
]

IDENTITIES = (
    [
        # (name, sea op line, SMT term, result: "x" or None for a constant that
        # z3 computes at x = 0 and proves for every x, and for a flagged op its
        # (op, lhs, rhs): it must fold only if its promise holds for every x,
        # else stay)
        ("and x 0", "sea.and {x}, {c0} : i{w}", "(bvand x Z)", None),
        ("and 0 x", "sea.and {c0}, {x} : i{w}", "(bvand Z x)", None),
        ("and x -1", "sea.and {x}, {cm} : i{w}", "(bvand x M)", "x"),
        ("and -1 x", "sea.and {cm}, {x} : i{w}", "(bvand M x)", "x"),
        ("and x x", "sea.and {x}, {x} : i{w}", "(bvand x x)", "x"),
        ("or x 0", "sea.or {x}, {c0} : i{w}", "(bvor x Z)", "x"),
        ("or x -1", "sea.or {x}, {cm} : i{w}", "(bvor x M)", None),
        ("or -1 x", "sea.or {cm}, {x} : i{w}", "(bvor M x)", None),
        ("or x x", "sea.or {x}, {x} : i{w}", "(bvor x x)", "x"),
        ("xor x x", "sea.xor {x}, {x} : i{w}", "(bvxor x x)", None),
        ("xor x 0", "sea.xor {x}, {c0} : i{w}", "(bvxor x Z)", "x"),
        ("xor xor", "sea.xor {xk}, {ck} : i{w}", "(bvxor (bvxor x K) K)", "x"),
        ("add x 0", "sea.add {x}, {c0} : i{w}", "(bvadd x Z)", "x"),
        (
            "add 0 x nsw nuw",
            "sea.add {c0}, {x} nsw nuw : i{w}",
            "(bvadd Z x)",
            "x",
            ("add", "Z", "x"),
        ),
        (
            "sub x 0 nsw",
            "sea.sub {x}, {c0} nsw : i{w}",
            "(bvsub x Z)",
            "x",
            ("sub", "x", "Z"),
        ),
        (
            "sub x x nuw",
            "sea.sub {x}, {x} nuw : i{w}",
            "(bvsub x x)",
            None,
            ("sub", "x", "x"),
        ),
        (
            "mul x 0 nsw nuw",
            "sea.mul {x}, {c0} nsw nuw : i{w}",
            "(bvmul x Z)",
            None,
            ("mul", "x", "Z"),
        ),
        ("mul 1 x", "sea.mul {c1}, {x} : i{w}", "(bvmul O x)", "x"),
        (
            "shl x 0 nsw nuw",
            "sea.shl {x}, {c0} nsw nuw : i{w}",
            "(bvshl x Z)",
            "x",
            ("shl", "x", "Z"),
        ),
        # 1 is -1 signed at i1: x * 1 wraps for x = 1 there (stays)
        (
            "mul x 1 nsw",
            "sea.mul {x}, {c1} nsw : i{w}",
            "(bvmul x O)",
            "x",
            ("mul", "x", "O"),
        ),
    ]
    + [
        (
            f"icmp {p} x x",
            f"sea.icmp {p}, {{x}}, {{x}} : i{{w}}",
            f"(ite ({q} x x) #b1 #b0)",
            None,
        )
        for p, q in ICMPS.items()
    ]
    + [
        # addresses: p = addr.from_int x; pointer equality and the ordered
        # compares are those of the addresses (docs/design/PtrSort.md D6)
        (
            f"addr.cmp {p} p p",
            f"sea.addr.cmp {p}, {{p}}, {{p}} : !sea.addr<{{w}}>",
            f"(ite ({q} x x) #b1 #b0)",
            None,
        )
        for p, q in ICMPS.items()
    ]
    + [
        # two constant addresses (from_int k, from_int 0)
        (
            f"addr.cmp {p} k 0",
            f"sea.addr.cmp {p}, {{pk}}, {{p0}} : !sea.addr<{{w}}>",
            f"(ite ({q} K Z) #b1 #b0)",
            None,
        )
        for p, q in ICMPS.items()
    ]
    + [
        (
            "icmp ult x 0",
            "sea.icmp ult, {x}, {c0} : i{w}",
            "(ite (bvult x Z) #b1 #b0)",
            None,
        ),
        (
            "icmp uge x 0",
            "sea.icmp uge, {x}, {c0} : i{w}",
            "(ite (bvuge x Z) #b1 #b0)",
            None,
        ),
        (
            "icmp ugt 0 x",
            "sea.icmp ugt, {c0}, {x} : i{w}",
            "(ite (bvugt Z x) #b1 #b0)",
            None,
        ),
        (
            "icmp ule 0 x",
            "sea.icmp ule, {c0}, {x} : i{w}",
            "(ite (bvule Z x) #b1 #b0)",
            None,
        ),
    ]
    + MORE_IDENTITIES
)


def broken_smt(op, flag, a, b, w):
    """The promise `flag` of `op a, b` (SMT terms of width w) is broken:
    LangRef, on unbounded integers (2w+2 bits); shl: a bit shifted out
    differs from the sign (nsw) or is not 0 (nuw)."""
    if op == "shl":
        back = "bvashr" if flag == "nsw" else "bvlshr"
        return f"(distinct ({back} (bvshl {a} {b}) {b}) {a})"
    W, ext = 2 * w + 2, "sign_extend" if flag == "nsw" else "zero_extend"
    r = f"({BINOPS[op]} ((_ {ext} {W - w}) {a}) ((_ {ext} {W - w}) {b}))"
    return f"(distinct ((_ {ext} {W - w}) ((_ extract {w - 1} 0) {r})) {r})"


def z3_run(args, tmp, name, text):
    path = os.path.join(tmp, name)
    with open(path, "w") as f:
        f.write(text)
    return subprocess.run(
        [args.z3, path], cwd=tmp, capture_output=True, text=True, check=True
    ).stdout.split()


def check_more_folds(args, tmp, rng, nrandom):
    """The folds of flagged constants and identities (sea-opt
    --canonicalize); returns (results, mismatches). Each result is observed
    by a strong sea.print (never erased) and read from the printed program
    as its operand: a sea.const or the identity's own nondet x."""
    # flagged constants: (op, w, flags, a, b)
    flagged = []
    for w in WIDTHS:
        vals = edge_values(w)
        pairs = [(a, b) for a in vals for b in vals]
        pairs = rng.sample(pairs, min(len(pairs), 12))
        pairs += [(rng.getrandbits(w), rng.getrandbits(w)) for _ in range(nrandom)]
        for op in ("add", "sub", "mul", "shl"):
            for fl in WRAP_FLAGS:
                for a, b in pairs:
                    flagged.append((op, w, fl, a, b))
        # abs nsw (is_int_min_poison): broken by INT_MIN only
        for a in sorted({a for a, _ in pairs} | {1 << (w - 1)}):
            flagged.append(("abs", w, ["nsw"], a, None))
    q = []
    for op, w, fl, a, b in flagged:
        if op == "abs":
            val = abs_ref(a, w)
            broken = f"(= {bv(a, w)} {bv(1 << (w - 1), w)})"
            q.append(f"(simplify {val})\n(simplify (or false {broken}))\n")
            continue
        val = f"({BINOPS[op]} {bv(a, w)} {bv(b, w)})"
        broken = []
        for flag in fl:
            if op == "shl":
                back = "bvashr" if flag == "nsw" else "bvlshr"
                broken.append(f"(distinct ({back} {val} {bv(b, w)}) {bv(a, w)})")
            else:
                broken.append(ovf_ref(("s" if flag == "nsw" else "u") + op, a, b, w))
        q.append(f"(simplify {val})\n(simplify (or false {' '.join(broken)}))\n")
    out = z3_run(args, tmp, "flag.smt2", "".join(q))
    ref = [
        (parse_z3(out[2 * i]), parse_z3(out[2 * i + 1])) for i in range(len(flagged))
    ]
    # identities: (name, w, line, k, result); expected: ("x", None),
    # ("c", value) or ("keep", None): a flagged op whose promise can break
    idents = []
    q = []
    for w in WIDTHS:
        Z, M, O = bv(0, w), bv((1 << w) - 1, w), bv(1, w)
        k = rng.getrandbits(w)
        K = bv(k, w)

        Q, F = bv((1 << max(w - 2, 0)) % (1 << w), w), bv(4 % (1 << w), w)

        def sub(e, Z=Z, M=M, O=O, K=K, Q=Q, F=F):
            e = e.replace("Z", Z).replace("M", M).replace("O", O).replace("K", K)
            return e.replace("Q", Q).replace("F", F)

        for name, line, term, res, *promise in IDENTITIES:
            if "addr" in name and w > 64:
                continue  # addresses are at most 64 bits
            if name.startswith("i1 ") and w != 1:
                continue  # identities of i1 values only
            if ("seg" in name or "index" in name) and w < 4:
                continue  # the segment and the wrapping index need 4 bits
            t = sub(term)
            idents.append((name, w, line, k, res))
            at0 = re.sub(r"\bx\b", Z, t)
            # valid for every x: the negation is unsat
            q.append(
                f"(push)(declare-const x (_ BitVec {w}))"
                f"(assert (not (= {t} {at0 if res is None else 'x'})))(check-sat)(pop)\n"
            )
            q.append(f"(simplify {at0})\n")
            # the op's own flags; a promise of an operand (the nusw
            # ptr.index of a compare) names its flag: the product's nsw (P1)
            flags = [f for f in ("nsw", "nuw") if f in line.split()]
            if promise and len(promise[0]) > 3:
                flags = [promise[0][3]]
            broken = " ".join(
                broken_smt(promise[0][0], f, sub(promise[0][1]), sub(promise[0][2]), w)
                for f in flags
            )
            q.append(
                f"(push)(declare-const x (_ BitVec {w}))"
                f"(assert (or false {broken}))(check-sat)(pop)\n"
            )
    out = z3_run(args, tmp, "ident.smt2", "".join(q))
    if any(out[3 * i] != "unsat" for i in range(len(idents))):
        bad = [idents[i][:2] for i in range(len(idents)) if out[3 * i] != "unsat"]
        sys.exit(f"not an identity: {bad[:5]}")
    iref = [
        ("keep", None)
        if out[3 * i + 2] != "unsat"
        else ("x", None)
        if idents[i][4] == "x"
        else ("c", parse_z3(out[3 * i + 1]))
        for i in range(len(idents))
    ]
    # one program: each result observed by a strong print
    path = os.path.join(tmp, "more.mlir")
    obs_lines = []
    x_sites = []  # the nondet site of each identity's x
    with open(path, "w") as f:
        f.write("sea.program @more {\n")
        line = 2
        site = [1000]

        def nd(wd):
            site[0] += 1
            return f'sea.nondet "x" [{site[0]}] : i{wd}'

        def observe(i, wd):
            # a strong print: a user with an effect, never erased
            nonlocal line
            f.write(f'  sea.print "o" %r{i} : i{wd}\n')
            line += 1
            obs_lines.append(line - 1)

        for i, (op, w, fl, a, b) in enumerate(flagged):
            if op == "abs":
                f.write(f"  %f{i}_a = sea.const {a} : i{w}\n")
                f.write(f"  %r{i} = sea.abs %f{i}_a nsw : i{w}\n")
                line += 2
                observe(i, w)
                continue
            f.write(
                f"  %f{i}_a = sea.const {a} : i{w}\n  %f{i}_b = sea.const {b} : i{w}\n"
            )
            f.write(f"  %r{i} = sea.{op} %f{i}_a, %f{i}_b {' '.join(fl)} : i{w}\n")
            line += 3
            observe(i, w)
        base = len(flagged)
        for j, (name, w, tmpl, k, _res) in enumerate(idents):
            i = base + j
            f.write(f"  %x{i} = {nd(w)}\n")
            x_sites.append(site[0])
            f.write(f"  %c0_{i} = sea.const 0 : i{w}\n  %c1_{i} = sea.const 1 : i{w}\n")
            f.write(
                f"  %cm_{i} = sea.const {(1 << w) - 1} : i{w}\n  %ck_{i} = sea.const {k} : i{w}\n"
            )
            f.write(f"  %xk{i} = sea.xor %x{i}, %ck_{i} : i{w}\n")
            line += 6
            f.write(f"  %kx{i} = sea.xor %ck_{i}, %x{i} : i{w}\n")
            line += 1
            if "seg" in name or "index" in name:
                at = f"!sea.addr<{w}>"
                f.write(
                    f'  %seg{i} = sea.segment "stack.{i}" base {k} : i{w} size 1 : i{w} '
                    f'align 1 kind "stack" : {at}\n'
                    f"  %sa{i} = sea.addr.add %seg{i}, %c1_{i} : {at}, i{w}\n"
                    f"  %pi{i} = sea.ptr.index %seg{i} [%c1_{i}] strides [1] offset 0 "
                    f": {at}, i{w}\n"
                    f"  %q_{i} = sea.const {1 << (w - 2)} : i{w}\n"
                    f"  %pbad{i} = sea.ptr.index %seg{i} [%q_{i}] strides [4] offset 0 "
                    f"nusw : {at}, i{w}\n"
                )
                line += 5
            if "addr" in name:
                for v, c in (("p", f"%x{i}"), ("pk", f"%ck_{i}"), ("p0", f"%c0_{i}")):
                    f.write(
                        f"  %{v}{i} = sea.addr.from_int {c} : i{w} to !sea.addr<{w}>\n"
                    )
                line += 3
            op_line = tmpl.format(
                x=f"%x{i}",
                c0=f"%c0_{i}",
                c1=f"%c1_{i}",
                cm=f"%cm_{i}",
                ck=f"%ck_{i}",
                xk=f"%xk{i}",
                kx=f"%kx{i}",
                seg=f"%seg{i}",
                sa=f"%sa{i}",
                pi=f"%pi{i}",
                pbad=f"%pbad{i}",
                p=f"%p{i}",
                pk=f"%pk{i}",
                p0=f"%p0{i}",
                w=w,
            )
            f.write(f"  %r{i} = {op_line}\n")
            line += 1
            observe(i, 1 if "cmp" in name else w)
        f.write("  sea.halt\n}\n")
    opt = subprocess.run(
        [
            args.sea_opt,
            path,
            "--canonicalize",
            "--mlir-print-debuginfo",
            "--mlir-print-local-scope",
        ],
        capture_output=True,
        text=True,
    )
    if opt.returncode != 0:
        sys.exit(f"sea-opt --canonicalize failed:\n{opt.stderr}")
    consts, nondets, observed = {}, {}, {}
    for t in opt.stdout.splitlines():
        m = re.match(r"\s*(%\w+) = sea\.const (true|false|-?\d+)(?: : i(\d+))? loc", t)
        if m:
            v = {"true": 1, "false": 0}.get(m.group(2))
            if v is None:
                v = int(m.group(2)) & ((1 << int(m.group(3))) - 1)
            consts[m.group(1)] = v
            continue
        m = re.match(r'\s*(%\w+) = sea\.nondet "x" \[(\d+)\]', t)
        if m:
            nondets[m.group(1)] = int(m.group(2))
            continue
        m = re.match(r'\s*sea\.print "o" (%\w+) : i\d+ loc\("[^"]*":(\d+):\d+\)', t)
        if m:
            observed[int(m.group(2))] = m.group(1)
    got = [observed.get(l) for l in obs_lines]
    bad = 0
    for i, (op, w, fl, a, b) in enumerate(flagged):
        val, broken = ref[i]
        g = consts.get(got[i])
        want = None if broken else val
        if g != want:
            bad += 1
            if bad <= 20:
                print(
                    f"MISMATCH folded-flagged {op} {' '.join(fl)} i{w} {a} {b}: "
                    f"z3={want} folded={g}"
                )
    for j, (name, w, _, _, _) in enumerate(idents):
        i = base + j
        kind, v = iref[j]
        g = got[i]
        if kind == "c":
            ok = consts.get(g) == v
        elif kind == "keep":
            ok = g is not None and g not in consts and g not in nondets
        else:
            ok = g in nondets and nondets[g] == x_sites[j]
        if not ok:
            bad += 1
            if bad <= 20:
                print(f"MISMATCH folded-identity {name} i{w}: z3={kind}:{v} folded={g}")
    return len(flagged) + len(idents), bad


# Loads of a constant memory (--fold): `sea.load (sea.mem.const v)[a]` of n
# cells folds to the z3 value of the n array reads, little-endian
# (concatenation of select((as const ...) v) at a, a + 1, ...; the address
# wraps), for a constant v of any cell and load width; and stays where the
# folder must not fold (a nondet v, one cell or several: a pointer's bits
# would pass through; an address result, an abstract memory, a word layout,
# `align 4`, an address from a nusw sea.ptr.index, an in-place store of the
# sea.mem.const before the load).
# (cell width, cells, address width, layout, shadow)
LOAD_SHAPES = [
    (8, 1, 64, "", False),
    (8, 1, 64, "", True),
    (8, 2, 64, "", False),
    (8, 4, 64, "", True),
    (8, 8, 64, "", False),
    (8, 16, 64, "", False),
    (8, 3, 8, "", False),
    (16, 1, 64, ", keyed", False),
    (64, 1, 64, ", keyed", False),
    (32, 1, 64, ", keyed", True),
]


def check_load_folds(args, tmp, rng, nrandom):
    """The fold of a load of a sea.mem.const (sea-opt --canonicalize);
    returns (results, mismatches)."""
    cases = []  # (kind, cw, n, aw, layout, shadow, v, a); kind: c / keep
    for cw, n, aw, layout, shadow in LOAD_SHAPES:
        addrs = [0, (1 << aw) - 1, (1 << aw) - n + 1 if n > 1 else 1]
        addrs += [rng.getrandbits(aw) for _ in range(2)]
        vals = edge_values(cw) + [rng.getrandbits(cw) for _ in range(nrandom)]
        for a in addrs:
            for v in rng.sample(vals, min(len(vals), 4)):
                cases.append(("c", cw, n, aw, layout, shadow, v, a))
            cases.append(("keep", cw, n, aw, layout, shadow, None, a))
    # must stay: an address result, an abstract memory, a word layout, an
    # `align` promise, a flagged GEP address, an in-place consumer first
    am8 = "!sea.mem<!sea.addr<64>, i8>"
    keep_lines = [
        (8, am8, "!sea.addr<64>", "addr", ""),
        (8, "!sea.mem<!sea.ptr<64>, i8>", "i8", "ptr", ""),
        (32, "!sea.mem<!sea.addr<64>, i32, aligned>", "i32", "addr", ""),
        (32, "!sea.mem<!sea.addr<64>, i32, unaligned>", "i32", "addr", ""),
        (8, am8, "i8", "addr", "align"),
        (8, am8, "i8", "addr", "gep"),
        (8, am8, "i8", "addr", "inplace"),
    ]
    q = []
    for kind, cw, n, aw, _, _, v, a in cases:
        arr = f"(Array (_ BitVec {aw}) (_ BitVec {cw}))"
        val = "x" if v is None else bv(v, cw)
        reads = [
            f"(select ((as const {arr}) {val}) {bv((a + k) % (1 << aw), aw)})"
            for k in reversed(range(n))
        ]
        t = reads[0] if n == 1 else f"(concat {' '.join(reads)})"
        if kind == "c":
            q.append(f"(simplify {t})\n")
        else:
            q.append(
                f"(push)(declare-const x (_ BitVec {cw}))"
                f"(assert (not (= {t} {'x' if n == 1 else t})))(check-sat)(pop)\n"
            )
    out = z3_run(args, tmp, "load.smt2", "".join(q))
    path = os.path.join(tmp, "load.mlir")
    obs_lines = []
    with open(path, "w") as f:
        f.write("sea.program @loads {\n")
        line = 2
        for i, (_kind, cw, n, aw, layout, shadow, v, a) in enumerate(cases):
            mt = f"!sea.mem<!sea.addr<{aw}>, i{cw}{layout}>"
            f.write(f"  %a{i} = sea.const {a} : i{aw}\n")
            f.write(f"  %p{i} = sea.addr.from_int %a{i} : i{aw} to !sea.addr<{aw}>\n")
            if v is None:
                f.write(f'  %v{i} = sea.nondet "x" [{2000 + i}] : i{cw}\n')
            else:
                f.write(f"  %v{i} = sea.const {v} : i{cw}\n")
            sh = " shadow" if shadow else ""
            f.write(f"  %m{i} = sea.mem.const %v{i}{sh} : {mt}\n")
            f.write(f"  %r{i} = sea.load %m{i}[%p{i}] : {mt} -> i{cw * n}\n")
            f.write(f'  sea.print "o" %r{i} : i{cw * n}\n')
            line += 6
            obs_lines.append(line - 1)
        base = len(cases)
        for j, (cw, mt, rt, idx, how) in enumerate(keep_lines):
            i = base + j
            f.write(f"  %v{i} = sea.const 0 : i{cw}\n")
            if idx == "ptr":
                f.write(f"  %p{i} = sea.ptr.null : !sea.ptr<64>\n")
            else:
                f.write(f"  %a{i} = sea.const 0 : i64\n")
                f.write(f"  %p{i} = sea.addr.from_int %a{i} : i64 to !sea.addr<64>\n")
                line += 1
            f.write(f"  %m{i} = sea.mem.const %v{i} : {mt}\n")
            at, al = f"%p{i}", ""
            if how == "gep":
                f.write(
                    f"  %g{i} = sea.ptr.index %p{i} [%a{i}] strides [1] offset 0 "
                    f"nusw : !sea.addr<64>, i64\n"
                )
                at = f"%g{i}"
                line += 1
            elif how == "align":
                al = " align 4"
            elif how == "inplace":
                f.write(
                    f"  %s{i} = sea.store %m{i}[%p{i}], %v{i} inplace : {mt}, i{cw}\n"
                )
                line += 1
            f.write(f"  %r{i} = sea.load %m{i}[{at}]{al} : {mt} -> {rt}\n")
            f.write(f'  sea.print "o" %r{i} : {rt}\n')
            line += 5
            obs_lines.append(line - 1)
        f.write("  sea.halt\n}\n")
    opt = subprocess.run(
        [
            args.sea_opt,
            path,
            "--canonicalize",
            "--mlir-print-debuginfo",
            "--mlir-print-local-scope",
        ],
        capture_output=True,
        text=True,
    )
    if opt.returncode != 0:
        sys.exit(f"sea-opt --canonicalize (loads) failed:\n{opt.stderr}")
    consts, nondets, loads, observed = {}, {}, set(), {}
    for t in opt.stdout.splitlines():
        m = re.match(r"\s*(%\w+) = sea\.const (true|false|-?\d+)(?: : i(\d+))? loc", t)
        if m:
            v = {"true": 1, "false": 0}.get(m.group(2))
            if v is None:
                v = int(m.group(2)) & ((1 << int(m.group(3))) - 1)
            consts[m.group(1)] = v
            continue
        m = re.match(r'\s*(%\w+) = sea\.nondet "x" \[(\d+)\]', t)
        if m:
            nondets[m.group(1)] = int(m.group(2))
            continue
        m = re.match(r"\s*(%\w+) = sea\.load ", t)
        if m:
            loads.add(m.group(1))
            continue
        m = re.match(r'\s*sea\.print "o" (%\w+) : \S+ loc\("[^"]*":(\d+):\d+\)', t)
        if m:
            observed[int(m.group(2))] = m.group(1)
    got = [observed.get(l) for l in obs_lines]
    bad = 0
    for i, (kind, cw, n, aw, layout, _shadow, v, a) in enumerate(cases):
        g = got[i]
        if kind == "c":
            ok = consts.get(g) == parse_z3(out[i])
        elif out[i] != "unsat":
            sys.exit(f"load of a constant memory: z3 refutes case {i}")
        else:
            ok = g in loads
        if not ok:
            bad += 1
            if bad <= 20:
                print(
                    f"MISMATCH folded-load {kind} i{cw}x{n}{layout} addr<{aw}> "
                    f"v={v} a={a}: folded={g}"
                )
    for j, keep in enumerate(keep_lines):
        if got[len(cases) + j] not in loads:
            bad += 1
            print(f"MISMATCH folded-load must stay: {keep[1]} -> {keep[2]} {keep[4]}")
    return len(cases) + len(keep_lines), bad


def box_set_def(w, a, p, n, k_mul, c_add, base, j):
    """The SMT-LIB term of the read at j of a sea.box.set (the definition,
    docs/design/BoxSet.md) over an initial cell `base` (i8), body
    trunc(t * K + C)."""
    k = f"(bvsub {bv(j, w)} {bv(p, w)})"
    idx = f"(bvlshr {k} {bv(a, w)})"
    idx64 = idx if w == 64 else f"((_ zero_extend {64 - w}) {idx})"
    aligned = "true" if a == 0 else f"(= ((_ extract {a - 1} 0) {k}) {bv(0, a)})"
    f = f"((_ extract 7 0) (bvadd (bvmul {idx64} {bv(k_mul, 64)}) {bv(c_add, 64)}))"
    return f"(ite (and {aligned} (bvult {idx64} {bv(n, 64)})) {f} {bv(base, 8)})"


def check_box_set(args, tmp, rng):
    """sea.box.set reads vs z3's definition; returns (results, mismatches,
    implementations)."""
    sets = []  # (w, a, layout, p, n, K, C, base, [j...])
    for w in range(1, 9):
        for a in range(0, w + 1):
            cap = 1 << (w - a)
            for layout in ["", ", keyed"] if a == 0 else [", keyed"]:
                counts = {
                    0,
                    1,
                    cap - 1,
                    cap,
                    cap + 1,
                    (1 << 64) - 1,
                    rng.randrange(0, (1 << w) + 3),
                }
                for n in sorted(counts):
                    p = rng.getrandbits(w)
                    js = (
                        list(range(1 << w))
                        if w <= 4
                        else sorted(
                            {p, (p + (1 << a)) % (1 << w), (p - 1) % (1 << w)}
                            | {rng.getrandbits(w) for _ in range(5)}
                        )
                    )
                    sets.append(
                        (
                            w,
                            a,
                            layout,
                            p,
                            n,
                            rng.getrandbits(64),
                            rng.getrandbits(64),
                            rng.getrandbits(8),
                            js,
                        )
                    )
    refs = []
    for w, a, _layout, p, n, k_mul, c_add, base, js in sets:
        for j in js:
            refs.append(box_set_def(w, a, p, n, k_mul, c_add, base, j))
    out = z3_run(args, tmp, "boxset.smt2", "".join(f"(simplify {t})\n" for t in refs))
    expected = [parse_z3(t) for t in out]
    path = os.path.join(tmp, "boxset.mlir")
    read_lines = []
    eq_names = []
    with open(path, "w") as f:
        f.write("sea.program @boxset {\n")
        line = 2

        def emit(text):
            nonlocal line
            f.write(f"  {text}\n")
            line += 1

        r = 0
        for i, (w, a, layout, p, n, k_mul, c_add, base, js) in enumerate(sets):
            mt = f"!sea.mem<!sea.addr<{w}>, i8{layout}>"
            emit(f"%b{i} = sea.const {base} : i8")
            emit(f"%m{i} = sea.mem.const %b{i} : {mt}")
            emit(f"%pa{i} = sea.const {p} : i{w}")
            emit(f"%p{i} = sea.addr.from_int %pa{i} : i{w} to !sea.addr<{w}>")
            emit(f"%n{i} = sea.const {n} : i64")
            emit(f"%k{i} = sea.const {k_mul} : i64")
            emit(f"%c{i} = sea.const {c_add} : i64")
            stride = f" stride {1 << a}" if a else ""
            emit(f"%s{i} = sea.box.set %m{i}[%p{i}] (%t{i}) = 0 to %n{i}{stride} {{")
            emit(f"  %x{i} = sea.mul %t{i}, %k{i} : i64")
            emit(f"  %y{i} = sea.add %x{i}, %c{i} : i64")
            emit(f"  %v{i} = sea.trunc %y{i} : i64 to i8")
            emit(f"  sea.yield %v{i} : i8")
            emit(f"}} inplace : {mt}")
            for j in js:
                emit(f"%ja{r} = sea.const {j} : i{w}")
                emit(f"%j{r} = sea.addr.from_int %ja{r} : i{w} to !sea.addr<{w}>")
                emit(f"%r{r} = sea.load %s{i}[%j{r}] : {mt} -> i8")
                read_lines.append(line - 1)
                emit(f"%e{r} = sea.const {expected[r]} : i8")
                emit(f"%q{r} = sea.icmp eq, %r{r}, %e{r} : i8")
                eq_names.append(f"%q{r}")
                r += 1
        acc = eq_names[0]
        for idx, q in enumerate(eq_names[1:]):
            emit(f"%all{idx} = sea.and {acc}, {q} : i1")
            acc = f"%all{idx}"
        emit(f"sea.assert {acc}")
        f.write("  sea.halt\n}\n")

    def traced(what, prog):
        run = subprocess.run(
            [args.sea_run, prog, "--trace", "--max-steps=100000000"],
            capture_output=True,
            text=True,
        )
        if run.returncode != 0 and "status: halted" not in run.stdout:
            sys.exit(f"{what} (box.set) failed:\n{run.stdout[-2000:]}{run.stderr}")
        at = {}
        for t in run.stdout.splitlines():
            m = re.match(r'value: \S+ loc\("[^"]*":(\d+):\d+\) .* = (\d+)$', t)
            if m:
                at[int(m.group(1))] = int(m.group(2))
        return [at.get(l) for l in read_lines]

    got = {"sea-run": traced("sea-run", path)}
    if args.sea_opt:
        xp = os.path.join(tmp, "boxset-x.mlir")
        opt = subprocess.run(
            [
                args.sea_opt,
                path,
                "--sea-expand-box-set",
                "-o",
                xp,
                "--mlir-print-debuginfo",
            ],
            capture_output=True,
            text=True,
        )
        if opt.returncode != 0:
            sys.exit(f"sea-opt --sea-expand-box-set failed:\n{opt.stderr}")
        got["expanded"] = traced("sea-run (expanded box.set)", xp)
    bad = total = 0
    for name, vals in got.items():
        for idx, (g, e) in enumerate(zip(vals, expected)):
            total += 1
            if g != e:
                bad += 1
                if bad <= 20:
                    print(
                        f"MISMATCH box.set {name}: read {idx} ({refs[idx]}): "
                        f"z3={e} {name}={g}"
                    )
    if args.sea_vc:
        vc = subprocess.run(
            [args.sea_vc, path, "--lower", "--mem=lambda"],
            capture_output=True,
            text=True,
        )
        total += 1
        if "result: unsat" not in vc.stdout:
            bad += 1
            print(
                f"MISMATCH box.set sea-vc --mem=lambda: not unsat\n"
                f"{vc.stdout[-2000:]}{vc.stderr[-2000:]}"
            )
        got["lambda"] = None
    return total, bad, list(got)


# The exhaustive gate job (FloatingPoint.md, 9; --exhaustive-fp): every one
# of the 2^16 inputs of the unary f16 and bf16 ops, and of the integer to
# float conversions from i16, against the same references as above (z3's
# simplification, the design's to-int formulas, the host where it is
# exact), in batches of one op, format, width and mode; and the proofs of
# the compare and class encodings over free operands.
EXH_FORMATS = ("f16", "bf16")
EXH_TO_INT_WIDTHS = (8, 16, 32)
EXH_FROM_INT_WIDTH = 16
# f64 batches: build_f64_cases with every edge pair and 64 random values,
# one seed each (FloatingPoint.md, "As implemented (numerics)")
EXH_F64_SAMPLES = 4
# exp batches: every input of f16 and bf16; for f32 and f64 2^16 inputs, the
# exponent fields where e^x is finite and not 0 or 1, all significands
# alike (EXH_EXP_SAMPLE)
EXH_EXP_FORMATS = ("f16", "bf16", "f32", "f64")
# the math ops of FpMath.md: sqrt and reciprocal every f16 / bf16 input
# under the five modes (z3's fp.sqrt / fp.div of 1.0, and the VC's
# encoding); log and rsqrt every f16 / bf16 input and 2^16 positive f32 /
# f64 inputs of any exponent (the decimal references)
EXH_MATH_FORMATS = ("f16", "bf16", "f32", "f64")


def exhaustive_batches():
    """The batches of --exhaustive-fp, each 2^16 inputs: per f16 / bf16,
    convert to the two other formats and to_si / to_ui at 8, 16, 32 bits
    under the five modes, and class with each single class (the quiet bit
    and every class predicate, ten cases per input); from_si / from_ui of
    every i16 to f32, f16 and bf16 under the five modes."""
    out = []
    for src in EXH_FORMATS:
        for dst, _, _ in FP_FORMATS:
            if dst != src:
                out += [("sea.fp.convert", src, dst, m) for m in FP_MODES]
        for name in FP_TO_INT:
            for w in EXH_TO_INT_WIDTHS:
                out += [(name, src, w, m) for m in FP_MODES]
        out += [("sea.fp.class", src, i, None) for i in range(len(FP_CLASSES))]
    for name in ("sea.fp.from_si", "sea.fp.from_ui"):
        for ft, _, _ in FP_FORMATS:
            out += [(name, ft, EXH_FROM_INT_WIDTH, m) for m in FP_MODES]
    # f64: larger samples of the cases of build_f64_cases (every edge pair)
    out += [("f64", "f64", k, None) for k in range(EXH_F64_SAMPLES)]
    # exp (D24): every f16 and bf16 input; 2^16 inputs of f32 and of f64
    out += [("sea.fp.exp", ft, None, "to_nearest_even") for ft in EXH_EXP_FORMATS]
    # sqrt / reciprocal (FpMath.md): every f16 / bf16 input, five modes
    for name in FP_SQRT_RECIP:
        for ft in EXH_FORMATS:
            out += [(name, ft, None, m) for m in FP_MODES]
    # log / rsqrt: every f16 / bf16 input, 2^16 of f32 / f64
    for name in FP_LOG_RSQRT:
        out += [(name, ft, None, "to_nearest_even") for ft in EXH_MATH_FORMATS]
    return out


def exhaustive_cases(batch, stride):
    """The cases of a batch, in the tuples of build_fp_conv_cases: every
    stride-th 16-bit input."""
    name, ft, arg, mode = batch
    if name == "sea.fp.exp":
        e, p = FP_E_P[ft]
        w = e + p
        if w == 16:
            inputs = range(0, 1 << 16, stride)
        else:
            rng = random.Random(f"exh-exp-{ft}")
            inputs = [exh_exp_sample(rng, e, p) for _ in range(0, 1 << 16, stride)]
        return [
            (
                name,
                w,
                [(a, ft)],
                f"to_nearest_even {{0}} : {ft}",
                bv(fp_exp_bits(a, e, p), w),
                None,
            )
            for a in inputs
        ]
    if name in FP_SQRT_RECIP:
        e, p = FP_E_P[ft]
        word, term = FP_SQRT_RECIP[name]
        rm = FP_MODES[mode]
        return [
            (
                name,
                e + p,
                [(a, ft)],
                f"{mode} {{0}} : {ft}",
                fp_bits_ref(term(rm, fp_term(a, e, p), e, p), e, p),
                (fp_expr_solvers(ft), f"fpun {word} {ft} {rm} {a}"),
            )
            for a in range(0, 1 << 16, stride)
        ]
    if name in FP_LOG_RSQRT:
        e, p = FP_E_P[ft]
        w = e + p
        if w == 16:
            inputs = range(0, 1 << 16, stride)
        else:
            rng = random.Random(f"exh-{name}-{ft}")
            inputs = [rng.getrandbits(w - 1) for _ in range(0, 1 << 16, stride)]
        ref = FP_LOG_RSQRT[name]
        return [
            (
                name,
                w,
                [(a, ft)],
                f"to_nearest_even {{0}} : {ft}",
                bv(ref(a, e, p), w),
                None,
            )
            for a in inputs
        ]
    if name == "f64":
        cases = build_f64_cases(random.Random(f"exh-f64-{arg}"), 64, full=True)
        return cases[::stride]
    cases = []
    for a in range(0, 1 << 16, stride):
        if name == "sea.fp.convert":
            (e, p), (e2, p2) = FP_E_P[ft], FP_E_P[arg]
            rm = FP_MODES[mode]
            r = f"((_ to_fp {e2} {p2}) {rm} {fp_term(a, e, p)})"
            cases.append(
                (
                    name,
                    e2 + p2,
                    [(a, ft)],
                    f"{mode} {{0}} : {ft} to {arg}",
                    fp_bits_ref(r, e2, p2),
                    (fp_expr_solvers(ft, arg), f"fpconv {rm} {ft} {arg} {a}"),
                )
            )
        elif name in FP_TO_INT:
            e, p = FP_E_P[ft]
            rm = FP_MODES[mode]
            cases.append(
                (
                    name,
                    arg,
                    [(a, ft)],
                    f"{mode} {{0}} : {ft} to i{arg}",
                    fp_to_int_ref(name, a, rm, e, p, arg),
                    (
                        fp_expr_solvers(ft),
                        f"fptoint {'s' if name == 'sea.fp.to_si' else 'u'} {rm} "
                        f"{ft} {arg} {a}",
                    ),
                )
            )
        elif name == "sea.fp.class":
            e, p = FP_E_P[ft]
            mask = 1 << arg
            cases.append(
                (
                    name,
                    e + p,
                    [(a, ft)],
                    f"{{0}} [{fp_mask_text(mask)}] : {ft}",
                    fp_class_ref(a, mask, e, p),
                    f"fpclass {mask} {ft} {a}",
                )
            )
        else:  # from_si / from_ui of an i<arg>
            e, p = FP_E_P[ft]
            rm = FP_MODES[mode]
            signed = name == "sea.fp.from_si"
            conv = f"(_ to_fp {e} {p})" if signed else f"(_ to_fp_unsigned {e} {p})"
            cases.append(
                (
                    name,
                    e + p,
                    [(a, arg)],
                    f"{mode} {{0}} : i{arg} to {ft}",
                    fp_bits_ref(f"({conv} {rm} {bv(a, arg)})", e, p),
                    (
                        fp_expr_solvers(ft),
                        f"fpfromint {'s' if signed else 'u'} {rm} {arg} {ft} {a}",
                    ),
                )
            )
    return cases


def exh_exp_sample(rng, e, p):
    """A random input of exp in the format (e, p) whose result is finite
    and neither 0 nor 1 (exponent fields from 2^-(p+2) to the overflow
    threshold), either sign; every tenth one any bit pattern."""
    w = e + p
    if rng.random() < 0.1:
        return rng.getrandbits(w)
    bias = (1 << (e - 1)) - 1
    ex = rng.randint(bias - p - 2, bias + (e - 1).bit_length())
    return (rng.getrandbits(1) << (w - 1)) | (ex << (p - 1)) | rng.getrandbits(p - 1)


def exhaustive_solvers(args):
    """The sea-expr-eval solvers of --exhaustive-fp: z3, Yices (the class
    lines, bit-vector logic), Bitwuzla under --bitwuzla."""
    return (
        ["z3"]
        + ([] if args.no_yices else ["yices"])
        + (["bitwuzla"] if args.bitwuzla else [])
    )


def run_exhaustive_batch(args, batch):
    """Checks one batch: z3's reference against sea-run, sea-expr-eval (each
    solver that takes the batch's lines; Bitwuzla every
    --bitwuzla-fp-stride-th FP line) and the host. Returns (batch, cases,
    {implementation: results}, mismatches as (implementation, smt,
    expected, got), {implementation: seconds})."""
    cases = exhaustive_cases(batch, args.exhaustive_stride)
    counts, bad, secs = {}, [], {}
    t0 = time.monotonic()

    def lap(impl):
        nonlocal t0
        t = time.monotonic()
        secs[impl] = secs.get(impl, 0.0) + t - t0
        t0 = t

    def compare(impl, idx, vals):
        counts[impl] = counts.get(impl, 0) + len(idx)
        for i, g in zip(idx, vals):
            if g != expected[i]:
                bad.append((impl, cases[i][4], expected[i], g))

    with tempfile.TemporaryDirectory() as tmp:
        smt = os.path.join(tmp, "q.smt2")
        with open(smt, "w") as f:
            for case in cases:
                f.write(f"(simplify {case[4]})\n")
        out = subprocess.run(
            [args.z3, smt], cwd=tmp, capture_output=True, text=True, check=True
        ).stdout.split()
        if len(out) != len(cases):
            sys.exit(f"z3 returned {len(out)} results for {len(cases)} cases")
        expected = [parse_z3(t) for t in out]
        lap("z3-reference")

        prog = os.path.join(tmp, "p.mlir")
        result_lines = []
        with open(prog, "w") as f:
            f.write(FP_ENV)
            f.write("sea.program @exhaustive {\n")
            line = 3
            for i, case in enumerate(cases):
                n = emit_case(f, i, case)
                result_lines.append(line + n - 1)
                line += n
            f.write("  sea.halt\n}\n}\n")
        run = subprocess.run(
            [args.sea_run, prog, "--trace", "--max-steps=100000000"],
            capture_output=True,
            text=True,
        )
        if run.returncode != 0:
            sys.exit(f"sea-run failed on {batch}:\n{run.stdout}{run.stderr}")
        at = {}
        for t in run.stdout.splitlines():
            m = re.match(r'value: \S+ loc\("[^"]*":(\d+):\d+\) .* = (\d+)$', t)
            if m:
                at[int(m.group(1))] = int(m.group(2))
        missing = [l for l in result_lines if l not in at]
        if missing:
            sys.exit(f"sea-run on {batch}: no traced value at lines {missing[:5]}")
        compare("sea-run", range(len(cases)), [at[l] for l in result_lines])
        lap("sea-run")

        if args.sea_expr_eval:
            terms = os.path.join(tmp, "terms.txt")
            for solver in exhaustive_solvers(args):
                idx = [
                    i
                    for i, c in enumerate(cases)
                    if c[5] and (isinstance(c[5], str) or solver in c[5][0])
                ]
                if solver == "bitwuzla":
                    idx = [
                        i
                        for k, i in enumerate(idx)
                        if isinstance(cases[i][5], str)
                        or k % args.bitwuzla_fp_stride == 0
                    ]
                vals = []
                for k in range(0, len(idx), EXPR_EVAL_CHUNK):
                    with open(terms, "w") as f:
                        for i in idx[k : k + EXPR_EVAL_CHUNK]:
                            c = cases[i][5]
                            f.write((c if isinstance(c, str) else c[1]) + "\n")
                    ev = subprocess.run(
                        [args.sea_expr_eval, f"--solver={solver}", terms],
                        cwd=tmp,
                        capture_output=True,
                        text=True,
                    )
                    if ev.returncode != 0:
                        sys.exit(
                            f"sea-expr-eval --solver={solver} failed on {batch}:\n"
                            f"{ev.stderr}"
                        )
                    vals += [int(v) for v in ev.stdout.split()]
                if len(vals) != len(idx):
                    sys.exit(
                        f"sea-expr-eval --solver={solver} returned {len(vals)} "
                        f"values for {len(idx)} cases of {batch}"
                    )
                if idx:
                    compare(f"expr-{solver}", idx, vals)
                lap(f"expr-{solver}")

    # exp: the decimal reference against mpmath's, a second high-precision
    # reference (D24)
    if batch[0] == "sea.fp.exp":
        e, p = FP_E_P[batch[1]]
        try:
            import mpmath  # noqa: F401
        except ImportError:
            bad.append(("mpmath", "exp batches need mpmath", "", "not installed"))
            mpmath = None
        if mpmath is not None:
            ref = [fp_exp_bits(c[2][0][0], e, p, exp_mpmath) for c in cases]
            compare("mpmath", range(len(cases)), ref)
        lap("mpmath")
    # the host (f32, f16 conversions; FloatingPoint.md, 9; f64)
    host = [(i, h) for i, c in enumerate(cases) if (h := host_value(c)) is not None]
    if host:
        compare("host", [i for i, _ in host], [h for _, h in host])
    lap("host")
    return batch, len(cases), counts, bad, secs


def host_value(case):
    """The host's value of a case of --exhaustive-fp (host_conv, or
    host_f64 for a case with an f64 operand or result), or None."""
    global LIBM
    h = host_conv(case)
    if h is None and "f64" in case[3]:
        if LIBM is None:
            LIBM = load_libm()
        h = host_f64(case)
    return h


def fp_minmax_proof_ref(name, e, p):
    """fp_minmax_ref over the free bit-vectors a and b (the proof's
    operands)."""
    A, B = f"((_ to_fp {e} {p}) a)", f"((_ to_fp {e} {p}) b)"
    return fp_minmax_term(name, A, B, "a", "b", e, p)


def prove_fp_encodings(args, tmp):
    """The proofs of the encodings over bits (FloatingPoint.md, 7.3, 9): per
    format, one z3 validity query that the VC's compare (every predicate,
    so U, E, L and G) equals its IEEE definition on all pairs of bit
    patterns, and one that the class test (every mask) equals the class
    predicates. The encodings are sea-expr-eval's terms over free operands
    (--smt2: what the VC builds); the definitions are this file's
    FP_CMPS / FP_CLASSES. Returns [(format, what, z3's answer)]."""
    out = []
    for ft, e, p in FP_FORMATS + (FP_F64,):
        a, b = f"((_ to_fp {e} {p}) a)", f"((_ to_fp {e} {p}) b)"
        q = f"((_ extract {p - 2} {p - 2}) a)"
        cmp_lines, cmp_refs = [], []
        for pred, cond in FP_CMPS.items():
            cmp_lines.append(f"fpcmp {FP_CMP_OUTCOMES[pred]} {ft} ?a ?b")
            cmp_refs.append(cond.replace("A", a).replace("B", b))
        cls_lines, cls_refs = [], []
        for mask in range(1, 1 << len(FP_CLASSES)):
            cls_lines.append(f"fpclass {mask} {ft} ?a")
            terms = [
                t.replace("A", a).replace("Q", q)
                for i, (_, t) in enumerate(FP_CLASSES)
                if mask >> i & 1
            ]
            cls_refs.append("(or " + " ".join(terms) + ")")
        # max / min (D23): the result bits equal the definition's
        mm_lines, mm_refs = [], []
        for name, (is_max, number) in FP_MINMAX.items():
            mm_lines.append(
                f"fpminmax {'max' if is_max else 'min'} "
                f"{'num' if number else 'nan'} {ft} ?a ?b"
            )
            mm_refs.append(fp_minmax_proof_ref(name, e, p))
        for what, lines, refs in (
            ("cmp", cmp_lines, cmp_refs),
            ("class", cls_lines, cls_refs),
            ("minmax", mm_lines, mm_refs),
        ):
            terms = os.path.join(tmp, f"proof-{ft}-{what}.txt")
            with open(terms, "w") as f:
                f.write("\n".join(lines) + "\n")
            ev = subprocess.run(
                [args.sea_expr_eval, "--solver=z3", "--smt2", terms],
                capture_output=True,
                text=True,
            )
            if ev.returncode != 0:
                sys.exit(f"sea-expr-eval --smt2 failed:\n{ev.stderr}")
            enc = [t for t in ev.stdout.splitlines() if t.strip() != "(check-sat)"]
            if what == "minmax":  # bit-vector valued
                eqs = " ".join(f"(= x{i} {r})" for i, r in enumerate(refs))
            else:
                eqs = " ".join(
                    f"(= x{i} (ite {r} #b1 #b0))" for i, r in enumerate(refs)
                )
            query = os.path.join(tmp, f"proof-{ft}-{what}.smt2")
            # then the encoding alone: sat, so the unsat is not vacuous
            with open(query, "w") as f:
                f.write("\n".join(enc) + "\n")
                f.write(f"(push)\n(assert (not (and {eqs})))\n(check-sat)\n(pop)\n")
                f.write("(check-sat)\n")
            z = subprocess.run([args.z3, query], capture_output=True, text=True)
            ans = z.stdout.split()
            if ans == ["unsat", "sat"]:
                out.append((ft, what, "unsat"))
            else:
                out.append((ft, what, " ".join(ans) or z.stderr.strip()))
    return out


def exhaustive_fp(args):
    """--exhaustive-fp: the proofs, then every batch on args.jobs processes.
    Returns the exit status: 0 when every proof is unsat and nothing
    mismatches."""
    from concurrent.futures import ProcessPoolExecutor

    bad = 0
    start = time.monotonic()
    with tempfile.TemporaryDirectory() as tmp:
        for ft, what, ans in prove_fp_encodings(args, tmp):
            print(f"proof: {ft} {what} {ans}")
            bad += ans != "unsat"
    batches = exhaustive_batches()
    print(f"proofs: {time.monotonic() - start:.1f}s")
    total = results = 0
    per_impl, per_secs, shown = {}, {}, 0
    with ProcessPoolExecutor(max_workers=args.jobs) as pool:
        futs = [pool.submit(run_exhaustive_batch, args, b) for b in batches]
        for fut in futs:
            try:
                batch, n, counts, mism, secs = fut.result()
            except BaseException:
                pool.shutdown(wait=False, cancel_futures=True)
                raise
            total += n
            for impl, s in secs.items():
                per_secs[impl] = per_secs.get(impl, 0.0) + s
            for impl, k in counts.items():
                per_impl[impl] = per_impl.get(impl, 0) + k
                results += k
            for impl, smt, e, g in mism:
                bad += 1
                if shown < 20:
                    shown += 1
                    print(f"MISMATCH {impl} {smt}: z3={e} {impl}={g}")
    impls = ", ".join(f"{k} {v}" for k, v in per_impl.items())
    print(
        f"checked {total} cases in {len(batches)} batches (stride "
        f"{args.exhaustive_stride}), {results} results ({impls}), {bad} failures"
    )
    # the time of each step, summed over the batches (processes' seconds)
    print(
        "time: "
        + " ".join(f"{k}={v:.0f}s" for k, v in per_secs.items())
        + f" wall={time.monotonic() - start:.0f}s"
    )
    return 1 if bad else 0


def fp_sample(cases, n):
    """--fp-sample N: of the sea.fp cases, every Nth of each (op, type) group
    (by index in the group, so every op and every format keeps cases); these
    are kept besides, under every rounding mode unless said otherwise:
    sea.fp.exp (its hard inputs, 0x1F79 and 0x25CF among them); a case with
    a float operand and only special float operands (zeros, infinities,
    NaNs), under to_nearest_even or no mode; add / sub / mul / div with two
    zero operands; fma (x, 1, -x), whose result is an exact zero;
    from_si / from_ui of an i1 or i2 (the sign bit is the whole or half of
    the value: from_si of i1 1 is -1). Integer operands do not count
    otherwise. Other cases and the order are kept; n = 1 keeps all."""
    modes = set(FP_MODES) - {"to_nearest_even"}
    fmts = {ft: (e, p) for ft, e, p in FP_FORMATS}
    fmts["f64"] = FP_F64[1:]
    special = {ft: fp_edge_values(*ep)[:8] for ft, ep in fmts.items()}
    arith = ("sea.fp.add", "sea.fp.sub", "sea.fp.mul", "sea.fp.div")
    seen = {}
    kept = []
    for c in cases:
        if c[0].startswith("sea.fp.") and c[0] != "sea.fp.exp":
            fl = [(v, t) for v, t in c[2] if t in fmts]
            pinned = False
            if fl and c[3].split(" ", 1)[0] not in modes:
                pinned = all(v in special[t] for v, t in fl)
            if fl and c[0] in arith:
                e, p = fmts[fl[0][1]]
                zeros = (0, 1 << (e + p - 1))
                pinned |= all(v in zeros for v, _ in fl)
            if fl and c[0] == "sea.fp.fma":
                e, p = fmts[fl[0][1]]
                a, b, d = (v for v, _ in fl)
                pinned |= b == ((1 << (e - 1)) - 1) << (p - 1) and d == a ^ (
                    1 << (e + p - 1)
                )
            if c[0] in ("sea.fp.from_si", "sea.fp.from_ui"):
                pinned |= c[2][0][1] in (1, 2)
            if not pinned:
                k = (c[0], c[3].rsplit(" : ", 1)[-1])
                i = seen[k] = seen.get(k, -1) + 1
                if i % n:
                    continue
        kept.append(c)
    return kept


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--sea-run", default="sea-run")
    ap.add_argument("--z3", default="z3")
    ap.add_argument("--sea-expr-eval", help="also check Expr -> z3 and Expr -> Yices")
    ap.add_argument(
        "--no-yices",
        action="store_true",
        help="skip Expr -> Yices (sea-expr-eval built without Yices)",
    )
    ap.add_argument(
        "--bitwuzla",
        action="store_true",
        help="also check Expr -> Bitwuzla (needs --sea-expr-eval built with Bitwuzla)",
    )
    ap.add_argument(
        "--bitwuzla-fp-stride",
        type=int,
        default=1,
        help="under --bitwuzla, run every Nth Expr line with FP nodes through "
        "Bitwuzla (default 1: all; the reduced run of check-sea). z3 and the "
        "bit-vector lines are not thinned",
    )
    ap.add_argument(
        "--fp-sample",
        type=int,
        default=1,
        metavar="N",
        help="keep every Nth sea.fp case of each op and type, and always: "
        "sea.fp.exp; cases with only special float operands (zeros, "
        "infinities, NaNs) under to_nearest_even; add / sub / mul / div of "
        "two zeros, fma (x, 1, -x) and from_si / from_ui of i1 and i2 under "
        "every mode. Default 1: all (the "
        "gate; check-sea samples)",
    )
    ap.add_argument(
        "--arena",
        action="store_true",
        help="also check Expr -> the arena backend (the arena rewrite, then z3)",
    )
    ap.add_argument("--sea-opt", help="also check sea-run after sea-expand-intrinsics")
    ap.add_argument("--sea-vc", help="also check sea.box.set under sea-vc --mem=lambda")
    ap.add_argument(
        "--fold",
        action="store_true",
        help="also check the op folders (sea-opt --sccp); needs --sea-opt",
    )
    ap.add_argument("--seed", type=int, default=0)
    ap.add_argument(
        "--random", type=int, default=10, help="random values/pairs per width"
    )
    ap.add_argument(
        "--exhaustive-fp",
        action="store_true",
        help="the exhaustive f16 / bf16 gate job instead of the cases above "
        "(FloatingPoint.md, 9): every 16-bit input of convert, to_si / to_ui "
        "(8, 16, 32 bits), class and from_si / from_ui of i16, under the five "
        "modes, and the z3 proofs of the compare and class encodings; not in "
        "check-sea",
    )
    ap.add_argument(
        "--exhaustive-stride",
        type=int,
        default=1,
        help="under --exhaustive-fp, every Nth input only (default 1: all)",
    )
    ap.add_argument(
        "--jobs",
        type=int,
        default=4,
        help="processes of --exhaustive-fp (each runs one tool at a time)",
    )
    args = ap.parse_args()
    # Tools run from a temporary directory: make relative paths absolute.
    for attr in ("sea_run", "sea_expr_eval", "sea_opt", "sea_vc", "z3"):
        v = getattr(args, attr)
        if v and os.sep in v:
            setattr(args, attr, os.path.abspath(v))
    if args.exhaustive_fp:
        if not args.sea_expr_eval:
            ap.error("--exhaustive-fp needs --sea-expr-eval")
        if args.exhaustive_stride < 1 or args.jobs < 1:
            ap.error("--exhaustive-stride and --jobs must be >= 1")
        sys.exit(exhaustive_fp(args))

    rng = random.Random(args.seed)
    cases = build_cases(rng, args.random, seed=args.seed)
    if args.fp_sample < 1:
        ap.error("--fp-sample must be >= 1")
    if args.fp_sample > 1:
        cases = fp_sample(cases, args.fp_sample)
    more = None
    loads = None
    boxset = None

    with tempfile.TemporaryDirectory() as tmp:
        smt = os.path.join(tmp, "q.smt2")
        with open(smt, "w") as f:
            for case in cases:
                f.write(f"(simplify {case[4]})\n")
        out = subprocess.run(
            [args.z3, smt], cwd=tmp, capture_output=True, text=True, check=True
        ).stdout.split()
        if len(out) != len(cases):
            sys.exit(f"z3 returned {len(out)} results for {len(cases)} cases")
        expected = [parse_z3(t) for t in out]
        # whether each to_si / to_ui case saturates (z3, fp_saturated_ref)
        sat_terms = {
            i: t for i, c in enumerate(cases) if (t := fp_saturated_ref(c)) is not None
        }
        with open(smt, "w") as f:
            for t in sat_terms.values():
                f.write(f"(simplify {t})\n")
        out = subprocess.run(
            [args.z3, smt], cwd=tmp, capture_output=True, text=True, check=True
        ).stdout.split()
        if len(out) != len(sat_terms):
            sys.exit(f"z3 returned {len(out)} results for {len(sat_terms)} cases")
        saturated = {i: parse_z3(t) for i, t in zip(sat_terms, out)}

        prog = os.path.join(tmp, "p.mlir")
        result_lines = []  # the source line of each case's result
        with open(prog, "w") as f:
            f.write(FP_ENV)
            f.write("sea.program @semantics {\n")
            line = 3
            for i, case in enumerate(cases):
                n = emit_case(f, i, case)
                result_lines.append(line + n - 1)
                line += n
            f.write("  sea.halt\n}\n}\n")

        def run_traced(what, path):
            """The value of each case: the last value traced at its result
            line (an expanded op keeps the location of the op it replaces,
            and the op computing the result is created last)."""
            run = subprocess.run(
                [args.sea_run, path, "--trace", "--max-steps=100000000"],
                capture_output=True,
                text=True,
            )
            if run.returncode != 0:
                sys.exit(f"{what} failed:\n{run.stdout}{run.stderr}")
            at = {}
            for t in run.stdout.splitlines():
                m = re.match(r'value: \S+ loc\("[^"]*":(\d+):\d+\) .* = (\d+)$', t)
                if m:
                    at[int(m.group(1))] = int(m.group(2))
            missing = [l for l in result_lines if l not in at]
            if missing:
                sys.exit(f"{what}: no traced value at lines {missing[:5]}")
            return [at[l] for l in result_lines]

        checked = {"sea-run": run_traced("sea-run", prog)}
        if args.sea_opt:
            expanded = os.path.join(tmp, "x.mlir")
            opt = subprocess.run(
                [
                    args.sea_opt,
                    prog,
                    "--sea-expand-intrinsics",
                    "--sea-lower-ptr-index",
                    "-o",
                    expanded,
                    "--mlir-print-debuginfo",
                ],
                capture_output=True,
                text=True,
            )
            if opt.returncode != 0:
                sys.exit(f"sea-opt failed:\n{opt.stderr}")
            checked["expanded"] = run_traced("sea-run (expanded)", expanded)
            if args.fold:
                folded = run_folded(args, tmp, cases)
                # an arithmetic op or a convert with a NaN result must stay
                # (7.2): its case passes iff it did not fold
                for i, v in folded.items():
                    name = cases[i][0]
                    if name in FP_NAN_RESULT and expected[i] == fp_canonical_nan(
                        *FP_E_P[cases[i][3].rsplit(" ", 1)[1]]
                    ):
                        folded[i] = expected[i] if v is None else "folded-nan"
                # a to_si / to_ui without saturating that saturates must stay
                # too (7.2); with saturating it folds to the saturated value
                for i, v in folded.items():
                    if saturated.get(i) and " saturating " not in cases[i][3]:
                        folded[i] = expected[i] if v is None else "folded-saturated"
                checked["folded"] = folded
                more = check_more_folds(args, tmp, rng, args.random)
                loads = check_load_folds(args, tmp, rng, args.random)

        boxset = check_box_set(args, tmp, rng)

        if args.sea_expr_eval:
            terms = os.path.join(tmp, "terms.txt")
            solvers = (
                ["z3"]
                + ([] if args.no_yices else ["yices"])
                + (["bitwuzla"] if args.bitwuzla else [])
                + (["arena"] if args.arena else [])
            )
            for solver in solvers:
                # an Expr line is a term for every solver, or (solvers, term)
                expr_cases = [
                    i
                    for i, c in enumerate(cases)
                    if c[5] and (isinstance(c[5], str) or solver in c[5][0])
                ]
                if solver == "bitwuzla" and args.bitwuzla_fp_stride > 1:
                    # the FP lines (tuples) thinned to every Nth of them
                    fp = 0
                    kept = []
                    for i in expr_cases:
                        if not isinstance(cases[i][5], str):
                            fp += 1
                            if (fp - 1) % args.bitwuzla_fp_stride:
                                continue
                        kept.append(i)
                    expr_cases = kept
                # in chunks: one process solves its lines as one query, and
                # Bitwuzla's fresh bits of each FP result cost about 200 KB
                vals = []
                for k in range(0, len(expr_cases), EXPR_EVAL_CHUNK):
                    with open(terms, "w") as f:
                        for i in expr_cases[k : k + EXPR_EVAL_CHUNK]:
                            c = cases[i][5]
                            f.write((c if isinstance(c, str) else c[1]) + "\n")
                    ev = subprocess.run(
                        [args.sea_expr_eval, f"--solver={solver}", terms],
                        cwd=tmp,
                        capture_output=True,
                        text=True,
                    )
                    if ev.returncode != 0:
                        sys.exit(
                            f"sea-expr-eval --solver={solver} failed:\n{ev.stderr}"
                        )
                    vals += [int(v) for v in ev.stdout.split()]
                if len(vals) != len(expr_cases):
                    sys.exit(
                        f"sea-expr-eval --solver={solver} returned "
                        f"{len(vals)} values for {len(expr_cases)} cases"
                    )
                checked[f"expr-{solver}"] = dict(zip(expr_cases, vals))

    bad = 0
    total = 0
    for name, vals in checked.items():
        if isinstance(vals, list):
            vals = dict(enumerate(vals))
        for i, g in vals.items():
            case, e = cases[i], expected[i]
            total += 1
            if e != g:
                bad += 1
                if bad <= 20:
                    print(f"MISMATCH {name} {case[4]}: z3={e} {name}={g}")
    print(
        f"checked {len(cases)} cases, {total} results from "
        f"{len(checked)} implementations ({', '.join(checked)}), "
        f"{bad} mismatches"
    )
    if more:
        print(
            f"checked {more[0]} more folds (flagged constants, identities), "
            f"{more[1]} mismatches"
        )
        bad += more[1]
    if loads:
        print(
            f"checked {loads[0]} load folds (constant memories), {loads[1]} mismatches"
        )
        bad += loads[1]
    print(
        f"checked {boxset[0]} box.set reads ({', '.join(boxset[2])}), "
        f"{boxset[1]} mismatches"
    )
    bad += boxset[1]
    # the third oracle of the sea.fp ops (FloatingPoint.md, 9): host f32
    # arithmetic, against the z3 reference (which sea-run and the folders
    # matched above)
    global LIBM
    LIBM = load_libm()
    host_n = host_bad = 0
    for i, case in enumerate(cases):
        h = host_f32(case)
        if h is None:
            continue
        host_n += 1
        if h != expected[i]:
            host_bad += 1
            if host_bad <= 20:
                print(f"MISMATCH host-f32 {case[4]}: z3={expected[i]} host={h}")
    print(
        f"checked {host_n} sea.fp cases against host f32 arithmetic, "
        f"{host_bad} mismatches"
    )
    bad += host_bad
    # the conversions against the host (f32, f16)
    conv_n = conv_bad = 0
    for i, case in enumerate(cases):
        h = host_conv(case)
        if h is None:
            continue
        conv_n += 1
        if h != expected[i]:
            conv_bad += 1
            if conv_bad <= 20:
                print(f"MISMATCH host-conv {case[4]}: z3={expected[i]} host={h}")
    print(
        f"checked {conv_n} sea.fp conversions against the host (f32, f16), "
        f"{conv_bad} mismatches"
    )
    bad += conv_bad
    # f64 against the host's double (arithmetic, compares, conversions)
    d_n = d_bad = 0
    for i, case in enumerate(cases):
        h = host_f64(case)
        if h is None:
            continue
        d_n += 1
        if h != expected[i]:
            d_bad += 1
            if d_bad <= 20:
                print(f"MISMATCH host-f64 {case[4]}: z3={expected[i]} host={h}")
    print(
        f"checked {d_n} sea.fp f64 cases against the host's double, {d_bad} mismatches"
    )
    bad += d_bad
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
