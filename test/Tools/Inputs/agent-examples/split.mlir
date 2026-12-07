// sea-vc --agent examples: a pointer that is one of two objects (an ite
// address after the join); a store to the first object may overwrite the
// value the load reads back (unsat: only when %c picked that object).
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @main {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c8 = sea.const 8 : i64
  %a = sea.malloc %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %b = sea.malloc %c8 align 8 [2] : i64 -> !sea.ptr<64>
  %c = sea.nondet "c" [3] : i1
  sea.cond_br %c, ^l, ^r
^l:
  sea.br ^j(%a : !sea.ptr<64>)
^r:
  sea.br ^j(%b : !sea.ptr<64>)
^j(%p: !sea.ptr<64>):
  %v = sea.const 5 : i8
  %w = sea.const 9 : i8
  %m1 = sea.store %m0[%p], %v inplace : !m, i8
  %m2 = sea.store %m1[%a], %w inplace : !m, i8
  %x = sea.load %m2[%p] : !m -> i8
  %eq = sea.icmp eq, %x, %v : i8
  %ok = sea.or %eq, %c : i1
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
