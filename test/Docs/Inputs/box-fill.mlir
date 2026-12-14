!m = !sea.mem<!sea.ptr<64>, i8>

// The first n bytes of a are 7 after the memset.
sea.program @fill {
  %n = sea.nondet "n" [0] : i64
  %c64 = sea.const 64 : i64
  %small = sea.icmp ule, %n, %c64 : i64
  sea.assume %small
  %a = sea.alloca %c64 align 1 [1] label "a" : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [2] : !m
  %v = sea.const 7 : i8
  %m1 = sea.memset %m0[%a], %v, %n inplace : !m
  %all = sea.box.all (%i) = (0) to (%n) {
    %p = sea.ptr.add %a, %i : !sea.ptr<64>, i64
    %x = sea.load %m1[%p] : !m -> i8
    %e = sea.icmp eq, %x, %v : i8
    sea.yield %e
  } loc("filled")
  sea.assert %all
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
