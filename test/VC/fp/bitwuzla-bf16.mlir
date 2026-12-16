// RUN: %if bitwuzla %{ not sea-vc %s --program=add --solver=bitwuzla 2>&1 | FileCheck %s --check-prefix=ADD %}
// RUN: %if bitwuzla %{ not sea-vc %s --program=to_bf16 --solver=bitwuzla 2>&1 | FileCheck %s --check-prefix=TO %}
// RUN: %if bitwuzla %{ not sea-vc %s --program=from_bf16 --solver=bitwuzla 2>&1 | FileCheck %s --check-prefix=FROM %}
// RUN: %if bitwuzla %{ sea-vc %s --program=bits --solver=bitwuzla | FileCheck %s --check-prefix=BITS %}
// RUN: sea-vc %s --program=add | FileCheck %s --check-prefix=Z3
// bf16 FP terms under Bitwuzla (docs/design/FloatingPoint.md, 8 and O18):
// Bitwuzla 0.11.1 takes bf16 only when built with --fpexp, so a program
// with a bf16 operand or result of an op encoded with FP terms is refused
// before encoding, vc.fp-solver naming bf16 and --fpexp. The bf16 compares
// and classes need no FP term and run; z3 takes bf16.
// ADD: sea.fp.add is encoded with bf16 floating-point terms, which --solver=bitwuzla does not take{{.*}}--fpexp{{.*}}[vc.fp-solver]
// TO: sea.fp.convert is encoded with bf16 floating-point terms{{.*}}--fpexp{{.*}}[vc.fp-solver]
// FROM: sea.fp.to_si is encoded with bf16 floating-point terms{{.*}}--fpexp{{.*}}[vc.fp-solver]
// BITS: result: unsat
// Z3: result: unsat

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  // x + 0 never compares below x (or is unordered)
  sea.program @add {
    %x = sea.nondet "x" [0] : bf16
    %z = sea.const 0.0 : bf16
    %s = sea.fp.add to_nearest_even %x, %z : bf16
    %lt = sea.fp.cmp olt, %s, %x : bf16
    %t = sea.const true
    %ok = sea.xor %lt, %t : i1
    sea.assert %ok
    sea.halt
  }
  // f32 operand, bf16 result: x and its rounding agree on NaN-ness
  sea.program @to_bf16 {
    %x = sea.nondet "x" [0] : f32
    %r = sea.fp.convert to_nearest_even %x : f32 to bf16
    %a = sea.fp.class %x [nan] : f32
    %b = sea.fp.class %r [nan] : bf16
    %ok = sea.icmp eq, %a, %b : i1
    sea.assert %ok
    sea.halt
  }
  // bf16 operand, integer result
  sea.program @from_bf16 {
    %x = sea.nondet "x" [0] : bf16
    %r = sea.fp.to_si toward_zero %x saturating : bf16 to i8
    %ok = sea.icmp eq, %r, %r : i8
    sea.assert %ok
    sea.halt
  }
  // compares and classes only: no FP term
  sea.program @bits {
    %x = sea.nondet "x" [0] : bf16
    %eq = sea.fp.cmp oeq, %x, %x : bf16
    %nan = sea.fp.class %x [nan] : bf16
    %ok = sea.or %eq, %nan : i1
    sea.assert %ok
    sea.halt
  }
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
