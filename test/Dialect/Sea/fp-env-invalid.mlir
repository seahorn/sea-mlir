// RUN: sea-opt %s -split-input-file -verify-diagnostics
// The FP environment (docs/design/FloatingPoint.md, section 6): a module
// attribute with the keys nan, denormal and fp_to_int, each with its one
// supported value; anything else is refused with a kind.

// expected-error@+1 {{(fp.env-key)}}
module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate", rounding = "rne"}} {
}

// -----

// expected-error@+1 {{(fp.env-unsupported)}}
module attributes {sea.fp_env = {nan = "x86", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
}

// -----

// expected-error@+1 {{(fp.env-unsupported)}}
module attributes {sea.fp_env = {nan = "canonical", denormal = "preservesign",
                                 fp_to_int = "saturate"}} {
}

// -----

// expected-error@+1 {{(fp.env-unsupported)}}
module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = 0 : i32}} {
}

// -----

// expected-error@+1 {{(fp.env-missing)}}
module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee"}} {
}

// -----

// expected-error@+1 {{(fp.env-key)}}
module attributes {sea.fp_env = "canonical"} {
}

// -----

// expected-error@+1 {{belongs on a module (fp.env-key)}}
sea.program @p attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                         fp_to_int = "saturate"}} {
  sea.halt
}

// -----

// A module whose float values are only moved needs no environment.
sea.program @moves {
  %x = sea.const 1.5 : f32
  %i = sea.bitcast %x : f32 to i32
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
