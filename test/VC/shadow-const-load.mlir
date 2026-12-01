// RUN: sea-vc %s --lower --vcgen-only --print-lowered=%t.low.mlir
// RUN: FileCheck %s --check-prefix=LOW < %t.low.mlir
// RUN: sea-vc %s --lower 2>&1 | FileCheck %s
// A read of a shadow memory that nothing wrote (sea.mem.const 0 shadow,
// SeaHorn's shadow roots) is 0 at any address: the load folds, the branch
// on `l != 0` folds, and its arm, with its nondet, is pruned from the
// program the VC encodes. The answer is the same (the arm cannot run).
// LOW-NOT: sea.load
// LOW-NOT: "dead"
// LOW: sea.assert
// CHECK: result: unsat
sea.program @main {
^bb0:
  %a = sea.nondet "a" [0] : i64
  %p = sea.addr.from_int %a : i64 to !sea.addr<64>
  %zero = sea.const 0 : i8
  %s = sea.mem.const %zero shadow : !sea.mem<!sea.addr<64>, i8>
  %l = sea.load %s[%p] : !sea.mem<!sea.addr<64>, i8> -> i8
  %c = sea.icmp ne, %l, %zero : i8
  sea.cond_br %c, ^bb1, ^bb2
^bb1:
  %d = sea.nondet "dead" [1] : i8
  sea.br ^bb3(%d : i8)
^bb2:
  sea.br ^bb3(%zero : i8)
^bb3(%y: i8):
  %ok = sea.icmp eq, %y, %zero : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
