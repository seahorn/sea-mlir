// --place-slots=none: a + 32 = b only when objects are packed (16 units,
// the 1-unit redzone, align 16). One past the end of a, a + 16, is never b:
// the redzone keeps it out of every other object.
// A compare is not an access. Placement makes b = a + 32, so the pointer
// a + 32 (out of a, but not accessed) equals b, and the select below reads
// b (7) when a + 32 == b. All accesses are in bounds. The plain VC is sat
// (the assertion fails); --seam must not decide the program compare
// `a + 32 == b` as false (A-INB is about accesses, and only the compares of
// read-over-write steps use it).
// RUN: sea-vc %s --lower --place-slots=none | FileCheck %s
// RUN: sea-vc %s --lower --place-slots=none --seam | FileCheck %s
// RUN: sea-vc %s --lower --place-slots=none --seam --seam-premises=0 | FileCheck %s
// CHECK: replay: assert-failed
// CHECK: result: sat
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @ope {
  %z = sea.const 0 : i8
  %m0 = sea.mem.const %z : !m
  %c16 = sea.const 16 : i64
  %a = sea.malloc %c16 align 16 [1] : i64 -> !sea.ptr<64>
  %b = sea.malloc %c16 align 16 [2] : i64 -> !sea.ptr<64>
  %c = sea.malloc %c16 align 16 [3] : i64 -> !sea.ptr<64>
  %v7 = sea.const 7 : i8
  %m1 = sea.store %m0[%b], %v7 inplace : !m, i8
  %c32 = sea.const 32 : i64
  %e = sea.ptr.add %a, %c32 : !sea.ptr<64>, i64
  %eq = sea.ptr.cmp eq, %e, %b : !sea.ptr<64>
  %s = sea.select %eq, %b, %c : !sea.ptr<64>
  %x = sea.load %m1[%s] : !m -> i8
  %ok = sea.icmp eq, %x, %z : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
