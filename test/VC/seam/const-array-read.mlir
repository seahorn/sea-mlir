// A read of a constant memory (sea.mem.const) is its value in the --seam
// rewriter (row.const-array; a wide read under --seam-wide: the value per
// byte, wide.const-array): no select over a const-array is left in the
// query, and the verdict does not change.
// RUN: sea-vc %s --lower --seam --smt2 | FileCheck %s --check-prefix=Q
// RUN: sea-vc %s --lower --seam --seam-wide --smt2 | FileCheck %s --check-prefix=Q
// RUN: sea-vc %s --lower --seam | FileCheck %s
// RUN: sea-vc %s --lower --seam --seam-wide | FileCheck %s
// RUN: sea-vc %s --lower | FileCheck %s
// Q-NOT: {{const-array|\(as const}}
// Q: (assert
// Q-NOT: {{const-array|\(as const}}
// CHECK: result: unsat
!am = !sea.mem<!sea.addr<8>, i8>
sea.program @P {
  %a = sea.segment "heap.1" base 16 : i8 size 16 : i8 align 1 kind "heap" : !sea.addr<8>
  %z = sea.const 0 : i8
  %k = sea.const 5 : i8
  %m0 = sea.mem.const %z : !am
  %x = sea.nondet "x" [1] : i8
  %y = sea.nondet "y" [2] : i8
  %p = sea.addr.add %a, %x : !sea.addr<8>, i8
  %q = sea.addr.add %a, %y : !sea.addr<8>, i8
  %m1 = sea.store %m0[%p], %k inplace : !am, i8
  %v = sea.load %m1[%q] : !am -> i32
  %e = sea.icmp eq, %x, %y : i8
  %w = sea.const 83886080 : i32
  %ok = sea.icmp ule, %v, %w : i32
  %u = sea.load %m0[%q] : !am -> i32
  %zz = sea.const 0 : i32
  %ok2 = sea.icmp eq, %u, %zz : i32
  %all = sea.and %ok, %ok2 : i1
  sea.assert %all
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
