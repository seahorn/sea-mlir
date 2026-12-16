// RUN: sea-vc %s --program=holds | FileCheck %s --check-prefix=HOLDS
// RUN: sea-vc %s --program=fails | FileCheck %s --check-prefix=FAILS
// RUN: %if yices %{ sea-vc %s --program=holds --solver=yices | FileCheck %s --check-prefix=HOLDS %}
// RUN: %if yices %{ sea-vc %s --program=fails --solver=yices | FileCheck %s --check-prefix=FAILS %}
// RUN: %if bitwuzla %{ sea-vc %s --program=holds --solver=bitwuzla | FileCheck %s --check-prefix=HOLDS %}
// RUN: sea-vc %s --program=holds --solver=arena | FileCheck %s --check-prefix=HOLDS
// RUN: sea-vc %s --program=holds --seam | FileCheck %s --check-prefix=HOLDS
// RUN: sea-vc %s --program=fails --simplify | FileCheck %s --check-prefix=FAILS
// RUN: sea-vc %s --program=holds --terms | FileCheck %s --check-prefix=TERMS
// sea.fp.cmp, sea.fp.class and sea.bitcast are bit-vector logic in the VC
// (docs/design/FloatingPoint.md, 7.3, D22): no FP term, so every backend,
// the rewriter and --terms take them. @holds: compares agree with the
// classes and with each other; @fails: a false one, replayed.
// HOLDS: fp.env: nan=canonical denormal=ieee fp_to_int=saturate
// HOLDS: result: unsat
// FAILS: replay: assert-failed
// FAILS: validate: checked={{[1-9][0-9]*}} mismatches=0
// FAILS: result: sat
// TERMS: sea-terms 1
// TERMS-NOT: fp.

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.program @holds {
    %a = sea.nondet "a" [0] : f32
    %b = sea.nondet "b" [1] : f32
    %t = sea.const true
    // uno a, b == class nan a or class nan b
    %uno = sea.fp.cmp uno, %a, %b : f32
    %na = sea.fp.class %a [nan] : f32
    %nb = sea.fp.class %b [nan] : f32
    %nab = sea.or %na, %nb : i1
    %c1 = sea.icmp eq, %uno, %nab : i1
    // ole == olt or oeq; une == not oeq
    %ole = sea.fp.cmp ole, %a, %b : f32
    %olt = sea.fp.cmp olt, %a, %b : f32
    %oeq = sea.fp.cmp oeq, %a, %b : f32
    %lte = sea.or %olt, %oeq : i1
    %c2 = sea.icmp eq, %ole, %lte : i1
    %une = sea.fp.cmp une, %a, %b : f32
    %noeq = sea.xor %oeq, %t : i1
    %c3 = sea.icmp eq, %une, %noeq : i1
    // +0 oeq -0, and a zero is in [zero]
    %pz = sea.const 0.0 : f32
    %nz = sea.const -0.0 : f32
    %c4 = sea.fp.cmp oeq, %pz, %nz : f32
    // the sign bit decides between [ninf, nnormal, nsubnormal, nzero] and
    // the positive classes, for a non-NaN value
    %ai = sea.bitcast %a : f32 to i32
    %zero = sea.const 0 : i32
    %neg = sea.icmp slt, %ai, %zero : i32
    %ncls = sea.fp.class %a [ninf, nnormal, nsubnormal, nzero] : f32
    %same = sea.icmp eq, %neg, %ncls : i1
    %c5 = sea.or %same, %na : i1
    %c12 = sea.and %c1, %c2 : i1
    %c34 = sea.and %c3, %c4 : i1
    %c1234 = sea.and %c12, %c34 : i1
    %ok = sea.and %c1234, %c5 : i1
    sea.assert %ok
    sea.halt
  }
  // a <= b or b <= a: false (a NaN)
  sea.program @fails {
    %a = sea.nondet "a" [0] : bf16
    %b = sea.nondet "b" [1] : bf16
    %ab = sea.fp.cmp ole, %a, %b : bf16
    %ba = sea.fp.cmp ole, %b, %a : bf16
    %ok = sea.or %ab, %ba : i1
    sea.assert %ok
    sea.halt
  }
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
