// RUN: sea-opt --sea-lcssa --sea-lift-loops %s | FileCheck %s
// RUN: sea-opt --sea-lcssa %s -o %t.cfg.mlir
// RUN: sea-opt --sea-lift-loops %t.cfg.mlir -o %t.lifted.mlir
// RUN: sea-opt --sea-inline-loops %t.lifted.mlir -o %t.inlined.mlir
// RUN: sea-run %t.cfg.mlir --missing=random --seed=2 | grep -E '^(print|status|nondet):' > %t.r.cfg
// RUN: sea-run %t.cfg.mlir --missing=random --seed=6 | grep -E '^(print|status|nondet):' >> %t.r.cfg
// RUN: sea-run %t.cfg.mlir --missing=random --seed=8 | grep -E '^(print|status|nondet):' >> %t.r.cfg
// RUN: sea-run %t.lifted.mlir --missing=random --seed=2 | grep -E '^(print|status|nondet):' > %t.r.lifted
// RUN: sea-run %t.lifted.mlir --missing=random --seed=6 | grep -E '^(print|status|nondet):' >> %t.r.lifted
// RUN: sea-run %t.lifted.mlir --missing=random --seed=8 | grep -E '^(print|status|nondet):' >> %t.r.lifted
// RUN: sea-run %t.inlined.mlir --missing=random --seed=2 | grep -E '^(print|status|nondet):' > %t.r.inlined
// RUN: sea-run %t.inlined.mlir --missing=random --seed=6 | grep -E '^(print|status|nondet):' >> %t.r.inlined
// RUN: sea-run %t.inlined.mlir --missing=random --seed=8 | grep -E '^(print|status|nondet):' >> %t.r.inlined
// RUN: diff %t.r.cfg %t.r.lifted
// RUN: diff %t.r.cfg %t.r.inlined
// RUN: grep -q 'ctx=\[2,0\]' %t.r.lifted
// RUN: grep -q 'print: brk' %t.r.lifted
// RUN: grep -q 'print: done' %t.r.lifted

// Nested loops (docs/design/PureLoops.md, section 2, 4): the inner loop is
// a sea.loop in the outer one's body. It reads the outer state memory,
// an input of the inner loop; its `continue` of the outer loop passes that
// memory, so it exits to a new block of the outer body (`.w`) that passes
// the outer version itself to the outer loop.next. Its break of both loops
// is an inner exit to a block of the outer body that does the outer
// loop.exit. Runs (contexts [i, j]) equal those of the CFG loops and of the
// inlined lift.
// CHECK-LABEL: sea.program @nested
// CHECK: sea.loop iter({{.*}}) exits[{{.*}}] attributes {sea.block_ids = ["1.p0"]}
// CHECK: ^bb0(%{{.*}}: i32, %[[M:.*]]: !sea.mem<!sea.addr<64>, i8>):
// CHECK: sea.loop iter(%{{.*}} : i32) ins(%[[M]] : !sea.mem<!sea.addr<64>, i8>) exits[{{.*}}] attributes {sea.block_ids = ["2.p0"]}
// CHECK: sea.load
// CHECK: sea.loop.next %{{.*}} : i32
// The continue passes the outer memory itself, from a block outside the
// inner body:
// CHECK: sea.br ^[[NEXT:bb[0-9]+]](%{{.*}}, %[[M]] : i32, !sea.mem<!sea.addr<64>, i8>) {sea.block_ids = ["2.w{{[0-9]+}}"]}
// CHECK: ^[[NEXT]](%[[NI:.*]]: i32, %[[NM:.*]]: !sea.mem<!sea.addr<64>, i8>):
// CHECK-NEXT: sea.loop.next %[[NI]], %[[NM]]
// The break of both loops: the outer exit, after the inner loop.
// CHECK: sea.loop.exit {{[0-9]+}}(%{{.*}} : i32)
!m = !sea.mem<!sea.addr<64>, i8>
sea.program @nested {
  %m0 = sea.mem.nondet "m" [1] : !m
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  sea.br ^oh(%z, %m0 : i32, !m)
^oh(%i: i32, %m: !m):
  %k = sea.const 3 : i32
  %lt = sea.icmp ult, %i, %k : i32
  %i1 = sea.add %i, %one : i32
  sea.cond_br %lt, ^ih(%z : i32), ^done(%m : !m)
^ih(%j: i32):
  %c0 = sea.const 0 : i64
  %a = sea.addr.from_int %c0 : i64 to !sea.addr<64>
  %v = sea.load %m[%a] : !m -> i8
  sea.print "v" %v : i8
  %x = sea.nondet "x" [2] : i32
  sea.print "x" %x : i32
  %b = sea.nondet "b" [3] : i1
  sea.cond_br %b, ^ib, ^oh(%i1, %m : i32, !m)
^ib:
  %e = sea.nondet "e" [4] : i1
  sea.cond_br %e, ^brk(%j : i32), ^ilatch
^ilatch:
  %j1 = sea.add %j, %one : i32
  %two = sea.const 2 : i32
  %jl = sea.icmp ult, %j1, %two : i32
  sea.cond_br %jl, ^ih(%j1 : i32), ^cont
^cont:
  %w = sea.zext %j1 : i32 to i64
  %aw = sea.addr.from_int %w : i64 to !sea.addr<64>
  %t = sea.trunc %j1 : i32 to i8
  %m1 = sea.store %m[%aw], %t inplace : !m, i8
  sea.br ^oh(%i1, %m1 : i32, !m)
^brk(%r: i32):
  sea.print "brk" %r : i32
  sea.halt
^done(%mf: !m):
  sea.print "done" %z : i32
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
