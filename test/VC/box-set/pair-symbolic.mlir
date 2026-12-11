// sea.box.set of a pointer-indexed shadow memory (pair keys) with a count
// that is not a constant: one mgen term under --seam, the definition under
// --mem=lambda (docs/design/BoxSet.md, "Pair keys"); the expansion refuses
// it (vc.box-set-symbolic).
//  - @sym: n <= 64, i < n: cell a + 4i holds i: unsat;
//  - @sym_bad: i <= n: the cell a + 4n is outside the run: sat, replayed;
//  - @clamp: n unbounded at stride 4. The pointer set writes (a, 4t) for
//    t < min(n, 2^62), offsets below 2^64; the key set clamps at the key's
//    129 bits, so sea-lower-shadow makes the count min(n, 2^62). Without
//    it a run from the size-0 object a reaches a + 2^65, the key of b's
//    first cell when b is placed right after a (--place-slots=none, b's
//    base = a's + 1): the VC would answer sat, whose replay cannot run (a
//    count above the interpreter's 2^20-cell limit: vc.replay-impossible,
//    result unknown). Under the default placement b's base is not a's + 1,
//    so only the compact placement pins the clamp.
// RUN: sea-vc %s --lower --seam --seam-stats --seam-check --program=sym | FileCheck %s --check-prefixes=GEN,UNSAT,VALID
// RUN: sea-vc %s --lower --mem=lambda --program=sym | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --seam --seam-stats --program=sym_bad | FileCheck %s --check-prefixes=GEN,SAT
// RUN: sea-vc %s --lower --mem=lambda --program=sym_bad | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --seam --place-slots=none --program=clamp | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --mem=lambda --place-slots=none --program=clamp | FileCheck %s --check-prefix=UNSAT
// RUN: sea-opt %s --sea-lower-shadow | FileCheck %s --check-prefix=LOWER
// RUN: not sea-vc %s --lower --program=sym 2>&1 | FileCheck %s --check-prefix=EXPAND
// REQUIRES: z3

// GEN-NOT: vc.box-set
// GEN: seam.rule.row.mgen
// UNSAT: result: unsat
// SAT: replay: assert-failed
// SAT: validate: {{.*}} mismatches=0
// SAT: result: sat
// VALID: seam-check: firings={{[0-9]+}} checked={{[0-9]+}} valid={{[0-9]+}} invalid=0 unknown=0 unexpressible=0 covered=0 failed=0
// EXPAND: [vc.box-set-symbolic]

// the count of @clamp, min(n, 2^62), and its key
// LOWER-LABEL: sea.program @clamp
// LOWER: %[[K:.*]] = sea.shadow.key
// LOWER: %[[C:.*]] = sea.const 4611686018427387904 : i64
// LOWER: %[[LT:.*]] = sea.icmp ult, %[[N:.*]], %[[C]] : i64
// LOWER: %[[M:.*]] = sea.select %[[LT]], %[[N]], %[[C]] : i64
// LOWER: sea.box.set %{{.*}}[%[[K]]] (%{{.*}}) = 0 to %[[M]] stride 4

!s = !sea.mem<!sea.ptr<64>, i8, keyed>

sea.program @sym {
  %n = sea.nondet "n" [0] : i64
  %i = sea.nondet "i" [1] : i64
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
  %in = sea.icmp ult, %i, %n : i64
  sea.assume %in
  %c4 = sea.const 4 : i64
  %off = sea.mul %i, %c4 : i64
  %q = sea.ptr.add %a, %off : !sea.ptr<64>, i64
  %x = sea.load %s1[%q] : !s -> i8
  %it = sea.trunc %i : i64 to i8
  %ok = sea.icmp eq, %x, %it : i8
  sea.assert %ok
  sea.halt
}

sea.program @sym_bad {
  %n = sea.nondet "n" [0] : i64
  %i = sea.nondet "i" [1] : i64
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
  %in = sea.icmp ule, %i, %n : i64
  sea.assume %in
  %c4 = sea.const 4 : i64
  %off = sea.mul %i, %c4 : i64
  %q = sea.ptr.add %a, %off : !sea.ptr<64>, i64
  %x = sea.load %s1[%q] : !s -> i8
  %it = sea.trunc %i : i64 to i8
  %ok = sea.icmp eq, %x, %it : i8
  sea.assert %ok
  sea.halt
}

sea.program @clamp {
  %n = sea.nondet "n" [0] : i64
  %j = sea.nondet "j" [1] : i64
  %z = sea.const 0 : i8
  %s0 = sea.mem.const %z shadow : !s
  %c0 = sea.const 0 : i64
  %c8 = sea.const 8 : i64
  %b = sea.alloca %c8 align 1 [3] : i64 -> !sea.ptr<64>
  %a = sea.alloca %c0 align 1 [2] : i64 -> !sea.ptr<64>
  %s1 = sea.box.set %s0[%a] (%t) = 0 to %n stride 4 {
    %one = sea.const 1 : i8
    sea.yield %one : i8
  } inplace : !s
  %q = sea.ptr.add %b, %j : !sea.ptr<64>, i64
  %x = sea.load %s1[%q] : !s -> i8
  %ok = sea.icmp eq, %x, %z : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
