// RUN: sea-opt %s --sccp | FileCheck %s
// RUN: sea-opt %s --sccp | FileCheck %s --check-prefix=GONE

// Literal results of the folds that rest on APInt::smul_ov (evalPureOp's
// sea.smulo, brokenWrapPromise's mul nsw) at the edges of the one-word
// case: i1, i8 and i64. The oracles compare evalPureOp with itself or
// with z3 through the same function, so these pin the values: a change of
// smul_ov upstream shows here. Each sea.smulo folds to its overflow bit;
// a mul nsw of constants folds only when the product fits (2^31 * 2^31 =
// 2^62), and stays when it wraps (INT_MIN * -1, 64 * 2 at i8).

// GONE-NOT: sea.smulo

// CHECK-LABEL: sea.program @i8_min_times_minus_one
// CHECK-DAG: [[V:%.*]] = sea.const true
// CHECK: sea.assert [[V]]
sea.program @i8_min_times_minus_one {
  %a = sea.const -128 : i8
  %b = sea.const -1 : i8
  %o = sea.smulo %a, %b : i8
  sea.assert %o
  sea.halt
}

// CHECK-LABEL: sea.program @i8_64_times_2
// CHECK-DAG: [[V:%.*]] = sea.const true
// CHECK: sea.assert [[V]]
sea.program @i8_64_times_2 {
  %a = sea.const 64 : i8
  %b = sea.const 2 : i8
  %o = sea.smulo %a, %b : i8
  sea.assert %o
  sea.halt
}

// CHECK-LABEL: sea.program @i8_3_times_5
// CHECK-DAG: [[V:%.*]] = sea.const false
// CHECK: sea.assert [[V]]
sea.program @i8_3_times_5 {
  %a = sea.const 3 : i8
  %b = sea.const 5 : i8
  %o = sea.smulo %a, %b : i8
  sea.assert %o
  sea.halt
}

// CHECK-LABEL: sea.program @i64_min_times_minus_one
// CHECK-DAG: [[V:%.*]] = sea.const true
// CHECK: sea.assert [[V]]
sea.program @i64_min_times_minus_one {
  %a = sea.const -9223372036854775808 : i64
  %b = sea.const -1 : i64
  %o = sea.smulo %a, %b : i64
  sea.assert %o
  sea.halt
}

// 2^32 * 2^31 = 2^63: one past INT_MAX
// CHECK-LABEL: sea.program @i64_2p32_times_2p31
// CHECK-DAG: [[V:%.*]] = sea.const true
// CHECK: sea.assert [[V]]
sea.program @i64_2p32_times_2p31 {
  %a = sea.const 4294967296 : i64
  %b = sea.const 2147483648 : i64
  %o = sea.smulo %a, %b : i64
  sea.assert %o
  sea.halt
}

// CHECK-LABEL: sea.program @i64_2p31_times_2p31
// CHECK-DAG: [[V:%.*]] = sea.const false
// CHECK: sea.assert [[V]]
sea.program @i64_2p31_times_2p31 {
  %a = sea.const 2147483648 : i64
  %o = sea.smulo %a, %a : i64
  sea.assert %o
  sea.halt
}

// i1 -1 * -1 = 1, not an i1 (signed range [-1, 0])
// CHECK-LABEL: sea.program @i1_minus_one_squared
// CHECK-DAG: [[V:%.*]] = sea.const true
// CHECK: sea.assert [[V]]
sea.program @i1_minus_one_squared {
  %a = sea.const true
  %o = sea.smulo %a, %a : i1
  sea.assert %o
  sea.halt
}

// CHECK-LABEL: sea.program @mul_nsw
// CHECK-DAG: [[MIN:%.*]] = sea.const -9223372036854775808 : i64
// CHECK-DAG: [[M1:%.*]] = sea.const -1 : i64
// CHECK-DAG: [[P62:%.*]] = sea.const 4611686018427387904 : i64
// CHECK-DAG: [[K64:%.*]] = sea.const 64 : i8
// CHECK-DAG: [[K2:%.*]] = sea.const 2 : i8
// CHECK-DAG: [[W:%.*]] = sea.mul [[MIN]], [[M1]] nsw : i64
// CHECK-DAG: [[W8:%.*]] = sea.mul [[K64]], [[K2]] nsw : i8
// CHECK-DAG: sea.icmp ult, %{{.*}}, [[P62]] : i64
// CHECK-DAG: sea.icmp ult, %{{.*}}, [[W]] : i64
// CHECK-DAG: sea.icmp ult, %{{.*}}, [[W8]] : i8
sea.program @mul_nsw {
  %x = sea.nondet "x" [1] : i64
  %y = sea.nondet "y" [2] : i8
  %p31 = sea.const 2147483648 : i64
  %fits = sea.mul %p31, %p31 nsw : i64
  %min = sea.const -9223372036854775808 : i64
  %m1 = sea.const -1 : i64
  %wraps = sea.mul %min, %m1 nsw : i64
  %k64 = sea.const 64 : i8
  %k2 = sea.const 2 : i8
  %wraps8 = sea.mul %k64, %k2 nsw : i8
  %c0 = sea.icmp ult, %x, %fits : i64
  %c1 = sea.icmp ult, %x, %wraps : i64
  %c2 = sea.icmp ult, %y, %wraps8 : i8
  %c3 = sea.and %c0, %c1 : i1
  %c = sea.and %c3, %c2 : i1
  sea.assert %c
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
