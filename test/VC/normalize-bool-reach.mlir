// RUN: sea-vc %s --lower --reach=blocks | FileCheck %s
// --reach=blocks names each block by its first op's position. K8 inverts
// the negation in ^a; the inverse takes the xor's position, so ^a keeps
// its id (x.c:7:1), not the comparison's in the entry block (x.c:2:3).
// CHECK-NOT: reach: x.c:2:3
// CHECK: reach: x.c:1:1 reachable
// CHECK-NEXT: reach: x.c:7:1 reachable
// CHECK-NEXT: reach: x.c:8:3 reachable
// CHECK-NEXT: reach: x.c:9:1 reachable
// CHECK: reach.summary: targets=4 reachable=4
sea.program @r {
  %t = sea.const 1 : i1
  %c10 = sea.const 10 : i8
  %x = sea.nondet "x" [0] : i8 loc("x.c":1:1)
  %y = sea.nondet "y" [1] : i1 loc("x.c":1:2)
  %p = sea.icmp ult, %x, %c10 : i8 loc("x.c":2:3)
  sea.cond_br %y, ^a, ^b loc("x.c":2:9)
^a:
  %n = sea.xor %p, %t : i1 loc("x.c":7:1)
  sea.assume %n loc("x.c":7:2)
  sea.br ^c loc("x.c":7:3)
^b:
  sea.br ^c loc("x.c":8:3)
^c:
  %q = sea.nondet "q" [2] : i1 loc("x.c":9:1)
  sea.assert %q loc("x.c":9:2)
  sea.halt loc("x.c":9:3)
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
