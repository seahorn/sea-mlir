// RUN: not sea-opt %s --pass-pipeline='builtin.module(sea.program(sea-place-static))' -split-input-file 2>&1 | FileCheck %s
// RUN: not sea-opt %s --pass-pipeline='builtin.module(sea.program(sea-place-static{reuse=true}))' 2>&1 | FileCheck %s --check-prefix=REUSE
// RUN: not sea-opt %s --pass-pipeline='builtin.module(sea.program(sea-place-static{redzone=0}))' 2>&1 | FileCheck %s --check-prefix=REDZONE0

// CHECK: Error: sea-place-static: an allocation inside a loop cannot be placed statically (unroll first)
// CHECK-SAME: [place.alloc-in-loop]
sea.program @loop {
  %n = sea.const 1 : i64
  sea.br ^head
^head:
  %p = sea.alloca %n align 1 [0] : i64 -> !sea.ptr<64>
  sea.br ^head
}

// -----

// CHECK: Error: sea-place-static: no room for stack.1 (200 units and a redzone of 1) in a 8-bit address space
// CHECK-SAME: [place.out-of-space]
sea.program @full {
  %n = sea.const 200 : i8
  %p = sea.alloca %n align 1 [0] : i8 -> !sea.ptr<8>
  %q = sea.alloca %n align 1 [1] : i8 -> !sea.ptr<8>
  sea.halt
}

// -----

// The redzone (1 unit) counts against the address space: 255 units fit an
// 8-bit space from address 1 only without it.
// CHECK: Error: sea-place-static: no room for stack.0 (255 units and a redzone of 1) in a 8-bit address space
// CHECK-SAME: [place.out-of-space]
sea.program @redzone_room {
  %n = sea.const 255 : i8
  %p = sea.alloca %n align 1 [0] : i8 -> !sea.ptr<8>
  sea.halt
}

// REDZONE0: Error: sea-place-static: redzone must be at least 1 unit
// REDZONE0-SAME: [place.redzone]

// REUSE: Error: sea-place-static: reuse=true is not implemented
// REUSE-SAME: [place.reuse-unimplemented]

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
