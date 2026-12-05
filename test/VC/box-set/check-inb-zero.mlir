// RUN: sea-opt %s --sea-check-inb | FileCheck %s --check-prefix=INSTR
// RUN: sea-opt %s --sea-check-inb | sea-vc - --lower --mem=lambda | FileCheck %s

// A sea.box.set of no cells makes no access (docs/design/BoxSet.md,
// decision 1): its A-INB check `n == 0 || deref(p, n)` holds at null.

// INSTR: sea.ptr.dereferenceable
// INSTR: sea.icmp eq
// INSTR: sea.or
// INSTR: sea.assert
// INSTR-NEXT: sea.box.set
// CHECK: result: unsat

!m = !sea.mem<!sea.ptr<64>, i8>

// a set of no cells at null: no access, the check holds
sea.program @zero_null {
  %n = sea.nondet "n" [0] : i64
  %z = sea.const 0 : i64
  %e = sea.icmp eq, %n, %z : i64
  sea.assume %e
  %m0 = sea.mem.nondet "m" [1] : !m
  %p = sea.ptr.null : !sea.ptr<64>
  %m1 = sea.box.set %m0[%p] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  %t1 = sea.const true
  sea.assert %t1
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
