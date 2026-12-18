// The program of test/DevPackage: two asserts, the second fails for x = 5.
sea.program @main {
  %x = sea.nondet "nondet_i8" [0] : i8
  %c3 = sea.const 3 : i8
  %c5 = sea.const 5 : i8
  %z = sea.add %x, %x : i8
  %a = sea.icmp ne, %z, %c3 : i8
  sea.assert %a
  %b = sea.icmp ne, %x, %c5 : i8
  sea.assert %b
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
