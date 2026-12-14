!m = !sea.mem<!sea.ptr<64>, i8>

// Two claims on one memory: the bytes after each of two marked runs
// are still 0.
sea.program @marks {
  %c64 = sea.const 64 : i64
  %c8 = sea.const 8 : i64
  %c16 = sea.const 16 : i64
  %c24 = sea.const 24 : i64
  %z = sea.const 0 : i8
  %one = sea.const 1 : i8
  %a = sea.alloca %c64 align 1 [0] label "a" : i64 -> !sea.ptr<64>
  %m0 = sea.mem.const %z : !m
  %m1 = sea.memset %m0[%a], %one, %c8 inplace : !m
  %p16 = sea.ptr.add %a, %c16 : !sea.ptr<64>, i64
  %m2 = sea.memset %m1[%p16], %one, %c8 inplace : !m
  %p8 = sea.ptr.add %a, %c8 : !sea.ptr<64>, i64
  %gap0 = sea.box.all (%i) = (0) to (%c8) {
    %p = sea.ptr.add %p8, %i : !sea.ptr<64>, i64
    %x = sea.load %m2[%p] : !m -> i8
    %e = sea.icmp eq, %x, %z : i8
    sea.yield %e
  }
  sea.assert %gap0
  %p24 = sea.ptr.add %a, %c24 : !sea.ptr<64>, i64
  %gap1 = sea.box.all (%i) = (0) to (%c8) {
    %p = sea.ptr.add %p24, %i : !sea.ptr<64>, i64
    %x = sea.load %m2[%p] : !m -> i8
    %e = sea.icmp eq, %x, %z : i8
    sea.yield %e
  }
  sea.assert %gap1
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
