// RUN: sea-opt %s --sccp --canonicalize | FileCheck %s
// RUN: sea-opt %s --sccp --canonicalize | FileCheck %s --check-prefix=NOFP
// Folders of the conversions (docs/design/FloatingPoint.md, 7.2): constant
// operands fold through evalPureOp (APFloat under the op's mode); a convert
// whose result is a NaN does not fold, nor does a to_si / to_ui without
// `saturating` that saturates (a NaN, an infinity, a value out of range):
// the op stays for sea-run's warning and the ledger. With `saturating` the
// saturated value folds. Values derived with z3 5.5.0. Each result is
// printed by name.

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  // CHECK-LABEL: sea.program @folds
  // NOFP-LABEL: sea.program @folds
  // NOFP-NOT: sea.fp.
  // NOFP: sea.halt
  sea.program @folds {
    // f32 65520 to f16: a tie between 65504 and 65536 (out of range): +inf
    // (0x7c00) to nearest, 65504 (0x7bff) toward zero; neither is a NaN
    // CHECK-DAG: sea.const 31744 : i16
    // CHECK-DAG: sea.const 31743 : i16
    %h = sea.const 65520.0 : f32
    %h0 = sea.fp.convert to_nearest_even %h : f32 to f16
    %h1 = sea.fp.convert toward_zero %h : f32 to f16
    %h0i = sea.bitcast %h0 : f16 to i16
    %h1i = sea.bitcast %h1 : f16 to i16
    sea.print "h0" %h0i : i16
    sea.print "h1" %h1i : i16
    // 2^30 + 2^22 + 1 to bf16 rounds once: 0x4e81 (20097); through f32 it
    // rounds twice: 0x4e80 (20096) (FloatingPoint.md, 2.6 item 9)
    // CHECK-DAG: sea.const 20097 : i16
    // CHECK-DAG: sea.const 20096 : i16
    %n = sea.const 1077936129 : i32
    %d = sea.fp.from_si to_nearest_even %n : i32 to bf16
    %f = sea.fp.from_si to_nearest_even %n : i32 to f32
    %t = sea.fp.convert to_nearest_even %f : f32 to bf16
    %di = sea.bitcast %d : bf16 to i16
    %ti = sea.bitcast %t : bf16 to i16
    sea.print "direct" %di : i16
    sea.print "twice" %ti : i16
    // i1 true is -1 signed (0xbc00, printed as -17408), 1 unsigned (0x3c00)
    // CHECK-DAG: sea.const -17408 : i16
    // CHECK-DAG: sea.const 15360 : i16
    %true = sea.const true
    %m1 = sea.fp.from_si upward %true : i1 to f16
    %p1 = sea.fp.from_ui upward %true : i1 to f16
    %m1i = sea.bitcast %m1 : f16 to i16
    %p1i = sea.bitcast %p1 : f16 to i16
    sea.print "m1" %m1i : i16
    sea.print "p1" %p1i : i16
    // 2.5 to i8: 2 to nearest even, 3 to nearest away
    // CHECK-DAG: sea.const 2 : i8
    // CHECK-DAG: sea.const 3 : i8
    %x = sea.const 2.5 : f32
    %x0 = sea.fp.to_si to_nearest_even %x : f32 to i8
    %x1 = sea.fp.to_si to_nearest_away %x : f32 to i8
    sea.print "x0" %x0 : i8
    sea.print "x1" %x1 : i8
    // -0.4 toward zero is -0, in the range of an unsigned integer: 0
    // CHECK-DAG: sea.const 0 : i16
    %y = sea.const -0.4 : f32
    %y0 = sea.fp.to_ui toward_zero %y : f32 to i16
    sea.print "y0" %y0 : i16
    // saturating: the saturated values fold (3e9 to i32: the maximum;
    // -inf f16 to i32: the minimum; NaN: 0)
    // CHECK-DAG: sea.const 2147483647 : i32
    // CHECK-DAG: sea.const -2147483648 : i32
    // CHECK-DAG: sea.const 0 : i64
    %big = sea.const 3.0e9 : f32
    %ninf = sea.const 0xFC00 : f16
    %nan = sea.const 0x7FC00001 : f32
    %s0 = sea.fp.to_si toward_zero %big saturating : f32 to i32
    %s1 = sea.fp.to_si toward_zero %ninf saturating : f16 to i32
    %s2 = sea.fp.to_ui toward_zero %nan saturating : f32 to i64
    sea.print "s0" %s0 : i32
    sea.print "s1" %s1 : i32
    sea.print "s2" %s2 : i64
    sea.halt
  }

  // CHECK-LABEL: sea.program @stays
  // CHECK: sea.fp.convert to_nearest_even %{{.*}} : f32 to f16
  // CHECK: sea.fp.to_si toward_zero %{{.*}} : f32 to i32
  // CHECK: sea.fp.to_si toward_zero %{{.*}} : f16 to i32
  // CHECK: sea.fp.to_ui toward_zero %{{.*}} : f32 to i64
  // CHECK: sea.fp.to_ui to_nearest_even %{{.*}} : f32 to i8
  // CHECK: sea.fp.to_ui to_nearest_even %{{.*}} : f32 to i8
  // CHECK: sea.halt
  sea.program @stays {
    // a NaN with a payload converts to the canonical NaN: no fold
    %nan = sea.const 0x7FC00001 : f32
    %c = sea.fp.convert to_nearest_even %nan : f32 to f16
    sea.print "c" %c : f16
    // out of range, -inf, NaN without saturating: no fold
    %big = sea.const 3.0e9 : f32
    %ninf = sea.const 0xFC00 : f16
    %s0 = sea.fp.to_si toward_zero %big : f32 to i32
    %s1 = sea.fp.to_si toward_zero %ninf : f16 to i32
    %s2 = sea.fp.to_ui toward_zero %nan : f32 to i64
    sea.print "s0" %s0 : i32
    sea.print "s1" %s1 : i32
    sea.print "s2" %s2 : i64
    // -0.6 rounds to -1 to nearest: below an unsigned range (saturates to
    // 0); 255.5 rounds to 256: above i8's (saturates to 255)
    %y = sea.const -0.6 : f32
    %z = sea.const 255.5 : f32
    %y0 = sea.fp.to_ui to_nearest_even %y : f32 to i8
    %z0 = sea.fp.to_ui to_nearest_even %z : f32 to i8
    sea.print "y0" %y0 : i8
    sea.print "z0" %z0 : i8
    sea.halt
  }
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
