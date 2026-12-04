# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""Per-byte metadata of K objects (docs/design/ShadowMemories.md, section 9).

K objects in one byte memory; each gets M memsets of R cells; then one load
per object at a symbolic offset in it, all asserted non-zero. Forms:

  shared-shadow  one `sea.mem.const 0 shadow` memory for all objects
  shared-plain   one `sea.mem.const 0` memory (SeaM may use A-SEP)
  split-shadow   one shadow memory per object

  shadow-asep.py {shared-shadow,shared-plain,split-shadow} [-K 16] [-M 16] [-R 8]
      [--stores]  (one-byte stores at the run starts instead of memsets)
"""

import argparse


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("form", choices=["shared-shadow", "shared-plain", "split-shadow"])
    ap.add_argument("-K", type=int, default=16)
    ap.add_argument("-M", type=int, default=16)
    ap.add_argument("-R", type=int, default=8)
    ap.add_argument(
        "--stores", action="store_true", help="one-byte stores, not memsets"
    )
    a = ap.parse_args()
    L, n = [], [0]

    def v():
        n[0] += 1
        return f"%v{n[0]}"

    def c(k, ty="i64"):
        r = v()
        L.append(f"  {r} = sea.const {k} : {ty}")
        return r

    z8 = c(0, "i8")
    size = c(a.M * a.R)
    shadow = "" if a.form == "shared-plain" else " shadow"
    mems = {}
    if a.form != "split-shadow":
        m = v()
        L.append(f"  {m} = sea.mem.const {z8}{shadow} : !m")
    objs = []
    for k in range(a.K):
        p = v()
        L.append(f"  {p} = sea.alloca {size} align 1 [{k}] : i64 -> !sea.ptr<64>")
        objs.append(p)
        if a.form == "split-shadow":
            mk = v()
            L.append(f"  {mk} = sea.mem.const {z8} shadow : !m")
            mems[k] = mk
        else:
            mems[k] = m
    lenr = c(a.R)
    for j in range(a.M):
        for k in range(a.K):
            off = c(j * a.R)
            q = v()
            L.append(f"  {q} = sea.ptr.add {objs[k]}, {off} : !sea.ptr<64>, i64")
            val = c((k + j) % 250 + 1, "i8")
            r = v()
            target = mems[k] if a.form == "split-shadow" else mems[0]
            if a.stores:
                L.append(f"  {r} = sea.store {target}[{q}], {val} inplace : !m, i8")
            else:
                L.append(
                    f"  {r} = sea.memset {target}[{q}], {val}, {lenr} inplace : !m"
                )
            if a.form == "split-shadow":
                mems[k] = r
            else:
                for kk in mems:
                    mems[kk] = r
    ok = None
    for k in range(a.K):
        i = v()
        L.append(f'  {i} = sea.nondet "cell{k}" [{a.K + k}] : i64')
        b = v()
        L.append(f"  {b} = sea.icmp ult, {i}, {size} : i64")
        L.append(f"  sea.assume {b}")
        q = v()
        L.append(f"  {q} = sea.ptr.add {objs[k]}, {i} : !sea.ptr<64>, i64")
        x = v()
        L.append(f"  {x} = sea.load {mems[k]}[{q}] : !m -> i8")
        e = v()
        L.append(f"  {e} = sea.icmp ne, {x}, {z8} : i8")
        ok = (
            e
            if ok is None
            else (lambda o: (L.append(f"  {o} = sea.and {ok}, {e} : i1"), o)[1])(v())
        )
    print("!m = !sea.mem<!sea.ptr<64>, i8>\nsea.program @shadow_asep {")
    print("\n".join(L))
    print(f"  sea.assert {ok}\n  sea.halt\n}}")


if __name__ == "__main__":
    main()
