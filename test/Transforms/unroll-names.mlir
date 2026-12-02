// RUN: sea-opt --sea-lcssa --sea-unroll=bound=2 %s | %python %S/Inputs/unroll-edges.py | sort > %t.k2
// RUN: sea-opt --sea-lcssa --sea-unroll=bound=3 %s | %python %S/Inputs/unroll-edges.py --below=2 | sort > %t.k3
// RUN: grep -v 'cut:' %t.k2 > %t.k2-nocut
// RUN: diff %t.k2-nocut %t.k3
// RUN: FileCheck %s < %t.k2
// RUN: sea-opt --sea-lcssa --sea-unroll=bound=3 %s | %python %S/Inputs/unroll-edges.py | sort | FileCheck %s --check-prefix=K3
// RUN: sea-opt --sea-lcssa --sea-unroll=bound=1 %s | %python %S/Inputs/unroll-edges.py | sort | FileCheck %s --check-prefix=K1

// Names are stable across bounds (Unroll.md, "Names"): the sites, blocks
// and edges of the copies with every index below 2 are the same at bound
// 2 and bound 3 (bound 2's cut blocks aside). Sites in a loop get the
// copy's context; sites outside keep none. Position ids: 0 entry, 1 outer
// head, 2 outer body, 3 inner head, 4 inner body, 5 outer latch, 6 exit.
// CHECK-DAG: site: 0@[]
// CHECK-DAG: site: 1@[1]
// CHECK-DAG: site: 2@[1]
// CHECK-DAG: site: 3@[1, 1]
// CHECK-DAG: block: cut:1@[2]
// CHECK-DAG: block: cut:3@[1, 2]

// Block counts per bound: k copies of the outer head, k * k of the inner
// one, k cuts of the inner head and one of the outer.
// K3-COUNT-3: block: 1@
// K3-NOT: block: 1@
// K3-COUNT-9: block: 3@
// K3-NOT: block: 3@
// K1: block: 1@[0]
// K1-NOT: block: 1@[
// K1: block: 3@[0, 0]
// K1-NOT: block: 3@[
sea.program @stable {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %c4 = sea.const 4 : i64
  %n = sea.nondet "n" [0] : i32
  sea.br ^oh(%z : i32)
^oh(%i: i32):
  %c = sea.icmp ult, %i, %n : i32
  sea.cond_br %c, ^ob, ^done
^ob:
  %x = sea.nondet "x" [1] : i32
  %p = sea.alloca %c4 align 4 [2] : i64 -> !sea.ptr<64>
  sea.br ^ih(%z : i32)
^ih(%j: i32):
  %d = sea.icmp ult, %j, %x : i32
  sea.cond_br %d, ^ib, ^ol
^ib:
  %y = sea.nondet "y" [3] : i32
  %j1 = sea.add %j, %one : i32
  sea.br ^ih(%j1 : i32)
^ol:
  %i1 = sea.add %i, %one : i32
  sea.br ^oh(%i1 : i32)
^done:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
