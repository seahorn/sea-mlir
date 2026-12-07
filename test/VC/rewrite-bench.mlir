// RUN: sea-vc %s --program=p --smt2 > %t.plain 2>/dev/null
// RUN: sea-vc %s --program=p --smt2 --x-rewrite-bench=2 > %t.bench 2>%t.err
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

// With --seam (SeaM's memory rules, registered objects) the query is also
// unchanged: the bench runs on its own options and leaves the query alone.
// RUN: sea-vc %s --program=mem --lower --seam --smt2 > %t.seam.plain 2>/dev/null
// RUN: sea-vc %s --program=mem --lower --seam --smt2 --x-rewrite-bench=2 > %t.seam.bench 2>%t.seam.err
// RUN: diff %t.seam.plain %t.seam.bench
// RUN: FileCheck %s --check-prefix=SEAM < %t.seam.err
// SEAM: rwbench.bases: registered={{[1-9][0-9]*}}
// SEAM: rwbench.reps: 2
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
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @mem {
  %c8 = sea.const 8 : i64
  %A = sea.malloc %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [2] : !m
  %v = sea.nondet "v" [3] : i8
  %m1 = sea.store %m0[%A], %v inplace : !m, i8
  %l = sea.load %m1[%A] : !m -> i8
  %c1 = sea.const 1 : i8
  %w = sea.add %l, %c1 : i8
  %e = sea.icmp eq, %w, %v : i8
  sea.assert %e
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
