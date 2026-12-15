// RUN: sea-vc %s --lower --seam --seam-stats --seam-check --program=nest 2>&1 | FileCheck %s --check-prefixes=NEST,UNSAT,CHECKED
// RUN: sea-vc %s --lower --seam --seam-check --replay-original --program=nestsat 2>&1 | FileCheck %s --check-prefixes=SAT,CHECKED
// RUN: sea-vc %s --lower --seam --seam-stats --seam-check --program=nestbase 2>&1 | FileCheck %s --check-prefixes=NEST,UNSAT,CHECKED
// RUN: sea-vc %s --lower --seam --seam-check --replay-original --program=nestbasesat 2>&1 | FileCheck %s --check-prefixes=SAT,CHECKED
// RUN: sea-vc %s --lower --seam --smt2 --program=nest | FileCheck %s --check-prefix=QUERY
// RUN: sea-vc %s --lower --seam --seam-stats --seam-check --program=nestindex 2>&1 | FileCheck %s --check-prefixes=NESTADD,UNSAT,CHECKED
// RUN: sea-vc %s --lower --seam --smt2 --program=nestindex | FileCheck %s --check-prefix=QUERY
// RUN: sea-vc %s --lower --seam --seam-stats --seam-check --program=stride 2>&1 | FileCheck %s --check-prefixes=STRIDE,UNSAT,CHECKED
// RUN: sea-vc %s --lower --seam --seam-stats --seam-check --program=copyrow 2>&1 | FileCheck %s --check-prefixes=SAME,UNSAT,CHECKED
// RUN: sea-vc %s --lower --seam --seam-check --replay-original --program=copyrowsat 2>&1 | FileCheck %s --check-prefixes=SAT,CHECKED
// RUN: sea-vc %s --lower --seam --seam-stats --seam-check --program=copyrow2 2>&1 | FileCheck %s --check-prefixes=COPY,UNSAT,CHECKED
// RUN: sea-vc %s --lower --seam --seam-stats --seam-check --replay-original --program=copyrow2sat 2>&1 | FileCheck %s --check-prefixes=COPY,SAT,CHECKED
// RUN: sea-vc %s --lower --seam --seam-stats --seam-check --replay-original --program=copywrapsat 2>&1 | FileCheck %s --check-prefixes=COPY,SAT,CHECKED
// RUN: sea-vc %s --lower --seam --seam-stats --seam-check --program=copyfree 2>&1 | FileCheck %s --check-prefixes=COPY,UNSAT,CHECKED
// RUN: sea-vc %s --lower --seam --seam-stats --seam-check --program=copynum 2>&1 | FileCheck %s --check-prefixes=COPY,UNSAT,CHECKED
// RUN: sea-vc %s --lower --seam --seam-stats --seam-check --replay-original --program=copynumsat 2>&1 | FileCheck %s --check-prefixes=COPY,SAT,CHECKED
// RUN: sea-vc %s --lower --seam --seam-stats --seam-check --program=copyleft 2>&1 | FileCheck %s --check-prefixes=COPY,UNSAT,CHECKED
// RUN: sea-vc %s --lower --seam --seam-stats --seam-check --replay-original --program=copyleftsat 2>&1 | FileCheck %s --check-prefixes=COPY,SAT,CHECKED
// RUN: sea-vc %s --lower --seam --seam-check --replay-original --program=mixedstride 2>&1 | FileCheck %s --check-prefixes=SAT,CHECKED
// RUN: sea-vc %s --lower --seam --seam-cancel-neg=0 --seam-check --program=keyoff 2>&1 | FileCheck %s --check-prefixes=UNSAT,CHECKED
// RUN: sea-vc %s --lower --seam --smt2 --program=copyrow | FileCheck %s --check-prefix=CQUERY
// RUN: sea-vc %s --lower --seam --smt2 --program=copyrow2 | FileCheck %s --check-prefix=CQUERY
// RUN: sea-vc %s --lower --seam --seam-cancel-neg=0 --program=nest 2>&1 | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --seam --seam-shadow-key-copy=0 --program=copyrow 2>&1 | FileCheck %s --check-prefix=UNSAT
// Exact cancellations in pair keys (docs/design/ShadowMemories.md, 3.6).
// A pointer (a + r) + i, an add over a row pointer, has the fat-pointer
// base p + (0 - off(p)) with off(p) = r + i one sum: add.cancel-neg-sum /
// ptrindex.cancel-neg-sum cancel it against p's flat summands, so the key
// is a pair key of a and its in-test compares w-bit offsets (no 2w + 1-bit
// key compare). A read at X through a copy from source offset S to Y has
// the source offset S + (X - Y): X when S = Y, else S + zext(t) for
// X - Y = zext(r + t) - zext(r) (shadow.key-copy-diff; exact in the copy's
// hit). Every firing is checked, every sat replays on the input program.
!m = !sea.mem<!sea.ptr<16>, i8>

