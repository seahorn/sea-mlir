// RUN: sea-opt %s | sea-opt | FileCheck %s --check-prefix=PARSE
// RUN: sea-vc %s --lower --program=pair --replay-original 2>&1 | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --seam --program=pair --replay-original 2>&1 | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --seam --place-slots=none --program=pair --replay-original 2>&1 | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --mem=lambda --program=pair --replay-original 2>&1 | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --program=pairkeep 2>&1 | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --seam --program=pairkeep 2>&1 | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --mem=lambda --program=pairkeep 2>&1 | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --program=perobj --replay-original 2>&1 | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --seam --program=perobj --replay-original 2>&1 | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --mem=lambda --program=perobj --replay-original 2>&1 | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --seam --program=perobjkeep 2>&1 | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --program=addr --replay-original 2>&1 | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --seam --program=addr --replay-original 2>&1 | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --mem=lambda --program=addr --replay-original 2>&1 | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --seam --program=addrkeep 2>&1 | FileCheck %s --check-prefix=UNSAT
// RUN: sea-opt %s --sea-lower-shadow | FileCheck %s --check-prefix=LOWER
// RUN: not sea-opt %s --sea-place-static 2>&1 | FileCheck %s --check-prefix=PLACE
// RUN: sea-vc %s --lower --seam --ackermannize=off --check-inb --program=pair 2>&1 | FileCheck %s --check-prefix=INB
// An arbitrary shadow memory (`sea.mem.nondet ... shadow`,
// docs/design/ShadowMemories.md, section 11): every key, in or out of its
// object, holds an arbitrary cell; its accesses are no program accesses (no
// A-INB, no --check-inb check). A sat replays on the input program
// (--replay-original match=yes) in every encoding.
!m = !sea.mem<!sea.ptr<64>, i8>
!ma = !sea.mem<!sea.addr<64>, i8>

// PARSE: sea.mem.nondet "tags" [2] shadow : !sea.mem<!sea.ptr<64>, i8>
// PARSE: sea.mem.nondet "flags" [2] ctx [3] shadow : !sea.mem<!sea.addr<64>, i8>

// SAT-NOT: seam.premises: assumed accesses={{[1-9]}}
// SAT-NOT: assume.a-{{[a-z]+}}: seam={{[1-9]}}
// SAT: replay.original: status=assert-failed {{.*}}match=yes
// SAT: result: sat
// UNSAT-NOT: seam.premises: assumed accesses={{[1-9]}}
// UNSAT: result: unsat
// LOWER-LABEL: sea.program @pair
// LOWER: sea.mem.nondet "tags" [2] shadow : !sea.mem<!sea.key<64>, i8>
// LOWER-LABEL: sea.program @perobj
// LOWER: sea.mem.nondet "tags" [2] shadow {sea.shadow_per_object} : !sea.mem<!sea.ptr<64>, i8>
// Placement without sea-lower-shadow would key it by address: refused.
// PLACE: a pointer-indexed shadow memory not lowered by sea-lower-shadow{{.*}}[place.shadow-unlowered]
// INB: check-inb: checks=0 static=0
// INB: result: unsat

// Pair keys: a cell past the end of a, a cell of null and a cell in a hold
// arbitrary values (no bounds, null or liveness check); one store at a + 1.
sea.program @pair {
  %c1 = sea.const 1 : i64
  %c4 = sea.const 4 : i64
  %c9 = sea.const 9 : i64
  %v = sea.const 5 : i8
  %a = sea.alloca %c4 align 1 [0] : i64 -> !sea.ptr<64>
  %a1 = sea.ptr.add %a, %c1 : !sea.ptr<64>, i64
  %a9 = sea.ptr.add %a, %c9 : !sea.ptr<64>, i64
  %n = sea.ptr.null : !sea.ptr<64>
  %n3 = sea.ptr.add %n, %c1 : !sea.ptr<64>, i64
  %S0 = sea.mem.nondet "tags" [2] shadow : !m
  %S1 = sea.store %S0[%a1], %v inplace : !m, i8
  %x = sea.load %S1[%a9] : !m -> i8
  %y = sea.load %S1[%n3] : !m -> i8
  %z = sea.load %S1[%a] : !m -> i8
  %xy = sea.add %x, %y : i8
  %xyz = sea.add %xy, %z : i8
  %c7 = sea.const 7 : i8
  %ok = sea.icmp ne, %xyz, %c7 : i8
  sea.assert %ok
  sea.halt
}

