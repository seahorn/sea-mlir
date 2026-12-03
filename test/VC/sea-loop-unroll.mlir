// RUN: bash -c 'sea-vc --lower --unroll=2 --unroll-check-cuts --program=loop %s > %t.l2 2>&1; test $? -eq 9'
// RUN: bash -c 'sea-vc --lower --unroll=2 --unroll-check-cuts --program=cfg %s > %t.c2 2>&1; test $? -eq 9'
// RUN: FileCheck %s --check-prefix=CUT < %t.l2
// RUN: grep -E '^(unroll-bound-reached|unroll-cuts|result):' %t.l2 > %t.l2.key
// RUN: grep -E '^(unroll-bound-reached|unroll-cuts|result):' %t.c2 > %t.c2.key
// RUN: diff %t.l2.key %t.c2.key
// RUN: sea-vc --lower --unroll=3 --unroll-check-cuts --program=loop %s > %t.l3 2>&1
// RUN: sea-vc --lower --unroll=3 --unroll-check-cuts --program=cfg %s > %t.c3 2>&1
// RUN: FileCheck %s --check-prefix=SAT < %t.l3
// RUN: grep -E '^(nondet|replay|result):' %t.l3 | grep -v assert- > %t.l3.key
// RUN: grep -E '^(nondet|replay|result):' %t.c3 | grep -v assert- > %t.c3.key
// RUN: diff %t.l3.key %t.c3.key
// RUN: sea-vc --lower --unroll=3 --replay-original --program=loop %s | FileCheck %s --check-prefix=ORIG
// RUN: not sea-vc --lower --program=loop %s 2>&1 | FileCheck %s --check-prefix=REFUSE
// RUN: not sea-vc --program=loop %s 2>&1 | FileCheck %s --check-prefix=REFUSE
// RUN: sea-opt --sea-inline-loops %s | sea-vc --lower --unroll=3 --program=loop - | FileCheck %s --check-prefix=SAT
// RUN: sea-opt --sea-dump-loops %s -o /dev/null | FileCheck %s --check-prefix=LOOPS

// A sea.loop and its hand-written CFG twin (docs/design/PureLoops.md,
// "Minimal first step", 3): sea-vc --lower --unroll inlines the loop
// (sea-inline-loops) before sea-lcssa and sea-unroll, so both give the
// same cut (head, context), the same verdicts, and the same model names
// (nd.7.<ctx>, replayed as site 7 in contexts [0], [1], [2]). The assert
// fails when the loop exits in iteration 2, which needs 3 head visits:
// bound 2 reaches the cut (exit status 9), bound 3 finds it. Without
// --unroll the loop is refused (vc.loop-unlowered), as a CFG loop is. A
// counterexample replays on the program with the sea.loop
// (--replay-original runs it through the interpreter's sea.loop).
// CUT: unroll-bound-reached: head=1 ctx=[2]
// SAT: nondet: site=7 ctx=[2]
// SAT: result: sat
// ORIG: replay.original: status=assert-failed {{.*}}match=yes
// ORIG: result: sat
// REFUSE: vc.loop-unlowered
// The loops file (sea-dump-loops) has the sea.loop as its CFG loop: head 1.
// LOOPS: "loop": {
// LOOPS: "head": "1"
sea.program @loop {
  %z = sea.const 0 : i32
  sea.loop iter(%z : i32) exits [^done] {
  ^h(%i: i32):
    %three = sea.const 3 : i32
    %lt = sea.icmp ult, %i, %three : i32
    sea.cond_br %lt, ^b, ^o
  ^b:
    %x = sea.nondet "x" [7] : i32
    %one = sea.const 1 : i32
    %hit = sea.icmp eq, %x, %one : i32
    sea.cond_br %hit, ^x, ^n
  ^x:
    sea.loop.exit 0 (%i : i32)
  ^n:
    %one2 = sea.const 1 : i32
    %i1 = sea.add %i, %one2 : i32
    sea.loop.next %i1 : i32
  ^o:
    sea.loop.exit 0 (%i : i32)
  }
^done(%r: i32):
  %two = sea.const 2 : i32
  %ok = sea.icmp ne, %r, %two : i32
  sea.assert %ok
  sea.halt
}

sea.program @cfg {
  %z = sea.const 0 : i32
  sea.br ^h(%z : i32)
^h(%i: i32):
  %three = sea.const 3 : i32
  %lt = sea.icmp ult, %i, %three : i32
  sea.cond_br %lt, ^b, ^o
^b:
  %x = sea.nondet "x" [7] : i32
  %one = sea.const 1 : i32
  %hit = sea.icmp eq, %x, %one : i32
  sea.cond_br %hit, ^x, ^n
^x:
  sea.br ^done(%i : i32)
^n:
  %one2 = sea.const 1 : i32
  %i1 = sea.add %i, %one2 : i32
  sea.br ^h(%i1 : i32)
^o:
  sea.br ^done(%i : i32)
^done(%r: i32):
  %two = sea.const 2 : i32
  %ok = sea.icmp ne, %r, %two : i32
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
