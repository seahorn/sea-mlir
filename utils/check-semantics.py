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

ORACLE (see test/README.md): changing what it accepts needs sign-off.
"""

import argparse
import os
import random
import re
import subprocess
import sys
import tempfile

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


def build_cases(rng, nrandom):
    """Returns (op, width, [(value, width)], operand template, smt, expr_line)
    cases; expr_line is the sea-expr-eval input for the same term."""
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
    return cases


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
        f.write(f"  {names[-1]} = sea.const {v} : i{ow}\n")
        lines += 1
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
        f.write("sea.program @fold {\n")
        line = 2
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
                f.write(f"  {names[-1]} = sea.const {v} : i{w}\n")
                line += 1
            if name == "sea.bitcast":
                f.write(f"  {bitcast_pair(i, template, names)}\n")
            else:
                f.write(f"  %r{i} = {name} {template.format(*names)}\n")
            w = result_width(cases[i])
            f.write(f"  %o{i} = sea.xor %r{i}, {obs[w]} : i{w}\n")
            line += 2
            obs_lines.append(line - 1)
        f.write("  sea.halt\n}\n")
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
    args = ap.parse_args()
    # Tools run from a temporary directory: make relative paths absolute.
    for attr in ("sea_run", "sea_expr_eval", "sea_opt", "sea_vc", "z3"):
        v = getattr(args, attr)
        if v and os.sep in v:
            setattr(args, attr, os.path.abspath(v))

    rng = random.Random(args.seed)
    cases = build_cases(rng, args.random)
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

        prog = os.path.join(tmp, "p.mlir")
        result_lines = []  # the source line of each case's result
        with open(prog, "w") as f:
            f.write("sea.program @semantics {\n")
            line = 2
            for i, case in enumerate(cases):
                n = emit_case(f, i, case)
                result_lines.append(line + n - 1)
                line += n
            f.write("  sea.halt\n}\n")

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
                checked["folded"] = run_folded(args, tmp, cases)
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
                with open(terms, "w") as f:
                    for i in expr_cases:
                        c = cases[i][5]
                        f.write((c if isinstance(c, str) else c[1]) + "\n")
                ev = subprocess.run(
                    [args.sea_expr_eval, f"--solver={solver}", terms],
                    cwd=tmp,
                    capture_output=True,
                    text=True,
                )
                if ev.returncode != 0:
                    sys.exit(f"sea-expr-eval --solver={solver} failed:\n{ev.stderr}")
                vals = [int(v) for v in ev.stdout.split()]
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
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
