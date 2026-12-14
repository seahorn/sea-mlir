!m = !sea.mem<!sea.ptr<64>, i8>

// marks 16-byte tiles of a shadow memory (claimed, state component 1)
// and keeps a counter in a private data memory (state component 2)
sea.program @marks {
  %n = sea.nondet "n" [1] : i64
  %c4 = sea.const 4 : i64
  %le = sea.icmp ule, %n, %c4 : i64
  sea.assume %le
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %ssz = sea.const 16 : i64
  %sp = sea.alloca %ssz align 8 [3] : i64 -> !sea.ptr<64>
  %z8 = sea.const 0 : i8
  %f0 = sea.mem.const %z8 shadow : !m
  %s0 = sea.mem.nondet "s" [4] : !m
  %c0 = sea.const 0 : i64
  sea.loop iter(%c0, %f0, %s0 : i64, !m, !m) ins(%n, %a, %sp : i64, !sea.ptr<64>, !sea.ptr<64>) exits [^done] {
  ^head(%i: i64, %f: !m, %s: !m, %n_: i64, %a_: !sea.ptr<64>, %sp_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i64
    sea.cond_br %lt, ^body, ^out
  ^body:
    %k16 = sea.const 16 : i64
    %one = sea.const 1 : i8
    %off = sea.mul %i, %k16 : i64
    %p = sea.ptr.add %a_, %off : !sea.ptr<64>, i64
    %flen = sea.const 16 : i64
    %f1 = sea.memset %f[%p], %one, %flen inplace : !m
    %s1 = sea.store %s[%sp_], %i inplace : !m, i64
    %k8 = sea.const 8 : i64
    %sd = sea.const 8 : i64
    %sq = sea.ptr.add %sp_, %sd : !sea.ptr<64>, i64
    %sv = sea.const 0 : i8
    %s2 = sea.memset %s1[%sq], %sv, %k8 inplace : !m
    %c1 = sea.const 1 : i64
    %i1 = sea.add %i, %c1 : i64
    sea.loop.next %i1, %f1, %s2 : i64, !m, !m
  ^out:
    sea.loop.exit 0 (%i, %f, %s : i64, !m, !m)
  }
^done(%if: i64, %ff: !m, %sf: !m):
  %j = sea.nondet "j" [5] : i64
  %c16 = sea.const 16 : i64
  %lim = sea.mul %n, %c16 : i64
  %in = sea.icmp ult, %j, %lim : i64
  sea.assume %in
  %pj = sea.ptr.add %a, %j : !sea.ptr<64>, i64
  %vj = sea.load %ff[%pj] : !m -> i8
  %one = sea.const 1 : i8
  %ok = sea.icmp eq, %vj, %one : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
