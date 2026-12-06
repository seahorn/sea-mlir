// A 258-byte store at (a, 255) of an 8-bit pointer memory: past 2^(w+1) = 512.
!m8 = !sea.mem<!sea.ptr<8>, i8>
sea.program @huge_self {
  %c0 = sea.const 0 : i8
  %c255 = sea.const 255 : i8
  %z = sea.const 0 : i8
  %a = sea.alloca %c0 align 1 [0] : i8 -> !sea.ptr<8>
  %b = sea.alloca %c0 align 1 [1] : i8 -> !sea.ptr<8>
  %v = sea.const -1 : i2064
  %p = sea.ptr.add %a, %c255 : !sea.ptr<8>, i8
  %S0 = sea.mem.const %z shadow : !m8
  %S1 = sea.store %S0[%p], %v inplace : !m8, i2064
  %t = sea.load %S1[%a] : !m8 -> i8
  %ok = sea.icmp eq, %t, %z : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
