// The mgen term (docs/design/BoxSet.md, "SeaM"): with --seam a sea.box.set
// of a data memory (exact layout, 64-bit index) or of a shadow memory with
// an address index is one term, and a read over it is decided once:
//  - @hit: a constant count, a read at the
//    start: the body at 0 (row.mgen-hit);
//  - @skip: a constant count, a read past the run (mem.in-exact) and one of another object
//    (cmp.diff-base, A-SEP): the memory below (row.mgen-skip);
//  - @empty: a run of no cells (mem.empty; the count is a constant);
//  - @unaligned: stride 4, a read at start + 2 is in no cell
//    (row.mgen-skip-unaligned, no premise); a read at start + 4 * i is
//    aligned by its shape (no alignment test left: one count test);
//  - @sym / @sym_bad: a read at a symbolic index, one ite (row.mgen); the
//    bug is sat and replays;
//  - @split: a constant count, an ite address, one leaf in the run and one
//    in another object (row.mgen-split);
//  - @const: a body without the index on a byte memory is an mset
//    (mem.gen-const);
//  - @not_fired: a read at a symbolic offset with a symbolic count (no
//    extent: ARM has no interval for it): no hit, no skip.
// Every count reaches mgen by default; the runs name --seam-box-set=all.
// No mgen reaches the solver; every firing is valid (--seam-check).
// RUN: sea-vc %s --lower --seam --seam-box-set=all --seam-stats --seam-check --program=hit 2>&1 | FileCheck %s --check-prefixes=HIT,VALID
// RUN: sea-vc %s --lower --seam --seam-box-set=all --seam-stats --seam-check --program=skip 2>&1 | FileCheck %s --check-prefixes=SKIP,VALID
// RUN: sea-vc %s --lower --seam --seam-box-set=all --seam-stats --seam-check --program=empty 2>&1 | FileCheck %s --check-prefixes=EMPTY,VALID
// RUN: sea-vc %s --lower --seam --seam-stats --seam-check --program=unaligned 2>&1 | FileCheck %s --check-prefixes=UNAL,VALID
// RUN: sea-vc %s --lower --seam --seam-stats --seam-check --program=sym 2>&1 | FileCheck %s --check-prefixes=SYM,VALID
// RUN: sea-vc %s --lower --seam --seam-stats --program=sym_bad 2>&1 | FileCheck %s --check-prefix=BAD
// RUN: sea-vc %s --lower --seam --seam-box-set=all --seam-stats --seam-check --program=split 2>&1 | FileCheck %s --check-prefixes=SPLIT,VALID
// RUN: sea-vc %s --lower --seam --seam-stats --seam-check --program=const 2>&1 | FileCheck %s --check-prefixes=CONST,VALID
// RUN: sea-vc %s --lower --seam --seam-stats --seam-check --program=not_fired 2>&1 | FileCheck %s --check-prefixes=NOTF,VALID
// RUN: sea-vc %s --lower --seam --dag-stats --program=sym 2>&1 | FileCheck %s --check-prefix=DAG
// With the rewriting off the boundary translates the reads (the read
// equation), same verdicts.
// RUN: sea-vc %s --lower --seam --seam-stats --seam-row-expand=0 --program=sym 2>&1 | FileCheck %s --check-prefix=ROW0
// RUN: sea-vc %s --lower --seam --seam-row-expand=0 --program=sym_bad 2>&1 | FileCheck %s --check-prefix=BAD
// REQUIRES: z3

// HIT: seam.rule.row.mgen-hit: 1
// HIT: result: unsat
// SKIP-DAG: seam.rule.row.mgen-skip: 2
// SKIP-DAG: seam.rule.premise.a-sep:
// SKIP-DAG: seam.rule.cmp.diff-base:
// SKIP-DAG: seam.rule.mem.in-exact:
// SKIP: result: unsat
// EMPTY-DAG: seam.rule.row.mgen-skip: 1
// EMPTY-DAG: seam.rule.mem.empty: 1
// EMPTY: result: unsat
// UNAL-DAG: seam.rule.row.mgen-skip-unaligned: 1
// UNAL-DAG: seam.rule.mem.gen-unaligned: 1
// UNAL-DAG: seam.rule.mem.gen-aligned-shape: 1
// UNAL-DAG: seam.rule.row.mgen: 1
// UNAL: result: unsat
// SYM-NOT: row.mgen-hit
// SYM: seam.rule.row.mgen: 1
// SYM: result: unsat
// BAD: replay: assert-failed
// BAD: validate: {{.*}} mismatches=0
// BAD: result: sat
// SPLIT-DAG: seam.rule.row.mgen-split: 1
// SPLIT-DAG: seam.rule.row.mgen-hit: 1
// SPLIT-DAG: seam.rule.row.mgen-skip: 1
// SPLIT: result: unsat
// CONST-DAG: seam.rule.mem.gen-const: 1
// CONST-DAG: seam.rule.row.mset: 1
// CONST-NOT: row.mgen
// CONST: result: unsat
// NOTF-NOT: row.mgen-hit
// NOTF-NOT: row.mgen-skip
// NOTF: seam.rule.row.mgen: 1
// NOTF: result: unsat
// DAG-NOT: vc.dag-op: mgen
// DAG: result: unsat
// ROW0: seam.rule.memop.translated: {{[1-9]}}
// ROW0: result: unsat
// VALID: seam-check: firings={{[0-9]+}} checked={{[0-9]+}} valid={{[0-9]+}} invalid=0 unknown=0 unexpressible=0 covered=0 failed=0

