// RUN: sea-opt %s | FileCheck %s
// RUN: sea-opt %s | sea-opt | FileCheck %s
// RUN: sea-opt %s --mlir-print-op-generic | sea-opt | FileCheck %s
// The conversions of stage S2 (docs/design/FloatingPoint.md, 5.2) print and
// parse: every pair of distinct formats, integers of any width, the
// optional `saturating` of to_si / to_ui.

// CHECK-LABEL: sea.program @convert
// CHECK: sea.fp.convert to_nearest_even %{{.*}} : f32 to f16
// CHECK: sea.fp.convert toward_zero %{{.*}} : f32 to bf16
// CHECK: sea.fp.convert upward %{{.*}} : f16 to f32
// CHECK: sea.fp.convert downward %{{.*}} : bf16 to f32
// CHECK: sea.fp.convert to_nearest_away %{{.*}} : f16 to bf16
// CHECK: sea.fp.convert to_nearest_even %{{.*}} : bf16 to f16
// CHECK-LABEL: sea.program @from_int
// CHECK: sea.fp.from_si to_nearest_even %{{.*}} : i64 to f32
// CHECK: sea.fp.from_ui downward %{{.*}} : i8 to bf16
// CHECK: sea.fp.from_si upward %{{.*}} : i1 to f16
// CHECK: sea.fp.from_ui toward_zero %{{.*}} : i128 to f32
// CHECK-LABEL: sea.program @to_int
// CHECK: sea.fp.to_si toward_zero %{{.*}} : f32 to i32
// CHECK: sea.fp.to_si toward_zero %{{.*}} saturating : f32 to i32
// CHECK: sea.fp.to_ui to_nearest_even %{{.*}} : f16 to i64
// CHECK: sea.fp.to_ui upward %{{.*}} saturating : bf16 to i1
module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.program @convert {
    %a = sea.nondet "nd" [0] : f32
    %h = sea.nondet "nd" [1] : f16
    %b = sea.nondet "nd" [2] : bf16
    %0 = sea.fp.convert to_nearest_even %a : f32 to f16
    %1 = sea.fp.convert toward_zero %a : f32 to bf16
    %2 = sea.fp.convert upward %h : f16 to f32
    %3 = sea.fp.convert downward %b : bf16 to f32
    %4 = sea.fp.convert to_nearest_away %h : f16 to bf16
    %5 = sea.fp.convert to_nearest_even %b : bf16 to f16
    sea.halt
  }
  sea.program @from_int {
    %i = sea.nondet "nd" [0] : i64
    %u = sea.nondet "nd" [1] : i8
    %c = sea.nondet "nd" [2] : i1
    %w = sea.nondet "nd" [3] : i128
    %0 = sea.fp.from_si to_nearest_even %i : i64 to f32
    %1 = sea.fp.from_ui downward %u : i8 to bf16
    %2 = sea.fp.from_si upward %c : i1 to f16
    %3 = sea.fp.from_ui toward_zero %w : i128 to f32
    sea.halt
  }
  sea.program @to_int {
    %a = sea.nondet "nd" [0] : f32
    %h = sea.nondet "nd" [1] : f16
    %b = sea.nondet "nd" [2] : bf16
    %0 = sea.fp.to_si toward_zero %a : f32 to i32
    %1 = sea.fp.to_si toward_zero %a saturating : f32 to i32
    %2 = sea.fp.to_ui to_nearest_even %h : f16 to i64
    %3 = sea.fp.to_ui upward %b saturating : bf16 to i1
    sea.halt
  }
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
