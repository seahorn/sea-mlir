// RUN: sea-opt %s | sea-opt | FileCheck %s --check-prefix=RT
// RUN: sea-run --program=ops --input=0=0x3FF0000000000001,1=0x3CA0000000000000,2=0x7FF8000000000001,3=0x3FF8000000000000 %s | FileCheck %s
// RUN: sea-vc --program=comm %s | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc --program=assoc %s | FileCheck %s --check-prefix=SAT
// RUN: %if bitwuzla %{ sea-vc --solver=bitwuzla --program=comm %s | FileCheck %s --check-prefix=UNSAT %}
// RUN: %if bitwuzla %{ sea-vc --solver=bitwuzla --program=assoc %s | FileCheck %s --check-prefix=SAT %}

// f64 (IEEE binary64; docs/design/FloatingPoint.md, "As implemented
// (numerics)"): a value type like f32, canonical NaN 0x7ff8000000000000,
// APFloat in sea-run, z3's and Bitwuzla's Float64 in sea-vc. Values derived
// with z3 5.5.0.

// RT-DAG: sea.const 0x7FF8000000000001 : f64
// RT-DAG: sea.fp.add to_nearest_even %{{.*}}, %{{.*}} : f64
// RT-DAG: sea.fp.convert to_nearest_even %{{.*}} : f64 to f32

// 1 + 2^-52 plus 2^-53: a tie between 1 + 2^-52 and 1 + 2^-51; to even
// gives 1 + 2^-51, toward zero 1 + 2^-52
// CHECK: fp.env: nan=canonical denormal=ieee fp_to_int=saturate
// CHECK-DAG: print: tie.rne = {{.*}} : f64 (0x3ff0000000000002)
// CHECK-DAG: print: tie.rtz = {{.*}} : f64 (0x3ff0000000000001)
// a NaN with a payload in, the canonical NaN out
// CHECK-DAG: print: nan = nan : f64 (0x7ff8000000000000)
// CHECK-DAG: print: payload = nan : f64 (0x7ff8000000000001)
// 1.5 to f32, f32 1.5 back, and to i32 (1.5 to nearest even: 2)
// CHECK-DAG: print: narrow = 1.5 : f32 (0x3fc00000)
// CHECK-DAG: print: wide = 1.5 : f64 (0x3ff8000000000000)
// CHECK-DAG: print: int = 2
// CHECK-DAG: print: lt = true

// UNSAT: result: unsat
// SAT: validate: {{.*}} mismatches=0
// SAT: result: sat

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
sea.program @ops {
  %a = sea.nondet "a" [0] : f64
  %b = sea.nondet "b" [1] : f64
  %n = sea.nondet "n" [2] : f64
  %h = sea.nondet "h" [3] : f64
  %r1 = sea.fp.add to_nearest_even %a, %b : f64
  sea.print "tie.rne" %r1 : f64
  %r2 = sea.fp.add toward_zero %a, %b : f64
  sea.print "tie.rtz" %r2 : f64
  %r3 = sea.fp.mul to_nearest_even %n, %a : f64
  sea.print "nan" %r3 : f64
  %p = sea.const 0x7FF8000000000001 : f64
  sea.print "payload" %p : f64
  %f = sea.fp.convert to_nearest_even %h : f64 to f32
  sea.print "narrow" %f : f32
  %g = sea.fp.convert to_nearest_even %f : f32 to f64
  sea.print "wide" %g : f64
  %i = sea.fp.to_si to_nearest_even %h saturating : f64 to i32
  sea.print "int" %i : i32
  %lt = sea.fp.cmp olt, %a, %h : f64
  sea.print "lt" %lt : i1
  sea.halt
}

// x + y == y + x for every non-NaN x, y (bit for bit: a NaN sum is
// canonical either way)
sea.program @comm {
  %x = sea.nondet "x" [0] : f64
  %y = sea.nondet "y" [1] : f64
  %s = sea.fp.add to_nearest_even %x, %y : f64
  %t = sea.fp.add to_nearest_even %y, %x : f64
  %bs = sea.bitcast %s : f64 to i64
  %bt = sea.bitcast %t : f64 to i64
  %eq = sea.icmp eq, %bs, %bt : i64
  sea.assert %eq
  sea.halt
}

// (x + y) + z == x + (y + z) is false
sea.program @assoc {
  %x = sea.nondet "x" [0] : f64
  %y = sea.nondet "y" [1] : f64
  %z = sea.nondet "z" [2] : f64
  %xy = sea.fp.add to_nearest_even %x, %y : f64
  %l = sea.fp.add to_nearest_even %xy, %z : f64
  %yz = sea.fp.add to_nearest_even %y, %z : f64
  %r = sea.fp.add to_nearest_even %x, %yz : f64
  %c = sea.fp.cmp oeq, %l, %r : f64
  sea.assert %c
  sea.halt
}
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
