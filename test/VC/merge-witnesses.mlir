// RUN: sea-vc %s --program=apart --lower --seam --box-all-expand=0 --merge-witnesses | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --program=apart --lower --seam --box-all-expand=0 | FileCheck %s --check-prefix=PLAIN
// RUN: sea-vc %s --program=overlap --lower --seam --box-all-expand=0 --merge-witnesses --replay-original | FileCheck %s --check-prefixes=SAT,RO
// RUN: sea-vc %s --program=overlap --lower --box-all-expand=0 --merge-witnesses | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --program=overlap --lower --box-all-expand=0 --merge-witnesses --split-asserts 2>&1 | FileCheck %s --check-prefix=SPLIT
// RUN: sea-vc %s --program=overlap --lower --box-all-expand=0 --merge-witnesses --reach 2>&1 | FileCheck %s --check-prefix=REACH
// RUN: sea-vc %s --program=apart --lower --seam --ackermannize=off --check-inb --box-all-expand=0 --merge-witnesses 2>&1 | FileCheck %s --check-prefix=JOB -DJOB=--check-inb
// RUN: sea-vc %s --program=apart --lower --check-align --box-all-expand=0 --merge-witnesses 2>&1 | FileCheck %s --check-prefix=JOB -DJOB=--check-align
// RUN: sea-vc %s --program=apart --lower --check-ptr-index --box-all-expand=0 --merge-witnesses 2>&1 | FileCheck %s --check-prefix=JOB -DJOB=--check-ptr-index
// RUN: sea-vc %s --program=apart --lower --check-shadow-start --box-all-expand=0 --merge-witnesses 2>&1 | FileCheck %s --check-prefix=JOB -DJOB=--check-shadow-start
// RUN: sea-vc %s --program=apart --lower --range-fold=check --box-all-expand=0 --merge-witnesses 2>&1 | FileCheck %s --check-prefix=JOB -DJOB=--range-fold=check
// RUN: sea-vc %s --program=apart --lower --seam --ptr-companion=check --box-all-expand=0 --merge-witnesses 2>&1 | FileCheck %s --check-prefix=JOB -DJOB=--ptr-companion=check
// RUN: sea-vc %s --program=apart --lower --seam --seam-check-inb-premise --box-all-expand=0 --merge-witnesses 2>&1 | FileCheck %s --check-prefix=JOB -DJOB=--seam-check-inb-premise
// RUN: sea-vc %S/box-all-bounds.mlir --program=empty_keeps_path --lower --merge-witnesses | FileCheck %s --check-prefix=BSAT
// RUN: sea-vc %S/box-all-bounds.mlir --program=step --lower --merge-witnesses | FileCheck %s --check-prefix=BSAT
// RUN: sea-vc %S/box-all-bounds.mlir --program=step_out --lower --merge-witnesses | FileCheck %s --check-prefix=BUNSAT
// RUN: sea-vc %S/box-all-bounds.mlir --program=step_edge --lower --merge-witnesses | FileCheck %s --check-prefix=BUNSAT
// RUN: sea-vc %S/box-all-bounds.mlir --program=two --lower --merge-witnesses | FileCheck %s --check-prefixes=BSAT,TWO
// RUN: sea-vc %S/box-all-bounds.mlir --program=two_out --lower --merge-witnesses | FileCheck %s --check-prefix=BUNSAT
// RUN: sea-vc %s --program=apart --lower --seam --merge-witnesses | FileCheck %s --check-prefix=IMPLIED
// RUN: sea-vc %s --program=apart --lower --seam --merge-witnesses --box-all-expand=16 | FileCheck %s --check-prefix=EXPLICIT
// RUN: sea-vc %s --program=rows --lower --seam --merge-witnesses | FileCheck %s --check-prefix=ROWS
// RUN: sea-vc %s --program=rows_bad --lower --seam --merge-witnesses --replay-original | FileCheck %s --check-prefix=RSAT
// sea-vc --merge-witnesses (docs/design/WitnessMerge.md): K = 4 claims
// that the bytes [s + 16k + d, +8) (s = 16t) of an object are unmarked after marks
// at [16k, +8): with d = 8 (apart) unsat, with d = 4 (overlap) sat. The
// box indices become one witness, re-indexed so that every claim reads the
// marks at one address; the sat replays on the merged program and on the
// original (which evaluates each whole box, and may fail an earlier
// claim first: match=other-assert, still a counterexample of the original).
// The witness form of box-all-bounds.mlir's boxes (bounds that are values,
// lower bounds and steps, an empty box, two dimensions: two witnesses of
// one claim, never one nondet) has their verdicts.
// BSAT: vc.box-all: {{.*}}guarded=0 {{.*}}witness=
// TWO: vc.merge-witnesses: {{.*}}merged=0 {{.*}}witnesses=2
// BSAT: replay: assert-failed
// BSAT: validate: {{.*}} mismatches=0
// BSAT: result: sat
// BUNSAT: result: unsat
// --merge-witnesses implies --box-all-expand=0 (the constant 8-cell claims
// are merged, not expanded); an explicit --box-all-expand wins.
// IMPLIED: vc.box-all: {{.*}}expand-max=0 expanded=0 {{.*}}witness=4
// IMPLIED: vc.merge-witnesses: {{.*}}merged=4
// IMPLIED: result: unsat
// EXPLICIT: vc.box-all: {{.*}}expand-max=16 expanded=4 {{.*}}witness=0
// EXPLICIT: vc.merge-witnesses: {{.*}}merged=0
// EXPLICIT: result: unsat
// UNSAT: vc.box-all: {{.*}}witness=4
// UNSAT: vc.merge-witnesses: {{.*}}merged=4 {{.*}}reindexed=4 shared=1
// UNSAT: result: unsat
// PLAIN-NOT: vc.merge-witnesses
// PLAIN: result: unsat
// SAT: vc.merge-witnesses: {{.*}}merged=4
// SAT: replay: assert-failed
// SAT: validate: {{.*}} mismatches=0
// RO: replay.original: status=assert-failed {{.*}}match={{yes|other-assert}}
// SAT: result: sat
// SPLIT: Warning: --merge-witnesses is not run with --split-asserts {{.*}}[vc.merge-witnesses-job]
// SPLIT-NOT: vc.merge-witnesses:
// REACH: Warning: --merge-witnesses is not run with --reach {{.*}}[vc.merge-witnesses-job]
// REACH-NOT: vc.merge-witnesses:
// The jobs that drop or assume the asserts, or check addresses of their
// own, run without the merge.
// JOB: Warning: --merge-witnesses is not run with [[JOB]] {{.*}}[vc.merge-witnesses-job]
// JOB-NOT: vc.merge-witnesses:
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @apart {
  %sz = sea.const 256 : i64
  %z8 = sea.const 0 : i8
  %one = sea.const 1 : i8
  %len = sea.const 8 : i64
  %a = sea.alloca %sz align 8 [0] label "obj" : i64 -> !sea.ptr<64>
  %g0 = sea.mem.const %z8 : !m
  %oa0 = sea.const 0 : i64
  %pa0 = sea.ptr.add %a, %oa0 : !sea.ptr<64>, i64
  %g1 = sea.memset %g0[%pa0], %one, %len inplace : !m
  %oa1 = sea.const 16 : i64
  %pa1 = sea.ptr.add %a, %oa1 : !sea.ptr<64>, i64
  %g2 = sea.memset %g1[%pa1], %one, %len inplace : !m
  %oa2 = sea.const 32 : i64
  %pa2 = sea.ptr.add %a, %oa2 : !sea.ptr<64>, i64
  %g3 = sea.memset %g2[%pa2], %one, %len inplace : !m
  %oa3 = sea.const 48 : i64
  %pa3 = sea.ptr.add %a, %oa3 : !sea.ptr<64>, i64
  %g4 = sea.memset %g3[%pa3], %one, %len inplace : !m
  %t = sea.nondet "t" [1] : i64
  %tmax = sea.const 4 : i64
  %tok = sea.icmp ult, %t, %tmax : i64
  sea.assume %tok
  %c16 = sea.const 16 : i64
  %s = sea.mul %t, %c16 : i64
  %cb0 = sea.const 8 : i64
  %ob0 = sea.add %s, %cb0 : i64
  %pb0 = sea.ptr.add %a, %ob0 : !sea.ptr<64>, i64
  %all0 = sea.box.all (%i) = (0) to (%len) {
    %p = sea.ptr.add %pb0, %i : !sea.ptr<64>, i64
    %x = sea.load %g4[%p] : !m -> i8
    %e = sea.icmp eq, %x, %z8 : i8
    sea.yield %e
  }
  sea.assert %all0
  %cb1 = sea.const 24 : i64
  %ob1 = sea.add %s, %cb1 : i64
  %pb1 = sea.ptr.add %a, %ob1 : !sea.ptr<64>, i64
  %all1 = sea.box.all (%i) = (0) to (%len) {
    %p = sea.ptr.add %pb1, %i : !sea.ptr<64>, i64
    %x = sea.load %g4[%p] : !m -> i8
    %e = sea.icmp eq, %x, %z8 : i8
    sea.yield %e
  }
  sea.assert %all1
  %cb2 = sea.const 40 : i64
  %ob2 = sea.add %s, %cb2 : i64
  %pb2 = sea.ptr.add %a, %ob2 : !sea.ptr<64>, i64
  %all2 = sea.box.all (%i) = (0) to (%len) {
    %p = sea.ptr.add %pb2, %i : !sea.ptr<64>, i64
    %x = sea.load %g4[%p] : !m -> i8
    %e = sea.icmp eq, %x, %z8 : i8
    sea.yield %e
  }
  sea.assert %all2
  %cb3 = sea.const 56 : i64
  %ob3 = sea.add %s, %cb3 : i64
  %pb3 = sea.ptr.add %a, %ob3 : !sea.ptr<64>, i64
  %all3 = sea.box.all (%i) = (0) to (%len) {
    %p = sea.ptr.add %pb3, %i : !sea.ptr<64>, i64
    %x = sea.load %g4[%p] : !m -> i8
    %e = sea.icmp eq, %x, %z8 : i8
    sea.yield %e
  }
  sea.assert %all3
  sea.halt
}

