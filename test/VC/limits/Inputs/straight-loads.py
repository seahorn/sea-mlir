# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
"""usage: straight-loads.py <n>: a straight-line program of n loads at free
offsets of one object, each followed by an assert on the loaded byte."""

import sys

n = int(sys.argv[1])
print("!m = !sea.mem<!sea.ptr<64>, i8>")
print("sea.program @big {")
print('  %m0 = sea.mem.nondet "m" [0] : !m')
print("  %c16 = sea.const 16 : i64")
print("  %a = sea.malloc %c16 align 8 [1] : i64 -> !sea.ptr<64>")
print("  %z = sea.const 0 : i8")
for k in range(n):
    print(f'  %i{k} = sea.nondet "i" [{k + 2}] : i64')
    print(f"  %p{k} = sea.ptr.add %a, %i{k} : !sea.ptr<64>, i64")
    print(f"  %x{k} = sea.load %m0[%p{k}] : !m -> i8")
    print(f"  %e{k} = sea.icmp eq, %x{k}, %z : i8")
    print(f"  sea.assert %e{k}")
print("  sea.halt")
print("}")
