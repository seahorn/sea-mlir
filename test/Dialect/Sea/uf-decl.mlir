// RUN: sea-opt %s | sea-opt | FileCheck %s
// RUN: sea-opt --sea-inline-calls %s | FileCheck %s --check-prefix=INLINE

// `sea.uf` on a body-less sea.func: an uninterpreted function
// (docs/design/UninterpretedFunctions.md, section 7). The attribute
// round-trips; sea-inline-calls keeps its calls, in the program and in the
// copies of a macro that calls it, and inlines the macro.

// CHECK: sea.func private @f(i32, f32) -> i8 attributes {sea.uf}
// CHECK: sea.func private @g(i1) -> f64 attributes {sea.uf}
sea.func private @f(i32, f32) -> i8 attributes {sea.uf}
sea.func private @g(i1) -> f64 attributes {sea.uf}
sea.func @m(%a: i32, %b: f32) -> i8 {
  %r = sea.call @f(%a, %b) : (i32, f32) -> i8
  sea.return %r : i8
}

// INLINE-LABEL: sea.program @p
// INLINE-NOT: sea.call @m
// INLINE: sea.call @f(%{{.*}}, %{{.*}}) : (i32, f32) -> i8
// INLINE: sea.call @f(%{{.*}}, %{{.*}}) : (i32, f32) -> i8
// INLINE: sea.call @g(%{{.*}}) : (i1) -> f64
// INLINE-NOT: sea.call @m
sea.program @p {
  %a = sea.nondet "a" [1] : i32
  %b = sea.nondet "b" [2] : f32
  %c = sea.nondet "c" [3] : i1
  %r1 = sea.call @f(%a, %b) : (i32, f32) -> i8
  %r2 = sea.call @m(%a, %b) : (i32, f32) -> i8
  %r3 = sea.call @g(%c) : (i1) -> f64
  %ok = sea.icmp eq, %r1, %r2 : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
