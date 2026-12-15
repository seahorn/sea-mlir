// RUN: sea-opt %s --sea-merge-witnesses=all=true --split-input-file | FileCheck %s
// RUN: sea-opt %s --sea-merge-witnesses --split-input-file | FileCheck %s --check-prefix=MARKED
// sea-merge-witnesses (docs/design/WitnessMerge.md): nondets read only by
// assert conditions share one nondet per type, no two in one conjunct of
// an assert; an address ptr.add(ptr.add(b, o), w) becomes ptr.add(b, c)
// with w = c - o. The cone is checked for every candidate: a nondet that
// reaches an assume, a store, a branch condition or a no-wrap promise
// stays. Without all=true only nondets marked sea.witness are candidates.

// Two witnesses in two asserts, at offsets o1 and o2 of one base: one
// nondet c, one address b + c, each guard reads c - o. The offsets are
// assumed (no witnesses: refused-assume).
// CHECK-LABEL: sea.program @reindex
// CHECK-SAME: merged = 2 : i64
// CHECK-SAME: "refused-assume" = 2 : i64
// CHECK-SAME: reindexed = 2 : i64
// CHECK-SAME: shared = 1 : i64
// CHECK: %[[C:.*]] = sea.nondet "witness.0" [{{[0-9]+}}] {sea.witness} : i64
// CHECK: %[[A:.*]] = sea.ptr.add %{{.*}}, %[[C]] : !sea.ptr<64>, i64
// CHECK-NOT: sea.nondet "w{{[0-9]}}"
// CHECK: sea.sub %[[C]], %{{.*}} : i64
// CHECK: sea.load %{{.*}}[%[[A]]]
// CHECK: sea.sub %[[C]], %{{.*}} : i64
// CHECK: sea.load %{{.*}}[%[[A]]]
// MARKED-LABEL: sea.program @reindex
// MARKED-SAME: candidates = 0 : i64
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @reindex {
  %c64 = sea.const 64 : i64
  %n = sea.const 8 : i64
  %z = sea.const 0 : i8
  %o1 = sea.nondet "o1" [0] : i64
  %o2 = sea.nondet "o2" [1] : i64
  %c32 = sea.const 32 : i64
  %lo1 = sea.icmp ult, %o1, %c32 : i64
  sea.assume %lo1
  %lo2 = sea.icmp ult, %o2, %c32 : i64
  sea.assume %lo2
  %m = sea.mem.nondet "m" [2] : !m
  %b = sea.alloca %c64 align 8 [3] : i64 -> !sea.ptr<64>
  %q1 = sea.ptr.add %b, %o1 : !sea.ptr<64>, i64
  %w1 = sea.nondet "w1" [4] : i64
  %out1 = sea.icmp uge, %w1, %n : i64
  %p1 = sea.ptr.add %q1, %w1 : !sea.ptr<64>, i64
  %x1 = sea.load %m[%p1] : !m -> i8
  %e1 = sea.icmp eq, %x1, %z : i8
  %ok1 = sea.or %out1, %e1 : i1
  sea.assert %ok1
  %q2 = sea.ptr.add %b, %o2 : !sea.ptr<64>, i64
  %w2 = sea.nondet "w2" [5] : i64
  %out2 = sea.icmp uge, %w2, %n : i64
  %p2 = sea.ptr.add %q2, %w2 : !sea.ptr<64>, i64
  %x2 = sea.load %m[%p2] : !m -> i8
  %e2 = sea.icmp eq, %x2, %z : i8
  %ok2 = sea.or %out2, %e2 : i1
  sea.assert %ok2
  sea.halt
}

// -----

