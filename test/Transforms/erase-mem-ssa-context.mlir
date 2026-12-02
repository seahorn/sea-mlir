// RUN: sea-opt %s --sea-erase-mem-ssa | FileCheck %s
// RUN: sea-opt %s --sea-erase-mem-ssa --sea-lower-seaimp | FileCheck %s --check-prefix=LOW

// sea-erase-mem-ssa keeps the context of the sites it rebuilds as region
// ops, and the lowering puts it back.
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @main {
  %m0 = sea.mem.nondet "mem" [0] : !m
  %c4 = sea.const 4 : i64
  // CHECK: seaimp.alloca {{.*}} [1] ctx [0] :
  // LOW: sea.alloca {{.*}} [1] ctx [0] :
  %p = sea.alloca %c4 align 4 [1] ctx [0] : i64 -> !sea.ptr<64>
  // CHECK: seaimp.memhavoc {{.*}} [2] ctx [1, 0] :
  // LOW: sea.memhavoc {{.*}} [2] ctx [1, 0] inplace :
  %m1 = sea.memhavoc %m0[%p], %c4 [2] ctx [1, 0] inplace : !m
  %x = sea.load %m1[%p] : !m -> i8
  %z = sea.const 0 : i8
  %e = sea.icmp eq, %x, %z : i8
  sea.assert %e
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
