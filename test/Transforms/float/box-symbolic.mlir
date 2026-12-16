// RUN: sea-vc %s --lower --mem=lambda | FileCheck %s
// RUN: sea-vc %s --lower --seam | FileCheck %s
// RUN: sea-run %s --fuzz=50 --seed=1 | FileCheck %s --check-prefix=FUZZ

// A sea.box.set of a symbolic count with float values in its body
// (docs/design/FloatingPoint.md, 5.1): kept and encoded as its definition
// (--mem=lambda) or as the mgen term (--seam); moves keep the bits.
// CHECK: result: unsat
// FUZZ: fuzz.status: halted={{[0-9]+}} assert-failed=0 assume-blocked={{[0-9]+}} step-limit=0 error=0

!m = !sea.mem<!sea.ptr<64>, i8>

// cell t := trunc(bits(select(c, f16(t), -f16(t)))) = trunc(t)
sea.program @set_sym {
  %c = sea.nondet "c" [0] : i1
  %n = sea.nondet "n" [3] : i64
  %i = sea.nondet "i" [4] : i64
  %m0 = sea.mem.nondet "m" [1] : !m
  %c64 = sea.const 64 : i64
  %a = sea.alloca %c64 align 8 [2] : i64 -> !sea.ptr<64>
  %le = sea.icmp ule, %n, %c64 : i64
  sea.assume %le
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n {
    %w = sea.trunc %t : i64 to i16
    %f = sea.bitcast %w : i16 to f16
    %s = sea.const 0x8000 : i16
    %nw = sea.xor %w, %s : i16
    %nf = sea.bitcast %nw : i16 to f16
    %g = sea.select %c, %f, %nf : f16
    %gi = sea.bitcast %g : f16 to i16
    %v = sea.trunc %gi : i16 to i8
    sea.yield %v : i8
  } inplace : !m
  %lt = sea.icmp ult, %i, %n : i64
  sea.assume %lt
  %q = sea.ptr.add %a, %i : !sea.ptr<64>, i64
  %x = sea.load %m1[%q] : !m -> i8
  %e = sea.trunc %i : i64 to i8
  %ok = sea.icmp eq, %x, %e : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
