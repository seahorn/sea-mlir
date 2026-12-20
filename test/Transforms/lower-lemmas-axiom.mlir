// RUN: sea-opt %s --sea-lower-lemmas --mlir-print-debuginfo --mlir-print-local-scope | FileCheck %s --check-prefixes=CHECK,OBL
// RUN: sea-opt %s --sea-lower-lemmas=mode=assume-implication --mlir-print-debuginfo --mlir-print-local-scope | FileCheck %s --check-prefixes=CHECK,IMP
// RUN: sea-opt %s --sea-split-lemmas='which=list manifest=-' -o /dev/null | FileCheck %s --check-prefix=LIST
// RUN: sea-opt %s --mlir-print-debuginfo --mlir-print-local-scope --sea-split-lemmas=which=main | FileCheck %s --check-prefix=MAIN
// RUN: not sea-opt %s --mlir-print-debuginfo --sea-split-lemmas=which=lemma.exp_nonneg 2>&1 | FileCheck %s --check-prefix=NOPART
// RUN: sea-opt %s --mlir-print-debuginfo --sea-split-lemmas=which=lemma.small -o /dev/null

// Axioms in sea-lower-lemmas (docs/design/UninterpretedFunctions.md, 9.2,
// 9.6; Lemmas.md, "Axioms"): in both modes an application of an axiom
// whose requires is the constant true is one assume of `(when xor 1) or
// ensures`, named apply.<A>.<k>.implication and marked sea.axiom = "<A>"
// (a global fact of the VC); no assert, no obligation branch; the
// program's sea.lemmas names the theorems only. A requires that is not
// the constant true: lower-lemmas-axiom-requires.mlir.

// CHECK-NOT: sea.lemma @
// OBL-LABEL: sea.program @main attributes {sea.axioms = ["exp_nonneg"], sea.lemma_obligations = ["small"], sea.lemmas = ["small"]}
// IMP-LABEL: sea.program @main attributes {sea.axioms = ["exp_nonneg"], sea.lemmas = ["small"]}
// CHECK: %[[X:.*]] = sea.nondet "x" [0] : f32
// CHECK-NOT: sea.assert
// CHECK: %[[G:.*]] = sea.fp.cmp ord
// CHECK: %[[E:.*]] = sea.fp.cmp uge
// CHECK: %[[T:.*]] = sea.const true
// CHECK: %[[NG:.*]] = sea.xor %[[G]], %[[T]] : i1
// CHECK: %[[IMP:.*]] = sea.or %[[NG]], %[[E]] : i1
// CHECK: sea.assume %[[IMP]] {sea.axiom = "exp_nonneg"} loc("apply.exp_nonneg.0.implication"(
// CHECK: sea.assume %{{.*}} {sea.axiom = "exp_nonneg"} loc("apply.exp_nonneg.1.implication"(
// OBL: sea.assert %{{.*}} loc("apply.small.0.requires"(
// IMP: sea.assume %{{.*}} loc("apply.small.0.implication"(
// OBL: lemma.small.ensures
// IMP-NOT: lemma.exp_nonneg
// OBL-NOT: lemma.exp_nonneg

// a program that applies only axioms gets the theorems' obligations as
// any program does
// OBL-LABEL: sea.program @only_axioms attributes {sea.axioms = ["exp_nonneg"], sea.lemma_obligations = ["small"], sea.lemmas = ["small"]}
// IMP-LABEL: sea.program @only_axioms attributes {sea.axioms = ["exp_nonneg"], sea.lemmas = ["small"]}
// CHECK: {sea.axiom = "exp_nonneg"} loc("apply.exp_nonneg.0.implication"(

// the manifest: the axiom has no part; its role is axiom, its check none
// LIST: "axioms": [
// LIST-NEXT: {
// LIST-NEXT: "check": "none",
// LIST-NEXT: "lemma": "exp_nonneg",
// LIST-NEXT: "role": "axiom"
// LIST: "lemmas": 1,
// LIST: "axioms": [
// LIST-NEXT: "exp_nonneg"
// LIST-NEXT: ],
// LIST: "rests_on": [
// LIST-NEXT: "lemma.small"
// LIST: "role": "main"
// LIST-NOT: "role": "lemma.exp_nonneg"
// LIST: "role": "lemma.small"

// main: the theorems' applications lowered, the theorems erased; the
// axioms and their applications kept (the part's run instantiates and
// lowers them as the module's run does: LemmaJobs.md, section 4)
// MAIN-NOT: sea.lemma @small
// MAIN: sea.lemma @exp_nonneg axiom when
// MAIN-NOT: sea.lemma @small
// MAIN-LABEL: sea.program @main attributes {sea.lemmas = ["small"]} {
// MAIN: sea.apply @exp_nonneg(
// MAIN: sea.apply @exp_nonneg(
// MAIN: loc("apply.small.0.requires"(
// MAIN-NOT: sea.axiom
// MAIN-LABEL: sea.program @only_axioms {
// MAIN: sea.apply @exp_nonneg(
// MAIN-NOT: sea.axiom

// NOPART: which=lemma.exp_nonneg: 'exp_nonneg' is an axiom, which has no obligation and so no part {{.*}}[split-lemmas.axiom]

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
sea.lemma @exp_nonneg axiom requires {
^bb0(%x: f32):
  %ok = sea.const 1 : i1
  sea.yield %ok
} when {
^bb0(%x: f32):
  %ok = sea.fp.cmp ord, %x, %x : f32
  sea.yield %ok
} ensures {
^bb0(%x: f32):
  %e = sea.fp.exp to_nearest_even %x : f32
  %z = sea.const 0.0 : f32
  %ok = sea.fp.cmp uge, %e, %z : f32
  sea.yield %ok
}
sea.lemma @small requires {
^bb0(%x: i8):
  %c8 = sea.const 8 : i8
  %ok = sea.icmp ult, %x, %c8 : i8
  sea.yield %ok
} body {
^bb0(%x: i8):
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %c9 = sea.const 9 : i8
  %ok = sea.icmp ult, %x, %c9 : i8
  sea.yield %ok
}
sea.program @main {
  %x = sea.nondet "x" [0] : f32
  sea.apply @exp_nonneg(%x : f32)
  %y = sea.nondet "y" [1] : f32
  sea.apply @exp_nonneg(%y : f32)
  %i = sea.nondet "i" [2] : i8
  sea.apply @small(%i : i8)
  sea.halt
}
sea.program @only_axioms {
  %x = sea.nondet "x" [0] : f32
  sea.apply @exp_nonneg(%x : f32)
  sea.halt
}
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
