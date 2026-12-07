// SeaHorn's export of two sasserts: x < 10, then x*x < 100 (which holds
// only under the first). Part 0 is sat, part 1 (the first assumed) unsat.
sea.program @main {
  %x = sea.nondet "x" [0] : i8
  %c10 = sea.const 10 : i8
  %l0 = sea.icmp ult, %x, %c10 : i8
  sea.cond_br %l0, ^b1, ^err loc("e.c":1:3)
^b1:
  %y = sea.mul %x, %x : i8
  %c100 = sea.const 100 : i8
  %l1 = sea.icmp ult, %y, %c100 : i8
  sea.cond_br %l1, ^ok, ^err loc("e.c":2:3)
^ok:
  %w = sea.nondet "w" [3] : i1
  sea.assume %w
  sea.unreachable
^err:
  %f = sea.const 0 : i1
  sea.assert %f
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
