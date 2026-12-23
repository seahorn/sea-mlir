// RUN: sea-opt %s | sea-opt | FileCheck %s --check-prefix=RT
// RUN: sea-run --program=ops --input=0=0x3F800000,1=0x40400000,2=0x80000000,3=0x00000000,4=0x7FC00001,5=0x7F800001 %s | FileCheck %s
// RUN: sea-opt --sccp %s | FileCheck %s --check-prefix=FOLD
// RUN: sea-vc --program=zeros %s | FileCheck %s --check-prefix=UNSAT
// RUN: %if yices %{ sea-vc --solver=yices --program=zeros %s | FileCheck %s --check-prefix=UNSAT %}
// RUN: sea-vc --program=div %s | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc --program=div_bad %s | FileCheck %s --check-prefix=SAT
// RUN: %if bitwuzla %{ sea-vc --solver=bitwuzla --program=div %s | FileCheck %s --check-prefix=UNSAT %}
// RUN: sea-vc --program=ledger %s | FileCheck %s --check-prefix=LEDGER
// RUN: sea-vc --program=div --smt2 %s > %t.smt2 2>/dev/null
// RUN: %z3 %t.smt2 | FileCheck %s --check-prefix=Z3

// sea.fp.div (one rounding, required mode) and IEEE 754-2019 maximum /
// minimum (a NaN operand gives the NaN) and maximumNumber / minimumNumber
// (a NaN operand loses), -0 below +0 in all four
// (docs/design/FloatingPoint.md, D23). Values derived with z3 5.5.0.

// RT-DAG: sea.fp.div to_nearest_even %{{.*}}, %{{.*}} : f32
// RT-DAG: sea.fp.maximum %{{.*}}, %{{.*}} : f32
// RT-DAG: sea.fp.minimum %{{.*}}, %{{.*}} : f32
// RT-DAG: sea.fp.maximumnum %{{.*}}, %{{.*}} : f32
// RT-DAG: sea.fp.minimumnum %{{.*}}, %{{.*}} : f32

// 1 / 3: to nearest 0x3eaaaaab, toward zero 0x3eaaaaaa; 1 / -0 = -inf;
// 0 / 0 = NaN (canonical)
// CHECK-DAG: print: third.rne = {{.*}} : f32 (0x3eaaaaab)
// CHECK-DAG: print: third.rtz = {{.*}} : f32 (0x3eaaaaaa)
// CHECK-DAG: print: inf = -inf : f32 (0xff800000)
// CHECK-DAG: print: nan = nan : f32 (0x7fc00000)
// -0 and +0, both orders
// CHECK-DAG: print: max.zeros = 0 : f32 (0x00000000)
// CHECK-DAG: print: max.zeros2 = 0 : f32 (0x00000000)
// CHECK-DAG: print: min.zeros = -0 : f32 (0x80000000)
// CHECK-DAG: print: min.zeros2 = -0 : f32 (0x80000000)
// a quiet NaN with a payload, and a signalling NaN
// CHECK-DAG: print: max.qnan = nan : f32 (0x7fc00000)
// CHECK-DAG: print: min.snan = nan : f32 (0x7fc00000)
// CHECK-DAG: print: maxnum.qnan = 3 : f32 (0x40400000)
// CHECK-DAG: print: minnum.snan = 1 : f32 (0x3f800000)
// CHECK-DAG: print: maxnum.nans = nan : f32 (0x7fc00000)
// CHECK-DAG: print: ord = 3 : f32 (0x40400000)

// constants fold, a NaN result does not
// FOLD-LABEL: sea.program @folds
// FOLD-DAG: %[[D:.*]] = sea.const 0.333333343 : f32
// FOLD-DAG: %[[Z:.*]] = sea.const -0.000000e+00 : f32
// FOLD-DAG: %[[N:.*]] = sea.fp.div to_nearest_even
// FOLD-DAG: %[[K:.*]] = sea.fp.maximum
// FOLD: sea.print "d" %[[D]] : f32
// FOLD-NEXT: sea.print "n" %[[N]] : f32
// FOLD-NEXT: sea.print "m" %[[Z]] : f32
// FOLD-NEXT: sea.print "k" %[[K]] : f32

