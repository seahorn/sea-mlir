// RUN: sea-opt %s -split-input-file -verify-diagnostics -allow-unregistered-dialect
// Verifier and parser errors of the sea.fp ops (docs/design/FloatingPoint.md,
// 5.2, 6, 7.1): the environment is required (fp.env-missing), operand
// types are one of the three formats and agree, the rounding mode is
// required, the class mask is not empty.

// An FP op in a module without sea.fp_env (FpEnvDependent).
sea.program @no_env {
  %a = sea.nondet "nd" [0] : f32
  // expected-error@+1 {{(fp.env-missing)}}
  %s = sea.fp.add to_nearest_even %a, %a : f32
  sea.halt
}

// -----

// cmp and class depend on it too (one rule for the sea.fp family).
module {
  sea.program @no_env_cmp {
    %a = sea.nondet "nd" [0] : f16
    // expected-error@+1 {{(fp.env-missing)}}
    %c = sea.fp.class %a [nan] : f16
    sea.halt
  }
}

// -----

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.program @f80 {
    %a = "test.f80"() : () -> f80
    // expected-error@+1 {{operand #0 must be 64-bit float or 32-bit float or 16-bit float or bfloat16 type, but got 'f80'}}
    %s = sea.fp.add to_nearest_even %a, %a : f80
    sea.halt
  }
}

// -----

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.program @int_operand {
    %a = sea.nondet "nd" [0] : i32
    // expected-error@+1 {{operand #0 must be}}
    %s = sea.fp.mul upward %a, %a : i32
    sea.halt
  }
}

// -----

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.program @mixed {
    %a = sea.nondet "nd" [0] : f16
    %b = sea.nondet "nd" [1] : bf16
    // expected-error@+1 {{requires all operands to have the same type}}
    %c = "sea.fp.cmp"(%a, %b) {predicate = 4 : i64} : (f16, bf16) -> i1
    sea.halt
  }
}

// -----

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.program @mixed_fma {
    %a = sea.nondet "nd" [0] : f32
    %b = sea.nondet "nd" [1] : f16
    // expected-error@+1 {{requires the same type for all operands and results}}
    %c = "sea.fp.fma"(%a, %a, %b) {roundingmode = 0 : i32} : (f32, f32, f16) -> f32
    sea.halt
  }
}

// -----

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.program @no_mode {
    %a = sea.nondet "nd" [0] : f32
    // expected-error@+1 {{requires attribute 'roundingmode'}}
    %s = "sea.fp.add"(%a, %a) : (f32, f32) -> f32
    sea.halt
  }
}

// -----

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.program @bad_mode {
    %a = sea.nondet "nd" [0] : f32
    // expected-error@+1 {{enum values for attribute 'roundingmode' [to_nearest_even, downward, upward, toward_zero, to_nearest_away]}}
    %s = sea.fp.add dynamic %a, %a : f32
    sea.halt
  }
}

// -----

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.program @bad_predicate {
    %a = sea.nondet "nd" [0] : f32
    // expected-error@+1 {{enum values for attribute 'predicate' [false, oeq, ogt, oge, olt, ole, one, ord, ueq, ugt, uge, ult, ule, une, uno, true]}}
    %c = sea.fp.cmp lt, %a, %a : f32
    sea.halt
  }
}

// -----

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.program @empty_mask {
    %a = sea.nondet "nd" [0] : f32
    // expected-error@+1 {{needs at least one class}}
    %c = sea.fp.class %a [] : f32
    sea.halt
  }
}

// -----

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.program @wide_mask {
    %a = sea.nondet "nd" [0] : f32
    // expected-error@+1 {{mask has bits above the 10 classes}}
    %c = "sea.fp.class"(%a) {mask = 1024 : i32} : (f32) -> i1
    sea.halt
  }
}

// -----

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.program @bad_class {
    %a = sea.nondet "nd" [0] : f32
    // expected-error@+1 {{unknown floating-point class 'denormal'}}
    %c = sea.fp.class %a [nan, denormal] : f32
    sea.halt
  }
}

// -----

// sea.fp.exp is correctly rounded to nearest even only (D24).
module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.program @exp_mode {
    %a = sea.nondet "nd" [0] : f32
    // expected-error@+1 {{rounding mode upward is not supported: sea.fp.exp is correctly rounded to nearest even only (docs/design/FloatingPoint.md, D24) (fp.exp-rounding-mode)}}
    %e = sea.fp.exp upward %a : f32
    sea.halt
  }
}

// -----

// sea.fp.log and sea.fp.rsqrt are correctly rounded to nearest even only
// (docs/design/FpMath.md, M6).
module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.program @log_mode {
    %a = sea.nondet "nd" [0] : f32
    // expected-error@+1 {{rounding mode toward_zero is not supported: sea.fp.log is correctly rounded to nearest even only (docs/design/FpMath.md, M6) (fp.log-rounding-mode)}}
    %e = sea.fp.log toward_zero %a : f32
    sea.halt
  }
}

// -----

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.program @rsqrt_mode {
    %a = sea.nondet "nd" [0] : f64
    // expected-error@+1 {{(fp.rsqrt-rounding-mode)}}
    %e = sea.fp.rsqrt downward %a : f64
    sea.halt
  }
}

// -----

// a declared bound is 1 <= n < 2^31 (docs/design/FpMath.md, M15)
module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.program @ulp_zero {
    %a = sea.nondet "nd" [0] : f32
    // expected-error@+1 {{ulp = 0 is not a bound: 1 <= n < 2^31 (omit the attribute for the correctly rounded op; docs/design/FpMath.md, M15) (fp.ulp)}}
    %e = sea.fp.sqrt upward %a ulp 0 : f32
    sea.halt
  }
}

// -----

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.program @ulp_large {
    %a = sea.nondet "nd" [0] : f32
    // expected-error@+1 {{(fp.ulp)}}
    %e = sea.fp.exp to_nearest_even %a ulp 2147483648 : f32
    sea.halt
  }
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
