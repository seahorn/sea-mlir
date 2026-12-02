// RUN: sea-opt --sea-lcssa --sea-unroll=bound=3 %s > %t.1
// RUN: sea-opt --sea-lcssa --sea-unroll=bound=3 %s > %t.2
// RUN: diff %t.1 %t.2
// RUN: sea-opt %s --mlir-print-op-generic | sea-opt --sea-lcssa --sea-unroll=bound=3 > %t.3
// RUN: diff %t.1 %t.3

// sea-unroll is deterministic, op for op: two runs, and a run on the
// program read back from its generic form, print the same program.
sea.program @det {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %n = sea.nondet "n" [0] : i32
  sea.br ^oh(%z : i32)
^oh(%i: i32):
  %c = sea.icmp ult, %i, %n : i32
  sea.cond_br %c, ^ob, ^done
^ob:
  %x = sea.nondet "x" [1] : i32
  sea.br ^ih(%z : i32)
^ih(%j: i32):
  %d = sea.icmp ult, %j, %x : i32
  sea.cond_br %d, ^ib, ^ol
^ib:
  %j1 = sea.add %j, %one : i32
  %e = sea.icmp eq, %j1, %i : i32
  sea.cond_br %e, ^oh(%j1 : i32), ^ih(%j1 : i32)
^ol:
  %i1 = sea.add %i, %one : i32
  sea.br ^oh(%i1 : i32)
^done:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
