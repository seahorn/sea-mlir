// RUN: sea-opt %s --sea-recover-asserts=markers=true --split-input-file --mlir-print-debuginfo --mlir-print-local-scope 2>%t.err | FileCheck %s
// RUN: FileCheck %s --check-prefix=WARN < %t.err
// RUN: sea-opt %s --sea-recover-asserts --split-input-file --mlir-print-debuginfo --mlir-print-local-scope 2>%t.off | FileCheck %s --check-prefix=OFF
// RUN: FileCheck %s --check-prefix=QUIET --allow-empty < %t.off

// Mode B (option markers): the other asserts of the input are markers,
// the sassert sites of an export that keeps them. Without the option they
// are left alone, as asserts, and nothing is reported about them.
// QUIET-NOT: recover-asserts.unmatched

// Mode B: a marker assert (the sassert site of a vacuity-mode export)
// dominates the site of the same condition: the site is assumed. The
// marker no site checks is reported, and so is the site no marker checks.
// OFF-LABEL: sea.program @markers
// OFF-SAME: edge = 2 : i64, markers = 0 : i64, matched = 0 : i64
// OFF: sea.assert %[[A:.*]] loc("v.c":1:1)
// OFF: sea.assert %{{.*}} loc("v.c":2:1)
// OFF: sea.assert %[[A]] {sea.recovered = "edge"}
// OFF: sea.assert %{{.*}} {sea.recovered = "edge"} loc("v.c":3:1)
// CHECK-LABEL: sea.program @markers
// CHECK-SAME: edge = 2 : i64, markers = 2 : i64, matched = 1 : i64
// CHECK: sea.assert %[[A:.*]] loc("v.c":1:1)
// CHECK: sea.assert %{{.*}} loc("v.c":2:1)
// CHECK: sea.assume %[[A]] {sea.recovered = "edge"}
// CHECK: sea.assert %{{.*}} {sea.recovered = "edge"} loc("v.c":3:1)
// WARN-DAG: recover-asserts.unmatched-marker
// WARN-DAG: recover-asserts.unmatched-site
sea.program @markers {
  %x = sea.nondet "x" [0] : i32
  %z = sea.const 0 : i32
  %a = sea.icmp ne, %x, %z : i32
  %b = sea.icmp sgt, %x, %z : i32
  %c = sea.icmp slt, %x, %z : i32
  sea.assert %a loc("v.c":1:1)
  sea.assert %b loc("v.c":2:1)
  sea.cond_br %a, ^n, ^err loc("v.c":1:1)
^n:
  sea.cond_br %c, ^m, ^err loc("v.c":3:1)
^m:
  %w = sea.nondet "w" [2] : i1
  sea.assume %w
  sea.br ^err
^err:
  %f = sea.const 0 : i1
  sea.assert %f
  sea.halt
}

// -----

// A marker on one branch only does not dominate the site after the join:
// the site stays an assert (dominance, not the condition alone, decides).
// OFF-LABEL: sea.program @marker_one_branch
// OFF-SAME: markers = 0 : i64, matched = 0 : i64
// CHECK-LABEL: sea.program @marker_one_branch
// CHECK-SAME: matched = 0 : i64
// CHECK: sea.assert %[[A:[0-9]+]] loc("b.c":1:1)
// CHECK: sea.assert %[[A]] {sea.recovered = "edge"}
// WARN-DAG: recover-asserts.unmatched-site
sea.program @marker_one_branch {
  %x = sea.nondet "x" [0] : i8
  %k = sea.const 50 : i8
  %a = sea.icmp ult, %x, %k : i8
  %c = sea.nondet "c" [1] : i1
  %w = sea.nondet "w" [2] : i1
  sea.cond_br %c, ^l, ^r
^l:
  sea.assert %a loc("b.c":1:1)
  sea.br ^j
^r:
  sea.br ^j
^j:
  sea.cond_br %a, ^m, ^err loc("b.c":2:1)
^m:
  sea.assume %w
  sea.unreachable
^err:
  %f = sea.const 0 : i1
  sea.assert %f
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
