// RUN: sea-vc --lower --unroll=3 --unroll-check-cuts %s 2>&1 | FileCheck %s
// RUN: sea-vc --lower --unroll=3 --unroll-check-cuts %s > %t.txt 2> %t.err
// RUN: sea-vc --lower --unroll=3 --unroll-check-cuts --format=jsonl %s > %t.jsonl 2> %t.jerr
// RUN: %python %sea_src_root/utils/jsonl-check.py --text %t.txt --jsonl %t.jsonl --stderr %t.err \
// RUN:   --require diag:level=warning,tag=unroll-cuts.merge-asserts.no-assertions
// RUN: not grep -q "unroll-cuts\." %t.jerr

// --unroll-check-cuts runs the cut query as a sea-vc job of its own and
// relays its diagnostics. Here the constants decide the cut: the cut query
// has no assertion left (merge-asserts.no-assertions, a constant goal),
// while the main query is a real one. The job's diagnostics and its
// vc.goal-constant line carry the prefix `unroll-cuts.`, so they cannot be
// taken for the main query's. Under --format=jsonl the job's diagnostics
// are diag records of the run's stdout, the prefix in their tag.

// CHECK-NOT: [merge-asserts.no-assertions]
// CHECK-NOT: {{^}}vc.goal-constant
// CHECK: solver-answer: unsat
// CHECK-NOT: {{^}}vc.goal-constant
// CHECK-DAG: [unroll-cuts.merge-asserts.no-assertions]
// CHECK-DAG: {{^}}unroll-cuts.vc.goal-constant: true cause=folded
// CHECK: unroll-cuts: unreachable cuts=1 reached=0
// CHECK: result: unsat
sea.program @loop {
^bb0:
  %c0 = sea.const 0 : i32
  %c1 = sea.const 1 : i32
  %c2 = sea.const 2 : i32
  %x = sea.nondet "x" [0] : i32
  %c100 = sea.const 100 : i32
  %lt = sea.icmp ult, %x, %c100 : i32
  sea.assume %lt
  sea.br ^bb1(%c0, %x : i32, i32)
^bb1(%i: i32, %acc: i32):
  %more = sea.icmp ult, %i, %c2 : i32
  sea.cond_br %more, ^bb2, ^bb3
^bb2:
  %acc2 = sea.add %acc, %c1 : i32
  %i2 = sea.add %i, %c1 : i32
  sea.br ^bb1(%i2, %acc2 : i32, i32)
^bb3:
  %c102 = sea.const 102 : i32
  %ok = sea.icmp ult, %acc, %c102 : i32
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
