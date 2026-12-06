// RUN: not sea-opt %s --split-input-file --sea-expand-mem-fill 2>&1 >/dev/null | FileCheck %s
// A fill kept as one term (keep-bytes, sea-vc --seam) has no bound and no
// warning.
// RUN: sea-opt %s --split-input-file --sea-expand-mem-fill=keep-bytes=true 2>&1 >/dev/null | FileCheck %s --check-prefix=KEEP --allow-empty
// RUN: sea-opt %s --split-input-file --sea-expand-mem-fill=keep-bytes=true | grep -c 'sea.mem.fill' | FileCheck %s --check-prefix=KEPT

// sea-expand-mem-fill expands up to memset's VC bound, 2^16 cells, with a
// warning above 1024 (docs/design/MemFill.md).

// CHECK: sea.mem.fill of 1025 cells expanded into 1025 stores {{.*}}[vc.mem-fill-expanded-large]
// CHECK: sea.mem.fill of 65537 cells: above the expansion limit of 65536 (--seam keeps the fills of byte memories as one term) {{.*}}[vc.mem-fill-large]
// CHECK: [vc.mem-fill-expanded-large] occurred 2 times
// KEEP-NOT: vc.mem-fill
// KEPT: 3

!m = !sea.mem<!sea.ptr<64>, i8>

sea.program @warn {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c = sea.const 2048 : i64
  %p = sea.malloc %c align 8 [1] : i64 -> !sea.ptr<64>
  %m1 = sea.mem.fill %m0[%p], dense<1> : tensor<1025xi8> inplace : !m
  sea.halt
}

// -----

!m = !sea.mem<!sea.ptr<64>, i8>

sea.program @refuse {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c = sea.const 65537 : i64
  %p = sea.malloc %c align 8 [1] : i64 -> !sea.ptr<64>
  %m1 = sea.mem.fill %m0[%p], dense<1> : tensor<65537xi8> inplace : !m
  sea.halt
}

// -----

// at the bound: expanded (the second occurrence of the warning)
!m = !sea.mem<!sea.ptr<64>, i8>

sea.program @at_bound {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c = sea.const 65536 : i64
  %p = sea.malloc %c align 8 [1] : i64 -> !sea.ptr<64>
  %m1 = sea.mem.fill %m0[%p], dense<1> : tensor<65536xi8> inplace : !m
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