sea.program @overlap {
  %sz = sea.const 256 : i64
  %z8 = sea.const 0 : i8
  %one = sea.const 1 : i8
  %len = sea.const 8 : i64
  %a = sea.alloca %sz align 8 [0] label "obj" : i64 -> !sea.ptr<64>
  %g0 = sea.mem.const %z8 : !m
  %oa0 = sea.const 0 : i64
  %pa0 = sea.ptr.add %a, %oa0 : !sea.ptr<64>, i64
  %g1 = sea.memset %g0[%pa0], %one, %len inplace : !m
  %oa1 = sea.const 16 : i64
  %pa1 = sea.ptr.add %a, %oa1 : !sea.ptr<64>, i64
  %g2 = sea.memset %g1[%pa1], %one, %len inplace : !m
  %oa2 = sea.const 32 : i64
  %pa2 = sea.ptr.add %a, %oa2 : !sea.ptr<64>, i64
  %g3 = sea.memset %g2[%pa2], %one, %len inplace : !m
  %oa3 = sea.const 48 : i64
  %pa3 = sea.ptr.add %a, %oa3 : !sea.ptr<64>, i64
  %g4 = sea.memset %g3[%pa3], %one, %len inplace : !m
  %t = sea.nondet "t" [1] : i64
  %tmax = sea.const 4 : i64
  %tok = sea.icmp ult, %t, %tmax : i64
  sea.assume %tok
  %c16 = sea.const 16 : i64
  %s = sea.mul %t, %c16 : i64
  %cb0 = sea.const 4 : i64
  %ob0 = sea.add %s, %cb0 : i64
  %pb0 = sea.ptr.add %a, %ob0 : !sea.ptr<64>, i64
  %all0 = sea.box.all (%i) = (0) to (%len) {
    %p = sea.ptr.add %pb0, %i : !sea.ptr<64>, i64
    %x = sea.load %g4[%p] : !m -> i8
    %e = sea.icmp eq, %x, %z8 : i8
    sea.yield %e
  }
  sea.assert %all0
  %cb1 = sea.const 20 : i64
  %ob1 = sea.add %s, %cb1 : i64
  %pb1 = sea.ptr.add %a, %ob1 : !sea.ptr<64>, i64
  %all1 = sea.box.all (%i) = (0) to (%len) {
    %p = sea.ptr.add %pb1, %i : !sea.ptr<64>, i64
    %x = sea.load %g4[%p] : !m -> i8
    %e = sea.icmp eq, %x, %z8 : i8
    sea.yield %e
  }
  sea.assert %all1
  %cb2 = sea.const 36 : i64
  %ob2 = sea.add %s, %cb2 : i64
  %pb2 = sea.ptr.add %a, %ob2 : !sea.ptr<64>, i64
  %all2 = sea.box.all (%i) = (0) to (%len) {
    %p = sea.ptr.add %pb2, %i : !sea.ptr<64>, i64
    %x = sea.load %g4[%p] : !m -> i8
    %e = sea.icmp eq, %x, %z8 : i8
    sea.yield %e
  }
  sea.assert %all2
  %cb3 = sea.const 52 : i64
  %ob3 = sea.add %s, %cb3 : i64
  %pb3 = sea.ptr.add %a, %ob3 : !sea.ptr<64>, i64
  %all3 = sea.box.all (%i) = (0) to (%len) {
    %p = sea.ptr.add %pb3, %i : !sea.ptr<64>, i64
    %x = sea.load %g4[%p] : !m -> i8
    %e = sea.icmp eq, %x, %z8 : i8
    sea.yield %e
  }
  sea.assert %all3
  sea.halt
}

