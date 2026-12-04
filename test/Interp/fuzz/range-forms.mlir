// The range reader normalises each conjunct of an assume before it matches
// (docs/reference/fuzzing.md, Ranges): either side may be bounded, sub of
// a constant is add of its negation, a signed upper bound with s>= 0 of
// the same value is an unsigned one, and a bound may be another site. A
// comparison of a site that gives no range is listed as fuzz.range-unread
// with its reason.
// RUN: sea-run %s --program=signed --fuzz-sites | FileCheck %s --check-prefix=SIGNED
// SIGNED: fuzz.range: 0 width=64 lo=0 span=99 bounds=- assumes=0{{$}}
// SIGNED-NOT: fuzz.range-unread
// RUN: sea-run %s --program=split --fuzz-sites | FileCheck %s --check-prefix=SPLIT
// SPLIT: fuzz.range: 0 width=64 lo=0 span=50 bounds=- assumes=0,1{{$}}
// SPLIT-NOT: fuzz.range-unread
// RUN: sea-run %s --program=sub --fuzz-sites | FileCheck %s --check-prefix=SUB
// SUB: fuzz.range: 0 width=64 lo=1 span=99 bounds=- assumes=0{{$}}
// SUB-NEXT: fuzz.range: 1 width=64 lo=0 span=- bounds=s0+18446744073709551615 assumes=1{{$}}
// SUB-NOT: fuzz.range-unread
// RUN: sea-run %s --program=swapped --fuzz-sites | FileCheck %s --check-prefix=SWAP
// SWAP: fuzz.range: 0 width=8 lo=0 span=99 bounds=- assumes=0{{$}}
// SWAP-NOT: fuzz.range-unread
// RUN: sea-run %s --program=unread --fuzz-sites | FileCheck %s --check-prefix=UNREAD
// UNREAD-NOT: fuzz.range:
// UNREAD: fuzz.range-unread: 0 site=0 reason=signed-without-lower
// UNREAD-NEXT: fuzz.range-unread: 1 site=1 reason=lower-bound
// UNREAD-NEXT: fuzz.range-unread: 2 site=2 reason=bound-form
// UNREAD-NEXT: fuzz.range-unread: 3 site=3 reason=cast
// UNREAD-NEXT: fuzz.range-unread: 4 site=4 reason=empty
// UNREAD-NEXT: fuzz.range-unread: 5 site=5 reason=empty
// UNREAD-NEXT: fuzz.sites:
// A lower bound is listed only for a site with nothing else (b above): not
// with a range, nor next to an upper bound's line (f above).
// The s>= 0 half must hold where the upper bound does: not on another path
// (x = -5 passes the slt there), not of another lo, but in a dominating
// block it is read; sle with sge 0 of one value is [0, 0].
// RUN: sea-run %s --program=paths --fuzz-sites | FileCheck %s --check-prefix=PATHS
// PATHS-NOT: fuzz.range:
// PATHS: fuzz.range-unread: 1 site=0 reason=signed-without-lower
// RUN: sea-run %s --program=lomix --fuzz-sites | FileCheck %s --check-prefix=LOMIX
// LOMIX-NOT: fuzz.range:
// LOMIX: fuzz.range-unread: 0 site=0 reason=signed-without-lower
// RUN: sea-run %s --program=zero --fuzz-sites | FileCheck %s --check-prefix=ZERO
// ZERO: fuzz.range: 0 width=64 lo=0 span=0 bounds=- assumes=0{{$}}
// RUN: sea-run %s --program=dom --fuzz-sites | FileCheck %s --check-prefix=DOM
// DOM: fuzz.range: 0 width=8 lo=0 span=9 bounds=- assumes=0,1{{$}}
// DOM-NOT: fuzz.range-unread
// The count is in the fuzz report too.
// RUN: sea-run %s --program=unread --fuzz=10 --seed=1 | FileCheck %s --check-prefix=COUNT
// COUNT: fuzz.ranges: 0 {{.*}} unread=6

// x in [0, 100) written signed
sea.program @signed {
  %x = sea.nondet "x" [0] : i64
  %c0 = sea.const 0 : i64
  %c100 = sea.const 100 : i64
  %lo = sea.icmp sge, %x, %c0 : i64
  %hi = sea.icmp slt, %x, %c100 : i64
  %in = sea.and %lo, %hi : i1
  sea.assume %in
  sea.halt
}

