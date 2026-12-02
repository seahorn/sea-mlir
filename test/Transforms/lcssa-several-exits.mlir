// RUN: sea-opt --sea-lcssa %s | FileCheck %s
// RUN: sea-run %s | grep -E '^(print|status):' > %t.before
// RUN: sea-opt --sea-lcssa %s | sea-run - | grep -E '^(print|status):' > %t.after
// RUN: diff %t.before %t.after

// Two exits to two blocks that merge before the use: each exit block gets
// an argument, and the join one that merges them (SSA reconstruction).
// The value of the body is used in its own exit block only.
// CHECK: ^{{bb[0-9]+}}(%[[I:[0-9]+]]: i32):
// CHECK: sea.cond_br %{{.*}}, ^{{.*}}, ^[[E1:bb[0-9]+]](%[[I]] : i32)
// CHECK: %[[J:[0-9]+]] = sea.add %[[I]]
// CHECK: sea.cond_br %{{.*}}, ^[[E2:bb[0-9]+]](%[[I]], %[[J]] : i32, i32), ^{{bb[0-9]+}}(%[[J]] : i32)
// CHECK: ^[[E1]](%[[A1:[0-9]+]]: i32):
// CHECK-NEXT: sea.br ^[[M:bb[0-9]+]](%[[A1]] : i32)
// CHECK: ^[[E2]](%[[A2:[0-9]+]]: i32, %[[B2:[0-9]+]]: i32):
// CHECK-NEXT: sea.print "j" %[[B2]]
// CHECK-NEXT: sea.br ^[[M]](%[[A2]] : i32)
// CHECK: ^[[M]](%[[P:[0-9]+]]: i32):
// CHECK-NEXT: sea.print "i" %[[P]]
sea.program @several_exits {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %two = sea.const 2 : i32
  %n = sea.const 5 : i32
  sea.br ^h(%z : i32)
^h(%i: i32):
  %c = sea.icmp ult, %i, %n : i32
  sea.cond_br %c, ^body, ^e1
^body:
  %j = sea.add %i, %one : i32
  %brk = sea.icmp eq, %j, %two : i32
  sea.cond_br %brk, ^e2, ^h(%j : i32)
^e1:
  sea.br ^m
^e2:
  sea.print "j" %j : i32
  sea.br ^m
^m:
  sea.print "i" %i : i32
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
