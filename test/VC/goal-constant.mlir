// RUN: sea-vc --program=const_true %s 2>&1 | FileCheck %s --check-prefix=CONST
// RUN: sea-vc --program=const_true --lower %s 2>&1 | FileCheck %s --check-prefix=CONST
// RUN: sea-vc --program=self_eq %s 2>&1 | FileCheck %s --check-prefix=CONST
// RUN: sea-vc --program=self_eq --lower %s 2>&1 | FileCheck %s --check-prefix=CONST
// RUN: sea-vc --program=self_eq --seam %s 2>&1 | FileCheck %s --check-prefix=CONST
// RUN: sea-vc --program=blocked --lower %s 2>&1 | FileCheck %s --check-prefix=NOASSERT
// RUN: sea-vc --program=real --lower --range-fold=on %s 2>&1 | FileCheck %s --check-prefix=CONST
// RUN: sea-vc --program=real --lower %s 2>&1 | FileCheck %s --check-prefix=REAL
// RUN: sea-vc --program=real --seam %s 2>&1 | FileCheck %s --check-prefix=REAL
// RUN: sea-vc --program=self_eq --lower --brunch-stats %s 2>&1 | FileCheck %s --check-prefix=BRUNCH
// RUN: sea-vc --program=self_eq --lower %s > %t.txt 2>/dev/null
// RUN: sea-vc --program=self_eq --lower --format=jsonl %s > %t.jsonl 2>/dev/null
// RUN: %python %sea_src_root/utils/jsonl-check.py --text %t.txt --jsonl %t.jsonl
// RUN: FileCheck %s --check-prefix=JSONL < %t.jsonl
// RUN: sea-vc --program=self_eq --lower --reach --reach-keep-sites %s 2>/dev/null | FileCheck %s --check-prefix=KEEP

// A safety goal decided before the solver: each assertion true as
// encoded (cause=folded: by the lowering's folds, which may use the
// program's facts, as --range-fold does from the assume of @real, or by
// identity), or none reachable (cause=no-assert). sea-vc says so on stdout
// (vc.goal-constant), with --lower or without; the verdict and
// the exit status stay those of an unsat.

// CONST: {{^}}vc.goal-constant: true cause=folded{{$}}
// CONST: result: unsat

// NOASSERT: {{^}}vc.goal-constant: true cause=no-assert{{$}}
// NOASSERT: result: unsat

// A claim the solver decides: no such line.
// REAL-NOT: vc.goal-constant
// REAL: result: unsat

// Under --reach the assert that folded to true is a reach-site marker
// with cond=true (--reach-keep-sites).
// KEEP: op=sea.print {{.*}} site={{[0-9]+}} of=sea.assert cond=true
// KEEP-NOT: vc.goal-constant

// BRUNCH: BRUNCH_STAT vc.goal-constant true
// BRUNCH: BRUNCH_STAT vc.goal-constant-cause folded

// JSONL: {"kind":"stat","key":"vc.goal-constant","value":"true","cause":"folded",
// JSONL: {"kind":"result","value":"unsat"

sea.program @const_true {
  %x = sea.nondet "x" [0] : i32
  %c10 = sea.const 10 : i32
  %lt = sea.icmp ult, %x, %c10 : i32
  sea.assume %lt
  %t = sea.const 1 : i1
  sea.assert %t
  sea.halt
}

// x == x: true by identity, before any fold
sea.program @self_eq {
  %x = sea.nondet "x" [0] : i32
  %y = sea.add %x, %x : i32
  %ok = sea.icmp eq, %y, %y : i32
  sea.assert %ok
  sea.halt
}

// the assert's block is never reached once the lowering folds the
// assume: no guarantee is left
sea.program @blocked {
  %x = sea.nondet "x" [0] : i32
  %f = sea.const 0 : i1
  sea.assume %f
  %c10 = sea.const 10 : i32
  %lt = sea.icmp ult, %x, %c10 : i32
  sea.assert %lt
  sea.halt
}

sea.program @real {
  %x = sea.nondet "x" [0] : i32
  %c10 = sea.const 10 : i32
  %lt = sea.icmp ult, %x, %c10 : i32
  sea.assume %lt
  %c20 = sea.const 20 : i32
  %ok = sea.icmp ult, %x, %c20 : i32
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
