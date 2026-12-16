// RUN: sea-run %s --input=0=0x7FC00001,1=0x7C01,2=0xFFC1,3=1 | FileCheck %s
// RUN: sea-run %s --input=0=0x3FC00000,1=0x3C00,2=0x3F80,3=0 | FileCheck %s --check-prefix=ELSE
// RUN: not sea-run %s --input=0=1.5,1=0,2=0,3=0 2>&1 | FileCheck %s --check-prefix=BAD
// RUN: not sea-run %s --input=0=0,1=0x10000,2=0,3=0 2>&1 | FileCheck %s --check-prefix=WIDE
// Float nondets (docs/design/FloatingPoint.md, 5.1): an input is the bits
// of the format; moves (select, block arguments, bitcast) keep them, NaN
// payloads and signalling NaNs included: no canonicalization outside FP
// operations.

// CHECK: nondet: site=0 callee=nondet_f32 width=32 value=2143289345 origin=input
// CHECK: print: x = nan : f32 (0x7fc00001)
// CHECK: print: h = snan : f16 (0x7c01)
// CHECK: print: b = -nan : bf16 (0xffc1)
// CHECK: print: bits = 2143289345 : ui32
// CHECK: print: m = nan : f32 (0x7fc00001)
// CHECK: print: by-name = snan : f16 (0x7c01)
// ELSE: print: m = -2 : f32 (0xc0000000)
// BAD: input '1.5' for site 0 is not an i32 value (the bits of its f32
// WIDE: input '0x10000' for site 1 is not an i16 value (the bits of its f16
sea.program @main {
  %x = sea.nondet "nondet_f32" [0] : f32
  %h = sea.nondet "nondet_f16" [1] : f16
  %b = sea.nondet "nondet_bf16" [2] : bf16
  %c = sea.nondet "c" [3] : i1
  sea.print "x" %x : f32
  sea.print "h" %h : f16
  sea.print "b" %b : bf16
  %two = sea.const -2.0 : f32
  %s = sea.select %c, %x, %two : f32
  %i = sea.bitcast %s : f32 to i32
  sea.print "bits" %i : i32
  sea.cond_br %c, ^t(%s : f32), ^e(%two : f32)
^t(%y: f32):
  sea.br ^j(%y : f32)
^e(%z: f32):
  sea.br ^j(%z : f32)
^j(%m: f32):
  %mi = sea.bitcast %m : f32 to i32
  %mf = sea.bitcast %mi : i32 to f32
  sea.print "m" %mf : f32
  sea.print "by-name" = "nd.1" : f16
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
