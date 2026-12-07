// sea-run --agent examples: an abstract object of 4 bytes, a store at a
// nondet index i < 16: out of bounds for i >= 4 (status error, exit 1;
// with --defer-memory-errors memory-error, exit 4).
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @main {
  %m0 = sea.mem.nondet "m" [1] : !m
  %c4 = sea.const 4 : i64
  %a = sea.malloc %c4 align 8 [2] : i64 -> !sea.ptr<64>
  %i = sea.nondet "i" [0] : i64
  %c16 = sea.const 16 : i64
  %lt = sea.icmp ult, %i, %c16 : i64
  sea.assume %lt
  %p = sea.ptr.add %a, %i : !sea.ptr<64>, i64
  %v = sea.const 7 : i8
  %m2 = sea.store %m0[%p], %v inplace : !m, i8
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
