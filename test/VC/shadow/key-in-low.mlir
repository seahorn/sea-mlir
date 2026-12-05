// RUN: sea-vc %s --lower --seam --program=wrap 2>&1 | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --seam --program=hit --replay-original 2>&1 | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --seam --program=symwrap --replay-original 2>&1 | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --seam --program=symnowrap 2>&1 | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --seam --program=copy 2>&1 | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --seam --program=copywrap 2>&1 | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --seam --program=copywrapsat --replay-original 2>&1 | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --seam --seam-stats --seam-check --program=wrap 2>&1 | FileCheck %s --check-prefix=RULE
// RUN: sea-vc %s --lower --seam --seam-stats --seam-check --program=symwrap 2>&1 | FileCheck %s --check-prefix=RULE
// RUN: sea-vc %s --lower --seam --seam-stats --seam-check --program=copywrap 2>&1 | FileCheck %s --check-prefix=COPY
// RUN: sea-vc %s --lower --seam --seam-stats --seam-check --replay-original --program=symwrap200 2>&1 | FileCheck %s --check-prefix=WIDE
// RUN: sea-vc %s --lower --seam --seam-shadow-key-copy=0 --program=copywrap 2>&1 | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --program=copywrap 2>&1 | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --seam --seam-stats --program=residue 2>&1 | FileCheck %s --check-prefix=RESIDUE
// RUN: sea-vc %s --lower --seam --seam-check --program=residue 2>&1 | FileCheck %s --check-prefix=CHECKED
// RUN: sea-vc %s --lower --seam --program=residuesat --replay-original 2>&1 | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --seam --seam-stats --program=residueeq 2>&1 | FileCheck %s --check-prefix=RESIDUE
// RUN: sea-vc %s --lower --seam --program=rowwrap 2>&1 | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --seam --seam-stats --seam-check --program=rowwrap 2>&1 | FileCheck %s --check-prefix=RULE
// RUN: sea-vc %s --lower --seam --program=rowwrapsat --replay-original 2>&1 | FileCheck %s --check-prefix=SAT
// The w-bit in-test of shadow.key-in and the source key of shadow.key-copy
// (docs/design/ShadowMemories.md, 3.6) at the corner they must keep: a
// range of a pair-keyed shadow memory that passes offset 2^w - 1 covers
// cells past it (the spare bit), not the object's first cells. A w-bit
// difference alone would put offsets 0 and 1 in [254, 258) at w = 8; the
// borrow test keeps them out. Every sat replays on the input program.
!m8 = !sea.mem<!sea.ptr<8>, i8>

// UNSAT-NOT: seam.premises: assumed accesses={{[1-9]}}
// UNSAT: result: unsat
// SAT-NOT: seam.premises: assumed accesses={{[1-9]}}
// SAT: replay.original: status=assert-failed {{.*}}match=yes
// SAT: result: sat
// RULE: seam.rule.shadow.key-in-low: {{[1-9]}}
// RULE: seam-check: {{.*}} invalid=0
// COPY: seam.rule.shadow.key-copy: {{[1-9]}}
// COPY: seam.rule.shadow.key-in-low: {{[1-9]}}
// COPY: seam-check: {{.*}} invalid=0
// RESIDUE: seam.rule.shadow.key-in-residue: {{[1-9]}}
// RESIDUE: result: unsat
// CHECKED: seam-check: {{.*}} invalid=0
// n = 200 > 2^7: no k < 8 with n <= 2^k, so the w + 2-bit form stays.
// WIDE-NOT: shadow.key-in-low
// WIDE: seam.rule.shadow.key-in: 1
// WIDE: replay.original: status=assert-failed {{.*}}match=yes
// WIDE: result: sat
// WIDE: seam-check: {{.*}} invalid=0
// WIDE-NOT: shadow.key-in-low

