// sea-run --agent examples: x + y != 4 fails for x = 5, y = -1
// (assert-failed, exit 0); a print of x.
sea.program @main {
  %x = sea.nondet "nondet_i32" [0] : i32
  %y = sea.nondet "nondet_i32" [1] : i32
  sea.print "x" %x : i32
  %s = sea.add %x, %y : i32
  %c4 = sea.const 4 : i32
  %ne = sea.icmp ne, %s, %c4 : i32
  sea.assert %ne
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