// the two halves in two assumes, the lower one written the other way
// round: 0 s<= x, x s<= 50
sea.program @split {
  %x = sea.nondet "x" [0] : i64
  %c0 = sea.const 0 : i64
  %c50 = sea.const 50 : i64
  %lo = sea.icmp sle, %c0, %x : i64
  sea.assume %lo
  %hi = sea.icmp sle, %x, %c50 : i64
  sea.assume %hi
  sea.halt
}

// n in [1, 100] by (ult (sub n 1) 100); x in [0, n-1] by (ult x n)
sea.program @sub {
  %n = sea.nondet "n" [0] : i64
  %c1 = sea.const 1 : i64
  %c100 = sea.const 100 : i64
  %nm1 = sea.sub %n, %c1 : i64
  %nr = sea.icmp ult, %nm1, %c100 : i64
  sea.assume %nr
  %x = sea.nondet "x" [1] : i64
  %in = sea.icmp ult, %x, %n : i64
  sea.assume %in
  sea.halt
}

// (ugt 100 x) is (ult x 100)
sea.program @swapped {
  %x = sea.nondet "x" [0] : i8
  %c100 = sea.const 100 : i8
  %in = sea.icmp ugt, %c100, %x : i8
  sea.assume %in
  sea.halt
}

// no range: a signed upper bound alone; a lower bound alone; a bound that
// is not a sum; a cast of a site; (ult x 0); and on i8 0 s<= x s< 200,
// where 200 is -56 (no value passes)
sea.program @unread {
  %a = sea.nondet "a" [0] : i64
  %b = sea.nondet "b" [1] : i64
  %c = sea.nondet "c" [2] : i64
  %d = sea.nondet "d" [3] : i32
  %e = sea.nondet "e" [4] : i64
  %f = sea.nondet "f" [5] : i8
  %c0 = sea.const 0 : i64
  %c5 = sea.const 5 : i64
  %c100 = sea.const 100 : i64
  %a1 = sea.icmp slt, %a, %c100 : i64
  sea.assume %a1
  %b1 = sea.icmp uge, %b, %c5 : i64
  sea.assume %b1
  %bb = sea.mul %b, %b : i64
  %c1 = sea.icmp ult, %c, %bb : i64
  sea.assume %c1
  %dz = sea.zext %d : i32 to i64
  %d1 = sea.icmp ult, %dz, %c100 : i64
  sea.assume %d1
  %e1 = sea.icmp ult, %e, %c0 : i64
  sea.assume %e1
  %z8 = sea.const 0 : i8
  %k8 = sea.const 200 : i8
  %flo = sea.icmp sge, %f, %z8 : i8
  %fhi = sea.icmp slt, %f, %k8 : i8
  %fin = sea.and %flo, %fhi : i1
  sea.assume %fin
  sea.halt
}

sea.program @paths {
  %x = sea.nondet "x" [0] : i8
  %c = sea.nondet "c" [1] : i1
  %z = sea.const 0 : i8
  %k = sea.const 10 : i8
  sea.cond_br %c, ^a, ^b
^a:
  %lo = sea.icmp sge, %x, %z : i8
  sea.assume %lo
  sea.halt
^b:
  %hi = sea.icmp slt, %x, %k : i8
  sea.assume %hi
  sea.halt
}

// (x + 1) s>= 0 and x s< 10: two different values
sea.program @lomix {
  %x = sea.nondet "x" [0] : i64
  %c0 = sea.const 0 : i64
  %c1 = sea.const 1 : i64
  %c10 = sea.const 10 : i64
  %x1 = sea.add %x, %c1 : i64
  %lo = sea.icmp sge, %x1, %c0 : i64
  %hi = sea.icmp slt, %x, %c10 : i64
  %in = sea.and %lo, %hi : i1
  sea.assume %in
  sea.halt
}

sea.program @zero {
  %x = sea.nondet "x" [0] : i64
  %c0 = sea.const 0 : i64
  %lo = sea.icmp sge, %x, %c0 : i64
  %hi = sea.icmp sle, %x, %c0 : i64
  %in = sea.and %lo, %hi : i1
  sea.assume %in
  sea.halt
}

// x s>= 0 in the entry block dominates x s< 10 in a later one
sea.program @dom {
  %x = sea.nondet "x" [0] : i8
  %c = sea.nondet "c" [1] : i1
  %z = sea.const 0 : i8
  %k = sea.const 10 : i8
  %lo = sea.icmp sge, %x, %z : i8
  sea.assume %lo
  sea.cond_br %c, ^a, ^b
^a:
  %hi = sea.icmp slt, %x, %k : i8
  sea.assume %hi
  sea.halt
^b:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
