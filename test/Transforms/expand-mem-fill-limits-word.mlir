// RUN: not sea-opt %s --sea-expand-mem-fill=keep-bytes=true 2>&1 >/dev/null | FileCheck %s

// keep-bytes (sea-vc --seam) keeps the fills of byte memories only: a fill
// of a word memory is expanded and bounded as any other.

// CHECK: sea.mem.fill of 65537 cells: above the expansion limit of 65536 (a fill of a word-layout or keyed memory is expanded even with --seam) {{.*}}[vc.mem-fill-large]

!w = !sea.mem<!sea.ptr<64>, i64, aligned>

sea.program @word {
  %m0 = sea.mem.nondet "m" [0] : !w
  %c = sea.const 1048576 : i64
  %p = sea.malloc %c align 8 [1] : i64 -> !sea.ptr<64>
  %m1 = sea.mem.fill %m0[%p], dense<1> : tensor<65537xi64> inplace : !w
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
