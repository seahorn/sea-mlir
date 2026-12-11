// RUN: sea-opt --mlir-print-debuginfo --sea-instantiate-assumes='manifest=%t.json' %s -o %t.mlir
// RUN: sea-vc %t.mlir --program=inst_ok --lower | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %t.mlir --program=exp_ok --lower | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %t.mlir --program=inst_off --lower | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %t.mlir --program=exp_off --lower | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %t.mlir --program=inst_ne --lower | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %t.mlir --program=exp_ne --lower | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %t.mlir --program=inst_lt --lower | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %t.mlir --program=exp_lt --lower | FileCheck %s --check-prefix=SAT

// Differential check of sea-instantiate-assumes on small constant boxes
// (N = 5 and N = 3): each instantiated program (inst_*) has the verdict of the same
// program with the assumption written out cell by cell (exp_*, the
// expansion by hand; sea-lower-box-all expands only in assert polarity).
// One dimension (use 6, keyed i64: T[e] == e udiv 4) and two (use 8,
// distinct rows).

// UNSAT: result: unsat
// SAT: validate: {{.*}} mismatches=0
// SAT: result: sat

!k = !sea.mem<!sea.addr<64>, i64, keyed>
!k32 = !sea.mem<!sea.addr<64>, i32, keyed>

sea.program @inst_ok {
  %T = sea.mem.nondet "T" [0] : !k
  %N = sea.const 5 : i64
  %c4 = sea.const 4 : i64
  %all = sea.box.all (%e) = (0) to (%N) {
    %a = sea.addr.from_int %e : i64 to !sea.addr<64>
    %v = sea.load %T[%a] : !k -> i64
    %f = sea.udiv %e, %c4 : i64
    %eq = sea.icmp eq, %v, %f : i64
    sea.yield %eq
  }
  sea.assume %all
  %j = sea.nondet "j" [2] : i64
  %in = sea.icmp ult, %j, %N : i64
  sea.assume %in
  %aj = sea.addr.from_int %j : i64 to !sea.addr<64>
  %x = sea.load %T[%aj] : !k -> i64
  %c1 = sea.const 0 : i64
  %j1 = sea.add %j, %c1 : i64
  %fj = sea.udiv %j1, %c4 : i64
  %ok = sea.icmp eq, %x, %fj : i64
  sea.assert %ok
  sea.halt
}

sea.program @exp_ok {
  %T = sea.mem.nondet "T" [0] : !k
  %N = sea.const 5 : i64
  %c4 = sea.const 4 : i64
  %e0 = sea.const 0 : i64
  %a0 = sea.addr.from_int %e0 : i64 to !sea.addr<64>
  %v0 = sea.load %T[%a0] : !k -> i64
  %f0 = sea.udiv %e0, %c4 : i64
  %q0 = sea.icmp eq, %v0, %f0 : i64
  sea.assume %q0
  %e1 = sea.const 1 : i64
  %a1 = sea.addr.from_int %e1 : i64 to !sea.addr<64>
  %v1 = sea.load %T[%a1] : !k -> i64
  %f1 = sea.udiv %e1, %c4 : i64
  %q1 = sea.icmp eq, %v1, %f1 : i64
  sea.assume %q1
  %e2 = sea.const 2 : i64
  %a2 = sea.addr.from_int %e2 : i64 to !sea.addr<64>
  %v2 = sea.load %T[%a2] : !k -> i64
  %f2 = sea.udiv %e2, %c4 : i64
  %q2 = sea.icmp eq, %v2, %f2 : i64
  sea.assume %q2
  %e3 = sea.const 3 : i64
  %a3 = sea.addr.from_int %e3 : i64 to !sea.addr<64>
  %v3 = sea.load %T[%a3] : !k -> i64
  %f3 = sea.udiv %e3, %c4 : i64
  %q3 = sea.icmp eq, %v3, %f3 : i64
  sea.assume %q3
  %e4 = sea.const 4 : i64
  %a4 = sea.addr.from_int %e4 : i64 to !sea.addr<64>
  %v4 = sea.load %T[%a4] : !k -> i64
  %f4 = sea.udiv %e4, %c4 : i64
  %q4 = sea.icmp eq, %v4, %f4 : i64
  sea.assume %q4
  %j = sea.nondet "j" [2] : i64
  %in = sea.icmp ult, %j, %N : i64
  sea.assume %in
  %aj = sea.addr.from_int %j : i64 to !sea.addr<64>
  %x = sea.load %T[%aj] : !k -> i64
  %c1 = sea.const 0 : i64
  %j1 = sea.add %j, %c1 : i64
  %fj = sea.udiv %j1, %c4 : i64
  %ok = sea.icmp eq, %x, %fj : i64
  sea.assert %ok
  sea.halt
}

