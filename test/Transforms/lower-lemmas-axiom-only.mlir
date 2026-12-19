// RUN: sea-opt %s --sea-lower-lemmas --mlir-print-debuginfo --mlir-print-local-scope | FileCheck %s

// A module whose lemmas are all axioms: no obligation branch, no
// selector, no sea.lemmas (docs/design/UninterpretedFunctions.md, 9.6).

// CHECK-LABEL: sea.program @main attributes {sea.axioms = ["exp_nonneg"]} {
// CHECK-NOT: sea.cond_br
// CHECK-NOT: sea.assert
// CHECK: sea.assume %{{.*}} {sea.axiom = "exp_nonneg"} loc("apply.exp_nonneg.0.implication"(
// CHECK-NEXT: sea.halt

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
sea.lemma @exp_nonneg axiom requires {
^bb0(%x: f32):
  %ok = sea.const 1 : i1
  sea.yield %ok
} ensures {
^bb0(%x: f32):
  %e = sea.fp.exp to_nearest_even %x : f32
  %z = sea.const 0.0 : f32
  %ok = sea.fp.cmp uge, %e, %z : f32
  sea.yield %ok
}
sea.program @main {
  %x = sea.nondet "x" [0] : f32
  sea.apply @exp_nonneg(%x : f32)
  sea.halt
}
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
