// RUN: sea-opt --sea-stamp-block-ids %s 2>%t.err | FileCheck %s
// RUN: FileCheck %s --check-prefix=WARN < %t.err
// RUN: sea-opt --sea-dump-loops %s -o /dev/null | FileCheck %s --check-prefix=LOOPS
// RUN: sea-opt --sea-stamp-block-ids %s | sea-opt --sea-dump-loops -o /dev/null | FileCheck %s --check-prefix=LOOPS

// sea-stamp-block-ids (lib/Transforms/StampBlockIds.cpp): position ids on
// every CFG block of a program without any, sea.loop bodies included, in
// the block order sea-inline-loops gives, so the loop names (head ids) the
// loops file reports are the same with and without stamping. A program
// that has ids keeps them.

// CHECK-LABEL: sea.program @nest
// CHECK: sea.br ^{{.*}} {sea.block_ids = ["0"]}
// CHECK: sea.loop {{.*}} {sea.block_ids = ["1"]}
// CHECK: sea.cond_br {{.*}} {sea.block_ids = ["2"]}
// CHECK: sea.loop {{.*}} {sea.block_ids = ["3"]}
// CHECK: sea.cond_br {{.*}} {sea.block_ids = ["4"]}
// CHECK: sea.loop.next {{.*}} {sea.block_ids = ["5"]}
// CHECK: sea.loop.exit {{.*}} {sea.block_ids = ["6"]}
// CHECK: sea.loop.next {{.*}} {sea.block_ids = ["7"]}
// CHECK: sea.loop.exit {{.*}} {sea.block_ids = ["8"]}
// CHECK: sea.halt {sea.block_ids = ["9"]}
// A program with ids on some blocks only: left as it is, with a warning.
// WARN: program @tagged has sea.block_ids on some blocks only{{.*}}[stamp.partial-ids]
// CHECK-LABEL: sea.program @tagged
// CHECK: sea.br ^{{.*}} {sea.block_ids = ["a"]}
// CHECK-NEXT: ^
// CHECK-NEXT: sea.halt{{$}}

// LOOPS: "exits": [
// LOOPS-NEXT: "6"
// LOOPS: "head": "4",
// LOOPS: "exits": [
// LOOPS-NEXT: "8"
// LOOPS: "head": "2",
sea.program @nest {
  %c0 = sea.const 0 : i32
  sea.br ^pre
^pre:
  sea.loop iter(%c0 : i32) exits [^done] {
  ^h(%i: i32):
    %c = sea.nondet "c" [1] : i1
    sea.cond_br %c, ^in, ^out
  ^in:
    sea.loop iter(%i : i32) exits [^back] {
    ^h2(%j: i32):
      %d = sea.nondet "d" [2] : i1
      sea.cond_br %d, ^n2, ^x2
    ^n2:
      sea.loop.next %j : i32
    ^x2:
      sea.loop.exit 0 (%j : i32)
    }
  ^back(%k: i32):
    sea.loop.next %k : i32
  ^out:
    sea.loop.exit 0 (%i : i32)
  }
^done(%r: i32):
  sea.halt
}

sea.program @tagged {
  sea.br ^end {sea.block_ids = ["a"]}
^end:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
