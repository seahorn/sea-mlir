// RUN: sea-opt %s | sea-opt | FileCheck %s
// RUN: sea-opt %s --mlir-print-op-generic | sea-opt | FileCheck %s

// Axioms (docs/design/UninterpretedFunctions.md, section 9): `axiom`, no
// body, requires / ensures over an uninterpreted function (sea.fp.exp),
// an optional guard `when`; `trigger` on an axiom whose ensures applies
// exp to its argument. Both forms roundtrip, and the generic form (an
// empty body region, an empty or one-block guard region) parses back to
// the custom one.

// CHECK-LABEL: sea.lemma @exp_nonneg axiom trigger requires
// CHECK-NOT: body
// CHECK: ensures
// CHECK: sea.fp.exp
module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
sea.lemma @exp_nonneg axiom trigger requires {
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

// CHECK-LABEL: sea.lemma @exp_one axiom requires
// CHECK-NOT: trigger
// CHECK: } when {
// CHECK: sea.fp.cmp oeq
// CHECK-NOT: body
// CHECK: } ensures {
sea.lemma @exp_one axiom requires {
^bb0(%x: f64):
  %ok = sea.const 1 : i1
  sea.yield %ok
} when {
^bb0(%x: f64):
  %z = sea.const 0.0 : f64
  %ok = sea.fp.cmp oeq, %x, %z : f64
  sea.yield %ok
} ensures {
^bb0(%x: f64):
  %e = sea.fp.exp to_nearest_even %x : f64
  %one = sea.const 1.0 : f64
  %ok = sea.fp.cmp oeq, %e, %one : f64
  sea.yield %ok
}

// CHECK-LABEL: sea.program @main
// CHECK: sea.apply @exp_one(%{{.*}} : f64)
sea.program @main {
  %x = sea.nondet "x" [0] : f64
  sea.apply @exp_one(%x : f64)
  sea.halt
}
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
