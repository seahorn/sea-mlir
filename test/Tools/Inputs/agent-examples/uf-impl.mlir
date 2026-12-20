// a body for the sea.uf @g of test/Docs/Inputs/uf-syntax.mlir: g(a, b) = b,
// which meets both of its axioms
sea.func @g(%a: i32, %b: i32) -> i32 {
  sea.return %b : i32
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
