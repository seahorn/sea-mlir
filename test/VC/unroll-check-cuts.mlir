// RUN: sea-vc --lower --unroll=4 --unroll-check-cuts --program=covered %s 2>&1 | FileCheck %s --check-prefix=COVERED
// RUN: sea-vc --lower --unroll=4 --program=covered %s 2>&1 | FileCheck %s --check-prefix=NOCHECK
// RUN: bash -c 'sea-vc --lower --unroll=3 --unroll-check-cuts --program=partly %s > %t.partly 2>&1; test $? -eq 9'
// RUN: FileCheck %s --check-prefix=PARTLY < %t.partly
// RUN: bash -c 'sea-vc --lower --unroll=2 --unroll-check-cuts --program=vacuous %s > %t.vacuous 2>&1; test $? -eq 9'
// RUN: FileCheck %s --check-prefix=VACUOUS < %t.vacuous
// RUN: sea-vc --lower --unroll=3 --unroll-check-cuts --program=blocked_in_loop %s 2>&1 | FileCheck %s --check-prefix=INLOOP
// RUN: bash -c 'sea-vc --lower --unroll=3 --unroll-check-cuts --program=assume_after %s > %t.after 2>&1; test $? -eq 9'
// RUN: FileCheck %s --check-prefix=AFTER < %t.after
// RUN: bash -c 'sea-vc --lower --unroll=3 --unroll-check-cuts --program=nested %s > %t.nested 2>&1; test $? -eq 9'
// RUN: FileCheck %s --check-prefix=NESTED < %t.nested
// RUN: not sea-vc --lower --unroll-check-cuts --program=covered %s 2>&1 | FileCheck %s --check-prefix=NOUNROLL

// RUN: sea-vc --lower --seam --unroll=4 --unroll-check-cuts --program=seam_mem %s 2>&1 | FileCheck %s --check-prefix=SEAM
// RUN: sea-vc --lower --seam --unroll=4 --unroll-check-cuts --program=seam_mem %s > %t.seam.txt
// RUN: sea-vc --lower --seam --unroll=4 --unroll-check-cuts --program=seam_mem --format=jsonl %s > %t.seam.jsonl
// RUN: %python %sea_src_root/utils/jsonl-check.py --text %t.seam.txt --jsonl %t.seam.jsonl
// RUN: bash -c 'sea-vc --lower --seam --unroll=4 --unroll-check-cuts --program=seam_mem --x-cut-query-arg=--seam-check --x-cut-query-arg=--seam-plant-bug=row.store-hit %s > %t.five 2>&1; test $? -eq 5'
// RUN: FileCheck %s --check-prefix=FIVE < %t.five
// RUN: %if !asan %{ bash -c 'sea-vc --lower --unroll=3 --unroll-check-cuts --program=partly --x-cut-query-arg=--mem-limit=8 --x-cut-query-arg=--mem-limit-plant=1 %s > %t.unknown 2>&1; test $? -eq 3' %}
// RUN: %if !asan %{ FileCheck %s --check-prefix=UNKNOWN < %t.unknown %}
// RUN: %if !asan %{ bash -c 'sea-vc --lower --unroll=3 --unroll-check-cuts --program=partly --x-cut-query-arg=--mem-limit=8 --x-cut-query-arg=--x-mem-limit-plant-replay %s > %t.noreplay 2>&1; test $? -eq 3' %}
// RUN: %if !asan %{ FileCheck %s --check-prefix=NOREPLAY < %t.noreplay %}
// RUN: not sea-vc --lower --unroll=3 --unroll-check-cuts --program=partly --x-cut-query-arg=--vc-typecheck --x-cut-query-arg=--vc-typecheck-plant %s 2>&1 | FileCheck %s --check-prefix=ERROR
// RUN: sea-vc --lower --unroll=3 --unroll-check-cuts --program=box %s 2>&1 | FileCheck %s --check-prefix=BOX3
// RUN: bash -c 'sea-vc --lower --unroll=2 --unroll-check-cuts --program=box %s > %t.box2 2>&1; test $? -eq 9'
// The run of the cut query does not write over the log of the program's query.
// RUN: sea-vc --lower --unroll=4 --program=covered --x-arena-compare --x-arena-log=%t.one %s
// RUN: sea-vc --lower --unroll=4 --unroll-check-cuts --program=covered --x-arena-compare --x-arena-log=%t.log --x-arena-dumps=terms,smt2 %s 2>&1 | FileCheck %s --check-prefix=COVERED
// RUN: diff %t.one.in.terms %t.log.in.terms
// It gets no option without the one that option needs.
// RUN: sea-vc --lower --seam --unroll=4 --unroll-check-cuts --program=covered --seam-trail=%t.trail --seam-trail-text %s 2>&1 | FileCheck %s --check-prefix=COVERED

