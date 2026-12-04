// RUN: not sea-vc --program=sat --lower --seam %s > %t.sat.txt 2>&1
// RUN: FileCheck %s --check-prefix=SAT < %t.sat.txt
// RUN: not sea-vc --program=sat --lower --seam --format=jsonl %s 2>/dev/null | FileCheck %s --check-prefix=JSONL
// RUN: sea-vc --program=unsat --lower --seam %s 2>&1 | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc --program=unsat --lower %s 2>&1 | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc --program=inplace --lower --seam %s 2>&1 | FileCheck %s --check-prefix=INPLACE

// A memory update without `inplace` (store, memset, memmove, mem.fill,
// memhavoc) is exact in the VC, but the interpreter runs updates in place
// only: no counterexample of the program replays. sea-vc warns once per
// program on every run, whatever the verdict, and the sat that cannot be
// replayed is `result: unknown` with the reason in jsonl.

// SAT: Warning: 1 memory update(s) without `inplace` (first: sea.store): the interpreter runs updates in place only (a sat or a reach model then cannot be replayed{{.*}}[vc.update-not-inplace]
// SAT: solver-answer: sat
// SAT: [vc.replay-impossible]
// SAT: result: unknown

// JSONL: {"kind":"result","value":"unknown","reason":"replay-impossible","text":"result: unknown"}

// UNSAT: Warning: 2 memory update(s) without `inplace` (first: sea.memset){{.*}}[vc.update-not-inplace]
// UNSAT: result: unsat

// INPLACE-NOT: vc.update-not-inplace
// INPLACE: result: sat

!m = !sea.mem<!sea.ptr<64>, i8>

// x = 0 reads the stored 1: sat, but the replay cannot run the store
sea.program @sat {
  %c8 = sea.const 8 : i64
  %z = sea.const 0 : i8
  %one = sea.const 1 : i8
  %p = sea.alloca %c8 align 1 [0] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.const %z : !m
  %m1 = sea.store %m0[%p], %one : !m, i8
  %x = sea.nondet "x" [1] : i64
  %r = sea.icmp ult, %x, %c8 : i64
  sea.assume %r
  %q = sea.ptr.add %p, %x : !sea.ptr<64>, i64
  %v = sea.load %m1[%q] : !m -> i8
  %ok = sea.icmp eq, %v, %z : i8
  sea.assert %ok
  sea.halt
}

// a true claim: unsat, and the warning all the same
sea.program @unsat {
  %c8 = sea.const 8 : i64
  %z = sea.const 0 : i8
  %one = sea.const 1 : i8
  %p = sea.alloca %c8 align 1 [0] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.const %z : !m
  %m1 = sea.memset %m0[%p], %one, %c8 : !m
  %m2 = sea.memhavoc %m1[%p], %c8 [2] : !m
  %x = sea.nondet "x" [1] : i64
  %r = sea.icmp ult, %x, %c8 : i64
  sea.assume %r
  %q = sea.ptr.add %p, %x : !sea.ptr<64>, i64
  %v = sea.load %m2[%q] : !m -> i8
  %c255 = sea.const 255 : i8
  %ok2 = sea.icmp ule, %v, %c255 : i8
  sea.assert %ok2
  sea.halt
}

// the same store in place: no warning, the sat replays
sea.program @inplace {
  %c8 = sea.const 8 : i64
  %z = sea.const 0 : i8
  %one = sea.const 1 : i8
  %p = sea.alloca %c8 align 1 [0] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.const %z : !m
  %m1 = sea.store %m0[%p], %one inplace : !m, i8
  %x = sea.nondet "x" [1] : i64
  %r = sea.icmp ult, %x, %c8 : i64
  sea.assume %r
  %q = sea.ptr.add %p, %x : !sea.ptr<64>, i64
  %v = sea.load %m1[%q] : !m -> i8
  %ok = sea.icmp eq, %v, %z : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