// NEST: seam.rule.ptrindex.cancel-neg-sum: {{[1-9]}}
// NEST: seam.rule.shadow.key-in-low: {{[1-9]}}
// NESTADD: seam.rule.add.cancel-neg-sum: {{[1-9]}}
// NESTADD: seam.rule.shadow.key-in-low: {{[1-9]}}
// STRIDE: seam.rule.ptrindex.cancel-neg-sum: 1
// SAME-NOT: key-copy-diff
// SAME: seam.rule.shadow.key-copy: {{[1-9]}}
// SAME-NOT: key-copy-diff
// COPY: seam.rule.shadow.key-copy: {{[1-9]}}
// COPY: seam.rule.shadow.key-copy-diff: {{[1-9]}}
// UNSAT-NOT: seam.premises: assumed accesses={{[1-9]}}
// UNSAT: result: unsat
// SAT-NOT: seam.premises: assumed accesses={{[1-9]}}
// SAT: replay.original: status=assert-failed {{.*}}match=yes
// SAT: result: sat
// CHECKED: seam-check: {{.*}} invalid=0
// A 2w + 1-bit (33-bit) key compare or a w + 2-bit one is left: none.
// QUERY-NOT: (_ BitVec 33)
// QUERY-NOT: zero_extend
// QUERY: (check-sat)
// The source offset is X or S + zext(i), no difference of zero extensions.
// CQUERY-NOT: (bvsub ((_ zero_extend 1)
// CQUERY: (check-sat)

// Cells (a + r) + [8, 12) hold 7; a read at (a + r) + 8 + i, i < 4: 7.
sea.program @nest {
  %z = sea.const 0 : i8
  %seven = sea.const 7 : i8
  %size = sea.const 4096 : i16
  %four = sea.const 4 : i16
  %c8 = sea.const 8 : i16
  %c64 = sea.const 64 : i16
  %a = sea.alloca %size align 1 [0] : i16 -> !sea.ptr<16>
  %b = sea.nondet "row" [1] : i16
  %lt = sea.icmp ult, %b, %c64 : i16
  sea.assume %lt
  %r = sea.mul %b, %c64 : i16
  %d = sea.ptr.add %a, %r : !sea.ptr<16>, i16
  %S0 = sea.mem.const %z shadow : !m
  %p = sea.ptr.add %d, %c8 : !sea.ptr<16>, i16
  %S1 = sea.memset %S0[%p], %seven, %four inplace : !m
  %i = sea.nondet "i" [2] : i16
  %ilt = sea.icmp ult, %i, %four : i16
  sea.assume %ilt
  %i8 = sea.add %i, %c8 : i16
  %q = sea.ptr.add %d, %i8 : !sea.ptr<16>, i16
  %t = sea.load %S1[%q] : !m -> i8
  %ok = sea.icmp eq, %t, %seven : i8
  sea.assert %ok
  sea.halt
}

// The same read at (a + r) + 7 + i: i = 0 reads cell 7, which holds 0.
sea.program @nestsat {
  %z = sea.const 0 : i8
  %seven = sea.const 7 : i8
  %size = sea.const 4096 : i16
  %four = sea.const 4 : i16
  %c7 = sea.const 7 : i16
  %c8 = sea.const 8 : i16
  %c64 = sea.const 64 : i16
  %a = sea.alloca %size align 1 [0] : i16 -> !sea.ptr<16>
  %b = sea.nondet "row" [1] : i16
  %lt = sea.icmp ult, %b, %c64 : i16
  sea.assume %lt
  %r = sea.mul %b, %c64 : i16
  %d = sea.ptr.add %a, %r : !sea.ptr<16>, i16
  %S0 = sea.mem.const %z shadow : !m
  %p = sea.ptr.add %d, %c8 : !sea.ptr<16>, i16
  %S1 = sea.memset %S0[%p], %seven, %four inplace : !m
  %i = sea.nondet "i" [2] : i16
  %ilt = sea.icmp ult, %i, %four : i16
  sea.assume %ilt
  %i7 = sea.add %i, %c7 : i16
  %q = sea.ptr.add %d, %i7 : !sea.ptr<16>, i16
  %t = sea.load %S1[%q] : !m -> i8
  %ok = sea.icmp eq, %t, %seven : i8
  sea.assert %ok
  sea.halt
}

