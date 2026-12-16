// RUN: sea-opt %s | FileCheck %s
// RUN: sea-opt %s | sea-opt | FileCheck %s
// RUN: sea-opt %s --mlir-print-op-generic | sea-opt | FileCheck %s
// The sea.fp ops of stage S1b (docs/design/FloatingPoint.md, 5.2) print
// and parse: every rounding mode (arith's names), every predicate of
// arith.cmpf, class lists with unions and single classes.

// CHECK-LABEL: sea.program @arith
// CHECK: sea.fp.add to_nearest_even %{{.*}}, %{{.*}} : f32
// CHECK: sea.fp.sub toward_zero %{{.*}}, %{{.*}} : bf16
// CHECK: sea.fp.mul upward %{{.*}}, %{{.*}} : f16
// CHECK: sea.fp.add downward %{{.*}}, %{{.*}} : f32
// CHECK: sea.fp.fma to_nearest_away %{{.*}}, %{{.*}}, %{{.*}} : f32
// CHECK-LABEL: sea.program @cmp
// CHECK-COUNT-16: sea.fp.cmp {{false|oeq|ogt|oge|olt|ole|one|ord|ueq|ugt|uge|ult|ule|une|uno|true}}, %{{.*}}, %{{.*}} : f16
// CHECK-LABEL: sea.program @class
// CHECK: sea.fp.class %{{.*}} [nan, inf] : bf16
// CHECK: sea.fp.class %{{.*}} [finite] : bf16
// CHECK: sea.fp.class %{{.*}} [nan, finite] : bf16
// CHECK: sea.fp.class %{{.*}} [normal, snan, pzero] : bf16
// CHECK: sea.fp.class %{{.*}} [nan, ninf, nnormal, nsubnormal, nzero] : bf16
// CHECK: sea.fp.class %{{.*}} [nan, inf, finite] : bf16
module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.program @arith {
    %a = sea.nondet "nd" [0] : f32
    %b = sea.nondet "nd" [1] : f32
    %c = sea.nondet "nd" [2] : bf16
    %d = sea.nondet "nd" [3] : f16
    %s = sea.fp.add to_nearest_even %a, %b : f32
    %t = sea.fp.sub toward_zero %c, %c : bf16
    %m = sea.fp.mul upward %d, %d : f16
    %n = sea.fp.add downward %a, %b : f32
    %f = sea.fp.fma to_nearest_away %a, %b, %s : f32
    sea.print "f" %f : f32
    sea.halt
  }
  sea.program @cmp {
    %a = sea.nondet "nd" [0] : f16
    %b = sea.nondet "nd" [1] : f16
    %0 = sea.fp.cmp false, %a, %b : f16
    %1 = sea.fp.cmp oeq, %a, %b : f16
    %2 = sea.fp.cmp ogt, %a, %b : f16
    %3 = sea.fp.cmp oge, %a, %b : f16
    %4 = sea.fp.cmp olt, %a, %b : f16
    %5 = sea.fp.cmp ole, %a, %b : f16
    %6 = sea.fp.cmp one, %a, %b : f16
    %7 = sea.fp.cmp ord, %a, %b : f16
    %8 = sea.fp.cmp ueq, %a, %b : f16
    %9 = sea.fp.cmp ugt, %a, %b : f16
    %10 = sea.fp.cmp uge, %a, %b : f16
    %11 = sea.fp.cmp ult, %a, %b : f16
    %12 = sea.fp.cmp ule, %a, %b : f16
    %13 = sea.fp.cmp une, %a, %b : f16
    %14 = sea.fp.cmp uno, %a, %b : f16
    %15 = sea.fp.cmp true, %a, %b : f16
    sea.halt
  }
  sea.program @class {
    %x = sea.nondet "nd" [0] : bf16
    %0 = sea.fp.class %x [inf, nan] : bf16
    %1 = sea.fp.class %x [normal, subnormal, zero] : bf16
    %2 = sea.fp.class %x [snan, qnan, finite] : bf16
    %3 = sea.fp.class %x [pzero, nnormal, pnormal, snan] : bf16
    %4 = sea.fp.class %x [snan, qnan, ninf, nnormal, nsubnormal, nzero] : bf16
    %5 = sea.fp.class %x [nan, inf, finite, zero] : bf16
    sea.halt
  }
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
