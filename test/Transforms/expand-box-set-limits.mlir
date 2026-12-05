// RUN: not sea-opt %s --split-input-file --sea-expand-box-set 2>&1 >/dev/null | FileCheck %s

// sea-expand-box-set expands up to memset's VC bound, 2^16 cells, with a
// warning above 1024 (docs/design/BoxSet.md, Refusals).

// CHECK: sea.box.set of 1025 cells expanded into 1025 stores {{.*}}[vc.box-set-expanded-large]
// CHECK: sea.box.set of 65537 cells: above the expansion limit of 65536 {{.*}}[vc.box-set-large]

!m = !sea.mem<!sea.ptr<64>, i8>

sea.program @warn {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c = sea.const 2048 : i64
  %p = sea.malloc %c align 8 [1] : i64 -> !sea.ptr<64>
  %n = sea.const 1025 : i64
  %m1 = sea.box.set %m0[%p] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  sea.halt
}

// -----

!m = !sea.mem<!sea.ptr<64>, i8>

sea.program @refuse {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c = sea.const 65537 : i64
  %p = sea.malloc %c align 8 [1] : i64 -> !sea.ptr<64>
  %n = sea.const 65537 : i64
  %m1 = sea.box.set %m0[%p] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
