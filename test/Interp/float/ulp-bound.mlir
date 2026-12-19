// RUN: sea-opt %s | sea-opt | FileCheck %s --check-prefix=RT
// RUN: sea-run --program=bounded --input=0=0x3F800000,1=0x40000000,2=0x42B17218,3=0x40000000 %s | FileCheck %s --check-prefix=REF
// RUN: sea-opt --sccp %s | FileCheck %s --check-prefix=FOLD
// RUN: not sea-vc --program=vc_bounded %s 2>&1 | FileCheck %s --check-prefix=VC

// The declared error bound `ulp n` of the sea.fp math ops
// (docs/design/FpMath.md, sections 5 and 6.2): one function per (op,
// type, mode, n). sea-run computes the correctly rounded reference (one
// valid table); the bound check itself: test/Dialect/Sea/fp-math-bound.test.

// RT: sea.fp.exp to_nearest_even %{{.*}} ulp 2 : f32
// RT: sea.fp.sqrt upward %{{.*}} ulp 1 : f32

// every value is the reference
// REF-DAG: print: a = {{.*}} (0x402df854)
// REF-DAG: print: b = {{.*}} (0x402df854)
// REF-DAG: print: c = {{.*}} (0x40ec7326)
// REF-DAG: print: e = inf : f32 (0x7f800000)
// REF-DAG: print: s = {{.*}} (0x3fb504f4)
// REF-DAG: print: r = {{.*}} (0x402df854)

// a bounded op does not fold; the op without ulp does
// FOLD-LABEL: sea.program @folds
// FOLD-NOT: {{sea.fp.[a-z]+ [a-z_]+ %[a-z0-9_]+ : f32}}
// FOLD: sea.fp.exp to_nearest_even %{{.*}} ulp 1 : f32
// FOLD-NOT: {{sea.fp.[a-z]+ [a-z_]+ %[a-z0-9_]+ : f32}}
// FOLD: sea.fp.sqrt toward_zero %{{.*}} ulp 1 : f32
// FOLD-NOT: {{sea.fp.[a-z]+ [a-z_]+ %[a-z0-9_]+ : f32}}
// FOLD: sea.fp.log to_nearest_even %{{.*}} ulp 1 : f32
// FOLD-NOT: {{sea.fp.[a-z]+ [a-z_]+ %[a-z0-9_]+ : f32}}
// FOLD: sea.fp.rsqrt to_nearest_even %{{.*}} ulp 1 : f32
// FOLD-NOT: {{sea.fp.[a-z]+ [a-z_]+ %[a-z0-9_]+ : f32}}
// FOLD: sea.fp.reciprocal upward %{{.*}} ulp 1 : f32
// FOLD-NOT: {{sea.fp.[a-z]+ [a-z_]+ %[a-z0-9_]+ : f32}}
// FOLD: sea.halt

// VC: add --fp-math=uf to verify sea.fp.sqrt (with a declared bound, ulp) as an uninterpreted function; without it only sea-run computes this op{{.*}}[vc.fp-op-unsupported]

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
sea.program @bounded {
  %x = sea.nondet "x" [0] : f32
  %y = sea.nondet "y" [1] : f32
  %big = sea.nondet "big" [2] : f32
  %two = sea.nondet "two" [3] : f32
  %a = sea.fp.exp to_nearest_even %x ulp 2 : f32
  sea.print "a" %a : f32
  %b = sea.fp.exp to_nearest_even %x ulp 2 : f32
  sea.print "b" %b : f32
  %c = sea.fp.exp to_nearest_even %y ulp 2 : f32
  sea.print "c" %c : f32
  %e = sea.fp.exp to_nearest_even %big ulp 2 : f32
  sea.print "e" %e : f32
  %s = sea.fp.sqrt upward %two ulp 1 : f32
  sea.print "s" %s : f32
  %r = sea.fp.exp to_nearest_even %x : f32
  sea.print "r" %r : f32
  sea.halt
}

sea.program @folds {
  %one = sea.const 1.0 : f32
  %four = sea.const 4.0 : f32
  %a = sea.fp.exp to_nearest_even %one ulp 1 : f32
  %b = sea.fp.exp to_nearest_even %one : f32
  %c = sea.fp.sqrt toward_zero %four ulp 1 : f32
  %d = sea.fp.log to_nearest_even %four ulp 1 : f32
  %e = sea.fp.rsqrt to_nearest_even %four ulp 1 : f32
  %f = sea.fp.reciprocal upward %four ulp 1 : f32
  %g = sea.fp.sqrt toward_zero %four : f32
  sea.print "a" %a : f32
  sea.print "b" %b : f32
  sea.print "c" %c : f32
  sea.print "d" %d : f32
  sea.print "e" %e : f32
  sea.print "f" %f : f32
  sea.print "g" %g : f32
  sea.halt
}

sea.program @vc_bounded {
  %x = sea.nondet "x" [0] : f32
  %s = sea.fp.sqrt to_nearest_even %x ulp 1 : f32
  %c = sea.fp.cmp oeq, %s, %s : f32
  sea.assert %c
  sea.halt
}
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
