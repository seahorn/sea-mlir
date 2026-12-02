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
// PARTLY: unroll-cuts: reached cuts=1
// PARTLY: unroll-bound-reached: head=1 ctx=[3]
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
// VACUOUS: unroll-cuts: reached cuts=1
// VACUOUS: unroll-bound-reached: head=1 ctx=[2]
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

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
