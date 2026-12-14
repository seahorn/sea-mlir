!m = !sea.mem<!sea.ptr<64>, i8>

// Byte t of a is t + 1 for t < n; read back at one index below n.
sea.program @ramp {
  %n = sea.nondet "n" [0] : i64
  %j = sea.nondet "j" [1] : i64
  %c64 = sea.const 64 : i64
  %small = sea.icmp ule, %n, %c64 : i64
  %in = sea.icmp ult, %j, %n : i64
  %both = sea.and %small, %in : i1
  sea.assume %both
  %a = sea.alloca %c64 align 1 [2] label "a" : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n {
    %t8 = sea.trunc %t : i64 to i8
    %c1 = sea.const 1 : i8
    %v = sea.add %t8, %c1 : i8
    sea.yield %v : i8
  } inplace : !m
  %p = sea.ptr.add %a, %j : !sea.ptr<64>, i64
  %x = sea.load %m1[%p] : !m -> i8
  %j8 = sea.trunc %j : i64 to i8
  %c1 = sea.const 1 : i8
  %want = sea.add %j8, %c1 : i8
  %ok = sea.icmp eq, %x, %want : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
