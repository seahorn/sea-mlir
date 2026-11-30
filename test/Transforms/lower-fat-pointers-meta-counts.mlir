// RUN: sea-opt %s --split-input-file --sea-lower-fat-pointers | FileCheck %s

// The counters of sea.ptr_meta behind ptr-meta-intact and ptr-int-copy-inb:
// int_writes, the integer writes into a pointer-holding memory (store of
// an integer, memset, memhavoc, fill), int_loads, the integer loads from
// one. By def-use class of the memory: writes and loads of a memory that
// holds no pointer do not count.

// CHECK-LABEL: sea.program @writes
// CHECK-SAME: sea.ptr_meta = {checked = 0 : i64, int_loads = 1 : i64, int_writes = 4 : i64, loads = 1 : i64, unchecked = 1 : i64}
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @writes {
  %z = sea.const 0 : i8
  %m0 = sea.mem.const %z : !m
  %o0 = sea.mem.const %z : !m
  %c8 = sea.const 8 : i64
  %c = sea.malloc %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %s = sea.malloc %c8 align 8 [2] : i64 -> !sea.ptr<64>
  %i = sea.const 7 : i64
  %m1 = sea.store %m0[%s], %i inplace : !m, i64
  %m2 = sea.memset %m1[%s], %z, %c8 inplace : !m
  %m3 = sea.memhavoc %m2[%s], %c8 [3] inplace : !m
  %m4 = sea.mem.fill %m3[%s], dense<[1, 2]> : tensor<2xi8> inplace : !m
  %m5 = sea.store %m4[%c], %c inplace : !m, !sea.ptr<64>
  %x = sea.load %m5[%s] : !m -> i64
  %p = sea.load %m5[%c] : !m -> !sea.ptr<64>
  %ok = sea.ptr.dereferenceable %p, %c8 : !sea.ptr<64>, i64
  sea.assume %ok
  %o1 = sea.store %o0[%s], %x inplace : !m, i64
  %o2 = sea.memset %o1[%s], %z, %c8 inplace : !m
  %y = sea.load %o2[%s] : !m -> i64
  sea.halt
}

// -----

// CHECK-LABEL: sea.program @none
// CHECK-SAME: sea.ptr_meta = {checked = 0 : i64, int_loads = 0 : i64, int_writes = 0 : i64, loads = 1 : i64, unchecked = 1 : i64}
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @none {
  %z = sea.const 0 : i8
  %m0 = sea.mem.const %z : !m
  %c8 = sea.const 8 : i64
  %c = sea.malloc %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %m1 = sea.store %m0[%c], %c inplace : !m, !sea.ptr<64>
  %p = sea.load %m1[%c] : !m -> !sea.ptr<64>
  %ok = sea.ptr.dereferenceable %p, %c8 : !sea.ptr<64>, i64
  sea.assume %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