// Cells (a, 254) .. (a, 257) hold 7; a read at offset 0 or 1 reads 0.
sea.program @wrap {
  %c16 = sea.const 16 : i8
  %cm2 = sea.const 254 : i8
  %four = sea.const 4 : i8
  %two = sea.const 2 : i8
  %z = sea.const 0 : i8
  %seven = sea.const 7 : i8
  %a = sea.alloca %c16 align 1 [0] : i8 -> !sea.ptr<8>
  %o = sea.nondet "o" [1] : i8
  %lt = sea.icmp ult, %o, %two : i8
  sea.assume %lt
  %S0 = sea.mem.const %z shadow : !m8
  %p = sea.ptr.add %a, %cm2 : !sea.ptr<8>, i8
  %S1 = sea.memset %S0[%p], %seven, %four inplace : !m8
  %q = sea.ptr.add %a, %o : !sea.ptr<8>, i8
  %t = sea.load %S1[%q] : !m8 -> i8
  %ok = sea.icmp eq, %t, %z : i8
  sea.assert %ok
  sea.halt
}

// The same range read at 254 + o, o < 2: 7, not 0.
sea.program @hit {
  %c16 = sea.const 16 : i8
  %cm2 = sea.const 254 : i8
  %four = sea.const 4 : i8
  %two = sea.const 2 : i8
  %z = sea.const 0 : i8
  %seven = sea.const 7 : i8
  %a = sea.alloca %c16 align 1 [0] : i8 -> !sea.ptr<8>
  %o = sea.nondet "o" [1] : i8
  %lt = sea.icmp ult, %o, %two : i8
  sea.assume %lt
  %S0 = sea.mem.const %z shadow : !m8
  %p = sea.ptr.add %a, %cm2 : !sea.ptr<8>, i8
  %S1 = sea.memset %S0[%p], %seven, %four inplace : !m8
  %po = sea.ptr.add %p, %o : !sea.ptr<8>, i8
  %t = sea.load %S1[%po] : !m8 -> i8
  %ok = sea.icmp eq, %t, %z : i8
  sea.assert %ok
  sea.halt
}

// A symbolic start s and a read at s + 1: 7 unless s = 255, where the read
// is at offset 0 and the range at [255, 257).
sea.program @symwrap {
  %c16 = sea.const 16 : i8
  %one = sea.const 1 : i8
  %two = sea.const 2 : i8
  %z = sea.const 0 : i8
  %seven = sea.const 7 : i8
  %a = sea.alloca %c16 align 1 [0] : i8 -> !sea.ptr<8>
  %s = sea.nondet "s" [1] : i8
  %S0 = sea.mem.const %z shadow : !m8
  %p = sea.ptr.add %a, %s : !sea.ptr<8>, i8
  %S1 = sea.memset %S0[%p], %seven, %two inplace : !m8
  %s1 = sea.add %s, %one : i8
  %q = sea.ptr.add %a, %s1 : !sea.ptr<8>, i8
  %t = sea.load %S1[%q] : !m8 -> i8
  %ok = sea.icmp eq, %t, %seven : i8
  sea.assert %ok
  sea.halt
}

// A range of n = 200 cells (no k < w with n <= 2^k): the w + 2-bit form.
// A read at s + 1 is 7 unless s = 255 (offset 0, range [255, 455)).
sea.program @symwrap200 {
  %c16 = sea.const 16 : i8
  %one = sea.const 1 : i8
  %two = sea.const 200 : i8
  %z = sea.const 0 : i8
  %seven = sea.const 7 : i8
  %a = sea.alloca %c16 align 1 [0] : i8 -> !sea.ptr<8>
  %s = sea.nondet "s" [1] : i8
  %S0 = sea.mem.const %z shadow : !m8
  %p = sea.ptr.add %a, %s : !sea.ptr<8>, i8
  %S1 = sea.memset %S0[%p], %seven, %two inplace : !m8
  %s1 = sea.add %s, %one : i8
  %q = sea.ptr.add %a, %s1 : !sea.ptr<8>, i8
  %t = sea.load %S1[%q] : !m8 -> i8
  %ok = sea.icmp eq, %t, %seven : i8
  sea.assert %ok
  sea.halt
}

