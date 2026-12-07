// RUN: sea-opt %s --sea-recover-asserts --split-input-file --mlir-print-debuginfo --mlir-print-local-scope 2>%t.err | FileCheck %s
// RUN: FileCheck %s --check-prefix=WARN < %t.err
// RUN: sea-opt %s --sea-recover-asserts=split-conjuncts=false --split-input-file 2>/dev/null | FileCheck %s --check-prefix=WHOLE

// The shapes of SeaHorn's error slice (`sea yama ... fpf --horn-bmc-engine=
// sea-mlir`): the error block `assert 0; halt`, reached through empty
// forwarding blocks; a sassert whose pass side still reaches the error is a
// cond_br into it (edge); one whose pass side cannot is pruned to `assume
// !X; br` (assume). Two sasserts in sequence: the second is checked on the
// pass side of the first (the lemma chain split-asserts keeps).

// CHECK-LABEL: sea.program @chain
// CHECK-SAME: sea.recover_asserts = {assume = 1 : i64, conjuncts = 0 : i64, edge = 1 : i64, markers = 0 : i64, matched = 0 : i64, residual = 0 : i64, trivial = 0 : i64}
// CHECK: sea.assert %[[A:.*]] {sea.recovered = "edge"} loc("h.c":10:5)
// CHECK-NEXT: sea.br ^[[NEXT:bb[0-9]+]]
// CHECK: ^[[NEXT]]:
// CHECK: %[[NB:.*]] = sea.xor %[[B:.*]], %{{.*}} : i1
// The assume of !B: the assert of B (its negation's operand), in its place.
// CHECK-NEXT: sea.assert %[[B]] {sea.recovered = "assume"} loc("h.c":11:5)
// CHECK-NEXT: sea.unreachable
// The error block and the forwarding block are gone.
// CHECK-NOT: sea.halt
// CHECK-NOT: sea.const false
// CHECK: }
sea.program @chain {
  %x = sea.nondet "x" [0] : i32
  %z = sea.const 0 : i32
  %a = sea.icmp ne, %x, %z : i32
  sea.cond_br %a, ^next, ^fwd loc("h.c":10:5)
^next:
  %b = sea.icmp sgt, %x, %z : i32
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

// -----

// The error on the true side (a bounds check: `cond_br ok, ^body, ^err` is
// the false side; here the failing condition): the assert is the negation.
// A branch with no source position takes the location of its condition.
// CHECK-LABEL: sea.program @true_side
// CHECK: %[[C:.*]] = sea.icmp ugt
// CHECK: %[[N:.*]] = sea.xor %[[C]], %{{.*}} : i1 loc("g.c":3:7)
// CHECK-NEXT: sea.assert %[[N]] {sea.recovered = "edge"} loc("g.c":3:7)
// CHECK-NEXT: sea.br ^[[BODY:bb[0-9]+]]
// CHECK: ^[[BODY]]:
// CHECK: sea.assert %{{.*}} {sea.recovered = "assume"}
// CHECK-NEXT: sea.unreachable
sea.program @true_side {
  %x = sea.nondet "x" [0] : i8
  %k = sea.const 7 : i8
  %c = sea.icmp ugt, %x, %k : i8 loc("g.c":3:7)
  sea.cond_br %c, ^err, ^body loc(unknown)
^body:
  %y = sea.nondet "y" [1] : i1
  sea.assume %y
  sea.br ^err
^err:
  %g = sea.const 0 : i1
  sea.assert %g
  sea.halt
}

// -----

// -O3 merged two sasserts into one branch: or.cond of the failing
// conditions (`or`), and the select form of an and (`select a, b, 0`) on
// the passing side. One assert per conjunct, at the conjunct's location;
// split-conjuncts=false keeps one assert per site.
// CHECK-LABEL: sea.program @or_cond
// CHECK-SAME: conjuncts = 2 : i64
// CHECK: %[[P:.*]] = sea.icmp eq, {{.*}} loc("m.c":20:3)
// CHECK: %[[Q:.*]] = sea.icmp eq, {{.*}} loc("m.c":21:3)
// CHECK: %[[NP:.*]] = sea.xor %[[P]], %{{.*}} : i1 loc("m.c":20:3)
// CHECK-NEXT: sea.assert %[[NP]] {sea.recovered = "edge"} loc("m.c":20:3)
// CHECK: %[[NQ:.*]] = sea.xor %[[Q]], %{{.*}} : i1 loc("m.c":21:3)
// CHECK-NEXT: sea.assert %[[NQ]] {sea.recovered = "edge"} loc("m.c":21:3)
// WHOLE-LABEL: sea.program @or_cond
// WHOLE-SAME: conjuncts = 0
// WHOLE: sea.program @select_and
// WHOLE-SAME: conjuncts = 0
sea.program @or_cond {
  %x = sea.nondet "x" [0] : i32
  %y = sea.nondet "y" [1] : i32
  %z = sea.const 0 : i32
  %p = sea.icmp eq, %x, %z : i32 loc("m.c":20:3)
  %q = sea.icmp eq, %y, %z : i32 loc("m.c":21:3)
  %or = sea.or %p, %q : i1
  sea.cond_br %or, ^err, ^ok
^ok:
  %w = sea.nondet "w" [2] : i1
  sea.assume %w
  sea.br ^err
^err:
  %f = sea.const 0 : i1
  sea.assert %f
  sea.halt
}

// -----

// CHECK-LABEL: sea.program @select_and
// CHECK-SAME: conjuncts = 2 : i64
// CHECK: sea.assert %{{.*}} {sea.recovered = "edge"} loc("s.c":5:3)
// CHECK-NEXT: sea.assert %{{.*}} {sea.recovered = "edge"} loc("s.c":6:3)
sea.program @select_and {
  %x = sea.nondet "x" [0] : i32
  %z = sea.const 0 : i32
  %fls = sea.const 0 : i1
  %a = sea.icmp ne, %x, %z : i32 loc("s.c":5:3)
  %b = sea.icmp slt, %x, %z : i32 loc("s.c":6:3)
  %and = sea.select %a, %b, %fls : i1
  sea.cond_br %and, ^ok, ^err
^ok:
  %w = sea.nondet "w" [2] : i1
  sea.assume %w
  sea.br ^err
^err:
  %f = sea.const 0 : i1
  sea.assert %f
  sea.halt
}

// -----

// Mode B: a marker assert (the sassert site of a vacuity-mode export)
// dominates the site of the same condition: the site is assumed. The
// marker no site checks is reported, and so is the site no marker checks.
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

// A sassert the optimizer proved: `assume (1 xor 1)` (is_power_of_two's
// shape). Its assert would be `assert 1`: none is made, the site is
// counted (trivial) and the block is unreachable.
// CHECK-LABEL: sea.program @proved
// CHECK-SAME: trivial = 1 : i64
// CHECK-NOT: sea.assert
// CHECK: sea.unreachable
// CHECK-NOT: sea.assert
// CHECK: }
sea.program @proved {
  %t = sea.const 1 : i1
  %u = sea.const 1 : i1
  %x = sea.xor %t, %u : i1
  sea.assume %x loc("p.c":19:5)
  sea.br ^err
^err:
  %f = sea.const 0 : i1
  sea.assert %f
  sea.halt
}

// -----

// No assume or branch to recover from: the edge stays, so does the error
// block (reaching it fails).
// CHECK-LABEL: sea.program @residual
// CHECK-SAME: residual = 1 : i64
// CHECK: sea.assert %{{.*}} {sea.recovered = "edge"}
// CHECK: sea.const false
// CHECK-NEXT: sea.assert
// CHECK-NEXT: sea.halt
// WARN-DAG: recover-asserts.residual
sea.program @residual {
  %x = sea.nondet "x" [0] : i1
  %y = sea.nondet "y" [1] : i1
  sea.cond_br %x, ^l, ^err
^l:
  sea.assert %y
  sea.br ^err
^err:
  %f = sea.const 0 : i1
  sea.assert %f
  sea.halt
}

// -----

// Already one assert per site (no error block): left as it is.
// CHECK-LABEL: sea.program @no_error
// CHECK-NOT: sea.recover_asserts
// CHECK: sea.assert
// WARN-DAG: recover-asserts.no-error-block
sea.program @no_error {
  %x = sea.nondet "x" [0] : i1
  sea.assert %x
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
