// RUN: sea-opt %s --sccp --canonicalize | FileCheck %s
// RUN: sea-opt %s --sea-range-fold | FileCheck %s --check-prefix=RANGE
// Folds over float values (docs/design/FloatingPoint.md, 7.1 items 1, 9):
// a bitcast of a constant folds through evalPureOp to a float / integer
// sea.const of the same bits (a NaN payload kept); a select folds a
// constant condition and equal arms; a float select of two constants is
// no i1 select and stays; integer ranges skip float values.

// CHECK-LABEL: sea.program @bitcast
sea.program @bitcast {
  %obs = sea.nondet "o" [0] : i32
  %obsf = sea.nondet "of" [1] : i1
  // CHECK-DAG: sea.const 0x7FC1 : bf16
  %a = sea.const 32705 : i16
  %f = sea.bitcast %a : i16 to bf16
  sea.print "f" %f : bf16
  // CHECK-DAG: %[[P:.*]] = sea.const 2143289345 : i32
  // CHECK-DAG: sea.xor %[[P]], %{{.*}} : i32
  %n = sea.const 0x7FC00001 : f32
  %i = sea.bitcast %n : f32 to i32
  %o = sea.xor %i, %obs : i32
  sea.print "o" %o : i32
  sea.halt
}

// CHECK-LABEL: sea.program @select
sea.program @select {
  // CHECK-DAG: %[[X:.*]] = sea.nondet "x" [0] : f32
  // CHECK-DAG: %[[C:.*]] = sea.nondet "c" [1] : i1
  %x = sea.nondet "x" [0] : f32
  %c = sea.nondet "c" [1] : i1
  %t = sea.const true
  %a = sea.const 1.5 : f32
  %b = sea.const -2.0 : f32
  // a constant condition, equal arms
  // CHECK: sea.print "k" %[[X]] : f32
  %k = sea.select %t, %x, %a : f32
  sea.print "k" %k : f32
  // CHECK: sea.print "e" %[[X]] : f32
  %e = sea.select %c, %x, %x : f32
  sea.print "e" %e : f32
  // CHECK: %[[S:.*]] = sea.select %[[C]], %{{.*}}, %{{.*}} : f32
  // CHECK: sea.print "s" %[[S]] : f32
  %s = sea.select %c, %a, %b : f32
  sea.print "s" %s : f32
  sea.halt
}

// RANGE-LABEL: sea.program @ranges
// RANGE: sea.select %{{.*}}, %{{.*}}, %{{.*}} : f32
// RANGE: sea.icmp ult
sea.program @ranges {
  %x = sea.nondet "x" [0] : f32
  %y = sea.nondet "y" [1] : f32
  %c = sea.nondet "c" [2] : i1
  %s = sea.select %c, %x, %y : f32
  %i = sea.bitcast %s : f32 to i32
  %k = sea.const 5 : i32
  %lt = sea.icmp ult, %i, %k : i32
  sea.print "s" %s : f32
  sea.assert %lt
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
