// RUN: sea-vc %s --lower --recover-asserts --split-asserts | FileCheck %s

// -O3 merged three sasserts into one branch into the error block,
// `select (select p, true, q), true, r` (the or.cond of the failing
// conditions; the exporter's location form). recover-asserts splits it
// into one assert per conjunct, each at its compare's line; the lowering
// that follows (sea-normalize-bool) accepts what the split leaves. Each
// part fails, under the asserts before it.
// CHECK: vc.recover-asserts: edge=1 assume=0 residual=0 conjuncts=3
// CHECK-NOT: internal error
// CHECK: split-asserts.part: 0 at=r.c:33:5 assumed=0 result=sat
// CHECK: split-asserts.part: 1 at=r.c:34:5 assumed=1 result=sat
// CHECK: split-asserts.part: 2 at=r.c:35:5 assumed=2 result=sat
// CHECK: result: sat
sea.program @main {
  %x = sea.nondet "x" [0] : i32 loc("_1"("r.c":30:3))
  %y = sea.nondet "y" [1] : i32 loc("_2"("r.c":31:3))
  %w = sea.nondet "w" [2] : i32 loc("_3"("r.c":32:3))
  %z = sea.const 0 : i32 loc("_4")
  %p = sea.icmp eq, %x, %z : i32 loc("_5"("r.c":33:5))
  %q = sea.icmp eq, %y, %z : i32 loc("_6"("r.c":34:5))
  %r = sea.icmp eq, %w, %z : i32 loc("_7"("r.c":35:5))
  %t = sea.const 1 : i1 loc("or.cond"("r.c":33:5))
  %s = sea.select %p, %t, %q : i1 loc("or.cond"("r.c":33:5))
  %s2 = sea.select %s, %t, %r : i1 loc("or.cond1"("r.c":33:5))
  sea.cond_br %s2, ^err, ^ok loc("r.c":33:5)
^ok:
  sea.unreachable
^err:
  %f = sea.const 0 : i1
  sea.assert %f
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
