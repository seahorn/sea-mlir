# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""Metadata runs at a symbolic base offset (docs/design/ShadowMemories.md,
section 3.6): the reads and the runs of one object share a symbolic summand.

One object S (and T with --copy) of 128 * 512 bytes, a symbolic row offset
A = b * 512 (b < 128); M memsets of R cells at S + A + j * R, values
j + 1; with --copy one memmove of the M * R cells to T + A (another
memory); then L loads at S + A + i (T + A + i with --copy), i < M * R,
all asserted non-zero (unsat). One memory per object, as an application's
tag planes. With --nested every address is (S + A) + c, a pointer add over
the row's pointer, instead of S + (A + c).

  shadow-sum.py {shadow,plain} [-M 8] [-R 4] [-L 2] [--copy] [--nested]
"""

import argparse


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("form", choices=["shadow", "plain"])
    ap.add_argument("-M", type=int, default=8)
    ap.add_argument("-R", type=int, default=4)
    ap.add_argument("-L", type=int, default=2)
    ap.add_argument("--copy", action="store_true")
    ap.add_argument("--nested", action="store_true")
    a = ap.parse_args()
    L, n = [], [0]

    def v():
        n[0] += 1
        return f"%v{n[0]}"

    def c(k, ty="i64"):
        r = v()
        L.append(f"  {r} = sea.const {k} : {ty}")
        return r

    attr = " shadow" if a.form == "shadow" else ""
    z8 = c(0, "i8")
    size = c(128 * 512)
    span = c(a.M * a.R)
    lenr = c(a.R)

    def obj(site):
        p = v()
        L.append(f"  {p} = sea.alloca {size} align 1 [{site}] : i64 -> !sea.ptr<64>")
        m = v()
        L.append(f"  {m} = sea.mem.const {z8}{attr} : !m")
        return p, m

    def at(p, k):
        # the address p + A + k() (k makes the value k): S + (A + k), or
        # (S + A) + k with --nested
        if a.nested:
            pr = v()
            L.append(f"  {pr} = sea.ptr.add {p}, {row} : !sea.ptr<64>, i64")
            kv = k()
            q = v()
            L.append(f"  {q} = sea.ptr.add {pr}, {kv} : !sea.ptr<64>, i64")
            return q
        off = v()
        L.append(f"  {off} = sea.add {row}, {k()} : i64")
        q = v()
        L.append(f"  {q} = sea.ptr.add {p}, {off} : !sea.ptr<64>, i64")
        return q

    s, ms = obj(0)
    t, mt = obj(1) if a.copy else (None, None)
    b = v()
    L.append(f'  {b} = sea.nondet "row" [2] : i64')
    ok = v()
    L.append(f"  {ok} = sea.icmp ult, {b}, {c(128)} : i64")
    L.append(f"  sea.assume {ok}")
    row = v()
    L.append(f"  {row} = sea.mul {b}, {c(512)} : i64")
    for j in range(a.M):
        q = at(s, lambda j=j: c(j * a.R))
        r = v()
        val = c(j % 250 + 1, "i8")
        L.append(f"  {r} = sea.memset {ms}[{q}], {val}, {lenr} inplace : !m")
        ms = r
    base, mem = s, ms
    if a.copy:
        qs = v()
        L.append(f"  {qs} = sea.ptr.add {s}, {row} : !sea.ptr<64>, i64")
        qt = v()
        L.append(f"  {qt} = sea.ptr.add {t}, {row} : !sea.ptr<64>, i64")
        r = v()
        L.append(f"  {r} = sea.memmove {mt}[{qt}], {ms}[{qs}], {span} inplace : !m")
        base, mem = t, r
    acc = None
    for k in range(a.L):
        i = v()
        L.append(f'  {i} = sea.nondet "cell{k}" [{3 + k}] : i64')
        lt = v()
        L.append(f"  {lt} = sea.icmp ult, {i}, {span} : i64")
        L.append(f"  sea.assume {lt}")
        q = at(base, lambda i=i: i)
        x = v()
        L.append(f"  {x} = sea.load {mem}[{q}] : !m -> i8")
        e = v()
        L.append(f"  {e} = sea.icmp ne, {x}, {z8} : i8")
        if acc is None:
            acc = e
        else:
            o = v()
            L.append(f"  {o} = sea.and {acc}, {e} : i1")
            acc = o
    print("!m = !sea.mem<!sea.ptr<64>, i8>\nsea.program @shadow_sum {")
    print("\n".join(L))
    print(f"  sea.assert {acc}\n  sea.halt\n}}")


if __name__ == "__main__":
    main()
