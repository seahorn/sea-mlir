// sea-dump-loops{format=wto} sees a sea.loop as a CFG loop, as the JSON form
// does (it prints the WTO of an inlined clone; the input stays as read), and
// refuses options of the other format.
// RUN: sea-opt --sea-dump-loops=format=wto %s 2>&1 >/dev/null | FileCheck %s
// RUN: sea-opt --sea-dump-loops=format=wto %s 2>/dev/null | FileCheck %s --check-prefix=OUT
// RUN: not sea-opt --sea-dump-loops="format=wto bound=2" %s -o /dev/null 2>&1 | FileCheck %s --check-prefix=ERR-WTO
// RUN: not sea-opt --sea-dump-loops="edges=true" %s -o /dev/null 2>&1 | FileCheck %s --check-prefix=ERR-EDGES
// RUN: not sea-opt --sea-dump-loops="format=text" %s -o /dev/null 2>&1 | FileCheck %s --check-prefix=ERR-FORMAT

// CHECK: wto.program: fill
// CHECK: wto: ^bb0 (^bb1 ^bb2 ^bb4) ^bb5 ^bb6 ^bb3 ^bb7
// CHECK: wto.cfg: reducible
// CHECK: wto.loop-info: match
// OUT: sea.loop
// ERR-WTO: out, bound and at belong to format=json
// ERR-EDGES: only with format=wto
// ERR-FORMAT: 'text' is not json or wto

!m = !sea.mem<!sea.ptr<64>, i8>

sea.program @fill {
  %n = sea.nondet "n" [1] : i32
  %m0 = sea.mem.nondet "m" [2] : !m
  %s = sea.const 8 : i64
  %a = sea.alloca %s align 1 [3] : i64 -> !sea.ptr<64>
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %m0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>)
      exits [^done, ^brk] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %x = sea.nondet "x" [4] : i8
    %i64 = sea.zext %i : i32 to i64
    %p = sea.ptr.add %a_, %i64 : !sea.ptr<64>, i64
    %m1 = sea.store %m[%p], %x inplace : !m, i8
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    %z = sea.const 0 : i8
    %e = sea.icmp eq, %x, %z : i8
    sea.cond_br %e, ^b, ^nx
  ^b:
    sea.loop.exit 1 (%i1 : i32)
  ^nx:
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  }
^done(%m2: !m):
  sea.halt
^brk(%k: i32):
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
