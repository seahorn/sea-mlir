// sea-vc --reach on a module with lemmas (docs/design/Lemmas.md, "sea-vc"):
// the targets are those of the lowered program, the obligation branches
// included, named by their locations (name=lemma.<L>.<label>,
// apply.<L>.<k>.requires / .ensures). Every program gets every lemma's
// obligation; the runs below look at one lemma each.
// - @plain: the requires of @inc is satisfiable, so its guide and its
//   ensures are reached, and so is the point after its application.
// - @plain: the requires of @odd (2x = 1 at 8 bits) is unsatisfiable: its
//   guide and its ensures are unreachable, a vacuous lemma.
// - @contra: the ensures of @small (x < 128, a false lemma) contradicts the
//   context (x >= 200) at its application: the point after it is
//   unreachable, while the lemma's own ensures is reached (the program's
//   own run finds it false).
// The unreachable answers rest on the obligations
// (assume.lemma-obligations). A witness replays on the program after
// sea-lower-lemmas. --split-asserts on the R_T: the parts drop
// sea.lemmas, and the job lists lemma-obligations in under=.
// RUN: sea-vc %s --program=plain --lower --reach | FileCheck %s --check-prefix=PLAIN
// RUN: sea-vc %s --program=contra --lower --reach | FileCheck %s --check-prefix=CONTRA
// RUN: sea-vc %s --program=contra --lower | FileCheck %s --check-prefix=SAFETY
// RUN: rm -rf %t.w && sea-vc %s --program=plain --lower --reach --reach-witness=%t.w > /dev/null
// RUN: cat %t.w/*.txt | FileCheck %s --check-prefix=WITNESS
// RUN: sea-vc %s --program=plain --lower --reach --format=jsonl | FileCheck %s --check-prefix=JSON
// --reach=blocks: the blocks of @odd's guide and ensures are
// unreachable, one with @inc's ensures is reached.
// RUN: sea-vc %s --program=plain --lower --reach=blocks | FileCheck %s --check-prefix=BLOCKS
// RUN: sea-vc %s --program=plain --lower --reach=blocks | grep -E 'name=lemma\.odd\.(nonzero|ensures)' | not grep ' reachable '
// An R_T of --reach-programs keeps no assert, so the obligations are gone:
// its answer rests on them too (the program keeps the lemmas' names,
// sea.lemmas). A program lowered by sea-lower-lemmas alone keeps them and
// its own run checks them: no such line; a job that drops the asserts
// refuses it, as it refuses the lemmas (lemma.job).
// RUN: rm -rf %t.rt && sea-vc %s --program=contra --lower --reach --reach-programs=%t.rt | FileCheck %s --check-prefix=RTLIST
// RUN: sea-vc %t.rt/reach-2.mlir --program=contra | FileCheck %s --check-prefix=RT
// RUN: sea-vc %t.rt/reach-2.mlir --program=contra --lower --split-asserts | FileCheck %s --check-prefix=RTSPLIT
// RUN: sea-opt %s --sea-lower-lemmas --mlir-print-debuginfo > %t.low.mlir
// RUN: sea-vc %t.low.mlir --program=contra --lower | FileCheck %s --check-prefix=SAFETY
// RUN: not sea-vc %t.low.mlir --program=contra --lower --check-align 2>&1 | FileCheck %s --check-prefix=JOB

// PLAIN: lemmas: count=3
// PLAIN: assume.lemma-obligations: lemmas=3
// PLAIN-DAG: reach: {{.*}} reachable {{.*}} name=apply.inc.0.ensures
// PLAIN-DAG: reach: {{.*}} reachable {{.*}} name=after.inc
// PLAIN-DAG: reach: {{.*}} reachable {{.*}} name=lemma.inc.nowrap
// PLAIN-DAG: reach: {{.*}} reachable {{.*}} name=lemma.inc.ensures
// PLAIN-DAG: reach: {{.*}} unreachable {{.*}} name=lemma.odd.nonzero
// PLAIN-DAG: reach: {{.*}} unreachable {{.*}} name=lemma.odd.ensures
// PLAIN: reach.summary:

