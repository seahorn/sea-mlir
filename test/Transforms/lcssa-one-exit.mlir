// RUN: sea-opt --sea-lcssa %s | FileCheck %s
// RUN: sea-run %s | grep -E '^(print|status):' > %t.before
// RUN: sea-opt --sea-lcssa %s | sea-run - | grep -E '^(print|status):' > %t.after
// RUN: diff %t.before %t.after

// sea-lcssa (docs/design/Unroll.md, "Before unrolling: loop-closed SSA"):
// a value of the loop used after it reaches the use through an argument of
// the exit block, passed on the exit edge; the run is unchanged.
// CHECK: ^[[H:bb[0-9]+]](%[[I:[0-9]+]]: i32):
// CHECK: sea.cond_br %{{.*}}, ^{{.*}}, ^[[X:bb[0-9]+]](%[[I]] : i32)
// CHECK: ^[[X]](%[[A:[0-9]+]]: i32):
// CHECK-NEXT: sea.print "i" %[[A]]
// CHECK-NEXT: sea.add %[[A]],
sea.program @one_exit {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %n = sea.const 3 : i32
  sea.br ^h(%z : i32)
^h(%i: i32):
  %c = sea.icmp ult, %i, %n : i32
  sea.cond_br %c, ^body, ^exit
^body:
  %j = sea.add %i, %one : i32
  sea.br ^h(%j : i32)
^exit:
  sea.print "i" %i : i32
  %d = sea.add %i, %one : i32
  sea.print "d" %d : i32
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
