// The retries of one run follow each other (tools/sea-vc/RunMode.h): after
// --seam-out-of-object=fallback dropped the premises, a sat under A-PTRINT
// still runs again with the exact companion, and a --reach model that breaks
// a GEP promise still runs again without the stride rule. The exit status is
// the last run's.

// the access leaves its object, then sat under A-PTRINT: the counterexample
// is confirmed under the exact companion, as with --ptr-companion=exact
// RUN: sea-vc %S/inb-ptrmem-static.mlir --lower --seam --seam-out-of-object=fallback --ptr-companion=assume 2>&1 | FileCheck %s --check-prefix=PTRINT
// RUN: sea-vc %S/inb-ptrmem-static.mlir --lower --seam --seam-out-of-object=fallback --ptr-companion=assume --split-auto 2>&1 | FileCheck %s --check-prefix=PTRINT
// RUN: sea-vc %S/inb-ptrmem-static.mlir --lower --seam --seam-out-of-object=fallback --ptr-companion=exact 2>&1 | FileCheck %s --check-prefix=EXACT
// PTRINT: [vc.seam-out-of-object]
// PTRINT: seam.ptrint: assumed
// PTRINT: seam.premises: off (fallback: an access leaves its object){{$}}
// PTRINT: [vc.ptrint-sat]
// PTRINT-NOT: seam.ptrint: assumed
// PTRINT: seam.premises: off (fallback: an access leaves its object; sat under A-PTRINT)
// PTRINT: replay: assert-failed
// PTRINT: result: sat
// EXACT: replay: assert-failed
// EXACT: result: sat

// a retry of one split part does not carry over: each part starts with the
// premises and A-PTRINT and makes its own retries
// RUN: sea-vc %s --program=parts --lower --seam --seam-out-of-object=fallback --ptr-companion=assume --split=nd.7 --split-stop-on-sat=0 2>&1 | FileCheck %s --check-prefix=PARTS
// PARTS: split.part-start: 0
// PARTS: seam.out-of-object-at:
// PARTS: seam.ptrint: assumed
// PARTS: seam.premises: off (fallback: an access leaves its object){{$}}
// PARTS: seam.premises: off (fallback: an access leaves its object; sat under A-PTRINT)
// PARTS: split.part: 0 {{.*}}result=sat
// PARTS: split.part-start: 1
// PARTS: seam.out-of-object-at:
// PARTS: seam.ptrint: assumed
// PARTS: seam.premises: off (fallback: an access leaves its object){{$}}
// PARTS: seam.premises: off (fallback: an access leaves its object; sat under A-PTRINT)
// PARTS: split.part: 1 {{.*}}result=sat
// PARTS: result: sat

// ^t needs two reads at one address to differ, which only a model that
// breaks the GEP promise gives, and holds the access that leaves its object:
// the run without the premises, then without the stride rule
// RUN: sea-vc %s --program=stride --lower --seam --reach --seam-out-of-object=fallback 2>&1 | FileCheck %s --check-prefix=STRIDE
// STRIDE: [vc.seam-out-of-object]
// STRIDE: seam.premises: off (fallback: an access leaves its object){{$}}
// STRIDE: [vc.ack-stride-reach-retry]
// STRIDE: vc.ackermann-stride: fallback
// STRIDE: seam.premises: off (fallback: an access leaves its object; the model breaks a GEP promise)
// STRIDE: reach.summary: targets=3 reachable=2 unreachable=1 unknown=0
!m = !sea.mem<!sea.ptr<64>, i8>
// inb-ptrmem-static.mlir's program with a second value to store, by %w
sea.program @parts {
  %z = sea.const 0 : i8
  %m0 = sea.mem.const %z : !m
  %c16 = sea.const 16 : i64
  %a = sea.malloc %c16 align 16 [1] : i64 -> !sea.ptr<64>
  %b = sea.malloc %c16 align 16 [2] : i64 -> !sea.ptr<64>
  %c = sea.malloc %c16 align 16 [3] : i64 -> !sea.ptr<64>
  %d = sea.malloc %c16 align 16 [4] : i64 -> !sea.ptr<64>
  %n = sea.const 96 : i64
  %k = sea.nondet "k" [6] : i64
  %kok = sea.icmp ult, %k, %c16 : i64
  sea.assume %kok
  %p = sea.ptr.add %a, %n : !sea.ptr<64>, i64
  %m1 = sea.store %m0[%c], %p inplace : !m, !sea.ptr<64>
  %bk = sea.ptr.add %b, %k : !sea.ptr<64>, i64
  %v5 = sea.const 5 : i8
  %m2 = sea.store %m1[%bk], %v5 inplace : !m, i8
  %q = sea.load %m2[%c] : !m -> !sea.ptr<64>
  %w = sea.nondet "w" [7] : i1
  %v7 = sea.const 7 : i8
  %v9 = sea.const 9 : i8
  %v = sea.select %w, %v7, %v9 : i8
  %m3 = sea.store %m2[%q], %v inplace : !m, i8
  %x = sea.load %m3[%d] : !m -> i8
  %ok = sea.icmp eq, %x, %z : i8
  sea.assert %ok
  sea.halt
}
sea.program @stride {
  %m0 = sea.mem.nondet "m" [0] : !m
  %n = sea.const 96 : i64
  %p = sea.malloc %n align 8 [1] : i64 -> !sea.ptr<64>
  %i = sea.nondet "i" [2] : i64
  %j = sea.nondet "j" [3] : i64
  %a = sea.ptr.index %p [%i] strides [24] offset 8 inbounds : !sea.ptr<64>, i64
  %b = sea.ptr.index %p [%j] strides [24] offset 16 inbounds : !sea.ptr<64>, i64
  %ai = sea.ptr.to_int %a : !sea.ptr<64> to i64
  %bi = sea.ptr.to_int %b : !sea.ptr<64> to i64
  %same = sea.icmp eq, %ai, %bi : i64
  sea.assume %same
  %x = sea.load %m0[%a] : !m -> i8
  %y = sea.load %m0[%b] : !m -> i8
  %ne = sea.icmp ne, %x, %y : i8
  sea.cond_br %ne, ^t, ^e
^t:
  %c200 = sea.const 200 : i64
  %q = sea.ptr.add %p, %c200 : !sea.ptr<64>, i64
  %o = sea.load %m0[%q] : !m -> i8
  %z = sea.const 0 : i8
  %k = sea.icmp eq, %o, %z : i8
  sea.assume %k
  sea.br ^j
^e:
  sea.br ^j
^j:
  %f = sea.const 0 : i1
  sea.assert %f
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
