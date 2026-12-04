// RUN: sea-opt %s --sea-check-inb=static=false | FileCheck %s
// RUN: sea-opt %s --sea-guard-null-memhavoc | FileCheck %s --check-prefix=GUARD
// A shadow access is no program access (docs/design/ShadowMemories.md):
// sea-check-inb puts no check before an access of a shadow memory of the
// per-object form (single-cell loads and stores at sea.ptr.base). Every
// access of another pointer-indexed shadow memory rests on A-SHADOW-ROOM
// (the VC keys it by address) and is checked like a data access, ranges
// included; a shadow memhavoc that may be null fails its check at null (it
// is no no-op there). A shadow memhavoc gets no null guard.

!m = !sea.mem<!sea.ptr<64>, i8>

// Only the data load is checked.
// CHECK-LABEL: sea.program @perobject
// CHECK-SAME: sea.check_inb = {checks = 1 : i64, left = 1 : i64
// CHECK-COUNT-1: sea.ptr.dereferenceable
// CHECK-NOT: sea.ptr.dereferenceable
sea.program @perobject {
  %c8 = sea.const 8 : i64
  %z = sea.const 0 : i8
  %v = sea.const 1 : i8
  %p = sea.alloca %c8 align 1 [1] : i64 -> !sea.ptr<64>
  %b = sea.ptr.base %p : !sea.ptr<64>
  %D = sea.mem.nondet "d" [2] : !m
  %S0 = sea.mem.const %z shadow : !m
  %S1 = sea.store %S0[%b], %v inplace : !m, i8
  %t = sea.load %S1[%b] : !m -> i8
  %d = sea.load %D[%p] : !m -> i8
  %ok = sea.icmp eq, %t, %d : i8
  sea.assert %ok
  sea.halt
}

// The shadow store, memset, memhavoc and load are checked, with the data
// load: five checks; the memhavoc's check is a plain dereferenceable (no
// null pass).
// CHECK-LABEL: sea.program @room
// CHECK-SAME: sea.check_inb = {checks = 5 : i64, left = 5 : i64
// CHECK-COUNT-5: sea.ptr.dereferenceable
// CHECK-NOT: sea.ptr.dereferenceable
// GUARD: sea.program @room {
// GUARD-NOT: sea.cond_br
// GUARD: sea.memhavoc %
sea.program @room {
  %c8 = sea.const 8 : i64
  %c16 = sea.const 16 : i64
  %z = sea.const 0 : i8
  %v = sea.const 1 : i8
  %c = sea.nondet "c" [0] : i1
  %p = sea.alloca %c8 align 1 [1] : i64 -> !sea.ptr<64>
  %n = sea.ptr.null : !sea.ptr<64>
  %h = sea.select %c, %p, %n : !sea.ptr<64>
  %q = sea.ptr.add %p, %c16 : !sea.ptr<64>, i64
  %D = sea.mem.nondet "d" [2] : !m
  %S0 = sea.mem.const %z shadow : !m
  %S1 = sea.store %S0[%q], %v inplace : !m, i8
  %S2 = sea.memset %S1[%q], %v, %c8 inplace : !m
  %S3 = sea.memhavoc %S2[%h], %c8 [3] inplace : !m
  %t = sea.load %S3[%q] : !m -> i8
  %d = sea.load %D[%p] : !m -> i8
  %ok = sea.icmp eq, %t, %d : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