// A run at the object's base a, [0, 64), and a read at (a + r) + i,
// r = 64 b, b < 64, i < 64: in the run only for b = 0; assert it.
sea.program @nestbase {
  %z = sea.const 0 : i8
  %seven = sea.const 7 : i8
  %size = sea.const 4096 : i16
  %c0 = sea.const 0 : i16
  %c64 = sea.const 64 : i16
  %a = sea.alloca %size align 1 [0] : i16 -> !sea.ptr<16>
  %S0 = sea.mem.const %z shadow : !m
  %S1 = sea.memset %S0[%a], %seven, %c64 inplace : !m
  %b = sea.nondet "row" [1] : i16
  %lt = sea.icmp ult, %b, %c64 : i16
  sea.assume %lt
  %r = sea.mul %b, %c64 : i16
  %d = sea.ptr.add %a, %r : !sea.ptr<16>, i16
  %i = sea.nondet "i" [2] : i16
  %ilt = sea.icmp ult, %i, %c64 : i16
  sea.assume %ilt
  %q = sea.ptr.add %d, %i : !sea.ptr<16>, i16
  %t = sea.load %S1[%q] : !m -> i8
  %is7 = sea.icmp eq, %t, %seven : i8
  %b0 = sea.icmp eq, %b, %c0 : i16
  %ok = sea.icmp eq, %is7, %b0 : i1
  sea.assert %ok
  sea.halt
}

// The same asserting 7: b = 1 reads 0.
sea.program @nestbasesat {
  %z = sea.const 0 : i8
  %seven = sea.const 7 : i8
  %size = sea.const 4096 : i16
  %c64 = sea.const 64 : i16
  %a = sea.alloca %size align 1 [0] : i16 -> !sea.ptr<16>
  %S0 = sea.mem.const %z shadow : !m
  %S1 = sea.memset %S0[%a], %seven, %c64 inplace : !m
  %b = sea.nondet "row" [1] : i16
  %lt = sea.icmp ult, %b, %c64 : i16
  sea.assume %lt
  %r = sea.mul %b, %c64 : i16
  %d = sea.ptr.add %a, %r : !sea.ptr<16>, i16
  %i = sea.nondet "i" [2] : i16
  %ilt = sea.icmp ult, %i, %c64 : i16
  sea.assume %ilt
  %q = sea.ptr.add %d, %i : !sea.ptr<16>, i16
  %t = sea.load %S1[%q] : !m -> i8
  %ok = sea.icmp eq, %t, %seven : i8
  sea.assert %ok
  sea.halt
}

// s's cells r + [0, 4) hold 7, copied to t's r + [0, 4) (another memory);
// a read of t at r + i, i < 4: 7.
sea.program @copyrow {
  %z = sea.const 0 : i8
  %seven = sea.const 7 : i8
  %size = sea.const 4096 : i16
  %four = sea.const 4 : i16
  %c64 = sea.const 64 : i16
  %s = sea.alloca %size align 1 [0] : i16 -> !sea.ptr<16>
  %t = sea.alloca %size align 1 [1] : i16 -> !sea.ptr<16>
  %b = sea.nondet "row" [2] : i16
  %lt = sea.icmp ult, %b, %c64 : i16
  sea.assume %lt
  %r = sea.mul %b, %c64 : i16
  %S0 = sea.mem.const %z shadow : !m
  %T0 = sea.mem.const %z shadow : !m
  %ps = sea.ptr.add %s, %r : !sea.ptr<16>, i16
  %S1 = sea.memset %S0[%ps], %seven, %four inplace : !m
  %pt = sea.ptr.add %t, %r : !sea.ptr<16>, i16
  %T1 = sea.memmove %T0[%pt], %S1[%ps], %four inplace : !m
  %i = sea.nondet "i" [3] : i16
  %ilt = sea.icmp ult, %i, %four : i16
  sea.assume %ilt
  %ri = sea.add %r, %i : i16
  %q = sea.ptr.add %t, %ri : !sea.ptr<16>, i16
  %v = sea.load %T1[%q] : !m -> i8
  %ok = sea.icmp eq, %v, %seven : i8
  sea.assert %ok
  sea.halt
}

