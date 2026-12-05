// mgen (docs/design/BoxSet.md, "SeaM") on a constant count (--seam's
// default) agrees with the expansion into stores (arrays, and
// --seam-box-set=symbolic) and with the definition (--mem=lambda), at an 8-bit
// index where the clamp is reached: stride 4, 70 cells requested, 64
// written (2^(8-2)); the store loop would wrap and overwrite cell 0.
//  - @wrap_const: cell j < 64 holds j + 1, the cell before the start
//    (start + 252) holds 64, start + 2 is untouched;
//  - @wrap_const_bad: the claim of the wrapping loop (cell 0 holds 65): sat.
// RUN: sea-vc %s --lower --program=wrap_const | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --seam --seam-box-set=symbolic --program=wrap_const | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --seam --seam-box-set=all --seam-stats --seam-check --program=wrap_const | FileCheck %s --check-prefixes=UNSAT,VALID,TERM
// RUN: sea-vc %s --lower --mem=lambda --program=wrap_const | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --program=wrap_const_bad | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --seam --seam-box-set=symbolic --program=wrap_const_bad | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --seam --seam-box-set=all --program=wrap_const_bad | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --mem=lambda --program=wrap_const_bad | FileCheck %s --check-prefix=SAT
// REQUIRES: z3

// TERM-NOT: row.mgen-hit
// TERM-DAG: seam.rule.row.mgen-skip-unaligned: 1
// UNSAT: result: unsat
// SAT: replay: assert-failed
// SAT: validate: {{.*}} mismatches=0
// SAT: result: sat
// VALID: seam-check: firings={{[0-9]+}} checked={{[0-9]+}} valid={{[0-9]+}} invalid=0 unknown=0 unexpressible=0 covered=0 failed=0

!k = !sea.mem<!sea.addr<8>, i8, keyed>

sea.program @wrap_const {
  %n = sea.const 70 : i64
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

sea.program @wrap_const_bad {
  %n = sea.const 70 : i64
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
// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
