// RUN: sea-vc %s --program=negzero 2>&1 | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --program=negzero --simplify 2>&1 | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --program=negzero --seam 2>&1 | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --program=roundtrip --simplify 2>&1 | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --program=roundtrip --seam 2>&1 | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --program=addneg --simplify 2>&1 | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --program=addneg --seam 2>&1 | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --program=stored --lower --seam 2>&1 | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --program=stored --lower --seam --ackermannize=off 2>&1 | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --program=stored_sat --lower --seam 2>&1 | FileCheck %s --check-prefix=SAT
// RUN: %if bitwuzla %{ sea-vc %s --program=negzero --seam --solver=bitwuzla 2>&1 | FileCheck %s --check-prefix=SAT %}
// RUN: %if bitwuzla %{ sea-vc %s --program=stored --lower --seam --solver=bitwuzla 2>&1 | FileCheck %s --check-prefix=UNSAT %}

// The rewriter of --seam and --simplify keeps the FP terms of the sea.fp
// ops opaque (docs/design/FloatingPoint.md, 7.3): no
// rule looks inside or through them, the bit-vector rules take a term with
// an FP node on top as an atom. Each answer here depends on IEEE semantics
// that a bit-level identity would get wrong:
//  - negzero: x + +0 is not x (-0 + +0 = +0; a NaN's bits become the
//    canonical NaN): sat, the model replayed;
//  - roundtrip: an i16 through f16 and back is not the integer (11 bits
//    of precision): sat;
//  - addneg: x + -0 is x for every x that is not a NaN: unsat;
//  - stored: the bits of x + y stored and read back are those of y + x
//    (one canonical NaN): unsat, through SeaM's memory rules;
//  - stored_sat: the bits read back are not those of x: sat.
// SAT-NOT: vc.fp-rewrite
// SAT: validate: {{.*}} mismatches=0
// SAT: result: sat
// UNSAT-NOT: vc.fp-rewrite
// UNSAT: result: unsat

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.program @negzero {
    %x = sea.nondet "x" [0] : f16
    %z = sea.const 0.0 : f16
    %y = sea.fp.add to_nearest_even %x, %z : f16
    %xb = sea.bitcast %x : f16 to i16
    %yb = sea.bitcast %y : f16 to i16
    %ok = sea.icmp eq, %xb, %yb : i16
    sea.assert %ok
    sea.halt
  }
  sea.program @roundtrip {
    %k = sea.nondet "k" [0] : i16
    %f = sea.fp.from_si to_nearest_even %k : i16 to f16
    %j = sea.fp.to_si toward_zero %f saturating : f16 to i16
    %ok = sea.icmp eq, %j, %k : i16
    sea.assert %ok
    sea.halt
  }
  sea.program @addneg {
    %x = sea.nondet "x" [0] : f16
    %nan = sea.fp.class %x [nan] : f16
    %t = sea.const true
    %num = sea.xor %nan, %t : i1
    sea.assume %num
    %z = sea.const -0.0 : f16
    %y = sea.fp.add to_nearest_even %x, %z : f16
    %xb = sea.bitcast %x : f16 to i16
    %yb = sea.bitcast %y : f16 to i16
    %ok = sea.icmp eq, %xb, %yb : i16
    sea.assert %ok
    sea.halt
  }
  sea.program @stored {
    %m0 = sea.mem.nondet "m" [0] : !sea.mem<!sea.ptr<64>, i8>
    %n = sea.const 4 : i64
    %q = sea.alloca %n align 2 [1] : i64 -> !sea.ptr<64>
    %x = sea.nondet "x" [2] : f16
    %y = sea.nondet "y" [3] : f16
    %s = sea.fp.add to_nearest_even %x, %y : f16
    %sb = sea.bitcast %s : f16 to i16
    %m1 = sea.store %m0[%q], %sb inplace : !sea.mem<!sea.ptr<64>, i8>, i16
    %r = sea.load %m1[%q] : !sea.mem<!sea.ptr<64>, i8> -> i16
    %t = sea.fp.add to_nearest_even %y, %x : f16
    %tb = sea.bitcast %t : f16 to i16
    %ok = sea.icmp eq, %r, %tb : i16
    sea.assert %ok
    sea.halt
  }
  sea.program @stored_sat {
    %m0 = sea.mem.nondet "m" [0] : !sea.mem<!sea.ptr<64>, i8>
    %n = sea.const 4 : i64
    %q = sea.alloca %n align 2 [1] : i64 -> !sea.ptr<64>
    %x = sea.nondet "x" [2] : f16
    %y = sea.nondet "y" [3] : f16
    %s = sea.fp.add to_nearest_even %x, %y : f16
    %sb = sea.bitcast %s : f16 to i16
    %m1 = sea.store %m0[%q], %sb inplace : !sea.mem<!sea.ptr<64>, i8>, i16
    %r = sea.load %m1[%q] : !sea.mem<!sea.ptr<64>, i8> -> i16
    %xb = sea.bitcast %x : f16 to i16
    %ok = sea.icmp eq, %r, %xb : i16
    sea.assert %ok
    sea.halt
  }
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