// s's cells r + [1, 5) hold 7; the copy of s's r + [0, 4): i = 0 reads 0.
sea.program @copyrowsat {
  %z = sea.const 0 : i8
  %seven = sea.const 7 : i8
  %size = sea.const 4096 : i16
  %one = sea.const 1 : i16
  %four = sea.const 4 : i16
  %c64 = sea.const 64 : i16
  %s = sea.alloca %size align 1 [0] : i16 -> !sea.ptr<16>
  %t = sea.alloca %size align 1 [1] : i16 -> !sea.ptr<16>
  %b = sea.nondet "row" [2] : i16
  %lt = sea.icmp ult, %b, %c64 : i16
  sea.assume %lt
  %r = sea.mul %b, %c64 : i16
  %S0 = sea.mem.const %z shadow : !m
  %T0 = sea.mem.const %z shadow : !m
  %ps = sea.ptr.add %s, %r : !sea.ptr<16>, i16
  %ps1 = sea.ptr.add %ps, %one : !sea.ptr<16>, i16
  %S1 = sea.memset %S0[%ps1], %seven, %four inplace : !m
  %pt = sea.ptr.add %t, %r : !sea.ptr<16>, i16
  %T1 = sea.memmove %T0[%pt], %S1[%ps], %four inplace : !m
  %i = sea.nondet "i" [3] : i16
  %ilt = sea.icmp ult, %i, %four : i16
  sea.assume %ilt
  %ri = sea.add %r, %i : i16
  %q = sea.ptr.add %t, %ri : !sea.ptr<16>, i16
  %v = sea.load %T1[%q] : !m -> i8
  %ok = sea.icmp eq, %v, %seven : i8
  sea.assert %ok
  sea.halt
}

// A copy at a symbolic destination start r (any 16-bit value) and a read
// at r + i, i < 4: where r + i wraps at 16 bits the read is no hit (the
// key offset passes 2^16 - 1 in the spare bit); s's cells [0, 4) hold 7,
// t's cells are 0 elsewhere: r = 2^16 - 1, i = 1 reads t's offset 0.
sea.program @copywrapsat {
  %z = sea.const 0 : i8
  %seven = sea.const 7 : i8
  %size = sea.const 4096 : i16
  %four = sea.const 4 : i16
  %s = sea.alloca %size align 1 [0] : i16 -> !sea.ptr<16>
  %t = sea.alloca %size align 1 [1] : i16 -> !sea.ptr<16>
  %r = sea.nondet "r" [2] : i16
  %S0 = sea.mem.const %z shadow : !m
  %T0 = sea.mem.const %z shadow : !m
  %S1 = sea.memset %S0[%s], %seven, %four inplace : !m
  %pt = sea.ptr.add %t, %r : !sea.ptr<16>, i16
  %T1 = sea.memmove %T0[%pt], %S1[%s], %four inplace : !m
  %i = sea.nondet "i" [3] : i16
  %ilt = sea.icmp ult, %i, %four : i16
  sea.assume %ilt
  %ri = sea.add %r, %i : i16
  %q = sea.ptr.add %t, %ri : !sea.ptr<16>, i16
  %v = sea.load %T1[%q] : !m -> i8
  %ok = sea.icmp eq, %v, %seven : i8
  sea.assert %ok
  sea.halt
}

// s's cells r + [0, 4) hold 7, copied to t's r2 + [0, 4); a read of t at
// r2 + 1 + i, i < 3: 7. The source offset of the read is r + i + 1.
sea.program @copyrow2 {
  %z = sea.const 0 : i8
  %seven = sea.const 7 : i8
  %size = sea.const 4096 : i16
  %four = sea.const 4 : i16
  %c64 = sea.const 64 : i16
  %s = sea.alloca %size align 1 [0] : i16 -> !sea.ptr<16>
  %t = sea.alloca %size align 1 [1] : i16 -> !sea.ptr<16>
  %b = sea.nondet "row" [2] : i16
  %lt = sea.icmp ult, %b, %c64 : i16
  sea.assume %lt
  %r = sea.mul %b, %c64 : i16
  %b2 = sea.nondet "row2" [4] : i16
  %lt2 = sea.icmp ult, %b2, %c64 : i16
  sea.assume %lt2
  %r2 = sea.mul %b2, %c64 : i16
  %S0 = sea.mem.const %z shadow : !m
  %T0 = sea.mem.const %z shadow : !m
  %ps = sea.ptr.add %s, %r : !sea.ptr<16>, i16
  %S1 = sea.memset %S0[%ps], %seven, %four inplace : !m
  %pt = sea.ptr.add %t, %r2 : !sea.ptr<16>, i16
  %T1 = sea.memmove %T0[%pt], %S1[%ps], %four inplace : !m
  %i = sea.nondet "i" [3] : i16
  %three = sea.const 3 : i16
  %one = sea.const 1 : i16
  %ilt = sea.icmp ult, %i, %three : i16
  sea.assume %ilt
  %i1 = sea.add %i, %one : i16
  %ri = sea.add %r2, %i1 : i16
  %q = sea.ptr.add %t, %ri : !sea.ptr<16>, i16
  %v = sea.load %T1[%q] : !m -> i8
  %ok = sea.icmp eq, %v, %seven : i8
  sea.assert %ok
  sea.halt
}

