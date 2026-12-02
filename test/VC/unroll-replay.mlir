// RUN: sea-vc --lower --unroll=4 --replay-original --program=exit2 %s | FileCheck %s --check-prefixes=CHECK,EXIT2
// RUN: sea-vc --lower --unroll=4 --replay-original --program=into_head %s | FileCheck %s --check-prefixes=CHECK,HEAD
// RUN: sea-vc --lower --unroll=4 --replay-original --program=continue_outer %s | FileCheck %s --check-prefixes=CHECK,CONT
// RUN: sea-vc --lower --unroll=4 --program=exit2 %s > %t.txt
// RUN: sea-vc --lower --unroll=4 --program=exit2 --format=jsonl %s > %t.jsonl
// RUN: %python %sea_src_root/utils/jsonl-check.py --text %t.txt --jsonl %t.jsonl

// A sat of an unrolled program replays (Unroll.md step 4): the copies of
// a site carry their contexts, and the model gives one value per (site,
// context). --replay-original runs the program with its loops on the
// model's inputs: the interpreter tracks the contexts by the WTO, and
// each read must find the copy of its (site, context) (unmapped=0) and
// fail the same assert (match=yes). Each program's failure needs
// particular values in particular contexts, through an exit across two
// levels, an exit straight into another loop's head, and a continue of
// the outer loop.
// The reads of the failing path, by context.
// EXIT2-DAG: nondet: site=1 ctx=[1,2] {{.*}}value=42
// HEAD-DAG: nondet: site=3 ctx=[1] {{.*}}value=7
// CONT-DAG: nondet: site=5 ctx=[2,1] {{.*}}value=9
// CHECK: replay: assert-failed
// CHECK: validate: {{.*}}mismatches=0
// CHECK: replay.original: status=assert-failed {{.*}}match=yes {{.*}}unmapped=0
// CHECK: result: sat

// the exit from the inner body to ^done leaves both loops; fails iff it is
// taken at i = 1, j = 2
sea.program @exit2 {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %two = sea.const 2 : i32
  %n = sea.const 3 : i32
  %k = sea.const 42 : i32
  sea.br ^oh(%z : i32)
^oh(%i: i32):
  %c = sea.icmp ult, %i, %n : i32
  sea.cond_br %c, ^ob, ^end
^ob:
  sea.br ^ih(%z : i32)
^ih(%j: i32):
  %d = sea.icmp ult, %j, %n : i32
  sea.cond_br %d, ^ib, ^ox
^ib:
  %x = sea.nondet "x" [1] : i32
  %hit = sea.icmp eq, %x, %k : i32
  sea.cond_br %hit, ^done(%i, %j : i32, i32), ^ic
^ic:
  %j1 = sea.add %j, %one : i32
  sea.br ^ih(%j1 : i32)
^ox:
  %i1 = sea.add %i, %one : i32
  sea.br ^oh(%i1 : i32)
^done(%a: i32, %b: i32):
  %na = sea.icmp ne, %a, %one : i32
  %nb = sea.icmp ne, %b, %two : i32
  %ok = sea.or %na, %nb : i1
  sea.assert %ok
  sea.halt
^end:
  sea.halt
}

// the first loop exits straight into the second loop's head; fails iff
// the first loop ran twice and the second reads 7 in its iteration 1
sea.program @into_head {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %two = sea.const 2 : i32
  %n = sea.const 3 : i32
  %seven = sea.const 7 : i32
  sea.br ^h1(%z : i32)
^h1(%i: i32):
  %x = sea.nondet "x" [2] : i1
  %i1 = sea.add %i, %one : i32
  %c = sea.icmp ult, %i1, %n : i32
  %go = sea.and %c, %x : i1
  sea.cond_br %go, ^h1(%i1 : i32), ^h2(%z, %i1 : i32, i32)
^h2(%k: i32, %m: i32):
  %y = sea.nondet "y" [3] : i32
  %d = sea.icmp ult, %k, %n : i32
  sea.cond_br %d, ^b2, ^end
^b2:
  %k1 = sea.add %k, %one : i32
  %at1 = sea.icmp eq, %k, %one : i32
  %is7 = sea.icmp eq, %y, %seven : i32
  %hit = sea.and %at1, %is7 : i1
  sea.cond_br %hit, ^bad(%m : i32), ^h2(%k1, %m : i32, i32)
^bad(%mm: i32):
  %ok = sea.icmp ne, %mm, %two : i32
  sea.assert %ok
  sea.halt
^end:
  sea.halt
}

// the inner body continues the outer loop when x holds; fails iff the
// inner loop reads 9 at i = 2, j = 1
sea.program @continue_outer {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %two = sea.const 2 : i32
  %n = sea.const 3 : i32
  %nine = sea.const 9 : i32
  sea.br ^oh(%z : i32)
^oh(%i: i32):
  %c = sea.icmp ult, %i, %n : i32
  sea.cond_br %c, ^ob, ^end
^ob:
  %i1 = sea.add %i, %one : i32
  sea.br ^ih(%z : i32)
^ih(%j: i32):
  %d = sea.icmp ult, %j, %n : i32
  sea.cond_br %d, ^ib, ^oh(%i1 : i32)
^ib:
  %x = sea.nondet "x" [4] : i1
  %j1 = sea.add %j, %one : i32
  sea.cond_br %x, ^oh(%i1 : i32), ^ic
^ic:
  %y = sea.nondet "y" [5] : i32
  %hit = sea.icmp eq, %y, %nine : i32
  sea.cond_br %hit, ^bad(%i, %j : i32, i32), ^ih(%j1 : i32)
^bad(%a: i32, %b: i32):
  %na = sea.icmp ne, %a, %two : i32
  %nb = sea.icmp ne, %b, %one : i32
  %ok = sea.or %na, %nb : i1
  sea.assert %ok
  sea.halt
^end:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
