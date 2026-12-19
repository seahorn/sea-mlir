// RUN: sea-opt %s | sea-opt | FileCheck %s --check-prefix=RT
// RUN: sea-run --program=ops --input=0=0x3F800000,1=0x3FF0000000000000,2=0x3C00,3=0x3F80,4=0xFF800000,5=0x7FC00001,6=0x42B20000,7=0x1F79,8=0x25CF %s | FileCheck %s
// RUN: sea-opt --sccp %s | FileCheck %s --check-prefix=FOLD
// RUN: not sea-vc --program=vc %s 2>&1 | FileCheck %s --check-prefix=VC
// RUN: not sea-vc --program=vc --solver=bitwuzla %s 2>&1 | FileCheck %s --check-prefix=VC

// sea.fp.exp (docs/design/FloatingPoint.md, D24): e^x correctly rounded to
// nearest even; LLVM libc's expf / exp through llvm::exp (f32, f64), f16
// and bf16 through the f64 result. Values from a 60-digit decimal reference
// (utils/check-semantics.py, fp_exp_bits).

// RT: sea.fp.exp to_nearest_even %{{.*}} : f32

// e = 2.718281828...
// CHECK-DAG: print: e32 = {{.*}} : f32 (0x402df854)
// CHECK-DAG: print: e64 = {{.*}} : f64 (0x4005bf0a8b145769)
// CHECK-DAG: print: e16 = {{.*}} : f16 (0x4170)
// CHECK-DAG: print: ebf16 = {{.*}} : bf16 (0x402e)
// CHECK-DAG: print: ninf = 0 : f32 (0x00000000)
// CHECK-DAG: print: nan = nan : f32 (0x7fc00000)
// e^89 overflows f32
// CHECK-DAG: print: big = inf : f32 (0x7f800000)
// two f16 inputs where a correctly rounded f32 exp rounded again to f16
// would be one ulp above (0x3c08, 0x3c18); sea-run goes through f64
// CHECK-DAG: print: hard1 = {{.*}} : f16 (0x3c07)
// CHECK-DAG: print: hard2 = {{.*}} : f16 (0x3c17)

// FOLD-LABEL: sea.program @folds
// FOLD: %[[E:.*]] = sea.const 2.71828175 : f32
// FOLD: sea.print "e" %[[E]] : f32

// VC: add --fp-math=uf to verify sea.fp.exp as an uninterpreted function; without it only sea-run computes this op{{.*}}[vc.fp-op-unsupported]

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
sea.program @ops {
  %a = sea.nondet "a" [0] : f32
  %b = sea.nondet "b" [1] : f64
  %c = sea.nondet "c" [2] : f16
  %d = sea.nondet "d" [3] : bf16
  %n = sea.nondet "n" [4] : f32
  %q = sea.nondet "q" [5] : f32
  %g = sea.nondet "g" [6] : f32
  %e1 = sea.fp.exp to_nearest_even %a : f32
  sea.print "e32" %e1 : f32
  %e2 = sea.fp.exp to_nearest_even %b : f64
  sea.print "e64" %e2 : f64
  %e3 = sea.fp.exp to_nearest_even %c : f16
  sea.print "e16" %e3 : f16
  %e4 = sea.fp.exp to_nearest_even %d : bf16
  sea.print "ebf16" %e4 : bf16
  %e5 = sea.fp.exp to_nearest_even %n : f32
  sea.print "ninf" %e5 : f32
  %e6 = sea.fp.exp to_nearest_even %q : f32
  sea.print "nan" %e6 : f32
  %e7 = sea.fp.exp to_nearest_even %g : f32
  sea.print "big" %e7 : f32
  %h1 = sea.nondet "h1" [7] : f16
  %h2 = sea.nondet "h2" [8] : f16
  %e8 = sea.fp.exp to_nearest_even %h1 : f16
  sea.print "hard1" %e8 : f16
  %e9 = sea.fp.exp to_nearest_even %h2 : f16
  sea.print "hard2" %e9 : f16
  sea.halt
}

sea.program @folds {
  %one = sea.const 1.0 : f32
  %e = sea.fp.exp to_nearest_even %one : f32
  sea.print "e" %e : f32
  sea.halt
}

sea.program @vc {
  %x = sea.nondet "x" [0] : f32
  %e = sea.fp.exp to_nearest_even %x : f32
  %z = sea.const 0.0 : f32
  %ge = sea.fp.cmp uge, %e, %z : f32
  sea.assert %ge
  sea.halt
}
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
