// check-premise-false-memory.mlir with the memory rules' row expansion off
// (--seam-row-expand=0: a read over a store-map stays a store-map read
// instead of a chain of byte selects). The out-of-object pointer
// b + (x | 16) is stored at s and s + 8 and reloaded; the commute of the byte
// store through it over the store-map and its skip for the read of c rest
// on a premise no execution satisfies: premise-false, exit 5.
// RUN: bash -c 'sea-vc %s --lower --seam --seam-row-expand=0 --seam-check > %t 2>&1; test $? -eq 5'
// RUN: FileCheck %s < %t
// CHECK-NOT: vacuous premise
// CHECK: {{^}}result: unknown
// CHECK: seam-check-premise-false: id={{[0-9]+}} rules=smap.commute premises=A-SEP op=store
// CHECK: seam-check-premise-false: id={{[0-9]+}} rules=row.store-skip,cmp.diff-base premises=A-SEP op=load
// CHECK: seam-check: {{.*}}invalid=0 {{.*}}failed=0 premise-false=2{{$}}
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @premise_false_row_expand {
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
