// RUN: not sea-vc %s 2>&1 | FileCheck %s
// RUN: not sea-vc %s --lower 2>&1 | FileCheck %s
// sea-vc does not encode the sea.fp ops yet (docs/design/FloatingPoint.md,
// 7.3: until stage S4 every FP op is the vc.unsupported-op refusal, cmp
// and class included); a nondet operand keeps the lowering from folding it.

// CHECK: sea.fp.{{add|cmp}} is an op the VC does not encode {{.*}}[vc.unsupported-op]
module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.program @p {
    %a = sea.nondet "nd" [0] : f32
    %one = sea.const 1.0 : f32
    %s = sea.fp.add to_nearest_even %a, %one : f32
    %c = sea.fp.cmp oge, %s, %a : f32
    sea.assert %c
    sea.halt
  }
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
