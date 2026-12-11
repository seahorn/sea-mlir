// RUN: sea-vc --lower --program=proof %s | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc --lower --program=bad %s | FileCheck %s --check-prefix=BAD
// RUN: sea-vc --lower --program=bad --replay-original %s | FileCheck %s --check-prefix=ORIG
// RUN: sea-vc --lower --program=box_ok %s | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc --lower --program=box_bad %s | FileCheck %s --check-prefix=SAT
// RUN: sea-vc --lower --unroll=12 --program=loop %s | FileCheck %s --check-prefix=SAT
// RUN: sea-vc --lower --summarize-loops --program=summary %s | FileCheck %s --check-prefix=UNSAT
// RUN: bash -c 'sea-vc --lower --summarize-loops --program=summary_bad %s > %t.sb 2>&1; test $? -eq 10'
// RUN: FileCheck %s --check-prefix=STEP < %t.sb

// Macro calls in the VC (docs/design/PureFunctions.md): sea-vc inlines
// every sea.call first, so the VC, the lowering and the summaries see the
// macro's ops; a counterexample's assert-at names the macro's position,
// inlined-at the call. In a program block, a sea.box.all body, a CFG loop
// and a sea.loop summary (inv).

// UNSAT: result: unsat
// SAT: replay: assert-failed
// SAT: result: sat
// BAD: replay: assert-failed
// BAD: replay: assert-at: {{.*}}call.mlir:[[@LINE+11]]:8 inlined-at={{.*}}call.mlir:[[@LINE+33]]:9{{$}}
// BAD: result: sat
// ORIG: replay.original:{{.*}} match=yes
// STEP: replay: assert-at: {{.*}}call.mlir:{{[0-9]+:[0-9]+}} inlined-at={{.*}}call.mlir:[[@LINE+135]]:11{{$}}
// STEP: name=sea.summary.step
// STEP: summary-cex: unconfirmed loops=1

!m8 = !sea.mem<!sea.addr<8>, i8>

sea.func @in_range(%i: i32, %lo: i32, %hi: i32) -> i1 {
  %a = sea.icmp ule, %lo, %i : i32
  %b = sea.icmp ule, %i, %hi : i32
  %ok = sea.and %a, %b : i1
  sea.return %ok : i1
}

// a sum below a bound stays in range
sea.program @proof {
  %x = sea.nondet "x" [0] : i32
  %c100 = sea.const 100 : i32
  %lt = sea.icmp ult, %x, %c100 : i32
  sea.assume %lt
  %z = sea.const 0 : i32
  %ok = sea.call @in_range(%x, %z, %c100) : (i32, i32, i32) -> i1
  sea.assert %ok
  sea.halt
}

// claims every x is in [0, 100]
sea.program @bad {
  %x = sea.nondet "x" [0] : i32
  %c100 = sea.const 100 : i32
  %z = sea.const 0 : i32
  %ok = sea.call @in_range(%x, %z, %c100) : (i32, i32, i32) -> i1
  sea.assert %ok
  sea.halt
}

sea.func @small(%t: i64) -> i1 {
  %c = sea.const 100 : i64
  %ok = sea.icmp ult, %t, %c : i64
  sea.return %ok : i1
}

// every index of a box below 100 is small; with 200 it is not
sea.program @box_ok {
  %n = sea.const 100 : i64
  %all = sea.box.all (%t) = (0) to (%n) {
    %s = sea.call @small(%t) : (i64) -> i1
    sea.yield %s
  }
  sea.assert %all
  sea.halt
}

sea.program @box_bad {
  %n8 = sea.nondet "n" [0] : i8
  %n = sea.zext %n8 : i8 to i64
  %all = sea.box.all (%t) = (0) to (%n) {
    %s = sea.call @small(%t) : (i64) -> i1
    sea.yield %s
  }
  sea.assert %all
  sea.halt
}

sea.func @add1(%x: i32) -> i32 {
  %one = sea.const 1 : i32
  %y = sea.add %x, %one : i32
  sea.return %y : i32
}

// i counts to a nondet n through add1; i <= 10 fails at n >= 11
sea.program @loop {
  %n = sea.nondet "n" [0] : i32
  %c0 = sea.const 0 : i32
  sea.br ^head(%c0 : i32)
^head(%i: i32):
  %ten = sea.const 10 : i32
  %le = sea.icmp ule, %i, %ten : i32
  sea.assert %le
  %lt = sea.icmp ult, %i, %n : i32
  sea.cond_br %lt, ^body, ^done
^body:
  %i1 = sea.call @add1(%i) : (i32) -> i32
  sea.br ^head(%i1 : i32)
^done:
  sea.halt
}

// the counter loop of test/VC/loop-summary.mlir with Inv = in_range(i, 0,
// n) and Post v == n
sea.program @summary {
  %n = sea.nondet "n" [1] : i32
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) ins(%n : i32) exits [^done] {
  ^head(%i: i32, %n_: i32):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1 : i32
  ^out:
    sea.loop.exit 0 (%i : i32)
  } inv {
  ^bb0(%i: i32, %n_: i32):
    %z = sea.const 0 : i32
    %ok = sea.call @in_range(%i, %z, %n_) : (i32, i32, i32) -> i1
    sea.yield %ok
  } post 0 {
  ^bb0(%n_: i32, %i0: i32, %v: i32):
    %ok = sea.icmp eq, %v, %n_ : i32
    sea.yield %ok
  }
^done(%r: i32):
  %eq = sea.icmp eq, %r, %n : i32
  sea.assert %eq
  sea.halt
}

// steps of 2 leave the range: the step obligation fails in the macro
sea.program @summary_bad {
  %n = sea.nondet "n" [1] : i32
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) ins(%n : i32) exits [^done] {
  ^head(%i: i32, %n_: i32):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %c2 = sea.const 2 : i32
    %i1 = sea.add %i, %c2 : i32
    sea.loop.next %i1 : i32
  ^out:
    sea.loop.exit 0 (%i : i32)
  } inv {
  ^bb0(%i: i32, %n_: i32):
    %z = sea.const 0 : i32
    %ok = sea.call @in_range(%i, %z, %n_) : (i32, i32, i32) -> i1
    sea.yield %ok
  }
^done(%r: i32):
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