// The same with s's cells r + [0, 3) set: i = 3 reads 0.
sea.program @copyrow2sat {
  %z = sea.const 0 : i8
  %seven = sea.const 7 : i8
  %size = sea.const 4096 : i16
  %three = sea.const 3 : i16
  %four = sea.const 4 : i16
  %c64 = sea.const 64 : i16
  %s = sea.alloca %size align 1 [0] : i16 -> !sea.ptr<16>
  %t = sea.alloca %size align 1 [1] : i16 -> !sea.ptr<16>
  %b = sea.nondet "row" [2] : i16
  %lt = sea.icmp ult, %b, %c64 : i16
  sea.assume %lt
  %r = sea.mul %b, %c64 : i16
  %b2 = sea.nondet "row2" [4] : i16
  %lt2 = sea.icmp ult, %b2, %c64 : i16
  sea.assume %lt2
  %r2 = sea.mul %b2, %c64 : i16
  %S0 = sea.mem.const %z shadow : !m
  %T0 = sea.mem.const %z shadow : !m
  %ps = sea.ptr.add %s, %r : !sea.ptr<16>, i16
  %S1 = sea.memset %S0[%ps], %seven, %three inplace : !m
  %pt = sea.ptr.add %t, %r2 : !sea.ptr<16>, i16
  %T1 = sea.memmove %T0[%pt], %S1[%ps], %four inplace : !m
  %i = sea.nondet "i" [3] : i16
  %ilt = sea.icmp ult, %i, %four : i16
  sea.assume %ilt
  %ri = sea.add %r2, %i : i16
  %q = sea.ptr.add %t, %ri : !sea.ptr<16>, i16
  %v = sea.load %T1[%q] : !m -> i8
  %ok = sea.icmp eq, %v, %seven : i8
  sea.assert %ok
  sea.halt
}

// No shared summand: s's cells [0, 4) hold 7, copied to t's r + [0, 4),
// r any; a read of t at any j holds 7 exactly when j - r is in [0, 4)
// without passing 2^16 - 1 (X - Y = zext(j - r), no summand dropped).
sea.program @copyfree {
  %z = sea.const 0 : i8
  %seven = sea.const 7 : i8
  %size = sea.const 4096 : i16
  %four = sea.const 4 : i16
  %s = sea.alloca %size align 1 [0] : i16 -> !sea.ptr<16>
  %t = sea.alloca %size align 1 [1] : i16 -> !sea.ptr<16>
  %r = sea.nondet "r" [2] : i16
  %j = sea.nondet "j" [3] : i16
  %S0 = sea.mem.const %z shadow : !m
  %T0 = sea.mem.const %z shadow : !m
  %S1 = sea.memset %S0[%s], %seven, %four inplace : !m
  %pt = sea.ptr.add %t, %r : !sea.ptr<16>, i16
  %T1 = sea.memmove %T0[%pt], %S1[%s], %four inplace : !m
  %q = sea.ptr.add %t, %j : !sea.ptr<16>, i16
  %v = sea.load %T1[%q] : !m -> i8
  %is7 = sea.icmp eq, %v, %seven : i8
  %ge = sea.icmp uge, %j, %r : i16
  %d = sea.sub %j, %r : i16
  %dlt = sea.icmp ult, %d, %four : i16
  %in = sea.and %ge, %dlt : i1
  %ok = sea.icmp eq, %is7, %in : i1
  sea.assert %ok
  sea.halt
}

