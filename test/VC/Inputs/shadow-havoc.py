# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""Havocked per-byte metadata of K objects (docs/design/ShadowMemories.md).

Each object's 8 cells are havocked (one memhavoc per object); then two
reads per object at symbolic offsets, with the claim that equal offsets
read equal values (unsat). shared: one shadow memory for all objects;
split: one per object.

  shadow-havoc.py {shared,split} K
"""

import sys


def main():
    form, k = sys.argv[1], int(sys.argv[2])
    out = ["!m = !sea.mem<!sea.ptr<64>, i8>", "sea.program @havoc {"]
    out += [
        "  %c8 = sea.const 8 : i64",
        "  %z = sea.const 0 : i8",
        "  %t1 = sea.const 1 : i1",
    ]
    for o in range(k):
        out.append(f"  %p{o} = sea.alloca %c8 align 1 [{o}] : i64 -> !sea.ptr<64>")
    mem = {}
    if form == "shared":
        out.append("  %S = sea.mem.const %z shadow : !m")
        prev = "%S"
        for o in range(k):
            out.append(
                f"  %H{o} = sea.memhavoc {prev}[%p{o}], %c8 [{k + o}] inplace : !m"
            )
            prev = f"%H{o}"
        mem = {o: prev for o in range(k)}
    else:
        for o in range(k):
            out.append(f"  %S{o} = sea.mem.const %z shadow : !m")
            out.append(
                f"  %H{o} = sea.memhavoc %S{o}[%p{o}], %c8 [{k + o}] inplace : !m"
            )
            mem[o] = f"%H{o}"
    acc = None
    for o in range(k):
        for r in range(2):
            n = f"{o}_{r}"
            out.append(f'  %i{n} = sea.nondet "i" [{2 * k + 2 * o + r}] : i64')
            out.append(f"  %b{n} = sea.icmp ult, %i{n}, %c8 : i64")
            out.append(f"  sea.assume %b{n}")
            out.append(f"  %q{n} = sea.ptr.add %p{o}, %i{n} : !sea.ptr<64>, i64")
            out.append(f"  %v{n} = sea.load {mem[o]}[%q{n}] : !m -> i8")
        out.append(f"  %e{o} = sea.icmp eq, %i{o}_0, %i{o}_1 : i64")
        out.append(f"  %d{o} = sea.icmp eq, %v{o}_0, %v{o}_1 : i8")
        out.append(f"  %ne{o} = sea.xor %e{o}, %t1 : i1")
        out.append(f"  %cl{o} = sea.or %ne{o}, %d{o} : i1")
        if acc is None:
            acc = f"%cl{o}"
        else:
            out.append(f"  %a{o} = sea.and {acc}, %cl{o} : i1")
            acc = f"%a{o}"
    out += [f"  sea.assert {acc}", "  sea.halt", "}"]
    print("\n".join(out))


if __name__ == "__main__":
    main()
