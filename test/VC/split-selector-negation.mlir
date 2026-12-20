// RUN: sea-vc %s --program=pruned --lower --split=@x.c:3 | FileCheck %s
// RUN: sea-vc %s --program=exported --lower --split=@x.c:3 | FileCheck %s
// A --split selector @<file>:<line> whose matches are a value m and its
// negation `xor m, true` names m (docs/design/Split.md, "selector"): the
// two splits have the same cases. `pruned`: sea-prune-edges assumes the
// negation of a branch whose true edge is dead, at the branch's position
// (x.c:3:3), on the line of the compare (x.c:3:7), which has another use.
// `exported`: the input has the negation at the position of the check.
// CHECK-NOT: ambiguous
// CHECK: split.check: level=0 target=%{{[0-9]+}} cases=2
// CHECK: split.verdict: unsat parts=2
// CHECK: result: unsat
sea.program @pruned {
  %k = sea.const 100 : i16
  %x = sea.nondet "x" [0] : i16 loc("x.c":2:3)
  %c = sea.icmp slt, %x, %k : i16 loc("x.c":3:7)
  %one = sea.const 1 : i16
  %two = sea.const 2 : i16
  %y = sea.select %c, %one, %two : i16 loc("x.c":4:3)
  sea.cond_br %c, ^dead, ^live loc("x.c":3:3)
^dead:
  sea.unreachable
^live:
  %ok = sea.icmp ne, %y, %k : i16 loc("x.c":5:3)
  sea.assert %ok loc("x.c":5:3)
  sea.halt
}

sea.program @exported {
  %k = sea.const 100 : i16
  %x = sea.nondet "x" [0] : i16 loc("x.c":2:3)
  %c = sea.icmp slt, %x, %k : i16 loc("x.c":3:7)
  %one = sea.const 1 : i16
  %two = sea.const 2 : i16
  %y = sea.select %c, %one, %two : i16 loc("x.c":4:3)
  %t = sea.const true
  %n = sea.xor %c, %t : i1 loc("x.c":3:3)
  sea.assume %n loc("x.c":3:3)
  %ok = sea.icmp ne, %y, %k : i16 loc("x.c":5:3)
  sea.assert %ok loc("x.c":5:3)
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
