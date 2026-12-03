// RUN: sea-vc --lower --summarize-loops --unroll=4 --unroll-check-cuts --program=loop_ok %s | FileCheck %s --check-prefix=OK
// RUN: bash -c 'sea-vc --lower --summarize-loops --unroll=4 --unroll-check-cuts --program=loop_bad %s > %t.lb 2>&1; test $? -eq 10'
// RUN: FileCheck %s --check-prefix=BAD < %t.lb
// RUN: sea-vc --lower --summarize-loops --unroll=4 --unroll-check-cuts --program=cfg_ok %s | FileCheck %s --check-prefix=OK
// RUN: bash -c 'sea-vc --lower --summarize-loops --unroll=4 --program=cfg_bad %s > %t.cb 2>&1; test $? -eq 10'
// RUN: FileCheck %s --check-prefix=BAD < %t.cb
// RUN: bash -c 'sea-vc --lower --summarize-loops --unroll=2 --unroll-check-cuts --program=loop_ok %s > %t.cut 2>&1; test $? -eq 9'
// RUN: FileCheck %s --check-prefix=CUT < %t.cut
// RUN: sea-vc --lower --summarize-loops --unroll=4 --program=loop_ok --unroll-loops-out=%t.json %s > /dev/null
// RUN: FileCheck %s --check-prefix=FILE < %t.json
// RUN: sea-vc --lower --summarize-loops --unroll=2 --program=dead %s | FileCheck %s --check-prefix=DEAD

// A summarized sea.loop followed by a loop that still unrolls: a
// sea.loop (inlined, then unrolled) or a CFG loop. sea-unroll keeps the
// summarized iteration's sites at [*] (outside every loop, never
// copied). Safe: unsat, the cuts unreachable. A failure in the unrolled
// loop is a run of the summarized program; it is reported unconfirmed
// (exit 10) like every sat of a summarized program, although it reads
// no fresh value of the failing loop. Bound 2 leaves a reachable cut of
// the unrolled loop: the cut check reports it (exit 9), not an
// unconfirmed counterexample. The loops file is written after the
// summarizing: only the unrolled loop is in it.
// OK: summarize: loops=1 refused=0
// OK: unroll-cuts: unreachable
// OK: result: unsat
// BAD: summarize: loops=1 refused=0
// BAD: replay: assert-failed
// BAD: summary-cex: unconfirmed loops=1
// BAD: result: unknown
// CUT: unroll-bound-reached: head=5
// CUT: result: unknown
// A summarized body with an unreachable block holding a site (at [*]
// after summarizing): sea-unroll drops the block, no unroll.site-context.
// DEAD: summarize: loops=1 refused=0
// DEAD: result: unsat
// FILE: "head": "5"
// FILE-NOT: "head":

sea.program @loop_ok {
  %n = sea.nondet "n" [1] : i32
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) ins(%n : i32) exits [^mid] {
  ^head(%i: i32, %n_: i32):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %x = sea.nondet "x" [2] : i32
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1 : i32
  ^out:
    sea.loop.exit 0 (%i : i32)
  } inv {
  ^bb0(%i: i32, %n_: i32):
    %ok = sea.icmp ule, %i, %n_ : i32
    sea.yield %ok
  } post 0 {
  ^bb0(%n_: i32, %i0: i32, %v: i32):
    %ok = sea.icmp eq, %v, %n_ : i32
    sea.yield %ok
  }
^mid(%r: i32):
  %z = sea.const 0 : i32
  sea.loop iter(%z : i32) exits [^done] {
  ^h(%j: i32):
    %three = sea.const 3 : i32
    %lt = sea.icmp ult, %j, %three : i32
    sea.cond_br %lt, ^b, ^o
  ^b:
    %y = sea.nondet "y" [3] : i32
    %one = sea.const 1 : i32
    %j1 = sea.add %j, %one : i32
    sea.loop.next %j1 : i32
  ^o:
    sea.loop.exit 0 (%j : i32)
  }
^done(%k: i32):
  %e1 = sea.icmp eq, %r, %n : i32
  %three2 = sea.const 3 : i32
  %e2 = sea.icmp eq, %k, %three2 : i32
  %e = sea.and %e1, %e2 : i1
  sea.assert %e
  sea.halt
}

sea.program @loop_bad {
  %n = sea.nondet "n" [1] : i32
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) ins(%n : i32) exits [^mid] {
  ^head(%i: i32, %n_: i32):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %x = sea.nondet "x" [2] : i32
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1 : i32
  ^out:
    sea.loop.exit 0 (%i : i32)
  } inv {
  ^bb0(%i: i32, %n_: i32):
    %ok = sea.icmp ule, %i, %n_ : i32
    sea.yield %ok
  } post 0 {
  ^bb0(%n_: i32, %i0: i32, %v: i32):
    %ok = sea.icmp eq, %v, %n_ : i32
    sea.yield %ok
  }
