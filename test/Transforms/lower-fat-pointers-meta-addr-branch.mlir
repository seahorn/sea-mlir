// RUN: sea-opt %s '--sea-lower-fat-pointers=ptr-meta-addr=check' | FileCheck %s

// ptr-meta-addr=check: a pointer block argument of a program that loads a
// pointer gets an address companion. A pointer passed on the edge whose
// address is its own (here the allocation) passes ptr.to_int of itself,
// made before the branch: the branch stays the block's terminator (the
// verifier error "operation with block successors must terminate its
// parent block" on 115 of 218 vcc programs before; sea-opt verifies
// its output).
// CHECK-LABEL: sea.program @br
// CHECK: %[[A:.*]] = sea.malloc
// CHECK: sea.br ^bb1(%[[A]], %{{.*}}, %{{.*}}, %{{.*}} : !sea.ptr<64>, i64, i64, i64)
// CHECK-NEXT: ^bb1(
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @br {
  %z = sea.const 0 : i8
  %m0 = sea.mem.const %z : !m
  %c8 = sea.const 8 : i64
  %a = sea.malloc %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %m1 = sea.store %m0[%a], %a inplace : !m, !sea.ptr<64>
  %p = sea.load %m1[%a] : !m -> !sea.ptr<64>
  sea.br ^bb1(%a : !sea.ptr<64>)
^bb1(%q: !sea.ptr<64>):
  %ok = sea.ptr.dereferenceable %q, %c8 : !sea.ptr<64>, i64
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