// The members share a row base r = b + s: re-indexed to r, not to b, so
// the address is r + c and each guard reads c - o (s stays in r, where it
// cancels against addresses relative to r).
// CHECK-LABEL: sea.program @row_base
// CHECK-SAME: merged = 2 : i64
// CHECK-SAME: reindexed = 2 : i64
// CHECK: %[[C:.*]] = sea.nondet "witness.0" [{{[0-9]+}}] {sea.witness} : i64
// CHECK: %[[R:.*]] = sea.ptr.add %[[B:.*]], %[[S:.*]] : !sea.ptr<64>, i64
// CHECK-NEXT: %[[A:.*]] = sea.ptr.add %[[R]], %[[C]] : !sea.ptr<64>, i64
// CHECK-NOT: sea.ptr.add %[[B]], %[[C]]
// CHECK: sea.sub %[[C]], %[[O1:[0-9]+]] : i64
// CHECK: sea.load %{{.*}}[%[[A]]]
// CHECK: sea.sub %[[C]], %[[O2:[0-9]+]] : i64
// CHECK: sea.load %{{.*}}[%[[A]]]
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @row_base {
  %c4096 = sea.const 4096 : i64
  %c512 = sea.const 512 : i64
  %n = sea.const 8 : i64
  %z = sea.const 0 : i8
  %row = sea.nondet "row" [0] : i64
  %c8 = sea.const 8 : i64
  %rok = sea.icmp ult, %row, %c8 : i64
  sea.assume %rok
  %m = sea.mem.nondet "m" [1] : !m
  %b = sea.alloca %c4096 align 8 [2] : i64 -> !sea.ptr<64>
  %s = sea.mul %row, %c512 : i64
  %r = sea.ptr.add %b, %s : !sea.ptr<64>, i64
  %o1 = sea.const 16 : i64
  %q1 = sea.ptr.add %r, %o1 : !sea.ptr<64>, i64
  %w1 = sea.nondet "w1" [3] : i64
  %out1 = sea.icmp uge, %w1, %n : i64
  %p1 = sea.ptr.add %q1, %w1 : !sea.ptr<64>, i64
  %x1 = sea.load %m[%p1] : !m -> i8
  %e1 = sea.icmp eq, %x1, %z : i8
  %ok1 = sea.or %out1, %e1 : i1
  sea.assert %ok1
  %o2 = sea.const 48 : i64
  %q2 = sea.ptr.add %r, %o2 : !sea.ptr<64>, i64
  %w2 = sea.nondet "w2" [4] : i64
  %out2 = sea.icmp uge, %w2, %n : i64
  %p2 = sea.ptr.add %q2, %w2 : !sea.ptr<64>, i64
  %x2 = sea.load %m[%p2] : !m -> i8
  %e2 = sea.icmp eq, %x2, %z : i8
  %ok2 = sea.or %out2, %e2 : i1
  sea.assert %ok2
  sea.halt
}

// -----

// The chains share only the object base b (one member through the row
// base r, one at b directly): both are re-indexed to b.
// CHECK-LABEL: sea.program @row_and_object
// CHECK-SAME: reindexed = 2 : i64
// CHECK: %[[C:.*]] = sea.nondet "witness.0" [{{[0-9]+}}] {sea.witness} : i64
// CHECK: %[[B:.*]] = sea.alloca
// CHECK-NEXT: %[[A:.*]] = sea.ptr.add %[[B]], %[[C]] : !sea.ptr<64>, i64
// CHECK: sea.load %{{.*}}[%[[A]]]
// CHECK: sea.load %{{.*}}[%[[A]]]
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @row_and_object {
  %c4096 = sea.const 4096 : i64
  %c512 = sea.const 512 : i64
  %n = sea.const 8 : i64
  %z = sea.const 0 : i8
  %row = sea.nondet "row" [0] : i64
  %c8 = sea.const 8 : i64
  %rok = sea.icmp ult, %row, %c8 : i64
  sea.assume %rok
  %m = sea.mem.nondet "m" [1] : !m
  %b = sea.alloca %c4096 align 8 [2] : i64 -> !sea.ptr<64>
  %s = sea.mul %row, %c512 : i64
  %r = sea.ptr.add %b, %s : !sea.ptr<64>, i64
  %o1 = sea.const 16 : i64
  %q1 = sea.ptr.add %r, %o1 : !sea.ptr<64>, i64
  %w1 = sea.nondet "w1" [3] : i64
  %out1 = sea.icmp uge, %w1, %n : i64
  %p1 = sea.ptr.add %q1, %w1 : !sea.ptr<64>, i64
  %x1 = sea.load %m[%p1] : !m -> i8
  %e1 = sea.icmp eq, %x1, %z : i8
  %ok1 = sea.or %out1, %e1 : i1
  sea.assert %ok1
  %o2 = sea.const 48 : i64
  %q2 = sea.ptr.add %b, %o2 : !sea.ptr<64>, i64
  %w2 = sea.nondet "w2" [4] : i64
  %out2 = sea.icmp uge, %w2, %n : i64
  %p2 = sea.ptr.add %q2, %w2 : !sea.ptr<64>, i64
  %x2 = sea.load %m[%p2] : !m -> i8
  %e2 = sea.icmp eq, %x2, %z : i8
  %ok2 = sea.or %out2, %e2 : i1
  sea.assert %ok2
  sea.halt
}

