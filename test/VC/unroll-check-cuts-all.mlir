// RUN: bash -c 'sea-vc --lower --unroll=3 --unroll-check-cuts --program=two_loops %s > %t.two 2>&1; test $? -eq 9'
// RUN: FileCheck %s --check-prefix=TWO < %t.two
// RUN: bash -c 'sea-vc --lower --unroll=3 --unroll-check-cuts --program=nested %s > %t.nested 2>&1; test $? -eq 9'
// RUN: FileCheck %s --check-prefix=NESTED < %t.nested
// RUN: bash -c 'sea-vc --lower --unroll=3 --unroll-check-cuts --program=behind %s > %t.behind3 2>&1; test $? -eq 9'
// RUN: FileCheck %s --check-prefix=BEHIND3 < %t.behind3
// RUN: bash -c 'sea-vc --lower --unroll=4 --unroll-check-cuts --program=behind %s > %t.behind4 2>&1; test $? -eq 9'
// RUN: FileCheck %s --check-prefix=BEHIND4 < %t.behind4
// RUN: bash -c 'sea-vc --lower --unroll=3 --unroll-at=1=4 --unroll-check-cuts --program=behind %s > %t.behindat 2>&1; test $? -eq 9'
// RUN: FileCheck %s --check-prefix=BEHINDAT < %t.behindat
// RUN: bash -c 'sea-vc --lower --unroll=3 --unroll-check-cuts --program=one_of_two %s > %t.one 2>&1; test $? -eq 9'
// RUN: FileCheck %s --check-prefix=ONE < %t.one
// RUN: bash -c 'sea-vc --lower --seam --unroll=3 --unroll-check-cuts --program=relay %s > %t.relay 2>&1; test $? -eq 9'
// RUN: FileCheck %s --check-prefix=RELAY < %t.relay
// RUN: %if !asan %{ bash -c 'sea-vc --lower --unroll=3 --unroll-check-cuts --program=two_loops --x-cut-query-from-round=1 --x-cut-query-arg=--mem-limit=8 --x-cut-query-arg=--mem-limit-plant=1 %s > %t.late 2>&1; test $? -eq 9' %}
// RUN: %if !asan %{ FileCheck %s --check-prefix=LATE < %t.late %}
// RUN: bash -c 'sea-vc --lower --unroll=3 --unroll-check-cuts --program=two_loops --x-cut-query-from-round=1 --x-cut-query-arg=--vc-typecheck --x-cut-query-arg=--vc-typecheck-plant %s > %t.lateerr 2>&1; test $? -eq 1'
// RUN: FileCheck %s --check-prefix=LATEERR < %t.lateerr

// --unroll-check-cuts reports every reachable cut (Unroll.md, "The cut"):
// after a sat that reaches cut c, c is assumed not reached and the cut
// query runs again, until unsat. One unroll-bound-reached line per reached
// cut, then unroll-cuts: reached cuts=<m> reached=<r>; status 9. Head ids
// are position ids (sea-unroll stamps them).

// Two sequential loops, both unbounded: both cuts in one run, ordered by
// head id and context (not by the round that found them).
// TWO: unroll-bound-reached: head=1 ctx=[3]
// TWO: unroll-bound-reached: head=4 ctx=[3]
// TWO: unroll-cuts: reached cuts=2 reached=2
// TWO-NOT: incomplete
// TWO: result: unknown
sea.program @two_loops {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %n = sea.nondet "n" [0] : i32
  %m = sea.nondet "m" [1] : i32
  sea.br ^h1(%z : i32)
^h1(%i: i32):
  %c = sea.icmp ult, %i, %n : i32
  sea.cond_br %c, ^b1, ^x1
^b1:
  %i1 = sea.add %i, %one : i32
  sea.br ^h1(%i1 : i32)
^x1:
  sea.br ^h2(%z : i32)
^h2(%j: i32):
  %d = sea.icmp ult, %j, %m : i32
  sea.cond_br %d, ^b2, ^x2
^b2:
  %j1 = sea.add %j, %one : i32
  sea.br ^h2(%j1 : i32)
^x2:
  %ok = sea.icmp uge, %j, %m : i32
  sea.assert %ok
  sea.halt
}

