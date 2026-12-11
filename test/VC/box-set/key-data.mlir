// A sea.box.set on a key-indexed data memory (`!sea.mem<!sea.key<w>, iC>`
// not rooted at a shadow constant): SeaM's mgen term under --seam, whose
// run has no in-bounds condition (it stays in its key's block: cells of
// other bases are apart, a carry is refused, shadow.key-step), the
// definition under
// --mem=lambda, stores under arrays; all agree with sea-run
// (docs/design/BoxSet.md, "SeaM").
// The root is nondet: outside the run the memory stays unconstrained, so
// the set states T[k + t] == f(t) as an input precondition.
//  - @pre: a read of the run at k + i, i < 16, holds 3i: unsat;
//  - @pre_bad: i <= 16 reads past the run (the nondet root): sat, replayed.
// RUN: sea-vc %s --lower --seam --seam-stats --program=pre | FileCheck %s --check-prefixes=PREM,GEN,UNSAT
// RUN: sea-vc %s --lower --seam --seam-check --program=pre | FileCheck %s --check-prefixes=UNSAT,VALID
// RUN: sea-vc %s --lower --mem=lambda --program=pre | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --seam --seam-stats --program=pre_bad | FileCheck %s --check-prefixes=GEN,SAT
// RUN: sea-vc %s --lower --mem=lambda --program=pre_bad | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --program=pre | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --program=pre_bad | FileCheck %s --check-prefix=SAT
// RUN: sea-run %s --program=pre_bad --missing=zero --input 1=15 | FileCheck %s --check-prefix=RUN-OK
// RUN: sea-run %s --program=pre_bad --missing=zero --input 1=16 | FileCheck %s --check-prefix=RUN-FAIL
// REQUIRES: z3

// one assumed access, the read; the run is none
// PREM: seam.premises: assumed accesses=1 conditions=0
// GEN-NOT: vc.box-set
// GEN: seam.rule.row.mgen
// UNSAT: result: unsat
// SAT: replay: assert-failed
// SAT: validate: {{.*}} mismatches=0
// SAT: result: sat
// RUN-OK: status: halted
// RUN-FAIL: status: assert-failed
// VALID: seam-check: firings={{[0-9]+}} checked={{[0-9]+}} valid={{[0-9]+}} invalid=0 unknown=0 unexpressible=0 covered=0 failed=0

!m = !sea.mem<!sea.key<64>, i64>

sea.program @pre {
  %a = sea.segment "stack.0" base 4096 : i64 size 128 : i64 align 8 kind "stack" : !sea.addr<64>
  %o = sea.const 0 : i65
  %k = sea.shadow.key %a, %o : !sea.addr<64>, i65 -> !sea.key<64>
  %T0 = sea.mem.nondet "T" [0] : !m
  %n = sea.const 16 : i64
  %c3 = sea.const 3 : i64
  %T1 = sea.box.set %T0[%k] (%t) = 0 to %n {
    %v = sea.mul %t, %c3 : i64
    sea.yield %v : i64
  } inplace : !m
  %i = sea.nondet "i" [1] : i64
  %in = sea.icmp ult, %i, %n : i64
  sea.assume %in
  %i65 = sea.zext %i : i64 to i65
  %ki = sea.shadow.key %a, %i65 : !sea.addr<64>, i65 -> !sea.key<64>
  %x = sea.load %T1[%ki] : !m -> i64
  %e = sea.mul %i, %c3 : i64
  %ok = sea.icmp eq, %x, %e : i64
  sea.assert %ok
  sea.halt
}

sea.program @pre_bad {
  %a = sea.segment "stack.0" base 4096 : i64 size 128 : i64 align 8 kind "stack" : !sea.addr<64>
  %o = sea.const 0 : i65
  %k = sea.shadow.key %a, %o : !sea.addr<64>, i65 -> !sea.key<64>
  %T0 = sea.mem.nondet "T" [0] : !m
  %n = sea.const 16 : i64
  %c3 = sea.const 3 : i64
  %T1 = sea.box.set %T0[%k] (%t) = 0 to %n {
    %v = sea.mul %t, %c3 : i64
    sea.yield %v : i64
  } inplace : !m
  %i = sea.nondet "i" [1] : i64
  %in = sea.icmp ule, %i, %n : i64
  sea.assume %in
  %i65 = sea.zext %i : i64 to i65
  %ki = sea.shadow.key %a, %i65 : !sea.addr<64>, i65 -> !sea.key<64>
  %x = sea.load %T1[%ki] : !m -> i64
  %e = sea.mul %i, %c3 : i64
  %ok = sea.icmp eq, %x, %e : i64
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
