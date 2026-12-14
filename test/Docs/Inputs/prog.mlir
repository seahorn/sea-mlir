// A CFG loop whose counter lives in a stack cell (docs/guide/loop-rules.md,
// "Loops of a CFG program"): the counter is the offset of a 32-byte memset tile.
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @tiles {
  %n = sea.nondet "n" [1] : i32
  %c0 = sea.const 0 : i32
  %k = sea.const 8 : i32
  %ge = sea.icmp sge, %n, %c0 : i32
  %le = sea.icmp sle, %n, %k : i32
  %ok = sea.and %ge, %le : i1
  sea.assume %ok
  %c32i = sea.const 32 : i32
  %lim = sea.mul %n, %c32i : i32
  %sz = sea.const 256 : i64
  %c4 = sea.const 4 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %cell = sea.alloca %c4 align 4 [3] label "off" : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [4] : !m
  %z8 = sea.const 0 : i8
  %m1 = sea.memset %m0[%a], %z8, %sz inplace : !m
  %m2 = sea.store %m1[%cell], %c0 inplace align 4 : !m, i32
  sea.br ^head(%m2 : !m)
^head(%m: !m):
  %off = sea.load %m[%cell] align 4 : !m -> i32
  %lt = sea.icmp slt, %off, %lim : i32
  sea.cond_br %lt, ^body, ^done
^body:
  %w = sea.sext %off : i32 to i64
  %p = sea.ptr.add %a, %w : !sea.ptr<64>, i64
  %one = sea.const 1 : i8
  %c32 = sea.const 32 : i64
  %m3 = sea.memset %m[%p], %one, %c32 inplace : !m
  %step = sea.const 32 : i32
  %off1 = sea.add %off, %step : i32
  %m4 = sea.store %m3[%cell], %off1 inplace align 4 : !m, i32
  sea.br ^head(%m4 : !m)
^done:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
