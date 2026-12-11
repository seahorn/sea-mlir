// The text of vc.seam-companion-unmirrored for the metadata case: there is
// no nondet shadow memory, so it names a constant shadow
// (`sea.mem.const %c shadow`) and `sea.memhavoc` of the region, and not
// a nondet one.
// RUN: sea-vc %s --program=kind --seam 2>&1 | FileCheck %s
// CHECK: sea.mem.const %c shadow
// CHECK-SAME: sea.memhavoc
// CHECK-SAME: [vc.seam-companion-unmirrored]
!m = !sea.mem<!sea.addr<64>, i8>
!k = !sea.mem<!sea.addr<64>, i64, keyed>
sea.program @kind {
  %A = sea.segment "heap.1" base 4096 : i64 size 8 : i64 align 8 kind "heap" : !sea.addr<64>
  %B = sea.segment "heap.2" base 4104 : i64 size 8 : i64 align 8 kind "heap" : !sea.addr<64>
  %m0 = sea.mem.nondet "m" [1] : !m
  %k0 = sea.mem.nondet "k" [2] : !k
  %i = sea.nondet "i" [3] : i64
  %c8 = sea.const 8 : i64
  %ieq = sea.icmp eq, %i, %c8 : i64
  sea.assume %ieq
  %q = sea.addr.add %A, %i : !sea.addr<64>, i64
  %a = sea.const 1 : i64
  %b = sea.const 2 : i64
  %d0 = sea.load %m0[%B] : !m -> i8
  %d1 = sea.load %m0[%q] : !m -> i8
  %k1 = sea.store %k0[%q], %b inplace : !k, i64
  %k2 = sea.store %k1[%B], %a inplace : !k, i64
  %x = sea.load %k2[%q] : !k -> i64
  %ok = sea.icmp eq, %x, %b : i64
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
