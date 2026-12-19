// RUN: sea-opt --sea-stamp-block-ids --sea-test-loop-writes %s 2>&1 >/dev/null | FileCheck %s
// RUN: sea-opt --sea-stamp-block-ids %s -o %t.ref
// RUN: sea-opt --sea-stamp-block-ids --sea-test-loop-writes %s -o %t.out 2>/dev/null
// RUN: diff %t.ref %t.out

// sea::loopWrites on a loop with float state and a float input
// (docs/design/FloatingPoint.md, "As implemented (passes)"): a float
// reaches memory as the integer of a sea.bitcast, and an offset may come
// from a float through a conversion; the terms print float constants by
// attribute. The analysis changes nothing.

// CHECK-LABEL: loop-writes.program: fill
// CHECK-NEXT: loop-writes.loop: 1
// CHECK-NEXT: loop-writes.memory: s2
// CHECK-NEXT: loop-writes.base: x1
// CHECK-NEXT: loop-writes.update: store offset=0+4*s0 length=4{{$}}
// CHECK-NEXT: loop-writes.update: store offset=0+fp.to_si(fp.mul(x2, 2.000000e+00 : f32)) length=1{{$}}
// CHECK-NEXT: loop-writes.updates: 2
// CHECK-NEXT: loop-writes.exits: 1

!m = !sea.mem<!sea.ptr<64>, i8>
module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
sea.program @fill {
  %n = sea.nondet "n" [1] : i64
  %x = sea.nondet "x" [5] : f32
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 4 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %c0 = sea.const 0 : i64
  %f0 = sea.const 0.0 : f32
  sea.loop iter(%c0, %f0, %m0 : i64, f32, !m) ins(%n, %a, %x : i64, !sea.ptr<64>, f32) exits [^done] {
  ^head(%i: i64, %acc: f32, %m: !m, %n_: i64, %a_: !sea.ptr<64>, %x_: f32):
    %lt = sea.icmp ult, %i, %n_ : i64
    sea.cond_br %lt, ^body, ^out
  ^body:
    %p = sea.ptr.index %a_ [%i] strides [4] offset 0 : !sea.ptr<64>, i64
    %w = sea.bitcast %acc : f32 to i32
    %m1 = sea.store %m[%p], %w inplace : !m, i32
    %two = sea.const 2.0 : f32
    %y = sea.fp.mul to_nearest_even %x_, %two : f32
    %k = sea.fp.to_si toward_zero %y saturating : f32 to i64
    %q = sea.ptr.add %a_, %k : !sea.ptr<64>, i64
    %b = sea.const 1 : i8
    %m2 = sea.store %m1[%q], %b inplace : !m, i8
    %acc1 = sea.fp.add to_nearest_even %acc, %x_ : f32
    %c1 = sea.const 1 : i64
    %i1 = sea.add %i, %c1 : i64
    sea.loop.next %i1, %acc1, %m2 : i64, f32, !m
  ^out:
    sea.loop.exit 0 (%acc, %m : f32, !m)
  }
^done(%r: f32, %mf: !m):
  sea.halt
}
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