// sea-vc --unroll-check-cuts (Unroll.md, "The cut"; step 5): after an
// unsat, a separate query asks whether some cut is reachable, the
// program's assertion assumed. Unsat: the bound covers every execution and
// the answer drops assume.unroll-bound; sat: unroll-bound-reached with the
// cut's head and context, exit status 9 (the bound was reached, not a bug).
// Head ids are position ids (sea-unroll stamps them): 1 is the head of
// the (outer) loop.

// The body runs at most twice, so the head runs at most 3 times: covered
// at bound 4 (the cut at [4] is unreachable).
// COVERED-NOT: assume.unroll-bound
// COVERED: unroll-cuts: unreachable cuts=1
// COVERED: result: unsat
// Without the check the answer rests on the bound.
// NOCHECK: assume.unroll-bound: cuts=1 bound=4
// NOCHECK-NOT: unroll-cuts:
// NOCHECK: result: unsat
sea.program @covered {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %n = sea.nondet "n" [0] : i32
  %max = sea.const 2 : i32
  %le = sea.icmp ule, %n, %max : i32
  sea.assume %le
  sea.br ^h(%z : i32)
^h(%i: i32):
  %c = sea.icmp ult, %i, %n : i32
  sea.cond_br %c, ^body, ^exit
^body:
  %j = sea.add %i, %one : i32
  sea.br ^h(%j : i32)
^exit:
  %ok = sea.icmp ule, %i, %max : i32
  sea.assert %ok
  sea.halt
}

// The body runs up to 3 times (head 4 times): at bound 3 the failure is
// missed and the cut at [3] is reachable.
// PARTLY-NOT: assume.unroll-bound
// PARTLY: unroll-bound-reached: head=1 ctx=[3]
// PARTLY: unroll-cuts: reached cuts=1 reached=1
// PARTLY: result: unknown
sea.program @partly {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %n = sea.nondet "n" [0] : i32
  %max = sea.const 3 : i32
  %le = sea.icmp ule, %n, %max : i32
  sea.assume %le
  sea.br ^h(%z : i32)
^h(%i: i32):
  %c = sea.icmp ult, %i, %n : i32
  sea.cond_br %c, ^body, ^exit
^body:
  %j = sea.add %i, %one : i32
  sea.br ^h(%j : i32)
^exit:
  %ne = sea.icmp ne, %i, %max : i32
  sea.assert %ne
  sea.halt
}

// No execution leaves the loop: the assert is unreachable at every
// bound, an unsat that is vacuous; every execution reaches the cut.
// VACUOUS: unroll-bound-reached: head=1 ctx=[2]
// VACUOUS: unroll-cuts: reached cuts=1 reached=1
sea.program @vacuous {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  sea.br ^h(%z : i32)
^h(%i: i32):
  %j = sea.add %i, %one : i32
  %f = sea.const 0 : i1
  sea.cond_br %f, ^exit, ^h(%j : i32)
^exit:
  sea.assert %f
  sea.halt
}

