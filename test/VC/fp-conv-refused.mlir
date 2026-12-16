// RUN: not sea-vc %s 2>&1 | FileCheck %s
// RUN: not sea-vc %s --lower 2>&1 | FileCheck %s
// sea-vc does not encode the conversions yet (docs/design/FloatingPoint.md,
// 7.3: until stage S4 every FP op is the vc.unsupported-op refusal); a
// nondet operand keeps the lowering from folding them.

// CHECK: sea.fp.{{from_si|convert|to_si}} is an op the VC does not encode {{.*}}[vc.unsupported-op]
module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.program @p {
    %i = sea.nondet "nd" [0] : i32
    %f = sea.fp.from_si to_nearest_even %i : i32 to f32
    %h = sea.fp.convert to_nearest_even %f : f32 to f16
    %j = sea.fp.to_si toward_zero %h saturating : f16 to i32
    %c = sea.icmp sle, %j, %i : i32
    sea.assert %c
    sea.halt
  }
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
