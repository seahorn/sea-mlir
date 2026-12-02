// RUN: sea-opt %s | sea-opt | FileCheck %s --check-prefix=RT
// RUN: sea-opt %s --sea-lower-seaimp --sea-scalarize-structs | FileCheck %s

// The context of a site survives the lowerings that rebuild site ops:
// seaimp region ops -> sea ops (sea-lower-seaimp), a struct nondet -> the
// nondet of its bits (sea-scalarize-structs).
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @main {
  %mem = seaimp.var "mem" [0] : !seaimp.var<!m>
  %c4 = sea.const 4 : i64
  // RT: seaimp.alloca {{.*}} [1] ctx [0] label "o"
  // CHECK-DAG: sea.alloca {{.*}} [1] ctx [0] label "o"
  %p = seaimp.alloca %mem, %c4 align 4 [1] ctx [0] label "o" : !seaimp.var<!m>, i64 -> !sea.ptr<64>
  // RT: seaimp.alloca {{.*}} [1] ctx [1] :
  // CHECK-DAG: sea.alloca {{.*}} [1] ctx [1] :
  %q = seaimp.alloca %mem, %c4 align 4 [1] ctx [1] : !seaimp.var<!m>, i64 -> !sea.ptr<64>
  // RT: seaimp.malloc {{.*}} [2] ctx [3, 1] :
  // CHECK-DAG: sea.malloc {{.*}} [2] ctx [3, 1] :
  %r = seaimp.malloc %mem, %c4 align 4 [2] ctx [3, 1] : !seaimp.var<!m>, i64 -> !sea.ptr<64>
  // RT: seaimp.memhavoc {{.*}} [4] ctx [2] tracked :
  // CHECK-DAG: sea.memhavoc {{.*}} [4] ctx [2] inplace tracked :
  seaimp.memhavoc %mem[%p], %c4 [4] ctx [2] tracked : !seaimp.var<!m>
  // CHECK-DAG: sea.nondet "u" [5] ctx [7] : i48
  %s = sea.struct.nondet "u" [5] ctx [7] : !sea.struct<i16, i32>
  %x = seaimp.load %mem[%p] align 4 : !seaimp.var<!m> -> i32
  %f = sea.struct.extract %s[1] : !sea.struct<i16, i32> -> i32
  %e = sea.icmp eq, %x, %f : i32
  sea.assert %e
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
