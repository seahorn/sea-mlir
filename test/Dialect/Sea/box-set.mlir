// RUN: sea-opt %s | sea-opt | FileCheck %s
// sea.box.set round-trips (docs/design/BoxSet.md): the default stride is
// not printed, a stride, inplace and tracked are; outer values in the body;
// a non-i1 yield prints its type, an i1 yield does not.

// CHECK-LABEL: sea.program @ramp
// CHECK: sea.box.set %{{.*}}[%{{.*}}] (%[[T:.*]]) = 0 to %{{.*}} stride 4 {
// CHECK: sea.yield %{{.*}} : i16
// CHECK: } inplace : !sea.mem<!sea.addr<64>, i16, keyed>
sea.program @ramp {
  %n = sea.const 8 : i64
  %a = sea.const 100 : i64
  %step = sea.const 3 : i64
  %z = sea.const 0 : i16
  %b = sea.const 64 : i64
  %p = sea.addr.from_int %b : i64 to !sea.addr<64>
  %m0 = sea.mem.const %z : !sea.mem<!sea.addr<64>, i16, keyed>
  %m1 = sea.box.set %m0[%p] (%t) = 0 to %n stride 4 {
    %k = sea.mul %t, %step : i64
    %v0 = sea.add %a, %k : i64
    %v = sea.trunc %v0 : i64 to i16
    sea.yield %v : i16
  } inplace : !sea.mem<!sea.addr<64>, i16, keyed>
  sea.halt
}

// CHECK-LABEL: sea.program @plain
// CHECK: sea.box.set %{{.*}}[%{{.*}}] (%{{.*}}) = 0 to %{{.*}} {
// CHECK-NOT: stride
// CHECK: } inplace tracked : !sea.mem<!sea.ptr<64>, i8>
sea.program @plain {
  %n = sea.nondet "n" [0] : i64
  %c16 = sea.const 16 : i64
  %m0 = sea.mem.nondet "m" [1] : !sea.mem<!sea.ptr<64>, i8>
  %a = sea.alloca %c16 align 8 [2] : i64 -> !sea.ptr<64>
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace tracked : !sea.mem<!sea.ptr<64>, i8>
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
