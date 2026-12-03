// RUN: sea-run --input=1=2,2=1 %s | FileCheck %s --check-prefix=ORIG
// RUN: sea-opt --pass-pipeline='builtin.module(sea.program(sea-summarize-loops))' %s | sea-run '--input=1=2,2@[*]=1,3@[*]=0' - | FileCheck %s --check-prefix=SUM

// The interpreter runs a sea.loop as it is: the summary (here an invariant
// that is false on every state) is ignored. The summarized program reads
// the fresh state and the body's site at context [*] (input `<site>@[*]`,
// report `ctx=[*]`); here it fails the Step obligation (the invariant does
// not hold of the next state).
// ORIG-NOT: ctx=[*]
// ORIG: status: halted
// SUM: nondet: site=3 ctx=[*] callee=sea.summary.state width=32 value=0
// SUM: nondet: site=2 ctx=[*] callee=x width=32 value=1
// SUM: status: assert-failed
sea.program @p {
  %n = sea.nondet "n" [1] : i32
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) ins(%n : i32) exits [^done] {
  ^head(%i: i32, %n_: i32):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %x = sea.nondet "x" [2] : i32
    %i1 = sea.add %i, %x : i32
    sea.loop.next %i1 : i32
  ^out:
    sea.loop.exit 0
  } inv {
  ^bb0(%i: i32, %n_: i32):
    %z = sea.const 0 : i32
    %ok = sea.icmp eq, %i, %z : i32
    sea.yield %ok
  }
^done:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
