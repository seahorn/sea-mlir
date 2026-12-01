// A premise-false firing at a rule-derived address shared with a dead
// access: the store at b + ((x & 7) | 16) + 1 (out of b on every execution,
// in c + 1 .. c + 8 with c at b + 16) is skipped for the read of D + 1 after
// memmove(D, c, 8), whose read of the source at c + 1 a rule derives; the
// only load at c + 1 is on a dead path (x * x == 2). A path condition taken
// per address (from the dead load) would hide the live firing; --seam-check
// fails closed: both are premise-false, exit 5. This guards against a
// dead-path filter keyed by address.
// RUN: bash -c 'sea-vc %s --lower --seam --seam-check > %t 2>&1; test $? -eq 5'
// RUN: FileCheck %s < %t
// CHECK-NOT: vacuous premise
// CHECK: {{^}}result: unknown
// CHECK: seam-check-premise-false: id={{[0-9]+}} rules=row.store-skip,cmp.diff-base premises=A-SEP op=load loc={{.*}}check-premise-derived-addr.mlir:48:8{{$}}
// CHECK: seam-check: {{.*}}invalid=0 {{.*}}failed=0 premise-false={{[1-9][0-9]*}}{{$}}
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @derived_addr {
  %z = sea.const 0 : i8
  %m0 = sea.mem.const %z : !m
  %c8 = sea.const 8 : i64
  %c1 = sea.const 1 : i64
  %c2 = sea.const 2 : i64
  %c16 = sea.const 16 : i64
  %b = sea.malloc %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %c = sea.malloc %c8 align 8 [2] : i64 -> !sea.ptr<64>
  %D = sea.malloc %c8 align 8 [4] : i64 -> !sea.ptr<64>
  %x = sea.nondet "x" [3] : i64
  %xx = sea.mul %x, %x : i64
  %k = sea.icmp eq, %xx, %c2 : i64
  %c7 = sea.const 7 : i64
  %x7 = sea.and %x, %c7 : i64
  %o = sea.or %x7, %c16 : i64
  %o1 = sea.add %o, %c1 : i64
  %p = sea.ptr.add %b, %o1 : !sea.ptr<64>, i64
  %v9 = sea.const 9 : i8
  %m1 = sea.store %m0[%p], %v9 inplace : !m, i8
  %c_1 = sea.ptr.add %c, %c1 : !sea.ptr<64>, i64
  %D1 = sea.ptr.add %D, %c1 : !sea.ptr<64>, i64
  sea.cond_br %k, ^dead, ^live
^dead:
  %w = sea.load %m1[%c_1] : !m -> i8
  %okw = sea.icmp eq, %w, %z : i8
  sea.assert %okw
  sea.br ^join
^live:
  sea.br ^join
^join:
  %m2 = sea.memmove %m1[%D], %m1[%c], %c8 inplace : !m
  %y = sea.load %m2[%D1] : !m -> i8
  %ok = sea.icmp eq, %y, %z : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
