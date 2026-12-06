// RUN: not sea-run %s --program=huge 2>&1 | FileCheck %s --check-prefix=HUGE
// RUN: sea-run %s --program=fits | FileCheck %s --check-prefix=OK
// A pointer-indexed shadow access steps its cells in the w + 1 offset bits
// like a key does (docs/design/ShadowMemories.md, 3.1): a step that carries
// out of them is refused, not wrapped to cell (a, 0).
!m8 = !sea.mem<!sea.ptr<8>, i8>

// A 258-byte store at offset 255 (w = 8): its last cell is at offset 512.
// HUGE: message: shadow key step: offset 255 + 257 carries out of the pointer's 9 offset bits
sea.program @huge {
  %c0 = sea.const 0 : i8
  %c255 = sea.const 255 : i8
  %z = sea.const 0 : i8
  %a = sea.alloca %c0 align 1 [0] : i8 -> !sea.ptr<8>
  %v = sea.const -1 : i2064
  %p = sea.ptr.add %a, %c255 : !sea.ptr<8>, i8
  %S0 = sea.mem.const %z shadow : !m8
  %S1 = sea.store %S0[%p], %v inplace : !m8, i2064
  sea.halt
}

// A 257-byte store at offset 255 ends at offset 511, the largest.
// OK: status: halted
sea.program @fits {
  %c0 = sea.const 0 : i8
  %c255 = sea.const 255 : i8
  %z = sea.const 0 : i8
  %a = sea.alloca %c0 align 1 [0] : i8 -> !sea.ptr<8>
  %v = sea.const -1 : i2056
  %p = sea.ptr.add %a, %c255 : !sea.ptr<8>, i8
  %S0 = sea.mem.const %z shadow : !m8
  %S1 = sea.store %S0[%p], %v inplace : !m8, i2056
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