// The written cell holds what was written; the claim holds.
sea.program @pairkeep {
  %c1 = sea.const 1 : i64
  %c4 = sea.const 4 : i64
  %c9 = sea.const 9 : i64
  %v = sea.const 5 : i8
  %a = sea.alloca %c4 align 1 [0] : i64 -> !sea.ptr<64>
  %a1 = sea.ptr.add %a, %c1 : !sea.ptr<64>, i64
  %a9 = sea.ptr.add %a, %c9 : !sea.ptr<64>, i64
  %S0 = sea.mem.nondet "tags" [2] shadow : !m
  %S1 = sea.store %S0[%a1], %v inplace : !m, i8
  %S2 = sea.store %S1[%a9], %v inplace : !m, i8
  %x = sea.load %S2[%a1] : !m -> i8
  %ok = sea.icmp eq, %x, %v : i8
  sea.assert %ok
  sea.halt
}

// The per-object form (single-cell accesses at sea.ptr.base): two objects'
// cells are independent and arbitrary.
sea.program @perobj {
  %c4 = sea.const 4 : i64
  %a = sea.alloca %c4 align 1 [0] : i64 -> !sea.ptr<64>
  %b = sea.alloca %c4 align 1 [1] : i64 -> !sea.ptr<64>
  %ab = sea.ptr.base %a : !sea.ptr<64>
  %bb = sea.ptr.base %b : !sea.ptr<64>
  %S0 = sea.mem.nondet "tags" [2] shadow : !m
  %x = sea.load %S0[%ab] : !m -> i8
  %y = sea.load %S0[%bb] : !m -> i8
  %ok = sea.icmp eq, %x, %y : i8
  sea.assert %ok
  sea.halt
}

sea.program @perobjkeep {
  %c4 = sea.const 4 : i64
  %v = sea.const 3 : i8
  %a = sea.alloca %c4 align 1 [0] : i64 -> !sea.ptr<64>
  %b = sea.alloca %c4 align 1 [1] : i64 -> !sea.ptr<64>
  %ab = sea.ptr.base %a : !sea.ptr<64>
  %bb = sea.ptr.base %b : !sea.ptr<64>
  %S0 = sea.mem.nondet "tags" [2] shadow : !m
  %S1 = sea.store %S0[%ab], %v inplace : !m, i8
  %y = sea.load %S1[%bb] : !m -> i8
  %S2 = sea.store %S1[%bb], %y inplace : !m, i8
  %x = sea.load %S2[%ab] : !m -> i8
  %ok = sea.icmp eq, %x, %v : i8
  sea.assert %ok
  sea.halt
}

// Address-indexed: a total map over integers.
sea.program @addr {
  %k = sea.nondet "k" [1] : i64
  %p = sea.addr.from_int %k : i64 to !sea.addr<64>
  %S0 = sea.mem.nondet "flags" [2] ctx [3] shadow : !ma
  %x = sea.load %S0[%p] : !ma -> i8
  %c7 = sea.const 7 : i8
  %ok = sea.icmp ne, %x, %c7 : i8
  sea.assert %ok
  sea.halt
}

sea.program @addrkeep {
  %k = sea.nondet "k" [1] : i64
  %c1 = sea.const 1 : i64
  %k1 = sea.add %k, %c1 : i64
  %p = sea.addr.from_int %k : i64 to !sea.addr<64>
  %q = sea.addr.from_int %k1 : i64 to !sea.addr<64>
  %v = sea.const 9 : i8
  %S0 = sea.mem.nondet "flags" [2] shadow : !ma
  %S1 = sea.store %S0[%p], %v inplace : !ma, i8
  %y = sea.load %S1[%q] : !ma -> i8
  %x = sea.load %S1[%p] : !ma -> i8
  %ok = sea.icmp eq, %x, %v : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
