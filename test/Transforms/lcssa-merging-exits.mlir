// RUN: sea-opt --sea-lcssa %s | FileCheck %s
// RUN: sea-run %s | grep -E '^(print|status):' > %t.before
// RUN: sea-opt --sea-lcssa %s | sea-run - | grep -E '^(print|status):' > %t.after
// RUN: diff %t.before %t.after

// Two exit edges into one exit block: one argument, fed on both edges.
// CHECK: ^{{bb[0-9]+}}(%[[I:[0-9]+]]: i32):
// CHECK: sea.cond_br %{{.*}}, ^{{.*}}, ^[[X:bb[0-9]+]](%[[I]] : i32)
// CHECK: sea.cond_br %{{.*}}, ^[[X]](%[[I]] : i32), ^{{bb[0-9]+}}(%{{.*}} : i32)
// CHECK: ^[[X]](%[[A:[0-9]+]]: i32):
// CHECK-NEXT: sea.print "i" %[[A]]
sea.program @merging_exits {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %three = sea.const 3 : i32
  %n = sea.const 5 : i32
  sea.br ^h(%z : i32)
^h(%i: i32):
  %c = sea.icmp ult, %i, %n : i32
  sea.cond_br %c, ^body, ^x
^body:
  %j = sea.add %i, %one : i32
  %brk = sea.icmp eq, %j, %three : i32
  sea.cond_br %brk, ^x, ^h(%j : i32)
^x:
  sea.print "i" %i : i32
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
