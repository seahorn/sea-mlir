// RUN: sea-opt --sea-lcssa %s | FileCheck %s
// RUN: sea-run %s | grep -E '^(print|status):' > %t.before
// RUN: sea-opt --sea-lcssa %s | sea-run - | grep -E '^(print|status):' > %t.after
// RUN: diff %t.before %t.after

// Nested loops. An inner value used in the outer body reads the inner
// loop's exit argument (^olatch); an inner value and an outer value used
// after a break out of both loops (^out) reach it through arguments of
// ^out, an exit block of both.
// CHECK: ^{{bb[0-9]+}}(%[[I:[0-9]+]]: i32, %{{[0-9]+}}: i32):
// CHECK: ^{{bb[0-9]+}}(%{{[0-9]+}}: i32, %{{[0-9]+}}: i32):
// CHECK: %[[S1:[0-9]+]] = sea.add
// CHECK: sea.cond_br %{{.*}}, ^{{bb[0-9]+}}, ^[[OL:bb[0-9]+]](%[[S1]] : i32)
// CHECK: sea.cond_br %{{.*}}, ^[[OUT:bb[0-9]+]](%[[S1]], %[[I]] : i32, i32), ^{{bb[0-9]+}}(
// CHECK: ^[[OL]](%[[A:[0-9]+]]: i32):
// CHECK-NEXT: sea.print "s1" %[[A]]
// CHECK: ^[[OUT]](%[[B:[0-9]+]]: i32, %[[C:[0-9]+]]: i32):
// CHECK-NEXT: sea.print "out" %[[B]]
// CHECK-NEXT: sea.print "outi" %[[C]]
sea.program @nested {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %n = sea.const 3 : i32
  %stop = sea.const 0 : i32
  sea.br ^oh(%z, %z : i32, i32)
^oh(%i: i32, %acc: i32):
  %c = sea.icmp ult, %i, %n : i32
  sea.cond_br %c, ^ob, ^done
^ob:
  sea.br ^ih(%z, %acc : i32, i32)
^ih(%j: i32, %s: i32):
  %s1 = sea.add %s, %j : i32
  %d = sea.icmp ult, %j, %i : i32
  sea.cond_br %d, ^ib, ^olatch
^ib:
  %j1 = sea.add %j, %one : i32
  %big = sea.icmp ugt, %s1, %stop : i32
  sea.cond_br %big, ^out, ^ih(%j1, %s1 : i32, i32)
^olatch:
  sea.print "s1" %s1 : i32
  %i1 = sea.add %i, %one : i32
  sea.br ^oh(%i1, %s1 : i32, i32)
^done:
  sea.print "acc" %acc : i32
  sea.halt
^out:
  sea.print "out" %s1 : i32
  sea.print "outi" %i : i32
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
