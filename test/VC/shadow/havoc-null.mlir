// RUN: sea-vc %s --lower --seam 2>&1 | FileCheck %s
// RUN: sea-opt %s --sea-drop-fresh-memhavoc | FileCheck %s --check-prefix=OPT
// A memhavoc of a shadow memory at null is no no-op and no fresh-object
// havoc (null is a key, the chain starts at a constant): it stays, and the
// value stored at null before it may change.
// CHECK-NOT: drop-fresh-memhavoc
// CHECK: result: sat
// OPT: sea.memhavoc %
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @hvnull {
  %c4 = sea.const 4 : i64
  %z = sea.const 0 : i8
  %one = sea.const 1 : i8
  %n = sea.ptr.null : !sea.ptr<64>
  %S0 = sea.mem.const %z shadow : !m
  %S1 = sea.store %S0[%n], %one inplace : !m, i8
  %S2 = sea.memhavoc %S1[%n], %c4 [1] inplace : !m
  %t = sea.load %S2[%n] : !m -> i8
  %ok = sea.icmp eq, %t, %one : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