// The row pointer a + 64 b as a sea.ptr.index node: the base's 0 - off(p)
// cancels in the integer sum (add.cancel-neg-sum).
sea.program @nestindex {
  %z = sea.const 0 : i8
  %seven = sea.const 7 : i8
  %size = sea.const 4096 : i16
  %four = sea.const 4 : i16
  %c8 = sea.const 8 : i16
  %c64 = sea.const 64 : i16
  %a = sea.alloca %size align 1 [0] : i16 -> !sea.ptr<16>
  %b = sea.nondet "row" [1] : i16
  %lt = sea.icmp ult, %b, %c64 : i16
  sea.assume %lt
  %d = sea.ptr.index %a [%b] strides [64] offset 0 : !sea.ptr<16>, i16
  %S0 = sea.mem.const %z shadow : !m
  %p = sea.ptr.add %d, %c8 : !sea.ptr<16>, i16
  %S1 = sea.memset %S0[%p], %seven, %four inplace : !m
  %i = sea.nondet "i" [2] : i16
  %ilt = sea.icmp ult, %i, %four : i16
  sea.assume %ilt
  %i8 = sea.add %i, %c8 : i16
  %q = sea.ptr.add %d, %i8 : !sea.ptr<16>, i16
  %t = sea.load %S1[%q] : !m -> i8
  %ok = sea.icmp eq, %t, %seven : i8
  sea.assert %ok
  sea.halt
}

// ptrindex.cancel-neg-sum at stride 64: ((a + 64 b) + 64 (i + 2)) +
// 64 (0 - (b + i + 1)) is a + 64; the numerals of the stride's indices
// (2 - 1) go to the node's numeral times the stride.
sea.program @stride {
  %size = sea.const 4096 : i16
  %c0 = sea.const 0 : i16
  %c1 = sea.const 1 : i16
  %c2 = sea.const 2 : i16
  %a = sea.alloca %size align 1 [0] : i16 -> !sea.ptr<16>
  %b = sea.nondet "b" [1] : i16
  %i = sea.nondet "i" [2] : i16
  %i1 = sea.add %i, %c1 : i16
  %i2 = sea.add %i, %c2 : i16
  %k = sea.add %b, %i1 : i16
  %nk = sea.sub %c0, %k : i16
  %d = sea.ptr.index %a [%b] strides [64] offset 0 : !sea.ptr<16>, i16
  %p = sea.ptr.index %d [%i2] strides [64] offset 0 : !sea.ptr<16>, i16
  %q = sea.ptr.index %p [%nk] strides [64] offset 0 : !sea.ptr<16>, i16
  %e = sea.ptr.index %a [%c1] strides [64] offset 0 : !sea.ptr<16>, i16
  %ok = sea.ptr.cmp eq, %q, %e : !sea.ptr<16>
  sea.assert %ok
  sea.halt
}

// s's cells r + [0, 4) hold 7, copied to t's r + 1 + [0, 4); a read of t
// at r + 2 + i, i < 3: 7. Shared r, numerals 2 and 1: the source offset
// is r + i + 1 (shadow.key-copy-diff keeps cx - cy).
sea.program @copynum {
  %z = sea.const 0 : i8
  %seven = sea.const 7 : i8
  %size = sea.const 4096 : i16
  %one = sea.const 1 : i16
  %two = sea.const 2 : i16
  %three = sea.const 3 : i16
  %four = sea.const 4 : i16
  %c64 = sea.const 64 : i16
  %s = sea.alloca %size align 1 [0] : i16 -> !sea.ptr<16>
  %t = sea.alloca %size align 1 [1] : i16 -> !sea.ptr<16>
  %b = sea.nondet "row" [2] : i16
  %lt = sea.icmp ult, %b, %c64 : i16
  sea.assume %lt
  %r = sea.mul %b, %c64 : i16
  %S0 = sea.mem.const %z shadow : !m
  %T0 = sea.mem.const %z shadow : !m
  %ps = sea.ptr.add %s, %r : !sea.ptr<16>, i16
  %S1 = sea.memset %S0[%ps], %seven, %four inplace : !m
  %r1 = sea.add %r, %one : i16
  %pt = sea.ptr.add %t, %r1 : !sea.ptr<16>, i16
  %T1 = sea.memmove %T0[%pt], %S1[%ps], %four inplace : !m
  %i = sea.nondet "i" [3] : i16
  %ilt = sea.icmp ult, %i, %three : i16
  sea.assume %ilt
  %i2 = sea.add %i, %two : i16
  %ri = sea.add %r, %i2 : i16
  %q = sea.ptr.add %t, %ri : !sea.ptr<16>, i16
  %v = sea.load %T1[%q] : !m -> i8
  %ok = sea.icmp eq, %v, %seven : i8
  sea.assert %ok
  sea.halt
}

