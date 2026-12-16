// RUN: sea-run %s | FileCheck %s
// RUN: sea-run %s --format=jsonl | FileCheck %s --check-prefix=JSON
// Float prints (docs/design/FloatingPoint.md, 5.1): the value as APFloat
// renders it and the bits, for f32, f16 and bf16; zeros, infinities and
// NaNs by name (a NaN's payload and quiet bit show in the bits).

// CHECK-DAG: print: a = 1.5 : f32 (0x3fc00000)
// CHECK-DAG: print: b = -0 : f16 (0x8000)
// CHECK-DAG: print: c = inf : bf16 (0x7f80)
// CHECK-DAG: print: d = -inf : f32 (0xff800000)
// CHECK-DAG: print: e = nan : f32 (0x7fc00001)
// CHECK-DAG: print: f = -snan : f32 (0xff800001)
// CHECK-DAG: print: g = {{.*}}E-45 : f32 (0x00000001)
// CHECK-DAG: print: h = 65504 : f16 (0x7bff)
// CHECK-DAG: print: i = 1 : bf16 (0x3f80)
// CHECK-DAG: print: j = nan : bf16 (0x7fc1)
// JSON-DAG: "path":"e","type":"f32","fmt":"auto","value":"nan","bits":"0x7fc00001"
// JSON-DAG: "path":"b","type":"f16","fmt":"auto","value":"-0","bits":"0x8000"
sea.program @main {
  %a = sea.const 1.5 : f32
  %b = sea.const -0.0 : f16
  %c = sea.const 0x7F80 : bf16
  %d = sea.const 0xFF800000 : f32
  %e = sea.const 0x7FC00001 : f32
  %f = sea.const 0xFF800001 : f32
  %g = sea.const 0x00000001 : f32
  %h = sea.const 65504.0 : f16
  %i = sea.const 0x3F80 : bf16
  %j = sea.const 0x7FC1 : bf16
  sea.print "a" %a : f32
  sea.print "b" %b : f16
  sea.print "c" %c : bf16
  sea.print "d" %d : f32
  sea.print "e" %e : f32
  sea.print "f" %f : f32
  sea.print "g" %g : f32
  sea.print "h" %h : f16
  sea.print "i" %i : bf16
  sea.print "j" %j : bf16
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
