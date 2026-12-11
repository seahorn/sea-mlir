// sea::loopWrites: a memory that leaves the body through sea.loop.exit, or
// reaches a block argument through a nested loop's exit, must be a version
// of a memory state component's chain; otherwise a memory replaces a chain
// or leaves the loop unseen (summarize.write-op). Each loop here was
// accepted before that check, with writes missing.
// RUN: not sea-opt --sea-test-loop-writes %s -o /dev/null 2>&1 | FileCheck %s

!m = !sea.mem<!sea.ptr<64>, i8>

// No memory state; the exit passes a memory made in the body.
// CHECK-LABEL: loop-writes.program: exit_nondet
// CHECK-NEXT: loop-writes.loop: #0
// CHECK-NEXT: loop-writes.refused: summarize.write-op
// CHECK: sea.loop.exit passes a memory that is not a version of a memory state component's chain{{.*}}[summarize.write-op]
sea.program @exit_nondet {
  %c0 = sea.const 0 : i8
  sea.loop iter(%c0 : i8) exits [^done] {
  ^head(%s: i8):
    %f = sea.mem.nondet "f" [1] : !m
    sea.loop.exit 0 (%f : !m)
  }
^done(%mf: !m):
  sea.halt
}

// The exit passes a memmove from a version of the chain into a memory made
// in the body.
// CHECK-LABEL: loop-writes.program: exit_other
// CHECK-NEXT: loop-writes.loop: #0
// CHECK-NEXT: loop-writes.refused: summarize.write-op
// CHECK: sea.loop.exit passes a memory that is not a version of a memory state component's chain{{.*}}[summarize.write-op]
sea.program @exit_other {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %c = sea.nondet "c" [2] : i1
  %m0 = sea.mem.nondet "m" [3] : !m
  sea.loop iter(%m0 : !m) ins(%a, %c : !sea.ptr<64>, i1) exits [^done] {
  ^head(%m: !m, %a_: !sea.ptr<64>, %c_: i1):
    %v = sea.const 1 : i8
    %m1 = sea.store %m[%a_], %v inplace : !m, i8
    sea.cond_br %c_, ^nx, ^ex
  ^nx:
    sea.loop.next %m1 : !m
  ^ex:
    %h = sea.mem.nondet "h" [4] : !m
    %len = sea.const 4 : i64
    %h1 = sea.memmove %h[%a_], %m1[%a_], %len inplace : !m
    sea.loop.exit 0 (%h1 : !m)
  }
^done(%mf: !m):
  sea.halt
}

// A block argument joins the state memory with a memory a nested loop
// makes and passes out through its exit.
// CHECK-LABEL: loop-writes.program: nested_join
// CHECK-NEXT: loop-writes.loop: #0
// CHECK-NEXT: loop-writes.refused: summarize.write-op
// CHECK: a block argument of the body receives a memory that is not a version of a memory state component's chain{{.*}}[summarize.write-op]
sea.program @nested_join {
  %c = sea.nondet "c" [1] : i1
  %m0 = sea.mem.nondet "m" [2] : !m
  sea.loop iter(%m0 : !m) ins(%c : i1) exits [^done] {
  ^head(%m: !m, %c_: i1):
    sea.cond_br %c_, ^l, ^r
  ^l:
    sea.br ^j(%m : !m)
  ^r:
    sea.loop exits [^j] {
    ^ih:
      %f = sea.mem.nondet "f" [3] : !m
      sea.loop.exit 0 (%f : !m)
    }
  ^j(%mj: !m):
    sea.loop.next %mj : !m
  }
^done:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
