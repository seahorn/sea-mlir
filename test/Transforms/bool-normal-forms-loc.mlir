// RUN: sea-opt %s --sea-normalize-bool --split-input-file \
// RUN:   -mlir-print-debuginfo | FileCheck %s
// The location of the inverse comparison that replaces `xor c, true`
// (docs/design/FactFolds.md, K8): the xor's when it has a source position,
// else (a xor made by a pass: unknown location) the comparison's source
// position without its name. Never the
// comparison's name (a weak print of that name would show the negation).

// CHECK-LABEL: sea.program @xor_position
// CHECK: sea.icmp uge, %{{.*}}, %{{.*}} : i8 loc(#[[XOR:.*]])
// CHECK: #[[XOR]] = loc("x.c":2:5)
sea.program @xor_position {
  %t = sea.const true
  %c10 = sea.const 10 : i8
  %x = sea.nondet "x" [0] : i8
  %cmp = sea.icmp ult, %x, %c10 : i8 loc("cmp"("x.c":2:3))
  %n = sea.xor %cmp, %t : i1 loc("x.c":2:5)
  sea.print "n" %n : i1
  sea.halt
}

// -----

// CHECK-LABEL: sea.program @cmp_position
// CHECK: sea.icmp uge, %{{.*}}, %{{.*}} : i8 loc(#[[CMP:.*]])
// CHECK-NOT: "cmp"
// CHECK: #[[CMP]] = loc("x.c":2:3)
sea.program @cmp_position {
  %t = sea.const true
  %c10 = sea.const 10 : i8
  %x = sea.nondet "x" [0] : i8
  %cmp = sea.icmp ult, %x, %c10 : i8 loc("cmp"("x.c":2:3))
  %n = sea.xor %cmp, %t : i1 loc(unknown)
  sea.print "n" %n : i1
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
