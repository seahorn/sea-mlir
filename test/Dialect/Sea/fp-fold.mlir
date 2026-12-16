// RUN: sea-opt %s --sccp --canonicalize | FileCheck %s
// Folders of the sea.fp ops (docs/design/FloatingPoint.md, 7.2): constant
// operands fold through evalPureOp (APFloat under the op's mode), compares
// and classes of NaN operands included; an arithmetic op whose result is a
// NaN never folds (the op stays). Values derived with z3 5.5.0. Each result
// is observed as its bits (bitcast to an integer, xor with a nondet).

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  // CHECK-LABEL: sea.program @folds
  sea.program @folds {
    %o32 = sea.nondet "o" [0] : i32
    %o16 = sea.nondet "o" [1] : i16
    %o1 = sea.nondet "o" [2] : i1
    %big = sea.const 0x4B800000 : f32
    %one = sea.const 1.0 : f32
    // 2^24 + 1 is a tie: upward rounds to 2^24 + 2 (0x4b800001)
    // CHECK-DAG: sea.const 1266679809 : i32
    %up = sea.fp.add upward %big, %one : f32
    %upi = sea.bitcast %up : f32 to i32
    %upo = sea.xor %upi, %o32 : i32
    sea.print "up" %upo : i32
    // fused: (1 + 2^-12)^2 - (1 + 2^-11) = 2^-24 (0x33800000), rounded once
    // CHECK-DAG: sea.const 864026624 : i32
    %x = sea.const 0x3F800800 : f32
    %c = sea.const 0xBF801000 : f32
    %f = sea.fp.fma to_nearest_even %x, %x, %c : f32
    %fi = sea.bitcast %f : f32 to i32
    %fo = sea.xor %fi, %o32 : i32
    sea.print "f" %fo : i32
    // bf16 fma (FloatingPoint.md, 2.6 item 9): 0x61e9 = 25065
    // CHECK-DAG: sea.const 25065 : i16
    %ba = sea.const 0xEBC0 : bf16
    %bb = sea.const 0xB59B : bf16
    %bc = sea.const 0x0C7F : bf16
    %bf = sea.fp.fma to_nearest_even %ba, %bb, %bc : bf16
    %bfi = sea.bitcast %bf : bf16 to i16
    %bfo = sea.xor %bfi, %o16 : i16
    sea.print "bf" %bfo : i16
    // f16 overflow: 65504 * 2 is +inf (0x7c00 = 31744) under RNE, 65504
    // (0x7bff = 31743) toward zero
    // CHECK-DAG: sea.const 31744 : i16
    // CHECK-DAG: sea.const 31743 : i16
    %hm = sea.const 65504.0 : f16
    %h2 = sea.const 2.0 : f16
    %hr = sea.fp.mul to_nearest_even %hm, %h2 : f16
    %hz = sea.fp.mul toward_zero %hm, %h2 : f16
    %hri = sea.bitcast %hr : f16 to i16
    %hzi = sea.bitcast %hz : f16 to i16
    %hro = sea.xor %hri, %o16 : i16
    %hzo = sea.xor %hzi, %o16 : i16
    sea.print "hr" %hro : i16
    sea.print "hz" %hzo : i16
    // a compare with a NaN operand is unordered: olt false, ult true; its
    // value is no NaN, so it folds
    %nan = sea.const 0x7FC00001 : f32
    %lt = sea.fp.cmp olt, %nan, %one : f32
    %ult = sea.fp.cmp ult, %nan, %one : f32
    // (xor with false folds to the observer, with true stays: one xor)
    // CHECK-DAG: %[[T:.*]] = sea.const true
    // CHECK-DAG: sea.xor %[[T]], %{{.*}} : i1
    %lto = sea.xor %lt, %o1 : i1
    %ulto = sea.xor %ult, %o1 : i1
    sea.print "lt" %lto : i1
    sea.print "ult" %ulto : i1
    sea.halt
  }

  // CHECK-NOT: sea.fp.
  // CHECK-LABEL: sea.program @nan_results
  // CHECK: sea.fp.sub to_nearest_even
  // CHECK: sea.fp.add to_nearest_even
  // CHECK: sea.fp.mul to_nearest_even
  // CHECK: sea.fp.fma to_nearest_even
  // CHECK-NOT: sea.const 0x7FC
  // CHECK: sea.halt
  sea.program @nan_results {
    %inf = sea.const 0x7F800000 : f32
    %one = sea.const 1.0 : f32
    %zero = sea.const 0.0 : f32
    %qnan = sea.const 0x7FC00001 : f32
    %snan = sea.const 0x7F800001 : f32
    // invalid: inf - inf
    %a = sea.fp.sub to_nearest_even %inf, %inf : f32
    // a quiet NaN input (APFloat status OK)
    %b = sea.fp.add to_nearest_even %qnan, %one : f32
    // a signalling NaN input
    %c = sea.fp.mul to_nearest_even %snan, %one : f32
    // invalid: 0 * inf + 1
    %d = sea.fp.fma to_nearest_even %zero, %inf, %one : f32
    sea.print "a" %a : f32
    sea.print "b" %b : f32
    sea.print "c" %c : f32
    sea.print "d" %d : f32
    sea.halt
  }

  // CHECK-LABEL: sea.program @class
  // snan and nsubnormal hold (xor with true), the third test is false
  // (the observer printed as is)
  // CHECK-NOT: sea.fp.class
  // CHECK: %[[T:.*]] = sea.const true
  // CHECK-NOT: sea.fp.class
  // CHECK: %[[O:.*]] = sea.nondet "o"
  // CHECK-COUNT-2: sea.xor %[[T]], %[[O]] : i1
  // CHECK: sea.print "q" %[[O]] : i1
  sea.program @class {
    %o1 = sea.nondet "o" [0] : i1
    %snan = sea.const 0x7C01 : f16
    %sub = sea.const 0x8001 : f16
    %s = sea.fp.class %snan [snan] : f16
    %n = sea.fp.class %sub [nsubnormal] : f16
    %q = sea.fp.class %snan [qnan, inf, finite] : f16
    %so = sea.xor %s, %o1 : i1
    %no = sea.xor %n, %o1 : i1
    %qo = sea.xor %q, %o1 : i1
    sea.print "s" %so : i1
    sea.print "n" %no : i1
    sea.print "q" %qo : i1
    sea.halt
  }
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
