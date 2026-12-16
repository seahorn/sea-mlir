// RUN: sea-run %s --program=layout --input=0=0x7FC0000040490FDB | FileCheck %s --check-prefix=LAYOUT
// RUN: sea-opt %s --pass-pipeline='builtin.module(sea.program(sea-scalarize-structs))' | sea-run - --program=layout --input=0=0x7FC0000040490FDB | FileCheck %s --check-prefix=LAYOUT
// RUN: sea-opt %s --pass-pipeline='builtin.module(sea.program(sea-scalarize-structs))' | FileCheck %s --check-prefix=SCALAR
// RUN: sea-run %s --program=moves --input=0=0x7FC00001,1=1 | FileCheck %s --check-prefix=INTERP
// RUN: sea-opt %s --pass-pipeline='builtin.module(sea.program(sea-scalarize-structs))' | sea-run - --program=moves --input=0=0x7FC00001,1=1 | FileCheck %s --check-prefix=INTERP
// RUN: sea-vc %s --program=moves --lower | FileCheck %s --check-prefix=VC
// RUN: sea-vc %s --program=holds --lower | FileCheck %s --check-prefix=HOLDS

// Float struct leaves (docs/design/FloatingPoint.md, 5.1): a leaf of its
// width, moved as bits. sea.struct.nondet packs a float leaf as its bits
// in the one nondet bit-vector (low bits first); after
// sea-scalarize-structs the leaf is the sea.bitcast of its extract.

// The input: f32 3.1415927 (0x40490FDB) in bits 0..31, then bf16 0
// (bits 32..47), then f16 0x7FC0 (bits 48..63: a NaN with a payload).
// LAYOUT: print: s.0 = 3.14159274 : f32 (0x40490fdb)
// LAYOUT: print: s.1 = 0 : bf16 (0x0000)
// LAYOUT: print: s.2 = nan : f16 (0x7fc0)
// LAYOUT: status: halted
// SCALAR-LABEL: sea.program @layout
// SCALAR: %[[B:.*]] = sea.nondet "undef" [0] : i64
// SCALAR: %[[X:.*]] = sea.extract %[[B]][0] : i64 -> i32
// SCALAR: sea.bitcast %[[X]] : i32 to f32
// SCALAR: %[[Y:.*]] = sea.extract %[[B]][32] : i64 -> i16
// SCALAR: sea.bitcast %[[Y]] : i16 to bf16
// SCALAR: %[[Z:.*]] = sea.extract %[[B]][48] : i64 -> i16
// SCALAR: sea.bitcast %[[Z]] : i16 to f16
// SCALAR: sea.print "s" %{{.*}} : f32, bf16, f16 {type = !sea.struct<f32, bf16, f16>}
// SCALAR-LABEL: sea.program @moves
// SCALAR-NOT: sea.struct.

// create / insert / extract / select / block arguments keep a NaN
// payload; @moves fails when the nondet is that payload.

// INTERP: print: k = nan : f32 (0x7fc00001)
// INTERP: status: assert-failed
// VC: replay: assert-failed
// VC: print: k = nan : f32 (0x7fc00001)
// VC: validate: checked={{[0-9]+}} mismatches=0
// VC: result: sat
// HOLDS: result: unsat

!s = !sea.struct<f32, bf16, f16>
!t = !sea.struct<i8, f32>

sea.program @layout {
  %s = sea.struct.nondet "undef" [0] : !s
  sea.print "s" %s : !s
  sea.halt
}

sea.program @moves {
  %x = sea.nondet "x" [0] : f32
  %c = sea.nondet "c" [1] : i1
  %one = sea.const 1.0 : f32
  %b = sea.const 7 : i8
  %t0 = sea.struct.create %b, %one : i8, f32 -> !t
  %t1 = sea.struct.insert %x, %t0[1] : f32 into !t
  %t2 = sea.select %c, %t1, %t0 : !t
  sea.cond_br %c, ^a(%t2 : !t), ^b(%t0 : !t)
^a(%u: !t):
  sea.br ^j(%u : !t)
^b(%v: !t):
  sea.br ^j(%v : !t)
^j(%w: !t):
  %k = sea.struct.extract %w[1] : !t -> f32
  %ki = sea.bitcast %k : f32 to i32
  %p = sea.const 0x7FC00001 : i32
  %ne = sea.icmp ne, %ki, %p : i32
  sea.print "k" %k : f32
  sea.assert %ne
  sea.halt
}

// the bits of a nondet struct's float leaf are the nondet's bits
sea.program @holds {
  %s = sea.struct.nondet "undef" [0] : !t
  %b = sea.struct.extract %s[0] : !t -> i8
  %f = sea.struct.extract %s[1] : !t -> f32
  %fi = sea.bitcast %f : f32 to i32
  %u = sea.struct.nondet "undef2" [1] : !t
  %u2 = sea.struct.insert %f, %u[1] : f32 into !t
  %g = sea.struct.extract %u2[1] : !t -> f32
  %gi = sea.bitcast %g : f32 to i32
  %ok = sea.icmp eq, %fi, %gi : i32
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
