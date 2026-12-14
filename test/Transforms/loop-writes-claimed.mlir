// sea::loopWrites with a claimed memory (docs/design/LoopWriteRules.md,
// section 3, "The claimed memory"; the test pass's memory=<k>): the
// claimed component's chain is the written chain, every other memory
// component is loop state, written or not; only the claimed chain's
// updates are listed. Without a claim two written components are refused.
// RUN: rm -rf %t && split-file --leading-lines %s %t
// RUN: not sea-opt --sea-test-loop-writes %t/two.mlir -o /dev/null 2>&1 | FileCheck %s --check-prefix=NONE
// RUN: sea-opt --sea-test-loop-writes=memory=0 %t/two.mlir -o /dev/null 2>&1 | FileCheck %s --check-prefix=C0
// RUN: sea-opt --sea-test-loop-writes=memory=1 %t/two.mlir -o /dev/null 2>&1 | FileCheck %s --check-prefix=C1
// RUN: sea-opt --sea-test-loop-writes=memory=2 %t/two.mlir -o /dev/null 2>&1 | FileCheck %s --check-prefix=C2
// RUN: not sea-opt --sea-test-loop-writes=memory=3 %t/two.mlir -o /dev/null 2>&1 | FileCheck %s --check-prefix=RANGE
// RUN: not sea-opt --sea-test-loop-writes=memory=-2 %t/two.mlir -o /dev/null 2>&1 | FileCheck %s --check-prefix=NEG
// RUN: not sea-opt --sea-test-loop-writes=memory=0 %t/int.mlir -o /dev/null 2>&1 | FileCheck %s --check-prefix=INT
// RUN: not sea-opt --sea-test-loop-writes=memory=0 %t/inner.mlir -o /dev/null 2>&1 | FileCheck %s --check-prefix=INNER

// NONE: loop-writes.refused: summarize.write-memories
// NONE: memory state components 0 and 1 are both written: name the one the rules are about, <rule>=<head>@<index>{{.*}}[summarize.write-memories]

// C0: loop-writes.memory: s0
// C0-NEXT: loop-writes.other-written: s1
// C0-NEXT: loop-writes.base: x0
// C0-NEXT: loop-writes.update: memset offset=0 length=4
// C0-NEXT: loop-writes.updates: 1
// C0-NEXT: loop-writes.exits: 0

// C1: loop-writes.memory: s1
// C1-NEXT: loop-writes.other-written: s0
// C1-NEXT: loop-writes.base: x1
// C1-NEXT: loop-writes.update: store offset=0 length=1
// C1-NEXT: loop-writes.update: store offset=0+1 length=1
// C1-NEXT: loop-writes.updates: 2
// C1-NEXT: loop-writes.exits: 1

// A claimed memory the loop does not write: no update; both written
// components are loop state.
// C2: loop-writes.memory: s2
// C2-NEXT: loop-writes.other-written: s0,s1
// C2-NEXT: loop-writes.updates: 0
// C2-NEXT: loop-writes.exits: 2

// NEG: memory must be >= 0, or -1 for none

// RANGE: loop-writes.refused: summarize.rule-memory
// RANGE: the claimed memory @3 is not a memory state component (the loop has 3 state components){{.*}}[summarize.rule-memory]
// INT: loop-writes.refused: summarize.rule-memory
// INT: the claimed memory @0 is not a memory state component (the loop has 2 state components, and this one is not a memory){{.*}}[summarize.rule-memory]

// A nested sea.loop carries the other memory: refused (the analysis does
// not follow a nested loop's state).
// INNER: loop-writes.refused: summarize.write-op
// INNER: a nested sea.loop carries memory state component 1{{.*}}[summarize.write-op]

//--- two.mlir
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @two {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %b = sea.ptr.nondet "b" [2] : !sea.ptr<64>
  %c = sea.nondet "c" [3] : i1
  %m0 = sea.mem.nondet "m" [4] : !m
  %g0 = sea.mem.nondet "g" [5] : !m
  %h0 = sea.mem.nondet "h" [6] : !m
  sea.loop iter(%m0, %g0, %h0 : !m, !m, !m) ins(%a, %b, %c : !sea.ptr<64>, !sea.ptr<64>, i1) exits [^done] {
  ^head(%m: !m, %g: !m, %h: !m, %a_: !sea.ptr<64>, %b_: !sea.ptr<64>, %c_: i1):
    sea.cond_br %c_, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %l = sea.const 4 : i64
    %m1 = sea.memset %m[%a_], %v, %l inplace : !m
    %g1 = sea.store %g[%b_], %v inplace : !m, i8
    %k1 = sea.const 1 : i64
    %b1 = sea.ptr.add %b_, %k1 : !sea.ptr<64>, i64
    %g2 = sea.store %g1[%b1], %v inplace : !m, i8
    sea.loop.next %m1, %g2, %h : !m, !m, !m
  ^out:
    sea.loop.exit 0 (%m, %g, %h : !m, !m, !m)
  }
^done(%mf: !m, %gf: !m, %hf: !m):
  sea.halt
}

//--- int.mlir
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @int {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %i0 = sea.nondet "i" [2] : i64
  %m0 = sea.mem.nondet "m" [3] : !m
  sea.loop iter(%i0, %m0 : i64, !m) ins(%a : !sea.ptr<64>) exits [^done] {
  ^head(%i: i64, %m: !m, %a_: !sea.ptr<64>):
    %v = sea.const 1 : i8
    %m1 = sea.store %m[%a_], %v inplace : !m, i8
    sea.loop.next %i, %m1 : i64, !m
  }
^done:
  sea.halt
}

//--- inner.mlir
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @inner {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [2] : !m
  %g0 = sea.mem.nondet "g" [3] : !m
  sea.loop iter(%m0, %g0 : !m, !m) ins(%a : !sea.ptr<64>) exits [^done] {
  ^head(%m: !m, %g: !m, %a_: !sea.ptr<64>):
    %v = sea.const 1 : i8
    %m1 = sea.store %m[%a_], %v inplace : !m, i8
    sea.loop iter(%g : !m) ins(%a_ : !sea.ptr<64>) exits [^back] {
    ^ihead(%ig: !m, %ia: !sea.ptr<64>):
      %w = sea.const 2 : i8
      %ig1 = sea.store %ig[%ia], %w inplace : !m, i8
      sea.loop.exit 0 (%ig1 : !m)
    }
  ^back(%g1: !m):
    sea.loop.next %m1, %g1 : !m, !m
  }
^done:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
