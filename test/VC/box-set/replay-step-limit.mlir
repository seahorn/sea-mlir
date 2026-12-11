// RUN: not sea-vc %s --lower --mem=lambda 2>&1 | FileCheck %s

// A sat whose replay runs out of interpreter steps inside a box.set (300000
// cells, below the 2^20 limit, three body ops each) is not a tool bug: the
// model is not confirmed, as for a set above the cell limit.

// CHECK: replay: step-limit
// CHECK-NOT: vc.replay-no-failure
// CHECK: [vc.replay-impossible]
// CHECK: result: unknown

!m = !sea.mem<!sea.ptr<64>, i8>

sea.program @steplimit {
  %n = sea.const 300000 : i64
  %m0 = sea.mem.nondet "m" [2] : !m
  %a = sea.alloca %n align 8 [3] : i64 -> !sea.ptr<64>
  %c5 = sea.const 5 : i64
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n {
    %v0 = sea.add %t, %c5 : i64
    %v1 = sea.mul %v0, %v0 : i64
    %v = sea.trunc %v1 : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  %i = sea.nondet "i" [1] : i64
  %c2 = sea.icmp ult, %i, %n : i64
  sea.assume %c2
  %q = sea.ptr.add %a, %i : !sea.ptr<64>, i64
  %x = sea.load %m1[%q] : !m -> i8
  %z = sea.const 0 : i8
  %ok = sea.icmp eq, %x, %z : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