!m = !sea.mem<!sea.ptr<64>, i8>
!s = !sea.mem<!sea.addr<64>, i16, keyed>

// 200 cells: the cell at the start is the body at 0
sea.program @hit {
  %n = sea.const 200 : i64
  %m0 = sea.mem.nondet "m" [1] : !m
  %c512 = sea.const 512 : i64
  %a = sea.alloca %c512 align 8 [2] : i64 -> !sea.ptr<64>
  %c5 = sea.const 5 : i64
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n {
    %v0 = sea.add %t, %c5 : i64
    %v = sea.trunc %v0 : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  %y = sea.load %m1[%a] : !m -> i8
  %c5b = sea.const 5 : i8
  %ok = sea.icmp eq, %y, %c5b : i8
  sea.assert %ok
  sea.halt
}

// a read past the run and a read of another object: the memory below
sea.program @skip {
  %n = sea.const 200 : i64
  %m0 = sea.mem.nondet "m" [1] : !m
  %c512 = sea.const 512 : i64
  %a = sea.alloca %c512 align 8 [2] : i64 -> !sea.ptr<64>
  %b = sea.alloca %c512 align 8 [3] : i64 -> !sea.ptr<64>
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  %c300 = sea.const 300 : i64
  %p = sea.ptr.add %a, %c300 : !sea.ptr<64>, i64
  %y = sea.load %m1[%p] : !m -> i8
  %y0 = sea.load %m0[%p] : !m -> i8
  %ok1 = sea.icmp eq, %y, %y0 : i8
  %z = sea.load %m1[%b] : !m -> i8
  %z0 = sea.load %m0[%b] : !m -> i8
  %ok2 = sea.icmp eq, %z, %z0 : i8
  %ok = sea.and %ok1, %ok2 : i1
  sea.assert %ok
  sea.halt
}

// a constant count of 0: nothing written
sea.program @empty {
  %c0 = sea.const 0 : i64
  %i = sea.nondet "i" [0] : i64
  %m0 = sea.mem.nondet "m" [1] : !m
  %c512 = sea.const 512 : i64
  %a = sea.alloca %c512 align 8 [2] : i64 -> !sea.ptr<64>
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %c0 {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  %p = sea.ptr.add %a, %i : !sea.ptr<64>, i64
  %y = sea.load %m1[%p] : !m -> i8
  %y0 = sea.load %m0[%p] : !m -> i8
  %ok = sea.icmp eq, %y, %y0 : i8
  sea.assert %ok
  sea.halt
}

// stride 4 on a keyed shadow memory, cell t holds t + 1: start + 2 is no
// cell (still 0); start + 4 * i, i < n, is cell i
sea.program @unaligned {
  %n = sea.nondet "n" [0] : i64
  %i = sea.nondet "i" [1] : i64
  %d0 = sea.nondet "d" [2] : i64
  %d = sea.addr.from_int %d0 : i64 to !sea.addr<64>
  %z = sea.const 0 : i16
  %s0 = sea.mem.const %z shadow : !s
  %one = sea.const 1 : i64
  %s1 = sea.box.set %s0[%d] (%t) = 0 to %n stride 4 {
    %t1 = sea.add %t, %one : i64
    %v = sea.trunc %t1 : i64 to i16
    sea.yield %v : i16
  } inplace : !s
  %c2 = sea.const 2 : i64
  %p = sea.addr.add %d, %c2 : !sea.addr<64>, i64
  %y = sea.load %s1[%p] : !s -> i16
  %ok1 = sea.icmp eq, %y, %z : i16
  %lt = sea.icmp ult, %i, %n : i64
  %c1g = sea.const 4611686018427387904 : i64
  %small = sea.icmp ult, %i, %c1g : i64
  %pre = sea.and %lt, %small : i1
  sea.assume %pre
  %c4 = sea.const 4 : i64
  %o = sea.mul %i, %c4 : i64
  %q = sea.addr.add %d, %o : !sea.addr<64>, i64
  %w = sea.load %s1[%q] : !s -> i16
  %i1 = sea.add %i, %one : i64
  %e = sea.trunc %i1 : i64 to i16
  %ok2 = sea.icmp eq, %w, %e : i16
  %ok = sea.and %ok1, %ok2 : i1
  sea.assert %ok
  sea.halt
}

// a ramp read at a symbolic index i < n
sea.program @sym {
  %n = sea.nondet "n" [0] : i64
  %i = sea.nondet "i" [1] : i64
  %m0 = sea.mem.nondet "m" [2] : !m
  %c64 = sea.const 64 : i64
  %a = sea.alloca %c64 align 8 [3] : i64 -> !sea.ptr<64>
  %c1 = sea.icmp ule, %n, %c64 : i64
  sea.assume %c1
  %c5 = sea.const 5 : i64
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n {
    %v0 = sea.add %t, %c5 : i64
    %v = sea.trunc %v0 : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  %c2 = sea.icmp ult, %i, %n : i64
  sea.assume %c2
  %q = sea.ptr.add %a, %i : !sea.ptr<64>, i64
  %x = sea.load %m1[%q] : !m -> i8
  %e0 = sea.add %i, %c5 : i64
  %e = sea.trunc %e0 : i64 to i8
  %ok = sea.icmp eq, %x, %e : i8
  sea.assert %ok
  sea.halt
}

// the same with a wrong claim (i + 6): sat, replayed
sea.program @sym_bad {
  %n = sea.nondet "n" [0] : i64
  %i = sea.nondet "i" [1] : i64
  %m0 = sea.mem.nondet "m" [2] : !m
  %c64 = sea.const 64 : i64
  %a = sea.alloca %c64 align 8 [3] : i64 -> !sea.ptr<64>
  %c1 = sea.icmp ule, %n, %c64 : i64
  sea.assume %c1
  %c5 = sea.const 5 : i64
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n {
    %v0 = sea.add %t, %c5 : i64
    %v = sea.trunc %v0 : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  %c2 = sea.icmp ult, %i, %n : i64
  sea.assume %c2
  %q = sea.ptr.add %a, %i : !sea.ptr<64>, i64
  %x = sea.load %m1[%q] : !m -> i8
  %c6 = sea.const 6 : i64
  %e0 = sea.add %i, %c6 : i64
  %e = sea.trunc %e0 : i64 to i8
  %ok = sea.icmp eq, %x, %e : i8
  sea.assert %ok
  sea.halt
}

// an ite address: a + 1 (in the run) or b (another object)
sea.program @split {
  %n = sea.const 200 : i64
  %c = sea.nondet "c" [1] : i1
  %m0 = sea.mem.nondet "m" [2] : !m
  %c512 = sea.const 512 : i64
  %a = sea.alloca %c512 align 8 [3] : i64 -> !sea.ptr<64>
  %b = sea.alloca %c512 align 8 [4] : i64 -> !sea.ptr<64>
  %c1 = sea.const 1 : i64
  %a1 = sea.ptr.add %a, %c1 : !sea.ptr<64>, i64
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  %p = sea.select %c, %a1, %b : !sea.ptr<64>
  %y = sea.load %m1[%p] : !m -> i8
  %z0 = sea.load %m0[%b] : !m -> i8
  %one = sea.const 1 : i8
  %e = sea.select %c, %one, %z0 : i8
  %ok = sea.icmp eq, %y, %e : i8
  sea.assert %ok
  sea.halt
}

// a body without the index, byte cells: an mset
sea.program @const {
  %n = sea.nondet "n" [0] : i64
  %i = sea.nondet "i" [1] : i64
  %m0 = sea.mem.nondet "m" [2] : !m
  %c64 = sea.const 64 : i64
  %a = sea.alloca %c64 align 8 [3] : i64 -> !sea.ptr<64>
  %c1 = sea.icmp ule, %n, %c64 : i64
  sea.assume %c1
  %c7 = sea.const 7 : i8
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n {
    sea.yield %c7 : i8
  } inplace : !m
  %c2 = sea.icmp ult, %i, %n : i64
  sea.assume %c2
  %q = sea.ptr.add %a, %i : !sea.ptr<64>, i64
  %x = sea.load %m1[%q] : !m -> i8
  %ok = sea.icmp eq, %x, %c7 : i8
  sea.assert %ok
  sea.halt
}

// a symbolic count and offset: nothing is decided (the read's offset is
// not a numeral, the count has no bound)
sea.program @not_fired {
  %n = sea.nondet "n" [0] : i64
  %i = sea.nondet "i" [1] : i64
  %m0 = sea.mem.nondet "m" [2] : !m
  %c64 = sea.const 64 : i64
  %a = sea.alloca %c64 align 8 [3] : i64 -> !sea.ptr<64>
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  %c2 = sea.icmp uge, %i, %n : i64
  %c3 = sea.icmp ult, %i, %c64 : i64
  %c4 = sea.and %c2, %c3 : i1
  sea.assume %c4
  %q = sea.ptr.add %a, %i : !sea.ptr<64>, i64
  %x = sea.load %m1[%q] : !m -> i8
  %x0 = sea.load %m0[%q] : !m -> i8
  %ok = sea.icmp eq, %x, %x0 : i8
  sea.assert %ok
  sea.halt
}
// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
