// RUN: sea-vc %s --lower --box-all-expand=0 --seam --seam-stats --seam-check --program=ramp | FileCheck %s --check-prefixes=LOW,UNSAT,VALID
// RUN: sea-vc %s --lower --box-all-expand=0 --seam --seam-stats --seam-check --replay-original --program=ramp_past | FileCheck %s --check-prefixes=LOW,SAT,VALID
// RUN: sea-vc %s --lower --box-all-expand=0 --seam --seam-stats --seam-check --program=sym | FileCheck %s --check-prefixes=WIDE,UNSAT,VALID
// RUN: sea-vc %s --lower --box-all-expand=0 --seam --seam-stats --seam-check --replay-original --program=sym_past | FileCheck %s --check-prefixes=WIDE,SAT,VALID
// RUN: sea-vc %s --lower --box-all-expand=0 --seam --seam-stats --seam-check --program=sym_any | FileCheck %s --check-prefixes=ALIGN,UNSAT,VALID
// RUN: sea-vc %s --lower --box-all-expand=0 --seam --seam-stats --seam-check --replay-original --program=sym_any_bad | FileCheck %s --check-prefixes=ALIGN,SAT,VALID
// RUN: sea-vc %s --lower --box-all-expand=0 --mem=lambda --program=sym_any | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --box-all-expand=0 --seam --seam-stats --seam-check --program=wrap | FileCheck %s --check-prefixes=LOW,UNSAT,VALID
// RUN: sea-vc %s --lower --box-all-expand=0 --seam --seam-stats --seam-check --replay-original --program=wrap_hit | FileCheck %s --check-prefixes=LOW,SAT,VALID
// RUN: sea-vc %s --lower --box-all-expand=0 --seam --seam-stats --seam-shadow-key-in=0 --program=sym_any | FileCheck %s --check-prefixes=OFF,UNSAT
// RUN: sea-vc %s --lower --box-all-expand=0 --seam --seam-stats --seam-shadow-key-aligned=0 --program=sym_any | FileCheck %s --check-prefixes=NOALIGN,UNSAT
// RUN: sea-vc %s --lower --box-all-expand=0 --mem=lambda --program=ramp | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --box-all-expand=0 --mem=lambda --program=sym | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --box-all-expand=0 --mem=lambda --program=wrap | FileCheck %s --check-prefix=UNSAT
// REQUIRES: z3

// A read of a sea.box.set of a pair-keyed shadow memory whose membership
// stays open (row.mgen) tests it on the keys' offsets, not on the 2w + 1-bit
// difference k of the keys (docs/design/BoxSet.md, "Pair keys"): at a key
// of the set's own object the count test zext(k >>u a) <u zext(n) becomes
// shadow.key-in's in-test of a range of length 2^a * n, and the alignment
// test k[a-1:0] = 0 becomes shadow.key-aligned's (each with its own
// switch, --seam-shadow-key-in / --seam-shadow-key-aligned). The reads
// are under a sea.box.all (one nondet index, --box-all-expand=0). Each
// verdict is the one of --mem=lambda; each sat replays on the input
// program.
//  - @ramp / @ramp_past: stride 1, 64 cells, read at 64 / 65 cells: the
//    w-bit form (64 <= 2^6);
//  - @sym / @sym_past: stride 4, a symbolic count n <= 64, which
//    sea-lower-shadow clamps to min(n, 2^62): no range, the clamp bounds
//    the extent by 2^64 <= 2^65, the w + 2-bit form;
//  - @sym_any / @sym_any_bad: the same run read at every offset below 4n,
//    the alignment test open;
//  - @wrap / @wrap_hit: 8-bit pointers, a run from offset 254 (the key
//    offsets 254 .. 257 pass 2^w - 1; sea-lower-shadow warns
//    shadow.range-before-object, the start being offset -2 as a signed
//    8-bit offset; a body with t, so no mem.gen-const): a read at offset 0
//    or 1 is outside it, at 254 or 255 inside (the borrow of
//    shadow.key-in-low).

// LOW: seam.rule.row.mgen: {{[1-9]}}
// LOW: seam.rule.shadow.key-in: {{[1-9]}}
// LOW: seam.rule.shadow.key-in-low: {{[1-9]}}
// WIDE-NOT: shadow.key-in-low
// WIDE: seam.rule.row.mgen: {{[1-9]}}
// WIDE: seam.rule.shadow.key-aligned: {{[1-9]}}
// WIDE: seam.rule.shadow.key-in: {{[1-9]}}
// WIDE-NOT: shadow.key-in-low
// ALIGN: seam.rule.row.mgen: {{[1-9]}}
// ALIGN: seam.rule.shadow.key-aligned: {{[1-9]}}
// ALIGN: seam.rule.shadow.key-in: {{[1-9]}}
// NOALIGN-NOT: shadow.key-aligned
// NOALIGN: seam.rule.shadow.key-in: {{[1-9]}}
// NOALIGN-NOT: shadow.key-aligned
// OFF: seam.rule.row.mgen: {{[1-9]}}
// OFF: seam.rule.shadow.key-aligned: {{[1-9]}}
// OFF-NOT: shadow.key-in
// UNSAT: result: unsat
// SAT: replay.original: status=assert-failed {{.*}}match=yes
// SAT: result: sat
// VALID: seam-check: {{.*}} invalid=0

