// A program with a seaimp variable, which fuzzWith refuses (fuzz-executor.mlir).
sea.program @main {
  %x = sea.nondet "x" [0] : i8
  %r = seaimp.var "r" [1] : !seaimp.var<i8>
  seaimp.set %r, %x : !seaimp.var<i8>
  %v = seaimp.get %r : !seaimp.var<i8>
  %c0 = sea.const 0 : i8
  %ne = sea.icmp ne, %v, %c0 : i8
  sea.assume %ne
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
