// RUN: sea-opt %s --sea-normalize-bool | FileCheck %s
// A negation enabled in a later round: the first round folds `u` to 1,
// which leaves `xor %p, true` the only user of `%p`. The negated
// comparison is not left behind dead.

// CHECK-LABEL: sea.program @negated_compare_erased
// CHECK-NOT: sea.icmp eq
// CHECK: sea.icmp ne
sea.program @negated_compare_erased {
  %x = sea.nondet "x" [0] : i32
  %z = sea.const 0 : i32
  %p = sea.icmp eq, %x, %z : i32
  %t = sea.const 1 : i1
  %u = sea.icmp ule, %p, %t : i1
  %n = sea.xor %p, %t : i1
  sea.assert %u
  sea.assert %n
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
