// RUN: not sea-vc --lower --summarize-loops %s 2>&1 | FileCheck %s --check-prefix=D8
// RUN: sea-vc --lower --summarize-loops --unroll=3 --unroll-check-cuts %s 2>&1 | FileCheck %s --check-prefix=D8U

// D8 of docs/design/PureLoops.md, first slice: a summary that would havoc
// a memory is refused when the program may put pointer pieces in a memory
// (a fresh memory holds none); the loop keeps its CFG path: refused
// without --unroll (vc.loop-unlowered), unrolled and proved with it.
// D8: [summarize.mem-pointer-pieces]
// D8: [vc.loop-unlowered]
// D8U: [summarize.mem-pointer-pieces]
// D8U: summarize: loops=0 refused=1
// D8U: unroll-cuts: unreachable
// D8U: result: unsat

!pm = !sea.mem<!sea.ptr<64>, i8>
sea.program @d8 {
  %m0 = sea.mem.nondet "m" [1] : !pm
  %s = sea.const 8 : i64
  %a = sea.alloca %s align 8 [2] : i64 -> !sea.ptr<64>
  %m1 = sea.store %m0[%a], %a inplace : !pm, !sea.ptr<64>
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %m1 : i32, !pm) exits [^done] {
  ^head(%i: i32, %m: !pm):
    %two = sea.const 2 : i32
    %lt = sea.icmp ult, %i, %two : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %one = sea.const 1 : i32
    %i1 = sea.add %i, %one : i32
    sea.loop.next %i1, %m : i32, !pm
  ^out:
    sea.loop.exit 0 (%i : i32)
  } inv {
  ^bb0(%i: i32, %m: !pm):
    %two = sea.const 2 : i32
    %ok = sea.icmp ule, %i, %two : i32
    sea.yield %ok
  }
^done(%r: i32):
  %two = sea.const 2 : i32
  %e = sea.icmp eq, %r, %two : i32
  sea.assert %e
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
