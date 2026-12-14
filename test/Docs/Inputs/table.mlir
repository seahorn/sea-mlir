!m = !sea.mem<!sea.ptr<64>, i8>

// tiles of 16 bytes at offsets read from a table: tab[i] = 16 * i
sea.program @table {
  %n = sea.nondet "n" [1] : i64
  %c4 = sea.const 4 : i64
  %le = sea.icmp ule, %n, %c4 : i64
  sea.assume %le
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %tsz = sea.const 32 : i64
  %tab = sea.alloca %tsz align 8 [3] : i64 -> !sea.ptr<64>
  %tm = sea.mem.nondet "tm" [4] : !m
  %all = sea.box.all (%t) = (0) to (%c4) {
    %k8 = sea.const 8 : i64
    %o = sea.mul %t, %k8 : i64
    %p = sea.ptr.add %tab, %o : !sea.ptr<64>, i64
    %v = sea.load %tm[%p] : !m -> i64
    %k16t = sea.const 16 : i64
    %w = sea.mul %t, %k16t : i64
    %eq = sea.icmp eq, %v, %w : i64
    sea.yield %eq
  }
  sea.assume %all
  %z8 = sea.const 0 : i8
  %f0 = sea.mem.const %z8 shadow : !m
  %c0 = sea.const 0 : i64
  sea.loop iter(%c0, %f0 : i64, !m) ins(%n, %a, %tm, %tab : i64, !sea.ptr<64>, !m, !sea.ptr<64>) exits [^done] {
  ^head(%i: i64, %f: !m, %n_: i64, %a_: !sea.ptr<64>, %tm_: !m, %tab_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i64
    sea.cond_br %lt, ^body, ^out
  ^body:
    %k8 = sea.const 8 : i64
    %one = sea.const 1 : i8
    %e = sea.mul %i, %k8 : i64
    %tp = sea.ptr.add %tab_, %e : !sea.ptr<64>, i64
    %off = sea.load %tm_[%tp] : !m -> i64
    %p = sea.ptr.add %a_, %off : !sea.ptr<64>, i64
    %f1 = sea.memset %f[%p], %one, %k8 inplace : !m
    %d2 = sea.const 8 : i64
    %off2 = sea.add %off, %d2 : i64
    %q = sea.ptr.add %a_, %off2 : !sea.ptr<64>, i64
    %f2 = sea.memset %f1[%q], %one, %k8 inplace : !m
    %c1 = sea.const 1 : i64
    %i1 = sea.add %i, %c1 : i64
    sea.loop.next %i1, %f2 : i64, !m
  ^out:
    sea.loop.exit 0 (%i, %f : i64, !m)
  }
^done(%if: i64, %ff: !m):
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
