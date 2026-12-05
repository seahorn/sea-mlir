// RUN: sea-vc %s --lower | FileCheck %s
// RUN: sea-vc %s --lower --seam | FileCheck %s
// RUN: sea-vc %s --lower --mem=lambda | FileCheck %s
// RUN: sea-opt %s --sea-expand-box-set | FileCheck %s --check-prefix=STORES

// A sea.box.set of a constant count in every encoding: expanded into one
// store per cell (sea-expand-box-set) for arrays and SeaM, the definition
// under --mem=lambda.

// CHECK: result: unsat
// STORES-NOT: sea.box.set
// STORES-COUNT-7: sea.store

!m = !sea.mem<!sea.ptr<64>, i8>

sea.program @constant {
  %n = sea.const 7 : i64
  %i = sea.nondet "i" [1] : i64
  %m0 = sea.mem.nondet "m" [2] : !m
  %c64 = sea.const 64 : i64
  %a = sea.alloca %c64 align 8 [3] : i64 -> !sea.ptr<64>
  %lim = sea.const 64 : i64
  %c1 = sea.icmp ule, %n, %lim : i64
  sea.assume %c1
  %c5 = sea.const 5 : i64
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n {
    %v0 = sea.add %t, %c5 : i64
    %v = sea.trunc %v0 : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  %c2 = sea.icmp ult, %i, %n : i64
  sea.assume %c2
  %q = sea.ptr.add %a, %i : !sea.ptr<64>, i64
  %x = sea.load %m1[%q] : !m -> i8
  %e0 = sea.add %i, %c5 : i64
  %e = sea.trunc %e0 : i64 to i8
  %ok = sea.icmp eq, %x, %e : i8
  sea.assert %ok
  sea.halt
}
// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
