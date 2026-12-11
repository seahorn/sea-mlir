// A sea.box.set of a pointer-indexed shadow memory from p = a - 4 over 8
// cells writes (a, 2^64 - 4) .. (a, 2^64 + 3): the offsets do not wrap
// (docs/design/ShadowMemories.md, section 1; the interpreter's keys), so
// a + 2 is not written. Every encoding agrees with sea-run: the expansion
// into stores runs over the pair keys, after sea-lower-shadow (a store
// chain through ptr.add wraps off + t mod 2^64 and writes a + 0 .. a + 3:
// unsat for @written, sat for @unwritten). --replay-original runs the
// input program, not the lowered one.
//  - @written: claims a + 2 holds 1: sat, the run fails the assert;
//  - @unwritten: claims a + 2 holds 0: unsat, the run halts.
// RUN: sea-run %s --program=written --missing=zero | FileCheck %s --check-prefix=RUN-FAIL
// RUN: sea-run %s --program=unwritten --missing=zero | FileCheck %s --check-prefix=RUN-OK
// RUN: sea-vc %s --lower --program=written --replay-original | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --seam --program=written --replay-original | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --seam --seam-box-set=symbolic --program=written --replay-original | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --mem=lambda --program=written --replay-original | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --program=unwritten | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --seam --program=unwritten | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --seam --seam-box-set=symbolic --program=unwritten | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --mem=lambda --program=unwritten | FileCheck %s --check-prefix=UNSAT
// The pass alone cannot expand such a set before its keys exist:
// RUN: not sea-opt %s --sea-expand-box-set 2>&1 | FileCheck %s --check-prefix=REFUSE
// REQUIRES: z3

// RUN-FAIL: status: assert-failed
// RUN-OK: status: halted
// SAT: replay: assert-failed
// SAT: result: sat
// UNSAT: result: unsat
// REFUSE: [box-set.shadow-pointer-expand]

!s = !sea.mem<!sea.ptr<64>, i8, keyed>

sea.program @written {
  %z = sea.const 0 : i8
  %s0 = sea.mem.const %z shadow : !s
  %c8 = sea.const 8 : i64
  %a = sea.alloca %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %m4 = sea.const -4 : i64
  %p = sea.ptr.add %a, %m4 : !sea.ptr<64>, i64
  %s1 = sea.box.set %s0[%p] (%t) = 0 to %c8 {
    %one = sea.const 1 : i8
    sea.yield %one : i8
  } inplace : !s
  %c2 = sea.const 2 : i64
  %q = sea.ptr.add %a, %c2 : !sea.ptr<64>, i64
  %x = sea.load %s1[%q] : !s -> i8
  %one2 = sea.const 1 : i8
  %ok = sea.icmp eq, %x, %one2 : i8
  sea.assert %ok
  sea.halt
}

sea.program @unwritten {
  %z = sea.const 0 : i8
  %s0 = sea.mem.const %z shadow : !s
  %c8 = sea.const 8 : i64
  %a = sea.alloca %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %m4 = sea.const -4 : i64
  %p = sea.ptr.add %a, %m4 : !sea.ptr<64>, i64
  %s1 = sea.box.set %s0[%p] (%t) = 0 to %c8 {
    %one = sea.const 1 : i8
    sea.yield %one : i8
  } inplace : !s
  %c2 = sea.const 2 : i64
  %q = sea.ptr.add %a, %c2 : !sea.ptr<64>, i64
  %x = sea.load %s1[%q] : !s -> i8
  %ok = sea.icmp eq, %x, %z : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
