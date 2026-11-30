// prov-ite-same-erase.mlir through memory: t = b + to_int(c) is stored at
// s + 8, e = c + to_int(b) at s, and the load reads s + ite(k, 8, 0) with k
// never true, so the loaded pointer is e (object c). The read splits into
// byte ites ite(k, byte_i(t), byte_i(e)) (bv8, extracts of the stored
// pointers' bits); ite.same on them kept t's bytes, ptr.load-resolve
// rebuilt t, and the store through L - to_int(b) became a pointer into b:
// a wrong unsat. ite.same's condition (one canonical form) holds at every
// sort, bytes included.
// RUN: sea-vc %s --lower | FileCheck %s
// RUN: sea-vc %s --lower --seam | FileCheck %s
// CHECK: replay: assert-failed
// CHECK: result: sat
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @prov_ite_same_bytes {
  %z = sea.const 0 : i8
  %m0 = sea.mem.const %z : !m
  %c8 = sea.const 8 : i64
  %c0 = sea.const 0 : i64
  %c16 = sea.const 16 : i64
  %c2 = sea.const 2 : i64
  %m1n = sea.const -1 : i64
  %b = sea.malloc %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %c = sea.malloc %c8 align 8 [2] : i64 -> !sea.ptr<64>
  %s = sea.malloc %c16 align 8 [3] : i64 -> !sea.ptr<64>
  %x = sea.nondet "x" [4] : i64
  %xx = sea.mul %x, %x : i64
  %k = sea.icmp eq, %xx, %c2 : i64
  %bi = sea.ptr.to_int %b : !sea.ptr<64> to i64
  %ci = sea.ptr.to_int %c : !sea.ptr<64> to i64
  %t = sea.ptr.add %b, %ci : !sea.ptr<64>, i64
  %e = sea.ptr.add %c, %bi : !sea.ptr<64>, i64
  %s1 = sea.ptr.add %s, %c8 : !sea.ptr<64>, i64
  %ma = sea.store %m0[%s], %e inplace : !m, !sea.ptr<64>
  %mb = sea.store %ma[%s1], %t inplace : !m, !sea.ptr<64>
  %o = sea.select %k, %c8, %c0 : i64
  %sj = sea.ptr.add %s, %o : !sea.ptr<64>, i64
  %L = sea.load %mb[%sj] : !m -> !sea.ptr<64>
  %nbi = sea.mul %bi, %m1n : i64
  %r = sea.ptr.add %L, %nbi : !sea.ptr<64>, i64
  %v9 = sea.const 9 : i8
  %m3 = sea.store %mb[%r], %v9 inplace : !m, i8
  %y = sea.load %m3[%c] : !m -> i8
  %ok = sea.icmp eq, %y, %z : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
