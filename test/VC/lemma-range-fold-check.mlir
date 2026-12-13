// --range-fold=check on a module with lemmas keeps the lowering of the
// fold run (assert requires; assume ensures), not the implication of the
// syntactic check jobs (docs/design/Lemmas.md, "The paranoid jobs"): the
// paranoid job must check the folds the fold run makes. Here the fold run
// settles `x <u 20` by the ensures `x <u 16` (icmp=1); the job checks that
// fold (checks=2). On the implication form (sea-lower-lemmas
// mode=assume-implication) the comparison is not settled and the job has
// no check (IMP): a job lowered that way would not cover the fold.
// RUN: sea-vc %s --lower --range-fold=on | FileCheck %s --check-prefix=ON
// RUN: sea-vc %s --lower --range-fold=check | FileCheck %s --check-prefix=CHECK
// RUN: sea-opt %s --sea-lower-lemmas=mode=assume-implication -o %t.imp.mlir
// RUN: sea-vc %t.imp.mlir --lower --range-fold=check | FileCheck %s --check-prefix=IMP
// ON: vc.range-fold: mode=on {{.*}}icmp=1
// CHECK: vc.range-fold: mode=check {{.*}}checks=2 {{.*}}icmp=1
// CHECK: result: unsat
// IMP: vc.range-fold: mode=check {{.*}}checks=0 {{.*}}icmp=0

// valid: x == 0 implies x < 16
sea.lemma @zero requires {
^bb0(%x: i64):
  %c0 = sea.const 0 : i64
  %ok = sea.icmp eq, %x, %c0 : i64
  sea.yield %ok
} body {
^bb0(%x: i64):
  sea.lemma.end
} ensures {
^bb0(%x: i64):
  %c16 = sea.const 16 : i64
  %ok = sea.icmp ult, %x, %c16 : i64
  sea.yield %ok
}

sea.program @main {
  %x = sea.nondet "x" [0] : i64
  sea.apply @zero(%x : i64)
  %c20 = sea.const 20 : i64
  %lt = sea.icmp ult, %x, %c20 : i64
  %a = sea.const 1 : i8
  %b = sea.const 2 : i8
  %s = sea.select %lt, %a, %b : i8
  %ok = sea.icmp eq, %s, %a : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
