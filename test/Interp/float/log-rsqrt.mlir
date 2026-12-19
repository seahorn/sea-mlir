// RUN: sea-opt %s | sea-opt | FileCheck %s --check-prefix=RT
// RUN: sea-run --program=ops --input=0=0x40000000,1=0x80000000,2=0xBF800000,3=0x7F800000,4=0x00000001,5=0x3F800000,6=0x40800000,7=0x7F7FFFFF %s | FileCheck %s
// RUN: sea-run --program=formats --input=0=0x4000000000000000,1=0x4000,2=0x4000 %s | FileCheck %s --check-prefix=FMT
// RUN: sea-opt --sccp %s | FileCheck %s --check-prefix=FOLD
// RUN: not sea-vc --program=vc_log %s 2>&1 | FileCheck %s --check-prefix=VC-LOG
// RUN: not sea-vc --program=vc_rsqrt %s 2>&1 | FileCheck %s --check-prefix=VC-RSQRT

// sea.fp.log and sea.fp.rsqrt (docs/design/FpMath.md): correctly rounded
// to nearest even, IEEE special values. References: Python's decimal at
// 60 digits rounded once (utils/check-semantics.py, fp_log_bits /
// fp_rsqrt_bits).

// RT-DAG: sea.fp.log to_nearest_even %{{.*}} : f32
// RT-DAG: sea.fp.rsqrt to_nearest_even %{{.*}} : f32

// log(2) 0x3f317218; log(-0) = -inf; log(-1) = NaN; log(+inf) = +inf;
// log(1) = +0; log of the smallest subnormal 0xc2ce8ed0
// CHECK-DAG: print: log2 = {{.*}} : f32 (0x3f317218)
// CHECK-DAG: print: log.nz = -inf : f32 (0xff800000)
// CHECK-DAG: print: log.neg = nan : f32 (0x7fc00000)
// CHECK-DAG: print: log.inf = inf : f32 (0x7f800000)
// CHECK-DAG: print: log1 = 0 : f32 (0x00000000)
// CHECK-DAG: print: log.sub = {{.*}} : f32 (0xc2ce8ed0)
// rsqrt(2) 0x3f3504f3 (one rounding); rsqrt(4) = 0.5; rsqrt(-0) = -inf;
// rsqrt(-1) = NaN; rsqrt(+inf) = +0; rsqrt of the smallest subnormal
// 0x64b504f3, of the largest finite 2^-64
// CHECK-DAG: print: rsqrt2 = {{.*}} : f32 (0x3f3504f3)
// CHECK-DAG: print: rsqrt4 = 0.5 : f32 (0x3f000000)
// CHECK-DAG: print: rsqrt.nz = -inf : f32 (0xff800000)
// CHECK-DAG: print: rsqrt.neg = nan : f32 (0x7fc00000)
// CHECK-DAG: print: rsqrt.inf = 0 : f32 (0x00000000)
// CHECK-DAG: print: rsqrt.sub = {{.*}} : f32 (0x64b504f3)
// CHECK-DAG: print: rsqrt.max = {{.*}} : f32 (0x1f800000)

// log(2) and rsqrt(2) in f64, f16, bf16
// FMT-DAG: print: log.f64 = {{.*}} : f64 (0x3fe62e42fefa39ef)
// FMT-DAG: print: log.f16 = {{.*}} : f16 (0x398c)
// FMT-DAG: print: log.bf16 = {{.*}} : bf16 (0x3f31)
// FMT-DAG: print: rsqrt.f64 = {{.*}} : f64 (0x3fe6a09e667f3bcd)
// FMT-DAG: print: rsqrt.f16 = {{.*}} : f16 (0x39a8)
// FMT-DAG: print: rsqrt.bf16 = {{.*}} : bf16 (0x3f35)

// constants fold, a NaN result does not
// FOLD-LABEL: sea.program @folds
// FOLD-DAG: %[[L:.*]] = sea.const 0.000000e+00 : f32
// FOLD-DAG: %[[R:.*]] = sea.const 5.000000e-01 : f32
// FOLD-DAG: %[[N:.*]] = sea.fp.log to_nearest_even
// FOLD: sea.print "l" %[[L]] : f32
// FOLD-NEXT: sea.print "r" %[[R]] : f32
// FOLD-NEXT: sea.print "n" %[[N]] : f32