// -----

// Two objects, one member each: a member alone with its base keeps its
// own address q + c (w := c, no offset taken off).
// CHECK-LABEL: sea.program @two_objects
// CHECK-SAME: merged = 2 : i64
// CHECK-SAME: reindexed = 2 : i64
// CHECK: %[[C:.*]] = sea.nondet "witness.0" [{{[0-9]+}}] {sea.witness} : i64
// CHECK: %[[Q1:.*]] = sea.ptr.add %{{.*}}, %{{.*}} : !sea.ptr<64>, i64
// CHECK-NEXT: %[[A1:.*]] = sea.ptr.add %[[Q1]], %[[C]] : !sea.ptr<64>, i64
// CHECK-NOT: sea.sub
// CHECK: sea.icmp uge, %[[C]], %{{.*}} : i64
// CHECK: sea.load %{{.*}}[%[[A1]]]
// CHECK: %[[Q2:.*]] = sea.ptr.add %{{.*}}, %{{.*}} : !sea.ptr<64>, i64
// CHECK-NEXT: %[[A2:.*]] = sea.ptr.add %[[Q2]], %[[C]] : !sea.ptr<64>, i64
// CHECK-NOT: sea.sub
// CHECK: sea.load %{{.*}}[%[[A2]]]
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @two_objects {
  %c64 = sea.const 64 : i64
  %n = sea.const 8 : i64
  %z = sea.const 0 : i8
  %m = sea.mem.nondet "m" [0] : !m
  %b1 = sea.alloca %c64 align 8 [1] : i64 -> !sea.ptr<64>
  %b2 = sea.alloca %c64 align 8 [2] : i64 -> !sea.ptr<64>
  %o = sea.const 16 : i64
  %q1 = sea.ptr.add %b1, %o : !sea.ptr<64>, i64
  %w1 = sea.nondet "w1" [3] : i64
  %out1 = sea.icmp uge, %w1, %n : i64
  %p1 = sea.ptr.add %q1, %w1 : !sea.ptr<64>, i64
  %x1 = sea.load %m[%p1] : !m -> i8
  %e1 = sea.icmp eq, %x1, %z : i8
  %ok1 = sea.or %out1, %e1 : i1
  sea.assert %ok1
  %q2 = sea.ptr.add %b2, %o : !sea.ptr<64>, i64
  %w2 = sea.nondet "w2" [4] : i64
  %out2 = sea.icmp uge, %w2, %n : i64
  %p2 = sea.ptr.add %q2, %w2 : !sea.ptr<64>, i64
  %x2 = sea.load %m[%p2] : !m -> i8
  %e2 = sea.icmp eq, %x2, %z : i8
  %ok2 = sea.or %out2, %e2 : i1
  sea.assert %ok2
  sea.halt
}

// -----

