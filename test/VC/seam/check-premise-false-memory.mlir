// check-premise-false.mlir through memory: the out-of-object pointer
// b + (x | 16) is stored at s and s + 8 and reloaded from s + 8 (the read
// resolves it to the stored pointer). Two firings rest on the premise that
// the reloaded pointer is in b, which no execution satisfies: the commute of
// the byte store at it over the store-map of the two pointer stores, and the
// skip of that store for the read of c. Both are premise-false, not vacuous.
// RUN: bash -c 'sea-vc %s --lower --seam --seam-check > %t 2>&1; test $? -eq 5'
// RUN: FileCheck %s < %t
// CHECK-NOT: vacuous premise
// CHECK: seam-check-premise-false: id={{[0-9]+}} rules=smap.commute premises=A-SEP op=store loc={{.*}}
// CHECK: seam-check-premise-false: id={{[0-9]+}} rules=row.store-skip,cmp.diff-base premises=A-SEP op=load loc={{.*}}
// CHECK: seam-check: {{.*}}invalid=0 {{.*}}unexpressible=0 {{.*}}premise-false=2{{$}}
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @premise_false_memory {
  %z = sea.const 0 : i8
  %m0 = sea.mem.const %z : !m
  %c8 = sea.const 8 : i64
  %c16 = sea.const 16 : i64
  %c2 = sea.const 2 : i64
  %b = sea.malloc %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %c = sea.malloc %c8 align 8 [2] : i64 -> !sea.ptr<64>
  %s = sea.malloc %c16 align 8 [3] : i64 -> !sea.ptr<64>
  %x = sea.nondet "x" [4] : i64
  %o = sea.or %x, %c16 : i64
  %p = sea.ptr.add %b, %o : !sea.ptr<64>, i64
  %j = sea.nondet "j" [5] : i64
  %jok = sea.icmp ult, %j, %c2 : i64
  sea.assume %jok
  %s1 = sea.ptr.add %s, %c8 : !sea.ptr<64>, i64
  %ma = sea.store %m0[%s], %p inplace : !m, !sea.ptr<64>
  %mb = sea.store %ma[%s1], %p inplace : !m, !sea.ptr<64>
  %L = sea.load %mb[%s1] : !m -> !sea.ptr<64>
  %v9 = sea.const 9 : i8
  %m3 = sea.store %mb[%L], %v9 inplace : !m, i8
  %y = sea.load %m3[%c] : !m -> i8
  %ok = sea.icmp eq, %y, %z : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