// An assume in the loop blocks the path to the cut: unreachable.
// INLOOP: unroll-cuts: unreachable
// INLOOP: result: unsat
sea.program @blocked_in_loop {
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

// An assume after the loop that every execution reaching the cut would
// fail (n <= 2) does not make the cut unreachable: the cut query stops at
// the cut, as an unwinding assertion does. The answer is "bound reached"
// (status 9), not unsafe (Unroll.md, "The cut").
// AFTER: unroll-bound-reached: head=1 ctx=[3]
sea.program @assume_after {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %two = sea.const 2 : i32
  %n = sea.nondet "n" [0] : i32
  sea.br ^h(%z : i32)
^h(%i: i32):
  %c = sea.icmp ult, %i, %n : i32
  sea.cond_br %c, ^body, ^exit
^body:
  %j = sea.add %i, %one : i32
  sea.br ^h(%j : i32)
^exit:
  %le = sea.icmp ule, %n, %two : i32
  sea.assume %le
  %ok = sea.icmp ule, %i, %two : i32
  sea.assert %ok
  sea.halt
}

// Nested loops: the outer loop runs twice, the inner one up to m times
// in its second iteration only; at bound 3 the inner cut of the outer
// iteration 1 is reachable, its context [1, 3].
// NESTED: unroll-bound-reached: head=3 ctx=[1,3]
sea.program @nested {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %two = sea.const 2 : i32
  %m = sea.nondet "m" [0] : i32
  sea.br ^oh(%z : i32)
^oh(%i: i32):
  %c = sea.icmp ult, %i, %one : i32
  %c2 = sea.icmp ule, %i, %one : i32
  sea.cond_br %c2, ^ob, ^end
^ob:
  %lim = sea.select %c, %z, %m : i32
  sea.br ^ih(%z : i32)
^ih(%j: i32):
  %d = sea.icmp ult, %j, %lim : i32
  sea.cond_br %d, ^ib, ^ox
^ib:
  %j1 = sea.add %j, %one : i32
  sea.br ^ih(%j1 : i32)
^ox:
  %i1 = sea.add %i, %one : i32
  sea.br ^oh(%i1 : i32)
^end:
  %ok = sea.icmp eq, %i, %two : i32
  sea.assert %ok
  sea.halt
}
// NOUNROLL: --unroll-check-cuts needs --unroll

// The cut query's answer rests on its job's ledger, relayed with the
// prefix unroll-cuts.; a failure status of the job (5: --seam-check,
// planted in the job only) is the run's.
// SEAM: unroll-cuts.assume.a-sep:
// SEAM: unroll-cuts.seam.premises:
// SEAM: unroll-cuts: unreachable
// SEAM: result: unsat
// FIVE: [unroll-cuts.seam.check-invalid]
// FIVE: unroll-cuts.seam-check:
// FIVE: unroll-cuts: error
// The job's unknown (a planted memory limit), a sat whose replay is not
// confirmed (the replay hits the limit) and an error of the job.
// UNKNOWN: unroll-cuts: unknown
// UNKNOWN: result: unknown
// NOREPLAY: unroll-cuts: unknown
// ERROR: [unroll.cut-check]
// ERROR: unroll-cuts: error

!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @seam_mem {
  %i = seaimp.var "i" [0] : !seaimp.var<i32>
  %mem = seaimp.var "mem" [2] : !seaimp.var<!m>
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %n = sea.nondet "n" [5] : i32
  %two = sea.const 3 : i32
  %le = sea.icmp ule, %n, %two : i32
  sea.assume %le
  %c4 = sea.const 3 : i64
  %p = seaimp.alloca %mem, %c4 align 1 [3] : !seaimp.var<!m>, i64 -> !sea.ptr<64>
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
  %ok = sea.icmp ule, %iv, %two : i32
  sea.assert %ok
  sea.halt
}

// An asserted sea.box.all has no assume form: the cut query drops the
// assert. At bound 3 the loop is covered, at bound 2 the cut is reached.
// BOX3: unroll-cuts: unreachable
sea.program @box {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %two = sea.const 2 : i32
  %n = sea.nondet "n" [0] : i32
  %le = sea.icmp ule, %n, %two : i32
  sea.assume %le
  sea.br ^h(%z : i32)
^h(%i: i32):
  %c = sea.icmp ult, %i, %n : i32
  sea.cond_br %c, ^body, ^exit
^body:
  %j = sea.add %i, %one : i32
  sea.br ^h(%j : i32)
^exit:
  %m = sea.nondet "m" [1] : i64
  %all = sea.box.all (%k) = (0) to (%m) {
    %t = sea.const 1 : i1
    sea.yield %t
  }
  sea.assert %all
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
