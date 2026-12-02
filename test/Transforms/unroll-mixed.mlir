// RUN: sea-opt --sea-lcssa %s | FileCheck %s
// RUN: sea-opt --sea-lower-seaimp %s | sea-run - | grep -E '^(print|status):' > %t.before
// RUN: sea-opt --sea-lcssa --sea-unroll=bound=6 --sea-lower-seaimp %s | sea-run - | grep -E '^(print|status):' > %t.after
// RUN: diff %t.before %t.after
// RUN: grep -q 'status: halted' %t.after

// Mixed form: a seaimp variable (no LCSSA argument: not an SSA value) and
// a Mem-SSA memory carried by the loop head and used after the loop (an
// LCSSA argument of the exit block). Unrolled at the seaimp level, then
// lowered, the program runs as the lowered loop program.
// CHECK: ^{{bb[0-9]+}}(%[[M:[0-9]+]]: !sea.mem<!sea.addr<64>, i8>):
// CHECK: sea.cond_br %{{.*}}, ^{{bb[0-9]+}}, ^[[X:bb[0-9]+]](%[[M]] : !sea.mem<!sea.addr<64>, i8>)
// CHECK: ^[[X]](%[[A:[0-9]+]]: !sea.mem<!sea.addr<64>, i8>):
// CHECK-NEXT: sea.load %[[A]]
// CHECK-NEXT: sea.print "r"
// CHECK-NEXT: seaimp.get
!m = !sea.mem<!sea.addr<64>, i8>
sea.program @mixed {
  %i = seaimp.var "i" [0] : !seaimp.var<i32>
  %z8 = sea.const 0 : i8
  %m0 = sea.mem.const %z8 : !m
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %n = sea.const 4 : i32
  %a = sea.const 8 : i64
  %p = sea.addr.from_int %a : i64 to !sea.addr<64>
  seaimp.set %i, %z : !seaimp.var<i32>
  sea.br ^h(%m0 : !m)
^h(%m: !m):
  %iv = seaimp.get %i : !seaimp.var<i32>
  %c = sea.icmp ult, %iv, %n : i32
  sea.cond_br %c, ^body, ^exit
^body:
  %v = sea.load %m[%p] : !m -> i8
  %t = sea.trunc %iv : i32 to i8
  %w = sea.add %v, %t : i8
  %m1 = sea.store %m[%p], %w inplace : !m, i8
  %i1 = sea.add %iv, %one : i32
  seaimp.set %i, %i1 : !seaimp.var<i32>
  sea.br ^h(%m1 : !m)
^exit:
  %r = sea.load %m[%p] : !m -> i8
  sea.print "r" %r : i8
  %ri = seaimp.get %i : !seaimp.var<i32>
  sea.print "i" %ri : i32
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
