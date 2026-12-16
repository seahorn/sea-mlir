// RUN: sea-vc %s --program=nan 2>&1 | FileCheck %s --check-prefix=NAN
// RUN: sea-vc %s --program=sat 2>&1 | FileCheck %s --check-prefix=SAT
// RUN: %if bitwuzla %{ sea-vc %s --program=nan --solver=bitwuzla 2>&1 | FileCheck %s --check-prefix=NAN %}
// RUN: %if bitwuzla %{ sea-vc %s --program=sat --solver=bitwuzla 2>&1 | FileCheck %s --check-prefix=SAT %}
// Models whose run produces a NaN or saturates a conversion
// (docs/design/FloatingPoint.md, 7.3): the VC's result bits are the
// environment's canonical NaN and the saturated bound, and the replay
// computes the same (validate: mismatches=0).
// NAN: replay: assert-failed
// NAN: print: s = nan : f32 (0x7fc00000)
// NAN: validate: checked={{[1-9][0-9]*}} mismatches=0 dontcare=0
// NAN: result: sat
// SAT: interp.fp-to-int-saturated
// SAT: replay: assert-failed
// SAT: print: r = 127
// SAT: validate: checked={{[1-9][0-9]*}} mismatches=0 dontcare=0
// SAT: result: sat

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  // x + y is never a NaN: false; whatever the inputs (NaNs with payloads
  // included), the result is 0x7FC00000
  sea.program @nan {
    %x = sea.nondet "x" [0] : f32
    %y = sea.nondet "y" [1] : f32
    %s = sea.fp.add to_nearest_even %x, %y : f32
    sea.print "s" %s : f32
    %n = sea.fp.class %s [nan] : f32
    %t = sea.const true
    %ok = sea.xor %n, %t : i1
    sea.assert %ok
    sea.halt
  }
  // a plain to_si of a value of at least 1000 to i8 saturates to 127
  sea.program @sat {
    %x = sea.nondet "x" [0] : f32
    %k = sea.const 1000.0 : f32
    %big = sea.fp.cmp oge, %x, %k : f32
    sea.assume %big
    %r = sea.fp.to_si toward_zero %x : f32 to i8
    sea.print "r" %r : i8
    %max = sea.const 127 : i8
    %ok = sea.icmp ne, %r, %max : i8
    sea.assert %ok
    sea.halt
  }
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
