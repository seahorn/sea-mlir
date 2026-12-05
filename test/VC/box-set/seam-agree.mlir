// mgen (docs/design/BoxSet.md, "SeaM") agrees with the definition
// (--mem=lambda), at an 8-bit index where the clamp is reached: a run of stride 4
// has at most 2^(8-2) = 64 cells, so a count of 70 writes 64 (the store
// loop would wrap and overwrite cell 0).
//  - @wrap_sym: n >= 70: cell j < 64 holds
//    j + 1, the cell before the start (start + 252) holds 64, start + 2 is
//    untouched;
//  - @wrap_sym_bad: the claim of the wrapping loop (cell 0
//    holds 65): sat;
//  - @exact_sym: stride 1 on an exact shadow memory, n >= 300 > 2^8:
//    every cell, start + k holds k;
//  - @zero_sym: n <= 0, nothing written.
// The constant counts, against the expansion: seam-agree-const.mlir.
// RUN: sea-vc %s --lower --seam --program=wrap_sym | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --mem=lambda --program=wrap_sym | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --seam --seam-stats --seam-check --program=wrap_sym | FileCheck %s --check-prefixes=UNSAT,VALID
// RUN: sea-vc %s --lower --seam --program=wrap_sym_bad | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --mem=lambda --program=wrap_sym_bad | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --seam --seam-check --program=exact_sym | FileCheck %s --check-prefixes=UNSAT,VALID
// RUN: sea-vc %s --lower --mem=lambda --program=exact_sym | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --seam --seam-check --program=zero_sym | FileCheck %s --check-prefixes=UNSAT,VALID
// RUN: sea-vc %s --lower --mem=lambda --program=zero_sym | FileCheck %s --check-prefix=UNSAT
// REQUIRES: z3

// UNSAT: result: unsat
// SAT: replay: assert-failed
// SAT: validate: {{.*}} mismatches=0
// SAT: result: sat
// VALID: seam-check: firings={{[0-9]+}} checked={{[0-9]+}} valid={{[0-9]+}} invalid=0 unknown=0 unexpressible=0 covered=0 failed=0

!k = !sea.mem<!sea.addr<8>, i8, keyed>
!e = !sea.mem<!sea.addr<8>, i8>

sea.program @wrap_sym {
  %n = sea.nondet "n" [0] : i64
  %c70 = sea.const 70 : i64
  %big = sea.icmp uge, %n, %c70 : i64
  sea.assume %big
  %d0 = sea.nondet "d" [1] : i8
  %d = sea.addr.from_int %d0 : i8 to !sea.addr<8>
  %j = sea.nondet "j" [2] : i8
  %c64 = sea.const 64 : i8
  %jlt = sea.icmp ult, %j, %c64 : i8
  sea.assume %jlt
  %z = sea.const 0 : i8
  %s0 = sea.mem.const %z shadow : !k
  %one = sea.const 1 : i64
  %s1 = sea.box.set %s0[%d] (%t) = 0 to %n stride 4 {
    %t1 = sea.add %t, %one : i64
    %v = sea.trunc %t1 : i64 to i8
    sea.yield %v : i8
  } inplace : !k
  %c4 = sea.const 4 : i8
  %o = sea.mul %j, %c4 : i8
  %p = sea.addr.add %d, %o : !sea.addr<8>, i8
  %x = sea.load %s1[%p] : !k -> i8
  %one8 = sea.const 1 : i8
  %e = sea.add %j, %one8 : i8
  %ok1 = sea.icmp eq, %x, %e : i8
  %cm4 = sea.const 252 : i8
  %q = sea.addr.add %d, %cm4 : !sea.addr<8>, i8
  %y = sea.load %s1[%q] : !k -> i8
  %ok2 = sea.icmp eq, %y, %c64 : i8
  %c2 = sea.const 2 : i8
  %r = sea.addr.add %d, %c2 : !sea.addr<8>, i8
  %w = sea.load %s1[%r] : !k -> i8
  %ok3 = sea.icmp eq, %w, %z : i8
  %ok12 = sea.and %ok1, %ok2 : i1
  %ok = sea.and %ok12, %ok3 : i1
  sea.assert %ok
  sea.halt
}

sea.program @wrap_sym_bad {
  %n = sea.nondet "n" [0] : i64
  %c70 = sea.const 70 : i64
  %big = sea.icmp uge, %n, %c70 : i64
  sea.assume %big
  %d0 = sea.nondet "d" [1] : i8
  %d = sea.addr.from_int %d0 : i8 to !sea.addr<8>
  %z = sea.const 0 : i8
  %s0 = sea.mem.const %z shadow : !k
  %one = sea.const 1 : i64
  %s1 = sea.box.set %s0[%d] (%t) = 0 to %n stride 4 {
    %t1 = sea.add %t, %one : i64
    %v = sea.trunc %t1 : i64 to i8
    sea.yield %v : i8
  } inplace : !k
  %x = sea.load %s1[%d] : !k -> i8
  %c65 = sea.const 65 : i8
  %ok = sea.icmp eq, %x, %c65 : i8
  sea.assert %ok
  sea.halt
}

sea.program @exact_sym {
  %n = sea.nondet "n" [0] : i64
  %c300 = sea.const 300 : i64
  %big = sea.icmp uge, %n, %c300 : i64
  sea.assume %big
  %d0 = sea.nondet "d" [1] : i8
  %d = sea.addr.from_int %d0 : i8 to !sea.addr<8>
  %k = sea.nondet "k" [2] : i8
  %z = sea.const 0 : i8
  %s0 = sea.mem.const %z shadow : !e
  %s1 = sea.box.set %s0[%d] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !e
  %p = sea.addr.add %d, %k : !sea.addr<8>, i8
  %x = sea.load %s1[%p] : !e -> i8
  %ok = sea.icmp eq, %x, %k : i8
  sea.assert %ok
  sea.halt
}

sea.program @zero_sym {
  %n = sea.nondet "n" [0] : i64
  %c0 = sea.const 0 : i64
  %none = sea.icmp ule, %n, %c0 : i64
  sea.assume %none
  %d0 = sea.nondet "d" [1] : i8
  %d = sea.addr.from_int %d0 : i8 to !sea.addr<8>
  %k = sea.nondet "k" [2] : i8
  %z = sea.const 0 : i8
  %s0 = sea.mem.const %z shadow : !e
  %one = sea.const 1 : i64
  %s1 = sea.box.set %s0[%d] (%t) = 0 to %n {
    %t1 = sea.add %t, %one : i64
    %v = sea.trunc %t1 : i64 to i8
    sea.yield %v : i8
  } inplace : !e
  %p = sea.addr.add %d, %k : !sea.addr<8>, i8
  %x = sea.load %s1[%p] : !e -> i8
  %ok = sea.icmp eq, %x, %z : i8
  sea.assert %ok
  sea.halt
}
// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
