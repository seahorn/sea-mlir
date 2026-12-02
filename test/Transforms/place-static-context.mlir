// RUN: sea-opt %s --pass-pipeline='builtin.module(sea.program(sea-place-static))' | FileCheck %s

// Copies of an allocation site in two contexts (unrolled iterations) are
// two objects with two names (<kind>.<site>.<ctx...>, sea::siteKey): one
// name would be place.duplicate-name, and place-in / place-out match
// objects by name.
// CHECK-DAG: sea.segment "stack.1.0"
// CHECK-DAG: sea.segment "stack.1.1"
// CHECK-DAG: sea.segment "heap.2.3.0"
// CHECK-DAG: sea.segment "nondet.4.2"
sea.program @copies {
  %n8 = sea.const 8 : i64
  %a = sea.alloca %n8 align 8 [1] ctx [0] : i64 -> !sea.ptr<64>
  %b = sea.alloca %n8 align 8 [1] ctx [1] : i64 -> !sea.ptr<64>
  %h = sea.malloc %n8 align 8 [2] ctx [3, 0] : i64 -> !sea.ptr<64>
  %q = sea.ptr.nondet "q" [4] ctx [2] : !sea.ptr<64>
  %e = sea.ptr.cmp eq, %a, %b : !sea.ptr<64>
  %f = sea.ptr.cmp eq, %h, %q : !sea.ptr<64>
  %o = sea.or %e, %f : i1
  sea.assume %o
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
