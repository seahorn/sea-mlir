!m = !sea.mem<!sea.ptr<64>, i8>

// for (i = 0; i < n; ++i) memset(a + 8 * i, 1, 8);   n <= 8, a has 64 bytes
// then: every byte below 8 * n is 1
sea.program @fill {
  %n = sea.nondet "n" [0] : i64
  %c8 = sea.const 8 : i64
  %le = sea.icmp ule, %n, %c8 : i64
  sea.assume %le
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [1] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [2] : !m
  %c0 = sea.const 0 : i64
  sea.loop iter(%c0, %m0 : i64, !m) ins(%n, %a : i64, !sea.ptr<64>) exits [^done] {
  ^head(%i: i64, %m: !m, %n_: i64, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i64
    sea.cond_br %lt, ^body, ^out
  ^body:
    %k8 = sea.const 8 : i64
    %off = sea.mul %i, %k8 : i64
    %p = sea.ptr.add %a_, %off : !sea.ptr<64>, i64
    %one = sea.const 1 : i8
    %m1 = sea.memset %m[%p], %one, %k8 inplace : !m
    %c1 = sea.const 1 : i64
    %i1 = sea.add %i, %c1 : i64
    sea.loop.next %i1, %m1 : i64, !m
  ^out:
    sea.loop.exit 0 (%i, %m : i64, !m)
  }
^done(%if: i64, %mf: !m):
  %j = sea.nondet "j" [3] : i64
  %lim = sea.mul %n, %c8 : i64
  %in = sea.icmp ult, %j, %lim : i64
  sea.assume %in
  %pj = sea.ptr.add %a, %j : !sea.ptr<64>, i64
  %vj = sea.load %mf[%pj] : !m -> i8
  %one = sea.const 1 : i8
  %ok = sea.icmp eq, %vj, %one : i8
  sea.assert %ok loc("claim")
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
