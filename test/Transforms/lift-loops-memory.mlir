// RUN: sea-opt --split-input-file --sea-lift-loops %s 2>&1 | FileCheck %s
// sea-lift-loops lifts loops whose bodies keep the in-place rule
// (Memory.md): plain consumers may share a version, and a block argument
// is the version an edge of the path binds to it.
// CHECK-NOT: lift.memory-linearity

// A plain update, then the old version forwarded on the feedback path.
// CHECK-LABEL: sea.program @plain_then_forwarded
// CHECK: sea.loop
!m = !sea.mem<!sea.addr<64>, i8>
sea.program @plain_then_forwarded {
  %m0 = sea.mem.nondet "m" [1] : !m
  %c = sea.nondet "c" [2] : i1
  %a = sea.const 0 : i64
  %p = sea.addr.from_int %a : i64 to !sea.addr<64>
  %v = sea.const 1 : i8
  sea.br ^h(%m0 : !m)
^h(%m: !m):
  %m1 = sea.store %m[%p], %v : !m, i8
  sea.cond_br %c, ^r(%m : !m), ^x
^r(%x: !m):
  sea.br ^h(%x : !m)
^x:
  sea.halt
}

// -----

// On one path the join gets %t, on the other a plain update of %t; the
// join's argument is updated in place.
// CHECK-LABEL: sea.program @join
// CHECK: sea.loop
!m = !sea.mem<!sea.addr<64>, i8>
sea.program @join {
  %m0 = sea.mem.nondet "m" [1] : !m
  %c = sea.nondet "c" [2] : i1
  %a = sea.const 0 : i64
  %p = sea.addr.from_int %a : i64 to !sea.addr<64>
  %v = sea.const 1 : i8
  sea.br ^h(%m0 : !m)
^h(%t: !m):
  sea.cond_br %c, ^j(%t : !m), ^w
^w:
  %k = sea.store %t[%p], %v : !m, i8
  sea.br ^j(%k : !m)
^j(%y: !m):
  %y1 = sea.store %y[%p], %v inplace : !m, i8
  %d = sea.nondet "d" [3] : i1
  sea.cond_br %d, ^h(%y1 : !m), ^x
^x:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