^mid(%r: i32):
  %z = sea.const 0 : i32
  sea.loop iter(%z : i32) exits [^done] {
  ^h(%j: i32):
    %three = sea.const 3 : i32
    %lt = sea.icmp ult, %j, %three : i32
    sea.cond_br %lt, ^b, ^o
  ^b:
    %y = sea.nondet "y" [3] : i32
    %one = sea.const 1 : i32
    %j1 = sea.add %j, %one : i32
    sea.loop.next %j1 : i32
  ^o:
    sea.loop.exit 0 (%j : i32)
  }
^done(%k: i32):
  %e1 = sea.icmp eq, %r, %n : i32
  %three2 = sea.const 2 : i32
  %e2 = sea.icmp eq, %k, %three2 : i32
  %e = sea.and %e1, %e2 : i1
  sea.assert %e
  sea.halt
}

sea.program @cfg_ok {
  %n = sea.nondet "n" [1] : i32
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) ins(%n : i32) exits [^mid] {
  ^head(%i: i32, %n_: i32):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %x = sea.nondet "x" [2] : i32
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1 : i32
  ^out:
    sea.loop.exit 0 (%i : i32)
  } inv {
  ^bb0(%i: i32, %n_: i32):
    %ok = sea.icmp ule, %i, %n_ : i32
    sea.yield %ok
  } post 0 {
  ^bb0(%n_: i32, %i0: i32, %v: i32):
    %ok = sea.icmp eq, %v, %n_ : i32
    sea.yield %ok
  }
^mid(%r: i32):
  %z = sea.const 0 : i32
  sea.br ^h(%z : i32)
^h(%j: i32):
  %three = sea.const 3 : i32
  %lt = sea.icmp ult, %j, %three : i32
  sea.cond_br %lt, ^b, ^done(%j : i32)
^b:
  %y = sea.nondet "y" [3] : i32
  %one = sea.const 1 : i32
  %j1 = sea.add %j, %one : i32
  sea.br ^h(%j1 : i32)
^done(%k: i32):
  %e1 = sea.icmp eq, %r, %n : i32
  %three2 = sea.const 3 : i32
  %e2 = sea.icmp eq, %k, %three2 : i32
  %e = sea.and %e1, %e2 : i1
  sea.assert %e
  sea.halt
}

sea.program @cfg_bad {
  %n = sea.nondet "n" [1] : i32
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) ins(%n : i32) exits [^mid] {
  ^head(%i: i32, %n_: i32):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %x = sea.nondet "x" [2] : i32
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1 : i32
  ^out:
    sea.loop.exit 0 (%i : i32)
  } inv {
  ^bb0(%i: i32, %n_: i32):
    %ok = sea.icmp ule, %i, %n_ : i32
    sea.yield %ok
  } post 0 {
  ^bb0(%n_: i32, %i0: i32, %v: i32):
    %ok = sea.icmp eq, %v, %n_ : i32
    sea.yield %ok
  }
^mid(%r: i32):
  %z = sea.const 0 : i32
  sea.br ^h(%z : i32)
^h(%j: i32):
  %three = sea.const 3 : i32
  %lt = sea.icmp ult, %j, %three : i32
  sea.cond_br %lt, ^b, ^done(%j : i32)
^b:
  %y = sea.nondet "y" [3] : i32
  %one = sea.const 1 : i32
  %j1 = sea.add %j, %one : i32
  sea.br ^h(%j1 : i32)
^done(%k: i32):
  %e1 = sea.icmp eq, %r, %n : i32
  %three2 = sea.const 2 : i32
  %e2 = sea.icmp eq, %k, %three2 : i32
  %e = sea.and %e1, %e2 : i1
  sea.assert %e
  sea.halt
}

sea.program @dead {
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) exits [^mid] {
  ^head(%i: i32):
    %c4 = sea.const 4 : i32
    %lt = sea.icmp ult, %i, %c4 : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1 : i32
  ^dead:
    %x = sea.nondet "x" [2] : i32
    sea.loop.next %x : i32
  ^out:
    sea.loop.exit 0 (%i : i32)
  } inv {
  ^bb0(%i: i32):
    %c4 = sea.const 4 : i32
    %ok = sea.icmp ule, %i, %c4 : i32
    sea.yield %ok
  }
^mid(%r: i32):
  sea.br ^h
^h:
  %c = sea.nondet "c" [3] : i1
  sea.cond_br %c, ^h, ^x
^x:
  %c4b = sea.const 4 : i32
  %e = sea.icmp ule, %r, %c4b : i32
  sea.assert %e
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
