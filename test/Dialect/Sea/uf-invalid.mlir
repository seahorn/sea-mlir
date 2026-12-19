// RUN: sea-opt %s -split-input-file -verify-diagnostics

// The verifier of `sea.uf` (docs/design/UninterpretedFunctions.md,
// section 7): a unit attribute on a body-less sea.func with at least one
// argument and one result, its symbol not starting with `sea.` and of
// letters, digits, `_ . $ -` only (it goes into key=value output). The
// signature's types are the sea.func verifier's (integers and floats).

// expected-error@+1 {{an uninterpreted function is a declaration without a body}}
sea.func @body(%x: i32) -> i32 attributes {sea.uf} {
  sea.return %x : i32
}

// -----

// expected-error@+1 {{at least one argument and exactly one result (uf.signature)}}
sea.func private @nullary() -> i32 attributes {sea.uf}

// -----

// expected-error@+1 {{at least one argument and exactly one result (uf.signature)}}
sea.func private @two(i32) -> (i32, i32) attributes {sea.uf}

// -----

// expected-error@+1 {{the prefix sea. is reserved}}
sea.func private @sea.fp.exp.f32(f32) -> f32 attributes {sea.uf}

// -----

// expected-error@+1 {{letters, digits, '_', '.', '$' and '-' only}}
sea.func private @"a|b"(i32) -> i32 attributes {sea.uf}

// -----

// expected-error@+1 {{; uf.name)}}
sea.func private @"a b"(i32) -> i32 attributes {sea.uf}

// -----

// expected-error@+1 {{; uf.name)}}
sea.func private @"f@x"(i32) -> i32 attributes {sea.uf}

// -----

// expected-error@+1 {{; uf.name)}}
sea.func private @"f,g"(i32) -> i32 attributes {sea.uf}

// -----

// expected-error@+1 {{sea.uf is a unit attribute (uf.attr)}}
sea.func private @val(i32) -> i32 attributes {sea.uf = 1 : i32}

// -----

// expected-error@+1 {{sea.uf marks a sea.func declaration only (uf.attr)}}
sea.program @prog attributes {sea.uf} {
  sea.halt
}

// -----

// pointers are refused by the sea.func verifier
// expected-error@+1 {{Pass a pointer as its integer value (sea.ptr.to_int of a !sea.ptr, sea.addr.to_int of a !sea.addr) (uf.signature)}}
sea.func private @ptr(!sea.ptr<64>) -> i32 attributes {sea.uf}

// -----

// a public declaration with sea.uf: private, and no --link advice
// expected-error@+1 {{an uninterpreted function (sea.uf), which must be private: write `sea.func private @pub` (uf.visibility)}}
sea.func @pub(i32) -> i32 attributes {sea.uf}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
