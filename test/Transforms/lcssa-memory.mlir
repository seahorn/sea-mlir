// RUN: sea-opt --sea-lcssa %s | FileCheck %s
// RUN: sea-run %s | grep -E '^(print|status):' > %t.before
// RUN: sea-opt --sea-lcssa %s | sea-run - | grep -E '^(print|status):' > %t.after
// RUN: diff %t.before %t.after

// A memory version leaves the loop like any value: the exit block gets a
// memory argument; one edge of the branch runs, so the version is still
// used once.
// CHECK: ^{{bb[0-9]+}}(%[[M:[0-9]+]]: !sea.mem<!sea.addr<64>, i8>, %{{[0-9]+}}: i32):
// CHECK: sea.cond_br %{{.*}}, ^{{bb[0-9]+}}, ^[[X:bb[0-9]+]](%[[M]] : !sea.mem<!sea.addr<64>, i8>)
// CHECK: ^[[X]](%[[A:[0-9]+]]: !sea.mem<!sea.addr<64>, i8>):
// CHECK-NEXT: sea.load %[[A]]
!m = !sea.mem<!sea.addr<64>, i8>
sea.program @memory {
  %z8 = sea.const 0 : i8
  %m0 = sea.mem.const %z8 : !m
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %n = sea.const 4 : i32
  %a = sea.const 8 : i64
  %p = sea.addr.from_int %a : i64 to !sea.addr<64>
  sea.br ^h(%m0, %z : !m, i32)
^h(%m: !m, %i: i32):
  %c = sea.icmp ult, %i, %n : i32
  sea.cond_br %c, ^body, ^exit
^body:
  %v = sea.load %m[%p] : !m -> i8
  %i8 = sea.trunc %i : i32 to i8
  %w = sea.add %v, %i8 : i8
  %m1 = sea.store %m[%p], %w inplace : !m, i8
  %i1 = sea.add %i, %one : i32
  sea.br ^h(%m1, %i1 : !m, i32)
^exit:
  %r = sea.load %m[%p] : !m -> i8
  sea.print "r" %r : i8
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
