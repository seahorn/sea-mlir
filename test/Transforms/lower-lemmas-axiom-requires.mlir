// RUN: sea-opt %s --sea-lower-lemmas --mlir-print-debuginfo --mlir-print-local-scope | FileCheck %s --check-prefixes=CHECK,OBL
// RUN: sea-opt %s --sea-lower-lemmas=mode=assume-implication --mlir-print-debuginfo --mlir-print-local-scope | FileCheck %s --check-prefixes=CHECK,IMP

// An axiom's requires is the call site's obligation, as a theorem's
// (docs/design/Lemmas.md, "Axioms"): an application asserts it, named
// apply.<A>.<k>.requires, on the path (a program assert), then assumes the
// instance of the fact R & G -> E, `!R | !G | E` (no G without `when`):
// R is in the instance, the axiom's fact at the arguments, whatever the
// call site checks. Mode assume-implication drops the assert, as it drops a
// theorem's: the program's own run checks it. An axiom whose requires is
// the constant true asserts nothing and leaves R out (@nonneg).

// CHECK-LABEL: sea.program @main attributes {sea.axioms = ["exp_pos", "ge_one", "nonneg"]}
// CHECK: %[[X:.*]] = sea.nondet "x" [0] : f32
// CHECK: sea.cond_br %{{.*}}, ^[[APPLY:.*]], ^
// CHECK: ^[[APPLY]]:
// CHECK: %[[R:.*]] = sea.fp.cmp ord, %[[X]], %[[X]] : f32
// OBL-NEXT: sea.assert %[[R]] loc("apply.exp_pos.0.requires"(
// IMP-NOT: sea.assert
// CHECK: %[[E:.*]] = sea.fp.cmp ogt
// CHECK: %[[NR:.*]] = sea.xor %[[R]], %{{.*}} : i1
// CHECK-NEXT: %[[I:.*]] = sea.or %[[NR]], %[[E]] : i1
// CHECK-NEXT: sea.assume %[[I]] {sea.axiom = "exp_pos"} loc("apply.exp_pos.0.implication"(
// requires and guard: !R | (!G | E)
// CHECK: %[[RQ:.*]] = sea.fp.cmp ord
// OBL-NEXT: sea.assert %[[RQ]] loc("apply.ge_one.0.requires"(
// IMP-NOT: sea.assert
// CHECK: %[[G:.*]] = sea.fp.cmp oge, %[[X]]
// CHECK: %[[E2:.*]] = sea.fp.cmp oge
// CHECK: %[[NG:.*]] = sea.xor %[[G]], %{{.*}} : i1
// CHECK-NEXT: %[[GE:.*]] = sea.or %[[NG]], %[[E2]] : i1
// CHECK: %[[NRQ:.*]] = sea.xor %[[RQ]], %{{.*}} : i1
// CHECK-NEXT: %[[I2:.*]] = sea.or %[[NRQ]], %[[GE]] : i1
// CHECK-NEXT: sea.assume %[[I2]] {sea.axiom = "ge_one"} loc("apply.ge_one.0.implication"(
// CHECK-NOT: sea.assert
// CHECK: %[[E3:.*]] = sea.fp.cmp uge
// CHECK-NEXT: sea.assume %[[E3]] {sea.axiom = "nonneg"} loc("apply.nonneg.0.implication"(
// CHECK-NOT: sea.assert
// CHECK: sea.halt

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
sea.lemma @exp_pos axiom requires {
^bb0(%x: f32):
  %ok = sea.fp.cmp ord, %x, %x : f32
  sea.yield %ok
} ensures {
^bb0(%x: f32):
  %e = sea.fp.exp to_nearest_even %x : f32
  %z = sea.const 0.0 : f32
  %ok = sea.fp.cmp ogt, %e, %z : f32
  sea.yield %ok
}
sea.lemma @ge_one axiom requires {
^bb0(%x: f32):
  %ok = sea.fp.cmp ord, %x, %x : f32
  sea.yield %ok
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
sea.lemma @nonneg axiom requires {
^bb0(%x: f32):
  %ok = sea.const true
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
  %c = sea.nondet "c" [1] : i1
  sea.cond_br %c, ^apply, ^done
^apply:
  sea.apply @exp_pos(%x : f32)
  sea.apply @ge_one(%x : f32)
  sea.br ^done
^done:
  sea.apply @nonneg(%x : f32)
  sea.halt
}
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