// A row base r = obj + 64 * row (row a nondet), written by a box.set and
// memsets relative to r; two claims over [r + o, +4) each, re-indexed to
// r (the base their chains share): unsat; with one claim expecting a wrong
// value (rows_bad) sat, replayed on the merged program and the original.
// ROWS: vc.merge-witnesses: {{.*}}merged=2 {{.*}}reindexed=2 shared=1
// ROWS: result: unsat
// RSAT: vc.merge-witnesses: {{.*}}merged=2 {{.*}}reindexed=2 shared=1
// RSAT: replay: assert-failed
// RSAT: validate: {{.*}} mismatches=0
// RSAT: replay.original: status=assert-failed {{.*}}match={{yes|other-assert}}
// RSAT: result: sat
sea.program @rows {
  %size = sea.const 512 : i64
  %w = sea.const 64 : i64
  %nrows = sea.const 8 : i64
  %n = sea.const 4 : i64
  %z8 = sea.const 0 : i8
  %one = sea.const 1 : i64
  %obj = sea.alloca %size align 8 [0] label "tile" : i64 -> !sea.ptr<64>
  %r = sea.nondet "r" [1] : i64
  %rok = sea.icmp ult, %r, %nrows : i64
  sea.assume %rok
  %s = sea.mul %r, %w : i64
  %row = sea.ptr.add %obj, %s : !sea.ptr<64>, i64
  %g0 = sea.mem.const %z8 : !m
  %g1 = sea.box.set %g0[%row] (%t) = 0 to %w {
    %y = sea.add %t, %one : i64
    %z = sea.trunc %y : i64 to i8
    sea.yield %z : i8
  } inplace : !m
  %mo0 = sea.const 0 : i64
  %mp0 = sea.ptr.add %row, %mo0 : !sea.ptr<64>, i64
  %mv0 = sea.const 1 : i8
  %m0 = sea.memset %g1[%mp0], %mv0, %one inplace : !m
  %mo1 = sea.const 1 : i64
  %mp1 = sea.ptr.add %row, %mo1 : !sea.ptr<64>, i64
  %mv1 = sea.const 2 : i8
  %m1 = sea.memset %m0[%mp1], %mv1, %one inplace : !m
  %mo2 = sea.const 2 : i64
  %mp2 = sea.ptr.add %row, %mo2 : !sea.ptr<64>, i64
  %mv2 = sea.const 3 : i8
  %m2 = sea.memset %m1[%mp2], %mv2, %one inplace : !m
  %mo3 = sea.const 3 : i64
  %mp3 = sea.ptr.add %row, %mo3 : !sea.ptr<64>, i64
  %mv3 = sea.const 4 : i8
  %m3 = sea.memset %m2[%mp3], %mv3, %one inplace : !m
  %o0 = sea.const 0 : i64
  %q0 = sea.ptr.add %row, %o0 : !sea.ptr<64>, i64
  %all0 = sea.box.all (%i) = (0) to (%n) {
    %p = sea.ptr.add %q0, %i : !sea.ptr<64>, i64
    %x = sea.load %m3[%p] : !m -> i8
    %j = sea.add %o0, %i : i64
    %c1 = sea.const 1 : i64
    %j1 = sea.add %j, %c1 : i64
    %v = sea.trunc %j1 : i64 to i8
    %eq = sea.icmp eq, %x, %v : i8
    sea.yield %eq
  }
  sea.assert %all0
  %o1 = sea.const 32 : i64
  %q1 = sea.ptr.add %row, %o1 : !sea.ptr<64>, i64
  %all1 = sea.box.all (%i) = (0) to (%n) {
    %p = sea.ptr.add %q1, %i : !sea.ptr<64>, i64
    %x = sea.load %m3[%p] : !m -> i8
    %j = sea.add %o1, %i : i64
    %c1 = sea.const 1 : i64
    %j1 = sea.add %j, %c1 : i64
    %v = sea.trunc %j1 : i64 to i8
    %eq = sea.icmp eq, %x, %v : i8
    sea.yield %eq
  }
  sea.assert %all1
  sea.halt
}

