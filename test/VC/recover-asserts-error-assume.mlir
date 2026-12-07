// RUN: sea-vc %s --lower | FileCheck %s
// RUN: sea-opt %s --sea-recover-asserts -o %t.rec.mlir
// RUN: sea-vc %t.rec.mlir --lower | FileCheck %s

// The error block holds an assume (sea-sink-assumes' output; SeaHorn's
// unified assumes alike): entering it fails only if the assume holds. Here
// the paths into it have x > 10 and the assume says x < 5, so no execution
// fails, before and after the recovery.
// CHECK: result: unsat
sea.program @main {
  %x = sea.nondet "x" [0] : i8
  %k = sea.const 10 : i8
  %five = sea.const 5 : i8
  %big = sea.icmp ugt, %x, %k : i8
  %small = sea.icmp ult, %x, %five : i8
  %c = sea.nondet "c" [1] : i1
  sea.cond_br %big, ^l, ^ok
^ok:
  sea.unreachable
^l:
  sea.cond_br %c, ^err, ^m
^m:
  sea.br ^err
^err:
  sea.assume %small
  %f = sea.const 0 : i1
  sea.assert %f
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
