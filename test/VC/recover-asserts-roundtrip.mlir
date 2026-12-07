// RUN: sea-vc %s --lower | FileCheck %s --check-prefix=ORIG
// RUN: sea-opt %s --sea-recover-asserts --mlir-print-debuginfo -o %t.rec.mlir
// RUN: sea-vc %t.rec.mlir --lower | FileCheck %s --check-prefix=REC
// RUN: sea-opt %s --sea-recover-asserts --sea-split-asserts --mlir-print-debuginfo -o %t.split.mlir
// RUN: sea-vc %t.split.mlir --program=main.assert0 --lower | FileCheck %s --check-prefix=PART0
// RUN: sea-vc %t.split.mlir --program=main.assert1 --lower | FileCheck %s --check-prefix=PART1
// RUN: sea-opt %s --sea-recover-asserts --sea-merge-asserts | FileCheck %s --check-prefix=MERGE

// SeaHorn's error slice of `sassert(x >= 0); sassert(x < 100);` on an
// unsigned x: the first holds, the second fails. Recovered, the one-assert
// program (merged again by --lower) fails at the second sassert's line;
// split, the first part is safe and the second (the first assumed) fails.
// The recovered assert carries the sassert's location (assert-op).
// ORIG: assert-at: h.c:11:5
// ORIG: result: sat
// REC: assert-op: h.c:11:5
// REC: result: sat
// PART0: result: unsat
// PART1: assert-op: h.c:11:5
// PART1: result: sat
// merge(recover(P)): one assert right before the one halt.
// MERGE-COUNT-1: sea.assert
// MERGE-NEXT: sea.halt
// MERGE-NOT: sea.assert
sea.program @main {
  %x = sea.nondet "x" [0] : i8
  %z = sea.const 0 : i8
  %k = sea.const 100 : i8
  %a = sea.icmp uge, %x, %z : i8
  sea.cond_br %a, ^next, ^fwd loc("h.c":10:5)
^next:
  %b = sea.icmp ult, %x, %k : i8
  %one = sea.const 1 : i1
  %nb = sea.xor %b, %one : i1
  sea.assume %nb loc("h.c":11:5)
  sea.br ^fwd loc("h.c":11:5)
^fwd:
  sea.br ^err
^err:
  %f = sea.const 0 : i1
  sea.assert %f
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
