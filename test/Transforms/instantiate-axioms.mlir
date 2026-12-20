// RUN: sea-opt --sea-instantiate-axioms %s 2>%t.err | FileCheck %s
// RUN: FileCheck %s --check-prefix=COUNT < %t.err
// RUN: sea-opt --sea-instantiate-axioms="max-instances=1 max-size=2" %s 2>&1 >/dev/null | FileCheck %s --check-prefix=TRIP
// RUN: sea-opt --sea-instantiate-axioms %s 2>&1 >/dev/null | FileCheck %s --check-prefix=QUIET
// RUN: sea-opt --sea-instantiate-axioms --sea-lower-lemmas --mlir-print-debuginfo --mlir-print-local-scope %s 2>/dev/null | FileCheck %s --check-prefix=LOWER

// sea-instantiate-axioms (docs/design/UninterpretedFunctions.md, 9.4): a
// sea.apply of every axiom marked `trigger` right after each application of
// its trigger function in a program; axioms without `trigger` get none; the
// applications in the axioms' own regions are not instantiated (one
// round); an application of the function at another type is another
// function. Lowered, a triggered apply is its instance alone: a trigger
// axiom's requires is the constant true, so nothing is asserted, and the
// guard (`when`) of @mono_one is the instance's condition.

// CHECK-LABEL: sea.program @main
// CHECK: %[[X:.*]] = sea.nondet "x" [0] : f32
// CHECK-NEXT: sea.fp.exp to_nearest_even %[[X]] : f32
// CHECK-NEXT: sea.apply @nonneg(%[[X]] : f32)
// CHECK-NEXT: sea.apply @mono_one(%[[X]] : f32)
// CHECK-NEXT: %[[Y:.*]] = sea.nondet "y" [1] : f32
// CHECK-NEXT: sea.fp.exp to_nearest_even %[[Y]] : f32
// CHECK-NEXT: sea.apply @nonneg(%[[Y]] : f32)
// CHECK-NEXT: sea.apply @mono_one(%[[Y]] : f32)
// CHECK-NEXT: sea.nondet "d" [2] : f64
// CHECK-NEXT: sea.fp.exp
// CHECK-NOT: sea.apply
// CHECK: sea.halt
// COUNT: uf.instances: lemma=nonneg n=2
// COUNT-NEXT: uf.instances: lemma=mono_one n=2
// COUNT-NOT: manual
// TRIP: Warning: {{.*}}--uf-instances-warn{{.*}}4 axiom instances from triggers, above 1{{.*}}[uf.instances-large]
// TRIP: Warning: axiom @nonneg has 4 ops in requires / when / ensures, above 2{{.*}}[uf.instance-size-large]
// QUIET-NOT: Warning
// LOWER-LABEL: sea.program @main
// LOWER-NOT: sea.assert
// LOWER: %[[G:.*]] = sea.fp.cmp oge, %{{.*}}, %{{.*}} : f32
// LOWER: %[[E:.*]] = sea.fp.cmp oge
// LOWER: %[[NG:.*]] = sea.xor %[[G]], %{{.*}} : i1
// LOWER: %[[I:.*]] = sea.or %[[NG]], %[[E]] : i1
// LOWER-NEXT: sea.assume %[[I]] {sea.axiom = "mono_one"} loc("apply.mono_one.0.implication"
// LOWER-NOT: sea.assert
// LOWER: {sea.axiom = "mono_one"} loc("apply.mono_one.1.implication"
// LOWER: sea.assert
// LOWER-NOT: sea.assert

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
sea.lemma @nonneg axiom trigger requires {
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
// exp(x) >= 1 for x >= 0
sea.lemma @mono_one axiom trigger requires {
^bb0(%x: f32):
  %t = sea.const 1 : i1
  sea.yield %t
} when {
^bb0(%x: f32):
  %z = sea.const 0.0 : f32
  %ok = sea.fp.cmp oge, %x, %z : f32
  sea.yield %ok
} ensures {
^bb0(%x: f32):
  %e = sea.fp.exp to_nearest_even %x : f32
  %one = sea.const 1.0 : f32
  %ok = sea.fp.cmp oge, %e, %one : f32
  sea.yield %ok
}
// applied by hand only
sea.lemma @manual axiom requires {
^bb0(%x: f32):
  %ok = sea.const 1 : i1
  sea.yield %ok
} ensures {
^bb0(%x: f32):
  %e = sea.fp.exp to_nearest_even %x : f32
  %ok = sea.fp.cmp ord, %e, %e : f32
  sea.yield %ok
}
sea.program @main {
  %x = sea.nondet "x" [0] : f32
  %e = sea.fp.exp to_nearest_even %x : f32
  %y = sea.nondet "y" [1] : f32
  %f = sea.fp.exp to_nearest_even %y : f32
  %d = sea.nondet "d" [2] : f64
  %g = sea.fp.exp to_nearest_even %d : f64
  %le = sea.fp.cmp ole, %e, %f : f32
  sea.assert %le
  sea.halt
}
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
