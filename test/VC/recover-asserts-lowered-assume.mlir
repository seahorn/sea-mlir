// RUN: sea-vc %s --lower | FileCheck %s
// RUN: sea-opt %s --sea-recover-asserts -o %t.rec.mlir
// RUN: sea-vc %t.rec.mlir --lower | FileCheck %s

// An allocation of symbolic size on the way to the error: sea-place-static
// assumes it fits its room (assume.symbolic-size-bound), so a path with a
// large n is blocked, not failed. The block is not in F, so recovery keeps
// the verdict of the lowered program (it was sat when F ignored the
// lowering's assumes).
// CHECK: result: unsat
sea.program @main {
  %n = sea.nondet "n" [0] : i64
  %k = sea.const 5000 : i64
  %c = sea.icmp ugt, %n, %k : i64
  sea.cond_br %c, ^f, ^ok
^ok:
  %w = sea.nondet "w" [3] : i1
  sea.assume %w
  sea.unreachable
^f:
  %A = sea.malloc %n align 8 [1] : i64 -> !sea.ptr<64>
  sea.br ^err
^err:
  %f = sea.const 0 : i1
  sea.assert %f
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
