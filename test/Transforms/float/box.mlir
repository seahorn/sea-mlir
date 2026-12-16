// RUN: sea-run %s --program=set --input=0=1 | FileCheck %s --check-prefix=HALT
// RUN: sea-vc %s --program=set --lower | FileCheck %s --check-prefix=UNSAT
// RUN: sea-run %s --program=all --fuzz=50 --seed=1 | FileCheck %s --check-prefix=FUZZ
// RUN: sea-vc %s --program=all --lower | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --program=all --lower --box-all-expand=8 | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --program=all_bad --lower | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --program=all_bad --lower --merge-witnesses | FileCheck %s --check-prefix=SAT

// Float values in sea.box.set and sea.box.all bodies
// (docs/design/FloatingPoint.md, 5.1): moved as bits; the bodies are
// cloned by sea-expand-box-set and sea-lower-box-all, encoded directly by
// --mem=lambda and --seam (mgen; box-symbolic.mlir), and run in sea-run.
// HALT: status: halted
// FUZZ: fuzz.status: halted=50 assert-failed=0
// UNSAT: result: unsat
// SAT: replay: assert-failed
// SAT: validate: checked={{[0-9]+}} mismatches=0
// SAT: result: sat

!m = !sea.mem<!sea.ptr<64>, i8>

// cell t := trunc(bits(select(c, f16(t), -f16(t)))) = trunc(t) either way
// in the low byte (the sign is bit 15)
sea.program @set {
  %c = sea.nondet "c" [0] : i1
  %m0 = sea.mem.nondet "m" [1] : !m
  %c8 = sea.const 8 : i64
  %a = sea.alloca %c8 align 8 [2] : i64 -> !sea.ptr<64>
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %c8 {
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
  %c5 = sea.const 5 : i64
  %q = sea.ptr.add %a, %c5 : !sea.ptr<64>, i64
  %x = sea.load %m1[%q] : !m -> i8
  %e = sea.const 5 : i8
  %ok = sea.icmp eq, %x, %e : i8
  sea.assert %ok
  sea.halt
}

// every word read as f32 and back keeps its bits
sea.program @all {
  %c = sea.nondet "c" [0] : i1
  %k = sea.nondet "k" [1] : f32
  %m0 = sea.mem.nondet "m" [2] : !m
  %c32 = sea.const 32 : i64
  %c8 = sea.const 8 : i64
  %a = sea.alloca %c32 align 4 [3] : i64 -> !sea.ptr<64>
  %all = sea.box.all (%i) = (0) to (%c8) {
    %c4 = sea.const 4 : i64
    %o = sea.mul %i, %c4 : i64
    %p = sea.ptr.add %a, %o : !sea.ptr<64>, i64
    %w = sea.load %m0[%p] : !m -> i32
    %f = sea.bitcast %w : i32 to f32
    %g = sea.select %c, %f, %f : f32
    %gi = sea.bitcast %g : f32 to i32
    %e = sea.icmp eq, %gi, %w : i32
    sea.yield %e
  }
  sea.assert %all
  sea.halt
}

// false: a word may hold the NaN with payload 1
sea.program @all_bad {
  %m0 = sea.mem.nondet "m" [2] : !m
  %c32 = sea.const 32 : i64
  %c8 = sea.const 8 : i64
  %a = sea.alloca %c32 align 4 [3] : i64 -> !sea.ptr<64>
  %all = sea.box.all (%i) = (0) to (%c8) {
    %c4 = sea.const 4 : i64
    %o = sea.mul %i, %c4 : i64
    %p = sea.ptr.add %a, %o : !sea.ptr<64>, i64
    %w = sea.load %m0[%p] : !m -> i32
    %f = sea.bitcast %w : i32 to f32
    %gi = sea.bitcast %f : f32 to i32
    %n = sea.const 0x7FC00001 : i32
    %e = sea.icmp ne, %gi, %n : i32
    sea.yield %e
  }
  sea.assert %all
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
