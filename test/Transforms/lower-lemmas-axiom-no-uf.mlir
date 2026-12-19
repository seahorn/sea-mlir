// RUN: not sea-opt %s --sea-lower-lemmas 2>&1 | FileCheck %s
// RUN: not sea-opt %s --sea-split-lemmas='which=list manifest=-' 2>&1 | FileCheck %s

// An axiom over the program's own operations (no uninterpreted function)
// is refused: such a fact is a lemma to prove
// (docs/design/UninterpretedFunctions.md, 9.1).

// CHECK: axiom @sq mentions no uninterpreted function: a sea.uf call, or one of the math ops exp, log, rsqrt, or an op with `ulp`{{.*}}is a theorem{{.*}}[lemma.axiom-no-uf]

sea.lemma @sq axiom requires {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
} ensures {
^bb0(%x: i8):
  %m = sea.mul %x, %x : i8
  %z = sea.const 0 : i8
  %ok = sea.icmp uge, %m, %z : i8
  sea.yield %ok
}
sea.program @main {
  %x = sea.nondet "x" [0] : i8
  sea.apply @sq(%x : i8)
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
