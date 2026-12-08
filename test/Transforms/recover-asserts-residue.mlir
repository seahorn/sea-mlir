// RUN: sea-opt %s --sea-recover-asserts --split-input-file 2>/dev/null | FileCheck %s
// RUN: sea-opt %s --sea-recover-asserts --split-input-file 2>/dev/null \
// RUN:   | sea-opt --split-input-file --sea-normalize-bool | FileCheck %s --check-prefix=NB

// The ops whose last use sea-recover-asserts removes are erased with it
// (docs/design/RecoverAsserts.md, "Ops the rewrite leaves dead"); an op
// with another use, an op with a side effect and an op that was dead in
// the input stay. Every recovered condition goes through
// sea-normalize-bool after it without a postcondition failure.

// -O3 merged two sasserts into one branch: `select %p, true, %q` (the
// or.cond of the failing conditions). Split into one assert per conjunct,
// the select, its constant arm and the negation of the whole condition
// are dead.
// CHECK-LABEL: sea.program @or_cond_select
// CHECK-SAME: conjuncts = 2
// CHECK-NOT: sea.select
// CHECK: %[[P:.*]] = sea.icmp eq
// CHECK: %[[Q:.*]] = sea.icmp eq
// CHECK-NEXT: %[[T1:.*]] = sea.const true
// CHECK-NEXT: %[[NP:.*]] = sea.xor %[[P]], %[[T1]] : i1
// CHECK-NEXT: sea.assert %[[NP]] {sea.recovered = "edge", sea.recovered_conjunct = array<i64: 1, 2>}
// CHECK-NEXT: %[[T2:.*]] = sea.const true
// CHECK-NEXT: %[[NQ:.*]] = sea.xor %[[Q]], %[[T2]] : i1
// CHECK-NEXT: sea.assert %[[NQ]] {sea.recovered = "edge", sea.recovered_conjunct = array<i64: 2, 2>}
// CHECK-NEXT: sea.br
// NB-LABEL: sea.program @or_cond_select
// NB: sea.icmp ne
// NB: sea.icmp ne
sea.program @or_cond_select {
  %x = sea.nondet "x" [0] : i32
  %y = sea.nondet "y" [1] : i32
  %z = sea.const 0 : i32
  %p = sea.icmp eq, %x, %z : i32
  %q = sea.icmp eq, %y, %z : i32
  %t = sea.const 1 : i1
  %s = sea.select %p, %t, %q : i1
  sea.cond_br %s, ^err, ^ok
^ok:
  sea.unreachable
^err:
  %f = sea.const 0 : i1
  sea.assert %f
  sea.halt
}

// -----

// An assume site of a negation, `assume (xor b, 1)`: the assert is b, the
// negation and its constant are dead. The add was dead in the input and
// stays.
// CHECK-LABEL: sea.program @assume_negation
// CHECK: %[[B:.*]] = sea.icmp sgt
// CHECK-NEXT: %{{.*}} = sea.add
// CHECK-NEXT: sea.assert %[[B]] {sea.recovered = "assume"}
// CHECK-NEXT: sea.unreachable
// NB-LABEL: sea.program @assume_negation
sea.program @assume_negation {
  %x = sea.nondet "x" [0] : i32
  %z = sea.const 0 : i32
  %b = sea.icmp sgt, %x, %z : i32
  %u = sea.add %x, %x : i32
  %one = sea.const 1 : i1
  %nb = sea.xor %b, %one : i1
  sea.assume %nb
  sea.br ^err
^err:
  %f = sea.const 0 : i1
  sea.assert %f
  sea.halt
}

// -----

// A trivial site (every conjunct is 1): no assert, the condition is dead.
// A print in the error block used the select too.
// CHECK-LABEL: sea.program @trivial
// CHECK-SAME: trivial = 1
// CHECK-NOT: sea.select
// CHECK-NOT: sea.xor
// CHECK: sea.br
// NB-LABEL: sea.program @trivial
sea.program @trivial {
  %t = sea.const 1 : i1
  %f0 = sea.const 0 : i1
  %s = sea.select %t, %t, %f0 : i1
  sea.cond_br %s, ^ok, ^err
^ok:
  sea.unreachable
^err:
  sea.print "s" %s : i1
  %f = sea.const 0 : i1
  sea.assert %f
  sea.halt
}

// -----

// Kept: a select with another use (the print), and a nondet only a print
// in the erased error block used (a side effect: a nondet site).
// CHECK-LABEL: sea.program @kept
// CHECK: sea.nondet "w"
// CHECK: %[[S:.*]] = sea.select
// CHECK: sea.print "s" %[[S]]
// CHECK: sea.assert %{{.*}} {sea.recovered = "edge", sea.recovered_conjunct = array<i64: 1, 2>}
// CHECK: sea.assert %{{.*}} {sea.recovered = "edge", sea.recovered_conjunct = array<i64: 2, 2>}
// CHECK: sea.br
// NB-LABEL: sea.program @kept
sea.program @kept {
  %x = sea.nondet "x" [0] : i32
  %y = sea.nondet "y" [1] : i32
  %n = sea.nondet "n" [2] : i1
  %w = sea.nondet "w" [3] : i8
  %z = sea.const 0 : i32
  %p = sea.icmp eq, %x, %z : i32
  %q = sea.icmp eq, %y, %z : i32
  %t = sea.const 1 : i1
  %s = sea.select %p, %t, %q : i1
  sea.print "s" %s : i1
  sea.cond_br %s, ^err, ^next
^next:
  sea.cond_br %n, ^ok, ^err
^ok:
  sea.unreachable
^err:
  sea.print "w" %w : i8
  %f = sea.const 0 : i1
  sea.assert %f
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
