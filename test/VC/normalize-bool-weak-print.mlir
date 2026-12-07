// RUN: sea-vc %s --lower | FileCheck %s
// A weak print of a comparison's name after K8 inverted the comparison's
// negation (docs/design/FactFolds.md, K8): the inverse does not carry the
// comparison's name, so the print does not show the negated value. Here
// the comparison is erased, and the print dangles (docs/design/Print.md).
// CHECK-NOT: print: cmp = true
// CHECK: print: cmp = {{<dangling: cmp>|false}}
// CHECK: result: sat
sea.program @w {
  %t = sea.const 1 : i1
  %c10 = sea.const 10 : i8
  %x = sea.nondet "x" [0] : i8
  %cmp = sea.icmp ult, %x, %c10 : i8 loc("cmp"("x.c":2:3))
  %n = sea.xor %cmp, %t : i1 loc("x.c":2:5)
  sea.assume %n
  sea.print "cmp" = "cmp" : i1
  sea.print "x" = "nd.0" : i8
  %f = sea.const 0 : i1
  sea.assert %f loc("x.c":3:3)
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
