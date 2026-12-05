// Under --seam a sea.box.set of a symbolic count is the mgen term only for
// a data memory of the exact layout with an index of at least 64 bits and
// for a shadow memory with an address index (docs/design/BoxSet.md,
// "SeaM"); the others are refused, each naming why (the lowering runs on
// every program of the module).
// RUN: not sea-vc %s --lower --seam --program=narrow_data 2>&1 | FileCheck %s
// CHECK-DAG: sea.box.set of a data memory with an index of fewer than 64 bits with a count that is not a constant{{.*}}[vc.box-set-symbolic]
// CHECK-DAG: sea.box.set of a keyed memory that is not a shadow memory{{.*}}[vc.box-set-symbolic]
// CHECK-DAG: sea.box.set of a pointer-indexed shadow memory (pair keys: not yet){{.*}}[vc.box-set-symbolic]

sea.program @narrow_data {
  %n = sea.nondet "n" [0] : i64
  %m0 = sea.mem.nondet "m" [1] : !sea.mem<!sea.addr<8>, i8>
  %c3 = sea.const 3 : i8
  %d = sea.addr.from_int %c3 : i8 to !sea.addr<8>
  %m1 = sea.box.set %m0[%d] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !sea.mem<!sea.addr<8>, i8>
  %t1 = sea.const true
  sea.assert %t1
  sea.halt
}

sea.program @keyed_data {
  %n = sea.nondet "n" [0] : i64
  %m0 = sea.mem.nondet "m" [1] : !sea.mem<!sea.addr<64>, i16, keyed>
  %c3 = sea.const 3 : i64
  %d = sea.addr.from_int %c3 : i64 to !sea.addr<64>
  %m1 = sea.box.set %m0[%d] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i16
    sea.yield %v : i16
  } inplace : !sea.mem<!sea.addr<64>, i16, keyed>
  %t1 = sea.const true
  sea.assert %t1
  sea.halt
}

sea.program @pair_shadow {
  %n = sea.nondet "n" [0] : i64
  %z = sea.const 0 : i8
  %s0 = sea.mem.const %z shadow : !sea.mem<!sea.ptr<64>, i8, keyed>
  %c8 = sea.const 8 : i64
  %a = sea.alloca %c8 align 8 [2] : i64 -> !sea.ptr<64>
  %s1 = sea.box.set %s0[%a] (%t) = 0 to %n stride 8 {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !sea.mem<!sea.ptr<64>, i8, keyed>
  %t1 = sea.const true
  sea.assert %t1
  sea.halt
}
// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
