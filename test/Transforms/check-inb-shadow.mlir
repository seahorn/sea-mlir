// RUN: sea-opt %s --sea-check-inb=static=false | FileCheck %s
// RUN: sea-opt %s --sea-guard-null-memhavoc | FileCheck %s --check-prefix=GUARD
// A shadow access is no program access (docs/design/ShadowMemories.md):
// sea-check-inb puts no check before it; a memhavoc of a shadow memory gets
// no null guard (null is a key like any other there).

!m = !sea.mem<!sea.ptr<64>, i8>

// Only the data load is checked; the shadow load, store, memset and
// memhavoc are not.
// CHECK-LABEL: sea.program @access
// CHECK-SAME: sea.check_inb = {checks = 1 : i64, left = 1 : i64
// CHECK-COUNT-1: sea.ptr.dereferenceable
// CHECK-NOT: sea.ptr.dereferenceable
// GUARD: sea.program @access {
// GUARD-NOT: sea.cond_br
// GUARD: sea.memhavoc %
sea.program @access {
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
