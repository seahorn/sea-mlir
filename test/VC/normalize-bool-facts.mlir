// RUN: sea-vc %s --lower --vcgen-only --print-lowered=%t.on > /dev/null 2>&1
// RUN: FileCheck %s --check-prefix=ON < %t.on
// RUN: sea-vc %s --lower --lower-disable=normalize-bool --vcgen-only \
// RUN:   --print-lowered=%t.off > /dev/null 2>&1
// RUN: FileCheck %s --check-prefix=OFF < %t.off
// sea-normalize-bool before the fact folds (docs/design/FactFolds.md, K8):
// ^bb1 branches on the negation of `a == b`, a single-use icmp eq; ^bb2,
// which only its true edge enters, branches on `a != b`, defined earlier.
// The negation becomes `icmp ne a, b`, cse merges it with %ne, and the
// edge fact settles the branch of ^bb2: its false edge, to a failing
// assert no run reaches, is gone. Without the early pass, canonicalize
// still makes the same icmp later, but after sea-assume-fold: the branch
// stays.
// ON-LABEL: sea.program @twin
// ON: %[[NE:.*]] = sea.icmp ne
// ON-NOT: sea.icmp eq
// ON-NOT: sea.xor
// ON: sea.cond_br %[[NE]]
// ON-NOT: sea.cond_br %[[NE]]
// OFF-LABEL: sea.program @twin
// OFF: %[[NE:.*]] = sea.icmp ne
// OFF: sea.cond_br %[[NE]]
// OFF: sea.cond_br %[[NE]]
sea.program @twin {
^bb0:
  %t = sea.const true
  %a = sea.nondet "a" [0] : i64
  %b = sea.nondet "b" [1] : i64
  %c = sea.nondet "c" [2] : i1
  %ne = sea.icmp ne, %a, %b : i64
  sea.cond_br %c, ^bb1, ^bb4
^bb1:
  %eq = sea.icmp eq, %a, %b : i64
  %n = sea.xor %eq, %t : i1
  sea.cond_br %n, ^bb2, ^bb4
^bb2:
  sea.cond_br %ne, ^bb3, ^bb5
^bb3:
  %d = sea.nondet "d" [3] : i1
  sea.assert %d
  sea.halt
^bb4:
  sea.halt
^bb5:
  %f = sea.const false
  sea.assert %f
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
