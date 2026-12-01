// RUN: sea-opt %s --sea-check-inb | FileCheck %s --check-prefix=MARK
// RUN: sea-opt %s --sea-check-inb --sea-lower-fat-pointers | FileCheck %s --check-prefix=OFF
// RUN: sea-opt %s --sea-check-inb '--sea-lower-fat-pointers=ptr-meta-addr=check' | FileCheck %s --check-prefix=CHK
// RUN: not sea-opt %s --sea-check-inb '--sea-lower-fat-pointers=ptr-meta-addr=assert' 2>&1 | FileCheck %s --check-prefix=BAD

// sea-check-inb marks its bounds checks (sea.inb_deref): only those get the
// address check; the program's own queries do not.
// MARK: sea.ptr.dereferenceable {{.*}} {sea.inb_deref}
//
// ptr-meta-addr=off: no address companion; the check of the access through
// the loaded pointer reads its metadata unchecked (ptr-meta-intact).
// OFF-NOT: "fat.addr"
// OFF: sea.program @meta attributes {{{.*}}sea.ptr_meta = {aligned_ptr_writes = 0 : i64, checked = 0 : i64, int_loads = 0 : i64, int_writes = 1 : i64, loads = 1 : i64, partial_ptr_writes = 1 : i64, root_zero = 1 : i64, unchecked = 1 : i64, unwritten_loads = 0 : i64}
// OFF-NOT: "fat.addr"
//
// ptr-meta-addr=check: a third companion memory, the address each stored
// pointer's metadata belongs to (the pointer's own: ptr.to_int), read with
// the pointer; the check of an access through the loaded pointer also
// requires that its address is that one.
// CHK: sea.program @meta attributes {{{.*}}sea.ptr_meta = {aligned_ptr_writes = 0 : i64, checked = 1 : i64, int_loads = 0 : i64, int_writes = 1 : i64, loads = 1 : i64, partial_ptr_writes = 1 : i64, root_zero = 1 : i64, unchecked = 0 : i64, unwritten_loads = 0 : i64}
// CHK-DAG: %[[AM:.*]] = sea.mem.nondet "fat.addr" {{.*}} : !sea.mem<!sea.ptr<64>, i64, keyed>
// CHK-DAG: %[[A:.*]] = sea.ptr.to_int %{{.*}} : !sea.ptr<64> to i64
// CHK-DAG: %[[AM1:.*]] = sea.store %[[AM]][%{{.*}}], %[[A]]
// CHK-DAG: %[[R:.*]] = sea.load %[[AM1]][%{{.*}}] : !sea.mem<!sea.ptr<64>, i64, keyed> -> i64
// CHK-DAG: %[[RN:.*]] = sea.add %[[R]], %{{.*}} : i64
// CHK-DAG: %[[OWN:.*]] = sea.ptr.to_int %[[PN:.*]] : !sea.ptr<64> to i64
// CHK-DAG: sea.icmp eq, %[[OWN]], %[[RN]] : i64
//
// BAD: ptr-meta-addr must be off or check
// BAD-SAME: [fat.ptr-meta-addr]
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @meta {
  %z = sea.const 0 : i8
  %m0 = sea.mem.const %z : !m
  %c8 = sea.const 8 : i64
  %c16 = sea.const 16 : i64
  %a = sea.malloc %c16 align 16 [1] : i64 -> !sea.ptr<64>
  %c = sea.malloc %c8 align 8 [2] : i64 -> !sea.ptr<64>
  %n = sea.nondet "n" [3] : i64
  %m1 = sea.store %m0[%c], %a inplace : !m, !sea.ptr<64>
  %p = sea.load %m1[%c] : !m -> !sea.ptr<64>
  %pn = sea.ptr.add %p, %n : !sea.ptr<64>, i64
  %v9 = sea.const 9 : i8
  %m2 = sea.store %m1[%pn], %v9 inplace : !m, i8
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
