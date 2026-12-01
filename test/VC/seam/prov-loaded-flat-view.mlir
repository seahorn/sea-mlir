// An object decision reads a view's base only if it is the pointer's
// metadata provenance (Rules::provAgrees). L is a pointer loaded from s (c
// in both cells), p = L + (to_int(b) - to_int(L) + 16): pointer arithmetic
// on L, so p's object is L's (c), and with c placed at b + 16 the store
// writes c at offset 0. p's flat form cancels L and reads as b + 16, a
// pointer into b; deciding the store against the read of c by that base
// (cmp.diff-base) skipped it: a wrong unsat. The view is refused, and ARM,
// which gets the question then (with --seam-row-expand=0 the read stays a
// compare), must refuse it too: it reads b through the index of a node over
// a loaded pointer, a provenance that is not p's.
// RUN: sea-vc %s --lower | FileCheck %s
// RUN: sea-vc %s --lower --seam | FileCheck %s
// RUN: sea-vc %s --lower --seam --seam-row-expand=0 | FileCheck %s
// RUN: sea-vc %s --lower --seam --seam-row-expand=0 --seam-arm=0 | FileCheck %s
// CHECK: replay: assert-failed
// CHECK: result: sat
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @prov_loaded_flat_view {
  %z = sea.const 0 : i8
  %m0 = sea.mem.const %z : !m
  %c8 = sea.const 8 : i64
  %c16 = sea.const 16 : i64
  %c2 = sea.const 2 : i64
  %b = sea.malloc %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %c = sea.malloc %c8 align 8 [2] : i64 -> !sea.ptr<64>
  %s = sea.malloc %c16 align 8 [3] : i64 -> !sea.ptr<64>
  %j = sea.nondet "j" [5] : i64
  %jok = sea.icmp ult, %j, %c2 : i64
  sea.assume %jok
  %s1 = sea.ptr.add %s, %c8 : !sea.ptr<64>, i64
  %m1 = sea.store %m0[%s], %c inplace : !m, !sea.ptr<64>
  %m2 = sea.store %m1[%s1], %c inplace : !m, !sea.ptr<64>
  %j8 = sea.mul %j, %c8 : i64
  %sj = sea.ptr.add %s, %j8 : !sea.ptr<64>, i64
  %L = sea.load %m2[%sj] : !m -> !sea.ptr<64>
  %bi = sea.ptr.to_int %b : !sea.ptr<64> to i64
  %Li = sea.ptr.to_int %L : !sea.ptr<64> to i64
  %m1n = sea.const -1 : i64
  %nLi = sea.mul %Li, %m1n : i64
  %t = sea.add %bi, %nLi : i64
  %d = sea.add %t, %c16 : i64
  %p = sea.ptr.add %L, %d : !sea.ptr<64>, i64
  %v9 = sea.const 9 : i8
  %m3 = sea.store %m2[%p], %v9 inplace : !m, i8
  %y = sea.load %m3[%c] : !m -> i8
  %ok = sea.icmp eq, %y, %z : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
