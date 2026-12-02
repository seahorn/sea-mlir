// RUN: sea-opt %s -split-input-file -verify-diagnostics

// (site, context) is unique in a program.
sea.program @dup_ctx {
  // expected-note@+1 {{previous use here}}
  %a = sea.nondet "nd" [1] ctx [2, 0] : i32
  %b = sea.nondet "nd" [1] ctx [2, 1] : i32
  %c = sea.nondet "nd" [1] : i32
  // expected-error@+1 {{duplicate nondet site 1 ctx [2, 0]}}
  %d = sea.nondet "nd" [1] ctx [2, 0] : i32
  sea.halt
}

// -----

// across op kinds too
sea.program @dup_ctx_kinds {
  %n = sea.const 4 : i64
  // expected-note@+1 {{previous use here}}
  %a = sea.alloca %n align 4 [3] ctx [0] : i64 -> !sea.ptr<64>
  // expected-error@+1 {{duplicate nondet site 3 ctx [0]}}
  %b = sea.nondet "nd" [3] ctx [0] : i32
  sea.halt
}

// -----

sea.program @empty_ctx {
  // expected-error@+1 {{context must not be empty}}
  %a = sea.nondet "nd" [1] ctx [] : i32
  sea.halt
}

// -----

sea.program @negative_ctx {
  // expected-error@+1 {{context entries must be non-negative}}
  %a = sea.nondet "nd" [1] ctx [-1] : i32
  sea.halt
}

// -----

sea.program @not_integer_ctx {
  // expected-error@+1 {{context entries must be non-negative i64}}
  %a = "sea.nondet"() {callee = "nd", site = 1 : i64, ctx = ["x"]} : () -> i32
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
