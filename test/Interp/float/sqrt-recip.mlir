// RUN: sea-opt %s | sea-opt | FileCheck %s --check-prefix=RT
// RUN: sea-run --program=ops --input=0=0x40000000,1=0x80000000,2=0xC0800000,3=0x7F800000,4=0x00000001,5=0x40400000,6=0xFF800000,7=0x40800000 %s | FileCheck %s
// RUN: sea-run --program=formats --input=0=0x4000000000000000,1=0x4000,2=0x4000 %s | FileCheck %s --check-prefix=FMT
// RUN: sea-opt --sccp %s | FileCheck %s --check-prefix=FOLD
// RUN: sea-vc --program=nonneg %s | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc --program=recip %s | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc --program=square_bad %s | FileCheck %s --check-prefix=SAT
// RUN: %if bitwuzla %{ sea-vc --solver=bitwuzla --program=nonneg %s | FileCheck %s --check-prefix=UNSAT %}
// RUN: sea-vc --program=ledger %s | FileCheck %s --check-prefix=LEDGER

// sea.fp.sqrt and sea.fp.reciprocal (docs/design/FpMath.md): correctly
// rounded under the op's mode, IEEE special values. Values derived with
// z3 5.5.0 (fp.sqrt, fp.div of 1.0).

// RT-DAG: sea.fp.sqrt to_nearest_even %{{.*}} : f32
// RT-DAG: sea.fp.sqrt upward %{{.*}} : f32
// RT-DAG: sea.fp.reciprocal toward_zero %{{.*}} : f32

// sqrt(2): to nearest 0x3fb504f3, upward 0x3fb504f4; sqrt(-0) = -0;
// sqrt(-4) = NaN; sqrt(+inf) = +inf; sqrt(4) = 2 exactly; sqrt of the
// smallest subnormal 0x1a3504f3 (to nearest and toward zero)
// CHECK-DAG: print: sqrt2.rne = {{.*}} : f32 (0x3fb504f3)
// CHECK-DAG: print: sqrt2.rtp = {{.*}} : f32 (0x3fb504f4)
// CHECK-DAG: print: sqrt.nz = -0 : f32 (0x80000000)
// CHECK-DAG: print: sqrt.neg = nan : f32 (0x7fc00000)
// CHECK-DAG: print: sqrt.inf = inf : f32 (0x7f800000)
// CHECK-DAG: print: sqrt4 = 2 : f32 (0x40000000)
// CHECK-DAG: print: sqrt.sub.rne = {{.*}} : f32 (0x1a3504f3)
// CHECK-DAG: print: sqrt.sub.rtz = {{.*}} : f32 (0x1a3504f3)
// 1 / 3: to nearest 0x3eaaaaab, toward zero 0x3eaaaaaa; 1 / -0 = -inf;
// 1 / -inf = -0; 1 / the smallest subnormal overflows: +inf to nearest,
// the largest finite toward zero
// CHECK-DAG: print: third.rne = {{.*}} : f32 (0x3eaaaaab)
// CHECK-DAG: print: third.rtz = {{.*}} : f32 (0x3eaaaaaa)
// CHECK-DAG: print: recip.nz = -inf : f32 (0xff800000)
// CHECK-DAG: print: recip.ninf = -0 : f32 (0x80000000)
// CHECK-DAG: print: recip.sub.rne = inf : f32 (0x7f800000)
// CHECK-DAG: print: recip.sub.rtz = {{.*}} : f32 (0x7f7fffff)

// sqrt(2) in f64, f16, bf16
// FMT-DAG: print: f64 = {{.*}} : f64 (0x3ff6a09e667f3bcd)
// FMT-DAG: print: f16 = {{.*}} : f16 (0x3da8)
// FMT-DAG: print: bf16 = {{.*}} : bf16 (0x3fb5)

// constants fold, a NaN result does not
// FOLD-LABEL: sea.program @folds
// FOLD-DAG: %[[S:.*]] = sea.const 2.000000e+00 : f32
// FOLD-DAG: %[[R:.*]] = sea.const 2.500000e-01 : f32
// FOLD-DAG: %[[N:.*]] = sea.fp.sqrt to_nearest_even
// FOLD: sea.print "s" %[[S]] : f32
// FOLD-NEXT: sea.print "r" %[[R]] : f32
// FOLD-NEXT: sea.print "n" %[[N]] : f32

