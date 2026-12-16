// RUN: not sea-vc %s --terms 2>&1 | FileCheck %s --check-prefix=TERMS
// RUN: not sea-vc %s --solver=arena 2>&1 | FileCheck %s --check-prefix=ARENA
// RUN: %if yices %{ not sea-vc %s --solver=yices 2>&1 | FileCheck %s --check-prefix=YICES %}
// RUN: %if bitwuzla %{ not sea-vc %s --solver=bitwuzla 2>&1 | FileCheck %s --check-prefix=BITWUZLA %}
// RUN: not sea-vc %s --seam 2>&1 | FileCheck %s --check-prefix=REWRITE
// RUN: not sea-vc %s --simplify 2>&1 | FileCheck %s --check-prefix=REWRITE
// RUN: not sea-vc %s --z3-logic=QF_BV 2>&1 | FileCheck %s --check-prefix=LOGIC
// RUN: not sea-vc %s --z3-logic=QF_ABV 2>&1 | FileCheck %s --check-prefix=LOGIC
// RUN: sea-vc %s --z3-logic=QF_BVFP | FileCheck %s --check-prefix=OK
// RUN: sea-vc %s --z3-logic=ALL | FileCheck %s --check-prefix=OK
// The sea.fp ops encoded with FP terms (the arithmetic ops and the
// conversions, docs/design/FloatingPoint.md, 7.3) are refused before
// encoding where only z3 takes them: other backends and --terms
// (vc.fp-solver), the rewriter (vc.fp-rewrite: --seam, --simplify), and a
// --z3-logic without FP (vc.fp-logic). test/VC/fp/bits-solvers.mlir: the
// compares and classes, which need no FP term, run everywhere.
// TERMS: sea.fp.fma is encoded with floating-point terms, which --terms does not take{{.*}}[vc.fp-solver]
// ARENA: sea.fp.fma is encoded with floating-point terms, which --solver=arena does not take{{.*}}[vc.fp-solver]
// YICES: sea.fp.fma is encoded with floating-point terms, which --solver=yices does not take{{.*}}[vc.fp-solver]
// BITWUZLA: sea.fp.fma is encoded with floating-point terms, which --solver=bitwuzla does not take{{.*}}[vc.fp-solver]
// REWRITE: sea.fp.fma is encoded with floating-point terms: --seam / --simplify do not take them yet{{.*}}[vc.fp-rewrite]
// LOGIC: sea.fp.fma is encoded with floating-point terms: --z3-logic={{QF_A?BV}} has no FP theory{{.*}}[vc.fp-logic]
// OK: result: unsat

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.program @p {
    %x = sea.nondet "x" [0] : f16
    %lt = sea.fp.cmp olt, %x, %x : f16
    %f = sea.fp.fma to_nearest_even %x, %x, %x : f16
    %fb = sea.bitcast %f : f16 to i16
    %ok = sea.icmp eq, %fb, %fb : i16
    %t = sea.const true
    %nlt = sea.xor %lt, %t : i1
    %all = sea.and %ok, %nlt : i1
    sea.assert %all
    sea.halt
  }
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
