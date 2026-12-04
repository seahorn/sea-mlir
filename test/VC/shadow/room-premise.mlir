// RUN: sea-vc %s --lower --program=alias 2>&1 | FileCheck %s --check-prefix=PLAIN
// RUN: sea-vc %s --lower --seam --program=alias 2>&1 | FileCheck %s --check-prefix=SEAM
// RUN: sea-vc %s --lower --seam --ackermannize=off --check-inb --program=alias 2>&1 | FileCheck %s --check-prefix=JOB
// RUN: sea-vc %s --lower --seam --program=base 2>&1 | FileCheck %s --check-prefix=BASE
// RUN: sea-run %s --program=alias | FileCheck %s --check-prefix=INTERP
// RUN: sea-vc %s --lower --seam --program=two 2>&1 | FileCheck %s --check-prefix=TWO
// RUN: sea-opt %s --sea-verify-shadow | FileCheck %s --check-prefix=MARK
// Until pair keys exist (docs/design/ShadowMemories.md), the VC keys a
// pointer-indexed shadow memory by address: an answer rests on
// A-SHADOW-ROOM, every access of such a memory in its object. Here b + 8
// is outside b; placement puts b 8 below a, so the address keys of (b, 8)
// and (a, 0) meet: the VC answers unsat, the interpreter (keys (object,
// offset)) fails the assert. The premise is counted, and --check-inb finds
// its violation.
!m = !sea.mem<!sea.ptr<64>, i8>

// PLAIN: assume.a-shadow-room: accesses=3
// PLAIN: result: unsat
// SEAM: assume.a-shadow-room: accesses=3
// SEAM: seam.premises: assumed accesses=3
// SEAM: result: unsat
// JOB: check-inb.part: 0 {{.*}}result=sat
// JOB: check-inb.discharges: none
// JOB: result: sat
// INTERP: status: assert-failed
// INTERP: interp.shadow-outside: 1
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

// The per-object form (single-cell loads and stores at sea.ptr.base, as
// sea-lower-tracking's): every object has its own base, no premise.
// BASE-NOT: assume.a-shadow-room
// BASE: seam.premises: assumed accesses=0
// BASE: result: unsat
sea.program @base {
  %c4 = sea.const 4 : i64
  %c2 = sea.const 2 : i64
  %z = sea.const 0 : i8
  %one = sea.const 1 : i8
  %a = sea.alloca %c4 align 1 [0] : i64 -> !sea.ptr<64>
  %b = sea.alloca %c4 align 1 [1] : i64 -> !sea.ptr<64>
  %a2 = sea.ptr.add %a, %c2 : !sea.ptr<64>, i64
  %ba = sea.ptr.base %a2 : !sea.ptr<64>
  %bb = sea.ptr.base %b : !sea.ptr<64>
  %S0 = sea.mem.const %z shadow : !m
  %S1 = sea.store %S0[%ba], %one inplace : !m, i8
  %t = sea.load %S1[%bb] : !m -> i8
  %ok = sea.icmp eq, %t, %z : i8
  sea.assert %ok
  sea.halt
}

// One class with two shadow roots (a join of two chains): both roots are
// marked, and every access is counted.
// TWO: assume.a-shadow-room: accesses=3
// TWO: seam.premises: assumed accesses=3
// MARK-LABEL: sea.program @two
// MARK-COUNT-2: sea.mem.const {{.*}}shadow {sea.shadow_room}
sea.program @two {
  %c4 = sea.const 4 : i64
  %c8 = sea.const 8 : i64
  %z = sea.const 0 : i8
  %one = sea.const 1 : i8
  %two = sea.const 2 : i8
  %a = sea.alloca %c4 align 1 [0] : i64 -> !sea.ptr<64>
  %b = sea.alloca %c4 align 1 [1] : i64 -> !sea.ptr<64>
  %b8 = sea.ptr.add %b, %c8 : !sea.ptr<64>, i64
  %c = sea.nondet "c" [2] : i1
  sea.cond_br %c, ^x, ^y
^x:
  %S0 = sea.mem.const %z shadow : !m
  %S1 = sea.store %S0[%b8], %two inplace : !m, i8
  sea.br ^j(%S1 : !m)
^y:
  %T0 = sea.mem.const %one shadow : !m
  %T1 = sea.store %T0[%b8], %two inplace : !m, i8
  sea.br ^j(%T1 : !m)
^j(%M: !m):
  %t = sea.load %M[%a] : !m -> i8
  %ok = sea.icmp ne, %t, %two : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