// The same with s < 200: always 7.
sea.program @symnowrap {
  %c16 = sea.const 16 : i8
  %c200 = sea.const 200 : i8
  %one = sea.const 1 : i8
  %two = sea.const 2 : i8
  %z = sea.const 0 : i8
  %seven = sea.const 7 : i8
  %a = sea.alloca %c16 align 1 [0] : i8 -> !sea.ptr<8>
  %s = sea.nondet "s" [1] : i8
  %lt = sea.icmp ult, %s, %c200 : i8
  sea.assume %lt
  %S0 = sea.mem.const %z shadow : !m8
  %p = sea.ptr.add %a, %s : !sea.ptr<8>, i8
  %S1 = sea.memset %S0[%p], %seven, %two inplace : !m8
  %s1 = sea.add %s, %one : i8
  %q = sea.ptr.add %a, %s1 : !sea.ptr<8>, i8
  %t = sea.load %S1[%q] : !m8 -> i8
  %ok = sea.icmp eq, %t, %seven : i8
  sea.assert %ok
  sea.halt
}

// A copy of b's cells [s, s + 4) to a's [s, s + 4) (another memory), b's
// cells [s, s + 4) set to 7 first, s < 200; a read of a at s + o, o < 4:
// always 7.
sea.program @copy {
  %c16 = sea.const 16 : i8
  %c200 = sea.const 200 : i8
  %four = sea.const 4 : i8
  %z = sea.const 0 : i8
  %seven = sea.const 7 : i8
  %a = sea.alloca %c16 align 1 [0] : i8 -> !sea.ptr<8>
  %b = sea.alloca %c16 align 1 [1] : i8 -> !sea.ptr<8>
  %s = sea.nondet "s" [2] : i8
  %o = sea.nondet "o" [3] : i8
  %lt = sea.icmp ult, %o, %four : i8
  sea.assume %lt
  %slt = sea.icmp ult, %s, %c200 : i8
  sea.assume %slt
  %A0 = sea.mem.const %z shadow : !m8
  %B0 = sea.mem.const %z shadow : !m8
  %pb = sea.ptr.add %b, %s : !sea.ptr<8>, i8
  %B1 = sea.memset %B0[%pb], %seven, %four inplace : !m8
  %pa = sea.ptr.add %a, %s : !sea.ptr<8>, i8
  %A1 = sea.memmove %A0[%pa], %B1[%pb], %four inplace : !m8
  %so = sea.add %s, %o : i8
  %q = sea.ptr.add %a, %so : !sea.ptr<8>, i8
  %t = sea.load %A1[%q] : !m8 -> i8
  %ok = sea.icmp eq, %t, %seven : i8
  sea.assert %ok
  sea.halt
}

// b's cells [0, 4) hold 9 and [252, 256) hold 7; a copy of b's cells
// [254, 258) to a's [0, 4) copies 7, 7 and the two cells past offset 255,
// which hold 0: a read of a at o < 4 never reads 9 (a w-bit source key
// would read b's cells 0 and 1). The read at o = 2 is not 7 (CPSAT).
sea.program @copywrap {
  %c16 = sea.const 16 : i8
  %c252 = sea.const 252 : i8
  %c254 = sea.const 254 : i8
  %four = sea.const 4 : i8
  %z = sea.const 0 : i8
  %seven = sea.const 7 : i8
  %nine = sea.const 9 : i8
  %a = sea.alloca %c16 align 1 [0] : i8 -> !sea.ptr<8>
  %b = sea.alloca %c16 align 1 [1] : i8 -> !sea.ptr<8>
  %o = sea.nondet "o" [2] : i8
  %lt = sea.icmp ult, %o, %four : i8
  sea.assume %lt
  %A0 = sea.mem.const %z shadow : !m8
  %B0 = sea.mem.const %z shadow : !m8
  %B1 = sea.memset %B0[%b], %nine, %four inplace : !m8
  %p252 = sea.ptr.add %b, %c252 : !sea.ptr<8>, i8
  %B2 = sea.memset %B1[%p252], %seven, %four inplace : !m8
  %p254 = sea.ptr.add %b, %c254 : !sea.ptr<8>, i8
  %A1 = sea.memmove %A0[%a], %B2[%p254], %four inplace : !m8
  %q = sea.ptr.add %a, %o : !sea.ptr<8>, i8
  %t = sea.load %A1[%q] : !m8 -> i8
  %ok = sea.icmp ne, %t, %nine : i8
  sea.assert %ok
  sea.halt
}

