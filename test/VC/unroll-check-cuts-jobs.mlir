// RUN: sea-vc --lower --seam --ackermannize=off --unroll=4 --unroll-check-cuts --check-inb --program=inb %s 2>&1 | FileCheck %s --check-prefix=INB-COVERED
// RUN: bash -c 'sea-vc --lower --seam --ackermannize=off --unroll=3 --unroll-check-cuts --check-inb --program=inb %s > %t.inb3 2>&1; test $? -eq 9'
// RUN: FileCheck %s --check-prefix=INB-REACHED < %t.inb3
// RUN: bash -c 'sea-vc --lower --seam --ackermannize=off --unroll=3 --unroll-check-cuts --check-inb --program=inb %s > %t.inb3.txt; test $? -eq 9'
// RUN: bash -c 'sea-vc --lower --seam --ackermannize=off --unroll=3 --unroll-check-cuts --check-inb --program=inb --format=jsonl %s > %t.inb3.jsonl; test $? -eq 9'
// RUN: %python %sea_src_root/utils/jsonl-check.py --text %t.inb3.txt --jsonl %t.inb3.jsonl
// RUN: bash -c 'sea-vc --lower --seam --ackermannize=off --unroll=3 --unroll-check-cuts --check-inb --program=past_assert %s > %t.past 2>&1; test $? -eq 9'
// RUN: FileCheck %s --check-prefix=PAST < %t.past
// RUN: sea-vc --lower --unroll=3 --unroll-check-cuts --program=past_assert %s 2>&1 | FileCheck %s --check-prefix=PAST-SAFETY
// RUN: sea-vc --lower --seam --ackermannize=off --unroll=3 --unroll-check-cuts --check-inb --program=oob %s 2>&1 | FileCheck %s --check-prefix=OOB
// RUN: bash -c 'sea-vc --lower --seam --ackermannize=off --unroll=3 --unroll-check-cuts --check-inb --program=inb --unroll-loops-out=%t.inb.loops %s > /dev/null 2>&1; test $? -eq 9'
// RUN: FileCheck %s --check-prefix=LOOPS < %t.inb.loops

// RUN: bash -c 'sea-vc --lower --unroll=3 --unroll-check-cuts --reach --program=inb %s > %t.reach3 2>&1; test $? -eq 9'
// RUN: FileCheck %s --check-prefix=REACH-REACHED < %t.reach3
// RUN: bash -c 'sea-vc --lower --unroll=3 --unroll-check-cuts --reach --program=inb %s > %t.reach3.txt; test $? -eq 9'
// RUN: bash -c 'sea-vc --lower --unroll=3 --unroll-check-cuts --reach --program=inb --format=jsonl %s > %t.reach3.jsonl; test $? -eq 9'
// RUN: %python %sea_src_root/utils/jsonl-check.py --text %t.reach3.txt --jsonl %t.reach3.jsonl
// RUN: sea-vc --lower --unroll=4 --unroll-check-cuts --reach --program=inb %s 2>&1 | FileCheck %s --check-prefix=REACH-COVERED
// RUN: sea-vc --lower --unroll=3 --unroll-check-cuts --reach --program=blocked %s 2>&1 | FileCheck %s --check-prefix=REACH-BLOCKED
// RUN: sea-vc --lower --unroll=3 --reach --program=blocked %s 2>&1 | FileCheck %s --check-prefix=REACH-NOCHECK
// RUN: sea-vc --lower --unroll=3 --unroll-check-cuts --reach --program=folded %s 2>&1 | FileCheck %s --check-prefix=REACH-FOLDED
// RUN: bash -c 'sea-vc --lower --unroll=3 --unroll-check-cuts --reach --program=inb --unroll-loops-out=%t.reach.loops %s > /dev/null 2>&1; test $? -eq 9'
// RUN: FileCheck %s --check-prefix=LOOPS < %t.reach.loops
// RUN: bash -c 'sea-vc --lower --unroll=3 --unroll-check-cuts --reach --reach-rlimit=1 --program=inb %s > %t.rlimit 2>&1; test $? -eq 3'
// RUN: FileCheck %s --check-prefix=REACH-UNKNOWN < %t.rlimit

