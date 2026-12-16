// RUN: sea-vc %s --program=moves --lower | FileCheck %s --check-prefix=MOVES
// RUN: sea-vc %s --program=moves --lower --seam | FileCheck %s --check-prefix=MOVES
// RUN: sea-vc %s --program=payload | FileCheck %s
// RUN: sea-vc %s --program=payload --lower | FileCheck %s
// Float values that are only moved (docs/design/FloatingPoint.md, S1a) are
// bit-vectors of their format's width in the VC: constants, nondets,
// selects, block arguments, bitcasts and memory through bitcasts. @moves
// holds; @payload fails on a NaN with a payload, and the counterexample
// replays and prints the float.
// MOVES: result: unsat
// CHECK: replay: assert-failed
// CHECK: print: x = nan : f32 (0x7fc00001)
// CHECK: validate: checked={{[0-9]+}} mismatches=0
// CHECK: result: sat

!m = !sea.mem<!sea.ptr<64>, i8>

sea.program @moves {
  %x = sea.nondet "nondet_f32" [0] : f32
  %h = sea.nondet "nondet_bf16" [1] : bf16
  %c = sea.nondet "c" [2] : i1
  %m0 = sea.mem.nondet "m" [3] : !m
  %n = sea.const 8 : i64
  %p = sea.alloca %n align 4 [4] : i64 -> !sea.ptr<64>
  %k = sea.const 1.5 : f32
  %s = sea.select %c, %x, %k : f32
  %i = sea.bitcast %s : f32 to i32
  %m1 = sea.store %m0[%p], %i inplace : !m, i32
  %l = sea.load %m1[%p] : !m -> i32
  %y = sea.bitcast %l : i32 to f32
  %hi = sea.bitcast %h : bf16 to i16
  sea.cond_br %c, ^t(%x : f32), ^e(%k : f32)
^t(%a: f32):
  sea.br ^j(%a : f32)
^e(%b: f32):
  sea.br ^j(%b : f32)
^j(%z: f32):
  %zi = sea.bitcast %z : f32 to i32
  %yi = sea.bitcast %y : f32 to i32
  %e1 = sea.icmp eq, %zi, %i : i32
  %e2 = sea.icmp eq, %yi, %i : i32
  %hb = sea.bitcast %hi : i16 to bf16
  %hj = sea.bitcast %hb : bf16 to i16
  %e3 = sea.icmp eq, %hj, %hi : i16
  %e12 = sea.and %e1, %e2 : i1
  %ok = sea.and %e12, %e3 : i1
  sea.assert %ok
  sea.halt
}

sea.program @payload {
  %x = sea.nondet "nondet_f32" [0] : f32
  %i = sea.bitcast %x : f32 to i32
  %k = sea.const 0x7FC00001 : f32
  %ki = sea.bitcast %k : f32 to i32
  %ne = sea.icmp ne, %i, %ki : i32
  sea.print "x" %x : f32
  sea.assert %ne
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