// UNSAT: result: unsat
// Z3: {{^}}unsat
// SAT: validate: {{.*}} mismatches=0
// SAT: result: sat
// LEDGER: assume.fp-nan-bits: vc ops=5

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
sea.program @ops {
  %one = sea.nondet "one" [0] : f32
  %three = sea.nondet "three" [1] : f32
  %nz = sea.nondet "nz" [2] : f32
  %pz = sea.nondet "pz" [3] : f32
  %qn = sea.nondet "qn" [4] : f32
  %sn = sea.nondet "sn" [5] : f32
  %d1 = sea.fp.div to_nearest_even %one, %three : f32
  sea.print "third.rne" %d1 : f32
  %d2 = sea.fp.div toward_zero %one, %three : f32
  sea.print "third.rtz" %d2 : f32
  %d3 = sea.fp.div to_nearest_even %one, %nz : f32
  sea.print "inf" %d3 : f32
  %d4 = sea.fp.div to_nearest_even %pz, %nz : f32
  sea.print "nan" %d4 : f32
  %m1 = sea.fp.maximum %nz, %pz : f32
  sea.print "max.zeros" %m1 : f32
  %m2 = sea.fp.maximum %pz, %nz : f32
  sea.print "max.zeros2" %m2 : f32
  %m3 = sea.fp.minimum %nz, %pz : f32
  sea.print "min.zeros" %m3 : f32
  %m4 = sea.fp.minimum %pz, %nz : f32
  sea.print "min.zeros2" %m4 : f32
  %m5 = sea.fp.maximum %three, %qn : f32
  sea.print "max.qnan" %m5 : f32
  %m6 = sea.fp.minimum %sn, %one : f32
  sea.print "min.snan" %m6 : f32
  %m7 = sea.fp.maximumnum %qn, %three : f32
  sea.print "maxnum.qnan" %m7 : f32
  %m8 = sea.fp.minimumnum %one, %sn : f32
  sea.print "minnum.snan" %m8 : f32
  %m9 = sea.fp.maximumnum %qn, %sn : f32
  sea.print "maxnum.nans" %m9 : f32
  %m10 = sea.fp.maximumnum %one, %three : f32
  sea.print "ord" %m10 : f32
  sea.halt
}

sea.program @folds {
  %one = sea.const 1.0 : f32
  %three = sea.const 3.0 : f32
  %nz = sea.const -0.0 : f32
  %pz = sea.const 0.0 : f32
  %qn = sea.const 0x7FC00001 : f32
  %d = sea.fp.div to_nearest_even %one, %three : f32
  %n = sea.fp.div to_nearest_even %pz, %nz : f32
  %m = sea.fp.minimum %nz, %pz : f32
  %k = sea.fp.maximum %one, %qn : f32
  sea.print "d" %d : f32
  sea.print "n" %n : f32
  sea.print "m" %m : f32
  sea.print "k" %k : f32
  sea.halt
}

// max(x, y) >= x and min(x, y) <= x for non-NaN x, y; maximumnum of x and
// a NaN is x; maximum(-0, +0) is +0 bit for bit. Bit-vector logic, so
// Yices too.
sea.program @zeros {
  %x = sea.nondet "x" [0] : f32
  %y = sea.nondet "y" [1] : f32
  %ord = sea.fp.cmp ord, %x, %y : f32
  sea.assume %ord
  %mx = sea.fp.maximum %x, %y : f32
  %mn = sea.fp.minimum %x, %y : f32
  %ge = sea.fp.cmp oge, %mx, %x : f32
  %le = sea.fp.cmp ole, %mn, %x : f32
  %qn = sea.const 0x7FC00001 : f32
  %xn = sea.fp.maximumnum %x, %qn : f32
  %bx = sea.bitcast %x : f32 to i32
  %bxn = sea.bitcast %xn : f32 to i32
  %same = sea.icmp eq, %bx, %bxn : i32
  %nz = sea.const -0.0 : f32
  %pz = sea.const 0.0 : f32
  %z = sea.fp.maximum %nz, %pz : f32
  %bz = sea.bitcast %z : f32 to i32
  %c0 = sea.const 0 : i32
  %zp = sea.icmp eq, %bz, %c0 : i32
  %a1 = sea.and %ge, %le : i1
  %a2 = sea.and %a1, %same : i1
  %a3 = sea.and %a2, %zp : i1
  sea.assert %a3
  sea.halt
}

// x / 1 is x for every non-NaN x (bit for bit)
sea.program @div {
  %x = sea.nondet "x" [0] : f32
  %n = sea.fp.class %x [nan] : f32
  %t = sea.const 1 : i1
  %nn = sea.xor %n, %t : i1
  sea.assume %nn
  %one = sea.const 1.0 : f32
  %q = sea.fp.div to_nearest_even %x, %one : f32
  %bx = sea.bitcast %x : f32 to i32
  %bq = sea.bitcast %q : f32 to i32
  %eq = sea.icmp eq, %bx, %bq : i32
  sea.assert %eq
  sea.halt
}

// (x / y) * y == x is false
sea.program @div_bad {
  %x = sea.nondet "x" [0] : f32
  %y = sea.nondet "y" [1] : f32
  %q = sea.fp.div to_nearest_even %x, %y : f32
  %p = sea.fp.mul to_nearest_even %q, %y : f32
  %eq = sea.fp.cmp oeq, %p, %x : f32
  sea.assert %eq
  sea.halt
}

// every div and max / min counts in assume.fp-nan-bits
sea.program @ledger {
  %x = sea.nondet "x" [0] : f32
  %y = sea.nondet "y" [1] : f32
  %q = sea.fp.div to_nearest_even %x, %y : f32
  %a = sea.fp.maximum %q, %y : f32
  %b = sea.fp.minimum %a, %y : f32
  %c = sea.fp.maximumnum %b, %y : f32
  %d = sea.fp.minimumnum %c, %y : f32
  %eq = sea.fp.cmp oeq, %d, %x : f32
  sea.assert %eq
  sea.halt
}
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
