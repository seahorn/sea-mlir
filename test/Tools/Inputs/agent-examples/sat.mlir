// sea-vc --agent examples: x != 3 fails for x = 3 (sat, exit 0).
sea.program @main {
  %x = sea.nondet "nondet_u8" [0] : i8
  %c3 = sea.const 3 : i8
  %ne = sea.icmp ne, %x, %c3 : i8
  sea.assert %ne
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