// The same with i < 4: i = 3 reads s's r + 4, which holds 0.
sea.program @copynumsat {
  %z = sea.const 0 : i8
  %seven = sea.const 7 : i8
  %size = sea.const 4096 : i16
  %one = sea.const 1 : i16
  %two = sea.const 2 : i16
  %four = sea.const 4 : i16
  %c64 = sea.const 64 : i16
  %s = sea.alloca %size align 1 [0] : i16 -> !sea.ptr<16>
  %t = sea.alloca %size align 1 [1] : i16 -> !sea.ptr<16>
  %b = sea.nondet "row" [2] : i16
  %lt = sea.icmp ult, %b, %c64 : i16
  sea.assume %lt
  %r = sea.mul %b, %c64 : i16
  %S0 = sea.mem.const %z shadow : !m
  %T0 = sea.mem.const %z shadow : !m
  %ps = sea.ptr.add %s, %r : !sea.ptr<16>, i16
  %S1 = sea.memset %S0[%ps], %seven, %four inplace : !m
  %r1 = sea.add %r, %one : i16
  %pt = sea.ptr.add %t, %r1 : !sea.ptr<16>, i16
  %T1 = sea.memmove %T0[%pt], %S1[%ps], %four inplace : !m
  %i = sea.nondet "i" [3] : i16
  %ilt = sea.icmp ult, %i, %four : i16
  sea.assume %ilt
  %i2 = sea.add %i, %two : i16
  %ri = sea.add %r, %i2 : i16
  %q = sea.ptr.add %t, %ri : !sea.ptr<16>, i16
  %v = sea.load %T1[%q] : !m -> i8
  %ok = sea.icmp eq, %v, %seven : i8
  sea.assert %ok
  sea.halt
}

// A summand of y left after the shared r: s's cells [0, 4) hold 7, copied
// to t's r + u + [0, 4), r and u any; a read of t at r + j holds 7
// exactly when r + j - (r + u) is in [0, 4) without passing 2^16 - 1
// (X - Y = zext(j - u): the leftover u is subtracted).
sea.program @copyleft {
  %z = sea.const 0 : i8
  %seven = sea.const 7 : i8
  %size = sea.const 4096 : i16
  %four = sea.const 4 : i16
  %c64 = sea.const 64 : i16
  %s = sea.alloca %size align 1 [0] : i16 -> !sea.ptr<16>
  %t = sea.alloca %size align 1 [1] : i16 -> !sea.ptr<16>
  %r = sea.nondet "r" [2] : i16
  %u = sea.nondet "u" [4] : i16
  %j = sea.nondet "j" [3] : i16
  %S0 = sea.mem.const %z shadow : !m
  %T0 = sea.mem.const %z shadow : !m
  %S1 = sea.memset %S0[%s], %seven, %four inplace : !m
  %ru = sea.add %r, %u : i16
  %pt = sea.ptr.add %t, %ru : !sea.ptr<16>, i16
  %T1 = sea.memmove %T0[%pt], %S1[%s], %four inplace : !m
  %rj = sea.add %r, %j : i16
  %q = sea.ptr.add %t, %rj : !sea.ptr<16>, i16
  %v = sea.load %T1[%q] : !m -> i8
  %is7 = sea.icmp eq, %v, %seven : i8
  %ge = sea.icmp uge, %rj, %ru : i16
  %d = sea.sub %rj, %ru : i16
  %dlt = sea.icmp ult, %d, %four : i16
  %in = sea.and %ge, %dlt : i1
  %ok = sea.icmp eq, %is7, %in : i1
  sea.assert %ok
  sea.halt
}