// UNSAT: result: unsat
// SAT: validate: {{.*}} mismatches=0
// SAT: result: sat
// LEDGER: assume.fp-nan-bits: vc ops=2

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
sea.program @ops {
  %two = sea.nondet "two" [0] : f32
  %nz = sea.nondet "nz" [1] : f32
  %m4 = sea.nondet "m4" [2] : f32
  %inf = sea.nondet "inf" [3] : f32
  %sub = sea.nondet "sub" [4] : f32
  %three = sea.nondet "three" [5] : f32
  %ninf = sea.nondet "ninf" [6] : f32
  %four = sea.nondet "four" [7] : f32
  %s1 = sea.fp.sqrt to_nearest_even %two : f32
  sea.print "sqrt2.rne" %s1 : f32
  %s2 = sea.fp.sqrt upward %two : f32
  sea.print "sqrt2.rtp" %s2 : f32
  %s3 = sea.fp.sqrt to_nearest_even %nz : f32
  sea.print "sqrt.nz" %s3 : f32
  %s4 = sea.fp.sqrt to_nearest_even %m4 : f32
  sea.print "sqrt.neg" %s4 : f32
  %s5 = sea.fp.sqrt downward %inf : f32
  sea.print "sqrt.inf" %s5 : f32
  %s6 = sea.fp.sqrt toward_zero %four : f32
  sea.print "sqrt4" %s6 : f32
  %s7 = sea.fp.sqrt to_nearest_even %sub : f32
  sea.print "sqrt.sub.rne" %s7 : f32
  %s8 = sea.fp.sqrt toward_zero %sub : f32
  sea.print "sqrt.sub.rtz" %s8 : f32
  %r1 = sea.fp.reciprocal to_nearest_even %three : f32
  sea.print "third.rne" %r1 : f32
  %r2 = sea.fp.reciprocal toward_zero %three : f32
  sea.print "third.rtz" %r2 : f32
  %r3 = sea.fp.reciprocal to_nearest_even %nz : f32
  sea.print "recip.nz" %r3 : f32
  %r4 = sea.fp.reciprocal to_nearest_even %ninf : f32
  sea.print "recip.ninf" %r4 : f32
  %r5 = sea.fp.reciprocal to_nearest_even %sub : f32
  sea.print "recip.sub.rne" %r5 : f32
  %r6 = sea.fp.reciprocal toward_zero %sub : f32
  sea.print "recip.sub.rtz" %r6 : f32
  sea.halt
}

sea.program @formats {
  %a = sea.nondet "a" [0] : f64
  %b = sea.nondet "b" [1] : f16
  %c = sea.nondet "c" [2] : bf16
  %sa = sea.fp.sqrt to_nearest_even %a : f64
  sea.print "f64" %sa : f64
  %sb = sea.fp.sqrt to_nearest_even %b : f16
  sea.print "f16" %sb : f16
  %sc = sea.fp.sqrt to_nearest_even %c : bf16
  sea.print "bf16" %sc : bf16
  sea.halt
}

sea.program @folds {
  %four = sea.const 4.0 : f32
  %m1 = sea.const -1.0 : f32
  %s = sea.fp.sqrt to_nearest_even %four : f32
  %r = sea.fp.reciprocal to_nearest_even %four : f32
  %n = sea.fp.sqrt to_nearest_even %m1 : f32
  sea.print "s" %s : f32
  sea.print "r" %r : f32
  sea.print "n" %n : f32
  sea.halt
}

// sqrt(x) is never below 0 (f16)
sea.program @nonneg {
  %x = sea.nondet "x" [0] : f16
  %s = sea.fp.sqrt to_nearest_even %x : f16
  %z = sea.const 0.0 : f16
  %lt = sea.fp.cmp olt, %s, %z : f16
  %t = sea.const 1 : i1
  %ok = sea.xor %lt, %t : i1
  sea.assert %ok
  sea.halt
}

// reciprocal(x) is 1 / x bit for bit, under a directed mode
sea.program @recip {
  %x = sea.nondet "x" [0] : f32
  %one = sea.const 1.0 : f32
  %r = sea.fp.reciprocal downward %x : f32
  %q = sea.fp.div downward %one, %x : f32
  %br = sea.bitcast %r : f32 to i32
  %bq = sea.bitcast %q : f32 to i32
  %eq = sea.icmp eq, %br, %bq : i32
  sea.assert %eq
  sea.halt
}

// sqrt(x) * sqrt(x) == x is false (f16)
sea.program @square_bad {
  %x = sea.nondet "x" [0] : f16
  %s = sea.fp.sqrt to_nearest_even %x : f16
  %p = sea.fp.mul to_nearest_even %s, %s : f16
  %eq = sea.fp.cmp oeq, %p, %x : f16
  sea.assert %eq
  sea.halt
}

// sqrt and reciprocal count in assume.fp-nan-bits
sea.program @ledger {
  %x = sea.nondet "x" [0] : f32
  %s = sea.fp.sqrt to_nearest_even %x : f32
  %r = sea.fp.reciprocal to_nearest_even %s : f32
  %eq = sea.fp.cmp oeq, %r, %x : f32
  sea.assert %eq
  sea.halt
}
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