// The outer loop runs its body twice (head 3 times: covered at bound 3,
// its cut unreachable), the inner loop is unbounded in each outer
// iteration, by a nondet of its own per context: the inner cut in both
// contexts (with one bound m for both iterations, [1,3] would be
// unreachable in the unrolled program, since every such execution ends
// at cut [0,3]).
// NESTED: unroll-bound-reached: head=3 ctx=[0,3]
// NESTED: unroll-bound-reached: head=3 ctx=[1,3]
// NESTED-NOT: unroll-bound-reached: head=1
// NESTED: unroll-cuts: reached cuts=4 reached=2
sea.program @nested {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %two = sea.const 2 : i32
  sea.br ^oh(%z : i32)
^oh(%i: i32):
  %c = sea.icmp ult, %i, %two : i32
  sea.cond_br %c, ^ob, ^end
^ob:
  sea.br ^ih(%z : i32)
^ih(%j: i32):
  %d = sea.nondet "d" [1] : i1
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

// The second loop is entered only when the first ran its body 3 times
// (n = 3, head 4 times). At bound 3 the first loop's cut is reached and
// the second loop's is not: no execution within the first loop's bound
// gets there. Raising the first loop's bound (4) reveals the second cut,
// which the first round could not report: the reached list depends on
// the bounds of the loops before a cut.
// BEHIND3: unroll-bound-reached: head=1 ctx=[3]
// BEHIND3-NOT: unroll-bound-reached:
// BEHIND3: unroll-cuts: reached cuts=2 reached=1
// BEHIND4-NOT: unroll-bound-reached: head=1
// BEHIND4: unroll-bound-reached: head=5 ctx=[4]
// BEHIND4: unroll-cuts: reached cuts=2 reached=1
// Raising only the first loop's bound (--unroll-at) does the same, the
// second loop at its own bound 3.
// BEHINDAT-NOT: unroll-bound-reached: head=1
// BEHINDAT: unroll-bound-reached: head=5 ctx=[3]
// BEHINDAT: unroll-cuts: reached cuts=2 reached=1
sea.program @behind {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %three = sea.const 3 : i32
  %n = sea.nondet "n" [0] : i32
  %le = sea.icmp ule, %n, %three : i32
  sea.assume %le
  sea.br ^h1(%z : i32)
^h1(%i: i32):
  %c = sea.icmp ult, %i, %n : i32
  sea.cond_br %c, ^b1, ^x1
^b1:
  %i1 = sea.add %i, %one : i32
  sea.br ^h1(%i1 : i32)
^x1:
  %far = sea.icmp eq, %i, %three : i32
  sea.cond_br %far, ^h2pre, ^end
^h2pre:
  sea.br ^h2(%z : i32)
^h2(%j: i32):
  %f = sea.nondet "f" [1] : i1
  %j1 = sea.add %j, %one : i32
  sea.cond_br %f, ^end, ^h2(%j1 : i32)
^end:
  %ok = sea.icmp ule, %i, %three : i32
  sea.assert %ok
  sea.halt
}

// The first loop is covered (n <= 1), the second unbounded: one cut of
// two reached.
// ONE-NOT: unroll-bound-reached: head=1
// ONE: unroll-bound-reached: head=4 ctx=[3]
// ONE: unroll-cuts: reached cuts=2 reached=1
sea.program @one_of_two {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %n = sea.nondet "n" [0] : i32
  %m = sea.nondet "m" [1] : i32
  %le = sea.icmp ule, %n, %one : i32
  sea.assume %le
  sea.br ^h1(%z : i32)
^h1(%i: i32):
  %c = sea.icmp ult, %i, %n : i32
  sea.cond_br %c, ^b1, ^x1
^b1:
  %i1 = sea.add %i, %one : i32
  sea.br ^h1(%i1 : i32)
^x1:
  sea.br ^h2(%z : i32)
^h2(%j: i32):
  %d = sea.icmp ult, %j, %m : i32
  sea.cond_br %d, ^b2, ^x2
^b2:
  %j1 = sea.add %j, %one : i32
  sea.br ^h2(%j1 : i32)
^x2:
  %ok = sea.icmp ule, %i, %one : i32
  sea.assert %ok
  sea.halt
}

// Only the last round's ledger is relayed (two rounds here, whose
// seam.premises differ: the first round's query has both cuts, the
// second one): one line per key.
// RELAY-COUNT-1: unroll-cuts.assume.a-sep:
// RELAY-NOT: unroll-cuts.assume.a-sep:
// RELAY-COUNT-1: unroll-cuts.seam.premises:
// RELAY-NOT: unroll-cuts.seam.premises:
// RELAY: unroll-cuts: reached cuts=2 reached=2
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @relay {
  %i = seaimp.var "i" [0] : !seaimp.var<i32>
  %j = seaimp.var "j" [1] : !seaimp.var<i32>
  %mem = seaimp.var "mem" [2] : !seaimp.var<!m>
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %n = sea.nondet "n" [5] : i32
  %m = sea.nondet "m" [6] : i32
  %c8 = sea.const 8 : i64
  %p = seaimp.alloca %mem, %c8 align 1 [3] : !seaimp.var<!m>, i64 -> !sea.ptr<64>
  seaimp.set %i, %z : !seaimp.var<i32>
  seaimp.set %j, %z : !seaimp.var<i32>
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
  sea.br ^h2
^h2:
  %jv = seaimp.get %j : !seaimp.var<i32>
  %d = sea.icmp ult, %jv, %m : i32
  sea.cond_br %d, ^b2, ^x2
^b2:
  %jv64 = sea.zext %jv : i32 to i64
  %q2 = sea.ptr.add %p, %jv64 : !sea.ptr<64>, i64
  %b2v = seaimp.load %mem[%q2] : !seaimp.var<!m> -> i8
  %two8 = sea.const 2 : i8
  %b21 = sea.add %b2v, %two8 : i8
  seaimp.store %mem[%q2], %b21 : !seaimp.var<!m>, i8
  %j1 = sea.add %jv, %one : i32
  seaimp.set %j, %j1 : !seaimp.var<i32>
  sea.br ^h2
^x2:
  %ok = sea.icmp ule, %jv, %m : i32
  sea.assert %ok
  sea.halt
}

// A later round unknown (a planted memory limit from the second round on): 9, the
// cut of the first round listed, the list marked incomplete.
// LATE: [unroll.cuts-incomplete]
// LATE: unroll-bound-reached:
// LATE-NOT: unroll-bound-reached:
// LATE: unroll-cuts: reached cuts=2 reached=1 incomplete=unknown
// LATE: result: unknown
// A later round's error is the run's status; the cuts so far are listed.
// LATEERR: [unroll.cut-check]
// LATEERR: unroll-bound-reached:
// LATEERR: unroll-cuts: error cuts=2 reached=1 incomplete=error

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
