// RUN: sea-vc %s --lower --program=alias --replay-original 2>&1 | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --seam --program=alias --replay-original 2>&1 | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --seam --place-slots=none --program=alias --replay-original 2>&1 | FileCheck %s --check-prefix=SAT
// RUN: sea-run %s --program=alias | FileCheck %s --check-prefix=RUN-FAIL
// RUN: sea-vc %s --lower --seam --widen-memory=4 --program=alias --replay-original 2>&1 | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --widen-memory=8 --program=alias --replay-original 2>&1 | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --seam --program=havoc --replay-original 2>&1 | FileCheck %s --check-prefix=HAVOC
// RUN: sea-vc %s --lower --seam --program=alias | FileCheck %s --check-prefix=OPAQUE
// RUN: sea-vc %s --lower --program=carry --replay-original 2>&1 | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --place-slots=none --program=carry --replay-original 2>&1 | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --seam --place-slots=none --program=carry --replay-original 2>&1 | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --place-slots=none --program=carrynull --replay-original 2>&1 | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --seam --place-slots=none --program=carrynull --replay-original 2>&1 | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --seam --program=apart 2>&1 | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --seam --place-slots=none --program=apart 2>&1 | FileCheck %s --check-prefix=UNSAT
// RUN: sea-opt %s --sea-lower-shadow | FileCheck %s --check-prefix=LOWER
// RUN: sea-vc %s --lower --seam --seam-stats --seam-check --program=apart 2>&1 | FileCheck %s --check-prefix=RULE
// Pair keys (docs/design/ShadowMemories.md): a pointer-indexed shadow memory
// not of the per-object form is keyed by (object base, offset) in the VC,
// as by (object, offset) in sea-run, in every layout and with no premise:
// no assume.a-* line rests on it, and every sat replays on the input
// program (--replay-original match=yes).
!m = !sea.mem<!sea.ptr<64>, i8>
!m8 = !sea.mem<!sea.ptr<8>, i8>

// SAT-NOT: seam.premises: assumed accesses={{[1-9]}}
// SAT: replay.original: status=assert-failed {{.*}}match=yes
// SAT: result: sat
// UNSAT-NOT: seam.premises: assumed accesses={{[1-9]}}
// UNSAT: result: unsat
// RUN-FAIL: status: assert-failed
// The key is no address made from an integer: the default pointer mode
// stays opaque.
// OPAQUE: vc.ptr-mode: opaque
// OPAQUE: vc.int-to-ptr: 0

// b + 8 is outside b; placement puts b 8 below a, so an address key of
// (b, 8) would meet (a, 0). The pair keys keep them apart: (a, 0) holds 1.
sea.program @alias {
  %c4 = sea.const 4 : i64
  %c8 = sea.const 8 : i64
  %z = sea.const 0 : i8
  %one = sea.const 1 : i8
  %two = sea.const 2 : i8
  %a = sea.alloca %c4 align 1 [0] : i64 -> !sea.ptr<64>
  %b = sea.alloca %c4 align 1 [1] : i64 -> !sea.ptr<64>
  %b8 = sea.ptr.add %b, %c8 : !sea.ptr<64>, i64
  %S0 = sea.mem.const %z shadow : !m
  %S1 = sea.store %S0[%a], %one inplace : !m, i8
  %S2 = sea.store %S1[%b8], %two inplace : !m, i8
  %t = sea.load %S2[%a] : !m -> i8
  %ok = sea.icmp eq, %t, %two : i8
  sea.assert %ok
  sea.halt
}

// Two objects of size 0, one unit apart with --place-slots=none: a range of
// two cells from offset 255 of a carries past 2^8 - 1 into the spare bit,
// not into b's key. (b, 0) stays 0, the assert fails.
sea.program @carry {
  %c0 = sea.const 0 : i8
  %cm1 = sea.const 255 : i8
  %two = sea.const 2 : i8
  %z = sea.const 0 : i8
  %seven = sea.const 7 : i8
  %a = sea.alloca %c0 align 1 [0] : i8 -> !sea.ptr<8>
  %b = sea.alloca %c0 align 1 [1] : i8 -> !sea.ptr<8>
  %S0 = sea.mem.const %z shadow : !m8
  %p = sea.ptr.add %a, %cm1 : !sea.ptr<8>, i8
  %S1 = sea.memset %S0[%p], %seven, %two inplace : !m8
  %t = sea.load %S1[%b] : !m8 -> i8
  %ok = sea.icmp eq, %t, %seven : i8
  sea.assert %ok
  sea.halt
}