// The same, asserting 7: o = 2 reads 0.
sea.program @copywrapsat {
  %c16 = sea.const 16 : i8
  %c252 = sea.const 252 : i8
  %c254 = sea.const 254 : i8
  %four = sea.const 4 : i8
  %z = sea.const 0 : i8
  %seven = sea.const 7 : i8
  %nine = sea.const 9 : i8
  %a = sea.alloca %c16 align 1 [0] : i8 -> !sea.ptr<8>
  %b = sea.alloca %c16 align 1 [1] : i8 -> !sea.ptr<8>
  %o = sea.nondet "o" [2] : i8
  %lt = sea.icmp ult, %o, %four : i8
  sea.assume %lt
  %A0 = sea.mem.const %z shadow : !m8
  %B0 = sea.mem.const %z shadow : !m8
  %B1 = sea.memset %B0[%b], %nine, %four inplace : !m8
  %p252 = sea.ptr.add %b, %c252 : !sea.ptr<8>, i8
  %B2 = sea.memset %B1[%p252], %seven, %four inplace : !m8
  %p254 = sea.ptr.add %b, %c254 : !sea.ptr<8>, i8
  %A1 = sea.memmove %A0[%a], %B2[%p254], %four inplace : !m8
  %q = sea.ptr.add %a, %o : !sea.ptr<8>, i8
  %t = sea.load %A1[%q] : !m8 -> i8
  %ok = sea.icmp eq, %t, %seven : i8
  sea.assert %ok
  sea.halt
}

// Runs of 4 cells at 32 j and a read at 32 i + 5: the low 5 bits of the
// two offsets differ by 5 >= 4, so the in-test is false whatever i and j
// are (shadow.key-in-residue); the read is 0.
sea.program @residue {
  %c64 = sea.const 64 : i8
  %c32 = sea.const 32 : i8
  %five = sea.const 5 : i8
  %four = sea.const 4 : i8
  %z = sea.const 0 : i8
  %seven = sea.const 7 : i8
  %a = sea.alloca %c64 align 1 [0] : i8 -> !sea.ptr<8>
  %i = sea.nondet "i" [1] : i8
  %j = sea.nondet "j" [2] : i8
  %S0 = sea.mem.const %z shadow : !m8
  %oj = sea.mul %j, %c32 : i8
  %pj = sea.ptr.add %a, %oj : !sea.ptr<8>, i8
  %S1 = sea.memset %S0[%pj], %seven, %four inplace : !m8
  %oi = sea.mul %i, %c32 : i8
  %oi5 = sea.add %oi, %five : i8
  %q = sea.ptr.add %a, %oi5 : !sea.ptr<8>, i8
  %t = sea.load %S1[%q] : !m8 -> i8
  %ok = sea.icmp eq, %t, %z : i8
  sea.assert %ok
  sea.halt
}

// The same read at 32 i + 2: in the run when i = j.
sea.program @residuesat {
  %c64 = sea.const 64 : i8
  %c32 = sea.const 32 : i8
  %two = sea.const 2 : i8
  %four = sea.const 4 : i8
  %z = sea.const 0 : i8
  %seven = sea.const 7 : i8
  %a = sea.alloca %c64 align 1 [0] : i8 -> !sea.ptr<8>
  %i = sea.nondet "i" [1] : i8
  %j = sea.nondet "j" [2] : i8
  %S0 = sea.mem.const %z shadow : !m8
  %oj = sea.mul %j, %c32 : i8
  %pj = sea.ptr.add %a, %oj : !sea.ptr<8>, i8
  %S1 = sea.memset %S0[%pj], %seven, %four inplace : !m8
  %oi = sea.mul %i, %c32 : i8
  %oi2 = sea.add %oi, %two : i8
  %q = sea.ptr.add %a, %oi2 : !sea.ptr<8>, i8
  %t = sea.load %S1[%q] : !m8 -> i8
  %ok = sea.icmp eq, %t, %z : i8
  sea.assert %ok
  sea.halt
}

