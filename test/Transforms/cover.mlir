// sea.cover in the passes. sea-split-covers: the cover becomes a branch on
// its condition to a block holding its reach-site marker (sea-vc --reach,
// kind covers); sea-erase-covers drops every cover. The passes that cannot
// carry a cover refuse it instead of dropping it.
// RUN: split-file %s %t
// RUN: sea-opt --pass-pipeline='builtin.module(sea.program(sea-split-covers))' %t/one.mlir | FileCheck %s --check-prefix=SPLIT
// SPLIT: %[[C:.*]] = sea.icmp eq
// SPLIT-NEXT: sea.cond_br %[[C]], ^[[HIT:bb[0-9]+]], ^[[PASS:bb[0-9]+]]
// SPLIT: ^[[PASS]]:
// SPLIT-NEXT: sea.br ^[[REST:bb[0-9]+]]
// SPLIT: ^[[HIT]]:
// SPLIT-NEXT: sea.print "sea.cover" {sea.reach_site = 4 : i64}
// SPLIT-NEXT: sea.br ^[[REST]]
// SPLIT: ^[[REST]]:
// SPLIT-NEXT: sea.assert
// SPLIT-NOT: sea.cover
// RUN: sea-opt --sea-erase-covers %t/one.mlir | FileCheck %s --check-prefix=ERASE
// ERASE-NOT: sea.cover
// ERASE: sea.assert
// RUN: not sea-opt --sea-split-asserts %t/one.mlir 2>&1 | FileCheck %s --check-prefix=SPLITA
// SPLITA: [split-asserts.cover]
// RUN: not sea-opt --pass-pipeline='builtin.module(sea.program(sea-sink-assumes))' %t/one.mlir 2>&1 | FileCheck %s --check-prefix=SINK
// SINK: [sea-sink-assumes.cover]
// The VC encodes no cover: a program that reaches it with one (here
// sea-seam-export, which encodes the input as it is) is an error.
// RUN: not sea-seam-export %t/one.mlir 2>&1 | FileCheck %s --check-prefix=VC
// VC: [vc.cover-op]
// sea-summarize-loops keeps a loop whose body holds a cover.
// RUN: sea-opt --pass-pipeline='builtin.module(sea-summarize-loops)' %t/loop.mlir 2>%t/loop.err | FileCheck %s --check-prefix=SUM
// RUN: FileCheck %s --check-prefix=SUMWARN < %t/loop.err
// SUM: sea.loop
// SUM: sea.cover
// SUM: } inv {
// SUMWARN: the body holds a sea.cover{{.*}}[summarize.cover]
// A cover in a sea.loop body: the reach lowering needs it in the program's
// body (sea-vc --unroll inlines the loop first).
// RUN: not sea-opt --pass-pipeline='builtin.module(sea.program(sea-split-covers))' %t/loop.mlir 2>&1 | FileCheck %s --check-prefix=NESTED
// NESTED: [reach.cover-nested]

//--- one.mlir
sea.program @main {
  %x = sea.nondet "x" [0] : i8
  %c = sea.const 3 : i8
  %e = sea.icmp eq, %x, %c : i8
  sea.cover %e {sea.reach_site = 4 : i64}
  sea.assert %e
  sea.halt
}

//--- loop.mlir
sea.program @main {
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) exits [^end] {
  ^h(%i: i32):
    %k = sea.const 0 : i32
    %z = sea.icmp eq, %i, %k : i32
    sea.cover %z
    sea.loop.exit 0
  } inv {
  ^bb0(%i: i32):
    %t = sea.const 1 : i1
    sea.yield %t
  }
^end:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