// VC-LOG: add --fp-math=uf to verify sea.fp.log as an uninterpreted function; without it only sea-run computes this op{{.*}}[vc.fp-op-unsupported]
// VC-RSQRT: add --fp-math=uf to verify sea.fp.rsqrt as an uninterpreted function; without it only sea-run computes this op{{.*}}[vc.fp-op-unsupported]

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
sea.program @ops {
  %two = sea.nondet "two" [0] : f32
  %nz = sea.nondet "nz" [1] : f32
  %m1 = sea.nondet "m1" [2] : f32
  %inf = sea.nondet "inf" [3] : f32
  %sub = sea.nondet "sub" [4] : f32
  %one = sea.nondet "one" [5] : f32
  %four = sea.nondet "four" [6] : f32
  %max = sea.nondet "max" [7] : f32
  %l1 = sea.fp.log to_nearest_even %two : f32
  sea.print "log2" %l1 : f32
  %l2 = sea.fp.log to_nearest_even %nz : f32
  sea.print "log.nz" %l2 : f32
  %l3 = sea.fp.log to_nearest_even %m1 : f32
  sea.print "log.neg" %l3 : f32
  %l4 = sea.fp.log to_nearest_even %inf : f32
  sea.print "log.inf" %l4 : f32
  %l5 = sea.fp.log to_nearest_even %one : f32
  sea.print "log1" %l5 : f32
  %l6 = sea.fp.log to_nearest_even %sub : f32
  sea.print "log.sub" %l6 : f32
  %r1 = sea.fp.rsqrt to_nearest_even %two : f32
  sea.print "rsqrt2" %r1 : f32
  %r2 = sea.fp.rsqrt to_nearest_even %four : f32
  sea.print "rsqrt4" %r2 : f32
  %r3 = sea.fp.rsqrt to_nearest_even %nz : f32
  sea.print "rsqrt.nz" %r3 : f32
  %r4 = sea.fp.rsqrt to_nearest_even %m1 : f32
  sea.print "rsqrt.neg" %r4 : f32
  %r5 = sea.fp.rsqrt to_nearest_even %inf : f32
  sea.print "rsqrt.inf" %r5 : f32
  %r6 = sea.fp.rsqrt to_nearest_even %sub : f32
  sea.print "rsqrt.sub" %r6 : f32
  %r7 = sea.fp.rsqrt to_nearest_even %max : f32
  sea.print "rsqrt.max" %r7 : f32
  sea.halt
}

sea.program @formats {
  %a = sea.nondet "a" [0] : f64
  %b = sea.nondet "b" [1] : f16
  %c = sea.nondet "c" [2] : bf16
  %la = sea.fp.log to_nearest_even %a : f64
  sea.print "log.f64" %la : f64
  %lb = sea.fp.log to_nearest_even %b : f16
  sea.print "log.f16" %lb : f16
  %lc = sea.fp.log to_nearest_even %c : bf16
  sea.print "log.bf16" %lc : bf16
  %ra = sea.fp.rsqrt to_nearest_even %a : f64
  sea.print "rsqrt.f64" %ra : f64
  %rb = sea.fp.rsqrt to_nearest_even %b : f16
  sea.print "rsqrt.f16" %rb : f16
  %rc = sea.fp.rsqrt to_nearest_even %c : bf16
  sea.print "rsqrt.bf16" %rc : bf16
  sea.halt
}

sea.program @folds {
  %one = sea.const 1.0 : f32
  %four = sea.const 4.0 : f32
  %m1 = sea.const -1.0 : f32
  %l = sea.fp.log to_nearest_even %one : f32
  %r = sea.fp.rsqrt to_nearest_even %four : f32
  %n = sea.fp.log to_nearest_even %m1 : f32
  sea.print "l" %l : f32
  sea.print "r" %r : f32
  sea.print "n" %n : f32
  sea.halt
}

sea.program @vc_log {
  %x = sea.nondet "x" [0] : f32
  %l = sea.fp.log to_nearest_even %x : f32
  %c = sea.fp.cmp oeq, %l, %x : f32
  sea.assert %c
  sea.halt
}

sea.program @vc_rsqrt {
  %x = sea.nondet "x" [0] : f32
  %l = sea.fp.rsqrt to_nearest_even %x : f32
  %c = sea.fp.cmp oeq, %l, %x : f32
  sea.assert %c
  sea.halt
}
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
