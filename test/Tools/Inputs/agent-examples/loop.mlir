// sea-vc --agent examples: a loop that runs n <= 3 times; the assert
// fails at n = 3 (needs --lower --unroll=4 to see it).
sea.program @main {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %n = sea.nondet "n" [0] : i32
  %max = sea.const 3 : i32
  %le = sea.icmp ule, %n, %max : i32
  sea.assume %le
  sea.br ^h(%z : i32)
^h(%i: i32):
  %c = sea.icmp ult, %i, %n : i32
  sea.cond_br %c, ^body, ^exit
^body:
  %j = sea.add %i, %one : i32
  sea.br ^h(%j : i32)
^exit:
  %ne = sea.icmp ne, %i, %max : i32
  sea.assert %ne
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
