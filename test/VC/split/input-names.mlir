// Selector errors that say what to retry with (docs/design/Split.md,
// "Finding targets").
//
// A name of the input file that the lowered program does not have (the
// parser drops text names such as %v4): the error says what it named in
// the input and lists the lowered values (blocks) at its position.
// RUN: not sea-vc %s --lower --program=p --split=%%v4 2>&1 | FileCheck %s --check-prefix=MOVED
// MOVED: split selector '%v4' finds no i1 value or block in the encoded program (names are those of the lowered program
// MOVED-NEXT: in the input (before lowering), %v4 is sea.and i1 at t.c:5:3
// MOVED-NEXT: the lowered program's i1 values at that position:
// MOVED-NEXT: {{%[0-9]+}} sea.and i1 in=^bb0 users=sea.cond_br [vc.split-target]
// A value the lowering folded away (in ^right, %v4 is false: %v5 is 0).
// RUN: not sea-vc %s --lower --program=p --split=%%v5 2>&1 | FileCheck %s --check-prefix=FOLDED
// FOLDED: in the input (before lowering), %v5 is sea.and i1 at t.c:6:3
// FOLDED-NEXT: no i1 value of the lowered program has that position (the lowering folded it away or replaced it) [vc.split-target]
// A block: by its first op's position.
// RUN: not sea-vc %s --lower --program=p --split=^left 2>&1 | FileCheck %s --check-prefix=BLOCK
// BLOCK: in the input (before lowering), ^left is block at t.c:8:3
// BLOCK-NEXT: the lowered program's blocks with an op at that position:
// BLOCK-NEXT: ^bb1 [vc.split-target]
// A name of neither program.
// RUN: not sea-vc %s --lower --program=p --split=%%nope 2>&1 | FileCheck %s --check-prefix=NONE
// NONE: %nope is not a name of program @p in the input either [vc.split-target]
// A name only of another program: with --program=q, @p's %v4 is not q's.
// RUN: not sea-vc %s --lower --program=q --split=%%v4 2>&1 | FileCheck %s --check-prefix=OTHER
// OTHER: %v4 is not a name of program @q in the input either [vc.split-target]
//
// Several i1 ops for one source line, two at one column (as LLVM emits
// for one C assertion): each match with its block and users; :<col>
// cannot separate the two compares, and the error says so.
// RUN: not sea-vc %s --lower --program=p --split=@t.c:5 2>&1 | FileCheck %s --check-prefix=AMB
// AMB: split selector '@t.c:5' is ambiguous (3 matches; pick one by name; some share a column)
// AMB-NEXT: {{%[0-9]+}} sea.icmp i1 col=10 in=^bb0 users=sea.and{{$}}
// AMB-NEXT: {{%[0-9]+}} sea.icmp i1 col=10 in=^bb0 users=sea.and{{$}}
// AMB-NEXT: {{%[0-9]+}} sea.and i1 col=3 in=^bb0 users=sea.cond_br [vc.split-target]

sea.program @p {
  %v0 = sea.nondet "x" [1] : i8 loc("t.c":4:7)
  %v1 = sea.const 7 : i8
  %v2 = sea.icmp ult, %v0, %v1 : i8 loc("t.c":5:10)
  %v3 = sea.icmp ne, %v0, %v1 : i8 loc("t.c":5:10)
  %v4 = sea.and %v2, %v3 : i1 loc("t.c":5:3)
  %t = sea.const 1 : i1
  %v5 = sea.and %v4, %t : i1 loc("t.c":6:3)
  sea.cond_br %v4, ^left, ^right loc("t.c":7:3)
^left:
  %v6 = sea.icmp eq, %v0, %v1 : i8 loc("t.c":8:3)
  sea.br ^join(%v6 : i1) loc("t.c":8:9)
^right:
  sea.br ^join(%v5 : i1) loc("t.c":9:3)
^join(%v7 : i1):
  sea.assert %v7 loc("t.c":10:3)
  sea.halt
}

sea.program @q {
  %w0 = sea.nondet "y" [1] : i1 loc("u.c":1:1)
  sea.assert %w0 loc("u.c":2:1)
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
