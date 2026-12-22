// The counters of --narrow-offsets are those of one run: a retry and each
// part of a split count from zero (a second run that kept the counts of the
// first would print 2). The sat under A-PTRINT makes the run with the exact
// companion, which keeps the premises, so both runs narrow.
// RUN: sea-vc %s --lower --seam --narrow-offsets --ptr-companion=assume 2>&1 | FileCheck %s --check-prefixes=ONE,END
// RUN: sea-vc %s --lower --seam --narrow-offsets --ptr-companion=assume --split=nd.4 --split-stop-on-sat=0 2>&1 | FileCheck %s --check-prefixes=ONE,PART,END
// ONE: seam.ptrint: assumed
// ONE: vc.narrow-indices: 1
// ONE: vc.narrow-eligible: 1
// ONE: vc.narrow-base-aligned: 1
// ONE: vc.narrow-reads: 1
// ONE: assume.a-inb: narrow-reads=1
// ONE: vc.narrow-indices: 1
// ONE: vc.narrow-eligible: 1
// ONE: vc.narrow-base-aligned: 1
// ONE: vc.narrow-reads: 1
// ONE: assume.a-inb: narrow-reads=1
// PART: split.part-start: 1
// PART: seam.ptrint: assumed
// PART: vc.narrow-indices: 1
// PART: vc.narrow-eligible: 1
// PART: vc.narrow-base-aligned: 1
// PART: vc.narrow-reads: 1
// PART: assume.a-inb: narrow-reads=1
// PART: vc.narrow-indices: 1
// PART: vc.narrow-eligible: 1
// PART: vc.narrow-base-aligned: 1
// PART: vc.narrow-reads: 1
// PART: assume.a-inb: narrow-reads=1
// END: result: sat
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @runs {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c16 = sea.const 16 : i64
  %a = sea.malloc %c16 align 16 [1] : i64 -> !sea.ptr<64>
  %c = sea.malloc %c16 align 16 [2] : i64 -> !sea.ptr<64>
  %i = sea.nondet "i" [3] : i64
  %iok = sea.icmp ult, %i, %c16 : i64
  sea.assume %iok
  %m1 = sea.store %m0[%c], %a inplace : !m, !sea.ptr<64>
  %q = sea.load %m1[%c] : !m -> !sea.ptr<64>
  %qi = sea.ptr.add %q, %i : !sea.ptr<64>, i64
  %ai = sea.ptr.add %a, %i : !sea.ptr<64>, i64
  %x = sea.load %m1[%ai] : !m -> i8
  %y = sea.load %m1[%qi] : !m -> i8
  %w = sea.nondet "w" [4] : i1
  %z = sea.const 0 : i8
  %one = sea.const 1 : i8
  %v = sea.select %w, %z, %one : i8
  %m2 = sea.store %m1[%qi], %v inplace : !m, i8
  %x0 = sea.load %m2[%a] : !m -> i8
  %ok = sea.icmp eq, %x0, %z : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