// The same from null (base 0) to an object placed at 1.
sea.program @carrynull {
  %c8 = sea.const 8 : i8
  %cm1 = sea.const 255 : i8
  %two = sea.const 2 : i8
  %z = sea.const 0 : i8
  %seven = sea.const 7 : i8
  %a = sea.ptr.null : !sea.ptr<8>
  %b = sea.alloca %c8 align 1 [1] : i8 -> !sea.ptr<8>
  %S0 = sea.mem.const %z shadow : !m8
  %p = sea.ptr.add %a, %cm1 : !sea.ptr<8>, i8
  %S1 = sea.memset %S0[%p], %seven, %two inplace : !m8
  %t = sea.load %S1[%b] : !m8 -> i8
  %ok = sea.icmp eq, %t, %seven : i8
  sea.assert %ok
  sea.halt
}

// Per-byte tags of two objects in one memory, a symbolic offset in each:
// distinct objects never meet (shadow.key-apart), whatever the offsets.
// RULE: seam.rule.shadow.key-apart: {{[1-9]}}
// RULE: seam-check: {{.*}} invalid=0
// LOWER-LABEL: sea.program @apart
// LOWER: sea.mem.const %{{.*}} shadow : !sea.mem<!sea.key<64>, i8>
// LOWER: sea.shadow.key
sea.program @apart {
  %c8 = sea.const 8 : i64
  %c4 = sea.const 4 : i64
  %z = sea.const 0 : i8
  %one = sea.const 1 : i8
  %two = sea.const 2 : i8
  %a = sea.alloca %c8 align 1 [0] : i64 -> !sea.ptr<64>
  %b = sea.alloca %c8 align 1 [1] : i64 -> !sea.ptr<64>
  %i = sea.nondet "i" [2] : i64
  %j = sea.nondet "j" [3] : i64
  %ai = sea.ptr.add %a, %i : !sea.ptr<64>, i64
  %bj = sea.ptr.add %b, %j : !sea.ptr<64>, i64
  %S0 = sea.mem.const %z shadow : !m
  %S1 = sea.memset %S0[%a], %one, %c8 inplace : !m
  %S2 = sea.memset %S1[%bj], %two, %c4 inplace : !m
  %r = sea.icmp ult, %i, %c8 : i64
  sea.assume %r
  %t = sea.load %S2[%ai] : !m -> i8
  %ok = sea.icmp eq, %t, %one : i8
  sea.assert %ok
  sea.halt
}

// A havocked range of a pair-keyed memory: the model's havoc cells replay on
// the input program by their (object, offset) keys.
// HAVOC: replay.original: status=assert-failed {{.*}}match=yes {{.*}}unmapped=0
// HAVOC: result: sat
sea.program @havoc {
  %c4 = sea.const 4 : i8
  %z = sea.const 0 : i8
  %one = sea.const 1 : i8
  %a = sea.alloca %c4 align 1 [0] : i8 -> !sea.ptr<8>
  %b = sea.alloca %c4 align 1 [1] : i8 -> !sea.ptr<8>
  %n = sea.nondet "n" [2] : i8
  %k = sea.nondet "k" [3] : i8
  %j = sea.nondet "j" [6] : i8
  %bj = sea.ptr.add %b, %j : !sea.ptr<8>, i8
  %bk = sea.ptr.add %b, %k : !sea.ptr<8>, i8
  %S0 = sea.mem.const %z shadow : !m8
  %S1 = sea.store %S0[%a], %one inplace : !m8, i8
  %S2 = sea.memhavoc %S1[%bj], %n [5] inplace : !m8
  %t = sea.load %S2[%bk] : !m8 -> i8
  %t7 = sea.icmp ne, %t, %c4 : i8
  sea.assert %t7
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
