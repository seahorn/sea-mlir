// RUN: sea-opt %s --split-input-file --sea-lower-fat-pointers="ptr-meta-root=free" | FileCheck %s --check-prefix=FREE
// RUN: sea-opt %s --split-input-file --sea-lower-fat-pointers 2>/dev/null | FileCheck %s --check-prefix=ZERO
// RUN: sea-opt %s --split-input-file --sea-lower-fat-pointers="ptr-meta-root=zero" 2>/dev/null | FileCheck %s --check-prefix=ZERO
// RUN: not sea-opt %s --split-input-file --sea-lower-fat-pointers="ptr-meta-root=bad" 2>&1 | FileCheck %s --check-prefix=BAD

// ptr-meta-root: the offset / size companions of a root memory. zero
// (default): sea.mem.const 0, so a pointer loaded from a cell no pointer
// was stored to has offset 0 and size 0 (the metadata of a pointer made
// from an integer); free: sea.mem.nondet. Both root kinds, nondet and
// const, get them. With zero, sea.ptr_meta also has root_zero.

// FREE-LABEL: sea.program @roots
// FREE-NOT: root_zero
// FREE: sea.mem.nondet "fat.offset"
// FREE: sea.mem.nondet "fat.size"
// FREE: sea.mem.nondet "fat.offset"
// FREE: sea.mem.nondet "fat.size"
// ZERO-LABEL: sea.program @roots
// ZERO-SAME: int_writes = 2 : i64
// ZERO-SAME: root_zero = 1 : i64
// ZERO-NOT: fat.offset
// ZERO-NOT: fat.size
// ZERO: %[[Z:.*]] = sea.const 0 : i64
// ZERO-NEXT: sea.mem.const %[[Z]] : !sea.mem<!sea.ptr<64>, i64, keyed>
// ZERO: %[[Z2:.*]] = sea.const 0 : i64
// ZERO-NEXT: sea.mem.const %[[Z2]] : !sea.mem<!sea.ptr<64>, i64, keyed>
// ZERO-NOT: fat.offset
// ZERO-NOT: fat.size
// ZERO: sea.halt
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @roots {
  %z = sea.const 0 : i8
  %m0 = sea.mem.nondet "m" [7] : !m
  %n0 = sea.mem.const %z : !m
  %c8 = sea.const 8 : i64
  %c = sea.malloc %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %i = sea.const 7 : i32
  %m1 = sea.store %m0[%c], %i inplace align 8 : !m, i32
  %m2 = sea.memset %m1[%c], %z, %c8 inplace : !m
  %p = sea.load %m2[%c] align 8 : !m -> !sea.ptr<64>
  %q = sea.load %n0[%c] align 8 : !m -> !sea.ptr<64>
  %ok = sea.ptr.dereferenceable %p, %c8 : !sea.ptr<64>, i64
  sea.assume %ok
  %ok2 = sea.ptr.dereferenceable %q, %c8 : !sea.ptr<64>, i64
  sea.assume %ok2
  sea.halt
}

// BAD: ptr-meta-root must be free or zero, not 'bad'
// BAD-SAME: [fat.ptr-meta-root]

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
