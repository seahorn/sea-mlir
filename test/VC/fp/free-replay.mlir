// RUN: sea-vc %s --program=arith 2>&1 | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --program=conv 2>&1 | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --program=arith --reach 2>&1 | FileCheck %s --check-prefix=REACH
// RUN: sea-vc %s --program=conv --reach 2>&1 | FileCheck %s --check-prefix=REACH
// RUN: sea-vc %s --program=arith --mem=lambda --stats > %t.arith 2>&1
// RUN: FileCheck %s --check-prefix=SAT < %t.arith
// RUN: FileCheck %s --check-prefix=LAMBDA < %t.arith
// RUN: sea-vc %s --program=conv --mem=lambda --stats > %t.conv 2>&1
// RUN: FileCheck %s --check-prefix=SAT < %t.conv
// RUN: FileCheck %s --check-prefix=LAMBDA < %t.conv
// RUN: sea-vc %s --program=stored --lower --mem=lambda --stats > %t.stored 2>&1
// RUN: FileCheck %s --check-prefix=SAT < %t.stored
// RUN: FileCheck %s --check-prefix=LAMBDA < %t.stored
// RUN: sea-vc %s --program=stored --lower --mem=lambda --lambda-final-simplify 2>&1 | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --program=stored --lower 2>&1 | FileCheck %s --check-prefix=SAT
// RUN: %if bitwuzla %{ sea-vc %s --program=arith --solver=bitwuzla 2>&1 | FileCheck %s --check-prefix=SATBZ %}
// RUN: %if bitwuzla %{ sea-vc %s --program=arith --reach --solver=bitwuzla 2>&1 | FileCheck %s --check-prefix=REACH %}
// RUN: %if bitwuzla %{ sea-vc %s --program=conv --reach --solver=bitwuzla 2>&1 | FileCheck %s --check-prefix=REACH %}
// RUN: %if bitwuzla %{ sea-vc %s --program=stored --lower --solver=bitwuzla 2>&1 | FileCheck %s --check-prefix=SATBZ %}

// A sat answer whose model leaves the inputs of an FP op free: z3's
// evaluation of the op's term is partial and holds FP forms (an fp numeral
// for the float constant 1.5 and for the bounds of to_si) that the
// read-back does not have. The value is not fixed by the model: replay and
// --reach count it as a don't-care, never read it back (docs/design/
// FloatingPoint.md, 7.3). Under --mem=lambda, z3's simplification of a
// written value whose result has an FP subterm keeps the value as written
// (lambda.simplify.fp-kept). Under Bitwuzla, whose model completes every
// input, the result bits of an op the query does not contain are fresh
// bits the check never constrained: the model is completed by the bits of
// the op's value (MarshalBitwuzla.hh, bz_fp_bits), so every value is
// compared, no don't-care.
// SAT-NOT: Error
// SAT: replay: assert-failed
// SAT: validate: checked={{[0-9]+}} mismatches=0 dontcare={{[1-9][0-9]*}}
// SAT: result: sat
// SATBZ-NOT: Error
// SATBZ: replay: assert-failed
// SATBZ: validate: checked={{[0-9]+}} mismatches=0 dontcare=0
// SATBZ: result: sat
// REACH-NOT: Error
// REACH: reach: {{.*}} reachable op=sea.assert replay=reached
// REACH: reach.summary: targets=1 reachable=1
// LAMBDA: lambda.simplify.fp-kept: {{[1-9][0-9]*}}

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.program @arith {
    %x = sea.nondet "x" [0] : f32
    %y = sea.nondet "y" [1] : f32
    %i = sea.nondet "i" [2] : i8
    %c = sea.const 1.5 : f32
    %s = sea.fp.add to_nearest_even %x, %c : f32
    %m = sea.fp.mul to_nearest_even %s, %y : f32
    %z = sea.const 0 : i8
    %ok = sea.icmp ne, %i, %z : i8
    sea.assert %ok
    sea.halt
  }
  sea.program @conv {
    %x = sea.nondet "x" [0] : f32
    %i = sea.nondet "i" [2] : i8
    %s = sea.fp.to_si toward_zero %x : f32 to i8
    %m = sea.add %s, %i : i8
    %z = sea.const 0 : i8
    %ok = sea.icmp ne, %i, %z : i8
    sea.assert %ok
    sea.halt
  }
  // a float result in memory: every later memory value has an FP subterm
  sea.program @stored {
    %m0 = sea.mem.nondet "m" [0] : !sea.mem<!sea.ptr<64>, i8>
    %n = sea.const 8 : i64
    %q = sea.alloca %n align 4 [1] : i64 -> !sea.ptr<64>
    %x = sea.nondet "x" [2] : f32
    %i = sea.nondet "i" [3] : i8
    %c = sea.const 1.5 : f32
    %s = sea.fp.add to_nearest_even %x, %c : f32
    %b = sea.bitcast %s : f32 to i32
    %m1 = sea.store %m0[%q], %b inplace : !sea.mem<!sea.ptr<64>, i8>, i32
    %four = sea.const 4 : i64
    %q4 = sea.ptr.add %q, %four : !sea.ptr<64>, i64
    %k = sea.const 7 : i32
    %m2 = sea.store %m1[%q4], %k inplace : !sea.mem<!sea.ptr<64>, i8>, i32
    %w = sea.load %m2[%q] : !sea.mem<!sea.ptr<64>, i8> -> i32
    sea.print "w" %w : i32
    %z = sea.const 0 : i8
    %ok = sea.icmp ne, %i, %z : i8
    sea.assert %ok
    sea.halt
  }
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
