// RUN: sea-opt %s -split-input-file -verify-diagnostics

sea.program @bad_offset {
  %c8 = sea.const 8 : i64
  %o = sea.const 3 : i64
  %p = sea.alloca %c8 align 1 [0] : i64 -> !sea.ptr<64>
  // expected-error@+1 {{the offset must have the base's width + 1 bits}}
  %k = sea.shadow.key %p, %o : !sea.ptr<64>, i64 -> !sea.key<64>
  sea.halt
}

// -----

sea.program @bad_width {
  %c8 = sea.const 8 : i64
  %o = sea.const 3 : i65
  %p = sea.alloca %c8 align 1 [0] : i64 -> !sea.ptr<64>
  // expected-error@+1 {{the key's width must be the base's width}}
  %k = sea.shadow.key %p, %o : !sea.ptr<64>, i65 -> !sea.key<32>
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
