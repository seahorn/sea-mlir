// sea-vc --agent examples: an abstract object, a store and a load back at
// the same index unless another store hit it (unsat with --lower, exit 0).
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @main {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c16 = sea.const 16 : i64
  %a = sea.malloc %c16 align 8 [1] : i64 -> !sea.ptr<64>
  %i = sea.nondet "i" [2] : i64
  %c15 = sea.const 15 : i64
  %lt = sea.icmp ult, %i, %c15 : i64
  sea.assume %lt
  %p = sea.ptr.add %a, %i : !sea.ptr<64>, i64
  %v = sea.const 7 : i8
  %j = sea.nondet "j" [3] : i64
  %ltj = sea.icmp ult, %j, %c15 : i64
  sea.assume %ltj
  %q = sea.ptr.add %a, %j : !sea.ptr<64>, i64
  %w = sea.const 9 : i8
  %m1 = sea.store %m0[%p], %v inplace : !m, i8
  %m2 = sea.store %m1[%q], %w inplace : !m, i8
  %x = sea.load %m2[%p] : !m -> i8
  %ok = sea.icmp eq, %x, %v : i8
  %same = sea.icmp eq, %i, %j : i64
  %good = sea.or %ok, %same : i1
  sea.assert %good
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
