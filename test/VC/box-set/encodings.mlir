// RUN: sea-vc %s --program=ramp --lower --mem=lambda | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --program=ramp_bad --lower --mem=lambda | FileCheck %s --check-prefix=SAT
// RUN: not sea-vc %s --program=ramp --lower 2>&1 | FileCheck %s --check-prefix=SYMBOLIC
// RUN: sea-vc %s --program=ramp --lower --seam | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --program=ramp_bad --lower --seam | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --program=mix --lower --mem=lambda | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --program=mix --lower --mem=lambda --widen-memory=4 | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --program=mix_bad --lower --mem=lambda | FileCheck %s --check-prefix=SAT

// sea.box.set in the VC (docs/design/BoxSet.md): --mem=lambda encodes the
// definition for any count, SeaM a symbolic count as the mgen term; the
// array encoding expands a constant count into stores and refuses a
// symbolic one. A sat replays.

// UNSAT: result: unsat
// SAT: replay: assert-failed
// SAT: validate: {{.*}} mismatches=0
// SAT: result: sat
// SYMBOLIC: (use --mem=lambda, or --seam for a shadow memory, rooted at `sea.mem.const ... shadow` or `sea.mem.nondet ... shadow`, or a data memory of the exact layout (not keyed) with an index of at least 64 bits) at {{.*}}[vc.box-set-symbolic]

!m = !sea.mem<!sea.ptr<64>, i8>
!s = !sea.mem<!sea.ptr<64>, i8, keyed>

sea.program @ramp {
  %n = sea.nondet "n" [0] : i64
  %i = sea.nondet "i" [1] : i64
  %m0 = sea.mem.nondet "m" [2] : !m
  %c64 = sea.const 64 : i64
  %a = sea.alloca %c64 align 8 [3] : i64 -> !sea.ptr<64>
  %lim = sea.const 64 : i64
  %c1 = sea.icmp ule, %n, %lim : i64
  sea.assume %c1
  %c5 = sea.const 5 : i64
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n {
    %v0 = sea.add %t, %c5 : i64
    %v = sea.trunc %v0 : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  %c2 = sea.icmp ult, %i, %n : i64
  sea.assume %c2
  %q = sea.ptr.add %a, %i : !sea.ptr<64>, i64
  %x = sea.load %m1[%q] : !m -> i8
  %e0 = sea.add %i, %c5 : i64
  %e = sea.trunc %e0 : i64 to i8
  %ok = sea.icmp eq, %x, %e : i8
  sea.assert %ok
  sea.halt
}
sea.program @ramp_bad {
  %n = sea.nondet "n" [0] : i64
  %i = sea.nondet "i" [1] : i64
  %m0 = sea.mem.nondet "m" [2] : !m
  %c64 = sea.const 64 : i64
  %a = sea.alloca %c64 align 8 [3] : i64 -> !sea.ptr<64>
  %lim = sea.const 64 : i64
  %c1 = sea.icmp ule, %n, %lim : i64
  sea.assume %c1
  %c5 = sea.const 5 : i64
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n {
    %v0 = sea.add %t, %c5 : i64
    %v = sea.trunc %v0 : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  %c2 = sea.icmp ult, %i, %n : i64
  sea.assume %c2
  %q = sea.ptr.add %a, %i : !sea.ptr<64>, i64
  %x = sea.load %m1[%q] : !m -> i8
  %e0 = sea.add %i, %lim : i64
  %e = sea.trunc %e0 : i64 to i8
  %ok = sea.icmp eq, %x, %e : i8
  sea.assert %ok
  sea.halt
}
sea.program @mix {
  %n = sea.nondet "n" [0] : i64
  %i = sea.nondet "i" [1] : i64
  %m0 = sea.mem.nondet "m" [2] : !m
  %c64 = sea.const 64 : i64
  %a = sea.alloca %c64 align 8 [3] : i64 -> !sea.ptr<64>
  %b = sea.alloca %c64 align 8 [4] : i64 -> !sea.ptr<64>
  %m0b = sea.store %m0[%b], %a inplace : !m, !sea.ptr<64>
  %lim = sea.const 64 : i64
  %c1 = sea.icmp ule, %n, %lim : i64
  sea.assume %c1
  %c5 = sea.const 5 : i64
  sea.tracking_on
  %m1 = sea.box.set %m0b[%a] (%t) = 0 to %n {
    %v0 = sea.add %t, %c5 : i64
    %v = sea.trunc %v0 : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  sea.tracking_off
  %c2 = sea.icmp ult, %i, %n : i64
  sea.assume %c2
  %q = sea.ptr.add %a, %i : !sea.ptr<64>, i64
  %x = sea.load %m1[%q] : !m -> i8
  %e0 = sea.add %i, %c5 : i64
  %e = sea.trunc %e0 : i64 to i8
  %ok0 = sea.icmp eq, %x, %e : i8
  %mod = sea.mem.is_modified %m1[%a] : !m
  %pb = sea.load %m1[%b] : !m -> !sea.ptr<64>
  %d = sea.ptr.dereferenceable %pb, %c64 : !sea.ptr<64>, i64
  %ok1 = sea.and %ok0, %mod : i1
  %ok = sea.and %ok1, %d : i1
  sea.assert %ok
  sea.halt
}
sea.program @mix_bad {
  %n = sea.nondet "n" [0] : i64
  %i = sea.nondet "i" [1] : i64
  %m0 = sea.mem.nondet "m" [2] : !m
  %c64 = sea.const 64 : i64
  %a = sea.alloca %c64 align 8 [3] : i64 -> !sea.ptr<64>
  %b = sea.alloca %c64 align 8 [4] : i64 -> !sea.ptr<64>
  %m0b = sea.store %m0[%b], %a inplace : !m, !sea.ptr<64>
  %lim = sea.const 64 : i64
  %c1 = sea.icmp ule, %n, %lim : i64
  sea.assume %c1
  %c5 = sea.const 5 : i64
  sea.tracking_on
  %m1 = sea.box.set %m0b[%a] (%t) = 0 to %n {
    %v0 = sea.add %t, %c5 : i64
    %v = sea.trunc %v0 : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  sea.tracking_off
  %c2 = sea.icmp ult, %i, %n : i64
  sea.assume %c2
  %q = sea.ptr.add %a, %i : !sea.ptr<64>, i64
  %x = sea.load %m1[%q] : !m -> i8
  %e0 = sea.add %i, %c64 : i64
  %e = sea.trunc %e0 : i64 to i8
  %ok0 = sea.icmp eq, %x, %e : i8
  %mod = sea.mem.is_modified %m1[%a] : !m
  %pb = sea.load %m1[%b] : !m -> !sea.ptr<64>
  %d = sea.ptr.dereferenceable %pb, %c64 : !sea.ptr<64>, i64
  %ok1 = sea.and %ok0, %mod : i1
  %ok = sea.and %ok1, %d : i1
  sea.assert %ok
  sea.halt
}
// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
