!k = !sea.mem<!sea.addr<64>, i32, keyed>

// A precondition on an input table: every entry below N is below 64.
sea.program @table {
  %T = sea.mem.nondet "T" [0] : !k
  %N = sea.nondet "N" [1] : i64
  %c64 = sea.const 64 : i32
  %all = sea.box.all (%t) = (0) to (%N) {
    %at = sea.addr.from_int %t : i64 to !sea.addr<64>
    %v = sea.load %T[%at] : !k -> i32
    %lt = sea.icmp ult, %v, %c64 : i32
    sea.yield %lt
  } loc("small")
  sea.assume %all
  %j = sea.nondet "j" [2] : i64
  %in = sea.icmp ult, %j, %N : i64
  sea.assume %in
  %aj = sea.addr.from_int %j : i64 to !sea.addr<64>
  %x = sea.load %T[%aj] : !k -> i32
  %c100 = sea.const 100 : i32
  %ok = sea.icmp ult, %x, %c100 : i32
  sea.assert %ok
  sea.halt
}

// The witness of the precondition: an entry that satisfies it.
sea.func @table.pre.small.witness(%t: i64) -> i32 {
  %z = sea.const 0 : i32
  sea.return %z : i32
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
