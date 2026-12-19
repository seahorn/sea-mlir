// x mod n, a function the module does not define
sea.func private @uf_mod(i32, i32) -> i32 attributes {sea.uf}

// x mod n: x for x < n, x - n for n <= x < 2n, uf_mod(x, n) otherwise
sea.func @mod_n(%x: i32, %n: i32) -> i32 {
  %d = sea.sub %x, %n : i32
  %lt1 = sea.icmp ult, %x, %n : i32
  %lt2 = sea.icmp ult, %d, %n : i32
  %u = sea.call @uf_mod(%x, %n) : (i32, i32) -> i32
  %s1 = sea.select %lt2, %d, %u : i32
  %s2 = sea.select %lt1, %x, %s1 : i32
  sea.return %s2 : i32
}

// for x < 2n the result is below n: unsat through the wrapper
sea.program @wrapped {
  %x = sea.nondet "x" [0] : i32
  %n = sea.nondet "n" [1] : i32
  %d = sea.sub %x, %n : i32
  %lt1 = sea.icmp ult, %x, %n : i32
  %lt2 = sea.icmp ult, %d, %n : i32
  %in = sea.or %lt1, %lt2 : i1
  sea.assume %in
  %r = sea.call @mod_n(%x, %n) : (i32, i32) -> i32
  %ok = sea.icmp ult, %r, %n : i32
  sea.assert %ok
  sea.halt
}

// the bare function: any value, a counterexample for the model's uf_mod
sea.program @bare {
  %x = sea.nondet "x" [0] : i32
  %n = sea.nondet "n" [1] : i32
  %d = sea.sub %x, %n : i32
  %lt1 = sea.icmp ult, %x, %n : i32
  %lt2 = sea.icmp ult, %d, %n : i32
  %in = sea.or %lt1, %lt2 : i1
  sea.assume %in
  %r = sea.call @uf_mod(%x, %n) : (i32, i32) -> i32
  %ok = sea.icmp ult, %r, %n : i32
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
