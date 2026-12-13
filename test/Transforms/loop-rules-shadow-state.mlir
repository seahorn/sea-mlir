// RUN: rm -rf %t && split-file %s %t
// DEFINE: %{rules} = sea-opt --mlir-print-debuginfo --sea-stamp-block-ids --sea-summarize-loops
// RUN: not %{rules}='footprint=1 distinct=1 strip-markers=true manifest=%t/f.json' %t/flags.mlir -o /dev/null 2>&1 | FileCheck %s
// RUN: %{rules}='strip-markers=true manifest=%t/plain.json' %t/flags.mlir | FileCheck %s --check-prefix=PLAIN
// RUN: %{rules}='pair=5 strip-markers=true manifest=%t/p.json' %t/prefix.mlir -o %t/p.mlir
// RUN: sea-opt %t/p.mlir | FileCheck %s --check-prefix=PREFIX
// RUN: sea-vc --lower --seam --link=%t/rank.mlir --program=pre.pair.5 %t/p.mlir | FileCheck %s --check-prefix=PAIRVC
// RUN: not %{rules}='pair=1+5 strip-markers=true manifest=%t/p2.json' %t/prefix.mlir -o /dev/null 2>&1 | FileCheck %s --check-prefix=TWO
// RUN: not %{rules}='effect=1+5 strip-markers=true manifest=%t/e2.json' %t/prefix.mlir -o /dev/null 2>&1 | FileCheck %s --check-prefix=TWO
// The summary havocs a shadow memory in a loop's state with an arbitrary
// shadow memory (docs/design/ShadowMemories.md, section 11), but the loop
// write rules do not take one yet (docs/design/LoopWriteRules.md, stage
// 9): a rule on such a loop is refused as before, summarize.shadow-state.
// The prefix of a pair program is summarized by the plain path, so a loop
// with a shadow state before the pair's loop is summarized there.
// CHECK: {footprint}: loop 1 of program @flags refused: the loop write rules do not take a shadow memory in the loop's state yet{{.*}}[summarize.shadow-state]
// CHECK: {distinct}: loop 1 of program @flags refused{{.*}}[summarize.shadow-state]
// PLAIN: sea.mem.nondet "sea.summary.state" [{{[0-9]+}}] shadow
// PREFIX-LABEL: sea.program @pre.pair.5
// PREFIX: sea.mem.nondet "sea.summary.state" [{{[0-9]+}}] shadow : !sea.mem<!sea.ptr<64>, i8>
// PREFIX: sea.mem.nondet "sea.summary.exit" [{{[0-9]+}}] shadow : !sea.mem<!sea.ptr<64>, i8>
// PREFIX: sea.mem.nondet "sea.pair.a.state" [{{[0-9]+}}] : !sea.mem<!sea.ptr<64>, i8>
// PAIRVC: result: unsat
// TWO: loops 1+5 of program @pre refused: loop 1: the loop write rules do not take a shadow memory in the loop's state yet{{.*}}[summarize.shadow-state]

//--- flags.mlir
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @flags {
  %n = sea.nondet "n" [1] : i32
  %c4 = sea.const 4 : i64
  %a = sea.alloca %c4 align 1 [2] : i64 -> !sea.ptr<64>
  %z = sea.const 0 : i8
  %f0 = sea.mem.const %z shadow : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %f0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^done] {
  ^head(%i: i32, %f: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %i64 = sea.zext %i : i32 to i64
    %p = sea.ptr.add %a_, %i64 : !sea.ptr<64>, i64
    %one = sea.const 1 : i8
    %f1 = sea.store %f[%p], %one inplace : !m, i8
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %f1 : i32, !m
  ^out:
    sea.loop.exit 0 (%i : i32)
  } inv {
  ^bb0(%i: i32, %f: !m, %n_: i32, %a_: !sea.ptr<64>):
    %ok = sea.icmp ule, %i, %n_ : i32
    sea.yield %ok
  }
^done(%r: i32):
  sea.halt
}

//--- prefix.mlir
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @pre {
  %n = sea.nondet "n" [1] : i32
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %z = sea.const 0 : i8
  %f0 = sea.mem.const %z shadow : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %f0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^mid] {
  ^head(%i: i32, %f: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %one = sea.const 1 : i8
    %p = sea.ptr.index %a_ [%i] strides [1] offset 0 : !sea.ptr<64>, i32
    %f1 = sea.store %f[%p], %one inplace : !m, i8
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %f1 : i32, !m
  ^out:
    sea.loop.exit 0 (%i, %f : i32, !m)
  } inv {
  ^bb0(%si: i32, %sf: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  } post 0 {
  ^bb0(%pn: i32, %pb: !sea.ptr<64>, %pi0: i32, %pf0: !m, %vi: i32, %vf: !m):
    %ok = sea.icmp eq, %vi, %pn : i32
    sea.yield %ok
  }
^mid(%k: i32, %fk: !m):
  sea.loop iter(%c0, %m0 : i32, !m) ins(%k, %a : i32, !sea.ptr<64>) exits [^done] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %p = sea.ptr.index %a_ [%i] strides [1] offset 0 : !sea.ptr<64>, i32
    %m1 = sea.store %m[%p], %v inplace : !m, i8
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%i, %m : i32, !m)
  } inv {
  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^done(%ri: i32, %rm: !m):
  sea.halt
}

//--- rank.mlir
sea.func @pre.loop.5.rank(%i: i32, %n: i32) -> i64 {
  %r = sea.zext %i : i32 to i64
  sea.return %r : i64
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