// RUN: not sea-vc --lower --unroll=3 --unroll-check-cuts --check-align --program=inb %s 2>&1 | FileCheck %s --check-prefix=ALIGN
// RUN: not sea-vc --lower --unroll=3 --unroll-check-cuts --check-ptr-index --program=inb %s 2>&1 | FileCheck %s --check-prefix=PTRINDEX
// RUN: not sea-vc --lower --unroll=3 --unroll-check-cuts --check-ptr-index --check-ptr-index-assume-asserts --program=inb %s 2>&1 | FileCheck %s --check-prefix=ASSUMEASSERTS
// RUN: not sea-vc --lower --unroll=3 --unroll-check-cuts --range-fold=check --program=inb %s 2>&1 | FileCheck %s --check-prefix=RANGEFOLD
// RUN: not sea-vc --lower --seam --unroll=3 --unroll-check-cuts --ptr-companion=check --program=inb %s 2>&1 | FileCheck %s --check-prefix=COMPANION
// RUN: not sea-vc --lower --unroll=3 --unroll-check-cuts --reach=blocks --program=inb %s 2>&1 | FileCheck %s --check-prefix=BLOCKS
// RUN: not sea-vc --lower --unroll=3 --unroll-check-cuts --reach --reach-fold-facts --program=inb %s 2>&1 | FileCheck %s --check-prefix=FOLDFACTS
// RUN: not sea-vc --lower --unroll=3 --unroll-check-cuts --reach --reach-programs=%t.rp --program=inb %s 2>&1 | FileCheck %s --check-prefix=RPROGRAMS
// RUN: not sea-vc --lower --unroll=3 --unroll-check-cuts --vcgen-only --program=inb %s 2>&1 | FileCheck %s --check-prefix=NOANSWER
// RUN: not sea-vc --lower --unroll=3 --unroll-check-cuts --smt2 --program=inb %s 2>&1 | FileCheck %s --check-prefix=NOANSWER
// RUN: not sea-vc --lower --unroll=3 --unroll-check-cuts --x-cut-query-arg=--check-align --program=inb %s 2>&1 | FileCheck %s --check-prefix=HOOK
// RUN: not sea-vc --lower --unroll=3 --unroll-check-cuts --reach --x-cut-query-arg=--seam --program=inb %s 2>&1 | FileCheck %s --check-prefix=HOOKREACH
// RUN: not sea-vc --lower --unroll=3 --unroll-check-cuts --reach --x-cut-query-from-round=1 --program=inb %s 2>&1 | FileCheck %s --check-prefix=HOOKREACH

// --unroll-check-cuts with a job (docs/design/Unroll.md, "Composition
// with a job"): the cut check asks whether an execution the job considers
// reaches a cut. --check-inb: the cut query is made of the instrumented
// program (the bounds checks assumed, the program's asserts dropped as
// the job drops them), after an unsat of the job. --reach: the cuts are
// targets of the reach run itself.

// The loop runs n <= 3 times over a 3-byte object: every access is in
// bounds. At bound 4 every execution is covered: the bound is discharged
// (no assume.unroll-bound, no unroll-bound in under=).
// INB-COVERED-NOT: assume.unroll-bound
// INB-COVERED: unroll-cuts: unreachable cuts=1 reached=0
// INB-COVERED-NOT: unroll-bound
// INB-COVERED: check-inb.discharges: a-inb a-sep a-null a-nowrap under=
// INB-COVERED-NOT: unroll-bound
// INB-COVERED: result: unsat
// At bound 3 the head's 4th execution is cut: the checks are discharged
// within the bound only (under= keeps unroll-bound), the run is unknown,
// status 9.
// INB-REACHED-NOT: assume.unroll-bound
// INB-REACHED: check-inb.parts: {{.*}} sat=0
// INB-REACHED: unroll-bound-reached: head=1 ctx=[3]
// INB-REACHED: unroll-cuts: reached cuts=1 reached=1
// INB-REACHED: check-inb.discharges: a-inb {{.*}}under={{.*}}unroll-bound
// INB-REACHED: result: unknown
// Reach: the assert and the cut are reachable; the cut makes the run
// status 9 (the answers of unreachable targets would hold only within the
// bound), and the reachable targets stand.
// REACH-REACHED-NOT: assume.unroll-bound
// REACH-REACHED: reach: {{.*}} reachable op=sea.assert
// REACH-REACHED: reach.summary:
// REACH-REACHED: unroll-bound-reached: head=1 ctx=[3]
// REACH-REACHED: unroll-cuts: reached cuts=1 reached=1
// REACH-COVERED-NOT: assume.unroll-bound
// REACH-COVERED: reach.summary:
// REACH-COVERED: unroll-cuts: unreachable cuts=1 reached=0
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @inb {
  %i = seaimp.var "i" [0] : !seaimp.var<i32>
  %mem = seaimp.var "mem" [2] : !seaimp.var<!m>
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %n = sea.nondet "n" [5] : i32
  %three = sea.const 3 : i32
  %le = sea.icmp ule, %n, %three : i32
  sea.assume %le
  %c3 = sea.const 3 : i64
  %p = seaimp.alloca %mem, %c3 align 1 [3] : !seaimp.var<!m>, i64 -> !sea.ptr<64>
  seaimp.set %i, %z : !seaimp.var<i32>
  sea.br ^h
^h:
  %iv = seaimp.get %i : !seaimp.var<i32>
  %c = sea.icmp ult, %iv, %n : i32
  sea.cond_br %c, ^body, ^exit
^body:
  %iv64 = sea.zext %iv : i32 to i64
  %q = sea.ptr.add %p, %iv64 : !sea.ptr<64>, i64
  %b = seaimp.load %mem[%q] : !seaimp.var<!m> -> i8
  %one8 = sea.const 1 : i8
  %b1 = sea.add %b, %one8 : i8
  seaimp.store %mem[%q], %b1 : !seaimp.var<!m>, i8
  %i1 = sea.add %iv, %one : i32
  seaimp.set %i, %i1 : !seaimp.var<i32>
  sea.br ^h
^exit:
  %ok = sea.icmp ule, %iv, %three : i32
  sea.assert %ok
  sea.halt
}

