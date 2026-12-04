// RUN: not sea-vc %s --lower --program=hand 2>&1 | FileCheck %s
// RUN: not sea-vc %s --lower --program=handset 2>&1 | FileCheck %s
// The passes that step through the cells of an access or a range
// (sea-split-wide-access, sea-expand-memset) step a shadow key's offset; a
// key's meaning is its whole 2w + 1 bits plus the step, so a step must be
// provably free of carry into the base (docs/design/ShadowMemories.md). A
// hand-written key with an unbounded (w + 1)-bit offset is refused.
// CHECK: [shadow.key-step]
!k = !sea.mem<!sea.key<8>, i8>
!m = !sea.mem<!sea.ptr<8>, i8>

sea.program @hand {
  %a = sea.segment "stack.0" base 1 : i8 size 0 : i8 align 1 kind "stack" : !sea.addr<8>
  %o = sea.nondet "o" [1] : i9
  %ka = sea.shadow.key %a, %o : !sea.addr<8>, i9 -> !sea.key<8>
  %z = sea.const 0 : i8
  %v = sea.const 4660 : i16
  %S0 = sea.mem.const %z shadow : !k
  %S1 = sea.store %S0[%ka], %v inplace : !k, i16
  sea.halt
}

sea.program @handset {
  %a = sea.segment "stack.0" base 1 : i8 size 0 : i8 align 1 kind "stack" : !sea.addr<8>
  %o = sea.nondet "o" [1] : i9
  %n = sea.nondet "n" [2] : i17
  %c2 = sea.const 2 : i17
  %r = sea.icmp ule, %n, %c2 : i17
  sea.assume %r
  %ka = sea.shadow.key %a, %o : !sea.addr<8>, i9 -> !sea.key<8>
  %z = sea.const 0 : i8
  %v = sea.const 7 : i8
  %S0 = sea.mem.const %z shadow : !k
  %S1 = sea.memset %S0[%ka], %v, %n inplace : !k
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
