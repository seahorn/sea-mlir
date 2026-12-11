// sea.box.set of a pointer-indexed shadow memory (pair keys) is one term,
// SeaM's mgen over the keys (docs/design/BoxSet.md, "Pair keys"), and agrees
// with the expansion into stores (arrays, --seam-box-set=symbolic) and the
// definition (--mem=lambda). Two 256-byte objects: a gets a ramp at stride
// 4 (cell a + 4t holds t), b a constant run of 7.
//  - @ramp: a read of a at 4i, i < 64: unsat;
//  - @ramp_bad: count 60, i < 64: sat (a + 240 .. a + 252 are 0), replayed;
//  - @other: a read of b below 64 holds 7 (a's run is skipped by
//    shadow.key-apart): unsat;
//  - @between: a + 4i + 1 is between a's cells: 0, unsat; its sat twin
//    @between_bad reads a + 4i: sat at i != 0, replayed.
// RUN: sea-vc %s --lower --seam --seam-stats --program=ramp | FileCheck %s --check-prefixes=UNSAT,GEN
// RUN: sea-vc %s --lower --seam --seam-check --program=ramp | FileCheck %s --check-prefixes=UNSAT,VALID
// RUN: sea-vc %s --lower --seam --seam-box-set=symbolic --seam-stats --program=ramp | FileCheck %s --check-prefixes=UNSAT,NOGEN
// RUN: sea-vc %s --lower --program=ramp | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --mem=lambda --program=ramp | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --seam --seam-stats --program=ramp_bad | FileCheck %s --check-prefixes=SAT,GEN
// RUN: sea-vc %s --lower --seam --seam-box-set=symbolic --program=ramp_bad | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --program=ramp_bad | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --mem=lambda --program=ramp_bad | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --seam --seam-stats --seam-check --program=other | FileCheck %s --check-prefixes=UNSAT,APART,VALID
// RUN: sea-vc %s --lower --program=other | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --mem=lambda --program=other | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --seam --seam-check --program=between | FileCheck %s --check-prefixes=UNSAT,VALID
// RUN: sea-vc %s --lower --program=between | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --mem=lambda --program=between | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --seam --program=between_bad | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --program=between_bad | FileCheck %s --check-prefix=SAT
// REQUIRES: z3

// GEN-NOT: vc.box-set-expanded
// GEN: seam.rule.row.mgen
// NOGEN-NOT: seam.rule.row.mgen
// APART: seam.rule.shadow.key-apart
// UNSAT: result: unsat
// SAT: replay: assert-failed
// SAT: validate: {{.*}} mismatches=0
// SAT: result: sat
// VALID: seam-check: firings={{[0-9]+}} checked={{[0-9]+}} valid={{[0-9]+}} invalid=0 unknown=0 unexpressible=0 covered=0 failed=0

!s = !sea.mem<!sea.ptr<64>, i8, keyed>

