// RUN: sea-vc %s --smt2 > %t.plain 2>/dev/null
// RUN: sea-vc %s --smt2 --x-rewrite-bench=2 > %t.bench 2>%t.err
// RUN: diff %t.plain %t.bench
// RUN: FileCheck %s < %t.err

// --x-rewrite-bench (include/sea/Expr/RewriteBench.hh) measures the
// --simplify rules on the query before --vc-canonical-sums and leaves the
// query alone: the SMT-LIB is the same with it. The query here is not
// simplified (no --simplify), so the rules fire; their output is a normal
// form (a fresh rewriter fires nothing on it) and every run returns the
// same term.
// CHECK: rwbench.bases: registered=0 in-query=0
// CHECK: rwbench.reps: 2
// CHECK: rwbench.rules-fired: {{[1-9][0-9]*}}
// CHECK: rwbench.deterministic: 1
// CHECK: rwbench.fixpoint-fired: 0
// CHECK: rwbench.dag-before: {{[0-9]+}} edges={{[0-9]+}}
// CHECK: rwbench.op-before: bvadd
sea.program @p {
  %x = sea.nondet "f" [0] : i8
  %y = sea.nondet "f" [1] : i8
  %c1 = sea.const 1 : i8
  %a = sea.add %x, %c1 : i8
  %b = sea.add %y, %x : i8
  %s = sea.add %a, %b : i8
  %c0 = sea.const 0 : i8
  %e = sea.icmp eq, %s, %c0 : i8
  sea.assume %e
  %ok = sea.icmp ne, %y, %c0 : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
