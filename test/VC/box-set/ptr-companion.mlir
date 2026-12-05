// The pointer companion (--ptr-companion) steps through a sea.box.set kept
// as mgen (docs/design/BoxSet.md, "SeaM") as through a memset: box.set
// writes integers only, so the companion is kept, and a cell the box.set
// overwrote fails the guard.
//  - @main / @sym: a pointer stored at A, a box.set over another object B
//    (a constant count; a symbolic one), the pointer reloaded from A: the
//    companion holds the store (stores=1); A-PTRINT holds. A fresh
//    companion after the box.set (stores=0) left it not discharged;
//  - @over: the box.set overwrites A's bytes with integers: the stale
//    companion fails the guard, check finds the violation, exact is sat.
// RUN: sea-vc %s --lower --seam --program=main --ptr-companion=check 2>&1 | FileCheck %s --check-prefixes=CHECK,HOLDS
// RUN: sea-vc %s --lower --seam --program=main --ptr-companion=assume 2>&1 | FileCheck %s
// RUN: sea-vc %s --lower --seam --program=main --ptr-companion=exact 2>&1 | FileCheck %s
// RUN: sea-vc %s --lower --seam --program=sym --ptr-companion=check 2>&1 | FileCheck %s --check-prefixes=CHECK,HOLDS
// RUN: sea-vc %s --lower --seam --program=sym --ptr-companion=assume 2>&1 | FileCheck %s
// RUN: sea-vc %s --lower --seam --program=sym --ptr-companion=exact 2>&1 | FileCheck %s
// RUN: sea-vc %s --lower --seam --program=over --ptr-companion=check 2>&1 | FileCheck %s --check-prefix=VIOL
// RUN: sea-vc %s --lower --seam --program=over --ptr-companion=exact 2>&1 | FileCheck %s --check-prefix=SAT
// REQUIRES: z3

// CHECK: vc.ptr-companion: loads=1 stores=1
// CHECK-NOT: seam.ptrint: not discharged
// CHECK: result: unsat
// HOLDS: seam.ptrint: holds
// VIOL: vc.ptr-companion: loads=1 stores=1
// VIOL: seam.ptrint-violated
// SAT: vc.ptr-companion: loads=1 stores=1
// SAT: result: sat

!m = !sea.mem<!sea.ptr<64>, i8>

sea.program @main {
  %c8 = sea.const 8 : i64
  %A = sea.malloc %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %X = sea.malloc %c8 align 8 [2] : i64 -> !sea.ptr<64>
  %B = sea.malloc %c8 align 8 [4] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %m1 = sea.store %m0[%A], %X inplace : !m, !sea.ptr<64>
  %n = sea.const 4 : i64
  %m2 = sea.box.set %m1[%B] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  %q = sea.load %m2[%A] : !m -> !sea.ptr<64>
  %eq = sea.ptr.cmp eq, %q, %X : !sea.ptr<64>
  sea.assert %eq
  sea.halt
}

sea.program @sym {
  %c8 = sea.const 8 : i64
  %A = sea.malloc %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %X = sea.malloc %c8 align 8 [2] : i64 -> !sea.ptr<64>
  %B = sea.malloc %c8 align 8 [4] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %m1 = sea.store %m0[%A], %X inplace : !m, !sea.ptr<64>
  %n = sea.nondet "n" [9] : i64
  %m2 = sea.box.set %m1[%B] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  %q = sea.load %m2[%A] : !m -> !sea.ptr<64>
  %eq = sea.ptr.cmp eq, %q, %X : !sea.ptr<64>
  sea.assert %eq
  sea.halt
}

sea.program @over {
  %c8 = sea.const 8 : i64
  %A = sea.malloc %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %X = sea.malloc %c8 align 8 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %m1 = sea.store %m0[%A], %X inplace : !m, !sea.ptr<64>
  %m2 = sea.box.set %m1[%A] (%t) = 0 to %c8 {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  %q = sea.load %m2[%A] : !m -> !sea.ptr<64>
  %eq = sea.ptr.cmp eq, %q, %X : !sea.ptr<64>
  sea.assert %eq
  sea.halt
}
// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
