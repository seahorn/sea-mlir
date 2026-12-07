// RUN: not sea-opt %s --sea-recover-asserts 2>&1 | FileCheck %s

// Not SeaHorn's error slice (two error blocks): refused, not guessed.
// CHECK: recover-asserts.form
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

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
