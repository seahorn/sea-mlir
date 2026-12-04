// RUN: not sea-opt %s --pass-pipeline='builtin.module(sea.program(sea-place-static))' -split-input-file 2>&1 | FileCheck %s

// The seahorn layout puts stack objects in a 9 MiB window below 0xC0000000
// and the heap upwards from 0x08048000. Two objects of 4.5 MiB are placed
// on the heap; on the stack they do not fit, and the error names the
// window, what the stack objects request and the heap as the remedy (not
// the address space).

// CHECK-NOT: place.out-of-space
// CHECK: sea.segment "heap.0"
// CHECK: sea.segment "heap.1"
sea.program @heap_room {
  %n = sea.const 4718592 : i64
  %p = sea.malloc %n align 1 [0] : i64 -> !sea.ptr<64>
  %q = sea.malloc %n align 1 [1] : i64 -> !sea.ptr<64>
  sea.halt
}

// -----

// CHECK: Error: sea-place-static: no room for stack.1
// CHECK-SAME: stack window
// CHECK-SAME: 9 MiB
// CHECK-SAME: 0xbf700000
// CHECK-SAME: sea.malloc
// CHECK-SAME: [place.out-of-space]
sea.program @stack_full {
  %n = sea.const 4718592 : i64
  %p = sea.alloca %n align 1 [0] : i64 -> !sea.ptr<64>
  %q = sea.alloca %n align 1 [1] : i64 -> !sea.ptr<64>
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
