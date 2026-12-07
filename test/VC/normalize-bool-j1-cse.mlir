// RUN: sea-vc %s --lower --vcgen-only --print-lowered=%t.low.mlir \
// RUN:   > /dev/null 2>&1
// RUN: sea-opt %t.low.mlir --canonicalize -mlir-print-debuginfo \
// RUN:   -o %t.can.mlir
// RUN: sea-vc %t.can.mlir | FileCheck %s
// sea-prune-edges negates the merged assert of ^chk (J1: `assume (xor P,
// true)` before the marked br), and cse merges that xor with the branch
// condition's identical one. A later canonicalize keeps the xor (any J1
// use does, docs/design/FactFolds.md K8): the replay still reads P and
// names the assert's condition, not the branch.
// CHECK: replay: assert-at: x.c:2:3
// CHECK: result: sat
sea.program @j1 {
  %f = sea.const 0 : i1
  %t = sea.const 1 : i1
  %c10 = sea.const 10 : i8
  %c3 = sea.const 3 : i8
  %c100 = sea.const 100 : i8
  %x = sea.nondet "x" [0] : i8
  %y = sea.nondet "y" [1] : i8
  %p = sea.icmp ult, %x, %c10 : i8 loc("x.c":2:3)
  %n = sea.xor %p, %t : i1 loc("x.c":2:5)
  sea.cond_br %n, ^b1, ^b2 loc("x.c":2:9)
^b1:
  %u = sea.icmp ult, %y, %c100 : i8
  sea.assume %u
  sea.br ^chk
^b2:
  %v = sea.icmp ugt, %y, %c3 : i8
  sea.assume %v
  sea.br ^chk
^chk:
  sea.assert %p loc("x.c":3:3)
  sea.br ^exit(%f : i1) loc("x.c":4:3)
^exit(%ok : i1):
  sea.assume %ok loc("x.c":5:3)
  %q = sea.icmp ne, %y, %c10 : i8
  sea.assert %q loc("x.c":6:3)
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