sea.program @inst_off {
  %T = sea.mem.nondet "T" [0] : !k
  %N = sea.const 5 : i64
  %c4 = sea.const 4 : i64
  %all = sea.box.all (%e) = (0) to (%N) {
    %a = sea.addr.from_int %e : i64 to !sea.addr<64>
    %v = sea.load %T[%a] : !k -> i64
    %f = sea.udiv %e, %c4 : i64
    %eq = sea.icmp eq, %v, %f : i64
    sea.yield %eq
  }
  sea.assume %all
  %j = sea.nondet "j" [2] : i64
  %in = sea.icmp ult, %j, %N : i64
  sea.assume %in
  %aj = sea.addr.from_int %j : i64 to !sea.addr<64>
  %x = sea.load %T[%aj] : !k -> i64
  %c1 = sea.const 1 : i64
  %j1 = sea.add %j, %c1 : i64
  %fj = sea.udiv %j1, %c4 : i64
  %ok = sea.icmp eq, %x, %fj : i64
  sea.assert %ok
  sea.halt
}

sea.program @exp_off {
  %T = sea.mem.nondet "T" [0] : !k
  %N = sea.const 5 : i64
  %c4 = sea.const 4 : i64
  %e0 = sea.const 0 : i64
  %a0 = sea.addr.from_int %e0 : i64 to !sea.addr<64>
  %v0 = sea.load %T[%a0] : !k -> i64
  %f0 = sea.udiv %e0, %c4 : i64
  %q0 = sea.icmp eq, %v0, %f0 : i64
  sea.assume %q0
  %e1 = sea.const 1 : i64
  %a1 = sea.addr.from_int %e1 : i64 to !sea.addr<64>
  %v1 = sea.load %T[%a1] : !k -> i64
  %f1 = sea.udiv %e1, %c4 : i64
  %q1 = sea.icmp eq, %v1, %f1 : i64
  sea.assume %q1
  %e2 = sea.const 2 : i64
  %a2 = sea.addr.from_int %e2 : i64 to !sea.addr<64>
  %v2 = sea.load %T[%a2] : !k -> i64
  %f2 = sea.udiv %e2, %c4 : i64
  %q2 = sea.icmp eq, %v2, %f2 : i64
  sea.assume %q2
  %e3 = sea.const 3 : i64
  %a3 = sea.addr.from_int %e3 : i64 to !sea.addr<64>
  %v3 = sea.load %T[%a3] : !k -> i64
  %f3 = sea.udiv %e3, %c4 : i64
  %q3 = sea.icmp eq, %v3, %f3 : i64
  sea.assume %q3
  %e4 = sea.const 4 : i64
  %a4 = sea.addr.from_int %e4 : i64 to !sea.addr<64>
  %v4 = sea.load %T[%a4] : !k -> i64
  %f4 = sea.udiv %e4, %c4 : i64
  %q4 = sea.icmp eq, %v4, %f4 : i64
  sea.assume %q4
  %j = sea.nondet "j" [2] : i64
  %in = sea.icmp ult, %j, %N : i64
  sea.assume %in
  %aj = sea.addr.from_int %j : i64 to !sea.addr<64>
  %x = sea.load %T[%aj] : !k -> i64
  %c1 = sea.const 1 : i64
  %j1 = sea.add %j, %c1 : i64
  %fj = sea.udiv %j1, %c4 : i64
  %ok = sea.icmp eq, %x, %fj : i64
  sea.assert %ok
  sea.halt
}

