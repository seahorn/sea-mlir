// RUN: sea-vc %s --program=split --lower --recover-asserts | FileCheck %s
// RUN: sea-vc %s --program=whole --lower --recover-asserts | FileCheck %s
// A weak print of a comparison's name after sea-recover-asserts negated
// it (docs/design/RecoverAsserts.md, "Locations"): the negation takes the
// location without the comparison's name, so the print does not show the
// negated value (after K8 inverts the negation the comparison is erased
// and the print dangles; docs/design/Print.md). `split`: a conjunct of a
// split or.cond, at its compare's location; `whole`: a branch with no
// position, at its condition's location.
// CHECK-NOT: print: p = true
// CHECK: print: p = {{<dangling: _5>|false}}
// CHECK: result: sat
sea.program @split {
  %x = sea.nondet "x" [0] : i32 loc("_1"("r.c":30:3))
  %y = sea.nondet "y" [1] : i32 loc("_2"("r.c":31:3))
  %n = sea.nondet "n" [2] : i1
  %z = sea.const 0 : i32 loc("_4")
  %p = sea.icmp eq, %x, %z : i32 loc("_5"("r.c":33:5))
  %q = sea.icmp eq, %y, %z : i32 loc("_6"("r.c":34:5))
  %t = sea.const 1 : i1 loc("or.cond"("r.c":33:5))
  %s = sea.select %p, %t, %q : i1 loc("or.cond"("r.c":33:5))
  sea.cond_br %s, ^err, ^ok loc("r.c":33:5)
^ok:
  sea.print "p" = "_5" : i1
  sea.print "x" = "nd.0" : i32
  sea.cond_br %n, ^err, ^done loc("r.c":40:5)
^done:
  sea.unreachable
^err:
  %f = sea.const 0 : i1
  sea.assert %f
  sea.halt
}

sea.program @whole {
  %x = sea.nondet "x" [0] : i32 loc("_1"("r.c":30:3))
  %n = sea.nondet "n" [2] : i1
  %z = sea.const 0 : i32 loc("_4")
  %p = sea.icmp eq, %x, %z : i32 loc("_5"("r.c":33:5))
  sea.cond_br %p, ^err, ^ok
^ok:
  sea.print "p" = "_5" : i1
  sea.print "x" = "nd.0" : i32
  sea.cond_br %n, ^err, ^done loc("r.c":40:5)
^done:
  sea.unreachable
^err:
  %f = sea.const 0 : i1
  sea.assert %f
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
