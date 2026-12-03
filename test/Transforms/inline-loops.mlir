// RUN: sea-opt --sea-inline-loops %s | FileCheck %s
// RUN: sea-opt --sea-inline-loops --sea-lcssa --sea-unroll=bound=3 %s | FileCheck %s --check-prefix=UNROLL

// sea-inline-loops (docs/design/PureLoops.md): the sea.loop becomes a
// branch to its head with the initial state; the head keeps the state
// arguments only (the inputs are the operands); loop.next is the back edge,
// loop.exit j a branch to exit successor j; block ids stay on the branches.
// CHECK-LABEL: sea.program @p
// CHECK-NOT: sea.loop
// CHECK: %[[N:.*]] = sea.nondet "n" [1] : i32
// CHECK: sea.br ^[[H:bb[0-9]+]](%{{.*}} : i32) {sea.block_ids = ["0"]}
// CHECK: ^[[H]](%[[I:.*]]: i32):
// CHECK: sea.icmp ult, %[[I]], %[[N]] : i32
// CHECK: sea.br ^[[H]](%{{.*}} : i32) {sea.block_ids = ["2"]}
// CHECK: sea.br ^{{.*}}(%[[I]] : i32) {sea.block_ids = ["3"]}
// CHECK-NOT: sea.loop
// The result is what sea-lcssa / sea-unroll take: loop-free copies.
// UNROLL: sea.unroll_cut
sea.program @p {
  %n = sea.nondet "n" [1] : i32
  %z = sea.const 0 : i32
  sea.loop iter(%z : i32) ins(%n : i32) exits [^done] attributes {sea.block_ids = ["0"]} {
  ^h(%i: i32, %n_: i32):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^b, ^o {sea.block_ids = ["1"]}
  ^b:
    %x = sea.nondet "x" [2] : i32
    %one = sea.const 1 : i32
    %i1 = sea.add %i, %one : i32
    sea.loop.next %i1 : i32 {sea.block_ids = ["2"]}
  ^o:
    sea.loop.exit 0 (%i : i32) {sea.block_ids = ["3"]}
  }
^done(%r: i32):
  sea.halt {sea.block_ids = ["4"]}
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
