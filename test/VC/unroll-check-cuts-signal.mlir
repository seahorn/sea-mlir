// A signal during a round of --unroll-check-cuts kills the round's process
// and removes the round's temporary files (JobDirCleanup.h): the cut query,
// its output and its errors. The cut here is reachable only through a
// factorization of a 62-bit semiprime (2^31 - 1 times 2^32 - 5), so the
// round is still running when the signal comes.
// RUN: rm -rf %t.term %t.int
// RUN: %python %S/Inputs/signal-job.py %t.term 'sea-vc-cuts*.err' SIGTERM -- sea-vc %s --lower --unroll=1 --unroll-check-cuts | FileCheck %s --check-prefix=TERM
// RUN: %python %S/Inputs/signal-job.py %t.int 'sea-vc-cuts*.err' SIGINT -- sea-vc %s --lower --unroll=1 --unroll-check-cuts | FileCheck %s --check-prefix=INT
// TERM: matched: yes
// TERM-NEXT: ended: signal=SIGTERM
// TERM-NEXT: left: none
// INT: matched: yes
// INT-NEXT: ended: signal=SIGINT
// INT-NEXT: left: none
sea.program @hard {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %c1 = sea.const 1 : i64
  %big = sea.const 4294967296 : i64
  %n = sea.const 9223372021822390277 : i64
  %x = sea.nondet "x" [0] : i64
  %y = sea.nondet "y" [1] : i64
  %x1 = sea.icmp ugt, %x, %c1 : i64
  %y1 = sea.icmp ugt, %y, %c1 : i64
  %xb = sea.icmp ult, %x, %big : i64
  %yb = sea.icmp ult, %y, %big : i64
  %xy = sea.mul %x, %y : i64
  %f = sea.icmp eq, %xy, %n : i64
  %a = sea.and %x1, %y1 : i1
  %b = sea.and %xb, %yb : i1
  %ab = sea.and %a, %b : i1
  %go = sea.and %ab, %f : i1
  sea.br ^h(%z : i32)
^h(%i: i32):
  %two = sea.const 2 : i32
  %lt = sea.icmp ult, %i, %two : i32
  %c = sea.and %lt, %go : i1
  sea.cond_br %c, ^body, ^exit
^body:
  %j = sea.add %i, %one : i32
  sea.br ^h(%j : i32)
^exit:
  %ok = sea.icmp ule, %i, %two : i32
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