// CONTRA: assume.lemma-obligations: lemmas=3
// CONTRA-DAG: reach: {{.*}} reachable {{.*}} name=apply.small.0.ensures
// CONTRA-DAG: reach: {{.*}} unreachable {{.*}} name=after.small
// CONTRA-DAG: reach: {{.*}} reachable {{.*}} name=lemma.small.ensures
// CONTRA: reach.summary:

// SAFETY-NOT: assume.lemma-obligations
// SAFETY: replay: assert-op: {{.*}} name=lemma.small.ensures
// SAFETY: result: sat

// WITNESS: replays on: the lowered program (sea-opt --sea-vc-lower {{.*}}(sea-opt: sea-lower-lemmas first)

// BLOCKS: assume.lemma-obligations: lemmas=3
// BLOCKS: reach: {{.*}} reachable op=block {{.*}}name=lemma.inc.ensures
// BLOCKS: reach.summary:

// RTLIST: reach.program: {{.*}}file={{.*}}reach-2.mlir {{.*}}name=after.small
// RT: assume.lemma-obligations: lemmas=3
// RT: result: unsat
// RTSPLIT: assume.lemma-obligations: lemmas=3
// RTSPLIT: split-asserts.under: {{.*}}lemma-obligations
// RTSPLIT: result: unsat

// JOB: --check-align with lemmas: {{.*}}[lemma.job]

// JSON: {"kind":"stat","key":"assume.lemma-obligations",{{.*}}"lemmas":3

sea.lemma @inc requires {
^bb0(%x: i8):
  %c100 = sea.const 100 : i8
  %ok = sea.icmp ult, %x, %c100 : i8
  sea.yield %ok
} body {
^bb0(%x: i8):
  %c1 = sea.const 1 : i8
  %y = sea.add %x, %c1 : i8
  %g = sea.icmp ugt, %y, %x : i8
  sea.assert %g loc("nowrap")
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %c1 = sea.const 1 : i8
  %c100 = sea.const 100 : i8
  %y = sea.add %x, %c1 : i8
  %ok = sea.icmp ule, %y, %c100 : i8
  sea.yield %ok
}

// vacuous: 2x is even, never 1
sea.lemma @odd requires {
^bb0(%x: i8):
  %c1 = sea.const 1 : i8
  %c2 = sea.const 2 : i8
  %d = sea.mul %x, %c2 : i8
  %ok = sea.icmp eq, %d, %c1 : i8
  sea.yield %ok
} body {
^bb0(%x: i8):
  %c0 = sea.const 0 : i8
  %g = sea.icmp ne, %x, %c0 : i8
  sea.assert %g loc("nonzero")
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %c7 = sea.const 7 : i8
  %ok = sea.icmp eq, %x, %c7 : i8
  sea.yield %ok
}

// false: x < 128 does not hold for every x
sea.lemma @small requires {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: i8):
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %c128 = sea.const 128 : i8
  %ok = sea.icmp ult, %x, %c128 : i8
  sea.yield %ok
}

sea.program @plain {
  %x = sea.nondet "x" [0] : i8
  %c50 = sea.const 50 : i8
  %lt = sea.icmp ult, %x, %c50 : i8
  sea.assume %lt
  sea.apply @inc(%x : i8)
  %c0 = sea.const 0 : i8
  %pos = sea.icmp ne, %x, %c0 : i8
  sea.assert %pos loc("after.inc")
  sea.halt
}

sea.program @contra {
  %x = sea.nondet "x" [0] : i8
  %c200 = sea.const 200 : i8
  %ge = sea.icmp uge, %x, %c200 : i8
  sea.assume %ge
  sea.apply @small(%x : i8)
  %c0 = sea.const 0 : i8
  %pos = sea.icmp ne, %x, %c0 : i8
  sea.assert %pos loc("after.small")
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
