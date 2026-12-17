// RUN: sea-opt %s -split-input-file -verify-diagnostics -allow-unregistered-dialect
// Verifier and parser errors of the conversions (docs/design/FloatingPoint.md,
// 5.2, 6, 7.1): the environment is required (fp.env-missing), the float
// side is one of the three formats, the integer side an integer, convert
// is between two distinct formats, the rounding mode is required (also
// where it changes nothing).

// A conversion in a module without sea.fp_env (FpEnvDependent).
sea.program @no_env {
  %a = sea.nondet "nd" [0] : f32
  // expected-error@+1 {{(fp.env-missing)}}
  %i = sea.fp.to_si toward_zero %a saturating : f32 to i32
  sea.halt
}

// -----

module {
  sea.program @no_env_from {
    %i = sea.nondet "nd" [0] : i8
    // expected-error@+1 {{(fp.env-missing)}}
    %f = sea.fp.from_ui to_nearest_even %i : i8 to f16
    sea.halt
  }
}

// -----

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.program @same_format {
    %a = sea.nondet "nd" [0] : bf16
    // expected-error@+1 {{converts 'bf16' to itself}}
    %b = sea.fp.convert to_nearest_even %a : bf16 to bf16
    sea.halt
  }
}

// -----

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.program @f80 {
    %a = sea.nondet "nd" [0] : f32
    // expected-error@+1 {{result #0 must be 64-bit float or 32-bit float or 16-bit float or bfloat16 type, but got 'f80'}}
    %b = sea.fp.convert to_nearest_even %a : f32 to f80
    sea.halt
  }
}

// -----

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.program @from_float {
    %a = sea.nondet "nd" [0] : f16
    // expected-error@+1 {{operand #0 must be signless integer}}
    %b = "sea.fp.from_si"(%a) {roundingmode = 0 : i32} : (f16) -> f32
    sea.halt
  }
}

// -----

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.program @to_float {
    %a = sea.nondet "nd" [0] : f32
    // expected-error@+1 {{result #0 must be signless integer}}
    %b = "sea.fp.to_ui"(%a) {roundingmode = 3 : i32} : (f32) -> f16
    sea.halt
  }
}

// -----

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.program @int_input {
    %a = sea.nondet "nd" [0] : i32
    // expected-error@+1 {{operand #0 must be 64-bit float or 32-bit float or 16-bit float or bfloat16 type}}
    %b = sea.fp.to_si toward_zero %a : i32 to i32
    sea.halt
  }
}

// -----

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.program @no_mode {
    %a = sea.nondet "nd" [0] : f16
    // widening is exact, the mode is still required (D3)
    // expected-error@+1 {{enum values for attribute 'roundingmode'}}
    %b = sea.fp.convert %a : f16 to f32
    sea.halt
  }
}

// -----

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.program @generic_no_mode {
    %a = sea.nondet "nd" [0] : f32
    // expected-error@+1 {{requires attribute 'roundingmode'}}
    %b = "sea.fp.to_si"(%a) : (f32) -> i32
    sea.halt
  }
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
