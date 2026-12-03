// RUN: sea-opt --sea-lift-loops %s | FileCheck %s
// RUN: sea-run %s '--input=3=3,4@[1]=9' --missing=random --seed=5 | grep -E '^(print|status|nondet):' > %t.cfg
// RUN: sea-opt --sea-lift-loops %s | sea-run - '--input=3=3,4@[1]=9' --missing=random --seed=5 | grep -E '^(print|status|nondet):' > %t.lifted
// RUN: diff %t.cfg %t.lifted
// RUN: grep -q 'ctx=\[2\]' %t.lifted
// RUN: sea-opt --sea-lift-loops --sea-inline-loops %s | sea-run - '--input=3=3,4@[1]=9' --missing=random --seed=5 | grep -E '^(print|status|nondet):' > %t.inlined
// RUN: diff %t.cfg %t.inlined

// sea-lift-loops (docs/design/PureLoops.md, section 2): the head's
// arguments are the state; the values the loop reads from before it are
// inputs (here the bound and a memory it only loads from), constants are
// cloned into the body; the back edge becomes loop.next, the exit edge of
// the cond_br goes through a new body block that does loop.exit 0; the
// preheader holds the sea.loop. Heads keep their (position) ids. The
// lifted program and its inlining run as the CFG loop does, with the same
// (site, context) reads.
!m = !sea.mem<!sea.addr<64>, i8>
// CHECK-LABEL: sea.program @simple
// CHECK: %[[IN:.*]] = sea.mem.nondet "in" [2]
// CHECK: %[[N:.*]] = sea.nondet "n" [3] : i32
// CHECK: ^[[P:bb[0-9]+]](%[[I0:.*]]: i32, %[[M0:.*]]: !sea.mem
// CHECK-NEXT: sea.loop iter(%[[I0]], %[[M0]] : i32, !sea.mem<!sea.addr<64>, i8>) ins(%[[N]], %[[IN]] : i32, !sea.mem<!sea.addr<64>, i8>) exits[^[[X:bb[0-9]+]]] attributes {sea.block_ids = ["1.p0"]}
// CHECK-NEXT: ^bb0(%[[I:.*]]: i32, %[[M:.*]]: !sea.mem<!sea.addr<64>, i8>, %[[N_:.*]]: i32, %[[IN_:.*]]: !sea.mem<!sea.addr<64>, i8>):
// CHECK-NEXT: %[[ONE:.*]] = sea.const 1 : i32
// CHECK: sea.icmp ult, %[[I]], %[[N_]]
// CHECK: sea.cond_br %{{.*}}, ^[[B:bb[0-9]+]], ^[[E:bb[0-9]+]](%[[I]], %[[M]] : {{.*}}) {sea.block_ids = ["1"]}
// CHECK: ^[[E]](%[[EI:.*]]: i32, %[[EM:.*]]: !sea.mem<!sea.addr<64>, i8>):
// CHECK-NEXT: sea.loop.exit 0(%[[EI]], %[[EM]] : {{.*}}) {sea.block_ids = ["1.e0"]}
// CHECK: ^[[B]]:
// CHECK: sea.load %[[IN_]]
// CHECK: sea.add %[[I]], %[[ONE]]
// CHECK: sea.loop.next {{.*}} {sea.block_ids = ["2"]}
// CHECK: ^[[X]](%{{.*}}: i32, %{{.*}}: !sea.mem
// CHECK-NOT: sea.loop
sea.program @simple {
  %m0 = sea.mem.nondet "m" [1] : !m
  %in = sea.mem.nondet "in" [2] : !m
  %n = sea.nondet "n" [3] : i32
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  sea.br ^h(%z, %m0 : i32, !m)
^h(%i: i32, %m: !m):
  %lt = sea.icmp ult, %i, %n : i32
  sea.cond_br %lt, ^b, ^x(%i, %m : i32, !m)
^b:
  %w = sea.zext %i : i32 to i64
  %a = sea.addr.from_int %w : i64 to !sea.addr<64>
  %v = sea.load %in[%a] : !m -> i8
  %m1 = sea.store %m[%a], %v inplace : !m, i8
  %x = sea.nondet "x" [4] : i32
  sea.print "x" %x : i32
  %i1 = sea.add %i, %one : i32
  sea.br ^h(%i1, %m1 : i32, !m)
^x(%r: i32, %mr: !m):
  sea.print "r" %r : i32
  %c0 = sea.const 0 : i64
  %a0 = sea.addr.from_int %c0 : i64 to !sea.addr<64>
  %v0 = sea.load %mr[%a0] : !m -> i8
  sea.print "cell" %v0 : i8
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