sea.program @inst_ne {
  %T = sea.mem.nondet "idx" [0] : !k32
  %N = sea.const 3 : i64
  %all = sea.box.all (%t, %u) = (0, 0) to (%N, %N) {
    %at = sea.addr.from_int %t : i64 to !sea.addr<64>
    %au = sea.addr.from_int %u : i64 to !sea.addr<64>
    %vt = sea.load %T[%at] : !k32 -> i32
    %vu = sea.load %T[%au] : !k32 -> i32
    %same = sea.icmp eq, %t, %u : i64
    %ne = sea.icmp ne, %vt, %vu : i32
    %ok = sea.or %same, %ne : i1
    sea.yield %ok
  }
  sea.assume %all
  %p = sea.nondet "p" [2] : i64
  %q = sea.nondet "q" [3] : i64
  %pin = sea.icmp ult, %p, %N : i64
  %qin = sea.icmp ult, %q, %N : i64
  %nepq = sea.icmp ne, %p, %q : i64
  %pq = sea.and %pin, %qin : i1
  %pqn = sea.and %pq, %nepq : i1
  sea.assume %pqn
  %ap = sea.addr.from_int %p : i64 to !sea.addr<64>
  %aq = sea.addr.from_int %q : i64 to !sea.addr<64>
  %xp = sea.load %T[%ap] : !k32 -> i32
  %xq = sea.load %T[%aq] : !k32 -> i32
  %ok = sea.icmp ne, %xp, %xq : i32
  sea.assert %ok
  sea.halt
}

sea.program @exp_ne {
  %T = sea.mem.nondet "idx" [0] : !k32
  %N = sea.const 3 : i64
  %t0 = sea.const 0 : i64
  %at0 = sea.addr.from_int %t0 : i64 to !sea.addr<64>
  %v0 = sea.load %T[%at0] : !k32 -> i32
  %t1 = sea.const 1 : i64
  %at1 = sea.addr.from_int %t1 : i64 to !sea.addr<64>
  %v1 = sea.load %T[%at1] : !k32 -> i32
  %t2 = sea.const 2 : i64
  %at2 = sea.addr.from_int %t2 : i64 to !sea.addr<64>
  %v2 = sea.load %T[%at2] : !k32 -> i32
  %d0_1 = sea.icmp ne, %v0, %v1 : i32
  sea.assume %d0_1
  %d0_2 = sea.icmp ne, %v0, %v2 : i32
  sea.assume %d0_2
  %d1_0 = sea.icmp ne, %v1, %v0 : i32
  sea.assume %d1_0
  %d1_2 = sea.icmp ne, %v1, %v2 : i32
  sea.assume %d1_2
  %d2_0 = sea.icmp ne, %v2, %v0 : i32
  sea.assume %d2_0
  %d2_1 = sea.icmp ne, %v2, %v1 : i32
  sea.assume %d2_1
  %p = sea.nondet "p" [2] : i64
  %q = sea.nondet "q" [3] : i64
  %pin = sea.icmp ult, %p, %N : i64
  %qin = sea.icmp ult, %q, %N : i64
  %nepq = sea.icmp ne, %p, %q : i64
  %pq = sea.and %pin, %qin : i1
  %pqn = sea.and %pq, %nepq : i1
  sea.assume %pqn
  %ap = sea.addr.from_int %p : i64 to !sea.addr<64>
  %aq = sea.addr.from_int %q : i64 to !sea.addr<64>
  %xp = sea.load %T[%ap] : !k32 -> i32
  %xq = sea.load %T[%aq] : !k32 -> i32
  %ok = sea.icmp ne, %xp, %xq : i32
  sea.assert %ok
  sea.halt
}

