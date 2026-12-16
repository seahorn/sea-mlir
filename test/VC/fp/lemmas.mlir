// RUN: sea-vc %s --program=add_mul | FileCheck %s
// RUN: sea-vc %s --program=sub | FileCheck %s
// RUN: sea-vc %s --program=fma | FileCheck %s
// RUN: sea-vc %s --program=convert | FileCheck %s
// RUN: sea-vc %s --program=from_to_si | FileCheck %s
// RUN: sea-vc %s --program=from_to_ui | FileCheck %s
// RUN: sea-vc %s --program=to_si_sat | FileCheck %s
// RUN: sea-vc %s --program=to_ui_neg | FileCheck %s
// RUN: sea-vc %s --program=cmp_class | FileCheck %s
// RUN: sea-vc %s --program=nan_add_f32 | FileCheck %s
// RUN: sea-vc %s --program=nan_convert_f16 | FileCheck %s
// RUN: sea-vc %s --program=nan_add_bf16 | FileCheck %s
// RUN: sea-vc %s --program=from_to_ui_f16 | FileCheck %s
// The same lemmas under Bitwuzla, f32 and f16 (bf16 is refused there:
// bitwuzla-bf16.mlir).
// RUN: %if bitwuzla %{ sea-vc %s --program=add_mul --solver=bitwuzla | FileCheck %s %}
// RUN: %if bitwuzla %{ sea-vc %s --program=sub --solver=bitwuzla | FileCheck %s %}
// RUN: %if bitwuzla %{ sea-vc %s --program=fma --solver=bitwuzla | FileCheck %s %}
// RUN: %if bitwuzla %{ sea-vc %s --program=convert --solver=bitwuzla | FileCheck %s %}
// RUN: %if bitwuzla %{ sea-vc %s --program=from_to_si --solver=bitwuzla | FileCheck %s %}
// RUN: %if bitwuzla %{ sea-vc %s --program=from_to_ui_f16 --solver=bitwuzla | FileCheck %s %}
// RUN: %if bitwuzla %{ sea-vc %s --program=to_si_sat --solver=bitwuzla | FileCheck %s %}
// RUN: %if bitwuzla %{ sea-vc %s --program=to_ui_neg --solver=bitwuzla | FileCheck %s %}
// RUN: %if bitwuzla %{ sea-vc %s --program=nan_add_f32 --solver=bitwuzla | FileCheck %s %}
// RUN: %if bitwuzla %{ sea-vc %s --program=nan_convert_f16 --solver=bitwuzla | FileCheck %s %}
// One small lemma per sea.fp op (docs/design/FloatingPoint.md, 9): a
// true IEEE fact, its query unsat under z3 (and Bitwuzla, whose fresh bits
// of each result need their side constraint for unsat). Float results are compared as
// bits, so a NaN result is the environment's canonical one on both sides.
// CHECK: result: unsat

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  // x + x == x * 2 (exact doubling, rounded once; NaN and infinities too)
  sea.program @add_mul {
    %x = sea.nondet "x" [0] : f16
    %two = sea.const 2.0 : f16
    %s = sea.fp.add upward %x, %x : f16
    %m = sea.fp.mul upward %x, %two : f16
    %sb = sea.bitcast %s : f16 to i16
    %mb = sea.bitcast %m : f16 to i16
    %ok = sea.icmp eq, %sb, %mb : i16
    sea.assert %ok
    sea.halt
  }
  // x - y == x + (-y), the negation a flip of the sign bit
  sea.program @sub {
    %x = sea.nondet "x" [0] : f16
    %y = sea.nondet "y" [1] : f16
    %d = sea.fp.sub downward %x, %y : f16
    %yb = sea.bitcast %y : f16 to i16
    %sign = sea.const 0x8000 : i16
    %nyb = sea.xor %yb, %sign : i16
    %ny = sea.bitcast %nyb : i16 to f16
    %s = sea.fp.add downward %x, %ny : f16
    %db = sea.bitcast %d : f16 to i16
    %sb = sea.bitcast %s : f16 to i16
    %ok = sea.icmp eq, %db, %sb : i16
    sea.assert %ok
    sea.halt
  }
  // fma(x, 2, x) == x * 3: both the exact 3x rounded once
  sea.program @fma {
    %x = sea.nondet "x" [0] : f16
    %two = sea.const 2.0 : f16
    %three = sea.const 3.0 : f16
    %f = sea.fp.fma to_nearest_away %x, %two, %x : f16
    %m = sea.fp.mul to_nearest_away %x, %three : f16
    %fb = sea.bitcast %f : f16 to i16
    %mb = sea.bitcast %m : f16 to i16
    %ok = sea.icmp eq, %fb, %mb : i16
    sea.assert %ok
    sea.halt
  }
  // f16 -> f32 -> f16 keeps every non-NaN value (widening is exact)
  sea.program @convert {
    %x = sea.nondet "x" [0] : f16
    %w = sea.fp.convert to_nearest_even %x : f16 to f32
    %n = sea.fp.convert toward_zero %w : f32 to f16
    %xb = sea.bitcast %x : f16 to i16
    %nb = sea.bitcast %n : f16 to i16
    %same = sea.icmp eq, %xb, %nb : i16
    %nan = sea.fp.class %x [nan] : f16
    %ok = sea.or %same, %nan : i1
    sea.assert %ok
    sea.halt
  }
  // i8 -> f32 -> i8 is the identity (every i8 is exact in f32)
  sea.program @from_to_si {
    %i = sea.nondet "i" [0] : i8
    %f = sea.fp.from_si downward %i : i8 to f32
    %j = sea.fp.to_si toward_zero %f : f32 to i8
    %ok = sea.icmp eq, %i, %j : i8
    sea.assert %ok
    sea.halt
  }
  // u8 -> bf16 rounds to 8 bits of precision; back by the same mode
  // toward zero it is at most the input
  sea.program @from_to_ui {
    %i = sea.nondet "i" [0] : i8
    %f = sea.fp.from_ui toward_zero %i : i8 to bf16
    %j = sea.fp.to_ui toward_zero %f : bf16 to i8
    %ok = sea.icmp ule, %j, %i : i8
    sea.assert %ok
    sea.halt
  }
  // u8 -> f16 is exact (11 bits of precision), so back toward zero it is
  // the input
  sea.program @from_to_ui_f16 {
    %i = sea.nondet "i" [0] : i8
    %f = sea.fp.from_ui upward %i : i8 to f16
    %j = sea.fp.to_ui toward_zero %f : f16 to i8
    %ok = sea.icmp eq, %i, %j : i8
    sea.assert %ok
    sea.halt
  }
  // saturation: f32 at least 200 gives 127 in i8, a NaN gives 0; f16 -inf
  // gives the minimum of i32 (the low bound -2^31 is -inf in f16)
  sea.program @to_si_sat {
    %x = sea.nondet "x" [0] : f32
    %h = sea.nondet "h" [1] : f16
    %k = sea.const 200.0 : f32
    %big = sea.fp.cmp oge, %x, %k : f32
    %nan = sea.fp.class %x [nan] : f32
    %ninf = sea.fp.class %h [ninf] : f16
    %r = sea.fp.to_si to_nearest_even %x saturating : f32 to i8
    %q = sea.fp.to_si toward_zero %h saturating : f16 to i32
    %max = sea.const 127 : i8
    %zero = sea.const 0 : i8
    %min = sea.const -2147483648 : i32
    %is_max = sea.icmp eq, %r, %max : i8
    %is_zero = sea.icmp eq, %r, %zero : i8
    %is_min = sea.icmp eq, %q, %min : i32
    %t = sea.const true
    %c1 = sea.select %big, %is_max, %t : i1
    %c2 = sea.select %nan, %is_zero, %t : i1
    %c3 = sea.select %ninf, %is_min, %t : i1
    %c12 = sea.and %c1, %c2 : i1
    %ok = sea.and %c12, %c3 : i1
    sea.assert %ok
    sea.halt
  }
  // to_ui of a value below 0 is 0 (rounded upward, -0.5 is -0)
  sea.program @to_ui_neg {
    %x = sea.nondet "x" [0] : f16
    %zf = sea.const 0.0 : f16
    %neg = sea.fp.cmp olt, %x, %zf : f16
    %r = sea.fp.to_ui upward %x saturating : f16 to i8
    %zero = sea.const 0 : i8
    %is_zero = sea.icmp eq, %r, %zero : i8
    %t = sea.const true
    %ok = sea.select %neg, %is_zero, %t : i1
    sea.assert %ok
    sea.halt
  }
  // compares and classes (bit-vector logic): a < b excludes b <= a and
  // unordered; a finite value equals itself; any value is in one class
  sea.program @cmp_class {
    %a = sea.nondet "a" [0] : bf16
    %b = sea.nondet "b" [1] : bf16
    %lt = sea.fp.cmp olt, %a, %b : bf16
    %uge = sea.fp.cmp uge, %a, %b : bf16
    %both = sea.and %lt, %uge : i1
    %t = sea.const true
    %c1 = sea.xor %both, %t : i1
    %fin = sea.fp.class %a [finite] : bf16
    %eq = sea.fp.cmp oeq, %a, %a : bf16
    %c2 = sea.select %fin, %eq, %t : i1
    %any = sea.fp.class %b [nan, inf, finite] : bf16
    %c12 = sea.and %c1, %c2 : i1
    %ok = sea.and %c12, %any : i1
    sea.assert %ok
    sea.halt
  }
  // a NaN result has the canonical bits, whatever the model picks for the
  // inputs (each NaN input, and inf - inf): sat without the ite of the
  // encoding, which leaves fp.to_ieee_bv of a NaN unspecified
  sea.program @nan_add_f32 {
    %x = sea.nondet "x" [0] : f32
    %y = sea.nondet "y" [1] : f32
    %r = sea.fp.add to_nearest_even %x, %y : f32
    %nan = sea.fp.class %r [snan, qnan] : f32
    sea.assume %nan
    %rb = sea.bitcast %r : f32 to i32
    %c = sea.const 0x7FC00000 : i32
    %ok = sea.icmp eq, %rb, %c : i32
    sea.assert %ok
    sea.halt
  }
  sea.program @nan_convert_f16 {
    %x = sea.nondet "x" [0] : f32
    %r = sea.fp.convert to_nearest_even %x : f32 to f16
    %nan = sea.fp.class %r [snan, qnan] : f16
    sea.assume %nan
    %rb = sea.bitcast %r : f16 to i16
    %c = sea.const 0x7E00 : i16
    %ok = sea.icmp eq, %rb, %c : i16
    sea.assert %ok
    sea.halt
  }
  sea.program @nan_add_bf16 {
    %x = sea.nondet "x" [0] : bf16
    %y = sea.nondet "y" [1] : bf16
    %r = sea.fp.add to_nearest_even %x, %y : bf16
    %nan = sea.fp.class %r [snan, qnan] : bf16
    sea.assume %nan
    %rb = sea.bitcast %r : bf16 to i16
    %c = sea.const 0x7FC0 : i16
    %ok = sea.icmp eq, %rb, %c : i16
    sea.assert %ok
    sea.halt
  }
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