// The same claiming 7 exactly when j - u <u 4, wrap ignored: r + u near
// 2^16 - 1 breaks it.
sea.program @copyleftsat {
  %z = sea.const 0 : i8
  %seven = sea.const 7 : i8
  %size = sea.const 4096 : i16
  %four = sea.const 4 : i16
  %s = sea.alloca %size align 1 [0] : i16 -> !sea.ptr<16>
  %t = sea.alloca %size align 1 [1] : i16 -> !sea.ptr<16>
  %r = sea.nondet "r" [2] : i16
  %u = sea.nondet "u" [4] : i16
  %j = sea.nondet "j" [3] : i16
  %S0 = sea.mem.const %z shadow : !m
  %T0 = sea.mem.const %z shadow : !m
  %S1 = sea.memset %S0[%s], %seven, %four inplace : !m
  %ru = sea.add %r, %u : i16
  %pt = sea.ptr.add %t, %ru : !sea.ptr<16>, i16
  %T1 = sea.memmove %T0[%pt], %S1[%s], %four inplace : !m
  %rj = sea.add %r, %j : i16
  %q = sea.ptr.add %t, %rj : !sea.ptr<16>, i16
  %v = sea.load %T1[%q] : !m -> i8
  %is7 = sea.icmp eq, %v, %seven : i8
  %d = sea.sub %j, %u : i16
  %dlt = sea.icmp ult, %d, %four : i16
  %ok = sea.icmp eq, %is7, %dlt : i1
  sea.assert %ok
  sea.halt
}

// Mixed strides: (a + 64 b) + 1 i + 64 (0 - (b + i)) is a - 63 i, not
// a + i: no ptrindex.cancel-neg-sum across strides (i = 1 tells them apart).
sea.program @mixedstride {
  %size = sea.const 4096 : i16
  %c0 = sea.const 0 : i16
  %a = sea.alloca %size align 1 [0] : i16 -> !sea.ptr<16>
  %b = sea.nondet "b" [1] : i16
  %i = sea.nondet "i" [2] : i16
  %k = sea.add %b, %i : i16
  %nk = sea.sub %c0, %k : i16
  %d = sea.ptr.index %a [%b] strides [64] offset 0 : !sea.ptr<16>, i16
  %p = sea.ptr.index %d [%i] strides [1] offset 0 : !sea.ptr<16>, i16
  %q = sea.ptr.index %p [%nk] strides [64] offset 0 : !sea.ptr<16>, i16
  %e = sea.ptr.index %a [%i] strides [1] offset 0 : !sea.ptr<16>, i16
  %ok = sea.ptr.cmp eq, %q, %e : !sea.ptr<16>
  sea.assert %ok
  sea.halt
}

// A hand-written key whose base is a + 1, reached through a nested row
// pointer: after its base's sum cancels, the numeral 1 stays, so it is no
// key of a (pairKey refuses it) and never in the memset's keys of base a.
// The read is 0. pairKey cancels both forms with --seam-cancel-neg=0 too.
sea.program @keyoff {
  %z = sea.const 0 : i8
  %seven = sea.const 7 : i8
  %size = sea.const 4096 : i16
  %four = sea.const 4 : i16
  %c1 = sea.const 1 : i16
  %c8 = sea.const 8 : i16
  %c64 = sea.const 64 : i16
  %a = sea.alloca %size align 1 [0] : i16 -> !sea.ptr<16>
  %b = sea.nondet "row" [1] : i16
  %lt = sea.icmp ult, %b, %c64 : i16
  sea.assume %lt
  %r = sea.mul %b, %c64 : i16
  %d = sea.ptr.add %a, %r : !sea.ptr<16>, i16
  %S0 = sea.mem.const %z shadow : !sea.mem<!sea.key<16>, i8>
  %p = sea.ptr.add %d, %c8 : !sea.ptr<16>, i16
  %pb = sea.ptr.base %p : !sea.ptr<16>
  %po = sea.ptr.diff %p, %pb : !sea.ptr<16> -> i16
  %pz = sea.zext %po : i16 to i17
  %k = sea.shadow.key %pb, %pz : !sea.ptr<16>, i17 -> !sea.key<16>
  %n = sea.zext %four : i16 to i33
  %S1 = sea.memset %S0[%k], %seven, %n inplace : !sea.mem<!sea.key<16>, i8>
  %i = sea.nondet "i" [2] : i16
  %ilt = sea.icmp ult, %i, %four : i16
  sea.assume %ilt
  %i8 = sea.add %i, %c8 : i16
  %q = sea.ptr.add %d, %i8 : !sea.ptr<16>, i16
  %qb = sea.ptr.base %q : !sea.ptr<16>
  %qo = sea.ptr.diff %q, %qb : !sea.ptr<16> -> i16
  %qz = sea.zext %qo : i16 to i17
  %qb1 = sea.ptr.add %qb, %c1 : !sea.ptr<16>, i16
  %qk = sea.shadow.key %qb1, %qz : !sea.ptr<16>, i17 -> !sea.key<16>
  %t = sea.load %S1[%qk] : !sea.mem<!sea.key<16>, i8> -> i8
  %ok = sea.icmp eq, %t, %z : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