// The residue equal to n: a read at 32 i + 4 against runs of 4 cells at
// 32 j (4 >= 4: out; shadow.key-in-residue, unsat).
sea.program @residueeq {
  %c64 = sea.const 64 : i8
  %c32 = sea.const 32 : i8
  %k = sea.const 4 : i8
  %four = sea.const 4 : i8
  %z = sea.const 0 : i8
  %seven = sea.const 7 : i8
  %a = sea.alloca %c64 align 1 [0] : i8 -> !sea.ptr<8>
  %i = sea.nondet "i" [1] : i8
  %j = sea.nondet "j" [2] : i8
  %S0 = sea.mem.const %z shadow : !m8
  %oj = sea.mul %j, %c32 : i8
  %pj = sea.ptr.add %a, %oj : !sea.ptr<8>, i8
  %S1 = sea.memset %S0[%pj], %seven, %four inplace : !m8
  %oi = sea.mul %i, %c32 : i8
  %oik = sea.add %oi, %k : i8
  %q = sea.ptr.add %a, %oik : !sea.ptr<8>, i8
  %t = sea.load %S1[%q] : !m8 -> i8
  %ok = sea.icmp eq, %t, %z : i8
  sea.assert %ok
  sea.halt
}

// Runs of 4 cells at 32 j + 29: 29 + 4 > 32, so the run is not inside an
// aligned row and at j = 7 it covers (a, 253) .. (a, 256). No run covers
// offset 0, but its w-bit difference to 253 is 3 < 4: the borrow must stay
// to keep it out (unsat; dropping it at c + n = 2^m + 1 is sat).
sea.program @rowwrap {
  %c64 = sea.const 64 : i8
  %c32 = sea.const 32 : i8
  %c29 = sea.const 29 : i8
  %four = sea.const 4 : i8
  %z = sea.const 0 : i8
  %seven = sea.const 7 : i8
  %a = sea.alloca %c64 align 1 [0] : i8 -> !sea.ptr<8>
  %j = sea.nondet "j" [2] : i8
  %S0 = sea.mem.const %z shadow : !m8
  %oj = sea.mul %j, %c32 : i8
  %oj29 = sea.add %oj, %c29 : i8
  %pj = sea.ptr.add %a, %oj29 : !sea.ptr<8>, i8
  %S1 = sea.memset %S0[%pj], %seven, %four inplace : !m8
  %t = sea.load %S1[%a] : !m8 -> i8
  %ok = sea.icmp eq, %t, %z : i8
  sea.assert %ok
  sea.halt
}

// The same runs and a read at 32 i + 30: in the run when i = j.
sea.program @rowwrapsat {
  %c64 = sea.const 64 : i8
  %c32 = sea.const 32 : i8
  %c29 = sea.const 29 : i8
  %k = sea.const 30 : i8
  %four = sea.const 4 : i8
  %z = sea.const 0 : i8
  %seven = sea.const 7 : i8
  %a = sea.alloca %c64 align 1 [0] : i8 -> !sea.ptr<8>
  %i = sea.nondet "i" [1] : i8
  %j = sea.nondet "j" [2] : i8
  %S0 = sea.mem.const %z shadow : !m8
  %oj = sea.mul %j, %c32 : i8
  %oj29 = sea.add %oj, %c29 : i8
  %pj = sea.ptr.add %a, %oj29 : !sea.ptr<8>, i8
  %S1 = sea.memset %S0[%pj], %seven, %four inplace : !m8
  %oi = sea.mul %i, %c32 : i8
  %oik = sea.add %oi, %k : i8
  %q = sea.ptr.add %a, %oik : !sea.ptr<8>, i8
  %t = sea.load %S1[%q] : !m8 -> i8
  %ok = sea.icmp eq, %t, %z : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
