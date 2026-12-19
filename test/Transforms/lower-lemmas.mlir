// RUN: sea-opt %s --sea-lower-lemmas --mlir-print-debuginfo --mlir-print-local-scope | FileCheck %s
// RUN: sea-opt %s --sea-lower-lemmas --mlir-print-debuginfo | sea-run - --input=3=0 --input=4=1 --input=2=9 | FileCheck %s --check-prefix=EXEC
// RUN: sea-opt %s --sea-lower-lemmas --mlir-print-debuginfo | sea-run - --input=3=0 --input=4=1 --input=2=60 | FileCheck %s --check-prefix=BLOCK

// sea-lower-lemmas (docs/design/Lemmas.md, "Lowering"): an application ->
// assert of requires (apply.<L>.<k>.requires, k the application's index
// among those of L in its scope) and assume of ensures
// (apply.<L>.<k>.ensures) on the operands; per lemma an obligation branch,
// chosen by an i1 nondet `lemma.<L>` at a new entry block (sites after the
// program's largest): nondet arguments, assume of requires, the body with
// its guides named lemma.<L>.<label> and its applications lowered, and the
// ensures asserted at each end, then sea.halt. The lemmas are gone. The
// lowered program runs: input 4 (lemma.g) = 1 takes @g's obligation,
// whose requires blocks x = 60.

// CHECK-NOT: sea.lemma
// CHECK-LABEL: sea.program @main
// CHECK: sea.nondet "lemma.f" [{{[0-9]+}}] {sea.lemma_selector} : i1
// CHECK: sea.cond_br %{{.*}}, ^[[F:bb[0-9]+]], ^[[D:bb[0-9]+]]
// CHECK: ^[[D]]:
// CHECK: sea.nondet "lemma.g" [{{[0-9]+}}] {sea.lemma_selector} : i1
// CHECK: sea.cond_br %{{.*}}, ^[[G:bb[0-9]+]], ^[[MAIN:bb[0-9]+]]
// CHECK: ^[[MAIN]]:
// CHECK: sea.nondet "x" [0] : i8
// CHECK: sea.assert %{{.*}} loc("apply.g.0.requires"(
// CHECK: sea.assume %{{.*}} loc("apply.g.0.ensures"(
// CHECK: sea.halt
// CHECK: ^[[F]]:
// CHECK: sea.nondet "lemma.f.arg0" [{{[0-9]+}}] : i8
// CHECK: sea.assume %{{.*}} loc("lemma.f.requires"(
// CHECK: sea.assert %{{.*}} {sea.lemma = "f", sea.lemma_z3_params = ["smt.bv.solver=2"]} loc("lemma.f.assert0"(
// CHECK: sea.assert %{{.*}} {sea.lemma = "f", sea.lemma_z3_params = ["smt.bv.solver=2"]} loc("lemma.f.ensures"(
// CHECK-NEXT: sea.halt
// CHECK: ^[[G]]:
// CHECK: sea.nondet "lemma.g.arg0" [{{[0-9]+}}] : i8
// CHECK: sea.assert %{{.*}} {sea.lemma = "g"} loc("lemma.g.apply.f.0.requires"(
// CHECK: sea.assume %{{.*}} loc("lemma.g.apply.f.0.ensures"(
// CHECK: sea.cond_br
// CHECK: sea.assert %{{.*}} {sea.lemma = "g"} loc("lemma.g.pos"
// CHECK: sea.assert %{{.*}} {sea.lemma = "g"} loc("lemma.g.ensures"(
// CHECK: sea.halt
// CHECK: sea.assert %{{.*}} {sea.lemma = "g"} loc("lemma.g.ensures"(
// CHECK: sea.halt
// CHECK-NOT: sea.apply

// EXEC: status: halted
// BLOCK: status: assume-blocked
// BLOCK: at: loc("lemma.g.requires"

sea.lemma @f z3_params ["smt.bv.solver=2"] requires {
^bb0(%x: i8):
  %c = sea.const 100 : i8
  %ok = sea.icmp ult, %x, %c : i8
  sea.yield %ok
} body {
^bb0(%x: i8):
  %c = sea.const 100 : i8
  %ok = sea.icmp ult, %x, %c : i8
  sea.assert %ok
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %c = sea.const 200 : i8
  %ok = sea.icmp ult, %x, %c : i8
  sea.yield %ok
}

sea.lemma @g requires {
^bb0(%x: i8):
  %c = sea.const 50 : i8
  %ok = sea.icmp ult, %x, %c : i8
  sea.yield %ok
} body {
^bb0(%x: i8):
  sea.apply @f(%x : i8)
  %z = sea.const 0 : i8
  %p = sea.icmp ugt, %x, %z : i8
  sea.cond_br %p, ^pos, ^zero
^pos:
  sea.assert %p loc("pos")
  sea.lemma.end
^zero:
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %c = sea.const 200 : i8
  %ok = sea.icmp ult, %x, %c : i8
  sea.yield %ok
}

sea.program @main {
  %x = sea.nondet "x" [0] : i8
  sea.apply @g(%x : i8)
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