// Two witnesses in one conjunct (assert(P1(w1) or P2(w2))) are never one
// nondet: w3, in another assert, joins w1's class; w2 stays.
// CHECK-LABEL: sea.program @one_assert
// CHECK-SAME: merged = 2 : i64
// CHECK-SAME: shared = 1 : i64
// CHECK-SAME: witnesses = 3 : i64
// CHECK: sea.nondet "witness.0"
// CHECK-NOT: sea.nondet "w1"
// CHECK: sea.nondet "w2"
// CHECK-NOT: sea.nondet "w3"
sea.program @one_assert {
  %k = sea.const 5 : i32
  %w1 = sea.nondet "w1" [0] : i32
  %w2 = sea.nondet "w2" [1] : i32
  %a = sea.icmp ne, %w1, %k : i32
  %b = sea.icmp ne, %w2, %k : i32
  %ab = sea.or %a, %b : i1
  sea.assert %ab
  %w3 = sea.nondet "w3" [2] : i32
  %c = sea.icmp ne, %w3, %k : i32
  sea.assert %c
  sea.halt
}

// -----

// Two witnesses in two conjuncts of one assert (assert(P1(w1) and
// P2(w2)), the same as two asserts): merged.
// CHECK-LABEL: sea.program @conjuncts
// CHECK-SAME: merged = 2 : i64
// CHECK-NOT: sea.nondet "w{{[0-9]}}"
sea.program @conjuncts {
  %k = sea.const 5 : i32
  %w1 = sea.nondet "w1" [0] : i32
  %w2 = sea.nondet "w2" [1] : i32
  %a = sea.icmp ne, %w1, %k : i32
  %b = sea.icmp ne, %w2, %k : i32
  %ab = sea.and %a, %b : i1
  sea.assert %ab
  sea.halt
}

// -----

// Not witnesses: a nondet that reaches an assume, a store, a branch
// condition or a no-wrap promise; each stays, the one witness left has no
// partner. Types differ: an i64 and an i32 witness are not merged.
// CHECK-LABEL: sea.program @refused
// CHECK-SAME: merged = 0 : i64
// CHECK-SAME: refused = 4 : i64
// CHECK-SAME: "refused-assume" = 1 : i64
// CHECK-SAME: "refused-branch" = 1 : i64
// CHECK-SAME: "refused-effect" = 1 : i64
// CHECK-SAME: "refused-flags" = 1 : i64
// CHECK-SAME: witnesses = 2 : i64
// CHECK-DAG: sea.nondet "assumed"
// CHECK-DAG: sea.nondet "stored"
// CHECK-DAG: sea.nondet "branched"
// CHECK-DAG: sea.nondet "flagged"
// CHECK-DAG: sea.nondet "w64"
// CHECK-DAG: sea.nondet "w32"
!mm = !sea.mem<!sea.ptr<64>, i8>
sea.program @refused {
  %c8 = sea.const 8 : i64
  %k = sea.const 5 : i64
  %k32 = sea.const 5 : i32
  %m = sea.mem.nondet "m" [0] : !mm
  %p = sea.alloca %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %u = sea.nondet "assumed" [2] : i64
  %ua = sea.icmp ne, %u, %k : i64
  sea.assume %ua
  sea.assert %ua
  %s = sea.nondet "stored" [3] : i64
  %s8 = sea.trunc %s : i64 to i8
  %m1 = sea.store %m[%p], %s8 : !mm, i8
  %sa = sea.icmp ne, %s, %k : i64
  sea.assert %sa
  %f = sea.nondet "flagged" [4] : i64
  %f1 = sea.add %f, %k nsw : i64
  %fa = sea.icmp ne, %f1, %k : i64
  sea.assert %fa
  %w64 = sea.nondet "w64" [5] : i64
  %wa = sea.icmp ne, %w64, %k : i64
  sea.assert %wa
  %w32 = sea.nondet "w32" [6] : i32
  %wb = sea.icmp ne, %w32, %k32 : i32
  sea.assert %wb
  %br = sea.nondet "branched" [7] : i64
  %bc = sea.icmp ne, %br, %k : i64
  sea.cond_br %bc, ^a, ^b
^a:
  sea.assert %bc
  sea.halt
^b:
  sea.halt
}