// The cut is reachable for the job only: the program's assert in the loop
// fails at i = 2, before the cut at [3], and the job drops it. The cut
// query of the program as sea-unroll left it (its assert assumed) would
// find the cut unreachable; the job's cut query, made after its
// instrumentation, reaches it (status 9). The A-INB job's answer covers
// executions past the failing assert, so its bound does not cover them.
// PAST: check-inb.parts: {{.*}} sat=0
// PAST: unroll-bound-reached: head=1 ctx=[3]
// PAST: result: unknown
// The safety query finds the failing assert: a counterexample, no cut
// check.
// PAST-SAFETY-NOT: unroll-cuts:
// PAST-SAFETY: result: sat
sea.program @past_assert {
  %i = seaimp.var "i" [0] : !seaimp.var<i32>
  %mem = seaimp.var "mem" [2] : !seaimp.var<!m>
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %two = sea.const 2 : i32
  %c1 = sea.const 1 : i64
  %p = seaimp.alloca %mem, %c1 align 1 [3] : !seaimp.var<!m>, i64 -> !sea.ptr<64>
  seaimp.set %i, %z : !seaimp.var<i32>
  sea.br ^h
^h:
  %go = sea.nondet "go" [4] : i1
  sea.cond_br %go, ^body, ^exit
^body:
  %iv = seaimp.get %i : !seaimp.var<i32>
  %lt = sea.icmp ult, %iv, %two : i32
  sea.assert %lt
  %b = seaimp.load %mem[%p] : !seaimp.var<!m> -> i8
  seaimp.store %mem[%p], %b : !seaimp.var<!m>, i8
  %i1 = sea.add %iv, %one : i32
  seaimp.set %i, %i1 : !seaimp.var<i32>
  sea.br ^h
^exit:
  sea.halt
}

// The job finds an access out of its object within the bound (i = 2 in a
// 2-byte object); a cut is reachable too. The finding wins: it is a
// replayed execution, real at every bound, so nothing rests on the bound
// and no cut check runs.
// OOB: check-inb.parts: {{.*}} sat=1
// OOB-NOT: unroll-cuts:
// OOB: check-inb.discharges: none under={{.*}}unroll-bound
// OOB: result: sat
sea.program @oob {
  %i = seaimp.var "i" [0] : !seaimp.var<i32>
  %mem = seaimp.var "mem" [2] : !seaimp.var<!m>
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %n = sea.nondet "n" [5] : i32
  %three = sea.const 3 : i32
  %le = sea.icmp ule, %n, %three : i32
  sea.assume %le
  %c2 = sea.const 2 : i64
  %p = seaimp.alloca %mem, %c2 align 1 [3] : !seaimp.var<!m>, i64 -> !sea.ptr<64>
  seaimp.set %i, %z : !seaimp.var<i32>
  sea.br ^h
^h:
  %iv = seaimp.get %i : !seaimp.var<i32>
  %c = sea.icmp ult, %iv, %n : i32
  sea.cond_br %c, ^body, ^exit
^body:
  %iv64 = sea.zext %iv : i32 to i64
  %q = sea.ptr.add %p, %iv64 : !sea.ptr<64>, i64
  %b = seaimp.load %mem[%q] : !seaimp.var<!m> -> i8
  seaimp.store %mem[%q], %b : !seaimp.var<!m>, i8
  %i1 = sea.add %iv, %one : i32
  seaimp.set %i, %i1 : !seaimp.var<i32>
  sea.br ^h
^exit:
  sea.halt
}

