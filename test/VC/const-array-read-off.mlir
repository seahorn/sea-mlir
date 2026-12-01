// RUN: sea-vc %s --program=direct --smt2 | FileCheck %s --check-prefix=Q
// RUN: sea-vc %s --program=direct | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --program=ptrbits --smt2 | FileCheck %s --check-prefix=PTR
// RUN: sea-vc %s --program=ptrbits | FileCheck %s --check-prefix=UNSAT
// Without the rewriter (no --seam, no --simplify), a load whose memory is
// directly a sea.mem.const is its value in the VC (the array read axiom; no
// premise). @direct: no const array is left in the query (no --lower, so
// the sea.load folder does not run first). @ptrbits: the cell holds the
// bits of an address (a pointer marker), so the read stays a select of the
// const array, as with the rewriter (row.const-array-ptr-refused).
// Q-NOT: {{const-array|\(as const}}
// Q: (assert
// Q-NOT: {{const-array|\(as const}}
// PTR: (as const
// UNSAT: result: unsat
!am = !sea.mem<!sea.addr<8>, i8>
sea.program @direct {
  %a = sea.segment "heap.1" base 16 : i8 size 16 : i8 align 1 kind "heap" : !sea.addr<8>
  %k = sea.const 5 : i8
  %m0 = sea.mem.const %k : !am
  %x = sea.nondet "x" [1] : i8
  %p = sea.addr.add %a, %x : !sea.addr<8>, i8
  %v = sea.load %m0[%p] : !am -> i8
  %ok = sea.icmp eq, %v, %k : i8
  sea.assert %ok
  sea.halt
}

sea.program @ptrbits {
  %a = sea.segment "heap.1" base 16 : i8 size 16 : i8 align 1 kind "heap" : !sea.addr<8>
  %bits = sea.addr.to_bits %a : !sea.addr<8> to i8
  %m0 = sea.mem.const %bits : !am
  %x = sea.nondet "x" [1] : i8
  %p = sea.addr.add %a, %x : !sea.addr<8>, i8
  %v = sea.load %m0[%p] : !am -> !sea.addr<8>
  %w = sea.addr.to_bits %v : !sea.addr<8> to i8
  %ok = sea.icmp eq, %w, %bits : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
