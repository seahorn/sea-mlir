// RUN: sea-opt --sea-lcssa --sea-unroll=bound=3 %s | %python %S/Inputs/unroll-edges.py | FileCheck %s

// continue of the outer loop from the inner one (^ib -> ^oh, and the
// inner head's exit ^ih -> ^oh): the edge leaves the inner loop and is a
// feedback edge of the outer one, so the copy in context [i, j] goes to
// the outer head in context [i + 1] (Unroll.md, edge rule: drop the exits,
// then increment). Position ids: 1 outer head, 3 inner head, 4 inner body.
// CHECK-DAG: edge: 4@[0, 1] -> 1@[1]
// CHECK-DAG: edge: 3@[0, 2] -> 1@[1]
// CHECK-DAG: edge: 4@[1, 0] -> 1@[2]
// CHECK-DAG: edge: 4@[2, 0] -> cut:1@[3]
sea.program @continue_outer {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %n = sea.const 2 : i32
  sea.br ^oh(%z : i32)
^oh(%i: i32):
  %c = sea.icmp ult, %i, %n : i32
  sea.cond_br %c, ^ob, ^done
^ob:
  %i1 = sea.add %i, %one : i32
  sea.br ^ih(%z : i32)
^ih(%j: i32):
  %d = sea.icmp ult, %j, %i : i32
  sea.cond_br %d, ^ib, ^oh(%i1 : i32)
^ib:
  %j1 = sea.add %j, %one : i32
  %odd = sea.icmp eq, %j1, %one : i32
  sea.cond_br %odd, ^oh(%i1 : i32), ^ih(%j1 : i32)
^done:
  sea.print "i" %i : i32
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
