// Premise-false firings of a retried run give no status, and its report and
// its --eq-audit lines are not printed (tools/sea-vc/CheckResults.h). Under
// A-PTRINT the store through the loaded pointer %q is a store at %ai, which
// leaves its object on every execution (no square is 2 mod 2^64): the premise
// of the rules that move past it is false. Its sat asks for a run with the
// exact companion, whose firings are all valid: the counterexample stands,
// with exit status 0.
// RUN: sea-vc %s --lower --seam --ptr-companion=assume --seam-check --eq-audit > %t.out 2> %t.err
// RUN: FileCheck %s --check-prefix=RETRY < %t.err
// RUN: FileCheck %s --implicit-check-not=seam-check-premise-false: --implicit-check-not=check-retried-run: < %t.out
// RUN: grep -c '^seam-check: ' %t.out | FileCheck %s --check-prefix=ONE
// RUN: grep -c '^eq-audit: source=ack' %t.out | FileCheck %s --check-prefix=ONE
// the retried run has such firings (the test's own control)
// RETRY: [seam.check-premise-false]
// RETRY: running again with --ptr-companion=exact
// CHECK: {{^}}result: sat
// CHECK: {{^}}seam-check: {{.*}} premise-false=0{{$}}
// ONE: {{^}}1{{$}}
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @pf {
  %z = sea.const 0 : i8
  %m0 = sea.mem.const %z : !m
  %c16 = sea.const 16 : i64
  %a = sea.malloc %c16 align 16 [1] : i64 -> !sea.ptr<64>
  %d = sea.malloc %c16 align 16 [2] : i64 -> !sea.ptr<64>
  %c = sea.malloc %c16 align 16 [3] : i64 -> !sea.ptr<64>
  %x = sea.nondet "x" [4] : i64
  %xx = sea.mul %x, %x : i64
  %c2 = sea.const 2 : i64
  %ne = sea.icmp ne, %xx, %c2 : i64
  %nz = sea.zext %ne : i1 to i64
  %o = sea.mul %nz, %c16 : i64
  %c8 = sea.const 8 : i64
  %j = sea.nondet "j" [6] : i64
  %jok = sea.icmp ule, %j, %c8 : i64
  sea.assume %jok
  %cj = sea.ptr.add %c, %j : !sea.ptr<64>, i64
  %ai = sea.ptr.add %a, %o : !sea.ptr<64>, i64
  %ma = sea.store %m0[%c], %ai inplace : !m, !sea.ptr<64>
  %m1 = sea.store %ma[%cj], %ai inplace : !m, !sea.ptr<64>
  %q = sea.load %m1[%c] : !m -> !sea.ptr<64>
  %w = sea.nondet "w" [7] : i1
  %v9 = sea.const 9 : i8
  %m2 = sea.store %m1[%q], %v9 inplace : !m, i8
  %y = sea.load %m2[%d] : !m -> i8
  %ok1 = sea.icmp eq, %y, %z : i8
  %ok = sea.and %ok1, %w : i1
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
