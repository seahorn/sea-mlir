// RUN: sea-opt %s --sea-lower-lemmas --mlir-print-debuginfo --mlir-print-local-scope | FileCheck %s
// RUN: sea-run %s --program=main --input=0=3 | FileCheck %s --check-prefix=INTERP

// sea-lower-lemmas copies a lemma's engine onto every assert of its
// obligation branch (sea.lemma_engine, docs/design/LemmaJobs.md, section
// 5), next to sea.lemma; the program's own asserts, an application's
// requires among them, carry none. sea-run ignores the engine: the
// application is checked as for any lemma.

// CHECK-LABEL: sea.program @main
// CHECK: sea.assert %{{.*}} loc("apply.k.0.requires"(
// CHECK: sea.assert %{{.*}} loc("own")
// CHECK: sea.assert %{{.*}} {sea.lemma = "k", sea.lemma_engine = "bitwuzla"} loc("lemma.k.mid")
// CHECK: sea.assert %{{.*}} {sea.lemma = "k", sea.lemma_engine = "bitwuzla"} loc("lemma.k.ensures"(
// CHECK-NOT: sea.lemma_engine

// INTERP: status: halted

sea.lemma @k engine "bitwuzla" requires {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: i8):
  %t = sea.const 1 : i1
  sea.assert %t loc("mid")
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %z = sea.const 0 : i8
  %ok = sea.icmp uge, %x, %z : i8
  sea.yield %ok
}

sea.program @main {
  %x = sea.nondet "x" [0] : i8
  sea.apply @k(%x : i8)
  %c = sea.const 1 : i1
  sea.assert %c loc("own")
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
