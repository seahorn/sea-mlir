// RUN: sea-vc %s --program=add_assoc | FileCheck %s
// RUN: sea-vc %s --program=sub_zero | FileCheck %s
// RUN: sea-vc %s --program=mul_assoc | FileCheck %s
// RUN: sea-vc %s --program=fma_unfused | FileCheck %s
// RUN: sea-vc %s --program=convert_round | FileCheck %s
// RUN: sea-vc %s --program=from_si_round | FileCheck %s
// RUN: sea-vc %s --program=to_ui_to_si | FileCheck %s
// RUN: %if bitwuzla %{ sea-vc %s --program=add_assoc --solver=bitwuzla | FileCheck %s %}
// RUN: %if bitwuzla %{ sea-vc %s --program=sub_zero --solver=bitwuzla | FileCheck %s %}
// RUN: %if bitwuzla %{ sea-vc %s --program=fma_unfused --solver=bitwuzla | FileCheck %s %}
// RUN: %if bitwuzla %{ sea-vc %s --program=convert_round --solver=bitwuzla | FileCheck %s %}
// RUN: %if bitwuzla %{ sea-vc %s --program=from_si_round --solver=bitwuzla | FileCheck %s %}
// RUN: %if bitwuzla %{ sea-vc %s --program=to_ui_to_si --solver=bitwuzla | FileCheck %s %}
// One false IEEE fact per sea.fp op (docs/design/FloatingPoint.md, 9):
// sat under z3 (and Bitwuzla: f32 and f16 programs), and the model replays in the interpreter with every
// computed value equal to the model's (validate: mismatches=0; a mismatch
// is exit 2).
// CHECK: replay: assert-failed
// CHECK: validate: checked={{[1-9][0-9]*}} mismatches=0
// CHECK: result: sat

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  // (x + y) + z == x + (y + z) for non-NaN results: false (rounding)
  sea.program @add_assoc {
    %x = sea.nondet "x" [0] : f16
    %y = sea.nondet "y" [1] : f16
    %z = sea.nondet "z" [2] : f16
    %a = sea.fp.add to_nearest_even %x, %y : f16
    %a2 = sea.fp.add to_nearest_even %a, %z : f16
    %b = sea.fp.add to_nearest_even %y, %z : f16
    %b2 = sea.fp.add to_nearest_even %x, %b : f16
    %eq = sea.fp.cmp oeq, %a2, %b2 : f16
    %n = sea.fp.class %a2 [nan] : f16
    %ok = sea.or %eq, %n : i1
    sea.assert %ok
    sea.halt
  }
  // x - x is +0: false (NaN for a NaN or an infinity, -0 rounding down)
  sea.program @sub_zero {
    %x = sea.nondet "x" [0] : f16
    %d = sea.fp.sub downward %x, %x : f16
    %db = sea.bitcast %d : f16 to i16
    %zero = sea.const 0 : i16
    %ok = sea.icmp eq, %db, %zero : i16
    sea.assert %ok
    sea.halt
  }
  // (x * y) * z == x * (y * z) for non-NaN results: false
  sea.program @mul_assoc {
    %x = sea.nondet "x" [0] : bf16
    %y = sea.nondet "y" [1] : bf16
    %z = sea.nondet "z" [2] : bf16
    %a = sea.fp.mul toward_zero %x, %y : bf16
    %a2 = sea.fp.mul toward_zero %a, %z : bf16
    %b = sea.fp.mul toward_zero %y, %z : bf16
    %b2 = sea.fp.mul toward_zero %x, %b : bf16
    %eq = sea.fp.cmp oeq, %a2, %b2 : bf16
    %n = sea.fp.class %a2 [nan] : bf16
    %ok = sea.or %eq, %n : i1
    sea.assert %ok
    sea.halt
  }
  // fma(x, x, c) == x * x + c: false (one rounding against two)
  sea.program @fma_unfused {
    %x = sea.nondet "x" [0] : f16
    %c = sea.nondet "c" [1] : f16
    %f = sea.fp.fma to_nearest_even %x, %x, %c : f16
    %m = sea.fp.mul to_nearest_even %x, %x : f16
    %s = sea.fp.add to_nearest_even %m, %c : f16
    %fb = sea.bitcast %f : f16 to i16
    %sb = sea.bitcast %s : f16 to i16
    %ok = sea.icmp eq, %fb, %sb : i16
    sea.assert %ok
    sea.halt
  }
  // f32 -> f16 -> f32 keeps every finite value: false (f16 rounds)
  sea.program @convert_round {
    %x = sea.nondet "x" [0] : f32
    %h = sea.fp.convert to_nearest_even %x : f32 to f16
    %w = sea.fp.convert to_nearest_even %h : f16 to f32
    %eq = sea.fp.cmp oeq, %x, %w : f32
    %fin = sea.fp.class %x [finite] : f32
    %t = sea.const true
    %ok = sea.select %fin, %eq, %t : i1
    sea.assert %ok
    sea.halt
  }
  // i32 -> f16 -> i32 is the identity: false (f16 has 11 bits)
  sea.program @from_si_round {
    %i = sea.nondet "i" [0] : i32
    %f = sea.fp.from_si to_nearest_even %i : i32 to f16
    %j = sea.fp.to_si toward_zero %f saturating : f16 to i32
    %ok = sea.icmp eq, %i, %j : i32
    sea.assert %ok
    sea.halt
  }
  // to_ui equals to_si: false (a negative value, or one above the signed
  // maximum)
  sea.program @to_ui_to_si {
    %x = sea.nondet "x" [0] : f16
    %u = sea.fp.to_ui toward_zero %x saturating : f16 to i8
    %s = sea.fp.to_si toward_zero %x saturating : f16 to i8
    %ok = sea.icmp eq, %u, %s : i8
    sea.assert %ok
    sea.halt
  }
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
