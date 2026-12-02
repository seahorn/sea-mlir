// RUN: not sea-vc %s --program=nondet 2>&1 | FileCheck %s --check-prefixes=CHECK,ND
// RUN: not sea-vc %s --program=havoc 2>&1 | FileCheck %s
// RUN: not sea-vc %s --program=memnondet 2>&1 | FileCheck %s
// RUN: not sea-vc %s --program=havoc --seam 2>&1 | FileCheck %s
// RUN: not sea-vc %s --program=havoc --mem=lambda 2>&1 | FileCheck %s

// Two contexts of one site are two inputs of the VC (sea/VC/Names.h): each
// program asserts that two copies of a site agree, which is false only if
// the VC gives them distinct symbols (one symbol would make it unsat). The
// interpreter does not look up values by context yet, so the sat does not
// replay (Unroll.md step 4).
// CHECK: solver-answer: sat
// ND: interp.site-context
// CHECK: [vc.replay-impossible]

sea.program @nondet {
  %x = sea.nondet "nd" [7] ctx [0] : i32
  %y = sea.nondet "nd" [7] ctx [1] : i32
  %e = sea.icmp eq, %x, %y : i32
  sea.assert %e
  sea.halt
}

!m = !sea.mem<!sea.addr<64>, i8>
// the fresh arrays of sea.memhavoc
sea.program @havoc {
  %m0 = sea.mem.nondet "heap" [0] : !m
  %i = sea.nondet "nd" [1] : i64
  %p = sea.addr.from_int %i : i64 to !sea.addr<64>
  %n = sea.const 1 : i64
  %m1 = sea.memhavoc %m0[%p], %n [2] ctx [0] : !m
  %a = sea.load %m1[%p] : !m -> i8
  %m2 = sea.memhavoc %m1[%p], %n [2] ctx [1] inplace : !m
  %b = sea.load %m2[%p] : !m -> i8
  %e = sea.icmp eq, %a, %b : i8
  sea.assert %e
  sea.halt
}

// initial memories
sea.program @memnondet {
  %m0 = sea.mem.nondet "heap" [0] ctx [0] : !m
  %m1 = sea.mem.nondet "heap" [0] ctx [1] : !m
  %i = sea.nondet "nd" [1] : i64
  %p = sea.addr.from_int %i : i64 to !sea.addr<64>
  %a = sea.load %m0[%p] : !m -> i8
  %b = sea.load %m1[%p] : !m -> i8
  %e = sea.icmp eq, %a, %b : i8
  sea.assert %e
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