!s = !sea.mem<!sea.ptr<64>, i8, keyed>
!s8 = !sea.mem<!sea.ptr<8>, i8, keyed>

// cell (a, t) holds t for t < 64
sea.program @ramp {
  %c4096 = sea.const 4096 : i64
  %z = sea.const 0 : i8
  %a = sea.alloca %c4096 align 8 [0] : i64 -> !sea.ptr<64>
  %s0 = sea.mem.const %z shadow : !s
  %n = sea.const 64 : i64
  %s1 = sea.box.set %s0[%a] (%t) = 0 to %n stride 1 {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !s
  %all = sea.box.all (%i) = (0) to (%n) {
    %p = sea.ptr.add %a, %i : !sea.ptr<64>, i64
    %x = sea.load %s1[%p] : !s -> i8
    %it = sea.trunc %i : i64 to i8
    %e = sea.icmp eq, %x, %it : i8
    sea.yield %e
  }
  sea.assert %all
  sea.halt
}

// the read of cell 64 is past the run: 0, not 64
sea.program @ramp_past {
  %c4096 = sea.const 4096 : i64
  %z = sea.const 0 : i8
  %a = sea.alloca %c4096 align 8 [0] : i64 -> !sea.ptr<64>
  %s0 = sea.mem.const %z shadow : !s
  %n = sea.const 64 : i64
  %s1 = sea.box.set %s0[%a] (%t) = 0 to %n stride 1 {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !s
  %m = sea.const 65 : i64
  %all = sea.box.all (%i) = (0) to (%m) {
    %p = sea.ptr.add %a, %i : !sea.ptr<64>, i64
    %x = sea.load %s1[%p] : !s -> i8
    %it = sea.trunc %i : i64 to i8
    %e = sea.icmp eq, %x, %it : i8
    sea.yield %e
  }
  sea.assert %all
  sea.halt
}

// cell (a, 4t) holds t for t < n, n <= 64
sea.program @sym {
  %n = sea.nondet "n" [1] : i64
  %z = sea.const 0 : i8
  %s0 = sea.mem.const %z shadow : !s
  %c256 = sea.const 256 : i64
  %a = sea.alloca %c256 align 8 [2] : i64 -> !sea.ptr<64>
  %c64 = sea.const 64 : i64
  %small = sea.icmp ule, %n, %c64 : i64
  sea.assume %small
  %s1 = sea.box.set %s0[%a] (%t) = 0 to %n stride 4 {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !s
  %c4 = sea.const 4 : i64
  %all = sea.box.all (%i) = (0) to (%n) {
    %off = sea.mul %i, %c4 : i64
    %p = sea.ptr.add %a, %off : !sea.ptr<64>, i64
    %x = sea.load %s1[%p] : !s -> i8
    %it = sea.trunc %i : i64 to i8
    %e = sea.icmp eq, %x, %it : i8
    sea.yield %e
  }
  sea.assert %all
  sea.halt
}

// the read of cell n is past the run when n > 0
sea.program @sym_past {
  %n = sea.nondet "n" [1] : i64
  %z = sea.const 0 : i8
  %s0 = sea.mem.const %z shadow : !s
  %c256 = sea.const 256 : i64
  %a = sea.alloca %c256 align 8 [2] : i64 -> !sea.ptr<64>
  %c64 = sea.const 64 : i64
  %small = sea.icmp ule, %n, %c64 : i64
  sea.assume %small
  %s1 = sea.box.set %s0[%a] (%t) = 0 to %n stride 4 {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !s
  %c4 = sea.const 4 : i64
  %c1 = sea.const 1 : i64
  %m = sea.add %n, %c1 : i64
  %all = sea.box.all (%i) = (0) to (%m) {
    %off = sea.mul %i, %c4 : i64
    %p = sea.ptr.add %a, %off : !sea.ptr<64>, i64
    %x = sea.load %s1[%p] : !s -> i8
    %it = sea.trunc %i : i64 to i8
    %e = sea.icmp eq, %x, %it : i8
    sea.yield %e
  }
  sea.assert %all
  sea.halt
}

// every offset j < 4n: cell (a, j) holds j / 4 + 1 when j is a multiple of 4, else 0
sea.program @sym_any {
  %n = sea.nondet "n" [1] : i64
  %z = sea.const 0 : i8
  %s0 = sea.mem.const %z shadow : !s
  %c256 = sea.const 256 : i64
  %a = sea.alloca %c256 align 8 [2] : i64 -> !sea.ptr<64>
  %c64 = sea.const 64 : i64
  %small = sea.icmp ule, %n, %c64 : i64
  sea.assume %small
  %s1 = sea.box.set %s0[%a] (%t) = 0 to %n stride 4 {
    %one = sea.const 1 : i8
    %v = sea.trunc %t : i64 to i8
    %v1 = sea.add %v, %one : i8
    sea.yield %v1 : i8
  } inplace : !s
  %c2 = sea.const 2 : i64
  %c3 = sea.const 3 : i64
  %c0 = sea.const 0 : i64
  %m = sea.shl %n, %c2 : i64
  %all = sea.box.all (%j) = (0) to (%m) {
    %p = sea.ptr.add %a, %j : !sea.ptr<64>, i64
    %x = sea.load %s1[%p] : !s -> i8
    %c = sea.lshr %j, %c2 : i64
    %ct = sea.trunc %c : i64 to i8
    %one = sea.const 1 : i8
    %ct1 = sea.add %ct, %one : i8
    %lo = sea.and %j, %c3 : i64
    %al = sea.icmp eq, %lo, %c0 : i64
    %want = sea.select %al, %ct1, %z : i8
    %e = sea.icmp eq, %x, %want : i8
    sea.yield %e
  }
  sea.assert %all
  sea.halt
}

// the same claim without the alignment: false at an offset that is no multiple of 4
sea.program @sym_any_bad {
  %n = sea.nondet "n" [1] : i64
  %z = sea.const 0 : i8
  %s0 = sea.mem.const %z shadow : !s
  %c256 = sea.const 256 : i64
  %a = sea.alloca %c256 align 8 [2] : i64 -> !sea.ptr<64>
  %c64 = sea.const 64 : i64
  %small = sea.icmp ule, %n, %c64 : i64
  sea.assume %small
  %s1 = sea.box.set %s0[%a] (%t) = 0 to %n stride 4 {
    %one = sea.const 1 : i8
    %v = sea.trunc %t : i64 to i8
    %v1 = sea.add %v, %one : i8
    sea.yield %v1 : i8
  } inplace : !s
  %c2 = sea.const 2 : i64
  %c3 = sea.const 3 : i64
  %c0 = sea.const 0 : i64
  %m = sea.shl %n, %c2 : i64
  %all = sea.box.all (%j) = (0) to (%m) {
    %p = sea.ptr.add %a, %j : !sea.ptr<64>, i64
    %x = sea.load %s1[%p] : !s -> i8
    %c = sea.lshr %j, %c2 : i64
    %ct = sea.trunc %c : i64 to i8
    %one = sea.const 1 : i8
    %ct1 = sea.add %ct, %one : i8
    %want = sea.add %ct, %one : i8
    %e = sea.icmp eq, %x, %want : i8
    sea.yield %e
  }
  sea.assert %all
  sea.halt
}


// cells (a, 254 + t) hold t + 1 for t < 4; offsets 0 and 1 hold 0
sea.program @wrap {
  %c16 = sea.const 16 : i8
  %c254 = sea.const 254 : i8
  %z = sea.const 0 : i8
  %a = sea.alloca %c16 align 1 [0] : i8 -> !sea.ptr<8>
  %s0 = sea.mem.const %z shadow : !s8
  %d = sea.ptr.add %a, %c254 : !sea.ptr<8>, i8
  %n = sea.const 4 : i64
  %s1 = sea.box.set %s0[%d] (%t) = 0 to %n stride 1 {
    %one = sea.const 1 : i8
    %v = sea.trunc %t : i64 to i8
    %v1 = sea.add %v, %one : i8
    sea.yield %v1 : i8
  } inplace : !s8
  %c2 = sea.const 2 : i64
  %all = sea.box.all (%i) = (0) to (%c2) {
    %o = sea.trunc %i : i64 to i8
    %p = sea.ptr.add %a, %o : !sea.ptr<8>, i8
    %x = sea.load %s1[%p] : !s8 -> i8
    %e = sea.icmp eq, %x, %z : i8
    sea.yield %e
  }
  sea.assert %all
  sea.halt
}

// offsets 254 and 255 are in the run: 1 and 2, not 0
sea.program @wrap_hit {
  %c16 = sea.const 16 : i8
  %c254 = sea.const 254 : i8
  %z = sea.const 0 : i8
  %a = sea.alloca %c16 align 1 [0] : i8 -> !sea.ptr<8>
  %s0 = sea.mem.const %z shadow : !s8
  %d = sea.ptr.add %a, %c254 : !sea.ptr<8>, i8
  %n = sea.const 4 : i64
  %s1 = sea.box.set %s0[%d] (%t) = 0 to %n stride 1 {
    %one = sea.const 1 : i8
    %v = sea.trunc %t : i64 to i8
    %v1 = sea.add %v, %one : i8
    sea.yield %v1 : i8
  } inplace : !s8
  %c2 = sea.const 2 : i64
  %all = sea.box.all (%i) = (0) to (%c2) {
    %o0 = sea.trunc %i : i64 to i8
    %o = sea.add %o0, %c254 : i8
    %p = sea.ptr.add %a, %o : !sea.ptr<8>, i8
    %x = sea.load %s1[%p] : !s8 -> i8
    %e = sea.icmp eq, %x, %z : i8
    sea.yield %e
  }
  sea.assert %all
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
