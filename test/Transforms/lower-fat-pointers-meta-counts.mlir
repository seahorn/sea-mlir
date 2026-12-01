// RUN: sea-opt %s --split-input-file --sea-lower-fat-pointers | FileCheck %s

// The counters of sea.ptr_meta behind ptr-int-copy-inb: int_writes, the
// integer writes into a pointer-holding memory (store of an integer,
// memset, memhavoc, fill), int_loads, the integer loads from one;
// partial_ptr_writes, its pointer stores and memmoves that may cover part
// of a stored pointer (align below 8 for 64-bit pointers, or a memmove
// length not a constant multiple of 8), aligned_ptr_writes, the others. By
// def-use class of the memory: accesses of a memory that holds no pointer
// do not count.

// CHECK-LABEL: sea.program @writes
// CHECK-SAME: sea.ptr_meta = {aligned_ptr_writes = 0 : i64, checked = 0 : i64, int_loads = 1 : i64, int_writes = 4 : i64, loads = 1 : i64, partial_ptr_writes = 1 : i64, root_zero = 1 : i64, unchecked = 1 : i64, unwritten_loads = 0 : i64}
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
// CHECK-SAME: sea.ptr_meta = {aligned_ptr_writes = 0 : i64, checked = 0 : i64, int_loads = 0 : i64, int_writes = 0 : i64, loads = 1 : i64, partial_ptr_writes = 1 : i64, root_zero = 1 : i64, unchecked = 1 : i64, unwritten_loads = 0 : i64}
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

// -----

// Aligned pointer stores (align >= 8) and a memmove with both aligns >= 8
// and a length of 16 count as aligned; align 4, a memmove of 12 units, and
// one with a source align of 4 as partial.
// CHECK-LABEL: sea.program @ptr_writes
// CHECK-SAME: sea.ptr_meta = {aligned_ptr_writes = 3 : i64, checked = 0 : i64, int_loads = 0 : i64, int_writes = 0 : i64, loads = 1 : i64, partial_ptr_writes = 3 : i64, root_zero = 1 : i64, unchecked = 1 : i64, unwritten_loads = 0 : i64}
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @ptr_writes {
  %z = sea.const 0 : i8
  %m0 = sea.mem.const %z : !m
  %c8 = sea.const 8 : i64
  %c12 = sea.const 12 : i64
  %c16 = sea.const 16 : i64
  %c32 = sea.const 32 : i64
  %c = sea.malloc %c32 align 16 [1] : i64 -> !sea.ptr<64>
  %d = sea.malloc %c32 align 16 [2] : i64 -> !sea.ptr<64>
  %m1 = sea.store %m0[%c], %c inplace align 8 : !m, !sea.ptr<64>
  %m2 = sea.store %m1[%c], %d inplace align 16 : !m, !sea.ptr<64>
  %m3 = sea.store %m2[%c], %d inplace align 4 : !m, !sea.ptr<64>
  %m4 = sea.memmove %m3[%d], %m3[%c], %c16 inplace align 8 src_align 8 : !m
  %m5 = sea.memmove %m4[%d], %m4[%c], %c12 inplace align 8 src_align 8 : !m
  %m6 = sea.memmove %m5[%d], %m5[%c], %c16 inplace align 8 src_align 4 : !m
  %p = sea.load %m6[%d] : !m -> !sea.ptr<64>
  %ok = sea.ptr.dereferenceable %p, %c8 : !sea.ptr<64>, i64
  sea.assume %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
