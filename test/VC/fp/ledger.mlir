// RUN: sea-vc %s --program=ops | FileCheck %s --check-prefix=OPS
// RUN: sea-vc %s --program=ops --lower | FileCheck %s --check-prefix=OPS
// RUN: sea-vc %s --program=bits | FileCheck %s --check-prefix=BITS
// RUN: sea-vc %s --program=moves | FileCheck %s --check-prefix=MOVES
// The VC's ledger lines of the FP environment's over-definitions
// (docs/design/FloatingPoint.md, 7.3): `assume.fp-nan-bits: vc ops=<n>`
// counts the encoded ops whose result can be a NaN (add, sub, mul, fma,
// convert: not from_si / from_ui), `assume.fp-to-int-in-range: vc
// ops=<n>` the to_si / to_ui without `saturating`; `fp.env:` names the
// environment of a VC with an op of the sea.fp family (compares and
// classes included), none for a program that only moves floats.
// OPS: fp.env: nan=canonical denormal=ieee fp_to_int=saturate
// OPS: assume.fp-nan-bits: vc ops=5
// OPS: assume.fp-to-int-in-range: vc ops=2
// OPS: result: sat
// BITS: fp.env: nan=canonical denormal=ieee fp_to_int=saturate
// BITS-NOT: assume.fp
// BITS: result: unsat
// MOVES-NOT: fp.env
// MOVES-NOT: assume.fp
// MOVES: result: unsat

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.program @ops {
    %x = sea.nondet "x" [0] : f16
    %i = sea.nondet "i" [1] : i8
    %a = sea.fp.add to_nearest_even %x, %x : f16
    %s = sea.fp.sub to_nearest_even %a, %x : f16
    %m = sea.fp.mul to_nearest_even %s, %x : f16
    %f = sea.fp.fma to_nearest_even %m, %x, %x : f16
    %c = sea.fp.convert to_nearest_even %f : f16 to f32
    %fi = sea.fp.from_si to_nearest_even %i : i8 to f16
    %fu = sea.fp.from_ui to_nearest_even %i : i8 to f16
    %k1 = sea.fp.to_si toward_zero %c : f32 to i8
    %k2 = sea.fp.to_ui toward_zero %fi : f16 to i8
    %k3 = sea.fp.to_si toward_zero %fu saturating : f16 to i8
    %k4 = sea.fp.to_ui toward_zero %c saturating : f32 to i8
    %r1 = sea.xor %k1, %k2 : i8
    %r2 = sea.xor %k3, %k4 : i8
    %r = sea.xor %r1, %r2 : i8
    %z = sea.const 0 : i8
    %ok = sea.icmp eq, %r, %z : i8
    sea.assert %ok
    sea.halt
  }
  sea.program @bits {
    %x = sea.nondet "x" [0] : f32
    %n = sea.fp.class %x [nan] : f32
    %u = sea.fp.cmp uno, %x, %x : f32
    %ok = sea.icmp eq, %n, %u : i1
    sea.assert %ok
    sea.halt
  }
  sea.program @moves {
    %x = sea.nondet "x" [0] : f32
    %b = sea.bitcast %x : f32 to i32
    %y = sea.bitcast %b : i32 to f32
    %c = sea.bitcast %y : f32 to i32
    %ok = sea.icmp eq, %b, %c : i32
    sea.assert %ok
    sea.halt
  }
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
