// --reach --unroll-check-cuts when a model breaks a GEP promise the stride
// rule relied on: the run is abandoned and made again without the rule. The
// cuts are targets of the reach run, so only the last run answers them: one
// `unroll-bound-reached:` per cut and one `unroll-cuts:`, not also an
// `unroll-cuts: error` of the abandoned run.
// RUN: bash -c 'sea-vc %s --lower --seam --reach --unroll=2 --unroll-check-cuts --unroll-loops-out=%t.loops > %t.out 2>&1; test $? -eq 9'
// RUN: FileCheck %s --implicit-check-not=unroll-cuts: --implicit-check-not=unroll-bound-reached: < %t.out
// RUN: FileCheck %s --check-prefix=LOOPS < %t.loops
// CHECK: [vc.ack-stride-reach-retry]
// CHECK: vc.ackermann-stride: fallback
// CHECK: reach.summary: {{.*}} unknown=0
// CHECK: unroll-bound-reached: head=1 ctx=[2]
// CHECK: unroll-cuts: reached cuts=1 reached=1{{$}}
// LOOPS: "cut_check": {
// LOOPS-NEXT: "complete": true,
// LOOPS-NEXT: "status": "reached"
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @main {
  %m0 = sea.mem.nondet "m" [0] : !m
  %n = sea.const 96 : i64
  %p = sea.malloc %n align 8 [1] : i64 -> !sea.ptr<64>
  %i = sea.nondet "i" [2] : i64
  %j = sea.nondet "j" [3] : i64
  %lim = sea.nondet "lim" [4] : i64
  %a = sea.ptr.index %p [%i] strides [24] offset 8 inbounds : !sea.ptr<64>, i64
  %b = sea.ptr.index %p [%j] strides [24] offset 16 inbounds : !sea.ptr<64>, i64
  %ai = sea.ptr.to_int %a : !sea.ptr<64> to i64
  %bi = sea.ptr.to_int %b : !sea.ptr<64> to i64
  %same = sea.icmp eq, %ai, %bi : i64
  sea.assume %same
  %x = sea.load %m0[%a] : !m -> i8
  %y = sea.load %m0[%b] : !m -> i8
  %ne = sea.icmp ne, %x, %y : i8
  %z = sea.const 0 : i64
  %one = sea.const 1 : i64
  sea.br ^h(%z : i64)
^h(%k: i64):
  %c = sea.icmp ult, %k, %lim : i64
  sea.cond_br %c, ^body, ^x
^body:
  %k1 = sea.add %k, %one : i64
  sea.br ^h(%k1 : i64)
^x:
  // the two reads are at one address: they differ only in a model that
  // breaks the GEP promise
  sea.assume %ne
  %f = sea.const 0 : i1
  sea.assert %f
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