// An assume in the loop blocks every path to the cut (the solver decides
// it: i < n with n <= 2): under reach's
// semantics (every earlier assume holding) the cut is unreachable, so the
// answers of the other targets hold at every bound (status 0, no
// assume.unroll-bound). Without the check they rest on the bound.
// REACH-BLOCKED-NOT: assume.unroll-bound
// REACH-BLOCKED: reach: {{.*}} unreachable op=sea.unreachable
// REACH-BLOCKED: unroll-cuts: unreachable cuts=1 reached=0
// REACH-NOCHECK: assume.unroll-bound: cuts=1 bound=3
// REACH-NOCHECK-NOT: unroll-cuts:
sea.program @blocked {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %two = sea.const 2 : i32
  %n = sea.nondet "n" [0] : i32
  %le = sea.icmp ule, %n, %two : i32
  sea.assume %le
  sea.br ^h(%z : i32)
^h(%i: i32):
  %x = sea.nondet "x" [1] : i1
  sea.cond_br %x, ^body, ^exit
^body:
  %lt = sea.icmp ult, %i, %n : i32
  sea.assume %lt
  %j = sea.add %i, %one : i32
  sea.br ^h(%j : i32)
^exit:
  %ok = sea.icmp ule, %i, %two : i32
  sea.assert %ok
  sea.halt
}

// The loops file has the answer, from either job.
// LOOPS: "status": "reached"
// A cut that reach cannot decide: unknown, status 3.
// REACH-UNKNOWN: unroll-cuts: unknown cuts=1 reached=0

// The assume in the loop is false at i = 2 (a constant): the lowering
// folds it and erases the cut with its dead block, so the cut is no
// target. It is unreachable, counted as folded=.
// REACH-FOLDED: unroll-cuts: unreachable cuts=1 reached=0 folded=1
sea.program @folded {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %two = sea.const 2 : i32
  sea.br ^h(%z : i32)
^h(%i: i32):
  %x = sea.nondet "x" [1] : i1
  sea.cond_br %x, ^body, ^exit
^body:
  %lt = sea.icmp ult, %i, %two : i32
  sea.assume %lt
  %j = sea.add %i, %one : i32
  sea.br ^h(%j : i32)
^exit:
  %ok = sea.icmp ule, %i, %two : i32
  sea.assert %ok
  sea.halt
}

// Still refused, each with its reason (error unroll.cut-check-job).
// ALIGN: --unroll-check-cuts with --check-align: {{.*}}[unroll.cut-check-job]
// PTRINDEX: --unroll-check-cuts with --check-ptr-index: {{.*}}[unroll.cut-check-job]
// ASSUMEASSERTS: --unroll-check-cuts with --check-ptr-index-assume-asserts: {{.*}}[unroll.cut-check-job]
// RANGEFOLD: --unroll-check-cuts with --range-fold=check: {{.*}}[unroll.cut-check-job]
// COMPANION: --unroll-check-cuts with --ptr-companion=check: {{.*}}[unroll.cut-check-job]
// BLOCKS: --unroll-check-cuts with --reach=blocks: {{.*}}[unroll.cut-check-job]
// FOLDFACTS: --unroll-check-cuts with --reach-fold-facts: {{.*}}[unroll.cut-check-job]
// RPROGRAMS: --unroll-check-cuts with --reach-programs: {{.*}}[unroll.cut-check-job]
// NOANSWER: --unroll-check-cuts with --{{vcgen-only|smt2}}: {{.*}}[unroll.cut-check-job]
// The cut query's own job is a safety job: the test hook cannot bring a
// job in (it would replace the cut asserts); under --reach there is no
// cut query job.
// HOOK: '--check-align' would replace its cut asserts
// HOOKREACH: under --reach there is no cut query job

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