sea.program @rows_bad {
  %size = sea.const 512 : i64
  %w = sea.const 64 : i64
  %nrows = sea.const 8 : i64
  %n = sea.const 4 : i64
  %z8 = sea.const 0 : i8
  %one = sea.const 1 : i64
  %obj = sea.alloca %size align 8 [0] label "tile" : i64 -> !sea.ptr<64>
  %r = sea.nondet "r" [1] : i64
  %rok = sea.icmp ult, %r, %nrows : i64
  sea.assume %rok
  %s = sea.mul %r, %w : i64
  %row = sea.ptr.add %obj, %s : !sea.ptr<64>, i64
  %g0 = sea.mem.const %z8 : !m
  %g1 = sea.box.set %g0[%row] (%t) = 0 to %w {
    %y = sea.add %t, %one : i64
    %z = sea.trunc %y : i64 to i8
    sea.yield %z : i8
  } inplace : !m
  %mo0 = sea.const 0 : i64
  %mp0 = sea.ptr.add %row, %mo0 : !sea.ptr<64>, i64
  %mv0 = sea.const 1 : i8
  %m0 = sea.memset %g1[%mp0], %mv0, %one inplace : !m
  %mo1 = sea.const 1 : i64
  %mp1 = sea.ptr.add %row, %mo1 : !sea.ptr<64>, i64
  %mv1 = sea.const 2 : i8
  %m1 = sea.memset %m0[%mp1], %mv1, %one inplace : !m
  %mo2 = sea.const 2 : i64
  %mp2 = sea.ptr.add %row, %mo2 : !sea.ptr<64>, i64
  %mv2 = sea.const 3 : i8
  %m2 = sea.memset %m1[%mp2], %mv2, %one inplace : !m
  %mo3 = sea.const 3 : i64
  %mp3 = sea.ptr.add %row, %mo3 : !sea.ptr<64>, i64
  %mv3 = sea.const 4 : i8
  %m3 = sea.memset %m2[%mp3], %mv3, %one inplace : !m
  %o0 = sea.const 0 : i64
  %q0 = sea.ptr.add %row, %o0 : !sea.ptr<64>, i64
  %all0 = sea.box.all (%i) = (0) to (%n) {
    %p = sea.ptr.add %q0, %i : !sea.ptr<64>, i64
    %x = sea.load %m3[%p] : !m -> i8
    %j = sea.add %o0, %i : i64
    %c1 = sea.const 1 : i64
    %j1 = sea.add %j, %c1 : i64
    %v = sea.trunc %j1 : i64 to i8
    %eq = sea.icmp eq, %x, %v : i8
    sea.yield %eq
  }
  sea.assert %all0
  %o1 = sea.const 32 : i64
  %q1 = sea.ptr.add %row, %o1 : !sea.ptr<64>, i64
  %all1 = sea.box.all (%i) = (0) to (%n) {
    %p = sea.ptr.add %q1, %i : !sea.ptr<64>, i64
    %x = sea.load %m3[%p] : !m -> i8
    %j = sea.add %o1, %i : i64
    %c1 = sea.const 2 : i64
    %j1 = sea.add %j, %c1 : i64
    %v = sea.trunc %j1 : i64 to i8
    %eq = sea.icmp eq, %x, %v : i8
    sea.yield %eq
  }
  sea.assert %all1
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
