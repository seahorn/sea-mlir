// RUN: sea-opt %s | sea-opt | FileCheck %s

// A sea.func without a body is a declaration (docs/design/PureFunctions.md,
// "Declarations"): a private signature that --link resolves; calls of it
// verify like calls of a definition.

// CHECK: sea.func private @spec(i32, i32) -> i1
// CHECK: sea.call @spec
sea.func private @spec(i32, i32) -> i1

sea.program @p {
  %a = sea.nondet "a" [1] : i32
  %b = sea.const 5 : i32
  %c = sea.call @spec(%a, %b) : (i32, i32) -> i1
  sea.assert %c
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
