// A premise-false firing that closes its own path: the store at
// b + (x | 16) (out of b on every execution; in c when x | 16 = 16) is
// skipped for the read of c, which makes the read 0, so the VC as rewritten
// falsifies the assume y == 9 and no path reaches the assertion (unsat),
// while the program's run with x = 0 reaches it. A reach query on the
// rewritten VC would call the firing dead; --seam-check fails closed:
// premise-false, exit 5, no verdict. This guards against a dead-path filter
// decided on rewritten terms.
// RUN: bash -c 'sea-vc %s --lower --seam --seam-check > %t 2>&1; test $? -eq 5'
// RUN: FileCheck %s < %t
// CHECK-NOT: vacuous premise
// CHECK: solver-answer: unsat
// CHECK: {{^}}result: unknown
// CHECK: seam-check-premise-false: id={{[0-9]+}} rules=row.store-skip,cmp.diff-base premises=A-SEP op=load
// CHECK: seam-check: {{.*}}invalid=0 {{.*}}failed=0 premise-false=1{{$}}
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @assume_close {
  %z = sea.const 0 : i8
  %m0 = sea.mem.const %z : !m
  %c8 = sea.const 8 : i64
  %c16 = sea.const 16 : i64
  %b = sea.malloc %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %c = sea.malloc %c8 align 8 [2] : i64 -> !sea.ptr<64>
  %x = sea.nondet "x" [3] : i64
  %o = sea.or %x, %c16 : i64
  %p = sea.ptr.add %b, %o : !sea.ptr<64>, i64
  %v9 = sea.const 9 : i8
  %m1 = sea.store %m0[%p], %v9 inplace : !m, i8
  %y = sea.load %m1[%c] : !m -> i8
  %hit = sea.icmp eq, %y, %v9 : i8
  sea.assume %hit
  %f = sea.icmp eq, %x, %x : i64
  %nf = sea.xor %f, %f : i1
  sea.assert %nf
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