sea.program @inst_lt {
  %T = sea.mem.nondet "idx" [0] : !k32
  %N = sea.const 3 : i64
  %all = sea.box.all (%t, %u) = (0, 0) to (%N, %N) {
    %at = sea.addr.from_int %t : i64 to !sea.addr<64>
    %au = sea.addr.from_int %u : i64 to !sea.addr<64>
    %vt = sea.load %T[%at] : !k32 -> i32
    %vu = sea.load %T[%au] : !k32 -> i32
    %same = sea.icmp eq, %t, %u : i64
    %ne = sea.icmp ne, %vt, %vu : i32
    %ok = sea.or %same, %ne : i1
    sea.yield %ok
  }
  sea.assume %all
  %p = sea.nondet "p" [2] : i64
  %q = sea.nondet "q" [3] : i64
  %pin = sea.icmp ult, %p, %N : i64
  %qin = sea.icmp ult, %q, %N : i64
  %nepq = sea.icmp ne, %p, %q : i64
  %pq = sea.and %pin, %qin : i1
  %pqn = sea.and %pq, %nepq : i1
  sea.assume %pqn
  %ap = sea.addr.from_int %p : i64 to !sea.addr<64>
  %aq = sea.addr.from_int %q : i64 to !sea.addr<64>
  %xp = sea.load %T[%ap] : !k32 -> i32
  %xq = sea.load %T[%aq] : !k32 -> i32
  %ok = sea.icmp ult, %xp, %xq : i32
  sea.assert %ok
  sea.halt
}

sea.program @exp_lt {
  %T = sea.mem.nondet "idx" [0] : !k32
  %N = sea.const 3 : i64
  %t0 = sea.const 0 : i64
  %at0 = sea.addr.from_int %t0 : i64 to !sea.addr<64>
  %v0 = sea.load %T[%at0] : !k32 -> i32
  %t1 = sea.const 1 : i64
  %at1 = sea.addr.from_int %t1 : i64 to !sea.addr<64>
  %v1 = sea.load %T[%at1] : !k32 -> i32
  %t2 = sea.const 2 : i64
  %at2 = sea.addr.from_int %t2 : i64 to !sea.addr<64>
  %v2 = sea.load %T[%at2] : !k32 -> i32
  %d0_1 = sea.icmp ne, %v0, %v1 : i32
  sea.assume %d0_1
  %d0_2 = sea.icmp ne, %v0, %v2 : i32
  sea.assume %d0_2
  %d1_0 = sea.icmp ne, %v1, %v0 : i32
  sea.assume %d1_0
  %d1_2 = sea.icmp ne, %v1, %v2 : i32
  sea.assume %d1_2
  %d2_0 = sea.icmp ne, %v2, %v0 : i32
  sea.assume %d2_0
  %d2_1 = sea.icmp ne, %v2, %v1 : i32
  sea.assume %d2_1
  %p = sea.nondet "p" [2] : i64
  %q = sea.nondet "q" [3] : i64
  %pin = sea.icmp ult, %p, %N : i64
  %qin = sea.icmp ult, %q, %N : i64
  %nepq = sea.icmp ne, %p, %q : i64
  %pq = sea.and %pin, %qin : i1
  %pqn = sea.and %pq, %nepq : i1
  sea.assume %pqn
  %ap = sea.addr.from_int %p : i64 to !sea.addr<64>
  %aq = sea.addr.from_int %q : i64 to !sea.addr<64>
  %xp = sea.load %T[%ap] : !k32 -> i32
  %xq = sea.load %T[%aq] : !k32 -> i32
  %ok = sea.icmp ult, %xp, %xq : i32
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
