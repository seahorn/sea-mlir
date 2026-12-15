// The functions of prog.mlir's lifted loop 1 (docs/guide/loop-rules.md,
// "End-to-end recipe for a CFG program"): the counter `off` is a multiple
// of 32 in [0, lim], lim <= 256; each iteration writes the 32 bytes at off.
sea.func @tiles.loop.1.inv(%off: i32, %lim: i32) -> i1 {
  %c0 = sea.const 0 : i32
  %c32 = sea.const 32 : i32
  %c256 = sea.const 256 : i32
  %a = sea.icmp sle, %c0, %off : i32
  %b = sea.icmp sle, %off, %lim : i32
  %c = sea.icmp sle, %lim, %c256 : i32
  %r = sea.urem %off, %c32 : i32
  %d = sea.icmp eq, %r, %c0 : i32
  %ab = sea.and %a, %b : i1
  %cd = sea.and %c, %d : i1
  %v = sea.and %ab, %cd : i1
  sea.return %v : i1
}
sea.func @tiles.loop.1.fp.lo(%off: i32, %lim: i32) -> i64 {
  %w = sea.sext %off : i32 to i64
  sea.return %w : i64
}
sea.func @tiles.loop.1.fp.len(%off: i32, %lim: i32) -> i64 {
  %c32 = sea.const 32 : i64
  sea.return %c32 : i64
}
sea.func @tiles.loop.1.rank(%off: i32, %lim: i32) -> i64 {
  %w = sea.sext %off : i32 to i64
  sea.return %w : i64
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
