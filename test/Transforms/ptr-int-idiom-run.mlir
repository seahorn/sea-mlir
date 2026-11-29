// The values of sea-ptr-int-idiom's rewrite, by the interpreter: the
// original program placed (addresses; the integer round trip is plain
// arithmetic there) and the rewritten abstract program run alike on paths
// that access only p's object. The abstract original cannot run at all
// (ptr.to_int has no value before placement).
// RUN: not sea-run %s --input=2=0,3=1 2>&1 | FileCheck %s --check-prefix=ABS
// RUN: sea-opt %s --sea-place-static | sea-run - --input=2=0,3=1 | FileCheck %s
// RUN: sea-opt %s --sea-ptr-int-idiom | sea-run - --input=2=0,3=1 | FileCheck %s
// RUN: sea-opt %s --sea-place-static | sea-run - --input=2=1,3=0 | FileCheck %s --check-prefix=SKIP
// RUN: sea-opt %s --sea-ptr-int-idiom | sea-run - --input=2=1,3=0 | FileCheck %s --check-prefix=SKIP
// ABS: ptr.to_int: pointers have no address before placement
// CHECK: print: x = 42
// CHECK: status: halted
// SKIP-NOT: print:
// SKIP: status: halted
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @main {
  %m0 = sea.mem.nondet "m" [0] : !m
  %n = sea.const 8 : i64
  %p = sea.alloca %n align 8 [1] : i64 -> !sea.ptr<64>
  %v = sea.const 42 : i8
  %m1 = sea.store %m0[%p], %v inplace : !m, i8
  %c = sea.nondet "c" [2] : i1
  %a = sea.ptr.to_int %p : !sea.ptr<64> to i64
  %z = sea.const 0 : i64
  %s = sea.select %c, %z, %a : i64
  %q = sea.ptr.from_int %s : i64 to !sea.ptr<64>
  %b = sea.nondet "b" [3] : i1
  %mk = sea.sext %b : i1 to i64
  %y = sea.and %mk, %a : i64
  %r = sea.ptr.from_int %y : i64 to !sea.ptr<64>
  %t = sea.const 1 : i1
  %go = sea.xor %c, %t : i1
  %gb = sea.and %go, %b : i1
  // q (select form) and r (mask form) are p when c = 0 and b = 1
  sea.cond_br %gb, ^ld, ^out
^ld:
  %x = sea.load %m1[%q] : !m -> i8
  %x2 = sea.load %m1[%r] : !m -> i8
  %e = sea.icmp eq, %x, %x2 : i8
  %e2 = sea.icmp eq, %x, %v : i8
  %ee = sea.and %e, %e2 : i1
  sea.print "x" %x : i8
  sea.assert %ee
  sea.halt
^out:
  sea.assert %t
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