// -----

// A witness through a block argument (a value, not a branch condition)
// is still a witness.
// CHECK-LABEL: sea.program @phi
// CHECK-SAME: merged = 2 : i64
// CHECK-NOT: sea.nondet "w{{[0-9]}}"
sea.program @phi {
  %k = sea.const 5 : i32
  %c = sea.nondet "c" [0] : i1
  %w1 = sea.nondet "w1" [1] : i32
  sea.cond_br %c, ^a(%w1 : i32), ^b
^a(%x: i32):
  %a = sea.icmp ne, %x, %k : i32
  sea.assert %a
  sea.br ^b
^b:
  %w2 = sea.nondet "w2" [2] : i32
  %b = sea.icmp ne, %w2, %k : i32
  sea.assert %b
  sea.halt
}

// -----

// Marked candidates: the mark selects, the cone decides (a marked nondet
// that reaches an assume is refused).
// MARKED-LABEL: sea.program @marked
// MARKED-SAME: candidates = 3 : i64
// MARKED-SAME: merged = 2 : i64
// MARKED-SAME: "refused-assume" = 1 : i64
// MARKED: sea.nondet "a"
// MARKED-NOT: sea.nondet "w{{[0-9]}}"
sea.program @marked {
  %k = sea.const 5 : i32
  %a = sea.nondet "a" [0] {sea.witness} : i32
  %aa = sea.icmp ne, %a, %k : i32
  sea.assume %aa
  %w1 = sea.nondet "w1" [1] {sea.witness} : i32
  %b = sea.icmp ne, %w1, %k : i32
  sea.assert %b
  %w2 = sea.nondet "w2" [2] {sea.witness} : i32
  %c = sea.icmp ne, %w2, %k : i32
  sea.assert %c
  sea.halt
}

// -----

// A CFG cycle: nothing is merged (loop-free programs only).
// CHECK-LABEL: sea.program @cyclic
// MARKED-LABEL: sea.program @cyclic
// CHECK-SAME: cyclic = 1 : i64
// CHECK-SAME: merged = 0 : i64
// CHECK: sea.nondet "w1"
// CHECK: sea.nondet "w2"
sea.program @cyclic {
  %k = sea.const 5 : i32
  %c = sea.nondet "c" [0] : i1
  sea.br ^h
^h:
  %w1 = sea.nondet "w1" [1] : i32
  %a = sea.icmp ne, %w1, %k : i32
  sea.assert %a
  %w2 = sea.nondet "w2" [2] : i32
  %b = sea.icmp ne, %w2, %k : i32
  sea.assert %b
  sea.cond_br %c, ^h, ^x
^x:
  sea.halt
}

// -----

// A nondet in a nested region (a sea.loop body) is refused: the shared
// nondet at the entry would not reach it.
// CHECK-LABEL: sea.program @nested
// CHECK-SAME: merged = 0 : i64
// CHECK-SAME: "refused-nested" = 1 : i64
// MARKED-LABEL: sea.program @nested
// CHECK: sea.nondet "w1"
// CHECK: sea.nondet "w2"
sea.program @nested {
  %k = sea.const 5 : i32
  %w1 = sea.nondet "w1" [0] : i32
  %a = sea.icmp ne, %w1, %k : i32
  sea.assert %a
  %z = sea.const 0 : i32
  sea.loop iter(%z : i32) ins(%k : i32) exits [^done] {
  ^head(%i: i32, %kk: i32):
    %w2 = sea.nondet "w2" [1] : i32
    %b = sea.icmp ne, %w2, %kk : i32
    sea.assert %b
    sea.loop.exit 0 (%i : i32)
  }
^done(%f: i32):
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
