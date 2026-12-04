// RUN: sea-vc %s --lower --seam 2>&1 | FileCheck %s
// A data memory whose start term equals a shadow memory's (sea.mem.const of
// one sort and value) is read without premises (vc.seam-shadow-shared-start),
// but its accesses stay program accesses: their A-INB conditions are stated
// and counted. Only the data load and store are counted here (the shadow
// memory is of the per-object form: no A-SHADOW-ROOM).
// CHECK: [vc.seam-shadow-shared-start]
// CHECK-NOT: assume.a-shadow-room
// CHECK: seam.premises: assumed accesses=2
// CHECK: result: unsat
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @shared {
  %c8 = sea.const 8 : i64
  %z = sea.const 0 : i8
  %v = sea.const 5 : i8
  %p = sea.alloca %c8 align 1 [0] : i64 -> !sea.ptr<64>
  %S0 = sea.mem.const %z shadow : !m
  %D0 = sea.mem.const %z : !m
  %i = sea.nondet "i" [1] : i64
  %r = sea.icmp ult, %i, %c8 : i64
  sea.assume %r
  %q = sea.ptr.add %p, %i : !sea.ptr<64>, i64
  %b = sea.ptr.base %p : !sea.ptr<64>
  %S1 = sea.store %S0[%b], %v inplace : !m, i8
  %D1 = sea.store %D0[%q], %v inplace : !m, i8
  %j = sea.nondet "j" [2] : i64
  %rj = sea.icmp ult, %j, %c8 : i64
  sea.assume %rj
  %qj = sea.ptr.add %p, %j : !sea.ptr<64>, i64
  %s = sea.load %S1[%b] : !m -> i8
  %d = sea.load %D1[%qj] : !m -> i8
  %ok1 = sea.icmp eq, %s, %v : i8
  %ok2 = sea.icmp ule, %d, %v : i8
  %ok = sea.and %ok1, %ok2 : i1
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
