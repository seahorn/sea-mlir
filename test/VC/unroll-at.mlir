// RUN: sea-vc --lower --unroll=2 --unroll-at=1=6 --unroll-check-cuts --program=long_short %s 2>&1 | FileCheck %s --check-prefix=AT
// RUN: sea-vc --lower --unroll=2 --unroll-at=1=6 --program=long_short %s 2>&1 | FileCheck %s --check-prefix=ATNOCHECK
// RUN: sea-vc --lower --unroll=2 --program=long_short %s 2>&1 | FileCheck %s --check-prefix=PLAIN
// RUN: bash -c 'sea-vc --lower --unroll=2 --unroll-check-cuts --program=long_short %s > %t.global 2>&1; test $? -eq 9'
// RUN: FileCheck %s --check-prefix=GLOBAL < %t.global
// RUN: sea-vc --lower --unroll=3 --unroll-at=3=4 --unroll-check-cuts --program=inner %s 2>&1 | FileCheck %s --check-prefix=INNER
// RUN: bash -c 'sea-vc --lower --unroll=3 --unroll-at=3=3 --unroll-check-cuts --program=inner %s > %t.inner3 2>&1; test $? -eq 9'
// RUN: FileCheck %s --check-prefix=INNER3 < %t.inner3
// RUN: not sea-vc --lower --unroll=2 --unroll-at=7=4 --program=inner %s 2>&1 | FileCheck %s --check-prefix=BADHEAD
// RUN: not sea-vc --lower --unroll=2 --unroll-at=1 --program=inner %s 2>&1 | FileCheck %s --check-prefix=BADFORM
// RUN: not sea-vc --lower --unroll-at=1=4 --program=inner %s 2>&1 | FileCheck %s --check-prefix=NOUNROLL
// RUN: sea-opt --sea-lcssa '--sea-unroll=bound=2 at=1=6' %s | FileCheck %s --check-prefix=PASS
// RUN: sea-opt --sea-lcssa '--sea-unroll=bound=2 at=1=3' %s | FileCheck %s --check-prefix=STABLE3
// RUN: sea-opt --sea-lcssa '--sea-unroll=bound=2 at=1=4' %s | FileCheck %s --check-prefix=STABLE4

// Per-loop bounds (Unroll.md, decision 2): --unroll-at=<head id>=<k>,
// the head id the cuts report; other loops use --unroll. Head ids are
// position ids (sea-unroll stamps them).

// A long loop (body up to 5 times: head 6) and a short one (body at most
// once: head 2). Bound 2 with 6 for the long loop covers both.
// AT: unroll: bound=2 {{.*}} at=1:6
// AT: unroll-cuts: unreachable cuts=2 reached=0
// AT: result: unsat
// ATNOCHECK: assume.unroll-bound: cuts=2 bound=2 at=1:6
// Without an override the existing form, no at=.
// PLAIN: unroll: bound=2 copies={{[0-9]+}} cuts=2 loops=2{{$}}
// PLAIN: assume.unroll-bound: cuts=2 bound=2{{$}}
// The global bound alone leaves the long loop's cut reachable.
// GLOBAL: unroll-bound-reached: head=1 ctx=[2]
// GLOBAL: unroll-cuts: reached cuts=2 reached=1
// The pass: the bounds in sea.unroll, the cuts at each loop's bound.
// PASS: sea.unroll = {at = {"1" = 6 : i64}, bound = 2 : i64
// PASS-DAG: sea.unroll_cut = {ctx = [6], head = "1"}
// PASS-DAG: sea.unroll_cut = {ctx = [2], head = "4"}
// Names stay: the copies of iteration 2 of the long loop are the same at
// bounds 3 and 4 (site 1 in context [2]).
// STABLE3: sea.nondet "x" [1] ctx [2]
// STABLE3-NOT: ctx [3]
// STABLE4: sea.nondet "x" [1] ctx [2]
// STABLE4: sea.nondet "x" [1] ctx [3]
sea.program @long_short {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %five = sea.const 5 : i32
  sea.br ^h1(%z : i32)
^h1(%i: i32):
  %x = sea.nondet "x" [1] : i1
  %lt = sea.icmp ult, %i, %five : i32
  %c = sea.and %x, %lt : i1
  sea.cond_br %c, ^b1, ^x1
^b1:
  %i1 = sea.add %i, %one : i32
  sea.br ^h1(%i1 : i32)
^x1:
  sea.br ^h2(%z : i32)
^h2(%j: i32):
  %y = sea.nondet "y" [2] : i1
  %first = sea.icmp eq, %j, %z : i32
  %d = sea.and %y, %first : i1
  sea.cond_br %d, ^b2, ^x2
^b2:
  %j1 = sea.add %j, %one : i32
  sea.br ^h2(%j1 : i32)
^x2:
  %ok = sea.icmp ule, %i, %five : i32
  sea.assert %ok
  sea.halt
}

// An override on the inner loop applies per outer iteration: the inner
// body runs up to 3 times in each of the two outer iterations (head 4),
// covered at 4; at 3 its cut is reached in both outer iterations. The
// outer loop (head 3 times) is covered by --unroll=3.
// INNER: unroll: bound=3 {{.*}} at=3:4
// INNER: unroll-cuts: unreachable
// INNER3-DAG: unroll-bound-reached: head=3 ctx=[0,3]
// INNER3-DAG: unroll-bound-reached: head=3 ctx=[1,3]
// INNER3: unroll-cuts: reached {{.*}} reached=2
sea.program @inner {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %two = sea.const 2 : i32
  %three = sea.const 3 : i32
  sea.br ^oh(%z : i32)
^oh(%i: i32):
  %c = sea.icmp ult, %i, %two : i32
  sea.cond_br %c, ^ob, ^end
^ob:
  sea.br ^ih(%z : i32)
^ih(%j: i32):
  %y = sea.nondet "y" [1] : i1
  %lt = sea.icmp ult, %j, %three : i32
  %d = sea.and %y, %lt : i1
  sea.cond_br %d, ^ib, ^ox
^ib:
  %j1 = sea.add %j, %one : i32
  sea.br ^ih(%j1 : i32)
^ox:
  %i1 = sea.add %i, %one : i32
  sea.br ^oh(%i1 : i32)
^end:
  %ok = sea.icmp ule, %i, %two : i32
  sea.assert %ok
  sea.halt
}
// BADHEAD: no loop of the program has the head id '7'
// BADHEAD-SAME: the loop heads are: 1, 3
// BADHEAD-SAME: [unroll.unknown-head]
// BADFORM: [unroll.bound]
// NOUNROLL: --unroll-at and --unroll-bounds need --unroll

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