sea.program @ramp {
  %i = sea.nondet "i" [0] : i64
  %z = sea.const 0 : i8
  %s0 = sea.mem.const %z shadow : !s
  %c256 = sea.const 256 : i64
  %a = sea.alloca %c256 align 8 [1] : i64 -> !sea.ptr<64>
  %b = sea.alloca %c256 align 8 [2] : i64 -> !sea.ptr<64>
  %n = sea.const 64 : i64
  %s1 = sea.box.set %s0[%a] (%t) = 0 to %n stride 4 {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !s
  %c7 = sea.const 7 : i8
  %s2 = sea.box.set %s1[%b] (%t) = 0 to %n {
    sea.yield %c7 : i8
  } inplace : !s
  %lim = sea.const 64 : i64
  %in = sea.icmp ult, %i, %lim : i64
  sea.assume %in
  %c4 = sea.const 4 : i64
  %off = sea.mul %i, %c4 : i64
  %q = sea.ptr.add %a, %off : !sea.ptr<64>, i64
  %x = sea.load %s2[%q] : !s -> i8
  %it = sea.trunc %i : i64 to i8
  %ok = sea.icmp eq, %x, %it : i8
  sea.assert %ok
  sea.halt
}

sea.program @ramp_bad {
  %i = sea.nondet "i" [0] : i64
  %z = sea.const 0 : i8
  %s0 = sea.mem.const %z shadow : !s
  %c256 = sea.const 256 : i64
  %a = sea.alloca %c256 align 8 [1] : i64 -> !sea.ptr<64>
  %b = sea.alloca %c256 align 8 [2] : i64 -> !sea.ptr<64>
  %n = sea.const 60 : i64
  %s1 = sea.box.set %s0[%a] (%t) = 0 to %n stride 4 {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !s
  %c7 = sea.const 7 : i8
  %c64 = sea.const 64 : i64
  %s2 = sea.box.set %s1[%b] (%t) = 0 to %c64 {
    sea.yield %c7 : i8
  } inplace : !s
  %in = sea.icmp ult, %i, %c64 : i64
  sea.assume %in
  %c4 = sea.const 4 : i64
  %off = sea.mul %i, %c4 : i64
  %q = sea.ptr.add %a, %off : !sea.ptr<64>, i64
  %x = sea.load %s2[%q] : !s -> i8
  %it = sea.trunc %i : i64 to i8
  %ok = sea.icmp eq, %x, %it : i8
  sea.assert %ok
  sea.halt
}

sea.program @other {
  %j = sea.nondet "j" [0] : i64
  %z = sea.const 0 : i8
  %s0 = sea.mem.const %z shadow : !s
  %c256 = sea.const 256 : i64
  %a = sea.alloca %c256 align 8 [1] : i64 -> !sea.ptr<64>
  %b = sea.alloca %c256 align 8 [2] : i64 -> !sea.ptr<64>
  %n = sea.const 64 : i64
  %c7 = sea.const 7 : i8
  %s1 = sea.box.set %s0[%b] (%t) = 0 to %n {
    sea.yield %c7 : i8
  } inplace : !s
  %s2 = sea.box.set %s1[%a] (%t) = 0 to %n stride 4 {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !s
  %in = sea.icmp ult, %j, %n : i64
  sea.assume %in
  %q = sea.ptr.add %b, %j : !sea.ptr<64>, i64
  %x = sea.load %s2[%q] : !s -> i8
  %ok = sea.icmp eq, %x, %c7 : i8
  sea.assert %ok
  sea.halt
}

sea.program @between {
  %i = sea.nondet "i" [0] : i64
  %z = sea.const 0 : i8
  %s0 = sea.mem.const %z shadow : !s
  %c256 = sea.const 256 : i64
  %a = sea.alloca %c256 align 8 [1] : i64 -> !sea.ptr<64>
  %n = sea.const 64 : i64
  %s1 = sea.box.set %s0[%a] (%t) = 0 to %n stride 4 {
    %c1 = sea.const 1 : i64
    %t1 = sea.add %t, %c1 : i64
    %v = sea.trunc %t1 : i64 to i8
    sea.yield %v : i8
  } inplace : !s
  %in = sea.icmp ult, %i, %n : i64
  sea.assume %in
  %c4 = sea.const 4 : i64
  %c1 = sea.const 1 : i64
  %o4 = sea.mul %i, %c4 : i64
  %off = sea.add %o4, %c1 : i64
  %q = sea.ptr.add %a, %off : !sea.ptr<64>, i64
  %x = sea.load %s1[%q] : !s -> i8
  %ok = sea.icmp eq, %x, %z : i8
  sea.assert %ok
  sea.halt
}

sea.program @between_bad {
  %i = sea.nondet "i" [0] : i64
  %z = sea.const 0 : i8
  %s0 = sea.mem.const %z shadow : !s
  %c256 = sea.const 256 : i64
  %a = sea.alloca %c256 align 8 [1] : i64 -> !sea.ptr<64>
  %n = sea.const 64 : i64
  %s1 = sea.box.set %s0[%a] (%t) = 0 to %n stride 4 {
    %c1 = sea.const 1 : i64
    %t1 = sea.add %t, %c1 : i64
    %v = sea.trunc %t1 : i64 to i8
    sea.yield %v : i8
  } inplace : !s
  %in = sea.icmp ult, %i, %n : i64
  sea.assume %in
  %c4 = sea.const 4 : i64
  %q0 = sea.mul %i, %c4 : i64
  %q = sea.ptr.add %a, %q0 : !sea.ptr<64>, i64
  %x = sea.load %s1[%q] : !s -> i8
  %ok = sea.icmp eq, %x, %z : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
