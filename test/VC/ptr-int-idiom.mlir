// RUN: sea-vc %s --lower 2>&1 | FileCheck %s --check-prefix=OFF
// RUN: sea-vc %s --lower --ptr-int-idiom 2>&1 | FileCheck %s --check-prefix=ON
// RUN: sea-opt %s --sea-vc-lower='ptr-int-idiom=true' 2>&1 | FileCheck %s --check-prefix=PIPE

// A bounds check through a pointer select written through integers
// (fd_bits.h's branchless select): q is p when c is 0. Without
// --ptr-int-idiom q comes from an integer and has no object (size 0): the
// check fails (sat). With it q is select(c, null, p), p's object: unsat,
// under the reported assumption ptrint-provenance. The pointer mode is
// classified on the rewritten program: opaque, no int-to-ptr left.
// OFF: vc.ptr-mode: address
// OFF: vc.int-to-ptr: 1
// OFF-NOT: assume.ptrint-provenance
// OFF: result: sat
// ON: vc.ptr-mode: opaque
// ON: vc.int-to-ptr: 0
// ON: assume.ptrint-provenance: select=1 mask=0
// ON: result: unsat
// PIPE: sea.ptr_int_idiom = {"from-int-left" = 0 : i64, mask = 0 : i64, select = 1 : i64}
// PIPE-NOT: sea.ptr.from_int
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @main {
  %m0 = sea.mem.nondet "m" [0] : !m
  %n = sea.const 8 : i64
  %p = sea.alloca %n align 8 [1] : i64 -> !sea.ptr<64>
  %c = sea.nondet "c" [2] : i1
  %a = sea.ptr.to_int %p : !sea.ptr<64> to i64
  %z = sea.const 0 : i64
  %s = sea.select %c, %z, %a : i64
  %q = sea.ptr.from_int %s : i64 to !sea.ptr<64>
  %one = sea.const 1 : i64
  %d = sea.ptr.dereferenceable %q, %one : !sea.ptr<64>, i64
  %t = sea.const 1 : i1
  %nc = sea.xor %c, %t : i1
  %ok = sea.select %nc, %d, %t : i1
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
