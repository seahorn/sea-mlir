// RUN: rm -rf %t && split-file %s %t
// DEFINE: %{rules} = sea-opt --mlir-print-debuginfo --sea-stamp-block-ids --sea-summarize-loops
// RUN: %{rules}='footprint=1 distinct=1 instrument-only=true manifest=%t/f.json' %t/flags.mlir | sea-opt | FileCheck %s
// RUN: FileCheck %s --check-prefix=MAN < %t/f.json
// RUN: %{rules}='strip-markers=true manifest=%t/plain.json' %t/flags.mlir | FileCheck %s --check-prefix=PLAIN
// RUN: %{rules}='pair=5 strip-markers=true manifest=%t/p.json' %t/prefix.mlir -o %t/p.mlir
// RUN: sea-opt %t/p.mlir | FileCheck %s --check-prefix=PREFIX
// RUN: sea-vc --lower --seam --link=%t/rank.mlir --program=pre.pair.5 %t/p.mlir | FileCheck %s --check-prefix=PAIRVC
// RUN: not %{rules}='pair=1+5 strip-markers=true manifest=%t/p2.json' %t/prefix.mlir -o /dev/null 2>&1 | FileCheck %s --check-prefix=TWO
// RUN: not %{rules}='footprint=1 strip-markers=true manifest=%t/w.json' %t/words.mlir -o /dev/null 2>&1 | FileCheck %s --check-prefix=WORDS
// RUN: not %{rules}='footprint=2 strip-markers=true manifest=%t/x.json' %t/mixed.mlir -o /dev/null 2>&1 | FileCheck %s --check-prefix=MIXED
// The summary havocs a shadow memory in a loop's state with an arbitrary
// shadow memory (docs/design/ShadowMemories.md, section 11), and the loop
// write rules take a pointer-indexed shadow written memory of the exact
// byte layout (docs/design/LoopWriteRules.md, stage 9): footprint's within
// compares the update's keys with the tile's, off(p) against off(a + lo),
// over the integers (the keys do not wrap), and distinct rests on no
// --check-inb. The prefix of a pair program is summarized by the plain
// path, so a loop with a shadow state before the pair's loop is
// summarized there. A pair of loops that write a shadow and a data memory
// writes no one chain (summarize.pair-chain); a shadow memory of a word
// layout is refused as a data one is (summarize.write-memory-kind).
// CHECK: %[[P:[0-9]+]] = sea.ptr.add %arg3, %{{[0-9]+}} : !sea.ptr<64>, i64
// CHECK: sea.store %arg1[%[[P]]]
// CHECK: %[[PB:[0-9]+]] = sea.ptr.base %[[P]] : !sea.ptr<64>
// CHECK-NEXT: %[[K0:[0-9]+]] = sea.ptr.diff %[[P]], %[[PB]] : !sea.ptr<64> -> i64
// CHECK-NEXT: %[[T:[0-9]+]] = sea.ptr.add %arg3, %{{[0-9]+}} : !sea.ptr<64>, i64
// CHECK-NEXT: %[[TB:[0-9]+]] = sea.ptr.base %[[T]] : !sea.ptr<64>
// CHECK-NEXT: %[[T0:[0-9]+]] = sea.ptr.diff %[[T]], %[[TB]] : !sea.ptr<64> -> i64
// CHECK-NEXT: sea.sub %[[K0]], %[[T0]] : i64
// CHECK: sea.icmp uge, %[[K0]], %[[T0]] : i64
// CHECK: sea.assert
// MAN: "rests_on": [],
// MAN-NEXT: "rule": "footprint",
// MAN: "rests_on": [],
// MAN-NEXT: "rule": "distinct",
// PLAIN: sea.mem.nondet "sea.summary.state" [{{[0-9]+}}] shadow
// PREFIX-LABEL: sea.program @pre.pair.5
// PREFIX: sea.mem.nondet "sea.summary.state" [{{[0-9]+}}] shadow : !sea.mem<!sea.ptr<64>, i8>
// PREFIX: sea.mem.nondet "sea.summary.exit" [{{[0-9]+}}] shadow : !sea.mem<!sea.ptr<64>, i8>
// PREFIX: sea.mem.nondet "sea.pair.a.state" [{{[0-9]+}}] : !sea.mem<!sea.ptr<64>, i8>
// PAIRVC: result: unsat
// TWO: loops 1+5 of program @pre refused: the second loop's written memory does not descend from the first loop's exit memory{{.*}}[summarize.pair-chain]
// WORDS: {footprint}: loop 1 of program @words refused: the written memory (state component 1) is not a data or shadow memory of the exact byte layout indexed by !sea.ptr<64>{{.*}}[summarize.write-memory-kind]
// A written memory that is shadow on one path and data on the other: the
// summary refusal comes first (section 4.4), summarize.shadow-state; the
// analysis alone says summarize.write-memory-kind (loop-writes-refuse.mlir).
// MIXED: {footprint}: loop 2 of program @mixed refused{{.*}}[summarize.shadow-state]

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

//--- words.mlir
!w = !sea.mem<!sea.ptr<64>, i32, aligned>
sea.program @words {
  %n = sea.nondet "n" [1] : i32
  %c16 = sea.const 16 : i64
  %a = sea.alloca %c16 align 4 [2] : i64 -> !sea.ptr<64>
  %z = sea.const 0 : i32
  %f0 = sea.mem.const %z shadow : !w
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %f0 : i32, !w) ins(%n, %a : i32, !sea.ptr<64>) exits [^done] {
  ^head(%i: i32, %f: !w, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %p = sea.ptr.index %a_ [%i] strides [4] offset 0 : !sea.ptr<64>, i32
    %one = sea.const 1 : i32
    %f1 = sea.store %f[%p], %one inplace : !w, i32
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %f1 : i32, !w
  ^out:
    sea.loop.exit 0 (%i : i32)
  } inv {
  ^bb0(%si: i32, %sf: !w, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^done(%r: i32):
  sea.halt
}

//--- mixed.mlir
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @mixed {
  %n = sea.nondet "n" [1] : i32
  %c = sea.nondet "c" [2] : i1
  %c4 = sea.const 4 : i64
  %a = sea.alloca %c4 align 1 [3] : i64 -> !sea.ptr<64>
  %z = sea.const 0 : i8
  %s0 = sea.mem.const %z shadow : !m
  %d0 = sea.mem.nondet "d" [4] : !m
  sea.cond_br %c, ^l(%s0 : !m), ^l(%d0 : !m)
^l(%f0: !m):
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
  ^bb0(%si: i32, %sf: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^done(%r: i32):
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
