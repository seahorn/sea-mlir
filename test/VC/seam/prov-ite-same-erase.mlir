// ite.same keeps a branch only for one canonical form, never for terms equal
// only after erasure. q = select(k, b + to_int(c), c + to_int(b)), k never
// true (x*x == 2 has no solution mod 2^64): both branches erase to
// obj.b + obj.c, one value, but the first is a pointer into b and the second
// a pointer into c (the fat-pointer metadata of the select is the chosen
// leaf's). r = q - to_int(b) is c at offset 0 on every execution, so the
// store reaches c and the assertion fails. Keeping the b branch made the
// store a pointer into b, skipped against the read of c by cmp.diff-base:
// a wrong unsat.
// RUN: sea-vc %s --lower | FileCheck %s
// RUN: sea-vc %s --lower --seam | FileCheck %s
// CHECK: replay: assert-failed
// CHECK: result: sat
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @prov_ite_same_erase {
  %z = sea.const 0 : i8
  %m0 = sea.mem.const %z : !m
  %c8 = sea.const 8 : i64
  %c2 = sea.const 2 : i64
  %m1n = sea.const -1 : i64
  %b = sea.malloc %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %c = sea.malloc %c8 align 8 [2] : i64 -> !sea.ptr<64>
  %x = sea.nondet "x" [3] : i64
  %xx = sea.mul %x, %x : i64
  %k = sea.icmp eq, %xx, %c2 : i64
  %bi = sea.ptr.to_int %b : !sea.ptr<64> to i64
  %ci = sea.ptr.to_int %c : !sea.ptr<64> to i64
  %t = sea.ptr.add %b, %ci : !sea.ptr<64>, i64
  %e = sea.ptr.add %c, %bi : !sea.ptr<64>, i64
  %q = sea.select %k, %t, %e : !sea.ptr<64>
  %nbi = sea.mul %bi, %m1n : i64
  %r = sea.ptr.add %q, %nbi : !sea.ptr<64>, i64
  %v9 = sea.const 9 : i8
  %m1 = sea.store %m0[%r], %v9 inplace : !m, i8
  %y = sea.load %m1[%c] : !m -> i8
  %ok = sea.icmp eq, %y, %z : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
