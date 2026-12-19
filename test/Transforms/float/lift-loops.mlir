// RUN: sea-opt --sea-lift-loops %s | FileCheck %s
// RUN: sea-opt --sea-lift-loops %s -o %t.lifted.mlir
// RUN: sea-run --program=sum '--input=2=0x3F000000' %s | FileCheck %s --check-prefix=EXEC
// RUN: sea-run --program=sum '--input=2=0x3F000000' %t.lifted.mlir | FileCheck %s --check-prefix=EXEC
// RUN: sea-run --program=pair '--input=2=0x40000000' %s | FileCheck %s --check-prefix=PAIR
// RUN: sea-run --program=pair '--input=2=0x40000000' %t.lifted.mlir | FileCheck %s --check-prefix=PAIR
// RUN: sea-run --program=expsum '--input=2=0x3F000000' '--input=fn.sea.fp.exp.f32.rne.ulp2@0x3f000000=0x3fd3094d' %s | FileCheck %s --check-prefix=EXP
// RUN: sea-run --program=expsum '--input=2=0x3F000000' '--input=fn.sea.fp.exp.f32.rne.ulp2@0x3f000000=0x3fd3094d' %t.lifted.mlir | FileCheck %s --check-prefix=EXP
// RUN: sea-opt --sea-lift-loops --sea-inline-loops %s -o %t.back.mlir
// RUN: sea-run --program=sum '--input=2=0x3F000000' %t.back.mlir | FileCheck %s --check-prefix=EXEC

// CFG loops carrying floats are lifted (docs/design/FloatingPoint.md, "As
// implemented (passes)"): a float in the state and a float input, and a
// struct with a float leaf in the state; sea-run gives the same prints on
// the CFG loop, the sea.loop and the sea.loop inlined back.

// CHECK-LABEL: sea.program @sum
// CHECK: sea.loop iter(%{{.*}}, %{{.*}} : i32, f32) ins(%{{.*}} : f32)
// CHECK: sea.fp.add to_nearest_even
// CHECK: sea.loop.next
// CHECK-LABEL: sea.program @pair
// CHECK: sea.loop iter(%{{.*}} : !sea.struct<f32, i8>) ins(%{{.*}} : f32)
// CHECK-LABEL: sea.program @expsum
// CHECK: sea.loop iter
// CHECK: sea.fp.exp to_nearest_even %{{.*}} ulp 2 : f32
// CHECK: sea.loop.next

// 0 + x + x + x with x = 0.5: 1.5
// EXEC: print: s = 1.5 : f32 (0x3fc00000)
// EXEC: status: halted
// three times 2.0 from 1.0: 8.0
// PAIR: print: p = 8 : f32 (0x41000000)
// PAIR: status: halted
// a bounded fp op (sea.fp.exp, ulp 2) in the body: three times the table
// value for exp(0.5) = 0x3fd3094d, same on both forms
// EXP: print: s = 4.94616413 : f32

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
sea.program @sum {
  %z = sea.const 0 : i32
  %f0 = sea.const 0.0 : f32
  %x = sea.nondet "x" [2] : f32
  sea.br ^h(%z, %f0 : i32, f32)
^h(%i: i32, %acc: f32):
  %three = sea.const 3 : i32
  %lt = sea.icmp ult, %i, %three : i32
  sea.cond_br %lt, ^b, ^o(%acc : f32)
^b:
  %one = sea.const 1 : i32
  %i1 = sea.add %i, %one : i32
  %a1 = sea.fp.add to_nearest_even %acc, %x : f32
  sea.br ^h(%i1, %a1 : i32, f32)
^o(%r: f32):
  sea.print "s" %r : f32
  sea.halt
}

sea.program @pair {
  %f0 = sea.const 1.0 : f32
  %c0 = sea.const 0 : i8
  %s0 = sea.struct.create %f0, %c0 : f32, i8 -> !sea.struct<f32, i8>
  %x = sea.nondet "x" [2] : f32
  sea.br ^h(%s0 : !sea.struct<f32, i8>)
^h(%s: !sea.struct<f32, i8>):
  %c = sea.struct.extract %s[1] : !sea.struct<f32, i8> -> i8
  %acc = sea.struct.extract %s[0] : !sea.struct<f32, i8> -> f32
  %three = sea.const 3 : i8
  %lt = sea.icmp ult, %c, %three : i8
  sea.cond_br %lt, ^b, ^o(%acc : f32)
^b:
  %one = sea.const 1 : i8
  %c1 = sea.add %c, %one : i8
  %a1 = sea.fp.mul to_nearest_even %acc, %x : f32
  %s1 = sea.struct.create %a1, %c1 : f32, i8 -> !sea.struct<f32, i8>
  sea.br ^h(%s1 : !sea.struct<f32, i8>)
^o(%r: f32):
  sea.print "p" %r : f32
  sea.halt
}

sea.program @expsum {
  %z = sea.const 0 : i32
  %f0 = sea.const 0.0 : f32
  %x = sea.nondet "x" [2] : f32
  sea.br ^h(%z, %f0 : i32, f32)
^h(%i: i32, %acc: f32):
  %three = sea.const 3 : i32
  %lt = sea.icmp ult, %i, %three : i32
  sea.cond_br %lt, ^b, ^o(%acc : f32)
^b:
  %one = sea.const 1 : i32
  %i1 = sea.add %i, %one : i32
  %e = sea.fp.exp to_nearest_even %x ulp 2 : f32
  %a1 = sea.fp.add to_nearest_even %acc, %e : f32
  sea.br ^h(%i1, %a1 : i32, f32)
^o(%r: f32):
  sea.print "s" %r : f32
  sea.halt
}
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
