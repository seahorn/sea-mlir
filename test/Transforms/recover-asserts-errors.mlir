// RUN: not sea-opt %s --sea-recover-asserts --split-input-file 2>&1 | FileCheck %s

// Not SeaHorn's error slice: refused, not guessed.

// Two error blocks.
// CHECK: Error: {{.*}}not the error block{{.*}}[recover-asserts.form]
sea.program @two_errors {
  %x = sea.nondet "x" [0] : i1
  %f = sea.const 0 : i1
  sea.cond_br %x, ^a, ^b
^a:
  sea.assert %f
  sea.halt
^b:
  sea.assert %f
  sea.halt
}

// -----

// An assert of constant 0 not right before the halt.
// CHECK: Error: {{.*}}not the error block{{.*}}[recover-asserts.form]
sea.program @not_last {
  %x = sea.nondet "x" [0] : i1
  %f = sea.const 0 : i1
  sea.cond_br %x, ^a, ^b
^a:
  sea.assert %f
  sea.br ^b
^b:
  sea.halt
}

// -----

// The error block and a second sea.halt.
// CHECK: Error: {{.*}}several sea.halt{{.*}}[recover-asserts.form]
sea.program @two_halts {
  %x = sea.nondet "x" [0] : i1
  %f = sea.const 0 : i1
  sea.cond_br %x, ^a, ^b
^a:
  sea.assert %f
  sea.halt
^b:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
