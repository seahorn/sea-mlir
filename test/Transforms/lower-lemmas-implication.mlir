// RUN: sea-opt %s --sea-lower-lemmas=mode=assume-implication --mlir-print-debuginfo --mlir-print-local-scope | FileCheck %s
// RUN: not sea-opt %s --sea-lower-lemmas=mode=other 2>&1 | FileCheck %s --check-prefix=MODE

// sea-lower-lemmas mode=assume-implication (docs/design/Lemmas.md, "Jobs
// that drop the program's asserts"): an application -> one assume of
// `(requires xor 1) or ensures` on the operands, named
// apply.<L>.<k>.implication (k: its index among L's applications, as
// the default mode numbers them); no assert, no obligation branch, no new entry
// block; the program names the lemmas (sea.lemmas), whose obligations are
// left to the program's own run.

// CHECK-NOT: sea.lemma @
// CHECK-LABEL: sea.program @main attributes {sea.lemmas = ["f"]}
// CHECK-NEXT: %[[X:.*]] = sea.nondet "x" [0] : i8
// CHECK: %[[R:.*]] = sea.icmp ult, %[[X]], %{{.*}} : i8
// CHECK: %[[E:.*]] = sea.icmp ult, %{{.*}}, %{{.*}} : i8
// CHECK: %[[T:.*]] = sea.const true
// CHECK: %[[NR:.*]] = sea.xor %[[R]], %[[T]] : i1
// CHECK: %[[IMP:.*]] = sea.or %[[NR]], %[[E]] : i1
// CHECK: sea.assume %[[IMP]] loc("apply.f.0.implication"(
// CHECK: sea.assume %{{.*}} loc("apply.f.1.implication"(
// CHECK-NOT: sea.assert
// CHECK-NOT: sea.nondet
// CHECK-NOT: sea.cond_br
// CHECK: sea.halt
// MODE: sea-lower-lemmas: mode must be obligations or assume-implication, not 'other' [lemma.option]

sea.lemma @f requires {
^bb0(%x: i8):
  %c8 = sea.const 8 : i8
  %ok = sea.icmp ult, %x, %c8 : i8
  sea.yield %ok
} body {
^bb0(%x: i8):
  %c8 = sea.const 8 : i8
  %ok = sea.icmp ult, %x, %c8 : i8
  sea.assert %ok loc("guide")
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %c2 = sea.const 2 : i8
  %d = sea.mul %x, %c2 : i8
  %c16 = sea.const 16 : i8
  %ok = sea.icmp ult, %d, %c16 : i8
  sea.yield %ok
}

sea.program @main {
  %x = sea.nondet "x" [0] : i8
  sea.apply @f(%x : i8)
  %y = sea.nondet "y" [1] : i8
  sea.apply @f(%y : i8)
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
