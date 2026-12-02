// RUN: sea-opt --sea-lcssa %s | FileCheck %s
// RUN: sea-run %s | grep -E '^(print|status):' > %t.before
// RUN: sea-opt --sea-lcssa %s | sea-run - | grep -E '^(print|status):' > %t.after
// RUN: diff %t.before %t.after

// An exit straight into another loop's head: the value of the first loop
// is an argument of the second head, carried around the second loop, and
// leaves it through the second loop's exit block.
// CHECK: %[[I1:[0-9]+]] = sea.add
// CHECK: sea.cond_br %{{.*}}, ^{{bb[0-9]+}}(%[[I1]] : i32), ^[[H2:bb[0-9]+]](%{{[0-9]+}}, %[[I1]] : i32, i32)
// CHECK: ^[[H2]](%{{[0-9]+}}: i32, %[[A:[0-9]+]]: i32):
// CHECK: sea.br ^[[H2]](%{{[0-9]+}}, %[[A]] : i32, i32)
// CHECK: ^{{bb[0-9]+}}(%[[B:[0-9]+]]: i32, %{{[0-9]+}}: i32):
// CHECK: sea.print "i1" %[[B]]
sea.program @into_head {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %n = sea.const 3 : i32
  sea.br ^h1(%z : i32)
^h1(%i: i32):
  %i1 = sea.add %i, %one : i32
  %c = sea.icmp ult, %i1, %n : i32
  sea.cond_br %c, ^h1(%i1 : i32), ^h2(%z : i32)
^h2(%k: i32):
  %t = sea.add %k, %i1 : i32
  %d = sea.icmp ult, %k, %n : i32
  sea.cond_br %d, ^b2, ^exit
^b2:
  %k1 = sea.add %k, %one : i32
  sea.br ^h2(%k1 : i32)
^exit:
  sea.print "t" %t : i32
  sea.print "i1" %i1 : i32
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
