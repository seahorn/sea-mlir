// The vc.solve-timeout warning names --ackermannize=off when the Ackermann
// lowering is on and lowered an array (a read of a memory), and not when it
// is off or lowered nothing.
// RUN: not sea-vc %s --program=reads --lower --ackermannize=on --z3-param=rlimit=100000 2>&1 | FileCheck %s --check-prefix=ON
// RUN: not sea-vc %s --program=reads --lower --ackermannize=off --z3-param=rlimit=100000 2>&1 | FileCheck %s --check-prefix=OFF --implicit-check-not=try:\ --ackermannize=off
// RUN: not sea-vc %s --program=noreads --ackermannize=on --z3-param=rlimit=100000 2>&1 | FileCheck %s --check-prefix=NONE --implicit-check-not=try:\ --ackermannize=off

// ON: try: --ackermannize=off
// ON-SAME: [vc.solve-timeout]
// OFF: [vc.solve-timeout]
// NONE: [vc.solve-timeout]

!m = !sea.mem<!sea.ptr<64>, i8>

// the factor query, with a read of a nondet memory in the product
sea.program @reads {
  %m = sea.mem.nondet "m" [5] : !m
  %c8 = sea.const 8 : i64
  %p = sea.alloca %c8 align 8 [6] : i64 -> !sea.ptr<64>
  %b = sea.load %m[%p] : !m -> i8
  %bx = sea.zext %b : i8 to i128
  %x0 = sea.nondet "nx" [0] : i128
  %x = sea.or %x0, %bx : i128
  %y = sea.nondet "ny" [1] : i128
  %c1 = sea.const 1 : i128
  %lim = sea.const 4611686018427387904 : i128
  %a = sea.icmp ugt, %x, %c1 : i128
  %b2 = sea.icmp ugt, %y, %c1 : i128
  %c = sea.icmp ult, %x, %lim : i128
  %d = sea.icmp ult, %y, %lim : i128
  sea.assume %a
  sea.assume %b2
  sea.assume %c
  sea.assume %d
  %pr = sea.mul %x, %y : i128
  %n = sea.const 5316911983139663422034469018046464031 : i128
  %ok = sea.icmp ne, %pr, %n : i128
  sea.assert %ok
  sea.halt
}

// the same without a memory read: Ackermann is on, nothing is lowered
sea.program @noreads {
  %x = sea.nondet "nx" [0] : i128
  %y = sea.nondet "ny" [1] : i128
  %c1 = sea.const 1 : i128
  %lim = sea.const 4611686018427387904 : i128
  %a = sea.icmp ugt, %x, %c1 : i128
  %b = sea.icmp ugt, %y, %c1 : i128
  %c = sea.icmp ult, %x, %lim : i128
  %d = sea.icmp ult, %y, %lim : i128
  sea.assume %a
  sea.assume %b
  sea.assume %c
  sea.assume %d
  %p = sea.mul %x, %y : i128
  %n = sea.const 5316911983139663422034469018046464031 : i128
  %ok = sea.icmp ne, %p, %n : i128
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
