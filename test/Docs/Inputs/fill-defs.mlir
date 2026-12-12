// i <= n <= 8
sea.func @fill.loop.1.inv(%i: i64, %n: i64) -> i1 {
  %c8 = sea.const 8 : i64
  %a = sea.icmp ule, %i, %n : i64
  %b = sea.icmp ule, %n, %c8 : i64
  %r = sea.and %a, %b : i1
  sea.return %r : i1
}
// iteration i writes [8 * i, 8 * i + 8)
sea.func @fill.loop.1.fp.lo(%i: i64, %n: i64) -> i64 {
  %c8 = sea.const 8 : i64
  %lo = sea.mul %i, %c8 : i64
  sea.return %lo : i64
}
sea.func @fill.loop.1.fp.len(%i: i64, %n: i64) -> i64 {
  %c8 = sea.const 8 : i64
  sea.return %c8 : i64
}
// every written byte is 1
sea.func @fill.loop.1.effect.value(%e: i64, %n: i64) -> i8 {
  %one = sea.const 1 : i8
  sea.return %one : i8
}
// leaving with counter i, the written range ends at 8 * i
sea.func @fill.loop.1.effect.count.0(%n: i64, %i: i64) -> i64 {
  %c8 = sea.const 8 : i64
  %end = sea.mul %i, %c8 : i64
  sea.return %end : i64
}
// the pair rule: the iteration number
sea.func @fill.loop.1.rank(%i: i64, %n: i64) -> i64 {
  sea.return %i : i64
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
